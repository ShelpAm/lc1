#pragma once

#include <filesystem>

namespace lc1::scene {

// Saves and presentation data keep the logical .glb name across packaging changes.
inline std::filesystem::path glb_file(std::filesystem::path const &path)
{
    if (path.extension() == ".glb") {
        auto packed = path;
        packed += ".zst";
        if (std::filesystem::exists(packed))
            return packed;
    }
    return path;
}

} // namespace lc1::scene
