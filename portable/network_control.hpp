#pragma once
#include "opentaskman/core/models.hpp"
#include "opentaskman/core/result.hpp"

namespace opentaskman::platform {
core::Result<void> set_interface_up(const core::NetworkInterfaceInfo& adapter, bool up);
}
