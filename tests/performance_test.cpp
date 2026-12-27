#include "cpu_history_layout.hpp"
#include "performance_history.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace opentaskman::gui;
using namespace std::chrono_literals;

namespace {

constexpr auto epoch = std::chrono::steady_clock::time_point{};
constexpr auto time_at(std::chrono::milliseconds duration) { return epoch + duration; }

PerformanceSample sample(std::uint64_t total, std::uint64_t idle)
{
    PerformanceSample reading;
    reading.cpu.counters = CpuCounters{total, idle};
    return reading;
}

} // namespace

TEST_CASE("Performance derives CPU from cumulative counters and preserves measured zero")
{
    PerformanceHistory history;
    auto first = sample(1000, 500);
    first.memory.physical_total_bytes = 128;
    first.memory.physical_used_bytes = 0;
    first.swap.total_bytes = 0;
    first.swap.used_bytes = 0;
    history.append(first, time_at(1s), 1s);
    REQUIRE(history.points().size() == 1);
    CHECK_FALSE(history.points().back().cpu);
    CHECK(history.points().back().memory == 0);
    CHECK(history.latest().swap.total_bytes == 0);
    CHECK(history.latest().swap.used_bytes == 0);

    auto second = sample(1100, 525);
    second.memory.physical_total_bytes = 128;
    second.memory.physical_used_bytes = 32;
    history.append(second, time_at(2s), 1s);
    CHECK(history.points().back().cpu == 75);
    CHECK(history.points().back().memory == 25);

    history.append(sample(1200, 625), time_at(3s), 1s);
    CHECK(history.points().back().cpu == 0);
    CHECK_FALSE(history.points().back().memory);
    CHECK_FALSE(history.latest().swap.total_bytes);
}

TEST_CASE("Missing and regressed readings produce gaps and reset the CPU baseline")
{
    PerformanceHistory history;
    history.append(sample(1000, 500), time_at(1s), 1s);
    history.append(sample(900, 450), time_at(2s), 1s);
    CHECK_FALSE(history.points().back().cpu);
    history.append({}, time_at(3s), 1s);
    history.append(sample(2000, 1000), time_at(4s), 1s);
    CHECK_FALSE(history.points().back().cpu);
    history.append(sample(2100, 1200), time_at(5s), 1s);
    CHECK_FALSE(history.points().back().cpu);

    auto invalid = sample(2200, 1200);
    invalid.memory.physical_total_bytes = 1024;
    invalid.memory.physical_used_bytes = 2048;
    history.append(invalid, time_at(6s), 1s);
    CHECK(history.points().back().cpu == 100);
    CHECK_FALSE(history.points().back().memory);
}

TEST_CASE("Logical CPU histories are independent and accept processed platform rates")
{
    PerformanceHistory history;
    auto first = sample(1000, 500);
    first.cores.emplace()[7].counters = CpuCounters{100, 50};
    // Inserting into the engaged optional keeps both logical CPU IDs.
    (*first.cores)[2].counters = CpuCounters{100, 10};
    history.append(first, time_at(1s), 500ms);
    CHECK(history.core_ids() == std::vector<std::uint32_t>{2, 7});
    CHECK_FALSE(history.points().back().cores.at(7));

    auto second = sample(1200, 600);
    second.cores.emplace()[7].counters = CpuCounters{200, 75};
    (*second.cores)[2].counters = CpuCounters{200, 60};
    history.append(second, time_at(2s), 500ms);
    CHECK(history.points().back().cores.at(2) == 50);
    CHECK(history.points().back().cores.at(7) == 75);

    history.append({}, time_at(3s), 500ms);
    CHECK(history.core_ids() == std::vector<std::uint32_t>{2, 7});
    CHECK(history.points().back().cores.empty());

    PerformanceSample processed;
    processed.cpu.percent = 50;
    processed.cores.emplace()[8].percent = 13.5;
    (*processed.cores)[9].percent = 101;
    history.append(processed, time_at(4s), 1s);
    CHECK(history.core_ids() == std::vector<std::uint32_t>{8, 9});
    CHECK(history.points().back().cpu == 50);
    CHECK(history.points().back().cores.at(8) == 13.5);
    CHECK_FALSE(history.points().back().cores.at(9));
}

TEST_CASE("Performance history is bounded and keeps collection times")
{
    PerformanceHistory history;
    for (std::size_t i = 0; i < PerformanceHistory::capacity + 10; ++i) {
        const auto time = std::chrono::seconds{i * 2};
        history.append({}, epoch + time, 2s);
    }
    REQUIRE(history.points().size() == PerformanceHistory::capacity);
    CHECK(history.points().front().at == time_at(20s));
    CHECK(history.points().back().interval == 2s);
    const auto latest = history.points().back().at;
    history.append(sample(5000, 1200), latest - 1s, 500ms);
    CHECK(history.points().back().at == latest);
    CHECK_FALSE(history.latest().cpu.counters);
}

TEST_CASE("Refresh rate takes effect and paused or missed ticks do not queue requests")
{
    RefreshSchedule refresh{epoch};
    CHECK(refresh.rate() == RefreshRate::normal);
    CHECK_FALSE(refresh.due(time_at(999ms)));
    CHECK(refresh.due(time_at(1s)));
    CHECK_FALSE(refresh.due(time_at(1s)));

    refresh.set_rate(RefreshRate::fast, time_at(1100ms));
    CHECK_FALSE(refresh.due(time_at(1599ms)));
    CHECK(refresh.due(time_at(1600ms)));
    CHECK(refresh.due(time_at(20s)));
    CHECK_FALSE(refresh.due(time_at(20s)));

    refresh.set_paused(true, time_at(21s));
    CHECK(refresh.paused());
    refresh.set_rate(RefreshRate::very_slow, time_at(22s));
    CHECK_FALSE(refresh.due(time_at(30s)));
    refresh.set_paused(false, time_at(30s));
    CHECK_FALSE(refresh.due(time_at(34999ms)));
    CHECK(refresh.due(time_at(35s)));
}

TEST_CASE("Kernel CPU history is independent of total usage and preserves missing samples")
{
    PerformanceHistory history;
    auto first = sample(100, 40);
    first.cpu.counters->kernel_busy = 20;
    first.cores.emplace()[2].counters = CpuCounters{50, 20, 10};
    history.append(first, time_at(1s), 1s);
    CHECK_FALSE(history.points().back().cpu_kernel);

    auto second = sample(200, 80);
    second.cpu.counters->kernel_busy = 30;
    second.cores.emplace()[2].counters = CpuCounters{100, 40, 15};
    history.append(second, time_at(2s), 1s);
    CHECK(history.points().back().cpu == 60.0);
    CHECK(history.points().back().cpu_kernel == 10.0);
    CHECK(history.points().back().core_kernels.at(2) == 10.0);

    auto invalid = sample(300, 120);
    invalid.cpu.counters->kernel_busy = 25;
    invalid.cores.emplace()[2].percent = 20;
    invalid.cores->at(2).kernel_percent = 40;
    history.append(invalid, time_at(3s), 1s);
    CHECK_FALSE(history.points().back().cpu_kernel);
    CHECK_FALSE(history.points().back().core_kernels.at(2));
}

TEST_CASE("CPU history wraps to as many rows as the window can fit")
{
    const auto one_row = cpu_history_layout(700, 422, 4);
    CHECK(one_row.columns == 4);
    CHECK(one_row.rows == 1);
    CHECK(one_row.last_scroll_row() == 0);

    const auto two_rows = cpu_history_layout(700, 422, 16);
    CHECK(two_rows.columns == 9);
    CHECK(two_rows.rows == 2);
    CHECK(two_rows.last_scroll_row() == 0);

    const auto many_rows = cpu_history_layout(420, 470, 64);
    CHECK(many_rows.columns == 4);
    CHECK(many_rows.rows >= 3);
    CHECK(many_rows.last_scroll_row() + many_rows.rows == 16);
    CHECK(470 - 275 - many_rows.cpu_height >= 46);

    const auto small = cpu_history_layout(370, 370, 64);
    CHECK(small.rows == 1);
    CHECK(small.last_scroll_row() > 0);
    CHECK(370 - 275 - small.cpu_height >= 46);
}
