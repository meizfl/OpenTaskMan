#pragma once

#include <cstddef>
#include <cstdio>
#include <iterator>
#include <optional>

namespace opentaskman::gui {

inline void format_bytes(char* output, std::size_t size, std::optional<double> bytes, bool rate = false)
{
    if (!bytes) {
        std::snprintf(output, size, "—");
        return;
    }
    static constexpr const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
    std::size_t unit = 0;
    double value = *bytes;
    while (value >= 1024 && unit + 1 < std::size(units)) {
        value /= 1024;
        ++unit;
    }
    std::snprintf(output, size, unit ? "%.1f %s%s" : "%.0f %s%s",
                  value, units[unit], rate ? "/s" : "");
}

} // namespace opentaskman::gui
