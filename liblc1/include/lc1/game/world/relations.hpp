#pragma once
#include <cstdint>
#include <vector>

namespace lc1 {
enum class DiplomaticStatus { Peace, War, Alliance, Truce };

struct FactionRelation {
    std::uint32_t first, second;
    int opinion = 0;
    DiplomaticStatus status = DiplomaticStatus::Peace;
};

struct Grudge {
    std::uint32_t holder, target;
};

struct Crime {
    std::uint32_t offender, faction;
    std::uint32_t assaults = 0, murders = 0, fine = 0;
    float sentence = 0;

    float detention_duration() const { return murders ? 15.F : 5.F; }
};

struct Duel {
    std::uint32_t first, second;
};

struct Raid {
    std::uint32_t raider, faction;
};

struct Relations {
    std::vector<FactionRelation> diplomacy{};
    std::vector<Grudge> grudges{};
    std::vector<Crime> crimes{};
    std::vector<Duel> duels{};
    std::vector<std::uint32_t> guards{};
    std::vector<Raid> raids{};
    FactionRelation relation(std::uint32_t a, std::uint32_t b) const;
    bool at_war(std::uint32_t a, std::uint32_t b) const;
    bool detained(std::uint32_t id) const;
    bool wanted(std::uint32_t offender, std::uint32_t faction) const;
    bool dueling(std::uint32_t a, std::uint32_t b) const;
    bool resents(std::uint32_t holder, std::uint32_t target) const;
};
enum class SocialAction {
    War,
    Peace,
    Alliance,
    Truce,
    Improve,
    Insult,
    Duel,
    Yield,
    Grudge,
    Forgive,
    PayFine,
    Trade,
    Raid,
    StopRaiding,
    Loot,
    Supply,
    Buy,
    Sell,
    Tend,
    Capture,
    Ransom,
    Escape,
    BuyHorse,
    Ride,
    Commission,
    Collect,
    PurchaseLand,
    ExpandFarm,
    Harvest,
    Deliver,
    Claim
};

struct SocialRequest {
    SocialAction action;
    std::uint32_t target;
    std::uint32_t item = 0;
};
} // namespace lc1
