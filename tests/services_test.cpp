#include "native_services.hpp"
#include <catch2/catch_test_macros.hpp>

using namespace opentaskman::platform;

TEST_CASE("systemd keeps active units with or without a main process")
{
    const auto rows = parse_linux_services(LinuxInit::systemd,
        "Id=worker.service\nMainPID=42\nDescription=Worker = queue\nActiveState=active\nSubState=running\nSlice=system.slice\n\n"
        "Id=boot.service\nMainPID=0\nActiveState=active\nSubState=exited\n\n"
        "Id=stopped.service\nActiveState=inactive\n");
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].pid == 42);
    CHECK(rows[0].description == "Worker = queue");
    CHECK(rows[0].group == "system.slice");
    CHECK(rows[1].pid == 0);
    CHECK(rows[1].state == "exited");
}

TEST_CASE("OpenRC and SysV status distinguish running from stopped or unknown")
{
    const auto openrc = parse_linux_services(LinuxInit::openrc,
        "sshd                        [  started  ]\nnet                         [ stopped ]\n");
    REQUIRE(openrc.size() == 1);
    CHECK(openrc[0].name == "sshd");
    CHECK(openrc[0].pid == 0);

    const auto sysv = parse_linux_services(LinuxInit::sysv,
        " [ + ] cron\n [ - ] network\n [ ? ] legacy\n");
    REQUIRE(sysv.size() == 1);
    CHECK(sysv[0].name == "cron");
    CHECK(sysv[0].pid == 0);
}
