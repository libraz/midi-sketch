# The shipping WASM build omits the note provenance fields, so a handful of
# tests cannot be expressed there: their subject is either the record itself or
# a property whose only handle is the record. Those tests are compiled out under
# MIDISKETCH_NOTE_PROVENANCE and each says, at its own guard, which property the
# shipping build therefore does not check. To list them:
#
#   grep -rn "Not verified in the shipping build" tests/
#
# Everything else has to compile and pass in both shapes. Build the shipping
# shape with -DMIDISKETCH_NO_PROVENANCE=ON.

# Google Test
include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.18.0
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

# Test sources
set(TEST_SOURCES
  core/types_test.cpp
  core/structure_test.cpp
  core/chord_test.cpp
  core/chord_theory_improvements_test.cpp
  core/generator_test.cpp
  core/generator_di_test.cpp
  core/generator_vocal_test.cpp
  core/generator_vocal_first_test.cpp
  core/supplied_vocal_test.cpp
  core/generator_motif_test.cpp
  core/motif_riff_coherence_test.cpp
  core/generator_dynamics_test.cpp
  core/generator_state_test.cpp
  core/midi_track_test.cpp
  core/arrangement_test.cpp
  core/song_test.cpp
  core/style_preset_test.cpp
  core/harmony_integration_test.cpp
  core/track_registration_guard_test.cpp
  core/track_base_test.cpp
  core/harmony_context_debug_test.cpp
  core/call_test.cpp
  core/randomness_test.cpp
  core/secondary_dominant_planner_test.cpp
  core/motif_test.cpp
  core/motif_transform_test.cpp
  core/struct_layout_test.cpp
  core/basic_types_test.cpp
  core/pitch_utils_test.cpp
  core/chord_utils_test.cpp
  core/melody_templates_test.cpp
  core/melody_evaluator_test.cpp
  core/hook_utils_test.cpp
  core/melody_embellishment_test.cpp
  core/syllabic_subdivider_test.cpp
  core/piano_roll_test.cpp
  cli/args_test.cpp
  cli/display_helpers_test.cpp
  cli/file_input_test.cpp
  cli/generate_mode_test.cpp
  cli/validate_mode_test.cpp
  ../src/cli/args.cpp
  ../src/cli/generate_mode.cpp
  ../src/cli/regenerate_mode.cpp
  ../src/cli/input_mode.cpp
  ../src/cli/validate_mode.cpp
  ../src/cli/display_helpers.cpp
  core/music_theory_test.cpp
  core/velocity_test.cpp
  core/track_velocity_test.cpp
  core/post_processor_test.cpp
  core/motif_duck_test.cpp
  core/motif_relocation_palette_test.cpp
  core/tempo_map_test.cpp
  core/modulation_calculator_test.cpp
  core/modulation_bgm_test.cpp
  core/modulation_vocal_range_test.cpp
  core/section_utils_test.cpp
  core/json_helpers_test.cpp
  core/production_blueprint_test.cpp
  core/blueprint_flow_invariant_test.cpp
  core/rhythm_grid_invariant_test.cpp
  core/euclidean_rhythm_test.cpp
  core/staggered_entry_test.cpp
  core/layer_schedule_test.cpp
  core/emotion_curve_test.cpp
  core/harmonic_rhythm_test.cpp
  core/harmonic_rhythm_subdivision_test.cpp
  core/exit_pattern_test.cpp
  core/secondary_dominant_test.cpp
  core/slash_chord_test.cpp
  core/motif_motion_test.cpp
  core/genre_expansion_test.cpp
  core/section_modifier_test.cpp
  core/coordinator_test.cpp
  core/voice_limit_test.cpp
  core/note_creator_test.cpp
  core/chord_boundary_test.cpp
  core/clash_gate_test.cpp
  core/vocal_sustain_gate_test.cpp
  core/vocal_chord_boundary_clip_test.cpp
  core/select_best_candidate_test.cpp
  core/velocity_helper_test.cpp
  core/rng_util_test.cpp
  core/constraint_pipeline_test.cpp
  core/chord_progression_tracker_test.cpp
  core/rewrite_pitch_guard_test.cpp
  core/collision_detector_queries_test.cpp
  core/passing_tone_tolerance_test.cpp
  midi/midi_writer_smf1_test.cpp
  midi/cc_event_test.cpp
  midi/midi_reader_test.cpp
  midi/midi_validator_test.cpp
  midi/ump_test.cpp
  midi/midi2_writer_test.cpp
  midi/midi2_reader_test.cpp
  track/arpeggio_test.cpp
  track/leap_resolution_test.cpp
  track/vocal_section_seed_test.cpp
  track/vocal_test.cpp
  track/vocal_helpers_test.cpp
  track/vocal_recitation_test.cpp
  track/phrase_plan_test.cpp
  track/chord_track_test.cpp
  track/bass_test.cpp
  track/bass_theory_test.cpp
  track/bass_integration_test.cpp
  track/bass_pattern_test.cpp
  track/chord_with_context_test.cpp
  track/drums_test.cpp
  track/melody_designer_test.cpp
  track/motif_test.cpp
  track/aux_test.cpp
  track/phrase_ending_test.cpp
  track/dissonance_fixes_test.cpp
  track/se_test.cpp
  track/vocal_analysis_test.cpp
  track/motif_vocal_coordination_test.cpp
  track/guitar_test.cpp
  track/guitar_collision_test.cpp
  track/guitar_timeline_harmony_test.cpp
  track/fretted_instrument_test.cpp
  instrument/keyboard_model_test.cpp
  track/rhythm_sync_test.cpp
  track/bpm_scaling_test.cpp
  track/melody_utils_test.cpp
  instrument/drum_performer_test.cpp
  analysis/dissonance_test.cpp
  analysis/non_diatonic_detection_test.cpp
  api/c_api_test.cpp
  api/humanize_fields_test.cpp
  api/events_json_test.cpp
  integration/dissonance_integration_test.cpp
  integration/dissonance_diagnostic_test.cpp
  integration/cross_paradigm_test.cpp
  integration/harmonic_intent_test.cpp
  integration/provenance_integrity_test.cpp
  track/chord_merge_characterization_test.cpp
  track/chord_collision_regression_test.cpp
  track/pitch_crossing_regression_test.cpp
  track/generator_iteration_snapshot_test.cpp
  core/harmony_interface_test.cpp
  core/guide_chord_test.cpp
  track/phrase_tail_rest_test.cpp
  track/vocal_guide_tone_test.cpp
  track/vocal_hook_boundary_test.cpp
  track/phrase_planner_test.cpp
  track/mora_rhythm_test.cpp
  track/pitch_writeback_test.cpp
  core/generator_param_resolution_test.cpp
)

add_executable(midisketch_tests ${TEST_SOURCES})
target_include_directories(midisketch_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(midisketch_tests PRIVATE
  midisketch_lib
  GTest::gtest_main
)
# Tests that read a file from the source tree locate it from here, not from the
# working directory or a __FILE__ the generator may have made relative.
target_compile_definitions(midisketch_tests PRIVATE
  MIDISKETCH_SOURCE_ROOT="${PROJECT_SOURCE_DIR}"
)

gtest_discover_tests(midisketch_tests)
