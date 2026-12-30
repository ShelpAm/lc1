#pragma once
#include "lc1/game/character/character-id.hpp"
#include "lc1/game/party/service.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace lc1 {
struct DialogWages {
    std::uint32_t weekly;
    std::uint64_t arrears;
};

struct DialogRecruitment {
    Recruitment terms;
    int level;
    std::uint32_t renown;
    bool affordable;

    struct Weapon {
        std::uint32_t item;
        float attack;
    };

    std::optional<Weapon> weapon{};
};

struct DialogSalvage {
    std::uint32_t item, selected, held, price;
    std::uint64_t reward;
    bool capacity_exceeded;
    bool quantity_changed = false;
};

struct DialogCraft {
    struct Input {
        std::uint32_t item, held, quantity;
    };

    struct Output {
        std::uint32_t item, quantity;
    };

    std::vector<Input> inputs;
    std::vector<Output> outputs;
    bool can_craft;
};

struct DialogBounty {
    unsigned camp, defenders, reward;
    float x, z;
    enum class Status { Offered, Payable, Accepted, Paid, Unavailable };
    Status status = Status::Offered;

    bool pending() const { return status == Status::Offered || status == Status::Payable; }
};

struct DialogDelivery {
    unsigned quantity, fee; // Zero fee means the merchant withdrew the offer.
};

enum class Bulletin { None, News, Jobs, Land };

struct DialogBulletin {
    Bulletin topic;
    std::optional<unsigned> grain;
    unsigned delivery_fee;

    struct Incident {
        CharacterId trader, raider;
        std::string trader_name, raider_name;
        float x, z;
        unsigned minutes_ago, stolen, bounty;
        bool earned;
        CharacterId source;
        std::string source_name;
    };

    std::optional<Incident> incident{};
};

using DialogDetail = std::variant<DialogWages, DialogRecruitment, DialogSalvage, DialogCraft,
                                  DialogBulletin, DialogDelivery>;

// Own all values so a snapshot can outlive the participants and the script.
struct DialogLine {
    std::string dialog_id, node_id, choice_id;
    CharacterId talker_id{}, target_id{};
    std::string talker_name, target_name;
    std::uint32_t salvage_reward{};
    std::vector<DialogDetail> details;
    std::optional<DialogBounty> bounty{};
    bool shortage = false;
    bool instant = false;
};
} // namespace lc1
