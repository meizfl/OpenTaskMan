#include "snapshot_worker.hpp"

#include <cstdio>
#include <exception>
#include <utility>

namespace opentaskman::gui {

CollectedSnapshot::~CollectedSnapshot()
{
    snapshot_free(&system);
    if (applications)
        applications_free(&*applications);
}

SnapshotWorker::SnapshotWorker(Collect collect)
    : collect_(std::move(collect)), thread_([this] { run(); })
{
}

SnapshotWorker::~SnapshotWorker()
{
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    ready_.notify_all();
    thread_.join();
}

void SnapshotWorker::request(Views views)
{
    {
        const std::lock_guard lock(mutex_);
        pending_ = views;
    }
    ready_.notify_all();
}

std::unique_ptr<CollectedSnapshot> SnapshotWorker::take()
{
    const std::lock_guard lock(mutex_);
    return std::move(complete_);
}

std::unique_ptr<CollectedSnapshot> SnapshotWorker::wait_next(std::chrono::milliseconds timeout)
{
    std::unique_lock lock(mutex_);
    ready_.wait_for(lock, timeout, [this] { return complete_ || stopping_; });
    return std::move(complete_);
}

void SnapshotWorker::run()
{
    while (true) {
        Views views;
        {
            std::unique_lock lock(mutex_);
            ready_.wait(lock, [this] { return pending_ || stopping_; });
            if (stopping_)
                return;
            views = *pending_;
            pending_.reset();
        }

        auto report = std::make_unique<CollectedSnapshot>();
        report->captured_at = std::chrono::steady_clock::now();
        report->interval = views.interval;
        try {
            collect_(views, *report);
        } catch (const std::exception& error) {
            report->system_ok = false;
            std::snprintf(report->system.error, sizeof(report->system.error), "%s", error.what());
        }

        {
            const std::lock_guard lock(mutex_);
            // Release old arrays after leaving the mutex.
            complete_.swap(report);
        }
        ready_.notify_all();
    }
}

} // namespace opentaskman::gui
