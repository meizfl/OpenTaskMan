#include "opentaskman/core/providers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <memory>
#include <type_traits>
#include <utility>

using namespace opentaskman::core;

TEST_CASE("Results distinguish success, absence and explicit failures")
{
    auto value = Result<std::optional<int>>::success(std::nullopt);
    REQUIRE(value);
    REQUIRE(value.value());
    CHECK_FALSE(value.value()->has_value());
    CHECK(value.error() == nullptr);

    const auto native = std::make_error_code(std::errc::permission_denied);
    auto denied = Result<std::optional<int>>::failure({ErrorCode::permission_denied, "read", native});
    CHECK_FALSE(denied);
    CHECK(denied.value() == nullptr);
    REQUIRE(denied.error());
    CHECK(denied.error()->code == ErrorCode::permission_denied);
    CHECK(denied.error()->detail == "read");
    CHECK(denied.error()->native_error == native);

    value = denied;
    REQUIRE(value.error());
    CHECK(value.error()->code == ErrorCode::permission_denied);
}

TEST_CASE("Results carry move-only values and requests with no success payload")
{
    auto value = Result<std::unique_ptr<int>>::success(std::make_unique<int>(7));
    REQUIRE(value.value());
    const auto moved = std::move(*value.value());
    REQUIRE(moved);
    CHECK(*moved == 7);

    const auto accepted = Result<void>::success();
    CHECK(accepted);
    CHECK(accepted.error() == nullptr);
    const auto gone = Result<void>::failure({ErrorCode::process_exited, {}});
    CHECK_FALSE(gone);
    REQUIRE(gone.error());
    CHECK(gone.error()->code == ErrorCode::process_exited);
}

TEST_CASE("A process cannot be identified by PID alone")
{
    const ProcessId original{48, 0};
    const ProcessId reused{48, 1};
    const ProcessId missing{48};
    CHECK(original.same_instance(ProcessId{48, 0}));
    CHECK_FALSE(original.same_instance(reused));
    CHECK_FALSE(original.same_instance(ProcessId{49, 0}));
    CHECK_FALSE(original.same_instance(missing));
    CHECK_FALSE(missing.same_instance(missing));
}

TEST_CASE("Missing resource fields are distinct from measured zero")
{
    ProcessInfo process{{48}, "worker"};
    CHECK_FALSE(process.resident_memory_bytes.has_value());
    CHECK_FALSE(process.thread_count.has_value());
    process.cpu_usage_percent = 0.0;
    REQUIRE(process.cpu_usage_percent.has_value());
    CHECK(*process.cpu_usage_percent == 0.0);
    process.cpu_usage_percent = 250.0;
    CHECK(*process.cpu_usage_percent == 250.0);

    NetworkInterfaceInfo interface{"7", "eth0"};
    CHECK_FALSE(interface.addresses.has_value());
    interface.addresses.emplace();
    REQUIRE(interface.addresses.has_value());
    CHECK(interface.addresses->empty());
    CHECK_FALSE(interface.operational.has_value());
    interface.operational = false;
    REQUIRE(interface.operational.has_value());
    CHECK_FALSE(*interface.operational);
}

TEST_CASE("Capabilities describe each feature and can vary by process")
{
    CapabilitySet system;
    for (std::size_t i = 0; i < static_cast<std::size_t>(Capability::count); ++i)
        CHECK(system.get(static_cast<Capability>(i)) == CapabilityStatus::unknown);
    system.set(Capability::terminate_process, CapabilityStatus::available);
    system.set(Capability::read_load_average, CapabilityStatus::unsupported);

    auto process = system;
    process.set(Capability::terminate_process, CapabilityStatus::permission_denied);
    process.set(Capability::read_process_cpu, CapabilityStatus::temporarily_unavailable);
    CHECK(system.get(Capability::terminate_process) == CapabilityStatus::available);
    CHECK(process.get(Capability::terminate_process) == CapabilityStatus::permission_denied);
    CHECK(process.get(Capability::read_load_average) == CapabilityStatus::unsupported);
    CHECK(process.get(Capability::read_process_cpu) == CapabilityStatus::temporarily_unavailable);
    CHECK(process.get(Capability::set_process_priority) == CapabilityStatus::unknown);
}

namespace {

class ProcessFixture final : public IProcessProvider, public IProcessController {
public:
    Result<Sample<std::vector<ProcessInfo>>> list_processes() override
    {
        return Result<Sample<std::vector<ProcessInfo>>>::success({{process_}, {}});
    }

    Result<Sample<ProcessInfo>> get_process(ProcessId id) override
    {
        if (id.pid != process_.id.pid)
            return Result<Sample<ProcessInfo>>::failure({ErrorCode::process_exited, {}});
        if (id.generation && !id.same_instance(process_.id))
            return Result<Sample<ProcessInfo>>::failure({ErrorCode::identity_mismatch, {}});
        return Result<Sample<ProcessInfo>>::success({process_, {}});
    }

    Result<void> terminate(ProcessId id) override
    {
        if (!id.generation)
            return Result<void>::failure({ErrorCode::invalid_argument, {}});
        if (!id.same_instance(process_.id))
            return Result<void>::failure({ErrorCode::identity_mismatch, {}});
        return Result<void>::failure({ErrorCode::permission_denied, {}});
    }

    Result<void> set_priority(ProcessId, ProcessPriority) override
    {
        return Result<void>::failure({ErrorCode::unsupported, {}});
    }

private:
    ProcessInfo process_{{48, 5}, "worker"};
};

static_assert(std::has_virtual_destructor_v<ISystemMetricsProvider>);
static_assert(std::has_virtual_destructor_v<INetworkProvider>);
static_assert(std::has_virtual_destructor_v<IUserSessionProvider>);
static_assert(std::has_virtual_destructor_v<ICapabilityProvider>);
}

TEST_CASE("Read and control clients handle provider results independently")
{
    ProcessFixture fixture;
    IProcessProvider& reader = fixture;
    IProcessController& controller = fixture;
    const auto snapshot = reader.list_processes();
    REQUIRE(snapshot);
    REQUIRE(snapshot.value()->data.size() == 1);
    const auto id = snapshot.value()->data.front().id;
    REQUIRE(reader.get_process(id));
    REQUIRE(reader.get_process(ProcessId{id.pid}));

    const auto gone = reader.get_process({49});
    REQUIRE(gone.error());
    CHECK(gone.error()->code == ErrorCode::process_exited);

    const std::array cases = {
        std::pair{ProcessId{48}, ErrorCode::invalid_argument},
        std::pair{ProcessId{48, 3}, ErrorCode::identity_mismatch},
        std::pair{id, ErrorCode::permission_denied}
    };
    for (const auto& [target, expected] : cases) {
        const auto result = controller.terminate(target);
        REQUIRE(result.error());
        CHECK(result.error()->code == expected);
    }
    const auto priority = controller.set_priority(id, ProcessPriority::high);
    REQUIRE(priority.error());
    CHECK(priority.error()->code == ErrorCode::unsupported);
}
