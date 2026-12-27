#pragma once

#include "opentaskman/core/models.hpp"
#include "opentaskman/core/result.hpp"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace opentaskman::linux_backend {

core::Error io_error(std::string detail, int error, bool process = false);
core::Result<std::string> read_file(int directory, const char* path);
std::optional<std::chrono::nanoseconds> tick_duration(std::uint64_t ticks, long frequency);
std::string utf8(std::string_view input);

template<class T>
using Reading = core::Result<core::Sample<T>>;

template<class T>
Reading<T> measured(T value)
{
    return Reading<T>::success({std::move(value), std::chrono::steady_clock::now()});
}

inline std::string_view next_line(std::string_view& input)
{
    const auto end = input.find('\n');
    const auto line = input.substr(0, end);
    input.remove_prefix(end == input.npos ? input.size() : end + 1);
    return line;
}

inline std::string_view word(std::string_view& input)
{
    const auto first = input.find_first_not_of(" \t\r\n");
    if (first == input.npos) {
        input = {};
        return {};
    }
    input.remove_prefix(first);
    const auto token = input.substr(0, input.find_first_of(" \t\r\n"));
    input.remove_prefix(token.size());
    return token;
}

template<class T = std::uint64_t>
std::optional<T> number(std::string_view token)
{
    if (token.empty())
        return std::nullopt;
    T value{};
    const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
    if (error != std::errc{} || end != token.data() + token.size())
        return std::nullopt;
    return value;
}

} // namespace opentaskman::linux_backend
