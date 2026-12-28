#pragma once

#include <cstdint>
#include <sys/types.h>

namespace opentaskman::platform {

// Zero means the kernel did not provide a usable start time.
std::uint64_t bsd_process_start(pid_t pid);

} // namespace opentaskman::platform
