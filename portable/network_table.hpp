#pragma once

#include "snapshot_worker.hpp"

namespace opentaskman::gui {

struct InterfaceRates {
    std::optional<double> receive_bytes_per_second;
    std::optional<double> transmit_bytes_per_second;
};

/** GUI-thread model for the latest network sample and derived counter rates.
 *  A failed refresh retains the rows but clears the displayed rates.
 */
class NetworkTable {
public:
    void update(core::Result<NetworkSample> result);
    [[nodiscard]] const std::vector<core::NetworkInterfaceInfo>& rows() const noexcept { return sample_.data; }
    [[nodiscard]] const std::vector<InterfaceRates>& rates() const noexcept { return rates_; }
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] const std::optional<core::Error>& error() const noexcept { return error_; }

private:
    bool loaded_{};
    NetworkSample sample_{};
    std::vector<InterfaceRates> rates_;
    std::optional<core::Error> error_;
};

} // namespace opentaskman::gui
