#include "linux/provider.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unistd.h>

using namespace opentaskman::core;
using opentaskman::linux_backend::Provider;

namespace {

struct Fixture {
    Fixture()
    {
        auto pattern = (std::filesystem::temp_directory_path() / "opentaskman-proc-XXXXXX").string();
        const char* directory = mkdtemp(pattern.data());
        if (!directory)
            throw std::runtime_error("Cannot create Linux backend fixture");
        root = directory;
    }

    ~Fixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }

    void write(const std::filesystem::path& file, std::string_view value) const
    {
        std::filesystem::create_directories((root / file).parent_path());
        std::ofstream stream(root / file, std::ios::binary);
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        stream << value;
        stream.close();
    }

    [[nodiscard]] Provider provider() const
    {
        return Provider((root / "proc").string(), (root / "sys").string());
    }

    std::filesystem::path root;
};

std::string process_stat(std::string_view name, std::string_view resident_pages)
{
    const std::array<std::string_view, 22> fields = {
        "S", "4", "0", "0", "0", "0", "0", "0", "0", "0", "0", "100",
        "50", "0", "0", "20", "0", "3", "0", "75", "8192", resident_pages
    };
    std::string result = "42 (" + std::string{name} + ")";
    for (const auto field : fields) {
        result += ' ';
        result += field;
    }
    return result + '\n';
}

} // namespace

TEST_CASE("Linux reads process identity, CPU time, memory, and available metadata")
{
    Fixture fixture;
    fixture.write("proc/42/stat", process_stat("worker ) test", "2"));
    fixture.write("proc/42/status", "Uid:\t1000\t" + std::to_string(geteuid()) + "\t1000\t1000\n");
    fixture.write("proc/42/cmdline", std::string_view{"worker\0--arg\0", 13});
    std::filesystem::create_symlink("/opt/worker", fixture.root / "proc/42/exe");
    fixture.write("proc/43/status", "Name:\tgone\n");
    fixture.write("proc/self/stat", "ignored");

    auto backend = fixture.provider();
    IProcessProvider& provider = backend;
    const auto list = provider.list_processes();
    REQUIRE(list);
    REQUIRE(list.value()->data.size() == 1);
    const auto& process = list.value()->data.front();
    CHECK(process.id.same_instance({42, 75}));
    CHECK(process.name == "worker ) test");
    CHECK(process.parent_pid == 4);
    CHECK(process.thread_count == 3);
    CHECK(process.state == ProcessState::sleeping);
    CHECK(process.virtual_memory_bytes == 8192);
    CHECK(process.resident_memory_bytes == 2 * static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE)));
    REQUIRE(process.cpu_time);
    CHECK(process.cpu_time->count() == 150'000'000'000LL / sysconf(_SC_CLK_TCK));
    CHECK(process.owned_by_current_user == true);
    CHECK_FALSE(process.cpu_usage_percent);
    CHECK_FALSE(process.command_line);

    const auto details = provider.get_process(process.id);
    REQUIRE(details);
    CHECK(details.value()->data.command_line == "worker --arg");
    CHECK(details.value()->data.executable_path == "/opt/worker");

    const auto reused = provider.get_process({42, 74});
    REQUIRE(reused.error());
    CHECK(reused.error()->code == ErrorCode::identity_mismatch);
    const auto exited = provider.get_process({43, 75});
    REQUIRE(exited.error());
    CHECK(exited.error()->code == ErrorCode::process_exited);
}

TEST_CASE("Linux leaves invalid or unreadable process fields absent")
{
    Fixture fixture;
    auto backend = fixture.provider();
    const auto missing = backend.list_processes();
    REQUIRE(missing.error());
    CHECK(missing.error()->code == ErrorCode::temporarily_unavailable);
    fixture.write("proc/42/stat", process_stat("worker\xff", "-2"));
    const auto empty_fields = backend.get_process({42});
    REQUIRE(empty_fields);
    CHECK(empty_fields.value()->data.name == "worker\xef\xbf\xbd");
    CHECK_FALSE(empty_fields.value()->data.owned_by_current_user);
    CHECK_FALSE(empty_fields.value()->data.resident_memory_bytes);
    CHECK_FALSE(empty_fields.value()->data.command_line);
    CHECK_FALSE(empty_fields.value()->data.executable_path);

    if (geteuid() != 0) {
        std::filesystem::permissions(fixture.root / "proc/42/stat", std::filesystem::perms::none);
        const auto denied = backend.get_process({42});
        REQUIRE(denied.error());
        CHECK(denied.error()->code == ErrorCode::permission_denied);
        const auto listing = backend.list_processes();
        REQUIRE(listing);
        CHECK(listing.value()->data.empty());
    }
}

TEST_CASE("Linux parses CPU counters without adding guest time twice")
{
    Fixture fixture;
    fixture.write("proc/stat", "cpu  10 20 30 40 50 60 70 80 9 8\ncpu0 1 2 3 4\ncpu11 2 4 6 8\ncpu15 bad\nintr 0\n");
    auto backend = fixture.provider();
    const auto result = backend.get_cpu_info();
    REQUIRE(result);
    const auto& cpu = result.value()->data;
    REQUIRE(cpu.aggregate);
    const auto ticks = sysconf(_SC_CLK_TCK);
    CHECK(cpu.aggregate->total.count() == 360'000'000'000LL / ticks);
    CHECK(cpu.aggregate->idle.count() == 90'000'000'000LL / ticks);
    REQUIRE(cpu.cores.size() == 3);
    CHECK(cpu.logical_cpu_count == 3);
    CHECK(cpu.cores[1].id == 11);
    REQUIRE(cpu.cores[1].times);
    CHECK(cpu.cores[1].times->total.count() == 20'000'000'000LL / ticks);
    CHECK_FALSE(cpu.cores[2].times);
}

TEST_CASE("Linux distinguishes unknown physical memory from measured zero swap")
{
    Fixture fixture;
    fixture.write("proc/meminfo", "MemTotal: 512 kB\nMemFree: 100 kB\nSwapTotal: 0 kB\nSwapFree: 0 kB\n");
    fixture.write("proc/loadavg", "0.25 broken 1.50 2/4 42\n");
    auto backend = fixture.provider();
    const auto memory = backend.get_memory_info();
    REQUIRE(memory);
    CHECK(memory.value()->data.physical_total_bytes == 512 * 1024);
    CHECK_FALSE(memory.value()->data.physical_available_bytes);
    CHECK_FALSE(memory.value()->data.physical_used_bytes);
    const auto swap = backend.get_swap_info();
    REQUIRE(swap);
    CHECK(swap.value()->data.total_bytes == 0);
    CHECK(swap.value()->data.used_bytes == 0);
    const auto load = backend.get_load_average();
    REQUIRE(load);
    CHECK(load.value()->data.one_minute == 0.25);
    CHECK_FALSE(load.value()->data.five_minutes);
    CHECK(load.value()->data.fifteen_minutes == 1.5);

    fixture.write("proc/meminfo", "MemTotal: 512 kB\nMemAvailable: 200 kB\n");
    const auto updated = backend.get_memory_info();
    REQUIRE(updated);
    CHECK(updated.value()->data.physical_used_bytes == 312 * 1024);
    const auto unknown_swap = backend.get_swap_info();
    REQUIRE(unknown_swap.error());
    CHECK(unknown_swap.error()->code == ErrorCode::temporarily_unavailable);
}

TEST_CASE("Linux network counters use the receive and transmit columns independently")
{
    Fixture fixture;
    const auto row = " : 123 4 0 0 0 0 0 0 456 7 0 0 0 0 0 0\n";
    fixture.write("proc/net/dev", std::string{" lo"} + row);
    fixture.write("sys/class/net/lo/operstate", "unknown\n");
    fixture.write("sys/class/net/lo/speed", "-1\n");
    auto backend = fixture.provider();
    INetworkProvider& provider = backend;
    const auto result = provider.list_interfaces();
    REQUIRE(result);
    const auto& interfaces = result.value()->data;
    const auto loopback = std::find_if(interfaces.begin(), interfaces.end(),
                                      [](const auto& item) { return item.name == "lo"; });
    if (loopback == interfaces.end())
        SKIP("Network namespace has no loopback interface");
    REQUIRE(loopback->counters);
    CHECK(loopback->counters->received_bytes == 123);
    CHECK(loopback->counters->transmitted_bytes == 456);
    CHECK(loopback->counters->received_packets == 4);
    CHECK(loopback->counters->transmitted_packets == 7);
    CHECK_FALSE(loopback->link_speed_bps);
    CHECK_FALSE(loopback->operational);
    const bool can_read_addresses = loopback->addresses.has_value();

    std::filesystem::remove(fixture.root / "proc/net/dev");
    const auto partial = provider.list_interfaces();
    if (!can_read_addresses) {
        REQUIRE(partial.error());
        CHECK(partial.error()->code == ErrorCode::permission_denied);
        return;
    }
    REQUIRE(partial);
    const auto& remaining = partial.value()->data;
    const auto same = std::find_if(remaining.begin(), remaining.end(),
                                   [](const auto& item) { return item.name == "lo"; });
    REQUIRE(same != remaining.end());
    CHECK_FALSE(same->counters);
    CHECK(same->id == loopback->id);
}

TEST_CASE("Linux reads its own process and live system data")
{
    Provider backend;
    const auto current = backend.get_process({static_cast<std::uint64_t>(getpid())});
    REQUIRE(current);
    CHECK(current.value()->data.id.generation.has_value());
    CHECK(current.value()->data.owned_by_current_user == true);
    const auto cpu = backend.get_cpu_info();
    REQUIRE(cpu);
    CHECK(cpu.value()->data.aggregate.has_value());
    const auto memory = backend.get_memory_info();
    REQUIRE(memory);
    REQUIRE(memory.value()->data.physical_total_bytes);
    CHECK(*memory.value()->data.physical_total_bytes > 0);
}
