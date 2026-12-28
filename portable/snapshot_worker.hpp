#pragma once

#include "applications.h"
#include "process.h"
#include "performance_history.hpp"
#include "host_info.hpp"
#include "native_sessions.hpp"
#include "native_services.hpp"
#include "opentaskman/core/providers.hpp"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace opentaskman::gui {

using NetworkSample = core::Sample<std::vector<core::NetworkInterfaceInfo>>;

struct Views {
    bool applications{};
    bool networking{};
    std::chrono::milliseconds interval{1000};
    bool sessions{};
    bool services{};
};

/** Single-owner snapshot. Ownership of arrays can be transferred by exchanging them
 *  with an empty structure. No platform handles are published to the GUI.
 */
struct CollectedSnapshot {
    CollectedSnapshot() = default;
    ~CollectedSnapshot();
    CollectedSnapshot(const CollectedSnapshot&) = delete;
    CollectedSnapshot& operator=(const CollectedSnapshot&) = delete;

    Snapshot system{};
    bool system_ok{};
    std::chrono::steady_clock::time_point captured_at{};
    std::chrono::milliseconds interval{1000};
    PerformanceSample performance;
    std::optional<HostInfo> host;
    std::optional<ApplicationList> applications{};
    std::optional<core::Result<NetworkSample>> network{};
    std::optional<core::Result<platform::SessionSample>> sessions{};
    std::optional<platform::Services> services;
};

/** Runs one collection at a time. Keeps only the newest pending request and
 *  completed report. The collector must not call video/UI APIs.
 */
class SnapshotWorker {
public:
    using Collect = std::function<void(Views, CollectedSnapshot&)>;

    explicit SnapshotWorker(Collect collect);
    ~SnapshotWorker();
    SnapshotWorker(const SnapshotWorker&) = delete;
    SnapshotWorker& operator=(const SnapshotWorker&) = delete;

    void request(Views views);
    /** Returns immediately, including when a collector is blocked. */
    [[nodiscard]] std::unique_ptr<CollectedSnapshot> take();
    /** Used by headless checks. The interactive event loop always uses take(). */
    [[nodiscard]] std::unique_ptr<CollectedSnapshot> wait_next(std::chrono::milliseconds timeout);

private:
    void run();

    Collect collect_;
    std::mutex mutex_;
    std::condition_variable ready_;
    std::optional<Views> pending_;
    std::unique_ptr<CollectedSnapshot> complete_;
    bool stopping_{};
    std::thread thread_;
};

/** Collects platform snapshots. Absent optional sections were not requested. */
SnapshotWorker::Collect make_system_collector();

} // namespace opentaskman::gui
