#pragma once

#include <cstdint>
#include <string>

namespace lc1 {

inline constexpr std::uint32_t present_continent_version = 4;

// Content identity and revision, independent of the save file layout.
struct ContinentIdentity {
    std::string id;
    std::uint32_t version;
    constexpr auto operator<=>(ContinentIdentity const &) const = default;
};

} // namespace lc1
