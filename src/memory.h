// SPDX-License-Identifier: GPL-2.0-or-later
// Memory Streamerz reads without asking anything over the network.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace streamerz {
// Memory another program of this user can open by name. The name goes with it.
class Shared {
public:
    std::string name;
    uint8_t *data = nullptr;

    Shared(size_t bytes, const char *what) : size(bytes)
    {
        std::random_device random;
        char id[48];
        snprintf(id, sizeof id, "streamerz-%s-%08x%08x%08x", what, random(), random(), random());
#ifdef _WIN32
        name = std::string("Local\\") + id;
        handle = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(size),
                                    name.c_str());
        if (handle)
            data = static_cast<uint8_t *>(MapViewOfFile(handle, FILE_MAP_ALL_ACCESS, 0, 0, size));
#else
        name = std::string("/") + id;
        const int file = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
        if (file < 0)
            return;
        if (ftruncate(file, static_cast<off_t>(size)) == 0) {
            void *at = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
            data = at == MAP_FAILED ? nullptr : static_cast<uint8_t *>(at);
        }
        close(file);
#endif
    }
    ~Shared()
    {
#ifdef _WIN32
        if (data)
            UnmapViewOfFile(data);
        if (handle)
            CloseHandle(handle);
#else
        if (data)
            munmap(data, size);
        shm_unlink(name.c_str());
#endif
    }
    Shared(const Shared &) = delete;
    Shared &operator=(const Shared &) = delete;

private:
    size_t size;
#ifdef _WIN32
    HANDLE handle = nullptr;
#endif
};
} // namespace streamerz
