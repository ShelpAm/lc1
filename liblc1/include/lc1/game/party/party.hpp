#pragma once
#include "lc1/game/party/formation.hpp"

#include "lc1/game/party/service.hpp"

#include "lc1/game/character/character-lookup.hpp"
#include "lc1/game/party/companion-order.hpp"
#include <glm/vec3.hpp>
#include <map>
#include <memory>
#include <optional>
#include <ranges>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace lc1 {

namespace net {
struct SnapshotStream;
}
class Character;

// Authored in world XZ metres. Only this party's members raid passing travellers.
struct RaidZone {
    float x, z, radius;

    bool contains(glm::vec3 position) const
    {
        auto dx = position.x - x, dz = position.z - z;
        return dx * dx + dz * dz <= radius * radius;
    }
};

// A party is a container and a map entity, not a pile of stats: it names concrete
// characters by ID and owns no simulation objects. Snapshots copy the same value type.
// The leader is optional because assembly happens after all characters exist.
class Party {
  public:
    Party(std::uint32_t keyid, std::uint32_t faction);

    // One-time assembly from validated records; retains IDs only.
    // Members/captives are non-null, unique, disjoint from the leader and name this party.
    // Save checks these invariants at the input boundary.
    void restore_roster(Character *leader, std::vector<Character *> members,
                        std::vector<Character *> captives);

    // Promote an ordinary member (or clear leadership), demoting the previous leader.
    void change_leader(CharacterLookup const &characters, std::optional<CharacterId> leader);

    std::uint32_t keyid() const;
    std::uint32_t faction() const;

    std::optional<RaidZone> const &raid_zone() const { return raid_zone_; }

    std::optional<CharacterId> leader() const;
    std::vector<CharacterId> const &members() const;
    std::vector<CharacterId> const &captives() const;

    // Ordinary members only: the leader and captives have separate roles.
    bool has_member(CharacterId character) const;
    bool has_captive(CharacterId character) const;

    // The actor belongs to this party. Only a player's own slots or an ordinary NPC member's
    // slots under that player's leadership can be managed.
    bool can_manage_equipment(CharacterId actor, CharacterId target, bool target_is_player) const;

    // Only the leader commands AI-controlled ordinary members. Captives and other parties are
    // excluded.
    bool can_command(Character const &commander, Character const &member) const;
    void command(Character const &commander, Character &member, CompanionOrder order);

    std::vector<ServiceContract> const &contracts() const { return contracts_; }

    ServiceContract const *contract(CharacterId id) const;
    bool can_afford(Character const &leader, Character const &candidate) const;
    void dismiss(Character &leader, Character &member);
    void update_service(double hours, CharacterLookup const &characters,
                        std::map<std::uint32_t, Party> &parties);

    std::vector<Formation> const &formations() const { return formations_; }

    // Orders issued to an explicit selection override the numbered roster until superseded.
    std::vector<Formation> const &selection_orders() const { return selection_orders_; }

    Formation const *order_for(std::uint32_t member) const;
    Formation selection(std::span<std::uint32_t const> members) const;

    void remove_from_formation(CharacterId member);
    bool can_recruit(Character const &recruiter, Character const &candidate) const;
    // Requires can_recruit(). Transfers membership and releases our own captives.
    // Human controls are preserved; AI recruits follow the new leader.
    // All borrowed characters and their parties must outlive this operation.
    void recruit(Character &recruiter, Character &candidate);

  private:
    friend class GameWorld;
    friend struct net::SnapshotStream; // Reconstruct the read-only roster without live Characters.
    bool roster_restored_ = false;
    std::uint32_t keyid_;
    std::uint32_t faction_;
    std::optional<RaidZone> raid_zone_;
    std::optional<CharacterId> leader_;
    // Snapshots share the member list until the next roster edit.
    std::shared_ptr<std::vector<CharacterId>> members_ =
        std::make_shared<std::vector<CharacterId>>();
    std::vector<CharacterId> &edit_members();
    std::vector<CharacterId> captives_;
    std::vector<Formation> formations_;
    std::vector<Formation> selection_orders_;

    auto orders()
    {
        return std::array{std::span{formations_}, std::span{selection_orders_}} | std::views::join;
    }

    void clear_selection_orders(std::span<std::uint32_t const> members);
    std::vector<ServiceContract> contracts_;
    std::vector<CharacterId> dismissals_;
};

} // namespace lc1
