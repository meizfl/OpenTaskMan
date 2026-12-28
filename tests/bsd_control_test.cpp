#include "bsd_identity.hpp"
#include "process_control.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cerrno>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

TEST_CASE("BSD process control checks identity and operates on a real child")
{
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (!child) {
        signal(SIGTERM, SIG_DFL);
        for (;;)
            pause();
    }

    struct Child {
        pid_t pid;
        ~Child()
        {
            if (pid > 0) {
                kill(pid, SIGKILL);
                while (waitpid(pid, nullptr, 0) == -1 && errno == EINTR) {}
            }
        }
    } guard{child};

    using namespace opentaskman;
    platform::ProcessControl control;
    const auto start = platform::bsd_process_start(child);
    REQUIRE(start != 0);
    const core::ProcessId target{static_cast<std::uint64_t>(child), start};
    const auto wrong = control.terminate({target.pid, start + 1});
    REQUIRE_FALSE(wrong);
    CHECK(wrong.error()->code == core::ErrorCode::identity_mismatch);
    CHECK(kill(child, 0) == 0);

    const auto priority = control.set_priority(target, core::ProcessPriority::low);
    if (priority.error())
        INFO(priority.error()->detail);
    REQUIRE(priority);
    const auto current = control.get_priority(target);
    REQUIRE(current);
    CHECK(*current.value() == core::ProcessPriority::low);

    REQUIRE(control.terminate(target));
    int status{};
    pid_t waited;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited == -1 && errno == EINTR);
    REQUIRE(waited == child);
    guard.pid = -1;
    REQUIRE(WIFSIGNALED(status));
    CHECK(WTERMSIG(status) == SIGTERM);
}
