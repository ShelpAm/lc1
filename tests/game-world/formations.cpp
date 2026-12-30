#include "game-world/fixture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include <cmath>
#include <deque>
#include <iostream>

namespace tests {
using namespace lc1;

void formation_layouts()
{
    Formation g{.members = {1, 2, 3, 4, 5, 6, 7, 8}, .x = 3, .z = 5, .spacing = 1.4F};
    auto layout = [&](FormationShape shape) {
        g.shape = shape;
        auto slots = formation_slots(g, .6F);
        check(slots.size() == g.members.size(), "one slot per soldier");
        for (auto const &a : slots)
            for (auto const &b : slots)
                if (&a != &b)
                    check(glm::distance(a.position, b.position) >= .6F,
                          "even dense formations leave room for the collision bodies");
        return slots;
    };
    using enum FormationShape;
    auto const loose_slots = layout(Unformed);
    for (auto const &a : loose_slots)
        for (auto const &b : loose_slots)
            if (&a != &b)
                check(glm::distance(a.position, b.position) - 2 * FormationGoal{}.stop_distance() >=
                          1.2F - .001F,
                      "a late arrival can pass between two stopped companions");
    auto line = layout(Line);
    check(line.front().position.y == line.back().position.y, "line presents a single front");
    check(layout(Column).back().position.y > line.back().position.y,
          "column forms behind its front");
    check(layout(Loose).back().position.x > line.back().position.x,
          "loose order increases spacing");
    auto wedge = layout(Wedge);
    check(wedge[0].position.x == g.x && wedge[1].position.x < g.x && wedge[2].position.x > g.x,
          "wedge opens behind a centred point");
    auto wall = layout(ShieldWall);
    check(wall[0].front && !wall.back().front, "shield wall reserves a supporting rank");
    for (auto shape : {Circle, Square})
        for (auto s : layout(shape))
            check(glm::dot(s.position - glm::vec2{g.x, g.z}, s.facing) > 0,
                  "perimeter soldiers face out");
    auto centers = deployment_centers({g, g}, {0, 0}, 0, 0, .6F);
    check(centers.front().x < 0 && centers.back().x > 0,
          "whole-army movement assigns distinct adjacent fronts");
    g.members.push_back(9);
    auto square = layout(Square);
    check(!square.back().front && square.back().position == glm::vec2{g.x, g.z},
          "a filled square protects its centre");
    g.members.pop_back();
    g.passage = 1;
    auto narrow = layout(Line);
    check(narrow.front().position.x == narrow.back().position.x,
          "temporary single file fits a narrow passage");
    g.passage = 0;
    check(layout(Line).back().position == line.back().position,
          "normal frontage returns after clearing the passage");
}

void formation_depth()
{
    using enum FormationShape;
    using enum LayoutCommand;
    Formation g{.shape = Line};
    g.members.resize(24);
    g.adjust(MoreRows);
    g.adjust(MoreRows);
    check(g.effective_depth() == 3 && g.effective_width() == 8,
          "24 people in three ranks have eight files");
    g.members.pop_back();
    auto slots = formation_slots(g, .6F);
    check(slots.size() == 23 && slots[7].position.y == slots[0].position.y &&
              slots[8].position.y > slots[7].position.y &&
              slots[16].position.y > slots[15].position.y &&
              std::abs(slots[16].position.x + slots.back().position.x) < .001F,
          "incomplete ranks remain centred behind the main line");
    g.adjust(Widen);
    check(!g.depth.value() && g.effective_width() == 9, "explicit frontage replaces depth");
    g.adjust(MoreRows);
    check(!g.columns && g.effective_depth() == 4, "depth replaces frontage");
    g.set_width(2);
    check(!g.depth.value() && g.effective_width() == 2, "dragging out a line overrides rank count");
    g.shape = Column;
    check(!g.layout_options()[4].enabled && !g.layout_options()[5].enabled,
          "column controls files only");
    g.shape = Wedge;
    g.adjust(Automatic);
    auto narrow = formation_slots(g, .6F);
    g.adjust(OpenWedge);
    auto wide = formation_slots(g, .6F);
    check(wide[2].position.x > narrow[2].position.x && wide[2].position.y < narrow[2].position.y,
          "wider angle broadens the wings");
    g.adjust(Thicken);
    auto thick = formation_slots(g, .6F);
    check(!thick.back().front && thick.back().position.y < wide.back().position.y,
          "nested wedges reduce wing length");
    g.members.resize(5);
    check(g.effective_depth() == 1 && !g.layout_options()[4].enabled,
          "casualties clamp wedge thickness");
    for (auto shape : {Circle, Square}) {
        g.shape = shape;
        g.adjust(Automatic);
        g.members.resize(shape == Square ? 16 : 13);
        if (g.effective_depth() == 1)
            g.adjust(MoreLayers);
        auto multi = formation_slots(g, .6F);
        check(g.effective_depth() == 2 && multi.front().front && !multi.back().front,
              "enough members form two perimeters");
        g.adjust(FewerLayers);
        auto single = formation_slots(g, .6F);
        check(std::ranges::all_of(single, &FormationSlot::front),
              "reducing to one layer clears the interior");
        g.adjust(MoreLayers);
        g.passage = 1;
        auto file = formation_slots(g, .6F);
        check(std::ranges::all_of(file, [](auto const &s) { return s.position.x == 0; }) &&
                  g.depth.value() == 2,
              "temporary passage leaves chosen depth intact");
        g.passage = 0;
        check(formation_slots(g, .6F).back().position == multi.back().position,
              "leaving the passage restores the inner perimeter");
        g.members.pop_back();
        check(g.effective_depth() == 1 && !g.layout_options()[4].enabled,
              "a depleted perimeter cannot keep an incomplete inner layer");
    }
    for (auto shape : {Unformed, Line, Column, Loose, ShieldWall, Circle, Square, Wedge}) {
        g.shape = shape;
        g.spacing = .8F;
        g.yaw = 37;
        for (unsigned count = 1; count <= 65; ++count) {
            g.members.resize(count);
            g.depth = 0U;
            g.columns = 0;
            for (auto angle : {60, 90, 120}) {
                g.wedge_angle = angle;
                for (unsigned depth : {0U, 1U, 2U, 3U, 12U}) {
                    g.depth = depth;
                    auto layout = formation_slots(g, .85F);
                    check(layout.size() == count, "no layout loses a soldier");
                    for (auto const &a : layout) {
                        check(std::abs(glm::length(a.facing) - 1) < .001F,
                              "every soldier has unit facing");
                        for (auto const &b : layout)
                            if (&a != &b)
                                check(glm::distance(a.position, b.position) >= .85F,
                                      "adjusted formations preserve collision clearance");
                    }
                }
                if (shape != Wedge)
                    break;
            }
        }
    }
}

void neutral_attack_order()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    for (auto &c : data.characters) {
        if (c.keyid == 2) {
            c.x = 4;
            c.main_hand = 1001;
            c.combat_behavior = CombatBehavior::Defensive;
        }
        if (c.keyid == 100024)
            c.x = 8;
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId id{1};
    auto &leader = world.player(id);
    auto &soldier = world.character(CharacterId{2});
    auto &target = world.character(CharacterId{100024});
    target.set_controller(nullptr);
    using enum FormationAction;
    world.update(0, {{id,
                      {.formation_orders = {{.action = Assign, .number = 1, .members = {2}},
                                            {.action = Order,
                                             .number = 1,
                                             .order = FormationOrder::Charge,
                                             .target = target.id().value}}}}});
    auto const &group = leader.party()->formations().front();
    check(group.target == target.id().value && !world.is_hostile(leader, target) &&
              world.relations().crimes.empty(),
          "explicit orders select a neutral without starting a fight before contact");
    for (int i = 0; i < 160 && !target.hit_sequence(); ++i)
        world.update(.02F, {});
    check(target.hit_sequence() && world.is_hostile(target, leader) &&
              world.relations().wanted(soldier.id().value, target.party()->faction()),
          "the first ordered strike on a neutral leader is deliberate");
    check(!leader.melee().sequence(), "the commander need not attack personally");
}

void formation_recall()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    Relations relations;
    relations.diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
    data.session.relations = relations;
    for (auto &c : data.characters) {
        if (c.keyid == 2) {
            c.x = 4;
            c.z = 52;
            c.main_hand = 1001;
            c.combat_behavior = CombatBehavior::Aggressive;
        }
        else if (c.keyid == 100024) {
            c.x = 4;
            c.z = 48;
        }
        else if (c.keyid == 100025)
            c.z = 25;
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &soldier = world.character(CharacterId{2});
    auto &enemy = world.character(CharacterId{100024});
    enemy.set_controller(nullptr);
    using enum FormationOrder;
    using enum FormationAction;
    auto send = [&](FormationRequest r) { world.update(0, {{player, {.formation_orders = {r}}}}); };
    auto run = [&](int count) {
        for (int i = 0; i < count; ++i)
            world.update(.02F, {});
    };
    send({.action = Assign, .number = 1, .members = {2}});
    auto const &group = world.player(player).party()->formations().front();
    run(8);
    check(soldier.position().z > 52, "follow ignores a nearby enemy far from the leader");
    send({.action = Order, .number = 1, .order = Move, .point = {4, 60}});
    run(50);
    check(std::abs(soldier.horizontal_speed() - soldier.run_speed()) < .01F,
          "move reaches running speed on open ground");
    run(170);
    check(group.order == Hold && std::abs(soldier.position().z - 60) < .55F &&
              !soldier.melee().sequence(),
          "move passes threats and defends the destination without chasing back");
    send({.action = Order, .number = 1, .order = Advance, .point = {4, 40}});
    run(25);
    check(soldier.position().z < 59, "advance can close with the enemy en route");
    send({.action = Order, .number = 1, .order = Regroup});
    run(220);
    check(group.order == Hold &&
              glm::distance(soldier.position(), world.player(player).position()) < 3,
          "regroup interrupts pursuit and holds by the leader");
    auto const home = soldier.position();
    enemy.move(world.continent(), home + glm::vec3{5, 0, 0} - enemy.position());
    run(12);
    check(soldier.position().x > home.x + .2F, "a nearby threat is engaged after regroup");
    enemy.move(world.continent(), {5, 0, 0});
    run(100);
    check(glm::distance(soldier.position(), home) < .5F,
          "pursuit ends when the target leaves the defended area");
}

void archer_recall()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    Relations state;
    state.diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
    data.session.relations = state;
    for (auto &c : data.characters) {
        if (c.keyid == 2) {
            c.x = 4;
            c.z = 52;
            c.main_hand = 1004;
            c.bag = {{12, 10}};
            c.combat_behavior = CombatBehavior::Aggressive;
        }
        else if (c.keyid == 100024) {
            c.x = 4;
            c.z = 43;
        }
        else if (c.keyid == 100025)
            c.z = 18;
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &archer = world.character(CharacterId{2});
    world.character(CharacterId{100024}).set_controller(nullptr);
    using enum FormationAction;
    using enum FormationOrder;
    world.update(.1F, {{player,
                        {.formation_orders = {{.action = Assign, .number = 1, .members = {2}},
                                              {.action = Order, .number = 1, .order = Hold}}}}});
    check(archer.archery().draw().has_value(),
          "stationary archer can shoot beyond the pursuit radius");
    world.update(.02F, {{player,
                         {.formation_orders = {
                              {.action = Order, .number = 1, .order = Move, .point = {4, 60}}}}}});
    auto const &group = world.player(player).party()->formations().front();
    for (int i = 0; i < 300 && group.order == Move; ++i) {
        check(!archer.archery().draw() && archer.bag().quantity_of(12) == 10,
              "relocation cancels drawing without consuming arrows");
        world.update(.02F, {});
    }
    check(group.order == Hold && std::abs(archer.position().z - 60) < .55F,
          "archer reaches the ordered position");
    for (int i = 0; i < 150 && archer.bag().quantity_of(12) == 10; ++i)
        world.update(.02F, {});
    check(archer.bag().quantity_of(12) < 10, "archer resumes fire at the destination");
}

void formation_adherence()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    Relations state;
    state.guards = {100024};
    state.crimes = {{1, 2, 1, 0, 5}};
    data.session.relations = state;
    for (auto &c : data.characters) {
        if (c.keyid == 1)
            c.bag = {{1, 10}};
        if (c.keyid == 2) {
            c.x = -5;
            c.z = 64;
            c.combat_behavior = CombatBehavior::Defensive;
            c.main_hand = 1001;
        }
        if (c.keyid == 100024) {
            c.x = 1;
            c.combat_behavior = CombatBehavior::Defensive;
            c.main_hand = 1001;
        }
        if (c.keyid == 100025)
            c.z = 40;
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto &soldier = world.character(CharacterId{2});
    auto &guard = world.character(CharacterId{100024});
    auto const home = soldier.position();
    using enum FormationAction;
    auto send = [&](FormationRequest request) {
        world.update(0, {{player, {.formation_orders = {request}}}});
    };
    send({.action = Assign, .number = 1, .members = {2}});
    send({.action = Order, .number = 1, .order = FormationOrder::Hold});
    send({.action = Adherence, .number = 1, .adherence = FormationAdherence::Strict});
    check(!world.is_hostile(soldier, guard), "a warrant alone is not a hit on the leader");
    for (int i = 0; i < 150 && !leader.hit_sequence(); ++i)
        world.update(.02F, {});
    check(leader.hit_sequence() && world.is_hostile(soldier, guard) &&
              world.is_hostile(leader, guard) &&
              !world.is_hostile(soldier, world.character(CharacterId{100025})),
          "a guard hitting the leader makes that guard a party enemy");
    for (int i = 0; i < 25; ++i)
        world.update(.02F, {});
    check(glm::distance(soldier.position(), home) < .1F,
          "strict hold stays at the assigned slot despite hostility");
    send({.action = Adherence, .number = 1, .adherence = FormationAdherence::Flexible});
    for (int i = 0; i < 60 && soldier.position().x < home.x + .8F; ++i)
        world.update(.02F, {});
    check(soldier.position().x > home.x + .5F &&
              leader.party()->formations().front().order == FormationOrder::Hold,
          "flexible defenders leave their slot without replacing hold");
    for (int i = 0; i < 200 && !guard.hit_sequence(); ++i)
        world.update(.02F, {});
    check(guard.hit_sequence(), "escort reaches and hits the guard");
    check(world.relations().wanted(soldier.id().value, 2) &&
              !world.is_hostile(soldier, world.character(CharacterId{100025})),
          "the escort strikes the guard and incurs its own fine without involving civilians");
    world.update(0, {{player, {.social = SocialRequest{SocialAction::PayFine, 2}}}});
    check(!world.is_hostile(soldier, guard), "settling the warrant ends the enforcement threat");
    for (int i = 0; i < 145; ++i)
        world.update(.02F, {});
    check(glm::distance(soldier.position(), home) < .3F,
          "the soldier returns to the same slot after combat");
}

void companion_yields()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    for (auto &c : data.characters) {
        if (c.keyid == 1 || c.keyid == 100025) {
            c.x = c.keyid == 1 ? 0.F : 1.5F;
            c.z = 48;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto &soldier = world.character(CharacterId{100025});
    leader.party()->recruit(leader, soldier);
    using enum FormationAction;
    world.update(
        0,
        {{player,
          {.formation_orders = {{.action = Assign, .number = 1, .members = {100025}},
                                {.action = Shape, .number = 1, .shape = FormationShape::Line},
                                {.action = Order, .number = 1, .order = FormationOrder::Hold}}}}});
    auto const post = soldier.position();
    PlayerControls controls{
        .view = {.keyboard_enabled = true}, .movement = {1, 0}, .gait = Gait::Walk};
    bool stepped_aside = false;
    for (int i = 0; i < 200 && leader.position().x < post.x + 1.5F; ++i) {
        world.update(.02F, {{player, controls}});
        if (leader.position().x < post.x &&
            std::abs(soldier.position().z - post.z) > leader.half_width())
            stepped_aside = true;
    }
    check(stepped_aside && leader.position().x > post.x + 1.F &&
              std::abs(leader.position().z - post.z) < .1F,
          "a soldier steps sideways so the leader can walk straight through the line");
    for (int i = 0; i < 100; ++i)
        world.update(.02F, {{player, {}}});
    check(glm::distance(soldier.position(), post) < .3F,
          "the soldier returns to the assigned post after the leader passes");
}

void companion_at_contact()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    for (auto &c : data.characters) {
        if (c.keyid == 1 || c.keyid == 100025 || c.keyid == 100026) {
            c.x = c.keyid == 1 ? 0.F : c.keyid == 100025 ? 1.F : -1.F;
            c.z = 48;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto &front = world.character(CharacterId{100025});
    auto &rear = world.character(CharacterId{100026});
    for (auto *member : {&front, &rear}) {
        leader.party()->recruit(leader, *member);
        auto const distance = leader.half_width() + member->half_width();
        member->move(world.continent(), {(&front == member ? 1.F : -1.F) * (distance - 1.F), 0, 0});
    }
    auto const behind = rear.position();
    auto const start = front.position();
    PlayerControls controls{
        .view = {.keyboard_enabled = true}, .movement = {1, 0}, .gait = Gait::Walk};
    world.update(.02F, {{player, controls}});
    check(front.position().z != start.z && rear.position() == behind,
          "only the companion blocking the leader steps aside at contact");
    for (int i = 0; i < 100; ++i)
        world.update(.02F, {{player, controls}});
    check(leader.position().x > start.x, "the leader can walk past a touching companion");
}

void companion_spacing()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    for (auto &c : data.characters) {
        if (c.keyid == 1) {
            c.x = 0;
            c.z = 48;
        }
        else if (c.keyid >= 100025 && c.keyid <= 100028) {
            c.x = c.keyid == 100025 ? -.6F : .6F;
            c.z = 51 + 2.F * std::max(0, int(c.keyid) - 100026);
        }
    }
    Save::write(slot.directory(), data);
    SimulationSettings settings;
    settings.character.companion_stop_distance = 2.F;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto &left = world.character(CharacterId{100025});
    auto &right = world.character(CharacterId{100026});
    auto &tail = world.character(CharacterId{100028});
    for (unsigned id : {100025, 100026, 100027, 100028})
        leader.party()->recruit(leader, world.character(CharacterId{id}));
    using enum FormationAction;
    world.update(
        0,
        {{player,
          {.formation_orders = {{.action = Assign, .number = 1, .members = {100025, 100027}},
                                {.action = Assign, .number = 2, .members = {100026, 100028}}}}}});
    auto const initial = glm::distance(tail.position(), leader.position());
    for (int i = 0; i < 150; ++i)
        world.update(.02F, {});
    check(left.position().x < -.8F && right.position().x > .8F,
          "nearby followers in different groups make room for each other");
    check(glm::distance(tail.position(), leader.position()) < initial - 1.F,
          "a close neighbour does not keep the tail from catching the leader");
    auto const settled = tail.position();
    for (int i = 0; i < 100; ++i)
        world.update(.02F, {});
    check(glm::distance(settled, tail.position()) < .2F, "followers settle after spreading out");
}

void crowd_settles()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    auto &leader = *std::ranges::find(data.characters, 1U, &SerializedCharacter::keyid);
    leader.x = 0;
    leader.z = 48;
    auto &party = *std::ranges::find(data.parties, 1U, &SerializedParty::keyid);
    auto soldier = *std::ranges::find(data.characters, 100025U, &SerializedCharacter::keyid);
    soldier.party = party.keyid;
    soldier.companion_order = CompanionOrder::Follow;
    Formation group;
    for (unsigned i = 0; i < 30; ++i) {
        soldier.keyid = 200000 + i;
        soldier.x = (float(i % 6) - 2.5F) * 1.5F;
        soldier.z = 45.F + float(i / 6) * 1.5F;
        data.characters.push_back(soldier);
        party.members.push_back(soldier.keyid);
        group.members.push_back(soldier.keyid);
    }
    party.formations = std::vector{group};
    Save::write(slot.directory(), data);
    SimulationSettings settings;
    settings.character.companion_stop_distance = 2.F;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    constexpr PlayerId player{1};
    constexpr float dt = 1.F / 15;
    PlayerControls walk{
        .view = {.keyboard_enabled = true}, .movement = {0, -1}, .gait = Gait::Walk};
    for (int i = 0; i < 45; ++i)
        world.update(dt, {{player, walk}});
    check(world.player(player).position().z > 50, "leader walks through the crowd");
    for (int i = 0; i < 45; ++i)
        world.update(dt, {{player, {}}});
    // Net displacement can hide alternating walk and idle frames.
    for (int i = 0; i < 45; ++i) {
        world.update(dt, {});
        for (auto id : group.members)
            check(!world.character(CharacterId{id}).moving(),
                  "settled followers stay idle on every tick");
    }
}

void unformed_follow()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    for (auto &c : data.characters) {
        if (c.keyid == 1 || c.keyid == 100025 || c.keyid == 100026) {
            c.x = c.keyid == 1 ? 0.F : c.keyid == 100025 ? -1.4F : 1.4F;
            c.z = 48;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto &left = world.character(CharacterId{100025});
    auto &right = world.character(CharacterId{100026});
    auto *party = leader.party();
    party->recruit(leader, left);
    party->recruit(leader, right);
    auto send = [&](FormationRequest r) { world.update(0, {{player, {.formation_orders = {r}}}}); };
    using enum FormationAction;
    send({.action = Assign, .number = 1, .members = {100025, 100026}});
    auto const &group = party->formations().front();
    check(group.shape == FormationShape::Unformed, "new groups start without ranks");
    PlayerControls const step{
        .view = {.keyboard_enabled = true}, .movement = {0, -1}, .gait = Gait::Walk};
    auto const start = leader.position();
    for (int i = 0; i < 10; ++i) {
        world.update(.02F, {{player, step}});
        check(!left.moving() && !right.moving(), "a short step inside the group leaves it at rest");
    }
    check(leader.position() != start, "the leader can step between the two companions");
    world.update(.02F, {{player, {}}});
    leader.set_body_yaw(180);
    leader.move(world.continent(), {0, 0, .8F});
    for (int i = 0; i < 60; ++i)
        world.update(.02F, {});
    check(std::abs(left.position().x + 1.4F) < .1F && std::abs(right.position().x - 1.4F) < .1F &&
              std::abs(left.position().z - 48) < .1F && std::abs(right.position().z - 48) < .1F,
          "nearby companions stay on their own sides when the leader turns and steps away");
    send({.action = Shape, .number = 1, .shape = FormationShape::Line});
    check(left.in_formation() && right.in_formation(), "selecting a line assigns ranks");
    send({.action = Shape, .number = 1, .shape = FormationShape::Unformed});
    check(group.order == FormationOrder::Follow && group.members.size() == 2 &&
              !left.in_formation() && !right.in_formation(),
          "clearing ranks keeps the roster and releases both slots");
    leader.move(world.continent(), {0, 0, 9});
    for (int i = 0; i < 200; ++i)
        world.update(.02F, {});
    check(left.position().z > 50 && right.position().z > 50, "both companions catch up");
    auto const left_gap = glm::distance(left.position(), leader.position());
    auto const right_gap = glm::distance(right.position(), leader.position());
    check(std::min(left_gap, right_gap) > leader.companion_stop_distance() + 1.F &&
              glm::distance(left.position(), right.position()) > 1.5F,
          "unformed followers leave room around the leader and each other");
    leader.move(world.continent(), {0, 0, -2});
    send({.action = Order, .number = 1, .order = FormationOrder::Move, .point = {0, 58}});
    for (int i = 0; i < 200; ++i)
        world.update(.02F, {});
    auto const preview =
        formation_slots(group, 2 * std::max(left.half_width(), right.half_width()));
    check(group.order == FormationOrder::Hold && preview.size() == 2 &&
              glm::distance(glm::vec2{left.position().x, left.position().z}, preview[0].position) <
                  .5F &&
              glm::distance(glm::vec2{right.position().x, right.position().z},
                            preview[1].position) < .5F &&
              left.position().z > 56 && right.position().z > 56,
          "unformed companions hold their individual destinations on arrival");
    send({.action = Order,
          .number = 1,
          .order = FormationOrder::Move,
          .point = {0, 58},
          .yaw = 180});
    for (int i = 0; i < 50; ++i) {
        world.update(.02F, {});
        check(left.position().x < 0 && right.position().x > 0,
              "reversing facing at the destination does not make unformed soldiers trade places");
    }
}

void follow_pace()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    // At identical Run speeds a follower cannot make up lost ground by running alone.
    for (auto &c : data.characters) {
        if (c.keyid == 1 || c.keyid == 2) {
            c.x = c.keyid == 1 ? 0.F : -4.F;
            c.z = 48;
            c.base_walk_speed = 1.25F;
            c.run_speed_bonus = 1.75F;
        }
    }
    Save::write(slot.directory(), data);
    SimulationSettings settings;
    settings.character.companion_stop_distance = 2.F;
    settings.character.sprint_seconds = 5.F;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    constexpr PlayerId player{1};
    auto const &leader = world.player(player);
    auto &soldier = world.character(CharacterId{2});
    world.update(0, {{player,
                      {.formation_orders = {
                           {.action = FormationAction::Assign, .number = 1, .members = {2}}}}}});
    PlayerControls const run{
        .view = {.keyboard_enabled = true}, .movement = {1, 0}, .gait = Gait::Run};
    auto const gap = [&] { return leader.position().x - soldier.position().x; };
    for (int i = 0; i < 50; ++i)
        world.update(.02F, {{player, run}});
    check(leader.running() && soldier.running(), "followers start running before falling behind");

    auto const cruising_gap = gap();
    soldier.move(world.continent(), {-6, 0, 0});
    bool sprinted = false;
    for (int i = 0; i < 300; ++i) {
        world.update(.02F, {{player, run}});
        sprinted |= soldier.horizontal_speed() > soldier.run_speed() + .1F &&
                    soldier.stamina().current() < 1.F;
    }
    check(sprinted && gap() < cruising_gap + 1.F,
          "a delayed follower spends stamina to rejoin a running leader");
    for (int i = 0; i < 100; ++i) {
        auto const stamina = soldier.stamina().current();
        world.update(.02F, {{player, run}});
        check(soldier.stamina().current() >= stamina && soldier.running() &&
                  std::abs(soldier.horizontal_speed() - leader.horizontal_speed()) < .15F,
              "the follower matches the leader without spending more stamina once back in place");
    }
    for (int i = 0; i < 100; ++i)
        world.update(.02F, {{player, {}}});
    for (int i = 0; i < 50; ++i) {
        world.update(.02F, {});
        check(!soldier.moving() && gap() >= soldier.companion_stop_distance(),
              "the follower stays at rest with room behind the stopped leader");
    }
}

void follow_facing()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    // Leave room for the leader to reverse without triggering the companion's sidestep.
    SimulationSettings settings;
    settings.character.companion_stop_distance = 3.F;
    for (auto &c : data.characters) {
        if (c.keyid == 1 || c.keyid == 2) {
            c.x = 0;
            c.z = c.keyid == 1 ? 52.F : 55.F;
        }
    }
    Save::write(slot.directory(), data);
    using enum FormationShape;
    using enum FormationAction;
    for (auto mode : {ViewMode::FirstPerson, ViewMode::ThirdPerson}) {
        for (auto shape : {Unformed, Line, ShieldWall}) {
            GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
            constexpr PlayerId player{1};
            auto const &leader = world.player(player);
            auto const &soldier = world.character(CharacterId{2});
            world.update(
                0, {{player,
                     {.formation_orders = {{.action = Assign, .number = 1, .members = {2}},
                                           {.action = Shape, .number = 1, .shape = shape}}}}});
            PlayerControls controls{
                .view = {.keyboard_enabled = true, .mouse_enabled = true, .mode = mode},
                .gait = Gait::Walk};
            auto drive = [&](glm::vec2 movement, int ticks) {
                controls.movement = movement;
                for (int i = 0; i < ticks; ++i) {
                    world.update(.02F, {{player, controls}});
                    if (movement.y <= 0)
                        check(soldier.body_heading().z < 0,
                              "backpedalling, strafing and looking around never reverse the front");
                }
            };
            drive({0, 1}, 200);
            check(soldier.velocity().z < 0 && soldier.body_heading().z < -.95F,
                  "the follower advances facing forward");
            drive({0, -1}, 200);
            check(leader.velocity().z > 0 && soldier.velocity().z > 0 &&
                      soldier.body_heading().z < -.95F,
                  "the follower backs up without turning away from the front");
            drive({1, 0}, 200);
            check(leader.velocity().x > 0 && soldier.velocity().x > 0 &&
                      soldier.body_heading().z < -.95F,
                  "the follower steps sideways without turning the line");
            drive({}, 100);
            auto const post = soldier.position();
            controls.view.look_delta.x = 180.F / PlayerCharacterController::look_sensitivity;
            drive({}, 1);
            controls.view.look_delta = {};
            drive({}, 50);
            check(leader.body_heading().z > .95F && soldier.body_heading().z < -.95F &&
                      glm::distance(soldier.position(), post) < .01F,
                  "looking behind while stationary leaves the follower facing the original front");
            drive({0, 1}, 450);
            check(leader.velocity().z > 0 && soldier.velocity().z > 0 &&
                      soldier.body_heading().z > .95F,
                  "forward movement after the about-face brings the follower around");
        }
    }
}

void follow_return_facing()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    for (auto &c : data.characters) {
        if (c.keyid == 1 || c.keyid == 2) {
            c.x = c.keyid == 1 ? 0.F : -16.F;
            c.z = 48;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto const &leader = world.player(player);
    auto const &soldier = world.character(CharacterId{2});
    world.update(0, {{player,
                      {.formation_orders = {
                           {.action = FormationAction::Assign, .number = 1, .members = {2}}}}}});
    PlayerControls const strafe{.view = {.keyboard_enabled = true, .mode = ViewMode::FirstPerson},
                                .movement = {1, 0},
                                .gait = Gait::Walk};
    for (int i = 0; i < 50; ++i)
        world.update(.02F, {{player, strafe}});
    check(leader.body_heading().z < -.95F && soldier.body_heading().x > .95F &&
              soldier.velocity().x > leader.velocity().x,
          "a straggler turns to run back to the moving group");
    for (int i = 0; i < 350; ++i)
        world.update(.02F, {{player, strafe}});
    check(soldier.body_heading().z < -.95F &&
              std::abs(soldier.velocity().x - leader.velocity().x) < .1F &&
              glm::distance(soldier.position(), leader.position()) < 5.F,
          "a rejoining soldier faces the front again and matches the group's strafe");
}

void formation_turn_pace()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    for (auto &c : data.characters) {
        if (c.keyid == 1 || c.keyid == 2 || c.keyid == 100025) {
            c.x = c.keyid == 1 ? 0.F : c.keyid == 2 ? -1.5F : 1.5F;
            c.z = c.keyid == 1 ? 52.F : 54.F;
            c.level = CharacterLevel{1};
            c.base_walk_speed = 1.5F;
            c.run_speed_bonus = 1.5F;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto const &outside = world.character(CharacterId{2});
    auto &inside = world.character(CharacterId{100025});
    leader.party()->recruit(leader, inside);
    using enum FormationAction;
    world.update(
        0, {{player,
             {.formation_orders = {{.action = Assign, .number = 1, .members = {2, 100025}},
                                   {.action = Shape, .number = 1, .shape = FormationShape::Line},
                                   {.action = Spacing, .number = 1, .spacing = 3.F}}}}});
    PlayerControls walk{.view = {.keyboard_enabled = true}, .movement = {0, 1}, .gait = Gait::Walk};
    for (int i = 0; i < 150; ++i)
        world.update(.02F, {{player, walk}});
    check(outside.moving() && inside.moving() && !outside.running() && !inside.running(),
          "both ends of a straight line walk with the leader");
    walk.movement = {1, 1};
    float outer_path = 0, inner_path = 0;
    for (int i = 0; i < 75; ++i) {
        world.update(.02F, {{player, walk}});
        outer_path += outside.horizontal_speed() * .02F;
        inner_path += inside.horizontal_speed() * .02F;
    }
    check(outer_path > inner_path + outside.half_width(),
          "the outer soldier covers more ground as the line wheels right");
}

void charge_approach()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    for (auto &c : data.characters) {
        if (c.keyid == 2) {
            c.x = -20;
            c.z = 48;
            c.main_hand = 1001;
            c.base_walk_speed = 1.F;
            c.run_speed_bonus = 2.F;
        }
        else if (c.keyid == 100024) {
            c.x = 20;
            c.z = 48;
        }
    }
    Save::write(slot.directory(), data);
    SimulationSettings settings;
    settings.character.sprint_seconds = 3.F;
    // Strict soldiers approach their assigned slot, flexible soldiers directly pursue the target.
    for (auto mode : {FormationAdherence::Strict, FormationAdherence::Flexible}) {
        GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
        constexpr PlayerId player{1};
        auto const &soldier = world.character(CharacterId{2});
        auto &target = world.character(CharacterId{100024});
        target.set_controller(nullptr);
        using enum FormationAction;
        world.update(0,
                     {{player,
                       {.formation_orders = {{.action = Assign, .number = 1, .members = {2}},
                                             {.action = Adherence, .number = 1, .adherence = mode},
                                             {.action = Order,
                                              .number = 1,
                                              .order = FormationOrder::Charge,
                                              .target = target.id().value}}}}});
        auto const distance = [&] { return glm::distance(soldier.position(), target.position()); };
        bool ran = false, sprinted = false;
        for (int i = 0; i < 750 && distance() > 3.F; ++i) {
            world.update(.02F, {});
            if (distance() > 20.F) {
                check(soldier.stamina().current() == 1.F, "a distant charge saves stamina");
                ran |= soldier.running();
            }
            else
                sprinted |= soldier.horizontal_speed() > soldier.run_speed() + .1F &&
                            soldier.stamina().current() < 1.F;
        }
        check(ran && sprinted && distance() <= 3.F && !soldier.stamina().exhausted(),
              "a charging soldier runs in, then sprints to the target with stamina to spare");
    }
}

void selection_orders()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    for (auto &c : data.characters) {
        if (c.keyid >= 100025 && c.keyid <= 100028) {
            c.x = 2.F * (float(c.keyid - 100025) - 1.5F);
            c.z = 48;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto *party = leader.party();
    for (unsigned id : {100025, 100026, 100027, 100028})
        party->recruit(leader, world.character(CharacterId{id}));
    auto send = [&](FormationRequest r) { world.update(0, {{player, {.formation_orders = {r}}}}); };
    auto run = [&] {
        for (int i = 0; i < 240; ++i)
            world.update(.02F, {});
    };
    auto position = [&](unsigned id) {
        auto p = world.character(CharacterId{id}).position();
        return glm::vec2{p.x, p.z};
    };
    using enum FormationAction;
    using enum FormationOrder;
    std::vector<std::uint32_t> const first{100025, 100026}, second{100027, 100028};
    send({.action = Assign, .number = 1, .members = first});
    send({.action = Assign, .number = 2, .members = second});
    send({.action = Order, .order = Hold});
    auto const left = position(100025), right = position(100028);
    send({.action = Order, .members = {100026, 100027}, .order = Move, .point = {0, 58}});
    run();
    check(position(100026).y > 57 && position(100027).y > 57 &&
              glm::distance(position(100025), left) < 1 &&
              glm::distance(position(100028), right) < 1,
          "a selection across numbered groups moves only the selected soldiers");
    check(party->formations().size() == 2 && party->formations()[0].members == first &&
              party->formations()[1].members == second,
          "a selection order preserves both rosters");
    send({.action = Order, .members = {100025}, .order = Move, .point = {-7, 50}});
    run();
    check(glm::distance(position(100025), glm::vec2{-7, 50}) < .5F && position(100026).y > 57 &&
              position(100027).y > 57,
          "independent selections continue to hold their destinations");
    send({.action = Order, .number = 1, .order = Move, .point = {-5, 55}});
    run();
    check(glm::distance((position(100025) + position(100026)) * .5F, glm::vec2{-5, 55}) < .5F &&
              party->formations()[0].order == Hold && position(100027).y > 57 &&
              glm::distance(position(100028), right) < 1,
          "a numbered order recalls just its own members from all selections");
    send({.action = Order, .members = {100027, 100024}, .order = Follow});
    check(party->order_for(100027)->order == Hold, "invalid selections cannot expand to the army");
    send({.action = Order, .order = Follow});
    check(party->selection_orders().empty() && party->order_for(100027)->order == Follow,
          "an army order reaches soldiers on detached duty");
}

void formation_commands()
{
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto *party = leader.party();
    auto const group = [&]() -> Formation const & {
        return world.player(player).party()->formations().at(0);
    };
    for (unsigned id : {100025, 100026, 100027})
        party->recruit(leader, world.character(CharacterId{id}));
    auto send = [&](FormationRequest r) { world.update(0, {{player, {.formation_orders = {r}}}}); };
    using enum FormationAction;
    check(party->formations().empty(), "recruitment alone preserves free follow");
    send({.action = Assign, .number = 1, .members = {100025, 100026, 100027, 1, 100024}});
    check(group().members.size() == 3, "only owned AI members can form ranks");
    send({.action = Shape, .number = 1, .shape = FormationShape::Wedge});
    check(group().adherence.value() == FormationAdherence::Flexible,
          "new groups allow autonomous combat");
    send({.action = Adherence, .number = 1, .adherence = FormationAdherence::Strict});
    auto const initial_angle = group().wedge_angle.value();
    send({.action = AdjustLayout, .number = 1, .adjustment = LayoutCommand::OpenWedge});
    Save::write(slot.directory(), world.snapshot());
    {
        GameWorld restored{Save{slot.directory()}, dialog_catalog, fixtures};
        auto const &wedge = restored.player(player).party()->formations().front();
        check(wedge.adherence.value() == FormationAdherence::Strict,
              "adherence survives save/load");
        check(wedge.wedge_angle.value() > initial_angle &&
                  wedge.wedge_angle.value() == group().wedge_angle.value(),
              "manual wedge angle survives save/load");
    }
    send({.action = Assign, .number = 2, .members = {100027}});
    check(group().members.size() == 2 && party->formations().size() == 2,
          "transferring a soldier cannot duplicate it");
    check(group().adherence.value() == FormationAdherence::Strict &&
              party->formations().back().adherence.value() == FormationAdherence::Flexible,
          "groups have independent adherence");
    send({.action = Adherence, .adherence = FormationAdherence::Flexible});
    check(std::ranges::all_of(
              party->formations(),
              [](auto const &g) { return g.adherence.value() == FormationAdherence::Flexible; }),
          "all-groups command applies to each formation");
    send({.action = Shape, .number = 1, .shape = FormationShape::Line});
    send({.action = Commander, .number = 1, .target = 100025});
    send({.action = Order,
          .number = 1,
          .order = FormationOrder::Move,
          .point = {0, 55},
          .yaw = 90,
          .columns = 2});
    check(group().order == FormationOrder::Move &&
              party->formations()[1].order == FormationOrder::Follow,
          "orders are scoped to a group");
    auto snapshot = capture_world(world);
    send({.action = Kneel, .number = 1});
    send({.action = AdjustLayout, .number = 1, .adjustment = LayoutCommand::MoreRows});
    check(group().effective_depth() == 2 && !group().columns,
          "simulation applies a relative depth command");
    send({.action = Spacing, .number = 1, .spacing = 1.35F});
    send({.action = Shape, .number = 2, .shape = FormationShape::Column});
    send({.action = Spacing, .number = 2, .spacing = 2.F});
    send({.action = AdjustLayout, .adjustment = LayoutCommand::Tighten});
    check(std::abs(group().spacing - 1.15F) < .001F &&
              std::abs(party->formations()[1].spacing - 1.8F) < .001F,
          "all-army adjustment preserves distinct unit spacing");
    send({.action = AdjustLayout, .adjustment = LayoutCommand::Widen});
    check(group().effective_width() == 1, "incompatible all-army adjustment is atomic");
    check(!snapshot.party(party->keyid()).formations()[0].kneel,
          "a published formation is independent");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(group().kneel && group().commander == 100025 && group().shape == FormationShape::Line &&
              group().yaw == 90 && group().z == 55,
          "orders, commander and formation survive save/load");
    check(group().depth.value() == 2 && group().effective_depth() == 2,
          "chosen depth survives save/load");
    send({.action = Shape, .number = 1, .shape = FormationShape::Wedge});
    check(!group().depth.value() && !group().columns,
          "switching layouts discards incompatible dimensions");
    send({.action = Shape, .number = 1, .shape = FormationShape::Line});
    send({.action = AdjustLayout, .number = 1, .adjustment = LayoutCommand::Automatic});
    check(group().order == FormationOrder::Move && group().kneel &&
              group().shape == FormationShape::Line && group().spacing == Formation{}.spacing,
          "automatic layout preserves active orders");
    send({.action = Order, .order = FormationOrder::Move, .point = {0, 45}, .yaw = 0});
    check(group().x < 0 && world.player(player).party()->formations().back().x > 0,
          "all groups get their own sector at a shared destination");
    auto &captain = world.player(player);
    captain.set_body_yaw(0);
    send({.action = Order, .number = 1, .order = FormationOrder::Follow});
    auto const yaw = group().yaw;
    captain.set_body_yaw(60);
    world.update(.02F, {});
    check(group().yaw == yaw, "turning in place leaves march orientation unchanged");
    captain.move(world.continent(), {.5F, 0, 0});
    world.update(.02F, {});
    check(group().yaw == yaw, "a sidestep leaves the ranks facing forward");
    captain.move(world.continent(), {-.5F, 0, 0});
    world.update(.02F, {});
    check(group().yaw == yaw, "stepping back does not reverse the ranks");
    captain.move(world.continent(), {1.5F, 0, 0});
    world.update(.02F, {});
    check(group().yaw < 0 && group().yaw > -90, "a sustained turn starts gradually");
    auto const partial = group().yaw;
    world.update(.02F, {});
    check(group().yaw == partial, "stopping halts the turn");
    for (int i = 0; i < 10; ++i) {
        captain.move(world.continent(), {.5F, 0, 0});
        world.update(.02F, {});
    }
    check(std::abs(group().yaw + 90) < .1F, "march facing follows actual leader movement");
    auto &survivor = world.character(CharacterId{100026});
    survivor.take_damage(survivor.health().current() * .25F);
    world.update(.02F, {});
    check(survivor.morale().value() < 1.F &&
              std::abs(group().morale - (survivor.morale().value() +
                                         world.character(CharacterId{100025}).morale().value()) /
                                            2.F) < .001F,
          "wounds reduce personal morale and the formation displays its members' mean");
    world.character(CharacterId{100025}).take_damage(500);
    world.update(.02F, {});
    check(group().commander == 0 && group().members.size() == 1 && group().routing,
          "loss of commander and half the formation breaks morale");
    send({.action = Disband});
    check(captain.party()->formations().empty() &&
              world.character(CharacterId{100026}).companion_order() == CompanionOrder::Follow,
          "disband returns survivors to free follow");
    check(survivor.morale().routing(), "disbanding does not restore morale");
    Save::write(slot.directory(), world.snapshot());
    auto const morale = survivor.morale().value();
    world.load(Save{slot.directory()});
    auto &restored = world.character(CharacterId{100026});
    check(restored.morale().routing() && restored.morale().value() == morale,
          "personal retreat survives reload");
    for (int i = 0; i < 40; ++i)
        world.update(1.F, {});
    check(!restored.morale().routing() && restored.morale().value() > morale,
          "a safe unformed survivor rallies");
}

void formation_passage()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    for (auto &record : data.characters) {
        if (record.keyid == 1) {
            record.x = 15;
            record.z = 49;
        }
        if (record.keyid >= 100025 && record.keyid <= 100028) {
            record.x = 20;
            record.z = 46 + 1.5F * float(record.keyid - 100025);
            record.base_walk_speed = 2.9F;
            record.main_hand = 1001;
        }
    }
    Save::write(slot.directory(), data);
    std::array blocks{ContinentBlock{{17, 0, 20}, {19.25F, 3, 23}},
                      ContinentBlock{{20.75F, 0, 20}, {23, 3, 23}},
                      ContinentBlock{{17.65F, 0, 27.65F}, {18.35F, 3, 28.35F}}};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, blocks};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto *party = leader.party();
    for (unsigned id = 100025; id <= 100028; ++id)
        party->recruit(leader, world.character(CharacterId{id}));
    using enum FormationAction;
    world.update(
        0, {{player,
             {.formation_orders = {
                  {.action = Assign, .number = 1, .members = {100025, 100026, 100027, 100028}},
                  {.action = Shape, .number = 1, .shape = FormationShape::Line},
                  {.action = Order,
                   .number = 1,
                   .order = FormationOrder::Move,
                   .point = {20, 61},
                   .yaw = 180}}}}});
    auto const &group = party->formations().front();
    bool narrowed = false;
    for (int tick = 0; tick < 420; ++tick) {
        world.update(1.F / 60, {});
        narrowed |= group.passage == 1;
        for (auto id : group.members) {
            auto p = world.character(CharacterId{id}).position();
            if (p.z >= 52 && p.z <= 55)
                check(std::abs(p.x - 20) < .75F,
                      "the rank passes through the gate instead of passing outside its walls");
        }
    }
    check(narrowed && group.passage == 0 && group.shape == FormationShape::Line &&
              group.order == FormationOrder::Hold,
          "a single obstacle on one flank does not prevent reforming after the gate");
    for (auto id : group.members)
        check(std::abs(world.character(CharacterId{id}).position().z - 61) < .5F,
              "the rear rank reaches the same deployment line");
}

void formation_march()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.equipments.push_back({9, EquipmentType::Shield, 0});
    data.weapons.push_back({.keyid = 1010, .attack = 9, .range = 2.45F, .model = {}});
    for (auto &c : data.characters) {
        c.base_walk_speed = 1.6F;
        c.run_speed_bonus = 1.9F;
        if (c.keyid == 1) {
            c.x = 0;
            c.z = 48;
        }
        if (c.keyid == 100025) {
            c.x = .55F;
            c.z = 51;
            c.main_hand = 1010;
        }
        if (c.keyid == 100026) {
            c.x = -.55F;
            c.main_hand = 1001;
            c.z = 51;
            c.equipment[EquipmentType::Shield] = 9;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto &shield = world.character(CharacterId{100026});
    auto &spear = world.character(CharacterId{100025});
    auto *party = leader.party();
    party->recruit(leader, spear);
    party->recruit(leader, shield);
    using enum FormationAction;
    auto send = [&](FormationRequest request) {
        world.update(0, {{player, {.formation_orders = {request}}}});
    };
    auto advance = [&](int frames) {
        for (int i = 0; i < frames; ++i)
            world.update(1.F / 60, {});
    };
    send({.action = Assign, .number = 1, .members = {100025, 100026}});
    send({.action = Shape, .number = 1, .shape = FormationShape::ShieldWall});
    send({.action = Kneel, .number = 1});
    send({.action = Order, .number = 1, .order = FormationOrder::Move, .point = {0, 54}, .yaw = 0});
    advance(180);
    auto const &unit = party->formations().front();
    check(unit.order == FormationOrder::Hold && unit.members.front() == shield.id().value &&
              shield.position().z < spear.position().z && shield.posture().crouch() > .9F &&
              spear.posture().crouch() == 0,
          "a deployed shield wall halts, kneels and screens its spear rank");
    send({.action = Order, .number = 1, .order = FormationOrder::Drill});
    advance(90);
    check(unit.training > 0, "stationary drill increases formation training");
    send({.action = Order, .number = 1, .order = FormationOrder::Regroup});
    advance(200);
    check(unit.order == FormationOrder::Hold && shield.position().z < 51 && spear.position().z < 52,
          "regroup returns to the leader and halts");
    party->command(leader, shield, CompanionOrder::Wait);
    check(!std::ranges::contains(unit.members, shield.id().value) &&
              shield.companion_order() == CompanionOrder::Wait,
          "individual wait releases the soldier from the formation");
}

void bow_flight()
{
    TestSaveSlot slot{1004};
    auto data = Save{slot.directory()}.data();
    for (auto &c : data.characters) {
        if (c.keyid == 1)
            c.bag = {{12, 2}};
        if (c.keyid == 100025)
            c.z = 56;
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &player = world.player(PlayerId{1});
    auto &target = world.character(CharacterId{100025});
    target.set_controller(nullptr);
    PlayerControls const start{
        .view = {.mouse_enabled = true}, .swing_weapon = true, .hold_attack = true};
    PlayerControls const release{.view = {.mouse_enabled = true}, .release_attack = true};
    auto input = [&](float dt, PlayerControls controls) {
        world.update(dt, {{PlayerId{1}, controls}});
    };
    input(.25F, start);
    check(player.archery().draw() == .25F && player.bag().quantity_of(12) == 2,
          "drawing reserves no ammunition");
    input(.01F, {});
    check(!player.archery().draw() && world.arrows().empty() && player.bag().quantity_of(12) == 2,
          "interrupting draw cancels without firing");
    input(.25F, start);
    input(.01F, release);
    check(world.arrows().size() == 1 && player.bag().quantity_of(12) == 1,
          "a short draw releases one arrow");
    auto const weak = world.arrows().front();
    auto const before = capture_world(world);
    input(.1F, release);
    check(world.arrows().size() == 1 && world.arrows()[0].position.y < weak.position.y &&
              world.arrows()[0].velocity.y < 0 &&
              target.health().current() == target.health().maximum(),
          "gravity acts during flight, repeated release cannot shoot again");
    auto const midway = interpolate_world(before, capture_world(world), .5F);
    check(midway.arrows.size() == 1 && midway.arrows.front().position.z < weak.position.z &&
              midway.arrows.front().position.z > world.arrows().front().position.z,
          "snapshots interpolate flying arrows");
    world.update(2.F, {});
    check(world.arrows().empty(), "a projectile expires at impact or range");
    auto const health = target.health().current();
    input(1.2F, start);
    check(player.archery().draw() == 1.F && world.arrows().empty(),
          "holding at full draw waits for release");
    input(.01F, release);
    check(world.arrows().size() == 1 && world.arrows()[0].damage > weak.damage &&
              glm::length(world.arrows()[0].velocity) > glm::length(weak.velocity) &&
              player.bag().quantity_of(12) == 0,
          "full draw raises speed and damage");
    world.update(.3F, {});
    check(world.arrows().empty() && target.health().current() < health,
          "a flying arrow damages its target on impact");
    input(2.F, start);
    input(.01F, release);
    check(!player.archery().draw() && world.arrows().empty(),
          "no arrow can be fired from an empty bag");

    // Cross X=0 after release. The pre-movement position is outside the
    // arrow corridor, but the resolved position is inside it.
    auto &crossing = *std::ranges::find(data.characters, 100025U, &SerializedCharacter::keyid);
    crossing.x = -.9F;
    crossing.base_walk_speed = 3.F;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    auto &walker = world.character(CharacterId{100025});
    walker.set_controller(nullptr);
    input(1.2F, start);
    input(.01F, release);
    TestCharacterController east{CharacterIntent{.move = {1, 0}}};
    RestoreCharacterController restore{walker, walker.controller()};
    walker.set_controller(&east);
    world.update(.32F, {});
    check(walker.position().x > 0 && walker.health().current() < walker.health().maximum(),
          "in-flight arrows use the current position of a target crossing the shot");
}

void archery_equipment()
{
    constexpr PlayerId id{1};
    TestSaveSlot slot{1004};
    auto data = Save{slot.directory()}.data();
    for (auto &c : data.characters) {
        if (c.keyid == 1)
            c.bag = {{12, 2}, {13, 1}, {14, 1}, {2, 1}, {1014, 1}};
        if (c.keyid == 100025) {
            c.z = 54;
            c.equipment.clear();
        }
    }
    data.weapons.push_back({.keyid = 1014,
                            .attack = 12,
                            .range = 36,
                            .model = {},
                            .action = WeaponAction::RangedAttack});
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &p = world.player(id);
    auto &target = world.character(CharacterId{100025});
    target.set_controller(nullptr);
    auto equip = [&](EquipmentRequest r) { world.update(0, {}, {{id, r}}); };
    equip({p.id(), 2, true, EquipmentRequest::Supply::Fletch});
    check(!p.bag().quantity_of(2) && p.bag().quantity_of(12) > 2,
          "wood is consumed to replenish arrows");
    equip({p.id(), 13, true});
    auto fire = [&](float hold, glm::vec3 aim) {
        world.update(hold, {{id,
                             {.view = {.mouse_enabled = true},
                              .swing_weapon = true,
                              .hold_attack = true,
                              .point_direction = aim}}});
        world.update(
            .01F,
            {{id,
              {.view = {.mouse_enabled = true}, .release_attack = true, .point_direction = aim}}});
    };
    fire(1.2F, {0, 0, -1});
    check(world.arrows().size() == 1 && world.arrows().front().ammo == 13 &&
              !p.bag().quantity_of(13) && p.ammunition() == 12,
          "preferred ammunition runs out and falls back to normal arrows");
    world.update(.5F, {});
    check(p.archery().skill() > 0 && world.dropped_items().size() == 1 &&
              world.dropped_items().front().impact.value()->attached == target.id().value,
          "successful hits train archery and attach the correct projectile");
    auto previous = world.dropped_items().front().point();
    target.move(world.continent(), {1, 0, 0});
    world.update(1.F, {});
    check(world.dropped_items().front().point().x > previous.x,
          "embedded arrows follow the victim");
    equip({p.id(), 1014, true});
    fire(.3F, {0, 0, -1});
    check(world.arrows().empty(), "an incompletely spanned crossbow cannot shoot");
    fire(2.F, {0, -1, -.5F});
    check(world.arrows().size() == 1, "a fully spanned crossbow releases");
    world.update(.2F, {});
    check(world.dropped_items().size() == 2 && world.dropped_items().back().impact.value() &&
              !world.dropped_items().back().impact.value()->attached,
          "a ground impact leaves a collectible arrow");
    auto amount = p.bag().quantity_of(12);
    world.update(.01F, {{id, {.interact = true}}});
    check(world.dropped_items().size() == 1 && p.bag().quantity_of(12) == amount + 1,
          "interact retrieves exactly one arrow");
    Save::write(slot.directory(), world.snapshot());
    GameWorld restored{Save{slot.directory()}, dialog_catalog, fixtures};
    check(restored.player(id).archery().skill() == p.archery().skill() &&
              restored.dropped_items().front().resource == 13 &&
              restored.dropped_items().front().impact.value()->attached == target.id().value,
          "skill and attached ammunition survive reloading");
}

void archery_damage()
{
    auto hit = [](float pitch, unsigned ammo, bool armored) {
        TestSaveSlot slot{1004};
        auto data = Save{slot.directory()}.data();
        for (auto &c : data.characters) {
            if (c.keyid == 1)
                c.bag = {{ammo, 1}};
            if (c.keyid == 100025) {
                c.z = 56;
                c.equipment.clear();
                if (armored)
                    c.equipment[EquipmentType::Body] = 5;
            }
        }
        Save::write(slot.directory(), data);
        GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
        auto &target = world.character(CharacterId{100025});
        target.set_controller(nullptr);
        float before = target.health().current();
        update_world(world, 1.1F, {.player_intent = {.swing_weapon = true, .hold_attack = true}});
        update_world(
            world, .01F,
            {.player_intent = {.release_attack = true, .point_direction = {0, pitch, -1}}});
        world.update(.4F, {});
        return before - target.health().current();
    };
    auto const torso = hit(-.035F, 12, false), leg = hit(-.135F, 12, false);
    check(hit(.022F, 12, false) > torso && torso > leg && leg > 0,
          "head, chest and leg hits deal distinct damage");
    auto const protected_body = hit(-.035F, 12, true);
    check(protected_body < torso && hit(-.035F, 13, true) > protected_body,
          "armor absorbs damage and bodkins penetrate it");
    check(hit(-.035F, 14, false) > torso && hit(-.035F, 14, true) < protected_body,
          "broadheads favor unarmored targets");
}

void archer_reposition()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.relations.value().diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        if (c.keyid == 1 || c.keyid == 100024 || c.keyid == 100025) {
            c.x = 0;
            c.z = c.keyid == 1 ? 40 : c.keyid == 100024 ? 44 : 48;
        }
        else
            c.x += 40;
        if (c.keyid == 100025) {
            c.combat_behavior = CombatBehavior::Aggressive;
            c.main_hand = game::bow.keyid;
            c.bag = {{game::arrow.keyid, 3}};
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &archer = world.character(CharacterId{100025});
    auto &ally = world.character(CharacterId{100024});
    ally.set_controller(nullptr);
    auto const start = archer.position();
    world.update(.1F, {});
    check(!archer.archery().draw() && archer.position().x != start.x &&
              archer.position().z == start.z,
          "a blocked archer moves sideways without closing to melee");
    for (int i = 0; i < 50 && world.arrows().empty(); ++i)
        world.update(.05F, {});
    check(!world.arrows().empty(), "the archer fires after clearing the obstruction");
    for (int i = 0; i < 10; ++i)
        world.update(.05F, {});
    check(!ally.hit_sequence(), "the archer clears the friendly rank");
}

void archer_accuracy()
{
    TestSaveSlot slot;
    auto data = Save{tests::fixtures / "saves/01"}.data();
    data.session.players.clear();
    data.session.example = 0;
    data.session.relations.value().diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
    for (auto id :
         {game::shortbow.keyid, game::longbow.keyid, game::recurve.keyid, game::crossbow.keyid})
        data.weapons.push_back({.keyid = id,
                                .attack = 9,
                                .range = 40,
                                .model = {},
                                .action = WeaponAction::RangedAttack});
    constexpr unsigned lanes = 96;
    auto soldier = data.characters.front();
    soldier.equipment.clear();
    soldier.patrol = false;
    soldier.companion_order = CompanionOrder::None;
    auto shoot = [&](unsigned bow, unsigned skill, float distance, bool moving = false) {
        data.characters.clear();
        for (auto &party : data.parties) {
            bool const shooting = party.keyid == 1;
            party.faction = shooting ? 1 : 2;
            party.members.clear();
            soldier.party = party.keyid;
            soldier.combat_behavior =
                shooting ? CombatBehavior::Aggressive : CombatBehavior::Defensive;
            soldier.main_hand = shooting ? bow : 0;
            soldier.archery = skill;
            soldier.bag.clear();
            if (shooting)
                soldier.bag.push_back({game::arrow.keyid, 1});
            soldier.z = shooting ? 48.F : 48.F - distance;
            soldier.y = 0;
            soldier.body_yaw = 0;
            for (unsigned i = 0; i < lanes; ++i) {
                soldier.keyid = data.characters.size() + 1;
                soldier.x = (float(i) - lanes * .5F) * 4.F;
                if (!i)
                    party.leader = soldier.keyid;
                else
                    party.members.push_back(soldier.keyid);
                data.characters.push_back(soldier);
            }
        }
        Save::write(slot.directory(), data);
        std::deque<TestCharacterController> runners;
        GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
        for (unsigned i = 1; i <= lanes; ++i) {
            auto &target = world.character(CharacterId{i + lanes});
            if (moving)
                target.set_controller(&runners.emplace_back(CharacterIntent{.move = {1, 0}}));
            else
                target.set_controller(nullptr);
        }
        for (int i = 0; i < 50; ++i) {
            world.update(1.F / 15, {});
            if (world.arrows().empty() && !world.character(CharacterId{1}).ammunition())
                break;
        }
        unsigned hits = 0;
        for (unsigned i = 1; i <= lanes; ++i) {
            check(!world.character(CharacterId{i}).ammunition(), "each archer released one arrow");
            hits += world.character(CharacterId{i + lanes}).hit_sequence();
        }
        std::cout << "bow=" << bow << " skill=" << skill << " distance=" << distance
                  << " moving=" << moving << " hits=" << hits << "/" << lanes << '\n';
        return hits;
    };
    auto const close = shoot(game::bow.keyid, 0, 6);
    auto const novice = shoot(game::bow.keyid, 0, 15);
    auto const crossing = shoot(game::bow.keyid, 0, 15, true);
    auto const trained = shoot(game::bow.keyid, 50, 15);
    auto const expert = shoot(game::bow.keyid, 100, 15);
    auto const shortbow = shoot(game::shortbow.keyid, 0, 15);
    auto const recurve = shoot(game::recurve.keyid, 0, 15);
    auto const longbow = shoot(game::longbow.keyid, 0, 15);
    auto const crossbow = shoot(game::crossbow.keyid, 0, 15);
    check(close > novice && novice > 0, "novices hit more often at close range");
    check(crossing < novice, "lateral motion makes a target harder to hit");
    check(novice < trained && trained < expert, "practice improves accuracy at range");
    check(shortbow < novice && novice < recurve && novice < longbow && longbow < crossbow,
          "weapon accuracy affects real impacts");
}

void archery_training()
{
    auto draw = [](unsigned skill) {
        TestSaveSlot slot{1004};
        auto data = Save{slot.directory()}.data();
        for (auto &c : data.characters)
            if (c.keyid == 1) {
                c.archery = skill;
                c.bag = {{12, 1}};
            }
        Save::write(slot.directory(), data);
        GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
        auto &p = world.player(PlayerId{1});
        update_world(world, .45F, {.player_intent = {.swing_weapon = true, .hold_attack = true}});
        auto power = p.archery().draw().value();
        auto stamina = p.stamina().current();
        auto const error = glm::distance(p.archery().aim(), glm::vec3{0, 0, -1});
        update_world(world, 10.F, {.player_intent = {.hold_attack = true}});
        check(p.stamina().current() < stamina &&
                  glm::distance(p.archery().aim(), glm::vec3{0, 0, -1}) > error,
              "long holds tire the archer and destabilize aim");
        auto low = p.stamina().current();
        update_world(world, .01F, {});
        world.update(1.F, {});
        check(p.stamina().current() > low, "lowering the bow recovers stamina");
        return std::pair{power, error};
    };
    auto novice = draw(0), trained = draw(100);
    check(trained.first > novice.first && trained.second < novice.second,
          "training improves draw and steadiness");
}

void archery_orders()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    for (auto &c : data.characters) {
        if (c.keyid == 1) {
            c.x = 0;
            c.z = 44;
            c.bag = {{13, 5}};
        }
        if (c.keyid == 100025) {
            c.main_hand = 1004;
            c.bag = {{12, 4}, {1001, 1}};
            c.x = 0;
            c.z = 48;
        }
        if (c.keyid == 100024) {
            c.x = 0;
            c.z = 40;
            c.equipment.clear();
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId id{1};
    auto &leader = world.player(id);
    auto &target = world.character(CharacterId{100024});
    target.set_controller(nullptr);
    auto &archer = world.character(CharacterId{100025});
    leader.party()->recruit(leader, archer);
    world.update(0, {}, {{id, {archer.id(), 13, true, EquipmentRequest::Supply::Transfer}}});
    check(archer.ammunition() == 13 && archer.bag().quantity_of(13) == 5 &&
              !leader.bag().quantity_of(13),
          "resupply transfers ammunition from the leader to a soldier");
    using enum FormationAction;
    world.update(.01F, {{id,
                         {.social = SocialRequest{SocialAction::War, 2},
                          .formation_orders = {{.action = Assign, .number = 1, .members = {100025}},
                                               {.action = Lob, .number = 1},
                                               {.action = Focus, .number = 1},
                                               {.action = Order,
                                                .number = 1,
                                                .order = FormationOrder::Hold,
                                                .target = target.id().value}}}}});
    auto const &group = leader.party()->formations().front();
    check(group.target == target.id().value && group.focus.value() &&
              group.order == FormationOrder::Hold,
          "focus fire assigns a hostile target without charging");
    for (int i = 0; i < 20 && world.arrows().empty(); ++i)
        world.update(.1F, {});
    check(world.arrows().size() == 1 && world.arrows().front().velocity.y > 0,
          "an arcing shot clears the front rank");
    float initial = target.health().current();
    world.update(2.F, {});
    check(leader.health().current() == leader.health().maximum() &&
              target.health().current() < initial,
          "a volley passes over a friendly and hits the designated target");
    leader.move(world.continent(), {3, 0, 0});
    target.move(world.continent(), {0, 0, 6});
    world.update(.1F, {});
    check(archer.loadout().main_hand()->definition().kind() == WeaponKind::Melee &&
              archer.bag().quantity_of(1004) == 1,
          "an archer draws a sidearm when rushed");
    target.move(world.continent(), {0, 0, -6});
    for (int i = 0; i < 12; ++i)
        world.update(.1F, {});
    check(archer.loadout().main_hand()->definition().kind() == WeaponKind::Ranged &&
              archer.bag().quantity_of(1001) == 1,
          "an archer returns to the bow after separation");
}

void archery_movement()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    for (auto &c : data.characters) {
        if (c.keyid == 1) {
            c.x = 4;
            c.z = 48;
        }
        if (c.keyid == 100025) {
            c.main_hand = 1004;
            c.combat_behavior = CombatBehavior::Aggressive;
            c.bag = {{12, 5}};
            c.x = 0;
            c.z = 48;
        }
        if (c.keyid == 100024) {
            c.x = -2;
            c.z = 36;
            c.equipment.clear();
        }
    }
    Save::write(slot.directory(), data);
    TestCharacterController runner{{.move = {1, 0}}};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId id{1};
    auto &leader = world.player(id);
    auto &target = world.character(CharacterId{100024});
    target.set_controller(&runner);
    auto &archer = world.character(CharacterId{100025});
    leader.party()->recruit(leader, archer);
    leader.party()->command(leader, archer, CompanionOrder::Follow);
    world.update(.01F, {{id, {.social = SocialRequest{SocialAction::War, 2}}}});
    for (int i = 0; i < 90 && world.arrows().empty(); ++i)
        world.update(.02F, {});
    check(!world.arrows().empty(), "a free archer fires at a moving enemy");
    auto shot = world.arrows().front();
    float intercept = (target.position().z - shot.position.z) / shot.velocity.z;
    check(shot.position.x + shot.velocity.x * intercept > target.position().x,
          "a shot leads lateral motion");
    for (int i = 0; i < 25; ++i)
        world.update(.02F, {});
    check(target.health().current() < target.health().maximum(),
          "the predicted shot intercepts a moving target");
    target.set_controller(nullptr);
    auto const before = archer.position();
    target.move(world.continent(), before + glm::vec3{0, 0, -4} - target.position());
    for (int i = 0; i < 10; ++i)
        world.update(.03F, {});
    check(archer.position().z > before.z && archer.body_heading().z < 0,
          "a closing enemy makes the archer back away facing the threat");
}

void formation_fire()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    data.equipments.push_back({9, EquipmentType::Shield, 0});
    for (auto &c : data.characters) {
        if (c.keyid == 100025) {
            c.combat_behavior = CombatBehavior::Aggressive;
            c.main_hand = 1004;
            c.bag = {{12, 4}};
            c.x = 0;
            c.z = 48;
        }
        if (c.keyid == 100024) {
            c.equipment[EquipmentType::Shield] = 9;
            c.x = 0;
            c.z = 40;
            c.body_yaw = 180;
        }
        if (c.keyid == 1) {
            c.x = 0;
            c.z = 44;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    auto &leader = world.player(player);
    auto &target = world.character(CharacterId{100024});
    auto &archer = world.character(CharacterId{100025});
    target.set_controller(nullptr);
    leader.party()->recruit(leader, archer);
    leader.party()->command(leader, archer, CompanionOrder::Follow);
    leader.move(world.continent(), {2, 0, 0});
    world.update(.1F, {{player, {.social = SocialRequest{SocialAction::War, 2}}}});
    check(archer.archery().draw().has_value(),
          "a following archer draws against a visible wartime enemy");
    leader.move(world.continent(), {-2, 0, 0});
    world.update(.01F,
                 {{player,
                   {.formation_orders = {
                        {.action = FormationAction::Assign, .number = 1, .members = {100025}}}}}});
    check(target.health().current() == target.health().maximum() &&
              leader.party()->formations().front().volley == 0,
          "a friendly body in the lane prevents shooting");
    check(!archer.archery().draw() && archer.bag().quantity_of(12) == 4,
          "a blocked archer saves ammunition");
    leader.move(world.continent(), {2, 0, 0});
    for (int i = 0; i < 15 && world.arrows().empty(); ++i)
        world.update(.1F, {});
    check(world.arrows().size() == 1 && archer.bag().quantity_of(12) == 3 &&
              target.health().current() == target.health().maximum(),
          "a volley consumes an arrow before impact");
    world.update(.35F, {});
    check(world.arrows().empty() &&
              std::ranges::any_of(world.dropped_items(),
                                  [&](auto const &item) {
                                      auto const &hit = item.impact.value();
                                      return hit && hit->attached == target.id().value &&
                                             hit->shield.value();
                                  }),
          "the first arrow attached to the shield rather than the body");
    check(target.health().current() == target.health().maximum() &&
              leader.party()->formations().front().volley > 0,
          "a raised shield intercepts a frontal volley");
    world.update(0, {{player,
                      {.formation_orders = {
                           {.action = FormationAction::Fire, .number = 1, .enabled = false}}}}});
    target.set_body_yaw(0);
    world.update(2.1F, {});
    check(target.health().current() == target.health().maximum(),
          "hold fire outlasts the firing cooldown");
    world.update(0, {{player,
                      {.formation_orders = {
                           {.action = FormationAction::Fire, .number = 1, .enabled = true}}}}});
    for (int i = 0; i < 21; ++i)
        world.update(.1F, {});
    check(target.health().current() < target.health().maximum(),
          "an exposed enemy can be hit after reloading");
}
} // namespace tests
