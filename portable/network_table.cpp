#include "network_table.hpp"

#include <algorithm>
#include <utility>

namespace opentaskman::gui {

namespace {

std::optional<double> rate(std::optional<std::uint64_t> current,
                           std::optional<std::uint64_t> previous, double seconds)
{
    if (!current || !previous || *current < *previous || seconds <= 0)
        return std::nullopt;
    return static_cast<double>(*current - *previous) / seconds;
}

} // namespace

void NetworkTable::update(core::Result<NetworkSample> result)
{
    if (!result) {
        error_ = *result.error();
        std::fill(rates_.begin(), rates_.end(), InterfaceRates{});
        return;
    }

    auto& sample = *result.value();
    std::sort(sample.data.begin(), sample.data.end(), [](const auto& a, const auto& b) {
        return a.name < b.name || (a.name == b.name && a.id < b.id);
    });
    const double seconds =
        std::chrono::duration<double>(sample.captured_at - sample_.captured_at).count();
    std::vector<InterfaceRates> rates;
    rates.reserve(sample.data.size());
    for (const auto& row : sample.data) {
        InterfaceRates entry{};
        if (loaded_ && !error_ && row.counters) {
            const auto previous = std::find_if(sample_.data.begin(), sample_.data.end(), [&](const auto& candidate) {
                return !row.id.empty() && candidate.id == row.id && candidate.name == row.name;
            });
            if (previous != sample_.data.end() && previous->counters) {
                entry.receive_bytes_per_second =
                    rate(row.counters->received_bytes, previous->counters->received_bytes, seconds);
                entry.transmit_bytes_per_second =
                    rate(row.counters->transmitted_bytes, previous->counters->transmitted_bytes, seconds);
            }
        }
        rates.push_back(entry);
    }
    sample_ = std::move(sample);
    rates_ = std::move(rates);
    loaded_ = true;
    error_.reset();
}

} // namespace opentaskman::gui
