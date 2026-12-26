#pragma once

#include "lc1/error.hpp"
#include <filesystem>
#include <fstream>
#include <rfl/yaml.hpp>
#include <utility>

namespace lc1::app {
template <class T> T read_yaml(std::filesystem::path const &file)
{
    std::ifstream stream{file};
    if (!stream)
        throw Error("cannot open config file {}", file.string());
    auto result = rfl::yaml::read<T, rfl::NoOptionals, rfl::NoExtraFields>(stream);
    if (!result)
        throw Error("cannot read config file {}: {}", file.string(), result.error().what());
    return std::move(*result);
}

} // namespace lc1::app
