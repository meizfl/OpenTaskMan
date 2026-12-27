#include "native_network.hpp"

#include <catch2/catch_test_macros.hpp>
#include <set>

TEST_CASE("The native network provider reports identified interfaces and traffic counters")
{
    opentaskman::platform::NetworkProvider provider;
    const auto sample = provider.list_interfaces();
    if (sample.error())
        INFO(sample.error()->detail);
    REQUIRE(sample);
    const auto& rows = sample.value()->data;
    REQUIRE_FALSE(rows.empty());

    std::set<std::string> ids;
    bool traffic = false;
    bool address = false;
    for (const auto& row : rows) {
        CHECK_FALSE(row.name.empty());
        CHECK_FALSE(row.id.empty());
        CHECK(ids.insert(row.id).second);
        traffic |= row.counters && row.counters->received_bytes && row.counters->transmitted_bytes;
        if (row.addresses) {
            for (const auto& entry : *row.addresses) {
                address = true;
                CHECK_FALSE(entry.address.empty());
                if (entry.prefix_length)
                    CHECK(*entry.prefix_length <= 128);
            }
        }
    }
    CHECK(traffic);
    CHECK(address);
}
