#include "crash_handler/client.h"
#include <cstdio>
#include <filesystem>

static bool has_minidump(const std::filesystem::path& directory)
{
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().extension() != ".dmp") continue;
        if (std::filesystem::file_size(entry.path()) <= 1024) continue;
        std::FILE* file = std::fopen(entry.path().string().c_str(), "rb");
        if (!file) continue;
        char magic[4] = {};
        const auto read = std::fread(magic, 1, 4, file);
        std::fclose(file);
        if (read == 4 && magic[0] == 'M' && magic[1] == 'D' &&
            magic[2] == 'M' && magic[3] == 'P')
            return true;
    }
    return false;
}

int main(int argc, char** argv)
{
    if (argc != 3) return 2;
    const std::filesystem::path dumps(argv[2]);
    crash_handler::prepare();

    // Project values are forwarded to the handler at startup; a normal
    // destruction must allow initialization again in the same process.
    crash_handler::Configuration configuration;
    configuration.productName = "Client lifecycle test";
    configuration.supportEmail = "test@example.invalid";
    configuration.uploadUrl = "https://example.invalid/api/upload";
    configuration.uploadFieldProduct = "product";
    configuration.uploadFieldReport = "report";
    configuration.uploadFieldDump = "dump";

    for (int i = 0; i != 2; ++i) {
        crash_handler::Client client(argv[1], dumps / "normal", configuration);
        if (!client.handlingOutOfProcess()) return 4;
        if (!client.writeDump()) return 5;
        if (!has_minidump(dumps / "normal")) return 6;
    }
    {
        crash_handler::Client invalid(
            dumps / "degraded" / "missing-handler", dumps / "degraded", configuration);
        if (invalid.handlingOutOfProcess()) return 7;
        if (invalid.degradedReason().empty()) return 8;
        if (!invalid.writeDump()) return 9;
        if (!has_minidump(dumps / "degraded")) return 10;
    }
    return 0;
}
