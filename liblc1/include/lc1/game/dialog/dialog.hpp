#pragma once

#include "lc1/game/dialog/dialog-line.hpp"
#include <rfl/DefaultVal.hpp>

#include <cstdint>
#include <filesystem>
#include <list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lc1 {

class Character;

enum class DialogRole { Talker, Target };
enum class DialogCondition {
    Always,
    CanRecruit,
    CanBeRecruited,
    SameParty,
    WantsPay,
    CanCommand,
    TalkerHurt,
    TargetHurt,
    TargetWaiting,
    TargetHasShield,
    TargetHasSpear,
    TargetHasBow,
    TargetOutOfArrows,
    TargetCaptive,
    TargetOwedPay
};
enum class DialogAction {
    None,
    Recruit,
    Dismiss,
    Follow,
    Wait,
    Craft,
    SalvageMore,
    SalvageLess,
    SalvageReview,
    Salvage,
    BuyGrain,
    SellGrain,
    BuyWood,
    SellWood,
    BuyMeal,
    RentBed,
    CheckOut,
    TreatTraveller,
    CollectBounty
};
enum class DialogTrigger { Interaction, Nearby };

struct DialogChoice {
    std::string id;
    DialogCondition condition;
    DialogAction action;
    DialogRole recruiter;
    int npc_priority;
    std::string next; // Reserved target "end" closes the conversation.
    rfl::DefaultVal<std::string> recipe{};
    rfl::DefaultVal<bool> show_unavailable{false};
    rfl::DefaultVal<DialogRole> customer{DialogRole::Talker};
};

struct DialogNode {
    std::string id;
    DialogRole speaker;
    DialogRole respondent;
    std::vector<DialogChoice> choices;
    rfl::DefaultVal<std::uint32_t> salvage_item{};
    rfl::DefaultVal<Bulletin> bulletin{Bulletin::None};
};

struct DialogScript {
    int version;
    std::string entry;
    std::vector<DialogNode> nodes;

    static DialogScript load(std::filesystem::path const &path);
    void validate() const;
};

struct DialogRule {
    DialogTrigger trigger;
    std::uint32_t talker; // Zero matches any character.
    std::uint32_t target;
    std::vector<DialogCondition> conditions; // All must match; first matching rule wins.
    std::string dialog;
    rfl::DefaultVal<std::uint32_t> minimum_target_renown{0};
    rfl::DefaultVal<float> idle_chat_interval{0};
    rfl::DefaultVal<std::vector<std::string>> openings{};
};

struct DialogSettings {
    float start_distance;
    float end_distance;
    float line_seconds;
    float cooldown_seconds;
    float initial_delay;
    float max_duration;
};

// Immutable content. IDs, rather than filenames or node IDs, identify conversations.
class DialogCatalog {
  public:
    explicit DialogCatalog(std::filesystem::path const &path);
    DialogScript const &script(std::string_view id) const;
    DialogRule const *match(Character const &talker, Character const &target,
                            DialogTrigger trigger) const;
    std::string_view select(Character const &talker, Character const &target,
                            DialogTrigger trigger) const;

    DialogSettings const &settings() const;

    auto const &scripts() const { return scripts_; }

  private:
    std::map<std::string, DialogScript, std::less<>> scripts_;
    std::vector<DialogRule> rules_;
    DialogSettings settings_;
};

struct DialogPlayer {
    Character const *character; // Non-null, human-controlled participant.
    bool accepts_requests;
};

// A single conversation. The validated script and participants must outlive it.
class Dialog {
  public:
    explicit Dialog(DialogScript const &script);
    Dialog(DialogScript &&) = delete;
    Dialog(DialogScript const &&) = delete;

    bool start(Character &talker, Character &target);
    // Only the current respondent may choose. A chosen response is displayed before advancing.
    void respond(Character &character, int response_index);
    void advance(Character const &character);
    void update(float delta_seconds, bool automatic_response, float line_seconds);

    Character *talker() const;

    Character *target() const;

    Character *speaker() const;
    Character *respondent() const;
    bool contains(Character const &character) const;

    bool displaying_response() const;

    DialogLine line(std::string_view dialog_id) const;

    // The world supplies offers only for player-initiated conversations with a merchant.
    void offer_delivery(DialogDelivery offer);
    DialogDelivery const *current_delivery() const;

    void withdraw_delivery() { state_.delivery->fee = 0; }

    void offer_bounties(std::vector<DialogBounty> offers);
    DialogBounty const *current_bounty() const;
    DialogBounty const *bounty_request(Character const &actor, int response_index) const;
    void resolve_bounty(bool success);

    std::size_t response_count() const;

    Bulletin bulletin() const;
    std::string_view current_node_id() const;
    std::string_view response_id(std::size_t index) const;
    DialogAction response_action(std::size_t index) const;
    bool response_available(std::size_t index) const;
    void clear();

  private:
    friend class DialogSystem;
    // Only the catalog can supply a validated alternative to the script entry.
    bool start(Character &talker, Character &target, std::string_view opening);
    std::span<std::string_view const> market_choices() const;
    void begin_response(std::string_view id, std::string_view next = {});
    void finish_response();
    Character *participant(DialogRole role) const;
    bool available(DialogChoice const &choice) const;
    void enter(std::string_view node_id);
    void refresh(bool quantity_changed = false);

    // Both views borrow script strings or static market replies. An empty next
    // resumes the merchant's current topic instead of entering a script node.
    struct Reply {
        std::string_view id, next;
    };

    struct DialogState {
        std::size_t node_index{}, opening_index{};
        std::vector<std::size_t> visible_choices;
        std::optional<Reply> pending_choice;
        bool instant = false;
        float elapsed{};
        // Non-owning participants; both must outlive the active conversation.
        Character *target{};
        Character *talker{};
        std::vector<DialogDetail> details;
        std::vector<DialogBounty> bounties;
        std::optional<std::size_t> bounty_index;
        std::optional<DialogDelivery> delivery;
        bool quoted = false;
        std::uint32_t salvage_quantity{1}, salvage_held{}, salvage_reward{};
    };

    DialogScript const *script_; // Required borrow; outlives this conversation.
    DialogState state_{};
};

// Local gameplay coordination, independent of rendering, input and window APIs.
// Participants must outlive active use; teardown does not dereference them. Session pointers are
// borrowed until the next update() or interruption of that session; a character can participate in
// at most one active session.
class DialogSystem {
  public:
    explicit DialogSystem(std::filesystem::path const &catalog_path);
    DialogSystem(DialogSystem const &) = delete;
    DialogSystem &operator=(DialogSystem const &) = delete;
    DialogSystem(DialogSystem &&) = delete;
    DialogSystem &operator=(DialogSystem &&) = delete;
    ~DialogSystem() = default;

    DialogCatalog const &catalog() const;

    Dialog *find(Character const &character);
    Dialog const *find(Character const &character) const;
    std::string_view dialog_id(Character const &character) const;
    bool can_start(Character const &talker, Character const &target,
                   DialogTrigger trigger = DialogTrigger::Interaction) const;
    bool start(Character &talker, Character &target,
               DialogTrigger trigger = DialogTrigger::Interaction);
    bool interrupt(Character const &character);
    // Release all participant borrows before their world is destroyed.
    void clear() noexcept;
    // Clear runtime state and restart the ambient-conversation delay after loading a world.
    void reset() noexcept;
    // Non-null, unique participants; human-controlled characters never answer automatically.
    // Request acceptance is independently gated for each player.
    // With a post-movement X index, characters must be in ID order and
    // by_x must cover the same roster. Both spans are borrowed for this call.
    void update(float delta_seconds, std::span<Character *const> characters,
                std::span<DialogPlayer const> players, std::span<Character *const> by_x = {});

  private:
    struct Session {
        std::string id;
        Character *talker;
        Character *target;
        Dialog dialog;
        float elapsed{};
    };

    DialogRule const *eligible_rule(Character const &talker, Character const &target,
                                    DialogTrigger trigger) const;
    bool cooling_down(Character const &character) const;
    void finish(Session &session);

    DialogCatalog catalog_; // Precedes sessions borrowing its immutable scripts.
    std::list<Session> sessions_;
    // Stable list nodes; remove both entries before erasing their session.
    std::unordered_map<Character const *, Session *> participant_sessions_;
    std::unordered_map<std::uint32_t, float> cooldowns_;
    // Rules are borrowed from the immutable catalog_. Each speaker advances independently.
    std::unordered_map<DialogRule const *, std::unordered_map<std::uint32_t, std::size_t>> visits_;
    float initial_delay_;
    double ambient_seconds_ = 0;
    // Scratch buffers only: roster borrows are released before update returns.
    std::vector<Character *> ordered_;
    std::vector<Character *> by_x_;
};

} // namespace lc1
