#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace opentaskman::gui {

/** Separates arguments on whitespace outside double quotes. Quoting groups text;
 *  backslashes and shell metacharacters are passed literally.
 */
[[nodiscard]] std::optional<std::vector<std::string>> launch_arguments(std::string_view input);

/** Encodes an absolute, slash-delimited local path for SDL_OpenURL. */
[[nodiscard]] std::string local_file_uri(std::string_view path);

} // namespace opentaskman::gui
