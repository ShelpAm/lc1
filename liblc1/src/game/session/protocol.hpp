#pragma once

#include "lc1/game/continent/identity.hpp"
#include "lc1/game/session/game-client.hpp"
#include <unordered_map>
#include <variant>

namespace lc1::net {
using Bytes = std::vector<std::byte>;

struct BoundInput {
    CharacterId character;
    ClientInput input;
};

using Command = std::variant<BoundInput, CharacterId>;
inline constexpr std::uint32_t protocol_version = 18;
inline constexpr std::size_t max_snapshot = 128 * 1024 * 1024;
inline constexpr std::size_t max_command = 1024 * 1024;

struct Hello {
    std::uint32_t version;
};

struct Welcome {
    std::string error;
    ContinentIdentity continent;
    std::uint32_t tick_rate{};
    PlayerId player{};
};

Bytes encode(Hello const &hello);
Bytes encode(Welcome const &welcome);
Bytes encode(Command const &command);
Hello read_hello(Bytes const &message);
Welcome read_welcome(Bytes const &message);
Command read_command(Bytes const &message);

// Each TCP stream has one ordered baseline. A skipped simulation tick never
// becomes a baseline until the corresponding snapshot is actually sent.
struct SnapshotStream {
    std::shared_ptr<WorldSnapshot const> previous;
    Bytes world;
    Bytes water_baseline;
    // Server-side AOI in the same slot order as Remote::ids, independent of simulation LOD.
    std::vector<std::uint64_t> detailed_pages;
    std::unordered_map<std::uint32_t, Bytes> characters;

    Bytes encode(std::shared_ptr<WorldSnapshot const> current, PlayerId observer, float rate);
    std::shared_ptr<WorldSnapshot const> decode(Bytes const &packet, Continent const &continent);
};
} // namespace lc1::net
