#include "performance_history.hpp"

#include <mach/mach.h>
#include <sys/sysctl.h>

namespace opentaskman::gui {

void read_macos_performance(PerformanceSample& sample)
{
    xsw_usage swap{};
    size_t size = sizeof(swap);
    if (sysctlbyname("vm.swapusage", &swap, &size, nullptr, 0) == 0 && size == sizeof(swap))
        sample.swap = {swap.xsu_total, swap.xsu_used};

    const auto host = mach_host_self();
    natural_t cpu_count = 0;
    mach_msg_type_number_t words = 0;
    processor_info_array_t info{};
    const auto result = host_processor_info(host, PROCESSOR_CPU_LOAD_INFO, &cpu_count, &info, &words);
    mach_port_deallocate(mach_task_self(), host);
    if (result != KERN_SUCCESS)
        return;
    struct Allocation {
        processor_info_array_t pointer;
        mach_msg_type_number_t count;
        ~Allocation()
        {
            vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(pointer),
                          static_cast<vm_size_t>(count) * sizeof(integer_t));
        }
    } allocation{info, words};
    if (!cpu_count || cpu_count > words / CPU_STATE_MAX)
        return;

    auto& cores = sample.cores.emplace();
    for (natural_t i = 0; i < cpu_count; ++i) {
        const auto* values = info + i * CPU_STATE_MAX;
        CpuCounters counters{.total = 0, .idle = static_cast<natural_t>(values[CPU_STATE_IDLE]),
                             .kernel_busy = static_cast<natural_t>(values[CPU_STATE_SYSTEM])};
        for (int state = 0; state < CPU_STATE_MAX; ++state)
            counters.total += static_cast<natural_t>(values[state]);
        cores[i].counters = counters;
    }
}

} // namespace opentaskman::gui
