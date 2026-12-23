#include "lc1/game/player/player-view.hpp"

#include "lc1/game/character/character.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/platform/input.hpp"

#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>

namespace lc1 {
glm::vec3 PlayerView::screen_ray(glm::vec2 pixel, glm::vec2 viewport) const
{
    auto uv = pixel / viewport * 2.F - 1.F;
    auto const direction = glm::inverse(camera_.projection_matrix()) * glm::vec4{uv.x, -uv.y, 1, 1};
    return glm::normalize(glm::transpose(glm::mat3(camera_.view_matrix())) * glm::vec3(direction));
}

std::optional<glm::vec3> PlayerView::ground_target(glm::vec2 pixel, glm::vec2 viewport,
                                                   float height) const
{
    if (viewport.x <= 0 || viewport.y <= 0)
        return {};
    auto const ray = screen_ray(pixel, viewport);
    if (ray.y >= -.001F)
        return {};
    auto const origin = camera_.position();

    for (int pass = 0; pass < 5; ++pass) {
        float const depth = (height - origin.y) / ray.y;
        if (depth <= 0)
            return {};
        auto const hit = origin + ray * depth;
        glm::vec2 const xz{hit.x, hit.z};
        auto ground = continent_->ground_height(xz);
        if (!ground)
            return {};
        if (std::abs(*ground - height) < .05F)
            return glm::vec3{xz.x, *ground, xz.y};
        height = *ground;
    }
    return {};
}

namespace {
glm::vec2 edge_motion(glm::vec2 cursor, glm::vec2 size)
{
    if (size.x <= 0.0F || size.y <= 0.0F || !std::isfinite(cursor.x) || !std::isfinite(cursor.y) ||
        cursor.x < 0.0F || cursor.y < 0.0F || cursor.x >= size.x || cursor.y >= size.y)
        return glm::vec2{0.0F};

    // A logical-point edge band keeps the feel consistent on HiDPI displays.
    float const band = std::min({24.0F, size.x * 0.5F, size.y * 0.5F});
    auto strength = [band](float distance) {
        return std::clamp((band - distance) / band, 0.0F, 1.0F);
    };
    glm::vec2 direction{strength(size.x - cursor.x) - strength(cursor.x),
                        strength(cursor.y) - strength(size.y - cursor.y)};
    // Corners must not move faster than the maximum speed along a single edge.
    return direction / std::max(glm::length(direction), 1.0F);
}

} // namespace

PlayerView::PlayerView(Continent const &continent, glm::vec3 player_position)
    : continent_{&continent},
      oblique_camera_{player_position, glm::length(continent.bounds().max - continent.bounds().min)}
{
    camera_.set_zfar(128000.0F);
    oblique_camera_.apply(camera_);
}

void PlayerView::toggle(CharacterPose const &player)
{
    if (!oblique())
        first_person_camera_.remember_angles(player);
    else
        camera_.set_znear(0.1F);
    view_changed_ = true;
    switch (mode_) {
    case ViewMode::Oblique:
        mode_ = ViewMode::FirstPerson;
        update_camera(0.0F, player);
        spdlog::debug("[camera] first-person");
        break;
    case ViewMode::FirstPerson:
        mode_ = ViewMode::ThirdPerson;

        update_camera(0.0F, player);
        spdlog::debug("[camera] third-person");
        break;
    case ViewMode::ThirdPerson:
        look_offset_ = {};
        mode_ = ViewMode::Oblique;
        // Recenter while preserving zoom and the Y lock state.
        oblique_camera_.recenter(player.position());
        oblique_camera_.update(0.0F, camera_, player.position());
        spdlog::debug("[camera] oblique");
        break;
    }
}

void PlayerView::update_view_mode(CameraActions actions, CharacterPose const &player)
{
    if (actions.toggle_view)
        toggle(player);

    oblique_camera_.set_recenter_held(oblique() && !player.debug_flying && actions.recenter_held);
    if (oblique() && actions.toggle_lock) {
        oblique_camera_.toggle_lock();
        spdlog::debug("[camera] {}", oblique_camera_.locked() ? "locked to player" : "free camera");
    }
    if (oblique())
        oblique_camera_.apply(camera_);
}

void PlayerView::prepare_input(glm::vec2 look_delta, bool keyboard_enabled, bool mouse_enabled,
                               bool free_look)
{
    free_look_ = !oblique() && keyboard_enabled && mouse_enabled && free_look;
    if (free_look_ && !view_changed_) {
        look_offset_ -= look_delta * PlayerCharacterController::look_sensitivity;
        look_offset_.x = std::remainder(look_offset_.x, 360.F);
    }
    character_input_ = {
        .look_delta = view_changed_ || free_look_ ? glm::vec2{} : look_delta,
        .keyboard_enabled = keyboard_enabled,
        .mouse_enabled = mouse_enabled,
        .mode = mode_,
        .view_changed = view_changed_,
        .restored_first_person_angles = first_person_camera_.remembered_angles(),
        .view_heading =
            oblique() && (keyboard_enabled || mouse_enabled) ? camera_.heading() : glm::vec3{},
    };
    view_changed_ = false;
}

PlayerCharacterInput const &PlayerView::character_input() const
{
    return character_input_;
}

void PlayerView::update_pointer(float delta_seconds, InputState const &devices,
                                glm::vec2 viewport_size, bool pointer_active)
{
    if (!oblique())
        return;
    oblique_camera_.zoom(devices.scroll().y);
    if (pointer_active) {
        auto const before = oblique_camera_.center();
        oblique_camera_.pan(delta_seconds, edge_motion(devices.cursor(), viewport_size),
                            continent_->bounds());
        auto const p = oblique_camera_.center();
        if (before != p)
            oblique_camera_.recenter({p.x, continent_->exterior({p.x, p.z})->height, p.z});
    }
}

void PlayerView::update_camera(float delta_seconds, CharacterPose const &player,
                               std::optional<glm::mat4> eye_transform, std::span<Tree const> trees,
                               std::span<OreNode const> ores, Terrain const *terrain)
{
    if (!free_look_) {
        look_offset_ *= std::exp(-18.F * delta_seconds);
        if (glm::length(look_offset_) < 0.01F)
            look_offset_ = {};
    }
    auto pose = player;
    pose.relative_look_yaw += look_offset_.x;
    pose.relative_look_pitch = std::clamp(player.look_pitch() + look_offset_.y, -89.F, 89.F);
    if (free_look_)
        look_offset_.y = pose.relative_look_pitch - player.look_pitch();
    switch (mode_) {
    case ViewMode::Oblique:
        oblique_camera_.update(delta_seconds, camera_, player.position());
        break;
    case ViewMode::FirstPerson:
        first_person_camera_.update(camera_, pose, eye_transform);
        break;
    case ViewMode::ThirdPerson:
        third_person_camera_.update(camera_, pose, *continent_, trees, ores, terrain);
        break;
    }
}

} // namespace lc1

namespace lc1 {

void PlayerView::set_aspect_ratio(float aspect_ratio)
{
    camera_.set_aspect_ratio(aspect_ratio);
}

bool PlayerView::oblique() const
{
    return mode_ == ViewMode::Oblique;
}

bool PlayerView::first_person() const
{
    return mode_ == ViewMode::FirstPerson;
}

std::optional<glm::vec3> PlayerView::map_focus() const
{
    if (oblique() && !oblique_camera_.locked())
        return oblique_camera_.center();
    return {};
}

scene::FpsCamera const &PlayerView::camera() const
{
    return camera_;
}

} // namespace lc1
