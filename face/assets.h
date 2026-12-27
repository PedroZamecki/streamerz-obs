// SPDX-License-Identifier: GPL-2.0-or-later
// Local author assets are read on the control path, never while drawing a frame.
#pragma once
#include "art.h"
#include "glb.h"
#include <filesystem>
#include <fstream>

namespace face
{
inline std::filesystem::path asset_path(const std::string &name)
{
#ifdef _WIN32
    return std::filesystem::u8path(name);
#else
    return std::filesystem::path(name);
#endif
}
inline std::string asset_name(const std::filesystem::path &file)
{
    auto utf8 = file.u8string();
    return {utf8.begin(), utf8.end()};
}
inline std::vector<uint8_t> asset_bytes(const std::string &name, size_t limit)
{
    auto file = asset_path(name);
    if (!file.is_absolute() || name.find('\0') != std::string::npos ||
        (name.find_first_of("\\/") == 0 && name.find_first_of("\\/", 1) == 1))
        throw std::runtime_error("choose a local file by its full path");
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error))
        throw std::runtime_error("choose a readable local file");
    auto length = std::filesystem::file_size(file, error);
    if (error || !length || length > limit)
        throw std::runtime_error("file is empty or too large");
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    std::ifstream in(file, std::ios::binary);
    if (!in.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(length)))
        throw std::runtime_error("could not read the whole file");
    return bytes;
}
} // namespace face
