#include "process_tree.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace opentaskman::gui {

std::vector<core::ProcessId> process_tree(core::ProcessId root, std::span<const Process> processes)
{
    if (!root.generation)
        return {};
    std::unordered_multimap<std::uint32_t, const Process*> children;
    bool found = false;
    for (const auto& process : processes) {
        if (!process.has_identity || !process.pid)
            continue;
        found |= root.same_instance({process.pid, process.started});
        if (process.parent_pid)
            children.emplace(process.parent_pid, &process);
    }
    if (!found)
        return {};
    std::vector<core::ProcessId> plan{root};
    std::unordered_set<std::uint64_t> seen{root.pid};
    for (std::size_t i = 0; i < plan.size(); ++i) {
        const auto parent = plan[i];
        const auto [begin, end] = children.equal_range(static_cast<std::uint32_t>(parent.pid));
        for (auto item = begin; item != end; ++item) {
            const auto& child = *item->second;
            // Equal creation tokens can be ambiguous, especially with procfs clock ticks.
            if (child.started > *parent.generation && seen.insert(child.pid).second)
                plan.push_back({child.pid, child.started});
        }
    }
    std::reverse(plan.begin(), plan.end());
    return plan;
}

}
