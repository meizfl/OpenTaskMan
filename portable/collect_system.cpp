#include "snapshot_worker.hpp"
#include "native_network.hpp"

#ifdef OPENTASKMAN_USE_LINUX_PROVIDER
#include "linux/provider.hpp"
#endif

namespace opentaskman::gui {

#ifdef _WIN32
std::function<void(PerformanceSample&)> make_windows_performance();
#elif defined(__APPLE__)
void read_macos_performance(PerformanceSample&);
#endif

SnapshotWorker::Collect make_system_collector()
{
#ifdef _WIN32
    return [performance = make_windows_performance(), first = true](Views views, CollectedSnapshot& output) mutable {
#else
    return [first = true](Views views, CollectedSnapshot& output) mutable {
#endif
        output.system_ok = system_snapshot(&output.system);
        if (first) {
            output.host = read_host_info();
            first = false;
        }
        if (output.system.memory_total)
            output.performance.memory.physical_total_bytes = output.system.memory_total;
        if (output.system.has_memory_used)
            output.performance.memory.physical_used_bytes = output.system.memory_used;
        if (output.system.cpu_total)
            output.performance.cpu.counters = CpuCounters{
                output.system.cpu_total, output.system.cpu_idle,
                output.system.has_cpu_kernel_busy ? std::optional{output.system.cpu_kernel_busy} : std::nullopt};

#ifdef OPENTASKMAN_USE_LINUX_PROVIDER
        linux_backend::Provider backend;
        core::ISystemMetricsProvider& metrics = backend;
        const auto cpu = metrics.get_cpu_info();
        if (cpu) {
            const auto& info = cpu.value()->data;
            const auto counters = [](const core::CpuTimes& times) {
                return CpuCounters{static_cast<std::uint64_t>(times.total.count()),
                                   static_cast<std::uint64_t>(times.idle.count()),
                                   times.kernel_busy ? std::optional{static_cast<std::uint64_t>(times.kernel_busy->count())}
                                                     : std::nullopt};
            };
            if (info.aggregate)
                output.performance.cpu.counters = counters(*info.aggregate);
            if (!info.cores.empty()) {
                auto& cores = output.performance.cores.emplace();
                for (const auto& core : info.cores) {
                    auto& reading = cores.try_emplace(core.id).first->second;
                    if (core.times)
                        reading.counters = counters(*core.times);
                }
            }
        }
        const auto swap = metrics.get_swap_info();
        if (swap)
            output.performance.swap = swap.value()->data;
#elif defined(_WIN32)
        performance(output.performance);
#elif defined(__APPLE__)
        read_macos_performance(output.performance);
#endif

        if (views.applications)
            applications_read(&output.applications.emplace());
        if (views.services)
            output.services = platform::list_services();
        if (views.sessions)
            output.sessions = platform::SessionProvider{}.list_sessions();
        if (views.networking) {
#ifdef OPENTASKMAN_USE_LINUX_PROVIDER
            core::INetworkProvider& provider = backend;
            output.network = provider.list_interfaces();
#elif defined(_WIN32) || defined(__APPLE__) || defined(OPENTASKMAN_BSD)
            platform::NetworkProvider provider;
            output.network = provider.list_interfaces();
#else
            output.network = core::Result<NetworkSample>::failure(
                {core::ErrorCode::unsupported, "Network statistics are unavailable on this platform."});
#endif
        }
    };
}

} // namespace opentaskman::gui
