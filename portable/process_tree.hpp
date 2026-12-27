#pragma once

#include "process.h"
#include "opentaskman/core/models.hpp"

#include <span>

namespace opentaskman::gui {

/** Builds a leaf-first plan from a single snapshot. Only verified generations
 *  with an unambiguous parent age are included. An empty plan means no root.
 */
std::vector<core::ProcessId> process_tree(core::ProcessId root, std::span<const Process> processes);

}
