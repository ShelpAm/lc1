#pragma once

#include "character-input.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/world/game-world.hpp"
#include "support/check.hpp"
#include "support/save-slot.hpp"
#include <algorithm>

namespace tests {
inline lc1::CharacterInit copy_character_init(lc1::Character const &character)
{
    return {.keyid = character.id().value,
            .name = character.name(),
            .gender = character.gender(),
            .age = character.age(),
            .party = character.party(),
            .level = character.level(),
            .equipment = character.loadout().slots(),
            .main_hand = character.loadout().main_hand(),
            .model = character.model_config(),
            .animation_motion = character.animation_motion(),
            .control_style = character.control_style(),
            .health_lost = character.health().lost(),
            .base_walk_speed = character.base_walk_speed(),
            .run_speed_bonus = character.run_speed_bonus(),
            .stride_scale = character.stride_scale()};
}

struct TestInteraction {
    lc1::CharacterIntent player_intent{};
    bool interact = false;
    bool player_input_enabled = false;
    int response_index = -1;
};

inline void update_world(lc1::GameWorld &world, float delta_seconds, TestInteraction const &input)
{
    TestCharacterController controller{input.player_intent};
    auto &player = world.player(lc1::PlayerId{1});
    RestoreCharacterController restore{player, player.controller()};
    player.set_controller(&controller);
    world.update(delta_seconds, {{lc1::PlayerId{1},
                                  {.view = {.keyboard_enabled = input.player_input_enabled},
                                   .interact = input.interact,
                                   .response_index = input.response_index}}});
}

inline lc1::Character const &find(lc1::GameWorld const &world, std::uint32_t id)
{
    auto const characters = world.characters();
    auto const result = std::ranges::find_if(
        characters, [id](auto const *character) { return character->id().value == id; });
    check(result != characters.end(), "character exists in runtime roster");
    return **result;
}

} // namespace tests
