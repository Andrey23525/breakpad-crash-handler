#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include "crash_handler/client.h"

static int countMinidumps(const std::filesystem::path& directory)
{
    int count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().extension() != ".dmp") continue;
        if (std::filesystem::file_size(entry.path()) <= 1024) continue;
        std::FILE* file = std::fopen(entry.path().string().c_str(), "rb");
        if (!file) continue;
        char magic[4] = {};
        const auto read = std::fread(magic, 1, 4, file);
        std::fclose(file);
        if (read == 4 && std::memcmp(magic, "MDMP", 4) == 0)
            ++count;
    }
    return count;
}

static int writeOnDemandDump(const char* executable, const char* dumpDir)
{
    crash_handler::Client client(executable, dumpDir);
    std::printf("out-of-process: %s\n", client.handlingOutOfProcess() ? "yes" : "no");
    if (!client.handlingOutOfProcess())
        std::printf("in-process reason: %s\n", client.degradedReason().c_str());
    if (!client.writeDump()) {
        std::fprintf(stderr, "writeDump failed\n");
        return 1;
    }
    if (countMinidumps(dumpDir) != 1) {
        std::fprintf(stderr, "expected exactly one minidump\n");
        return 1;
    }
    return 0;
}

int main(int argc, char** argv)
{
    if (argc != 3 && argc != 4) {
        std::fprintf(stderr,
                     "usage: %s <crash_handler executable> <dump directory>\n"
                     "       %s <crash_handler executable> --dump <dump directory>\n",
                     argv[0], argv[0]);
        return 2;
    }
    if (argc == 4) {
        if (std::string(argv[2]) != "--dump") {
            std::fprintf(stderr, "unknown option: %s\n", argv[2]);
            return 2;
        }
        return writeOnDemandDump(argv[1], argv[3]);
    }
    try {
        crash_handler::Client crashHandler(argv[1], argv[2]);
        volatile int* p = nullptr;
        *p = 42;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
