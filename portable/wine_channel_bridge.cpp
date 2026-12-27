#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "process_control.hpp"
#include "wine_bridge_protocol.hpp"

#include <charconv>
#include <cstdio>

using namespace opentaskman;

namespace {

using platform::wine_bridge::ProcessMatch;

// ABI from Wine's include/wine/server.h and server/protocol.def.
struct Request {
    struct Input { int opcode; unsigned request_size, reply_capacity; };
    struct Output { unsigned status, bytes, required; int processes, threads; unsigned name_bytes; };
    union alignas(8) {
        Input input;
        Output output;
        std::byte fixed_buffer[64];
    };
    unsigned input_count;
    void* output_data;
    struct { const void* data; unsigned size; } input_data[5];
};
static_assert(offsetof(Request, input_count) == 64);

core::Result<ProcessMatch> find_process(int unix_pid)
{
    using Reply = core::Result<ProcessMatch>;
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    using GetVersion = const char* (__cdecl*)();
    using ServerCall = unsigned (__cdecl*)(Request*);
    const auto get_version = reinterpret_cast<GetVersion>(GetProcAddress(ntdll, "wine_get_version"));
    const auto server_call = reinterpret_cast<ServerCall>(GetProcAddress(ntdll, "wine_server_call"));
    const auto opcode = get_version ? platform::wine_bridge::list_request(get_version()) : std::nullopt;
    if (!opcode || !server_call)
        return Reply::failure({core::ErrorCode::unsupported, "This Wine version is not supported by the Linux channel bridge."});

    std::vector<std::byte> buffer(65536);
    for (int attempt = 0; attempt < 3; ++attempt) {
        Request request{};
        request.input = {*opcode, 0, static_cast<unsigned>(buffer.size())};
        request.output_data = buffer.data();
        constexpr unsigned length_mismatch = 0xc0000004;
        const auto status = server_call(&request);
        const auto result = request.output;
        if (status == length_mismatch && result.required > buffer.size() && result.required <= 8 * 1024 * 1024) {
            buffer.resize(result.required);
            continue;
        }
        if (status)
            return Reply::failure({core::ErrorCode::temporarily_unavailable, "Wine did not provide its process list."});
        if (result.bytes == result.required && result.bytes <= buffer.size()) {
            const auto match = platform::wine_bridge::match_process(
                std::span(buffer.data(), result.bytes), result.processes, unix_pid, GetCurrentProcessId());
            if (match)
                return Reply::success(*match);
        }
        break;
    }
    return Reply::failure({core::ErrorCode::not_found, "The selected Linux PID did not match a process in this Wine prefix."});
}

int fail(const core::Error& error)
{
    std::printf("OTM1 ERR %d %s\n", static_cast<int>(error.code), error.detail.c_str());
    return 1;
}

void print_channel(const platform::DebugChannel& row)
{
    std::printf("%s %u %u\n", row.name.c_str(), static_cast<unsigned>(row.flags),
                static_cast<unsigned>(row.editable));
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2 && argc != 5)
        return 2;
    const std::string_view pid_argument = argv[1];
    int unix_pid{};
    const auto parsed = std::from_chars(pid_argument.data(), pid_argument.data() + pid_argument.size(), unix_pid);
    if (parsed.ec != std::errc{} || parsed.ptr != pid_argument.data() + pid_argument.size() || unix_pid <= 1)
        return 2;
    const auto match = find_process(unix_pid);
    if (!match)
        return fail(*match.error());

    // The parent rechecks the original Linux pidfd before authorizing any operation.
    std::puts("OTM1 READY");
    std::fflush(stdout);
    if (std::getchar() != 'Y')
        return 2;
    const core::ProcessId target{match.value()->pid, match.value()->started};
    platform::ProcessControl control;
    if (argc == 2) {
        const auto channels = control.get_debug_channels(target);
        if (!channels)
            return fail(*channels.error());
        std::puts("OTM1 OK");
        for (const auto& channel : *channels.value())
            print_channel(channel);
    } else {
        const std::string_view level = argv[3], enabled = argv[4];
        if (level.size() != 1 || (enabled != "0" && enabled != "1"))
            return 2;
        const auto bit = static_cast<platform::DebugClass>(level.front() - '0');
        const auto changed = control.set_debug_channel(target, argv[2], bit, enabled == "1");
        if (!changed)
            return fail(*changed.error());
        std::puts("OTM1 OK");
        print_channel(*changed.value());
    }
    return 0;
}
