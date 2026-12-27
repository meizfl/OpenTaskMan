#include "reading.hpp"

#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace opentaskman::linux_backend {

core::Error io_error(std::string detail, int error, bool process)
{
    auto code = core::ErrorCode::system_failure;
    switch (error) {
    case EACCES:
    case EPERM: code = core::ErrorCode::permission_denied; break;
    case ENOENT:
    case ESRCH: code = process ? core::ErrorCode::process_exited : core::ErrorCode::temporarily_unavailable; break;
    case EAGAIN: code = core::ErrorCode::temporarily_unavailable; break;
    }
    return {code, std::move(detail), {error, std::generic_category()}};
}

core::Result<std::string> read_file(int directory, const char* path)
{
    using Result = core::Result<std::string>;
    const int fd = openat(directory, path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return Result::failure(io_error(path, errno));
    struct File { int fd; ~File() { close(fd); } } file{fd};
    std::string content;
    char buffer[8192];
    int error = 0;
    for (;;) {
        const auto count = read(file.fd, buffer, sizeof(buffer));
        if (count > 0) {
            content.append(buffer, static_cast<std::size_t>(count));
            if (content.size() > 4 * 1024 * 1024) {
                error = EFBIG;
                break;
            }
        } else if (!count) {
            break;
        } else if (errno != EINTR) {
            error = errno;
            break;
        }
    }
    if (error)
        return Result::failure(io_error(path, error));
    return Result::success(std::move(content));
}

std::string utf8(std::string_view input)
{
    std::string result;
    while (!input.empty()) {
        const auto lead = static_cast<unsigned char>(input.front());
        std::size_t length = lead < 0x80 ? 1 : lead >= 0xc2 && lead <= 0xdf ? 2 :
                             lead >= 0xe0 && lead <= 0xef ? 3 :
                             lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
        bool valid = length && length <= input.size();
        for (std::size_t i = 1; valid && i < length; ++i) {
            const auto byte = static_cast<unsigned char>(input[i]);
            valid = (byte & 0xc0) == 0x80;
            if (i == 1)
                valid = valid && !(lead == 0xe0 && byte < 0xa0) && !(lead == 0xed && byte >= 0xa0) &&
                        !(lead == 0xf0 && byte < 0x90) && !(lead == 0xf4 && byte >= 0x90);
        }
        if (valid) {
            result.append(input.substr(0, length));
            input.remove_prefix(length);
        } else {
            result.append("\xef\xbf\xbd");
            input.remove_prefix(1);
        }
    }
    return result;
}

} // namespace opentaskman::linux_backend
