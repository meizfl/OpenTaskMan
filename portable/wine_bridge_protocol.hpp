#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace opentaskman::platform::wine_bridge {

// Wine's list_processes request numbers are private ABI. Only use verified versions.
inline std::optional<int> list_request(std::string_view version)
{
    if (version == "9.0.1") return 75;
    if (version == "12.0-rc1" || version == "12.0-rc2" || version == "12.0-rc3") return 78;
    const auto dot = version.find('.');
    if (dot == version.npos)
        return std::nullopt;
    unsigned major{}, minor{};
    const auto first = std::from_chars(version.data(), version.data() + dot, major);
    const auto second = std::from_chars(version.data() + dot + 1, version.data() + version.size(), minor);
    if (first.ec != std::errc{} || first.ptr != version.data() + dot ||
        second.ec != std::errc{} || second.ptr != version.data() + version.size())
        return std::nullopt;
    if (major == 9 && minor <= 22) return minor < 20 ? 75 : 76;
    if (major == 10 && minor <= 20) return 76;
    if (major == 11 && minor <= 23) return minor < 20 ? 76 : minor < 22 ? 77 : 78;
    return std::nullopt;
}

struct ProcessRow {
    std::uint64_t started;
    std::uint32_t name_bytes;
    std::int32_t threads, priority;
    std::uint32_t pid, parent, session;
    std::int32_t handles, unix_pid;
};
static_assert(sizeof(ProcessRow) == 40);

struct ProcessMatch {
    std::uint32_t pid;
    std::uint64_t started;
};

// Wine aligns the start of each process and its following thread records to 8 bytes.
inline std::optional<ProcessMatch> match_process(std::span<const std::byte> data, int count,
                                                 std::int32_t unix_pid, std::uint32_t helper_pid)
{
    constexpr auto align = [](std::size_t offset) { return (offset + 7) & ~std::size_t{7}; };
    std::optional<ProcessMatch> match;
    std::size_t offset = 0;
    bool helper_seen = false;
    for (int i = 0; i < count; ++i) {
        offset = align(offset);
        if (offset > data.size() || data.size() - offset < sizeof(ProcessRow))
            return std::nullopt;
        ProcessRow row{};
        std::memcpy(&row, data.data() + offset, sizeof(row));
        offset += sizeof(row);
        if (row.threads < 0 || row.name_bytes % 2 || row.name_bytes > data.size() - offset)
            return std::nullopt;
        offset = align(offset + row.name_bytes);
        constexpr std::size_t thread_size = 40;
        if (offset > data.size() || static_cast<std::size_t>(row.threads) > (data.size() - offset) / thread_size)
            return std::nullopt;
        offset += static_cast<std::size_t>(row.threads) * thread_size;
        helper_seen |= row.pid == helper_pid;
        if (row.unix_pid == unix_pid) {
            if (match || !row.pid || row.pid == helper_pid || !row.started)
                return std::nullopt;
            match = ProcessMatch{row.pid, row.started};
        }
    }
    return helper_seen && offset == data.size() ? match : std::nullopt;
}

} // namespace opentaskman::platform::wine_bridge
