#include "native_services.hpp"
#include <algorithm>
#include <cstdio>

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    const auto services = opentaskman::platform::list_services();
    if (!services) {
        std::fprintf(stderr, "%s\n", services.error()->detail.c_str());
        return 1;
    }
    const auto& rows = *services.value();
    if (std::ranges::find(rows, argv[1], &opentaskman::platform::Service::name) == rows.end()) {
        std::fprintf(stderr, "Active service missing: %s\n", argv[1]);
        return 1;
    }
    std::printf("Found active service: %s\n", argv[1]);
}
