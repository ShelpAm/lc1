#pragma once
#include <cstddef>
#include <filesystem>
#include <vector>

namespace lc1 {

struct ContinentData;
struct Foundation;
struct TileData;
ContinentData read_layout(std::filesystem::path const &path,
                          std::vector<std::vector<TileData>> tiles);
void finish_building(ContinentData &data, std::size_t first, Foundation foundation);

// Shared metre-scale city and village geometry, with the city gate at (0, 0).
void add_starter_buildings(ContinentData &data, bool stairs = false);
void add_patrol_house(ContinentData &data);
void add_mill_walk(ContinentData &data);
void add_regional_settlements(ContinentData &data);

} // namespace lc1
