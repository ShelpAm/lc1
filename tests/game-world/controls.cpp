#include "game-world/fixture.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "player-input.hpp"
#include <cmath>
#include <fstream>
#include <limits>
#include <utility>

namespace tests {
void simultaneous_decisions()
{
    using namespace lc1;

    struct Observer final : CharacterController {
        Character const *peer{};
        glm::vec3 seen{};
        int calls{};

        CharacterIntent decide(float) override
        {
            ++calls;
            seen = peer->position();
            return {.move = {1, 0}};
        }
    } a, b;

    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &first = world.character(CharacterId{1});
    auto &last = world.character(CharacterId{2});
    first.set_controller(&a);
    last.set_controller(&b);
    a.peer = &last;
    b.peer = &first;
    for (int tick = 0; tick < 2; ++tick) {
        auto const start = first.position(), end = last.position();
        world.update(.05F, {});
        check(a.calls == tick + 1 && b.calls == tick + 1, "each scheduled controller decides once");
        check(a.seen == end && b.seen == start, "both controllers see pre-movement positions");
        check(first.position().x > start.x && last.position().x > end.x,
              "both decisions execute in their own tick");
    }
}

static void prepare_archer(TestSaveSlot const &slot)
{
    using namespace lc1;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.relations.value().diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    auto &record = *std::ranges::find(data.characters, 100025U, &SerializedCharacter::keyid);
    record.combat_behavior = CombatBehavior::Aggressive;
    record.courage = 1;
    record.main_hand = game::bow.keyid;
    record.bag = {{game::sword.keyid, 1}, {game::arrow.keyid, 2}};
    record.body_yaw = 180;
    record.z = 63;
    Save::write(slot.directory(), data);
}

void sidearm_checkpoint()
{
    using namespace lc1;
    TestSaveSlot slot;
    prepare_archer(slot);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    world.update(.05F, {});
    check(world.character({100025}).loadout().main_hand_id() == game::sword.keyid,
          "the archer switches to a sword before the checkpoint");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    world.character({1}).move(world.continent(), {0, 0, 20});
    for (int i = 0; i < 32; i++)
        world.update(.05F, {});
    auto const &archer = world.character({100025});
    check(archer.loadout().main_hand_id() == game::bow.keyid &&
              archer.bag().quantity_of(game::sword.keyid) == 1 &&
              !archer.bag().quantity_of(game::bow.keyid),
          "the archer resumes using the stowed bow after reload without duplicating gear");
}

void deferred_weapon_change()
{
    using namespace lc1;

    struct Observer final : CharacterController {
        Character const *archer{};
        bool saw_bow{};

        CharacterIntent decide(float) override
        {
            saw_bow = archer->loadout().ranged() && archer->bag().quantity_of(game::sword.keyid);
            return {};
        }
    } observer;

    TestSaveSlot slot;
    prepare_archer(slot);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &archer = world.character(CharacterId{100025});
    observer.archer = &archer;
    world.player(PlayerId{1}).set_controller(&observer);
    world.update(.05F, {});
    check(observer.saw_bow, "AI equipment changes remain invisible to other decisions");
    check(archer.loadout().main_hand_id() == game::sword.keyid &&
              archer.bag().quantity_of(game::bow.keyid) == 1 && archer.melee().active(),
          "the archer equips and attacks with the sidearm in the same execution pass");
}

void follow_detour()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    for (auto &record : data.characters) {
        if (record.keyid == 1 || record.keyid >= 100024) {
            record.base_walk_speed = 1.6F;
            record.run_speed_bonus = 1.9F;
            record.x = 0;
            record.z = record.keyid == 1        ? 42.F
                       : record.keyid == 100024 ? 47.F
                                                : 49.F + float(record.keyid - 100025) * 1.5F;
            record.body_yaw = 0;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &leader = world.player(PlayerId{1});
    auto &blocker = world.character(CharacterId{100024});
    auto const start = blocker.position();
    auto *party = leader.party();
    auto &first = world.character(CharacterId{100025});
    party->recruit(leader, first);
    auto advance = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            world.update(1.F / 60, {});
            for (auto id : party->members()) {
                auto const &member = world.character(id);
                for (auto other : party->members()) {
                    if (other <= id)
                        continue;
                    auto const &peer = world.character(other);
                    check(glm::distance(member.position(), peer.position()) + .001F >=
                              member.half_width() + peer.half_width(),
                          "following teammates cannot pass through one another");
                }
                check(glm::distance(member.position(), blocker.position()) + .001F >=
                          member.half_width() + blocker.half_width(),
                      "followers never cross through the blocker");
            }
        }
    };
    advance(135);
    check(first.position().z < start.z && glm::distance(first.position(), leader.position()) < 2.1F,
          "a follower sidesteps a stationary character and reaches the leader");
    for (unsigned id : {100026, 100027, 100028})
        party->recruit(leader, world.character(CharacterId{id}));
    advance(240);
    for (unsigned id : {100025, 100026, 100027, 100028}) {
        auto &follower = world.character(CharacterId{id});
        check(glm::distance(follower.position(), leader.position()) < 2.1F,
              "rear followers pass their teammates and reach the leader");
    }
    auto &last = world.character(CharacterId{100028});
    auto const settled = last.position();
    leader.set_body_yaw(90);
    advance(30);
    check(glm::distance(last.position(), settled) < .01F,
          "turning in place does not reposition settled followers");
}

void character_contacts()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    for (auto &record : data.characters) {
        if (record.keyid == 1 || record.keyid == 100024) {
            record.x = 0;
            record.z = record.keyid == 1 ? 46 : 44;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &actor = world.player(PlayerId{1});
    auto &npc = world.character(CharacterId{100024});
    auto const start = npc.position();
    TestInteraction forward{.player_intent = {.move = {0, -1}, .gait = lc1::Gait::Sprint}};
    update_world(world, .6F, forward);
    auto const distance = actor.position().z - start.z;
    check(npc.position() == start && distance >= actor.half_width() + npc.half_width() &&
              distance < actor.half_width() + npc.half_width() + .01F,
          "sprinting into a stationary NPC stops at the combined radii");
    update_world(world, .1F, {.player_intent = {.move = {1, -1}}});
    check(actor.position().x > .1F && glm::distance(actor.position(), npc.position()) >=
                                          actor.half_width() + npc.half_width(),
          "diagonal input slides around an NPC");
    npc.take_damage(npc.health().maximum());
    update_world(world, .4F, forward);
    check(actor.position().z < start.z, "a fallen NPC does not block movement");
    std::array obstacles{CharacterObstacle{start, .5F, 1.8F}};
    WorldCollision collision{world.continent(), {}, {}, nullptr, obstacles};
    auto hit = collision.move(start + glm::vec3{0, 0, 2}, {0, -5}, .3F, 1.8F);
    check(std::abs(hit.z - start.z - .8F) < .002F,
          "a single long sweep cannot tunnel through a wide character");
    CharacterGrid grid{obstacles};
    WorldCollision indexed{world.continent(), {}, {}, nullptr, {}, &grid};
    for (float offset : {-.7F, 0.F, .7F}) {
        auto const from = start + glm::vec3{offset, 0, 2};
        check(indexed.move(from, {0, -5}, .3F, 1.8F) == collision.move(from, {0, -5}, .3F, 1.8F),
              "grid preserves long sweeps and sliding on either side of an obstacle");
    }
    grid.publish(0, {start - glm::vec3{12, 0, 0}, .5F, 1.8F});
    check(indexed.move(start + glm::vec3{0, 0, 2}, {0, -5}, .3F, 1.8F).z < start.z,
          "a body crossing cells vacates its old position immediately");
    grid.publish(0, {start, .5F, 1.8F});
    check(indexed.move(start + glm::vec3{0, 0, 2}, {0, -5}, .3F, 1.8F) == hit,
          "the next mover sees the published body");
    auto above = collision.move(start + glm::vec3{0, 2, 2}, {0, -5}, .3F, 1.8F);
    check(above.z < start.z, "disjoint vertical spans pass freely");
    auto away = collision.move(start + glm::vec3{0, 0, .2F}, {0, 1}, .3F, 1.8F);
    check(away.z > start.z + 1, "overlapping spawn positions can separate");
}

void movement_during_npc_dialog()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    auto &npc = *std::ranges::find(data.characters, 100024U, &SerializedCharacter::keyid);
    npc.x = 1;
    npc.z = 62;
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto const &actor = world.player(player);
    auto const &talker = world.character(CharacterId{100024});
    world.update(world.dialogs().catalog().settings().initial_delay, {});
    auto const before = capture_world(world);
    check(before.character(talker.id()).dialog_partner == 100025 &&
              !before.players.at(player).dialog,
          "two nearby NPCs start talking without involving the player");
    InputState keys;
    GameInputRouter router{default_game_bindings(), GameInputContext::Gameplay};
    keys.on_key(Key::D, true);
    for (int step = 0; step < 2; ++step) {
        keys.begin_frame();
        router.update(keys);
        auto const input =
            PlayerCharacterController::read_input(router, {.keyboard_enabled = true});
        auto const previous = actor.position();
        world.update(0.1F, {{player, input}});
        auto const during = capture_world(world);
        check(during.character(talker.id()).dialog_partner == 100025 &&
                  (during.character(talker.id()).speech ||
                   during.character(CharacterId{100025}).speech) &&
                  during.player(player).pose.position().x > previous.x && actor.moving(),
              "held movement continues while NPC overhead speech remains visible");
    }
}

void crouch_checkpoint()
{
    TestSaveSlot checkpoint;
    lc1::GameWorld world{lc1::Save{checkpoint.directory()}, dialog_catalog, fixtures};
    update_world(world, 0.2F, {.player_intent = {.crouch = true}});
    auto const &player = world.player(lc1::PlayerId{1});
    check(player.posture().crouch() > 0, "player intent reaches crouch state");
    auto const state = lc1::capture_world(world);
    check(state.player(lc1::PlayerId{1}).crouch_amount == player.posture().crouch(),
          "snapshot publishes the animation's simulation-owned crouch progress");
    lc1::Save::write(checkpoint.directory(), world.snapshot());
    lc1::GameWorld restored{lc1::Save{checkpoint.directory()}, dialog_catalog, fixtures};
    auto const &loaded = restored.player(lc1::PlayerId{1});
    check(loaded.posture().crouch() == player.posture().crouch() &&
              loaded.height() == player.height() && loaded.body().height == player.body().height,
          "checkpoint restores crouch progress without shrinking the standing body");
}

void debug_flight_input()
{
    TestSaveSlot checkpoint;
    lc1::GameWorld world{lc1::Save{checkpoint.directory()}, dialog_catalog, fixtures};
    auto const id = lc1::PlayerId{1};
    world.update(0, {{id, {.toggle_debug_flight = true, .flight_vertical = 1}}});
    world.update(0.1F, {});
    check(world.player(id).debug_flying(), "flight toggle is consumed once across world ticks");
    auto const state = lc1::capture_world(world);
    check(state.player(id).pose.debug_flying, "snapshot publishes debug flight for camera and HUD");
    world.update(0, {{id, {.toggle_debug_flight = true}}});
    check(!world.player(id).debug_flying(), "a second toggle restores ordinary physics");
}

void proportions_checkpoint()
{
    TestSaveSlot checkpoint;
    lc1::GameWorld world{lc1::Save{checkpoint.directory()}, dialog_catalog, fixtures};
    auto &character = world.player(lc1::PlayerId{1});
    auto const body = character.body();
    auto const position = character.position();
    lc1::CharacterProportions const proportions{.scale = 2, .leg_height_scale = 1.5F};
    lc1::PlayerControls controls;
    controls.proportions = lc1::ProportionsRequest{character.id(), proportions};
    world.update(0, {{lc1::PlayerId{1}, controls}});
    auto const standing = character.standing_body();
    check(character.proportions() == proportions && character.position() == position &&
              std::abs(standing.height - body.height * 2.55F) < 0.0001F &&
              standing.half_width == body.half_width * 2,
          "proportion request resizes collision from the base body while preserving foot position");
    auto const snapshot = lc1::capture_world(world);
    check(snapshot.player(lc1::PlayerId{1}).proportions == proportions &&
              snapshot.player(lc1::PlayerId{1}).pose.body.eye_height == standing.eye_height,
          "snapshot publishes proportions and resized fallback eye height");
    world.update(0, {});
    check(character.standing_body().height == standing.height,
          "proportion changes are absolute and do not compound on subsequent ticks");
    lc1::Save::write(checkpoint.directory(), world.snapshot());
    lc1::GameWorld restored{lc1::Save{checkpoint.directory()}, dialog_catalog, fixtures};
    check(restored.player(lc1::PlayerId{1}).proportions() == proportions &&
              restored.player(lc1::PlayerId{1}).body().height == body.height &&
              restored.player(lc1::PlayerId{1}).standing_body().height == standing.height,
          "checkpoint preserves base body and multipliers without applying scale twice");
}

void melee_damage_and_save()
{
    TestSaveSlot save;
    auto data = lc1::Save{save.directory()}.data();
    data.session.example = 0;
    auto &weapon = *std::ranges::find(data.weapons, 1001U, &lc1::SerializedWeapon::keyid);
    weapon.attack = 10;
    weapon.range = 1.5F;
    weapon.model = lc1::ModelConfig{};
    auto &player_config = *std::ranges::find(data.characters, 1U, &lc1::SerializedCharacter::keyid);
    player_config.main_hand = 1001;
    auto &target_state =
        *std::ranges::find(data.characters, 100025U, &lc1::SerializedCharacter::keyid);
    target_state.z = 63;
    lc1::Save::write(save.directory(), data);
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    auto &target = world.character(lc1::CharacterId{100025});
    float const maximum = target.health().maximum();
    update_world(world, 0, {.player_intent = {.swing_weapon = true}});
    auto const before = lc1::capture_world(world);
    world.update(0.1F, {});
    check(target.health().current() == maximum, "world attack windup causes no damage");
    world.update(0.2F, {});
    auto after = lc1::capture_world(world);
    auto const &hit = after.character(target.id());
    check(hit.health == maximum - 10 && hit.hit_sequence == 1 && !hit.dead,
          "world resolves melee damage into a health and reaction snapshot");
    check(before.character(target.id()).health == maximum,
          "damage does not mutate an already published snapshot");
    check(!world.dialogs().can_start(world.player(lc1::PlayerId{1}), target),
          "hit stun prevents conversations");
    lc1::Save::write(save.directory(), world.snapshot());
    lc1::GameWorld injured{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    check(injured.character(target.id()).health().current() == maximum - 10,
          "save round trip preserves partial damage");
    target.take_damage(maximum);
    world.update(0.7F, {});
    lc1::Save::write(save.directory(), world.snapshot());
    lc1::GameWorld restored{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    auto const dead = lc1::capture_world(restored).character(target.id());
    check(dead.dead && dead.health == 0 && dead.reaction_time == 0.6F,
          "loading a dead character restores the final fallen pose");
    check(!restored.dialogs().can_start(restored.player(lc1::PlayerId{1}),
                                        restored.character(target.id())),
          "a corpse cannot enter a conversation after loading");
    // State records may omit health_lost: only that field defaults to full health.
    auto const path = save.directory() / "characters.yaml";
    std::ifstream input{path};
    std::string legacy;
    for (std::string line; std::getline(input, line);)
        if (line.find("health_lost:") == std::string::npos)
            legacy += line + '\n';
    input.close();
    {
        std::ofstream output{path};
        output << legacy;
    }
    lc1::GameWorld old_save{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    check(old_save.character(target.id()).health().current() == maximum,
          "old saves default to full health");
    data = world.snapshot();
    auto &state =
        *std::ranges::find(data.characters, target.id().value, &lc1::SerializedCharacter::keyid);
    state.health_lost = std::numeric_limits<float>::quiet_NaN();
    bool rejected = false;
    try {
        lc1::Save::write(save.directory(), data);
    }
    catch (lc1::Error const &) {
        rejected = true;
    }
    check(rejected, "invalid saved health is rejected before writing");
}

void world_applies_control()
{
    TestSaveSlot save;
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    auto const before = world.player(lc1::PlayerId{1}).position();
    update_world(
        world, 0.5F,
        {.player_intent = {
             .move = {1, 0}, .body_yaw = -90, .look = glm::vec2{0, 10}, .face_movement = false}});
    check(std::abs(world.player(lc1::PlayerId{1}).position().x - before.x -
                   world.player(lc1::PlayerId{1}).walk_speed() * 0.5F) < 0.001F,
          "world applies movement with the full elapsed time");
    check(world.player(lc1::PlayerId{1}).body_yaw() == -90 &&
              world.player(lc1::PlayerId{1}).look_pitch() == 10,
          "world applies orientation without a view or controller update");
    auto const pose = world.player(lc1::PlayerId{1}).position();
    bool rejected = false;
    try {
        update_world(world, 0.1F,
                     {.player_intent = {.move = {0, 1},
                                        .body_yaw = std::numeric_limits<float>::quiet_NaN()}});
    }
    catch (lc1::Error const &) {
        rejected = true;
    }
    check(rejected && world.player(lc1::PlayerId{1}).position() == pose,
          "invalid control is rejected before mutating the player");
}

void attack_animation_timing()
{
    TestSaveSlot save;
    auto data = lc1::Save{save.directory()}.data();
    auto &record = *std::ranges::find(data.characters, 1U, &lc1::SerializedCharacter::keyid);
    record.main_hand = 1001;
    lc1::ModelConfig model;
    model.nodes.value().push_back({.name = "Body"});
    lc1::ModelAnimationConfig clip{.name = "Attack", .channels = {}};
    lc1::ModelAnimationChannelConfig channel;
    channel.node = 0;
    channel.path = lc1::scene::AnimationChannel::Path::Rotation;
    channel.times = {0, 3};
    channel.values = {{0, 0, 0}, {0, 20, 0}};
    clip.channels.push_back(channel);
    model.animations.value().push_back(clip);
    model.attack_animation.value() = "Attack";
    record.model.value() = model;
    auto &weapon = *std::ranges::find(data.weapons, 1001U, &lc1::SerializedWeapon::keyid);
    weapon.attack_duration = .8F;
    weapon.model.value().path = "missing.glb";
    weapon.model.value().action_animation = "Swing";
    lc1::Save::write(save.directory(), data);
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    auto const saved = world.snapshot();
    auto const saved_weapon =
        std::ranges::find(saved.weapons, 1001U, &lc1::SerializedWeapon::keyid);
    check(saved_weapon != saved.weapons.end() && saved_weapon->attack_duration.value() == .8F,
          "weapon gameplay duration survives a snapshot without loading the model");
    lc1::PlayerControls controls;
    controls.view.keyboard_enabled = true;
    controls.swing_weapon = true;
    controls.movement = {1, 0};
    auto const before = world.player(lc1::PlayerId{1}).position();
    world.update(0, {{lc1::PlayerId{1}, controls}});
    controls.swing_weapon = false;
    world.update(.4F, {{lc1::PlayerId{1}, controls}});
    auto const state = lc1::capture_world(world);
    check(std::abs(state.player(lc1::PlayerId{1}).attack_progress - 0.5F) < 0.0001F &&
              world.player(lc1::PlayerId{1}).position().x == before.x,
          "three-second body animation follows the 0.8-second weapon timeline");
}

void player_movement_and_save()
{
    TestSaveSlot save;
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    auto const original = world.player(lc1::PlayerId{1}).id();
    auto const target = lc1::CharacterId{world.snapshot().session.example};
    world.update(0.4F, {{lc1::PlayerId{1}, {.crouch = true}}});
    auto const crouch = world.character(original).posture().crouch();
    check(crouch == 1, "original character is fully crouched before transfer");
    check(world.transfer_control(lc1::PlayerId{1}, target), "transfer to example succeeds");
    check(world.player(lc1::PlayerId{1}).id() == target && !world.character(original).controller(),
          "old character has no controller after transfer");
    auto const original_position = world.character(original).position();
    auto const before = world.player(lc1::PlayerId{1}).position();
    world.update(
        0.1F,
        {{lc1::PlayerId{1},
          {.view = {.keyboard_enabled = true}, .movement = {0, 1}, .gait = lc1::Gait::Sprint}}});
    auto const distance = glm::length(world.player(lc1::PlayerId{1}).position() - before);
    check(distance > world.player(lc1::PlayerId{1}).walk_speed() * 0.1F,
          "Shift sprint reaches the newly controlled character");
    check(world.character(original).position() == original_position,
          "released character does not follow the transferred AI patrol");
    check(world.character(original).posture().crouch() == crouch,
          "released character retains its crouch pose without a controller");
    auto const running = lc1::capture_world(world);
    check(running.player(lc1::PlayerId{1}).running && running.player(lc1::PlayerId{1}).moving,
          "player character publishes running movement from the simulation tick");
    check(lc1::interpolate_world(running, running, 1.0F).player(lc1::PlayerId{1}).moving,
          "repeated render samples of one tick keep the movement animation active");
    world.update(0.1F, {{lc1::PlayerId{1}, {}}});
    auto const stopped = lc1::capture_world(world).player(lc1::PlayerId{1});
    check(!stopped.running && !stopped.moving, "stopping returns to idle animation state");
    lc1::Save::write(save.directory(), world.snapshot());
    lc1::GameWorld restored{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    check(restored.player(lc1::PlayerId{1}).id() == target,
          "checkpoint restores transferred control");
    auto *controller = world.player(lc1::PlayerId{1}).controller();
    check(world.transfer_control(lc1::PlayerId{1}, original) &&
              world.player(lc1::PlayerId{1}).controller() == controller &&
              !world.character(target).controller(),
          "transfer back to an uncontrolled character keeps the player controller");
}

void control_physics_camera_order()
{
    TestSaveSlot save;
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    lc1::PlayerView view{world.continent(), world.player(lc1::PlayerId{1}).position()};
    world.player(lc1::PlayerId{1}).set_body_yaw(25);
    world.player(lc1::PlayerId{1}).set_look_angles(10, 5);
    view.toggle(world.player(lc1::PlayerId{1}));
    check(world.player(lc1::PlayerId{1}).body_yaw() == 25 &&
              world.player(lc1::PlayerId{1}).look_yaw() == 10 &&
              world.player(lc1::PlayerId{1}).look_pitch() == 5,
          "view switching leaves character pose unchanged until the world applies intent");
    auto const before_control = world.player(lc1::PlayerId{1}).position();
    lc1::InputState devices;
    devices.on_key(lc1::Key::Space, true);
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    input.update(devices);
    view.update_view_mode({.recenter_held = true}, world.player(lc1::PlayerId{1}));
    lc1::PlayerControls controls;
    lc1::PlayerCharacterController player_controller{controls};
    world.player(lc1::PlayerId{1}).set_controller(&player_controller);
    view.prepare_input({}, true, true);
    check(world.player(lc1::PlayerId{1}).position() == before_control &&
              world.player(lc1::PlayerId{1}).on_ground(),
          "resolving view input does not mutate world state");
    controls = lc1::PlayerCharacterController::read_input(input, view.character_input());
    world.update(0.1F, {});
    view.update_camera(0.1F, world.player(lc1::PlayerId{1}));
    check(!world.player(lc1::PlayerId{1}).on_ground() &&
              world.player(lc1::PlayerId{1}).position().y > 0,
          "jump input reaches physics in the same frame");
    check(view.camera().position() == world.player(lc1::PlayerId{1}).eye_position(),
          "camera follows the resolved physics pose in the same frame");
    auto const before = world.player(lc1::PlayerId{1}).position();
    devices.begin_frame();
    devices.on_key(lc1::Key::W, true);
    devices.on_key(lc1::Key::D, true);
    input.update(devices);
    view.update_view_mode({}, world.player(lc1::PlayerId{1}));
    view.prepare_input({500, 500}, false, false);
    controls = lc1::PlayerCharacterController::read_input(input, view.character_input());
    world.update(0, {});
    check(world.player(lc1::PlayerId{1}).position() == before &&
              world.player(lc1::PlayerId{1}).body_yaw() == 0,
          "disabled controls cannot move or turn the player");
}
} // namespace tests
