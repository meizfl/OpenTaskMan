#pragma once

#include <algorithm>

namespace opentaskman::gui {

struct CpuHistoryLayout {
    static constexpr int gap = 3;
    int columns;
    int rows;
    int total_rows;
    int cpu_height;

    [[nodiscard]] int last_scroll_row() const
    {
        return total_rows - rows;
    }
};

inline CpuHistoryLayout cpu_history_layout(int width, int height, int cores)
{
    constexpr int chart_overhead = 24;
    constexpr int min_chart_width = 55;
    constexpr int min_chart_height = 23;
    constexpr int min_memory_height = 46;
    const int available = height - 275;
    const int baseline = available / 2;
    const int columns = std::clamp((width - 169) / min_chart_width, 1, std::max(1, cores));
    const int total_rows = std::max(1, (cores + columns - 1) / columns);
    const int max_cpu_height = std::max(baseline, available - min_memory_height);
    const int row_stride = min_chart_height + CpuHistoryLayout::gap;
    const int rows = std::clamp((max_cpu_height - chart_overhead + CpuHistoryLayout::gap) / row_stride,
                                1, total_rows);
    const int cpu_height = std::max(baseline, chart_overhead + rows * row_stride - CpuHistoryLayout::gap);
    return {columns, rows, total_rows, cpu_height};
}

} // namespace opentaskman::gui
