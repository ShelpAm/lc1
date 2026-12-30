#pragma once
#include "lc1/game/dialog/dialog-line.hpp"
#include <filesystem>
#include <map>
#include <string_view>

namespace lc1 {
class DialogCatalog;
struct CharacterSnapshot;
enum class Greeting : std::uint8_t;

class WorldNames {
  public:
    explicit WorldNames(std::filesystem::path const &locale);
    std::string const &character(CharacterId id, std::string const &original) const;
    std::string const &character(CharacterSnapshot const &person) const;
    std::string const &sign(std::string const &id) const;

    std::string const &greeting(Greeting kind) const { return greetings_.at(kind); }

    std::u32string const &codepoints() const { return codepoints_; }

  private:
    struct Entry {
        std::string original, display;
    };

    std::map<CharacterId, Entry> residents_;
    std::map<std::string, std::string> signs_;
    std::map<Greeting, std::string> greetings_;
    std::u32string codepoints_;
};

// One locale. All authored branches are resolved before uploading the fixed font atlas.
class DialogPresentation {
  public:
    DialogPresentation(DialogCatalog const &catalog, std::filesystem::path const &locale);

    std::string const &item_name(std::uint32_t id) const { return items_.at(id); }

    WorldNames const &names() const { return names_; }

    std::string talk(std::string_view target) const;
    std::string speech(DialogLine const &line) const;
    std::string response(DialogLine const &line, std::string const &choice) const;

    std::string const &end_conversation() const { return labels_.end_conversation; }

    float line_seconds() const { return line_seconds_; }

    std::u32string const &codepoints() const { return codepoints_; }

  private:
    std::string expand(std::string const &pattern, DialogLine const &line) const;
    WorldNames names_;
    float line_seconds_;

    struct Node {
        std::string text;
        std::map<std::string, std::string> choices;
    };

    using Script = std::map<std::string, Node>;

    struct Labels {
        std::string talk, end_conversation, wages, mercenary, volunteer, offer, attack, renown,
            poor, empty, salvage, no_room, changed, required, receive, input, output, missing, full;
        std::string robbery, hunt, earned, supply, delivery, quiet, no_jobs, grain_left, resolved,
            eyewitness, unknown_source;
        std::string shortage, delivery_ask, delivery_bye, delivery_withdrawn;
        std::string bounty_ask, bounty_offer, bounty_accept, bounty_next, bounty_previous,
            bounty_back, bounty_accepted, bounty_unavailable, bounty_payable, bounty_collect,
            bounty_paid;
    };

    std::map<std::string, Script> scripts_;
    std::map<std::uint32_t, std::string> items_;
    Labels labels_;
    std::u32string codepoints_;
};
} // namespace lc1
