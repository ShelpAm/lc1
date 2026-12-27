#include "lc1/game/world/world-presentation.hpp"
#include "lc1/error.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/image.hpp"
#include "lc1/scene/lights/directional-light.hpp"
#include "lc1/text/text-layout.hpp"
#include "lc1/text/utf8.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>
#include <limits>
#include <spdlog/spdlog.h>
#include <utility>

namespace lc1 {
namespace {
// One font per frame, and its atlas is fixed once constructed: the face has to cover every
// script save data can hold, because the atlas requests only the codepoints that will be
// drawn. `runtime/client/assets/` is versioned via Git LFS; see
// docs/technical-design/text-rendering.md.
constexpr std::string_view font_file = "fonts/SourceHanSansCN-Regular.otf";

DialogPresentation load_world_text(DialogCatalog const &dialogs, Continent const &continent,
                                   Language language)
{
    DialogPresentation result{dialogs, locale_path(language)};
    for (auto const &label : continent.labels())
        result.names().sign(label.text_id);
    return result;
}

std::optional<DialogPresentation> load_chinese_dialogs(DialogCatalog const &dialogs,
                                                       Continent const &continent)
{
    try {
        return load_world_text(dialogs, continent, Language::SimplifiedChinese);
    }
    catch (Error const &error) {
        spdlog::warn("[dialog] {}. Using English.", error.diagnostic());
        return std::nullopt;
    }
}

// Include every possible dialog branch before the fixed atlas is uploaded.
std::u32string font_codepoints(WorldSnapshot const &world, DialogPresentation const &english,
                               std::optional<DialogPresentation> const &chinese)
{
    std::u32string codepoints = text::ascii_codepoints() + hud_codepoints();
    codepoints.append(english.codepoints());
    if (chinese)
        codepoints.append(chinese->codepoints());
    auto const append = [&codepoints](std::string_view name) {
        codepoints.append(text::decode_utf8(name));
    };
    for (std::size_t i = 0; i < world.character_count(); ++i)
        append(world.character_at(i).name);
    return codepoints;
}

void append_shop_sign(std::vector<WorldTextItem> &labels, float face, text::GlyphAtlas const &atlas,
                      DialogPresentation const &messages, MarketView const &market,
                      CharacterSnapshot const &vendor)
{
    auto const &sign = *market.sign;
    auto const &names = messages.names();
    auto print = [&](std::string text, float x, float top, float height, float width,
                     glm::vec3 ink) {
        labels.push_back({.text = std::move(text),
                          .center = sign.base + glm::vec3{x * face, top, .096F * face},
                          .line_height = height,
                          .max_width = width,
                          .color = ink,
                          .normal = {0, 0, face}});
    };
    constexpr glm::vec3 gold{.58F, .39F, .11F}, ivory{.55F, .49F, .36F}, sage{.27F, .48F, .34F};
    print(names.sign(sign.featured == game::grain.keyid ? "grain_shop" : "arms_shop"), .19F, 2.236F,
          .265F, .94F, gold);
    print(names.character(vendor), .19F, 1.957F, .172F, .94F, ivory);
    if (!sign.open) {
        print(names.sign("shop_closed"), 0, 1.26F, .26F, 1.34F, gold);
        return;
    }

    // Split longer lists down the middle. Each half repeats its own column headings.
    auto const columns = market.items.size() > 10 ? 2U : 1U;
    auto const rows = (market.items.size() + columns - 1) / columns;
    float const pitch = std::min(.168F, 1.16F / static_cast<float>(rows + 1));
    float const width = columns == 1 ? 1.48F : .715F;
    for (unsigned col = 0; col < columns; ++col) {
        float const left = col == 0 ? -.74F : .025F;
        auto row = [&](float top, std::string name, std::string stock, std::string buy,
                       std::string sell, bool heading) {
            float const size = std::min(.93F * pitch, heading ? width * .106F : pitch);
            top -= (pitch - size) * .5F;
            // Shorten the type for a long product name without moving it above its price.
            float const name_width = width * .445F;
            float const measured = text::measure_text(atlas, name, size).width;
            float const name_size = measured > name_width ? size * name_width / measured : size;
            print(std::move(name), left + width * .235F, top - (size - name_size) * .5F, name_size,
                  name_width, heading ? gold : ivory);
            print(std::move(stock), left + width * .57F, top, size, width * .145F,
                  heading ? gold : ivory);
            print(std::move(buy), left + width * .74F, top, size, width * .14F, gold);
            print(std::move(sell), left + width * .91F, top, size, width * .14F,
                  heading ? gold : sage);
        };
        constexpr float top = 1.715F;
        row(top, names.sign("shop_goods"), names.sign("shop_stock"), names.sign("shop_buy"),
            names.sign("shop_sell"), true);
        for (std::size_t i = 0; i < rows && col * rows + i < market.items.size(); ++i) {
            auto const &item = market.items[col * rows + i];
            auto name = messages.item_name(item.id);
            if (item.price.quantity > 1)
                name = format_text(names.sign("shop_bundle"), name, item.price.quantity);
            row(top - pitch * float(i + 1), std::move(name), std::to_string(item.stock),
                item.stock >= item.price.quantity ? std::to_string(item.price.buy) : "–",
                std::to_string(item.price.sell), false);
        }
    }
}
} // namespace

WorldPresentation::WorldPresentation(Device const &device, std::filesystem::path const &asset_root,
                                     std::filesystem::path const &presentation_root,
                                     Continent const &continent, WorldSnapshot const &world,
                                     OutputSettings output, PlayerId observer,
                                     DialogCatalog const &dialogs)
    : world_(&world), continent_(&continent), observer_(observer),
      english_dialogs_(load_world_text(dialogs, continent, Language::English)),
      chinese_dialogs_(load_chinese_dialogs(dialogs, continent)),
      font_{device, text::GlyphAtlas{asset_root / font_file,
                                     {.codepoints = font_codepoints(world, english_dialogs_,
                                                                    chinese_dialogs_)}}},
      white_{device, Image::load_from_file(asset_root / "textures/prototype-white.png"),
             TextureColorSpace::Srgb},
      resources_(device, asset_root, &world.player(observer)),
      tree_models_(TreeModels::load(presentation_root / "trees.yaml")),
      buildings_(presentation_root / "buildings.yaml"),
      continent_view_{device,
                      white_,
                      continent,
                      world.player(observer).pose.position(),
                      tree_models_.forest(resources_),
                      buildings_.place(continent, resources_)},
      environment_(EnvironmentDefinition::load(presentation_root / "maps.yaml", continent)),
      particles_(ParticleEffects::load(presentation_root / "effects.yaml")),
      items_(presentation_root / "items.yaml", *world.definitions, resources_),
      trees_(tree_models_, world.trees, scene_, resources_, items_),
      ore_(world.ore_nodes, scene_, items_), characters_(world, observer, resources_, items_),
      output_(output), audio_rate_(world.time_rate),
      audio_(environment_.definition(), asset_root, world.time_rate)
{
    std::size_t sound = 0;
    for (auto name : {"draw.wav", "release.wav", "flight.wav", "impact.wav"})
        archery_sounds_[sound++] =
            audio::Sound::load_from_file(audio_.context(), asset_root / "audio/archery" / name);
    for (auto const &drop : world.dropped_items)
        if (auto const &hit = drop.impact.value())
            last_impact_ = std::max(last_impact_, hit->serial);

    output_.bloom_strength = 0.12F;

    characters_.sync(scene_);
    sun_ = scene_.add_light(to_light(scene::DirectionalLight{}));
    lights_.push_back(sun_);
    for (auto const &light : environment_.definition().lights)
        lights_.push_back(scene_.add_light(light));

    for (std::uint32_t i = 0; i < continent.foundations().size(); ++i) {
        auto const &f = continent.foundations()[i];
        if (!std::ranges::contains(environment_.definition().wall_torches, f.appearance.model))
            continue;
        auto const center = (f.bounds.min + f.bounds.max) * .5F;
        auto const depth = (f.bounds.max - f.bounds.min)[f.appearance.quarter_turns % 2 ? 0 : 1];
        auto mount = glm::translate(glm::mat4{1}, glm::vec3{center.x, f.bottom, center.y});
        mount = glm::rotate(mount, f.appearance.quarter_turns * glm::half_pi<float>(),
                            glm::vec3{0, 1, 0});
        // Sink the foot into the wall beside the door and lean the flame out over the lane.
        mount = glm::translate(mount, glm::vec3{1.3F, 1.95F, depth * .5F + .08F});
        auto model = items_.model(game::torch.keyid);
        model.state.world_transform = glm::rotate(mount, .85F, glm::vec3{1, 0, 0});
        wall_torches_.push_back({i + 1, scene_.add_model(std::move(model)), scene_.add_light({})});
    }

    for (auto const &draw : continent_view_.draw_items())
        terrain_models_.push_back(scene_.add_model(draw));

    update_scene(0, {});

    spdlog::info("[presentation] ready characters={} model_resources={} draws={}",
                 world.character_count(), resources_.size(), scene_.draw_count());
}

scene::Model const &WorldPresentation::character_model(std::uint32_t keyid) const
{
    return characters_.character_model(keyid);
}

scene::Model const *WorldPresentation::weapon_model(std::uint32_t keyid) const
{
    return characters_.weapon_model(keyid);
}

glm::mat4 WorldPresentation::observer_eye_transform() const
{
    return characters_.observer_eye_transform();
}

CharacterPreview WorldPresentation::character_preview(CharacterId id, float yaw, float zoom) const
{
    return characters_.preview(id, yaw, zoom);
}

CharacterPreview WorldPresentation::item_preview(std::uint32_t id, float yaw, float zoom) const
{
    return items_.preview(id, yaw, zoom);
}

scene::Scene const &WorldPresentation::scene() const
{
    return scene_;
}

void WorldPresentation::update_archery(glm::vec3 position)
{
    auto play = [&](unsigned index, glm::vec3 point) {
        if (glm::distance(position, point) > 50)
            return;
        auto it = std::ranges::find_if(effects_, [](auto const &s) { return !s.is_playing(); });
        if (it == effects_.end()) {
            if (effects_.size() >= 32)
                return;
            effects_.emplace_back(audio_.context());
            it = std::prev(effects_.end());
        }
        it->set_reference_distance(5);
        it->set_position(point.x, point.y, point.z);
        it->play(archery_sounds_[index]);
    };
    std::map<std::uint32_t, std::size_t> used;
    auto show_arrow = [&](std::uint32_t id, glm::vec3 tip, glm::vec3 direction) {
        auto &pool = arrows_[id];
        auto &n = used[id];
        if (n == pool.size())
            pool.push_back(scene_.add_model(items_.model(id)));
        auto &state = pool[n++]->state;
        state.visible = true;
        state.world_transform = glm::translate(glm::mat4{1}, tip) *
                                glm::mat4_cast(glm::rotation(glm::vec3{0, 0, -1}, direction));
    };
    std::set<std::pair<CharacterId, std::uint64_t>> flying;
    for (auto const &a : world_->arrows) {
        if (glm::dot(a.velocity, a.velocity) > 0)
            show_arrow(a.ammo, a.position, glm::normalize(a.velocity));
        auto key = std::pair{a.shooter, a.sequence};
        if (!airborne_.contains(key)) {
            play(1, a.position);
            play(2, a.position + a.velocity * .12F);
        }
        flying.insert(key);
    }
    airborne_ = std::move(flying);
    std::size_t strings = 0;
    std::set<std::uint32_t> drawing;
    for (auto const &actor : world_->characters) {
        if (!actor.ranged || !actor.main_hand || actor.dead || actor.hammer_phase ||
            glm::distance(actor.pose.position(), position) > 80)
            continue;
        auto const key = *actor.main_hand;
        auto const *model = weapon_model(actor.keyid);
        if (!model)
            continue;
        auto const base = model->state.world_transform;
        bool const crossbow = key == game::crossbow.keyid;
        float const half = key == game::longbow.keyid    ? .75F
                           : key == game::shortbow.keyid ? .386F
                                                         : .48F;
        float const tip = key == game::recurve.keyid ? .22F : .135F;
        float const pull = actor.bow_draw.value_or(std::max(0.F, actor.bow_release * 5 - 4));
        auto const nock = glm::vec3{base * glm::vec4{glm::mix(tip, -.19F, pull), 0, 0, 1}};
        if (actor.bow_draw) {
            drawing.insert(actor.keyid);
            if (!drawing_.contains(actor.keyid))
                play(0, nock);
            if (actor.ammo)
                show_arrow(actor.ammo, nock + .8F * actor.bow_aim, actor.bow_aim);
        }
        for (float side : {-half, half}) {
            auto const end =
                glm::vec3{base * glm::vec4{tip, crossbow ? 0 : side, crossbow ? side : 0, 1}};
            auto const delta = end - nock;
            if (strings == strings_.size()) {
                ModelAssetConfig config{};
                config.path = "builtin:bowstring";
                strings_.push_back(scene_.add_model(resources_.instantiate(config, {})));
            }
            auto &state = strings_[strings++]->state;
            state.visible = true;
            state.world_transform = glm::scale(
                glm::translate(glm::mat4{1}, nock) *
                    glm::mat4_cast(glm::rotation(glm::vec3{0, 0, -1}, glm::normalize(delta))),
                glm::vec3{1, 1, glm::length(delta)});
        }
    }
    drawing_ = std::move(drawing);
    for (; strings < strings_.size(); ++strings)
        strings_[strings]->state.visible = false;
    for (auto const &item : world_->dropped_items) {
        if (!item.impact.value())
            continue;
        auto const drop = world_->placed_arrow(item);
        auto const &hit = *drop.impact.value();
        auto point = drop.point();
        glm::vec3 dir{hit.direction[0], hit.direction[1], hit.direction[2]};
        if (hit.attached && glm::distance(position, point) < 50)
            characters_.attach_arrow(hit, point, dir);
        if (hit.serial > last_impact_) {
            play(3, point);
            last_impact_ = hit.serial;
        }
        if (glm::distance(position, point) < 50)
            show_arrow(drop.resource, point + dir * .07F, dir);
    }
    for (auto &[id, pool] : arrows_)
        for (auto n = used[id]; n < pool.size(); ++n)
            pool[n]->state.visible = false;
}

bool WorldPresentation::update_scene(float delta_seconds, WorldPresentationInput const &input)
{
    auto const position = world_->player(observer_).pose.position();
    auto const focus = input.map_focus.value_or(position);
    bool const settled = continent_view_.stream(scene_, world_->terrain, terrain_models_, focus,
                                                input.camera_position);

    continent_view_.sync_water(scene_, world_->water, delta_seconds);
    items_.update(scene_, position, world_->dropped_items);
    ore_.update(world_->ore_nodes);
    trees_.update(world_->trees);
    characters_.update_instances(scene_, input.first_person);
    update_archery(position);
    auto const select = [this](scene::SceneLight &light) {
        light.enabled = lighting_mode_ == 0 ||
                        (lighting_mode_ <= 4 && light.parameters.type == lighting_mode_ - 1);
    };
    for (auto *light : lights_)
        select(*light);

    if (audio_rate_ != world_->time_rate) {
        audio_rate_ = world_->time_rate;
        audio_.set_time_rate(audio_rate_);
    }
    audio_.update_alarm(*world_, position);
    environment_.update(world_->time_of_day(), world_->simulation_seconds, position, *sun_, scene_);
    continent_view_.animate_wildlife(terrain_models_, position, delta_seconds,
                                     world_->time_of_day());
    particles_.begin_frame(delta_seconds);
    update_construction(position, focus);
    if (world_->water) {
        if (world_->water->raining)
            particles_.precipitation(position, *continent_, world_->water->snowing(position.y));
        particles_.rapids(world_->water->rapids, position);
        particles_.mist(world_->water->impacts, position);
        for (auto spring : world_->water->springs)
            particles_.spring(spring);
    }
    characters_.update_lights(particles_, lighting_mode_);
    auto const strength = environment_.torch_strength();
    for (auto &torch : wall_torches_) {
        torch.light->enabled = false;
        auto &state = torch.model->state;
        auto const distance = glm::distance(position, glm::vec3{state.world_transform[3]});
        state.visible = distance < 100.F && !world_->terrain.collapsed(torch.building);
        if (!state.visible || strength == 0) {
            torch.emitter = {};
            continue;
        }
        auto &light = torch.light->parameters;
        light = particles_.emit_torch(torch.emitter, torch.building, state.world_transform,
                                      scene::FireKind::WallTorch, strength);
        light.range = 16.F;
        select(*torch.light);
    }
    particles_.submit(scene_, environment_.definition().effects);
    return settled;
}

std::vector<WorldTextItem> WorldPresentation::world_labels(scene::FpsCamera const &camera,
                                                           Language language) const
{
    // Billboard labels stay at the bloom soft knee's zero-contribution boundary.
    // Printed panel lettering keeps the caller's colour.
    constexpr glm::vec3 label_color{1.F, 1.F, 1.F};
    std::vector<WorldTextItem> labels;

    for (auto const &label : continent_->labels())
        if (!world_->terrain.collapsed(label.building) &&
            (label.reading_distance == 0 ||
             glm::distance(world_->player(observer_).pose.position(), label.position) <=
                 label.reading_distance))
            labels.push_back({.text = dialogs(language).names().sign(label.text_id),
                              .center = label.position,
                              .line_height = label.line_height,
                              .color = label_color,
                              .normal = camera.position() - label.position});

    if (auto const &campaign = world_->players.at(observer_).campaign)
        for (auto const &market : campaign->markets)
            if (market.sign) {
                float const face = camera.position().z >= market.sign->base.z ? 1.F : -1.F;
                append_shop_sign(labels, face, font_.atlas(), dialogs(language), market,
                                 world_->character({market.vendor}));
            }

    auto const &player = world_->players.at(observer_);
    if (!player.dialog && player.greeting != Greeting::None) {
        auto const &npc = world_->character(*player.interaction_target);
        auto const center = npc.pose.position() + glm::vec3{0, npc.pose.body.height + .3F, 0};
        WorldTextItem greeting{.text = dialogs(language).names().greeting(player.greeting),
                               .center = center,
                               .line_height = .12F,
                               .color = label_color,
                               .normal = camera.position() - center};
        // A small shadow behind the billboard keeps it legible against the sky.
        auto const basis = text::plane_basis(greeting.normal);
        auto shadow = greeting;
        shadow.center += .006F * (basis.right - basis.up - basis.normal);
        shadow.color = glm::vec3{0};
        labels.push_back(std::move(shadow));
        labels.push_back(std::move(greeting));
    }
    auto const local_id = world_->player(observer_).keyid;
    for (auto const &character : world_->characters) {
        if (!character.speech || character.keyid == local_id ||
            character.dialog_partner == local_id)
            continue;
        auto const center =
            character.pose.position() + glm::vec3{0, character.pose.body.height + 1.F, 0};
        labels.push_back({.text = dialogs(language).speech(*character.speech),
                          .center = center,
                          .line_height = 0.25F,
                          .color = label_color,
                          .normal = camera.position() - center});
    }

    return labels;
}

std::uint32_t WorldPresentation::object_capacity() const
{
    std::size_t const maximum = std::numeric_limits<std::uint32_t>::max();
    auto const count = scene_.draw_count() + continent_view_.grass_capacity_slack();
    if (count > maximum)
        throw Error("world draw capacity exceeds the supported range");
    return static_cast<std::uint32_t>(count);
}

Continent const &WorldPresentation::continent() const
{
    return *continent_;
}

GameLocation WorldPresentation::location(HudText const &text) const
{
    // Location follows the character even while the camera is panned elsewhere.
    glm::vec2 const position{world_->player(observer_).pose.position().x,
                             world_->player(observer_).pose.position().z};
    auto const *region = continent_->region_at(position);
    auto const *place = continent_->location_at(position);
    auto const *road = continent_->road_at(position);
    auto const &id = continent_->identity().id;
    return {.region = text.place(id, "region", *region),
            .place = place  ? text.place(id, "location", *place)
                     : road ? text.place(id, "road", *road)
                            : std::string_view{text.wilderness}};
}

float WorldPresentation::water_depth(glm::vec3 position) const
{
    return world_->water ? world_->water->depth_at(*continent_, position) : 0.F;
}

bool WorldPresentation::update(float delta_seconds, WorldPresentationInput const &input)
{
    resources_.stream();
    bool const characters_ready = characters_.sync(scene_);
    if (input.toggle_outfit)
        characters_.toggle_outfit();
    if (input.cycle_lighting)
        lighting_mode_ = (lighting_mode_ + 1) % std::tuple_size_v<decltype(HudText::lighting)>;
    output_.exposure =
        std::clamp(output_.exposure * std::exp2(static_cast<float>(input.exposure_steps) * 0.5F),
                   0.03125F, 16.0F);
    characters_.prepare_animation(delta_seconds);
    scene_.update_animations(delta_seconds);
    characters_.finish_animation(delta_seconds);
    return update_scene(delta_seconds, input) && characters_ready;
}

void WorldPresentation::update_listener(scene::FpsCamera const &camera)
{
    if (auto fog = scene_.fog(); fog && camera.position().y * 4.F > fog->end) {
        // At overview height even the closest terrain would disappear in distance fog.
        fog->end = camera.position().y * 4.F;
        scene_.set_fog(fog);
    }
    audio_.update(camera.position(), camera.forward(), camera.up());
}

void WorldPresentation::set_volume(float volume_percent)
{
    audio_.set_volume(volume_percent);
}

audio::AudioContext const &WorldPresentation::audio_context() const
{
    return audio_.context();
}

OutputSettings const &WorldPresentation::output() const
{
    return output_;
}

GpuFont const &WorldPresentation::font() const
{
    return font_;
}

double WorldPresentation::time_of_day() const
{
    return world_->time_of_day();
}

int WorldPresentation::grass_density() const
{
    return grass_density_;
}

void WorldPresentation::set_grass_density(int density)
{
    grass_density_ = density;
    continent_view_.set_grass_density(density);
}

FogSettings &WorldPresentation::fog_settings()
{
    return environment_.fog_settings();
}

} // namespace lc1
