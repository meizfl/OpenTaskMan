#include "launch_command.hpp"

#include <utility>

namespace opentaskman::gui {

std::optional<std::vector<std::string>> launch_arguments(std::string_view input)
{
    std::vector<std::string> arguments;
    std::string argument;
    bool quoted = false, started = false;
    for (const char c : input) {
        if (c == '"') {
            quoted = !quoted;
            started = true;
        } else if (!quoted && (c == ' ' || c == '\t')) {
            if (started)
                arguments.push_back(std::exchange(argument, {}));
            started = false;
        } else {
            argument.push_back(c);
            started = true;
        }
    }
    if (quoted)
        return std::nullopt;
    if (started)
        arguments.push_back(std::move(argument));
    if (arguments.empty() || arguments.front().empty())
        return std::nullopt;
    return arguments;
}

std::string local_file_uri(std::string_view path)
{
    std::string result = path.starts_with("//") ? "file:" : path.starts_with('/') ? "file://" : "file:///";
    for (const unsigned char c : path) {
        const bool ordinary = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                              (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                              c == '_' || c == '~' || c == '/' || c == ':';
        if (ordinary)
            result.push_back(static_cast<char>(c));
        else {
            static constexpr char hex[] = "0123456789ABCDEF";
            result.push_back('%');
            result.push_back(hex[c >> 4]);
            result.push_back(hex[c & 15]);
        }
    }
    return result;
}

} // namespace opentaskman::gui
