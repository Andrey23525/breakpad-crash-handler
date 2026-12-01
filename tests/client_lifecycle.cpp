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
    {
        crash_handler::Client client(argv[1], dumps / "normal");
        if (!client.handlingOutOfProcess()) return 4;
        if (!client.writeDump()) return 5;
        if (!has_minidump(dumps / "normal")) return 6;
    }
    {
        crash_handler::Client invalid(dumps / "degraded" / "missing-handler", dumps / "degraded");
        if (invalid.handlingOutOfProcess()) return 7;
        if (invalid.degradedReason().empty()) return 8;
        if (!invalid.writeDump()) return 9;
        if (!has_minidump(dumps / "degraded")) return 10;
    }
    return 0;
}
