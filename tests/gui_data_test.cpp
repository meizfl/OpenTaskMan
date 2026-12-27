#include "wine_bridge_protocol.hpp"
#include "format_bytes.hpp"
#include "window_layout.h"
#include "theme.hpp"
#include "network_table.hpp"
#include "process_tree.hpp"
#include "launch_command.hpp"
#include "snapshot_worker.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <future>

using namespace opentaskman::gui;
using namespace opentaskman::core;
using namespace std::chrono_literals;

TEST_CASE("GUI can request and take snapshots while the collector is busy")
{
    std::promise<std::thread::id> entered;
    auto started = entered.get_future();
    std::promise<void> unblock;
    auto release = unblock.get_future();
    std::atomic<unsigned> calls = 0;
    SnapshotWorker worker([&](Views views, CollectedSnapshot& output) {
        if (++calls == 1) {
            entered.set_value(std::this_thread::get_id());
            release.wait_for(3s);
        }
        output.system_ok = true;
        output.system.handles = views.applications ? 1 : 0;
        output.system.threads = views.networking ? 1 : 0;
    });

    worker.request({true, false});
    const bool running = started.wait_for(2s) == std::future_status::ready;
    const auto empty = worker.take();
    worker.request({false, false});
    worker.request({false, true});
    unblock.set_value();

    REQUIRE(running);
    CHECK(started.get() != std::this_thread::get_id());
    CHECK_FALSE(empty);
    auto report = worker.wait_next(2s);
    REQUIRE(report);
    if (report->system.handles == 1)
        report = worker.wait_next(2s);
    REQUIRE(report);
    CHECK(report->system_ok);
    CHECK(report->system.handles == 0);
    CHECK(report->system.threads == 1);
    CHECK(calls == 2);
    CHECK_FALSE(worker.take());
}

TEST_CASE("Taking a report transfers ownership away from the collector")
{
    SnapshotWorker worker([](Views, CollectedSnapshot& output) {
        Process row{};
        row.pid = 42;
        output.system_ok = snapshot_add(&output.system, row);
    });
    worker.request({});
    auto first = worker.wait_next(2s);
    REQUIRE(first);
    REQUIRE(first->system_ok);
    worker.request({});
    auto second = worker.wait_next(2s);
    REQUIRE(second);
    REQUIRE(second->system_ok);
    first->system.items[0].pid = 7;
    CHECK(second->system.items[0].pid == 42);
}

namespace {

NetworkInterfaceInfo interface(std::string id, std::string name,
                               std::optional<std::uint64_t> rx, std::optional<std::uint64_t> tx)
{
    NetworkInterfaceInfo info{std::move(id), std::move(name)};
    info.counters = NetworkCounters{rx, tx};
    return info;
}

Result<NetworkSample> sample(std::chrono::seconds stamp, std::vector<NetworkInterfaceInfo> rows)
{
    return Result<NetworkSample>::success({std::move(rows), std::chrono::steady_clock::time_point{stamp}});
}

} // namespace

TEST_CASE("Network rates match an interface across reordered snapshots")
{
    NetworkTable table;
    table.update(sample(1s, {interface("2", "wlan0", 10, 20), interface("1", "eth0", 100, 200)}));
    REQUIRE(table.loaded());
    REQUIRE(table.rows().size() == 2);
    CHECK(table.rows()[0].name == "eth0");
    CHECK_FALSE(table.rates()[0].receive_bytes_per_second);

    table.update(sample(3s, {interface("1", "eth0", 102, 200), interface("2", "wlan0", 8, std::nullopt)}));
    CHECK(table.rates()[0].receive_bytes_per_second == 1.0);
    CHECK(table.rates()[0].transmit_bytes_per_second == 0.0);
    CHECK_FALSE(table.rates()[1].receive_bytes_per_second);
    CHECK_FALSE(table.rates()[1].transmit_bytes_per_second);

    table.update(sample(4s, {interface("1", "renamed", 112, 210)}));
    REQUIRE(table.rows().size() == 1);
    CHECK_FALSE(table.rates()[0].receive_bytes_per_second);
}

TEST_CASE("Network errors preserve rows and invalidate the rate baseline")
{
    NetworkTable table;
    table.update(Result<NetworkSample>::failure({ErrorCode::unsupported, {}}));
    REQUIRE(table.error());
    CHECK(table.error()->code == ErrorCode::unsupported);
    CHECK_FALSE(table.loaded());

    table.update(sample(1s, {interface("1", "eth0", 10, 20)}));
    table.update(sample(2s, {interface("1", "eth0", 11, 22)}));
    CHECK(table.rates()[0].receive_bytes_per_second == 1.0);

    table.update(Result<NetworkSample>::failure({ErrorCode::permission_denied, {}}));
    REQUIRE(table.error());
    REQUIRE(table.rows().size() == 1);
    CHECK(table.rows()[0].name == "eth0");
    CHECK_FALSE(table.rates()[0].receive_bytes_per_second);

    table.update(sample(4s, {interface("1", "eth0", 13, 24)}));
    CHECK_FALSE(table.error());
    CHECK_FALSE(table.rates()[0].receive_bytes_per_second);
    table.update(sample(4s, {interface("1", "eth0", 14, 25)}));
    CHECK_FALSE(table.rates()[0].receive_bytes_per_second);

    table.update(sample(5s, {}));
    CHECK(table.loaded());
    CHECK(table.rows().empty());
}

TEST_CASE("New Task groups quoted arguments without interpreting shell syntax")
{
    const auto args = launch_arguments(R"("C:\Program Files\app.exe" --name "two words" "" & $(sample))");
    REQUIRE(args);
    CHECK(*args == std::vector<std::string>{
        R"(C:\Program Files\app.exe)", "--name", "two words", "", "&", "$(sample)"
    });
    CHECK_FALSE(launch_arguments(R"("unfinished argument)"));
    CHECK_FALSE(launch_arguments("   "));
}

TEST_CASE("New Task encodes local paths for their system file handlers")
{
    CHECK(local_file_uri("/tmp/my file#.txt") == "file:///tmp/my%20file%23.txt");
    CHECK(local_file_uri("C:/A&B/test.txt") == "file:///C:/A%26B/test.txt");
    CHECK(local_file_uri("//server/share/display.png") == "file://server/share/display.png");
}

TEST_CASE("Process tree uses verified descendants and orders them before the root")
{
    const auto row = [](std::uint32_t pid, std::uint32_t parent, std::uint64_t generation, bool verified = true) {
        Process process{};
        process.pid = pid;
        process.parent_pid = parent;
        process.started = generation;
        process.has_identity = verified;
        return process;
    };
    const Process processes[] = {row(4, 3, 5), row(2, 1, 2), row(3, 2, 4), row(5, 2, 1),
                                 row(6, 2, 2), row(7, 2, 9, false)};
    const auto plan = process_tree({2, 2}, processes);
    REQUIRE(plan.size() == 3);
    CHECK(plan[0].same_instance({4, 5}));
    CHECK(plan[1].same_instance({3, 4}));
    CHECK(plan[2].same_instance({2, 2}));
    CHECK(process_tree({2, 3}, processes).empty());
}

TEST_CASE("Explicit UI themes override the SDL system theme")
{
    using opentaskman::gui::Theme;
    using opentaskman::gui::theme_color;
    using opentaskman::gui::use_dark_theme;
    CHECK(use_dark_theme(Theme::system, true));
    CHECK_FALSE(use_dark_theme(Theme::system, false));
    CHECK(use_dark_theme(Theme::dark, false));
    CHECK_FALSE(use_dark_theme(Theme::light, true));
    CHECK(theme_color(0xffffff, true) != 0xffffff);
    CHECK(theme_color(0xffffff, true, true) == 0xffffff);
    CHECK(theme_color(0x151515, false) == 0x151515);
    CHECK(theme_color(0x00ff00, true) == 0x00ff00);
}

TEST_CASE("Window tiling covers the work area and cascade stays inside it")
{
    const WindowRect area{30, 40, 1001, 751};
    for (const auto layout : {APPLICATION_TILE_HORIZONTAL, APPLICATION_TILE_VERTICAL}) {
        auto edge = layout == APPLICATION_TILE_HORIZONTAL ? area.y : area.x;
        for (size_t i = 0; i < 3; ++i) {
            const auto part = window_layout_rect(area, i, 3, layout);
            if (layout == APPLICATION_TILE_HORIZONTAL) {
                CHECK(part.x == area.x);
                CHECK(part.width == area.width);
                CHECK(part.y == edge);
                edge += part.height;
            } else {
                CHECK(part.y == area.y);
                CHECK(part.height == area.height);
                CHECK(part.x == edge);
                edge += part.width;
            }
        }
        CHECK(edge == (layout == APPLICATION_TILE_HORIZONTAL ? area.y + area.height : area.x + area.width));
    }
    const auto first = window_layout_rect(area, 0, 3, APPLICATION_CASCADE);
    const auto last = window_layout_rect(area, 2, 3, APPLICATION_CASCADE);
    CHECK(first.x < last.x);
    CHECK(first.y < last.y);
    CHECK(last.x + last.width == area.x + area.width);
    CHECK(last.y + last.height == area.y + area.height);
    CHECK(window_layout_rect(area, 0, 1, APPLICATION_CASCADE).width == area.width);
}

TEST_CASE("Byte formatting scales across memory units and preserves unknown data")
{
    char output[32];
    using opentaskman::gui::format_bytes;
    const auto formatted = [&](std::optional<double> bytes) {
        format_bytes(output, sizeof(output), bytes);
        return std::string(output);
    };
    CHECK(formatted(std::nullopt) == "—");
    CHECK(formatted(0) == "0 B");
    CHECK(formatted(1023) == "1023 B");
    CHECK(formatted(1024) == "1.0 KiB");
    CHECK(formatted(16 * 1024 * 1024) == "16.0 MiB");
    CHECK(formatted(1.5 * 1024 * 1024 * 1024) == "1.5 GiB");
    CHECK(formatted(2.0 * 1024 * 1024 * 1024 * 1024) == "2.0 TiB");
}

TEST_CASE("Wine process mapping requires the Unix PID, a valid snapshot and a matching helper")
{
    using namespace opentaskman::platform::wine_bridge;
    const ProcessRow helper{100, 2, 1, 0, 60, 0, 0, 0, 800};
    const ProcessRow target{12345, 0, 0, 0, 96, 0, 0, 0, 900};
    std::array<std::byte, 128> table{};
    std::memcpy(table.data(), &helper, sizeof(helper));
    std::memcpy(table.data() + 88, &target, sizeof(target));
    const auto found = match_process(table, 2, 900, 60);
    REQUIRE(found);
    CHECK(found->pid == 96);
    CHECK(found->started == 12345);
    CHECK_FALSE(match_process(table, 2, 800, 60));
    CHECK_FALSE(match_process(table, 2, 900, 61));
    CHECK_FALSE(match_process(table, 2, 901, 60));
    CHECK_FALSE(match_process(std::span(table).first(127), 2, 900, 60));
    CHECK_FALSE(list_request("99.0"));
}
