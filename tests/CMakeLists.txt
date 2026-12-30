if(NOT BUILD_TESTING)
    return()
endif()



# Keep the documented standalone test binaries beside the application.
if(NOT DEFINED CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
endif()

function(lc1_add_test_executable target library)
    add_executable(${target} ${ARGN})
    target_link_libraries(${target} PRIVATE ${library})
    lc1_enable_warnings(${target})
    if(MINGW)
        target_link_options(${target} PRIVATE -static)
    endif()
endfunction()

find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
foreach(case IN ITEMS margins frame reports)
    add_test(NAME performance.${case}
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test_performance.py"
                PerformanceTests.test_${case})
    set_tests_properties(performance.${case} PROPERTIES LABELS "unit")
endforeach()

add_test(NAME descriptor_heap_shader_interfaces
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/check_heap_shaders.py"
        --sample-shading "${PROJECT_BINARY_DIR}/shaders/shader.spv"
        --sample-shading "${PROJECT_BINARY_DIR}/shaders/opaque-dry.spv"
        --sample-shading "${PROJECT_BINARY_DIR}/shaders/water.spv"
        --pixel-shading "${PROJECT_BINARY_DIR}/shaders/opaque-pixel.spv"
        --pixel-shading "${PROJECT_BINARY_DIR}/shaders/opaque-dry-pixel.spv"
        "${PROJECT_BINARY_DIR}/shaders/opaque-pixel.spv"
        "${PROJECT_BINARY_DIR}/shaders/opaque-dry-pixel.spv"
        "${PROJECT_BINARY_DIR}/shaders/water.spv"
        "${PROJECT_BINARY_DIR}/shaders/opaque-dry.spv"
        "${PROJECT_BINARY_DIR}/shaders/shader.spv"
        "${PROJECT_BINARY_DIR}/shaders/visibility.spv"
        "${PROJECT_BINARY_DIR}/shaders/shadow-trace.spv"
        "${PROJECT_BINARY_DIR}/shaders/ddgi-trace.spv"
        "${PROJECT_BINARY_DIR}/shaders/ddgi-blend.spv"
        "${PROJECT_BINARY_DIR}/shaders/ddgi-resolve.spv"
        "${PROJECT_BINARY_DIR}/shaders/temporal-shadows.spv"
        "${PROJECT_BINARY_DIR}/shaders/spatial-shadows.spv"
        "${PROJECT_BINARY_DIR}/shaders/tone-map.spv"
        "${PROJECT_BINARY_DIR}/shaders/text.spv")
add_test(NAME heap_struct_generator
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_heap_struct_generator.py"
        --slangc "${SLANGC_EXECUTABLE}")

add_executable(lc1_error_tests
    error.cpp
    "${PROJECT_SOURCE_DIR}/liblc1/src/error.cpp"
)
target_include_directories(lc1_error_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/liblc1/include"
)
lc1_enable_warnings(lc1_error_tests)
add_test(NAME error_diagnostics
    COMMAND lc1_error_tests)

lc1_add_test_executable(lc1_descriptor_heap_capacity_tests lc1_engine
    descriptor-heap-capacity.cpp
)
add_test(NAME descriptor_heap_capacity
    COMMAND lc1_descriptor_heap_capacity_tests)

lc1_add_test_executable(lc1_input_tests lc1_engine input.cpp)
add_test(NAME input_routing
    COMMAND lc1_input_tests)


# List each case once. CTest and the executable use the same names and order.
# Generate the dispatch table at configure time so discovery needs no executable,
# runtime libraries or GPU, including when cross-compiling.
set(fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
function(lc1_add_suite suite target library)
    cmake_parse_arguments(PARSE_ARGV 3 cases "CUSTOM_MAIN" "INPUT"
        "SOURCES;UNIT;INTEGRATION;RUNTIME")
    lc1_add_test_executable(${target} ${library} ${cases_SOURCES})
    if(NOT cases_CUSTOM_MAIN)
        target_sources(${target} PRIVATE support/main.cpp)
    endif()

    set(parameter "")
    if(cases_INPUT)
        set(parameter "std::filesystem::path const &")
    endif()
    set(declarations "")
    set(entries "")
    foreach(kind IN ITEMS UNIT INTEGRATION RUNTIME)
        string(TOLOWER "${kind}" label)
        # Only runtime checks run beside the application's runtime link.
        set(work_dir "${CMAKE_CURRENT_BINARY_DIR}")
        if(kind STREQUAL "RUNTIME")
            set(work_dir "${PROJECT_BINARY_DIR}")
        endif()
        foreach(name IN LISTS cases_${kind})
            string(APPEND declarations "void ${name}(${parameter});\n")
            string(APPEND entries "    {\"${name}\", ${name}},\n")
            add_test(NAME ${suite}.${name}
                COMMAND ${target} ${cases_INPUT} --case ${name}
                WORKING_DIRECTORY "${work_dir}")
            set_tests_properties(${suite}.${name} PROPERTIES
                LABELS "${suite};${label}")
        endforeach()
    endforeach()

    set(generated "${CMAKE_CURRENT_BINARY_DIR}/${target}")
    configure_file(support/cases.hpp.in "${generated}/cases.hpp" @ONLY)
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}" "${generated}")
    target_compile_definitions(${target} PRIVATE
        LC1_TEST_FIXTURES_DIR="${fixtures}")
endfunction()

lc1_add_suite(world_map lc1_world_map_tests lc1_game
    SOURCES world-map.cpp
    UNIT
        identity_and_queries polyline_queries invalid_maps prototype_network
)

lc1_add_test_executable(lc1_swe_benchmark lc1_game EXCLUDE_FROM_ALL swe-benchmark.cpp)
lc1_add_test_executable(lc1_economy_benchmark lc1_game EXCLUDE_FROM_ALL economy-benchmark.cpp)
lc1_add_test_executable(lc1_population_benchmark lc1_game EXCLUDE_FROM_ALL population-benchmark.cpp)
target_link_libraries(lc1_population_benchmark PRIVATE lc1_server)
target_compile_definitions(lc1_population_benchmark PRIVATE LC1_TEST_FIXTURES_DIR="${fixtures}")

lc1_add_suite(terrain lc1_terrain_tests lc1_game
    SOURCES terrain.cpp
    UNIT terrain_edits terrain_materials terrain_surface terrain_backfill tunnel_collision terrain_stability water_inertia water_cycle dry_excavation spring_source mountain_stream divert_river foundation_failure
        regional_flow regional_shallows regional_dam regional_diversion regional_weather
        shovel_riverbank shovel_river_edge
    INTEGRATION terrain_save terrain_generated terrain_simulation cave_traversal ridge_traversal pit_rim landscape_save
    RUNTIME present_water present_water_sync
)
target_link_libraries(lc1_terrain_tests PRIVATE lc1_server)

lc1_add_suite(continent lc1_continent_tests lc1_game
    SOURCES continent.cpp
    UNIT
        grid_and_terrain collision_and_sliding blocked_motion terrain_collision_candidates
        segment_collision_candidates
        terrain_coverage relief_across_chunks
        camera_projection perspective_camera_zoom camera_lock_and_edge_pan
    INTEGRATION
        player_and_city forest_trunks valley_relief bell_ascent mill_walk
        vegetation_habitats vegetation_clearance vegetation_reload
        scenario_blocks showcase_platform_jump switchback_stairs
    RUNTIME present_relief continental_watersheds
)

lc1_add_suite(character lc1_character_tests lc1_game
    CUSTOM_MAIN
    SOURCES
        character.cpp
        character/animation.cpp
        character/blacksmith.cpp
        character/controllers.cpp
        character/dialog.cpp
    UNIT
        debug_flight prone_toggle remiel_point_input remiel_secondary_motion
        leg_height_proportions crouching jumping long_frame_platform_motion
        ceiling_collision motion_configuration height_and_support
        pose_and_movement stride_speed player_controllers bound_player_controller
        intent_rules sprint_stamina model_node_transforms resident_appearance
    INTEGRATION
        blacksmith_forging unavailable_processing dialog_script_validation
        recruitment_dialog companion_orders charge_stamina controller_intent_boundary
        patrol_round_trip patrol_swing_requests concrete_ai_behaviors
        melee_defense melee_skill melee_dodge_space melee_footwork melee_crossing
)

add_test(NAME villager_locomotion
    COMMAND lc1_character_tests --villager-activity)
set_tests_properties(villager_locomotion PROPERTIES LABELS "character;unit")

lc1_add_suite(resources lc1_resources_tests lc1_game
    SOURCES resources.cpp
    UNIT
        catalog_identity bag_weight bag_exchange crafting_capacity
        crafting_overflow recipe_identity repeated_inputs iron_processing
)

lc1_add_suite(combat lc1_combat_tests lc1_game
    SOURCES combat.cpp
    UNIT
        axe_tree_hits fallen_tree_processing overhead_reaches_log_underfoot
        directional_attacks frontal_guard directional_guard shield_guard polymorphic_weapon_use damage_and_reactions
        weapon_swap_during_swing interrupted_draw
        preparation_allows_movement attack_blocks_locomotion
        gameplay_controls_attack_duration attack_timing_and_deduplication
        frame_rates_and_multiple_targets geometry_and_occlusion
        visual_reactions
)

lc1_add_suite(dialog lc1_dialog_tests lc1_game
    CUSTOM_MAIN
    INPUT "${fixtures}/dialogs/catalog.yaml"
    SOURCES dialog.cpp
    INTEGRATION
        rules_and_lifecycle opening_selection bounty_opening archer_opening npc_initiates_and_player_decides
        two_human_participants npc_policy_and_limits
        ambient_scheduling_and_patrol nearby_search_boundaries invalid_catalogs
        unicode_catalog
)

add_test(NAME runtime_dialog_data
    COMMAND lc1_dialog_tests
        "${PROJECT_BINARY_DIR}/runtime/server/dialogs/catalog.yaml" --validate
    WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")

lc1_add_suite(save_data lc1_save_tests lc1_game
    CUSTOM_MAIN
    SOURCES save.cpp
    INTEGRATION
        seed_names_the_player an_existing_character_can_be_the_player
        a_save_without_an_example_loads invalid_sessions_are_rejected
        ambient_patrol_bindings multiple_player_bindings
        dangling_world_references_are_rejected
        inconsistent_world_records_are_rejected saved_files_remain_editable
        named_save_slots save_round_trip inventory_saves invalid_stowed_bow invalid_material_trades
        interrupted_save_installation character_levels
        model_configuration_round_trip motion_profile_migration invalid_continents
)

add_test(NAME runtime_save_data
    COMMAND lc1_save_tests runtime/server/saves/01
    WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")

lc1_add_suite(model_animation lc1_model_animation_tests lc1_game
    SOURCES model-animation.cpp
    UNIT
        linear_and_independent_playback alternate_motion steps_and_rotations
        invalid_data_and_atomic_updates mesh_expansion_and_character_content alternate_meshes
        definition_outlives_geometry flashlight_content builtin_surfaces boxing_pose guard_pose player_nod_clip
        first_person_visibility_mask gait_binding gait_foot_placement
        terrain_foot_placement slope_foot_placement hand_placement shared_grip
    INTEGRATION imported_player_and_weapon resident_content directional_gait crouching_gait idle_breathing
)

lc1_add_suite(scene lc1_scene_tests lc1_engine
    SOURCES scene.cpp
    UNIT
        scene_lifetime_and_snapshots model_ownership_animation_and_mounts
)

lc1_add_suite(model lc1_model_tests lc1_engine
    SOURCES model.cpp
    UNIT
        hierarchy_and_instances invalid_models single_mesh_compatibility
        shared_meshes
)

lc1_add_suite(model_loading lc1_model_loading_tests lc1_engine
    CUSTOM_MAIN
    SOURCES model-loading.cpp
    INTEGRATION
        files_and_animation external_glb_textures compressed_glb geometry_variants mesh_variants
        attribute_encodings invalid_files skinning
)
target_link_libraries(lc1_model_loading_tests PRIVATE zstd::libzstd)

lc1_add_suite(tangent_space lc1_tangent_tests lc1_engine
    SOURCES tangent-space.cpp
    UNIT
        basic_frame mirrored_chart invalid_input
)

lc1_add_suite(game_simulation lc1_game_simulation_tests lc1_game
    SOURCES game-simulation.cpp
    INTEGRATION
        presentation_interpolation interpolation_identity embedded_arrow_pose
        control_transfer_requests_are_consumed_once
        transfer_discards_old_input merged_combat_direction
        showcase_collision configured_gravity fixed_rate_and_messages one_shot_inputs independent_players
        client_views tree_species_snapshot journal_snapshot selection_messages observer_interest interest_prefetch interest_crossing interest_campaign camp_reinforcement
        predicted_controls predicted_motion prediction_animation_motion prediction_animated_controls
        prediction_animated_look
        prediction_walk_cadence prediction_stall prediction_reconciliation
        reconnect_player simultaneous_selection temporary_patrol_control
        equipment_and_tool_messages construction_messages construction_wall_network prepared_attack_input guard_input failure_and_shutdown
)
target_link_libraries(lc1_game_simulation_tests PRIVATE lc1_server)

lc1_add_suite(game_world lc1_game_world_tests lc1_game
    CUSTOM_MAIN
    SOURCES
        game-world.cpp
        game-world/controls.cpp
        game-world/campaign.cpp
        game-world/caravan.cpp
        game-world/formations.cpp
        game-world/relations.cpp
        game-world/gathering.cpp
        game-world/defense.cpp
        game-world/defense-archery.cpp
        game-world/construction.cpp
        game-world/inventory.cpp
        game-world/villager.cpp
    INTEGRATION
        inventory_equipment_and_flashlight iron_helmet_salvage
        construction_resume construction_collision construction_helpers construction_storage construction_foundation construction_occupied
        construction_stone_wall construction_city_migration construction_city_repair
        construction_city_breach construction_city_foundation construction_wall_combat
        defense_warning defense_hearing defense_retreat defense_manual_alarm
        defense_tower_archery defense_guard_resupply defense_drill defense_stable defense_tower_access
        defense_gate_clearance defense_tower_withdrawal
        construction_defense_storage construction_defense_geometry construction_wall_access
        construction_ditch construction_defense_migration
        construction_guard_assignment construction_guard_rebuild
        discard_and_pick_up mounted_helmet_fit shovel_terrain iron_production authored_tree_placements
        forest_logging prototype_logging tree_felling_and_processing crouch_checkpoint proportions_checkpoint
        debug_flight_input melee_damage_and_save control_physics_camera_order simultaneous_decisions deferred_weapon_change sidearm_checkpoint
        independent_interactions player_party_membership snapshot_lifetime remote_population dormant_roster caravan_events blocked_waypoint_approach marching_contact distant_battle crossing_columns
        combat_focus personal_targeting staggered_reservation remote_morale battle_scheduling counter_checkpoint ai_directional_guard bandit_archery
        rejected_load protected_vendor campaign_clock calendar_without_services campaign_catchup market_recovery_clock
        market_entry_points competing_buyers fallen_defenders shop_sign shop_sign_catalog shop_sign_binding
        material_trade material_capacity
        caravan_choice caravan_limits caravan_requote caravan_partial_sale caravan_wait caravan_hiring caravan_risk
        caravan_backhaul caravan_recovery caravan_credit caravan_reserves local_industries settlement_production household_order town_workshops settlement_prices
        campaign_market campaign_loot campaign_horse campaign_horse_wall campaign_horse_collision
        campaign_horse_melee campaign_horse_arrow campaign_horse_fall campaign_moving_fall campaign_horse_replacement campaign_charge campaign_escape campaign_capture
        campaign_supply wound_and_detention campaign_news campaign_outpost campaign_capacity campaign_delivery
        approach_greeting merchant_dialog_turns delivery_quote_changes bounty_dialog
        journal_bounty journal_legacy journal_delivery journal_rumor journal_farm
        follow_pace follow_facing follow_return_facing formation_turn_pace charge_approach
        formation_layouts selection_orders companion_yields companion_at_contact companion_spacing crowd_settles unformed_follow formation_depth neutral_attack_order formation_recall archer_recall formation_adherence formation_commands bow_flight archery_equipment archery_damage archery_training archer_accuracy archer_reposition archery_orders archery_movement formation_fire formation_march formation_passage
        follow_detour character_contacts movement_during_npc_dialog bandit_ambush social_rules neutral_accident party_hostility service_contracts dynamic_npc_roster world_and_save reload_world world_applies_control
        player_movement_and_save attack_animation_timing house_patrol_save
        village_residents daily_routine caravan_robbery robbery_reward robbery_legacy southfield_services scenario_inventory processing_checkpoint
    RUNTIME service_dialog_rules campaign_route merchant_signs
)

add_test(NAME villager_activity
    COMMAND lc1_game_world_tests "${PROJECT_BINARY_DIR}/runtime"
        "${PROJECT_SOURCE_DIR}/runtime/server/saves/01"
    WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")

lc1_add_suite(player_view lc1_player_view_tests lc1_game
    SOURCES player-view.cpp
    UNIT
        shared_position_and_remembered_look zoom_and_unlock_survive_switching
        disabled_input_preserves_pose independent_capture_gates
        pointer_pan_and_recenter_priority first_person_pitch_axes
        animated_eye_mount steady_first_person long_frame_camera_pan directional_mouse_input
        weapon_mouse_binding guard_mouse_binding guard_direction_input guard_attack_priority third_person_follow third_person_collision
    RUNTIME villager_eye_forward
)

lc1_add_suite(game_ui lc1_game_ui_tests lc1_game
    SOURCES game-ui.cpp
    UNIT
        panel_input_gate escape_closes_player_info menu_overlay panel_binding combat_indicators
        input_contexts dialog_reveal journal_navigation map_navigation map_input_capture construction_input keyboard_orders selection_keys
        pin_cardinal_directions pin_turn_and_movement pin_viewport_aspect pin_separation pin_arrival
    RUNTIME language_settings language_fallback combat_indicator_settings
)

lc1_add_suite(render_graph lc1_render_graph_tests lc1_engine
    SOURCES render-graph.cpp
    UNIT
        empty_graph_and_command_reference dependency_order unread_attachments
        imported_resource_versions in_place_versions invalid_in_place_versions
        invalid_resource_dependencies invalid_pass_definitions
        compilation_lifetime_and_recovery
)

lc1_add_suite(environment lc1_environment_tests lc1_game
    CUSTOM_MAIN
    INPUT "${fixtures}/environment.yaml"
    SOURCES environment.cpp
    INTEGRATION
        daylight_and_fog clock_and_overrides zone_sound stationary_particles torch_trail
)

lc1_add_suite(runtime_data lc1_runtime_data_tests lc1_game
    SOURCES runtime-data.cpp
    RUNTIME
        presentation vegetation_models regional_travel town_garrison wall_walk_joints caravan_dispatch blacksmith_services farm_lead dialog_glyphs
)

lc1_add_test_executable(lc1_soundscape_tests lc1_game soundscape.cpp)
add_test(NAME soundscape
    COMMAND lc1_soundscape_tests)
add_test(NAME defense_alarm
    COMMAND lc1_soundscape_tests --alarm)
add_test(NAME audio_playback
    COMMAND lc1_soundscape_tests --backend
    "${PROJECT_BINARY_DIR}/runtime/client/assets"
    WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")
set_tests_properties(audio_playback PROPERTIES
    ENVIRONMENT "ALSOFT_DRIVERS=null"
)

lc1_add_suite(graphics_settings lc1_graphics_settings_tests lc1_engine
    SOURCES graphics-settings.cpp "${PROJECT_SOURCE_DIR}/lc1/graphics-settings.cpp"
    UNIT invalid_settings
    INTEGRATION settings_round_trip
    RUNTIME graphics_presets
)
target_link_libraries(lc1_graphics_settings_tests PRIVATE imgui::imgui)

lc1_add_test_executable(lc1_cloud_noise_tests lc1_engine cloud-noise.cpp)

lc1_add_suite(font_layout lc1_font_tests lc1_engine
    SOURCES font.cpp
    UNIT utf8_decoding
    RUNTIME
        chinese_coverage atlas_contents measurement single_line multiple_lines wrapped_lines
        placement oriented_placement
)

add_test(NAME cloud_noise
    COMMAND lc1_cloud_noise_tests)

lc1_add_test_executable(lc1_logging_tests lc1_engine
    logging.cpp "${PROJECT_SOURCE_DIR}/lc1/logging.cpp")
add_test(NAME logging COMMAND lc1_logging_tests)

set_tests_properties(descriptor_heap_shader_interfaces heap_struct_generator
    logging PROPERTIES LABELS "integration")
set_tests_properties(error_diagnostics descriptor_heap_capacity input_routing
    soundscape defense_alarm cloud_noise PROPERTIES LABELS "unit")
set_tests_properties(runtime_dialog_data runtime_save_data villager_activity
    audio_playback PROPERTIES LABELS "runtime")

if(MINGW)
    target_link_options(lc1_error_tests PRIVATE -static)
endif()

if(NOT CMAKE_CROSSCOMPILING OR MINGW)
    # GPU integration targets need a display/GPU and the Conan run env.
    lc1_add_test_executable(lc1_frame_benchmark lc1_game
        EXCLUDE_FROM_ALL frame-benchmark.cpp
        "${PROJECT_SOURCE_DIR}/lc1/graphics-settings.cpp"
    )
    add_dependencies(lc1_frame_benchmark shaders)

    lc1_add_test_executable(lc1_descriptor_heap_tests lc1_engine
        EXCLUDE_FROM_ALL descriptor-heap.cpp
    )
    add_dependencies(lc1_descriptor_heap_tests descriptor_heap_test_shader)

    lc1_add_test_executable(lc1_descriptor_heap_bulk_tests lc1_engine
        EXCLUDE_FROM_ALL descriptor-heap-bulk.cpp
    )
    add_dependencies(lc1_descriptor_heap_bulk_tests
        descriptor_heap_bulk_test_shader
    )

    lc1_add_test_executable(lc1_temporal_shadow_tests lc1_engine
        EXCLUDE_FROM_ALL temporal-shadows.cpp
    )
    add_dependencies(lc1_temporal_shadow_tests shaders)

    lc1_add_test_executable(lc1_terrain_gpu_tests lc1_game EXCLUDE_FROM_ALL
        terrain-gpu.cpp terrain-benchmark.cpp pbr/capture.cpp
    )
    target_compile_definitions(lc1_terrain_gpu_tests PRIVATE LC1_TEST_FIXTURES_DIR="${fixtures}")
    target_include_directories(lc1_terrain_gpu_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(lc1_terrain_gpu_tests shaders)

    lc1_add_test_executable(lc1_shadow_path_tests lc1_engine
        EXCLUDE_FROM_ALL shadow-paths.cpp
    )
    add_dependencies(lc1_shadow_path_tests shaders)

    add_executable(lc1_pbr_tests EXCLUDE_FROM_ALL
        pbr.cpp
        pbr/atmosphere.cpp
        pbr/capture.cpp
        pbr/ddgi.cpp
        pbr/first-person.cpp
        pbr/gathering.cpp
        pbr/inventory.cpp
        pbr/materials.cpp
        pbr/model-animation.cpp
        pbr/player-models.cpp
        pbr/showcase.cpp
        "${PROJECT_SOURCE_DIR}/liblc1/src/game/debug/pbr-showcase.cpp"
        pbr/torch.cpp
        pbr/village.cpp
        pbr/horizon.cpp
        "${PROJECT_SOURCE_DIR}/lc1/imgui-layer.cpp"
        "${PROJECT_SOURCE_DIR}/lc1/character-preview-renderer.cpp"
    )
    target_link_libraries(lc1_pbr_tests PRIVATE
        lc1_game
        imgui_backend
        Freetype::Freetype
    )
    target_sources(lc1_pbr_tests PRIVATE
        "${IMGUI_FREETYPE_DIR}/imgui_freetype.cpp"
    )
    target_include_directories(lc1_pbr_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}" "${IMGUI_FREETYPE_DIR}"
    )
    lc1_enable_warnings(lc1_pbr_tests)
    if(MINGW)
        target_link_options(lc1_pbr_tests PRIVATE -static)
    endif()
    add_dependencies(lc1_pbr_tests shaders)

    lc1_add_test_executable(lc1_cloud_tests lc1_engine
        EXCLUDE_FROM_ALL clouds.cpp
    )
    add_dependencies(lc1_cloud_tests shaders)
endif()
