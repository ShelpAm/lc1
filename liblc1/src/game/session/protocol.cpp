#include "protocol.hpp"
#include "lc1/error.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/resources/catalog.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <rfl/apply.hpp>
#include <rfl/enums.hpp>
#include <rfl/to_view.hpp>
#include <utility>
#include <zstd.h>

namespace lc1::net {
namespace {
// Protocol uses little-endian scalars, 32-bit lengths and declaration order.
// Never copy aggregate memory, padding, handles or the object behind a raw pointer.
static_assert(std::endian::native == std::endian::little && sizeof(std::size_t) == 8);

template <class T> struct IsVector : std::false_type {};

template <class T> struct IsVector<std::vector<T>> : std::true_type {};

struct Writer {
    Bytes bytes;

    template <class... T> void operator()(T const &...values) { (write(values), ...); }

    void count(std::size_t n)
    {
        if (!std::in_range<std::uint32_t>(n))
            throw Error("network collection too large");
        write(static_cast<std::uint32_t>(n));
    }

    template <class T, class Predicate>
    void filtered(std::vector<T> const &values, Predicate include)
    {
        count(std::ranges::count_if(values, include));
        for (auto const &value : values)
            if (include(value))
                write(value);
    }

    // A changed name, inventory or dialog can move every later field. Keeping
    // separate baselines by character ID confines the shift to that record.
    void delta(Bytes &baseline, Bytes const &updated)
    {
        count(updated.size());
        auto offset = bytes.size();
        bytes.resize(offset + updated.size());
        baseline.resize(updated.size());
        for (std::size_t i = 0; i < updated.size(); ++i)
            bytes[offset + i] = baseline[i] ^ updated[i];
        baseline = updated;
    }

    template <class T> void write(T const &v)
    {
        if constexpr (std::same_as<T, bool>) {
            write(std::uint8_t{v});
        }
        else if constexpr (std::is_enum_v<T>) {
            write(std::to_underlying(v));
        }
        else if constexpr (std::is_arithmetic_v<T>) {
            auto offset = bytes.size();
            bytes.resize(offset + sizeof(T));
            std::memcpy(bytes.data() + offset, &v, sizeof(T));
        }
        else if constexpr (std::same_as<T, std::string>) {
            count(v.size());
            auto text = std::as_bytes(std::span{v});
            bytes.insert(bytes.end(), text.begin(), text.end());
        }
        else if constexpr (std::same_as<T, CharacterPose>) {
            (*this)(v.world_transform, v.body, v.relative_look_yaw, v.relative_look_pitch,
                    v.debug_flying);
        }
        else if constexpr (std::same_as<T, game::Bag>) {
            (*this)(v.max_weight(), v.quantities());
        }
        else if constexpr (std::same_as<T, Equipment>) {
            (*this)(v.type(), v.property());
        }
        else if constexpr (std::same_as<T, WeaponDefinition>) {
            (*this)(v.property(), v.model_config(), v.action());
        }
        else if constexpr (std::same_as<T, std::shared_ptr<ModelConfig const>>) {
            // Models are sent with the roster, not with each pose.
        }
        else if constexpr (requires { typename T::element_type; } || requires { v.has_value(); }) {
            write(bool(v));
            if (v)
                write(*v);
        }
        else if constexpr (requires { typename T::mapped_type; }) {
            count(v.size());
            for (auto const &[k, value] : v)
                (*this)(k, value);
        }
        else if constexpr (requires { v.index(); }) {
            count(v.index());
            std::visit([&](auto const &value) { write(value); }, v);
        }
        else if constexpr (requires {
                               v.length();
                               v[0];
                           }) {
            for (int i = 0; i < v.length(); ++i)
                write(v[i]);
        }
        else if constexpr (requires { v.value(); }) {
            write(v.value());
        }
        else if constexpr (std::ranges::range<T>) {
            if constexpr (IsVector<T>::value)
                count(v.size());
            for (auto const &item : v)
                write(item);
        }
        else {
            static_assert(std::is_aggregate_v<T>);
            rfl::apply([&](auto... p) { (*this)(*p...); }, rfl::to_view(v).values());
        }
    }
};

struct Reader {
    std::span<std::byte const> bytes;

    template <class... T> void operator()(T &...values) { (read(values), ...); }

    template <class T> T get()
    {
        T result{};
        read(result);
        return result;
    }

    std::uint32_t count()
    {
        auto n = get<std::uint32_t>();
        if (n > bytes.size())
            throw Error("invalid network collection length {}", n);
        return n;
    }

    Reader delta(Bytes &baseline)
    {
        auto n = count();
        if (!n)
            return Reader{baseline};
        baseline.resize(n);
        for (std::size_t i = 0; i < n; ++i)
            baseline[i] ^= bytes[i];
        bytes = bytes.subspan(n);
        return Reader{baseline};
    }

    void finish() const
    {
        if (!bytes.empty())
            throw Error("unexpected trailing network data");
    }

    template <class T> void read(T &v)
    {
        if constexpr (std::same_as<T, bool>) {
            auto b = get<std::uint8_t>();
            if (b > 1)
                throw Error("invalid network boolean");
            v = b;
        }
        else if constexpr (std::is_enum_v<T>) {
            auto code = get<std::underlying_type_t<T>>();
            static constexpr auto choices = rfl::get_underlying_enumerator_array<T>();
            if (!std::ranges::any_of(choices,
                                     [&](auto const &item) { return item.second == code; }))
                throw Error("invalid network enum {}", code);
            v = static_cast<T>(code);
        }
        else if constexpr (std::is_arithmetic_v<T>) {
            if (bytes.size() < sizeof(T))
                throw Error("truncated network message");
            std::memcpy(&v, bytes.data(), sizeof(T));
            bytes = bytes.subspan(sizeof(T));
            if constexpr (std::is_floating_point_v<T>)
                if (!std::isfinite(v))
                    throw Error("non-finite network value");
        }
        else if constexpr (std::same_as<T, std::string>) {
            auto n = count();
            v.resize(n);
            if (n)
                std::memcpy(v.data(), bytes.data(), n);
            bytes = bytes.subspan(n);
        }
        else if constexpr (std::same_as<T, CharacterPose>) {
            (*this)(v.world_transform, v.body, v.relative_look_yaw, v.relative_look_pitch,
                    v.debug_flying);
        }
        else if constexpr (std::same_as<T, game::Bag>) {
            v = game::Bag{get<std::uint32_t>()};
            for (auto n = count(); n; --n) {
                auto item = get<game::ResourceStack>();
                auto resource = game::find_resource(item.keyid);
                if (!resource || !v.add(*resource, item.quantity))
                    throw Error("invalid network inventory");
            }
        }
        else if constexpr (std::same_as<T, std::shared_ptr<ModelConfig const>>) {
            // Bound by keyid after reading the character.
        }
        else if constexpr (requires { typename T::element_type; }) {
            if (get<bool>()) {
                using Value = std::remove_const_t<typename T::element_type>;
                v = std::make_shared<Value>(get<Value>());
            }
            else
                v.reset();
        }
        else if constexpr (requires { v.has_value(); }) {
            if (get<bool>())
                read(v.emplace());
            else
                v.reset();
        }
        else if constexpr (requires { typename T::mapped_type; }) {
            v.clear();
            for (auto n = count(); n; --n) {
                auto key = get<typename T::key_type>();
                using Value = typename T::mapped_type;
                // MSVC 19.51 can evaluate get() calls in a braced constructor in reverse order.
                if constexpr (std::same_as<Value, Equipment>) {
                    auto const type = get<EquipmentType>();
                    auto const property = get<EquipmentProperty>();
                    v.emplace(key, Equipment{key, type, property});
                }
                else if constexpr (std::same_as<Value, WeaponDefinition>) {
                    auto const property = get<WeaponProperty>();
                    auto model = get<ModelConfig>();
                    auto const action = get<WeaponAction>();
                    v.emplace(key, WeaponDefinition{key, property, std::move(model), action});
                }
                else
                    v.emplace(key, get<Value>());
            }
        }
        else if constexpr (requires { v.index(); }) {
            auto index = get<std::uint32_t>();
            if (index >= std::variant_size_v<T>)
                throw Error("invalid network variant");
            [&]<std::size_t... I>(std::index_sequence<I...>) {
                ((index == I ? read(v.template emplace<I>()) : void()), ...);
            }(std::make_index_sequence<std::variant_size_v<T>>{});
        }
        else if constexpr (requires {
                               v.length();
                               v[0];
                           }) {
            for (int i = 0; i < v.length(); ++i)
                read(v[i]);
        }
        else if constexpr (requires { v.value(); }) {
            read(v.value());
        }
        else if constexpr (IsVector<T>::value) {
            v.clear();
            auto n = count();
            v.reserve(std::min(n, 4096U));
            for (; n; --n)
                v.push_back(get<typename T::value_type>());
        }
        else if constexpr (std::ranges::range<T>) {
            for (auto &item : v)
                read(item);
        }
        else {
            static_assert(std::is_aggregate_v<T>);
            rfl::apply([&](auto... p) { (*this)(*p...); }, rfl::to_view(v).values());
        }
    }
};

// The simulation keeps actors near *any* player active out to at least 800 m.
// A connection needs each actor's render radius plus the residency margin.
// Its own party and interactions can require detail even outside that region.
struct AreaOfInterest {
    using Remote = WorldSnapshot::Remote;
    CharacterSnapshot const *self = nullptr; // Borrowed from this packet's simulation snapshot.
    std::vector<std::uint64_t> detailed;
    std::vector<std::uint64_t> changed;

    bool nearby(float x, float z, float radius = CharacterSnapshot::residency_distance) const
    {
        if (!self)
            return false;
        auto origin = self->pose.position();
        auto dx = origin.x - x, dz = origin.z - z;
        return dx * dx + dz * dz <= radius * radius;
    }

    AreaOfInterest(WorldSnapshot const &s, PlayerId observer)
        : detailed(s.remote->pages.size()), changed(detailed.size())
    {
        auto const &ids = *s.remote->ids;
        auto mark = [&](auto &pages, std::uint32_t id) {
            auto index = std::ranges::lower_bound(ids, id) - ids.begin();
            pages[index / Remote::page_size] |= std::uint64_t{1} << (index % Remote::page_size);
        };
        if (auto it = s.players.find(observer); it != s.players.end()) {
            auto const &view = it->second;
            self = &s.character(view.character_id);
            mark(detailed, self->keyid);
            auto const &party = s.party(self->party_id);
            if (auto leader = party.leader())
                mark(detailed, leader->value);
            for (auto member : party.members())
                mark(detailed, member.value);
            for (auto captive : party.captives())
                mark(detailed, captive.value);
            if (view.interaction_target)
                mark(detailed, view.interaction_target->value);
            if (view.dialog)
                mark(detailed, view.dialog->speaker.value);
        }
        for (auto const &actor : s.characters) {
            auto const p = actor.pose.position();
            auto const radius = self ? std::max(actor.resident_range(), actor.prefetch_range(*self))
                                     : actor.resident_range();
            mark(nearby(p.x, p.z, radius) ? detailed : changed, actor.keyid);
        }
    }
};

// Keep the v2 roster readable by deployed clients. Outside the AOI only identity,
// availability and public market coordinates belong in the record.
struct RosterEntry {
    std::string_view name, faction;
    bool dead;
    std::uint32_t party;
    int level;
    glm::vec3 market_position{};
    bool operator==(RosterEntry const &) const = default;

    RosterEntry(WorldSnapshot const &s, std::size_t index)
    {
        auto const &c = s.character_at(index);
        name = c.name;
        faction = c.faction;
        dead = c.dead;
        party = c.party_id;
        level = c.level;
        if (s.campaign && s.campaign->market(c.keyid))
            market_position = c.pose.position();
    }

    CharacterSnapshot summary(std::uint32_t key) const
    {
        CharacterSnapshot c{};
        c.keyid = key;
        c.name = name;
        c.faction = faction;
        c.dead = dead;
        c.party_id = party;
        c.level = level;
        c.pose.world_transform.position = market_position;
        return c;
    }
};

template <class T> Bytes message(T const &value)
{
    Writer out;
    out(value);
    return std::move(out.bytes);
}

template <class T> T parse(Bytes const &bytes)
{
    Reader in{bytes};
    auto value = in.get<T>();
    in.finish();
    return value;
}
} // namespace

Bytes encode(Hello const &hello)
{
    return message(hello);
}

Bytes encode(Welcome const &welcome)
{
    return message(welcome);
}

Bytes encode(Command const &command)
{
    return message(command);
}

Hello read_hello(Bytes const &packet)
{
    return parse<Hello>(packet);
}

Welcome read_welcome(Bytes const &packet)
{
    return parse<Welcome>(packet);
}

Command read_command(Bytes const &packet)
{
    return parse<Command>(packet);
}

Bytes SnapshotStream::encode(std::shared_ptr<WorldSnapshot const> current, PlayerId observer,
                             float rate)
{
    auto const &s = *current;
    using Remote = WorldSnapshot::Remote;
    auto const &roster = *s.remote;
    bool const reset = !previous || roster.ids != previous->remote->ids;
    AreaOfInterest view{s, observer};
    Writer out;
    if (!previous)
        out(s.definitions, s.factions);
    Writer fields;
    fields.bytes.reserve(world.size());
    fields(s.tick, s.simulation_seconds, s.world_hours, rate);
    fields(s.relations);
    if (s.campaign && (!s.campaign->horses.empty() || !s.campaign->journal.value().empty())) {
        auto campaign = *s.campaign;
        // A mounted model uses the rider's detailed pose. The owner also needs
        // their dismounted horse's location in the campaign panel.
        std::erase_if(campaign.horses, [&](Horse const &horse) {
            return !view.self ||
                   (horse.owner != view.self->keyid && !view.nearby(horse.x, horse.z));
        });
        std::erase_if(campaign.journal.value(), [&](Quest const &quest) {
            return !view.self || quest.actor != view.self->keyid;
        });
        fields(true, campaign);
    }
    else
        fields(s.campaign);
    fields(s.sites, s.defenses, s.trees, s.ore_nodes);
    fields.filtered(s.arrows,
                    [&](Arrow const &a) { return view.nearby(a.position.x, a.position.z); });
    fields.filtered(s.dropped_items, [&](DroppedItem const &item) {
        auto p = item.point();
        return view.nearby(p.x, p.z);
    });
    fields(bool(s.party_markers));
    if (s.party_markers)
        fields.filtered(*s.party_markers, [&](WorldSnapshot::PartyMarker const &marker) {
            return view.nearby(marker.position.x, marker.position.y);
        });
    fields.count(s.parties.size());
    for (auto const &p : s.parties)
        fields(p.keyid(), p.faction(), p.raid_zone(), p.leader(), p.members(), p.captives(),
               p.formations(), p.selection_orders(), p.contracts());
    fields.count(s.players.size());
    for (auto const &[id, p] : s.players) {
        fields(id);
        if (id == observer)
            fields(p);
        else
            fields(PlayerSnapshot{.character_id = p.character_id});
    }
    std::vector<std::size_t> detailed;
    for (std::size_t i = 0; i < view.detailed.size(); ++i)
        for (auto bits = view.detailed[i]; bits; bits &= bits - 1)
            detailed.push_back(i * Remote::page_size + std::countr_zero(bits));
    fields.count(detailed.size());
    for (auto index : detailed)
        fields((*roster.ids)[index]);
    out.delta(world, fields.bytes);
    bool const geometry = !previous || s.terrain != previous->terrain;
    out(geometry);
    if (geometry) {
        out(s.terrain.records(), s.terrain.ruins());
        out.count(s.terrain.structures().size());
        for (auto const &box : s.terrain.structures())
            out(box);
    }
    bool const water = !previous || s.water != previous->water;
    out(water);
    if (water) {
        Writer surface;
        surface(s.water);
        out.delta(water_baseline, surface.bytes);
    }

    out(reset);
    if (reset) {
        characters.clear();
        out(*roster.ids);
        for (std::size_t i = 0; i < s.character_count(); ++i)
            out(*s.character_at(i).model);
    }
    Writer record;
    auto actor = [&](CharacterSnapshot const &state) {
        auto &base = characters[state.keyid];
        record.bytes.clear();
        record(state);
        if (base == record.bytes)
            out.count(0);
        else
            out.delta(base, record.bytes);
    };
    for (auto index : detailed)
        actor(s.character_at(index));

    // Compare with the last sent view, even when this peer skipped simulation ticks.
    // Entering clears the old remote slot. Leaving overwrites the full XOR baseline
    // with the public record so stale poses and inventories cannot survive a transfer.
    for (std::size_t i = 0; i < roster.pages.size(); ++i) {
        auto const &page = roster.pages[i];
        auto const *old = reset ? nullptr : previous->remote->pages[i].get();
        auto const now = view.detailed[i];
        auto const before = reset ? 0 : detailed_pages[i];
        auto changed = view.changed[i];
        if (page && page.get() != old)
            for (std::size_t j = 0; j < Remote::page_size; ++j)
                if ((*page)[j] && (!old || (*page)[j] != (*old)[j]))
                    changed |= std::uint64_t{1} << j;
        auto mask = reset ? 0 : (now ^ before);
        for (auto bits = changed & ~(now | before); bits; bits &= bits - 1) {
            auto index = i * Remote::page_size + std::countr_zero(bits);
            if (reset || RosterEntry{s, index} != RosterEntry{*previous, index})
                mask |= std::uint64_t{1} << std::countr_zero(bits);
        }
        if (!mask)
            continue;
        out.count(i);
        out(mask);
        for (; mask; mask &= mask - 1) {
            auto j = std::countr_zero(mask);
            auto index = i * Remote::page_size + j;
            bool present = !(now & (std::uint64_t{1} << j));
            out(present);
            if (present)
                actor(RosterEntry{s, index}.summary((*roster.ids)[index]));
        }
    }
    detailed_pages = std::move(view.detailed);
    out.count(roster.pages.size());
    if (out.bytes.size() > max_snapshot)
        throw Error("snapshot exceeds protocol size limit");
    Bytes packet(ZSTD_compressBound(out.bytes.size()));
    auto n = ZSTD_compress(packet.data(), packet.size(), out.bytes.data(), out.bytes.size(), 1);
    if (ZSTD_isError(n))
        throw Error("snapshot compression: {}", ZSTD_getErrorName(n));
    packet.resize(n);
    previous = std::move(current);
    return packet;
}

std::shared_ptr<WorldSnapshot const> SnapshotStream::decode(Bytes const &packet,
                                                            Continent const &continent)
{
    auto size = ZSTD_getFrameContentSize(packet.data(), packet.size());
    if (size > max_snapshot)
        throw Error("invalid snapshot size {}", size);
    Bytes bytes(size);
    auto n = ZSTD_decompress(bytes.data(), bytes.size(), packet.data(), packet.size());
    if (ZSTD_isError(n) || n != size)
        throw Error("invalid compressed snapshot");
    Reader in{bytes};
    auto result = std::make_shared<WorldSnapshot>();
    auto &s = *result;
    if (!previous)
        in(s.definitions, s.factions);
    else {
        s.definitions = previous->definitions;
        s.factions = previous->factions;
    }
    auto fields = in.delta(world);
    fields(s.tick, s.simulation_seconds, s.world_hours, s.time_rate);
    fields(s.relations, s.campaign, s.sites, s.defenses, s.trees, s.ore_nodes, s.arrows,
           s.dropped_items, s.party_markers);
    for (auto count = fields.count(); count; --count) {
        auto &p = s.parties.emplace_back(0, 0);
        fields(p.keyid_, p.faction_, p.raid_zone_, p.leader_, *p.members_, p.captives_,
               p.formations_, p.selection_orders_, p.contracts_);
        p.roster_restored_ = true;
    }
    fields(s.players);
    auto detailed = fields.get<std::vector<std::uint32_t>>();
    fields.finish();
    if (in.get<bool>()) {
        s.terrain = Terrain{in.get<std::vector<TerrainRecord>>()};
        s.terrain.restore_ruins(continent, in.get<std::vector<std::uint32_t>>());
        s.terrain.set_structures(in.get<std::vector<BuildBox>>());
        s.terrain.sync_tree_roots(s.trees);
    }
    else if (previous)
        s.terrain = previous->terrain;
    if (in.get<bool>()) {
        auto surface = in.delta(water_baseline);
        surface(s.water);
        surface.finish();
        if (s.water && s.water->regional.size() != continent.water_tiles().size())
            throw Error("regional water does not match the client map");
    }
    else if (previous)
        s.water = previous->water;

    using Remote = WorldSnapshot::Remote;
    auto remote = std::make_shared<Remote>();
    bool const reset = in.get<bool>();
    std::map<std::uint32_t, std::shared_ptr<ModelConfig const>> models;
    if (reset) {
        characters.clear();
        auto ids = in.get<std::vector<std::uint32_t>>();
        for (auto key : ids)
            models.emplace(key, std::make_shared<ModelConfig const>(in.get<ModelConfig>()));
        remote->pages.resize((ids.size() + Remote::page_size - 1) / Remote::page_size);
        remote->ids = std::make_shared<std::vector<std::uint32_t> const>(std::move(ids));
    }
    else {
        if (!previous)
            throw Error("missing initial roster");
        *remote = *previous->remote;
    }
    auto read_actor = [&](std::uint32_t key, CharacterSnapshot &c) {
        auto record = in.delta(characters[key]);
        record(c);
        record.finish();
        if (c.keyid != key)
            throw Error("character ID mismatch in snapshot");
        c.model = reset ? models.at(key) : previous->character({key}).model;
    };
    s.characters.reserve(detailed.size());
    for (auto key : detailed)
        read_actor(key, s.characters.emplace_back());
    for (;;) {
        auto i = in.get<std::uint32_t>();
        if (i == remote->pages.size())
            break;
        if (i > remote->pages.size())
            throw Error("invalid roster page {}", i);
        auto &existing = remote->pages[i];
        auto page =
            existing ? std::make_shared<Remote::Page>(*existing) : std::make_shared<Remote::Page>();
        for (auto mask = in.get<std::uint64_t>(); mask; mask &= mask - 1) {
            auto offset = std::countr_zero(mask);
            auto &slot = (*page)[offset];
            if (!in.get<bool>())
                slot.reset();
            else {
                auto actor = std::make_shared<CharacterSnapshot>();
                read_actor(remote->ids->at(i * Remote::page_size + offset), *actor);
                slot = std::move(actor);
            }
        }
        existing = std::move(page);
    }
    s.remote = std::move(remote);
    in.finish();
    previous = std::move(result);
    return previous;
}
} // namespace lc1::net
