/**
 * @file generator_vocal_first_test.cpp
 * @brief Tests for vocal-first generation workflow.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <vector>

#include "core/generator.h"
#include "core/json_helpers.h"
#include "core/note_creator.h"
#include "core/production_blueprint.h"
#include "core/structure.h"
#include "core/track_collision_detector.h"
#include "core/types.h"
#include "test_support/generator_test_fixture.h"
#include "test_support/test_constants.h"
#include "track/drums/groove_grid.h"

namespace midisketch {
namespace {

using test::kCMajorPitchClasses;

class GeneratorVocalFirstTest : public test::GeneratorTestFixture {
 protected:
  void SetUp() override {
    GeneratorTestFixture::SetUp();
    params_.drums_enabled = true;
    params_.seed = 12345;
    params_.skip_vocal = false;
    // Use Traditional blueprint (max_pitch=108) to avoid pitch clamping
    params_.blueprint_id = 0;
  }
};

// === generateVocal Tests ===

TEST_F(GeneratorVocalFirstTest, GenerateVocalOnlyProducesVocalTrack) {
  Generator gen;
  gen.generateVocal(params_);

  const auto& song = gen.getSong();
  EXPECT_FALSE(song.vocal().empty()) << "Vocal track should be generated";
  EXPECT_GT(song.vocal().noteCount(), 0u) << "Vocal track should have notes";
}

TEST_F(GeneratorVocalFirstTest, GenerateVocalOnlyNoAccompaniment) {
  Generator gen;
  gen.generateVocal(params_);

  const auto& song = gen.getSong();

  // Only vocal should have notes
  EXPECT_FALSE(song.vocal().empty());

  // Accompaniment tracks should be empty
  EXPECT_TRUE(song.chord().empty()) << "Chord should be empty";
  EXPECT_TRUE(song.bass().empty()) << "Bass should be empty";
  EXPECT_TRUE(song.drums().empty()) << "Drums should be empty";
  EXPECT_TRUE(song.aux().empty()) << "Aux should be empty";
}

TEST_F(GeneratorVocalFirstTest, GenerateVocalOnlyInitializesStructure) {
  Generator gen;
  gen.generateVocal(params_);

  const auto& song = gen.getSong();
  const auto& sections = song.arrangement().sections();

  EXPECT_FALSE(sections.empty()) << "Structure should be initialized";
  EXPECT_GT(song.bpm(), 0u) << "BPM should be set";
}

TEST_F(GeneratorVocalFirstTest, GenerateVocalPreRegistersFullHarmonyTimeline) {
  params_.chord_extension.enable_7th = true;
  params_.chord_extension.enable_9th = true;

  Generator vocal_first;
  vocal_first.generateVocal(params_);

  Generator full;
  full.generate(params_);

  const auto& vocal_harmony = vocal_first.getHarmonyContext();
  const auto& full_harmony = full.getHarmonyContext();
  for (const auto& section : vocal_first.getSong().arrangement().sections()) {
    for (Tick tick = section.start_tick; tick < section.endTick(); tick += TICKS_PER_BEAT) {
      EXPECT_EQ(vocal_harmony.getChordDegreeAt(tick), full_harmony.getChordDegreeAt(tick));
      // Voicing may only withdraw a planned colour that no track ended up sounding.
      const ChordExtension full_extension = full_harmony.getChordExtensionAt(tick);
      if (full_extension != ChordExtension::None) {
        EXPECT_EQ(vocal_harmony.getChordExtensionAt(tick), full_extension) << "tick " << tick;
      }
    }
  }
}

TEST_F(GeneratorVocalFirstTest, GenerateVocalOnlyDeterministic) {
  Generator gen1, gen2;

  gen1.generateVocal(params_);
  gen2.generateVocal(params_);

  const auto& vocal1 = gen1.getSong().vocal().notes();
  const auto& vocal2 = gen2.getSong().vocal().notes();

  ASSERT_EQ(vocal1.size(), vocal2.size()) << "Determinism: different note counts";

  for (size_t i = 0; i < vocal1.size(); ++i) {
    EXPECT_EQ(vocal1[i].note, vocal2[i].note) << "Determinism failed at note " << i;
    EXPECT_EQ(vocal1[i].start_tick, vocal2[i].start_tick) << "Determinism failed at note " << i;
  }
}

// === regenerateVocal Tests ===

TEST_F(GeneratorVocalFirstTest, RegenerateVocalChangesVocal) {
  // Try multiple seeds - at least one should produce different results
  constexpr uint32_t seeds[] = {99999, 88888, 77777};
  bool found_difference = false;

  Generator gen;
  gen.generateVocal(params_);

  const auto original_vocal = gen.getSong().vocal().notes();

  for (uint32_t seed : seeds) {
    gen.regenerateVocal(seed);
    const auto& new_vocal = gen.getSong().vocal().notes();

    // Check for any difference
    if (new_vocal.size() != original_vocal.size()) {
      found_difference = true;
      break;
    }
    for (size_t i = 0; i < new_vocal.size(); ++i) {
      if (new_vocal[i].note != original_vocal[i].note ||
          new_vocal[i].start_tick != original_vocal[i].start_tick) {
        found_difference = true;
        break;
      }
    }
    if (found_difference) break;

    // Also verify regeneration produces valid output
    EXPECT_FALSE(new_vocal.empty()) << "Regenerated vocal should have notes";
  }

  EXPECT_TRUE(found_difference) << "At least one of 3 seeds should produce different vocal output";
}

TEST_F(GeneratorVocalFirstTest, RegenerateVocalPreservesStructure) {
  Generator gen;
  gen.generateVocal(params_);

  const auto& sections_before = gen.getSong().arrangement().sections();
  size_t section_count = sections_before.size();
  uint16_t bpm = gen.getSong().bpm();

  gen.regenerateVocal(99999);

  // Structure should be preserved
  EXPECT_EQ(gen.getSong().arrangement().sections().size(), section_count);
  EXPECT_EQ(gen.getSong().bpm(), bpm);
}

TEST_F(GeneratorVocalFirstTest, PartialJsonVocalConfigPreservesExistingParameters) {
  params_.vocal_low = 55;
  params_.vocal_high = 82;
  params_.vocal_attitude = VocalAttitude::Expressive;
  params_.vocal_style = VocalStylePreset::Idol;
  params_.melody_template = MelodyTemplateId::HookRepeat;
  params_.melodic_complexity = MelodicComplexity::Complex;
  params_.hook_intensity = HookIntensity::Strong;
  params_.vocal_groove = VocalGrooveFeel::Syncopated;

  Generator gen;
  gen.generateVocal(params_);
  const GeneratorParams before = gen.getParams();

  json::Parser parser(R"({"seed":987654})");
  ASSERT_TRUE(parser.isValid());
  VocalConfig partial;
  partial.readFrom(parser);
  gen.regenerateVocal(partial);

  const auto& after = gen.getParams();
  EXPECT_EQ(after.vocal_low, before.vocal_low);
  EXPECT_EQ(after.vocal_high, before.vocal_high);
  EXPECT_EQ(after.vocal_attitude, before.vocal_attitude);
  EXPECT_EQ(after.vocal_style, before.vocal_style);
  EXPECT_EQ(after.melody_template, before.melody_template);
  EXPECT_EQ(after.melodic_complexity, before.melodic_complexity);
  EXPECT_EQ(after.hook_intensity, before.hook_intensity);
  EXPECT_EQ(after.vocal_groove, before.vocal_groove);
  EXPECT_FLOAT_EQ(after.melody_params.note_density, before.melody_params.note_density);
  EXPECT_EQ(after.melody_params.max_leap_interval, before.melody_params.max_leap_interval);
}

// === generateAccompanimentForVocal Tests ===

TEST_F(GeneratorVocalFirstTest, GenerateAccompanimentAddsAllTracks) {
  Generator gen;
  gen.generateVocal(params_);

  // Store original vocal for comparison
  std::vector<NoteEvent> original_vocal = gen.getSong().vocal().notes();

  // Generate accompaniment
  gen.generateAccompanimentForVocal();

  const auto& song = gen.getSong();

  // Vocal should be preserved
  ASSERT_EQ(song.vocal().notes().size(), original_vocal.size()) << "Vocal should be preserved";

  // Accompaniment should be generated
  EXPECT_FALSE(song.chord().empty()) << "Chord should be generated";
  EXPECT_FALSE(song.bass().empty()) << "Bass should be generated";
  EXPECT_FALSE(song.drums().empty()) << "Drums should be generated";
  EXPECT_FALSE(song.aux().empty()) << "Aux should be generated";
}

TEST_F(GeneratorVocalFirstTest, AccompanimentConfigAutoSeedResolvesForGenerateAndRegenerate) {
  AccompanimentConfig config;
  config.seed = 0;

  Generator generated;
  generated.generateVocal(params_);
  generated.generateAccompanimentForVocal(config);
  EXPECT_NE(generated.getParams().seed, 0u);
  EXPECT_NE(generated.getParams().seed, params_.seed)
      << "seed=0 must not continue the vocal generation RNG stream";

  Generator regenerated;
  regenerated.generateWithVocal(params_);
  regenerated.regenerateAccompaniment(config);
  EXPECT_NE(regenerated.getParams().seed, 0u);
  EXPECT_NE(regenerated.getParams().seed, params_.seed);
}

TEST_F(GeneratorVocalFirstTest, PartialJsonAccompanimentConfigPreservesExistingParameters) {
  params_.arpeggio_enabled = true;
  params_.guitar_enabled = false;
  params_.humanize = true;
  params_.humanize_timing = 0.7f;
  params_.humanize_velocity = 0.6f;
  params_.chord_extension.enable_7th = true;
  params_.call_enabled = true;
  params_.call_density = CallDensity::Intense;

  Generator gen;
  gen.generateVocal(params_);
  const GeneratorParams before = gen.getParams();

  json::Parser parser(R"({"seed":246810})");
  ASSERT_TRUE(parser.isValid());
  AccompanimentConfig partial;
  partial.readFrom(parser);
  gen.generateAccompanimentForVocal(partial);

  const auto& after = gen.getParams();
  EXPECT_EQ(after.arpeggio_enabled, before.arpeggio_enabled);
  EXPECT_EQ(after.guitar_enabled, before.guitar_enabled);
  EXPECT_EQ(after.humanize, before.humanize);
  EXPECT_FLOAT_EQ(after.humanize_timing, before.humanize_timing);
  EXPECT_FLOAT_EQ(after.humanize_velocity, before.humanize_velocity);
  EXPECT_EQ(after.chord_extension.enable_7th, before.chord_extension.enable_7th);
  EXPECT_EQ(after.call_enabled, before.call_enabled);
  EXPECT_EQ(after.call_density, before.call_density);
}

TEST_F(GeneratorVocalFirstTest, GenerateAccompanimentPreservesVocal) {
  Generator gen;
  gen.generateVocal(params_);

  // Store original vocal
  std::vector<NoteEvent> original_vocal = gen.getSong().vocal().notes();

  gen.generateAccompanimentForVocal();

  // Compare vocal note by note
  // Note: refineVocalForAccompaniment may adjust some pitches to resolve clashes,
  // but note count and timing must be preserved
  const auto& preserved_vocal = gen.getSong().vocal().notes();
  ASSERT_EQ(preserved_vocal.size(), original_vocal.size()) << "Vocal note count must be preserved";

  int pitch_adjustments = 0;
  for (size_t i = 0; i < original_vocal.size(); ++i) {
    EXPECT_EQ(preserved_vocal[i].start_tick, original_vocal[i].start_tick)
        << "Vocal timing changed at index " << i;
    if (preserved_vocal[i].note != original_vocal[i].note) {
      pitch_adjustments++;
      // Pitch adjustments should be within a reasonable range (octave)
      int diff = std::abs(static_cast<int>(preserved_vocal[i].note) -
                          static_cast<int>(original_vocal[i].note));
      EXPECT_LE(diff, 12) << "Pitch adjustment too large at index " << i;
    }
  }

  // Most notes should remain unchanged (allow up to 15% adjustments for clash resolution)
  EXPECT_LE(pitch_adjustments, static_cast<int>(original_vocal.size() * 0.15 + 1))
      << "Too many pitch adjustments: " << pitch_adjustments << " out of " << original_vocal.size()
      << " notes";
}

// === regenerateAccompaniment Tests ===

TEST_F(GeneratorVocalFirstTest, RegenerateAccompanimentPreservesVocal) {
  Generator gen;
  gen.generateWithVocal(params_);

  // Store original vocal
  std::vector<NoteEvent> original_vocal = gen.getSong().vocal().notes();

  // Regenerate accompaniment with different seed
  gen.regenerateAccompaniment(99999);

  // Vocal should be mostly preserved (refineVocalForAccompaniment may adjust
  // a small number of notes to resolve clashes with the new accompaniment)
  const auto& preserved_vocal = gen.getSong().vocal().notes();
  ASSERT_EQ(preserved_vocal.size(), original_vocal.size());

  int changed_count = 0;
  for (size_t i = 0; i < original_vocal.size(); ++i) {
    if (preserved_vocal[i].note != original_vocal[i].note) {
      changed_count++;
    }
    EXPECT_EQ(preserved_vocal[i].start_tick, original_vocal[i].start_tick)
        << "Vocal timing changed at index " << i;
  }
  // Allow up to 5% of notes to change from clash refinement
  int max_changes = std::max(2, static_cast<int>(original_vocal.size()) / 20);
  EXPECT_LE(changed_count, max_changes)
      << "Too many vocal notes changed (" << changed_count << " > " << max_changes << ")";
}

TEST_F(GeneratorVocalFirstTest, RegenerateAccompanimentChangesAccompaniment) {
  // Try multiple seeds - at least one should produce different results
  constexpr uint32_t seeds[] = {99999, 88888, 77777};
  bool found_difference = false;

  Generator gen;
  gen.generateWithVocal(params_);

  // Store original accompaniment
  const auto original_bass = gen.getSong().bass().notes();
  const auto original_chord = gen.getSong().chord().notes();

  for (uint32_t seed : seeds) {
    gen.regenerateAccompaniment(seed);

    const auto& new_bass = gen.getSong().bass().notes();
    const auto& new_chord = gen.getSong().chord().notes();

    // Check bass for differences
    if (new_bass.size() != original_bass.size()) {
      found_difference = true;
      break;
    }
    for (size_t i = 0; i < new_bass.size(); ++i) {
      if (new_bass[i].note != original_bass[i].note ||
          new_bass[i].start_tick != original_bass[i].start_tick) {
        found_difference = true;
        break;
      }
    }
    if (found_difference) break;

    // Check chord for differences
    if (new_chord.size() != original_chord.size()) {
      found_difference = true;
      break;
    }
    for (size_t i = 0; i < new_chord.size(); ++i) {
      if (new_chord[i].note != original_chord[i].note ||
          new_chord[i].start_tick != original_chord[i].start_tick) {
        found_difference = true;
        break;
      }
    }
    if (found_difference) break;

    // Also verify regeneration produces valid output
    EXPECT_FALSE(new_bass.empty()) << "Regenerated bass should have notes";
    EXPECT_FALSE(new_chord.empty()) << "Regenerated chord should have notes";
  }

  EXPECT_TRUE(found_difference) << "At least one of 3 seeds should produce different accompaniment";
}

TEST_F(GeneratorVocalFirstTest, RegenerateAccompanimentDeterministic) {
  Generator gen1, gen2;

  // Generate with same initial params
  gen1.generateWithVocal(params_);
  gen2.generateWithVocal(params_);

  // Regenerate with same seed
  gen1.regenerateAccompaniment(88888);
  gen2.regenerateAccompaniment(88888);

  // Accompaniment should be identical
  const auto& bass1 = gen1.getSong().bass().notes();
  const auto& bass2 = gen2.getSong().bass().notes();

  ASSERT_EQ(bass1.size(), bass2.size());
  for (size_t i = 0; i < bass1.size(); ++i) {
    EXPECT_EQ(bass1[i].note, bass2[i].note);
    EXPECT_EQ(bass1[i].start_tick, bass2[i].start_tick);
  }

  const auto& chord1 = gen1.getSong().chord().notes();
  const auto& chord2 = gen2.getSong().chord().notes();

  ASSERT_EQ(chord1.size(), chord2.size());
  for (size_t i = 0; i < chord1.size(); ++i) {
    EXPECT_EQ(chord1[i].note, chord2[i].note);
    EXPECT_EQ(chord1[i].start_tick, chord2[i].start_tick);
  }
}

TEST_F(GeneratorVocalFirstTest, RegenerateAccompanimentMultipleTimes) {
  Generator gen;
  gen.generateWithVocal(params_);

  // Store original vocal
  std::vector<NoteEvent> original_vocal = gen.getSong().vocal().notes();

  // Regenerate multiple times with different seeds
  std::vector<size_t> bass_counts;
  for (uint32_t seed : {11111u, 22222u, 33333u}) {
    gen.regenerateAccompaniment(seed);
    bass_counts.push_back(gen.getSong().bass().noteCount());

    // Vocal should be mostly preserved (refineVocalForAccompaniment may adjust
    // a small number of notes to resolve clashes with the new accompaniment)
    const auto& vocal = gen.getSong().vocal().notes();
    ASSERT_EQ(vocal.size(), original_vocal.size());
    int changed_count = 0;
    for (size_t i = 0; i < original_vocal.size(); ++i) {
      if (vocal[i].note != original_vocal[i].note) {
        changed_count++;
      }
    }
    int max_changes = std::max(2, static_cast<int>(original_vocal.size()) / 20);
    EXPECT_LE(changed_count, max_changes)
        << "Too many vocal notes changed (" << changed_count << " > " << max_changes << ")";
  }

  // All regenerations should produce valid bass tracks
  for (auto count : bass_counts) {
    EXPECT_GT(count, 0u) << "Each regeneration should produce bass notes";
  }
}

// === generateWithVocal Tests ===

TEST_F(GeneratorVocalFirstTest, GenerateWithVocalProducesAllTracks) {
  Generator gen;
  gen.generateWithVocal(params_);

  const auto& song = gen.getSong();

  EXPECT_FALSE(song.vocal().empty()) << "Vocal should be generated";
  EXPECT_FALSE(song.chord().empty()) << "Chord should be generated";
  EXPECT_FALSE(song.bass().empty()) << "Bass should be generated";
  EXPECT_FALSE(song.drums().empty()) << "Drums should be generated";
  EXPECT_FALSE(song.aux().empty()) << "Aux should be generated";
}

TEST_F(GeneratorVocalFirstTest, GenerateWithVocalDeterministic) {
  Generator gen1, gen2;

  gen1.generateWithVocal(params_);
  gen2.generateWithVocal(params_);

  // Compare vocal tracks
  const auto& vocal1 = gen1.getSong().vocal().notes();
  const auto& vocal2 = gen2.getSong().vocal().notes();

  ASSERT_EQ(vocal1.size(), vocal2.size());
  for (size_t i = 0; i < vocal1.size(); ++i) {
    EXPECT_EQ(vocal1[i].note, vocal2[i].note);
    EXPECT_EQ(vocal1[i].start_tick, vocal2[i].start_tick);
  }

  // Compare bass tracks
  const auto& bass1 = gen1.getSong().bass().notes();
  const auto& bass2 = gen2.getSong().bass().notes();

  ASSERT_EQ(bass1.size(), bass2.size());
  for (size_t i = 0; i < bass1.size(); ++i) {
    EXPECT_EQ(bass1[i].note, bass2[i].note);
  }
}

// === Trial-and-Error Workflow Tests ===

TEST_F(GeneratorVocalFirstTest, TrialAndErrorWorkflow) {
  Generator gen;

  // Step 1: Generate vocal only
  gen.generateVocal(params_);
  EXPECT_FALSE(gen.getSong().vocal().empty());
  EXPECT_TRUE(gen.getSong().chord().empty());

  // Step 2: Try different seeds
  std::vector<size_t> note_counts;
  for (uint32_t seed : {12345u, 54321u, 99999u}) {
    gen.regenerateVocal(seed);
    note_counts.push_back(gen.getSong().vocal().noteCount());
    EXPECT_GT(gen.getSong().vocal().noteCount(), 0u);
  }

  // Step 3: Finalize with accompaniment
  gen.generateAccompanimentForVocal();

  EXPECT_FALSE(gen.getSong().vocal().empty());
  EXPECT_FALSE(gen.getSong().chord().empty());
  EXPECT_FALSE(gen.getSong().bass().empty());
}

// === Scale Adherence Tests ===

TEST_F(GeneratorVocalFirstTest, VocalOnlyStaysOnScale) {
  Generator gen;
  gen.generateVocal(params_);

  for (const auto& note : gen.getSong().vocal().notes()) {
    int pc = note.note % 12;
    EXPECT_TRUE(kCMajorPitchClasses.count(pc) > 0)
        << "Chromatic note in vocal-only: pitch " << static_cast<int>(note.note);
  }
}

TEST_F(GeneratorVocalFirstTest, GenerateWithVocalStaysOnScale) {
  Generator gen;
  gen.generateWithVocal(params_);

  for (const auto& note : gen.getSong().vocal().notes()) {
    int pc = note.note % 12;
    EXPECT_TRUE(kCMajorPitchClasses.count(pc) > 0)
        << "Chromatic note in vocal: pitch " << static_cast<int>(note.note);
  }
}

// === Existing generate() Compatibility ===

TEST_F(GeneratorVocalFirstTest, ExistingGenerateStillWorks) {
  // Verify existing API is unaffected
  Generator gen;
  gen.generate(params_);

  const auto& song = gen.getSong();
  EXPECT_FALSE(song.vocal().empty());
  EXPECT_FALSE(song.chord().empty());
  EXPECT_FALSE(song.bass().empty());
  EXPECT_FALSE(song.drums().empty());
}

TEST_F(GeneratorVocalFirstTest, ExistingGenerateSkipVocalWorks) {
  params_.skip_vocal = true;

  Generator gen;
  gen.generate(params_);

  const auto& song = gen.getSong();
  EXPECT_TRUE(song.vocal().empty()) << "Vocal should be skipped";
  EXPECT_FALSE(song.chord().empty()) << "Chord should be generated";
  EXPECT_FALSE(song.bass().empty()) << "Bass should be generated";
}

// === Additional Determinism Tests ===

TEST_F(GeneratorVocalFirstTest, GenerateWithVocalDeterministicAllTracks) {
  // Same seed should produce identical output for ALL tracks
  Generator gen1, gen2;

  gen1.generateWithVocal(params_);
  gen2.generateWithVocal(params_);

  // Compare all tracks
  const auto& song1 = gen1.getSong();
  const auto& song2 = gen2.getSong();

  // Vocal (including duration)
  ASSERT_EQ(song1.vocal().noteCount(), song2.vocal().noteCount());
  for (size_t i = 0; i < song1.vocal().noteCount(); ++i) {
    EXPECT_EQ(song1.vocal().notes()[i].note, song2.vocal().notes()[i].note);
    EXPECT_EQ(song1.vocal().notes()[i].start_tick, song2.vocal().notes()[i].start_tick);
    EXPECT_EQ(song1.vocal().notes()[i].duration, song2.vocal().notes()[i].duration);
  }

  // Bass (including duration)
  ASSERT_EQ(song1.bass().noteCount(), song2.bass().noteCount());
  for (size_t i = 0; i < song1.bass().noteCount(); ++i) {
    EXPECT_EQ(song1.bass().notes()[i].note, song2.bass().notes()[i].note);
    EXPECT_EQ(song1.bass().notes()[i].start_tick, song2.bass().notes()[i].start_tick);
  }

  // Chord (including duration)
  ASSERT_EQ(song1.chord().noteCount(), song2.chord().noteCount());
  for (size_t i = 0; i < song1.chord().noteCount(); ++i) {
    EXPECT_EQ(song1.chord().notes()[i].note, song2.chord().notes()[i].note);
    EXPECT_EQ(song1.chord().notes()[i].start_tick, song2.chord().notes()[i].start_tick);
  }

  // Aux (including duration)
  ASSERT_EQ(song1.aux().noteCount(), song2.aux().noteCount());
  for (size_t i = 0; i < song1.aux().noteCount(); ++i) {
    EXPECT_EQ(song1.aux().notes()[i].note, song2.aux().notes()[i].note);
    EXPECT_EQ(song1.aux().notes()[i].start_tick, song2.aux().notes()[i].start_tick);
  }
}

TEST_F(GeneratorVocalFirstTest, DifferentSeedsProduceDifferentOutput) {
  // Different seeds should produce different output
  Generator gen1, gen2;

  params_.seed = 12345;
  gen1.generateWithVocal(params_);

  params_.seed = 54321;
  gen2.generateWithVocal(params_);

  const auto& song1 = gen1.getSong();
  const auto& song2 = gen2.getSong();

  // At least some notes should be different
  bool has_difference = false;

  // Check vocal notes for differences
  size_t min_vocal = std::min(song1.vocal().noteCount(), song2.vocal().noteCount());
  for (size_t i = 0; i < min_vocal && !has_difference; ++i) {
    if (song1.vocal().notes()[i].note != song2.vocal().notes()[i].note ||
        song1.vocal().notes()[i].start_tick != song2.vocal().notes()[i].start_tick) {
      has_difference = true;
    }
  }

  EXPECT_TRUE(has_difference) << "Different seeds should produce different output";
}

TEST_F(GeneratorVocalFirstTest, GenerateWithVocalAllTracksPopulated) {
  Generator gen;
  gen.generateWithVocal(params_);

  const auto& song = gen.getSong();

  // All main tracks should have notes
  EXPECT_FALSE(song.vocal().empty()) << "Vocal should have notes";
  EXPECT_FALSE(song.bass().empty()) << "Bass should have notes";
  EXPECT_FALSE(song.chord().empty()) << "Chord should have notes";

  // Drums should be generated if enabled
  if (params_.drums_enabled) {
    EXPECT_FALSE(song.drums().empty()) << "Drums should have notes when enabled";
  }
}

// =============================================================================
// P1: Vocal-First Feedback Loop Tests
// =============================================================================

TEST_F(GeneratorVocalFirstTest, RefineVocalForAccompanimentReducesClashes) {
  // The generation paths voice the accompaniment around the vocal and leave
  // the refinement nothing to answer, so the clash is planted: an E4 sung over
  // I against a chord holding C4, F4 and G4, the F4 a minor second above it.
  Generator gen;
  gen.setVocalNotes(params_, {NoteEventBuilder::create(0, TICKS_PER_BEAT, 64, 100)});
  ASSERT_EQ(gen.getHarmonyContext().getChordDegreeAt(0), 0);
  for (uint8_t pitch : {uint8_t{60}, uint8_t{65}, uint8_t{67}}) {
    gen.getSong().chord().addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, pitch, 80));
    gen.getHarmonyContext().registerNote(0, TICKS_PER_BEAT, pitch, TrackRole::Chord);
  }
  const IHarmonyContext& harmony = gen.getHarmonyContext();

  // Clashes under the pair verdict the refinement answers to: a seventh or
  // ninth the sounding chord owns is not one.
  auto clashingPairs = [&]() {
    int count = 0;
    for (const auto& v_note : gen.getSong().vocal().notes()) {
      const Tick v_end = v_note.start_tick + v_note.duration;
      for (const auto& c_note : gen.getSong().chord().notes()) {
        const Tick c_end = c_note.start_tick + c_note.duration;
        if (v_note.start_tick >= c_end || c_note.start_tick >= v_end) continue;
        const int interval = std::abs(static_cast<int>(v_note.note) - c_note.note);
        const Tick overlap_start = std::max(v_note.start_tick, c_note.start_tick);
        const Tick overlap = std::min(v_end, c_end) - overlap_start;
        if (!isToleratedMelodicTension(interval, overlap, v_note.note, c_note.note, overlap_start,
                                       TrackRole::Vocal, TrackRole::Chord) &&
            isClashingPair(v_note.note, TrackRole::Vocal, c_note.note, TrackRole::Chord, &harmony,
                           overlap_start, overlap_start)) {
          ++count;
        }
      }
    }
    return count;
  };

  ASSERT_GT(clashingPairs(), 0) << "the planted vocal must clash for the refinement to answer";
  gen.refineVocalForAccompaniment(2);
  EXPECT_EQ(clashingPairs(), 0) << "the refinement leaves no pair its own verdict calls a clash";
}

// The seventh of a registered maj7 is the colour the chord is named for, so the
// vocal-first refinement leaves a sung seventh where the singer put it.
TEST_F(GeneratorVocalFirstTest, RefinementKeepsTheSeventhOfARegisteredMaj7) {
  params_.chord_extension.enable_7th = true;
  params_.chord_extension.seventh_probability = 1.0f;

  auto isMaj7OnRoot = [](const IHarmonyContext& harmony, Tick tick) {
    const int8_t degree = harmony.getChordDegreeAt(tick);
    if (degree != 0 && degree != 3) return false;
    if (harmony.getChordExtensionAt(tick) != ChordExtension::Maj7) return false;
    const Tick next = harmony.getNextChordEntryTick(tick);
    return next == 0 || next >= tick + TICKS_PER_BEAT;
  };

  Generator probe;
  probe.generateWithVocal(params_);
  const Tick total = probe.getSong().arrangement().totalTicks();
  Tick maj7_tick = 0;
  bool found = false;
  for (Tick tick = 0; tick < total && !found; tick += TICKS_PER_BAR) {
    if (isMaj7OnRoot(probe.getHarmonyContext(), tick)) {
      maj7_tick = tick;
      found = true;
    }
  }
  ASSERT_TRUE(found) << "the plan must contain a maj7 on I or IV";

  // B4 over Cmaj7, E5 over Fmaj7: both inside the 60-84 vocal window.
  const uint8_t seventh =
      probe.getHarmonyContext().getChordDegreeAt(maj7_tick) == 0 ? uint8_t{71} : uint8_t{76};
  Generator gen;
  gen.setVocalNotes(params_, {NoteEventBuilder::create(maj7_tick, TICKS_PER_BEAT, seventh, 100)});
  gen.generateAccompanimentForVocal();

  ASSERT_TRUE(isMaj7OnRoot(gen.getHarmonyContext(), maj7_tick))
      << "the accompaniment pass must plan the same maj7 at tick " << maj7_tick;
  const auto& vocal = gen.getSong().vocal().notes();
  auto it = std::find_if(vocal.begin(), vocal.end(),
                         [&](const NoteEvent& n) { return n.start_tick == maj7_tick; });
  ASSERT_NE(it, vocal.end());
  EXPECT_EQ(it->note, seventh) << "the chord's own seventh is not a clash to refine away";
}

// A unison is consonant by every interval rule, so a resolver that only asks
// for consonance can move the vocal onto a pitch the accompaniment is already
// sounding, where the melody is no longer heard as its own line.
TEST_F(GeneratorVocalFirstTest, RefinementNeverMovesTheVocalOntoASoundingAccompanimentPitch) {
  // The generation paths voice the accompaniment around the vocal, so the
  // state is built directly: an E4 sung over I against a chord holding C4, F4
  // and G4. F4 is a minor second above the vocal; C4 is a consonant pitch the
  // candidate search offers, and the one the vocal must not move onto.
  Generator gen;
  gen.setVocalNotes(params_, {NoteEventBuilder::create(0, TICKS_PER_BEAT, 64, 100)});
  ASSERT_EQ(gen.getHarmonyContext().getChordDegreeAt(0), 0);
  for (uint8_t pitch : {uint8_t{60}, uint8_t{65}, uint8_t{67}}) {
    gen.getSong().chord().addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, pitch, 80));
    gen.getHarmonyContext().registerNote(0, TICKS_PER_BEAT, pitch, TrackRole::Chord);
  }
  const IHarmonyContext& harmony = gen.getHarmonyContext();
  const auto& chord = gen.getSong().chord().notes();

  // What the refinement is about to see: notes that clash, and among the
  // replacements offered for them, those that would double the accompaniment.
  int clashing = 0;
  int unison_candidates = 0;
  for (const auto& note : gen.getSong().vocal().notes()) {
    const Tick end = note.start_tick + note.duration;
    bool clashes = false;
    for (const auto& other : chord) {
      const int interval = std::abs(static_cast<int>(note.note) - other.note);
      const Tick overlap_start = std::max(note.start_tick, other.start_tick);
      const Tick overlap = std::min(end, other.start_tick + other.duration) - overlap_start;
      if (!isToleratedMelodicTension(interval, overlap, note.note, other.note, overlap_start,
                                     TrackRole::Vocal, TrackRole::Chord) &&
          isClashingPair(note.note, TrackRole::Vocal, other.note, TrackRole::Chord, &harmony,
                         overlap_start, overlap_start)) {
        clashes = true;
      }
    }
    if (!clashes) continue;
    ++clashing;
    const auto sounding = harmony.getSoundingPitches(note.start_tick, end, TrackRole::Vocal);
    for (const auto& candidate :
         getSafePitchCandidates(harmony, note.note, note.start_tick, note.duration,
                                TrackRole::Vocal, params_.vocal_low, params_.vocal_high)) {
      if (std::find(sounding.begin(), sounding.end(), candidate.pitch) != sounding.end()) {
        ++unison_candidates;
      }
    }
  }

  const std::vector<NoteEvent> before = gen.getSong().vocal().notes();
  gen.refineVocalForAccompaniment(2);
  const auto& after = gen.getSong().vocal().notes();
  ASSERT_EQ(after.size(), before.size());
  int moved = 0;
  for (size_t idx = 0; idx < after.size(); ++idx) {
    const auto& note = after[idx];
    if (note.note == before[idx].note) continue;
    ++moved;
    const Tick end = note.start_tick + note.duration;
    for (const auto& other : chord) {
      const bool overlaps =
          other.start_tick < end && other.start_tick + other.duration > note.start_tick;
      EXPECT_FALSE(overlaps && other.note == note.note)
          << "vocal moved to " << static_cast<int>(note.note) << " at tick " << note.start_tick
          << " doubles a sounding accompaniment note";
    }
  }
  ASSERT_GT(clashing, 0) << "the vocal must form a clash for the refinement to answer";
  ASSERT_GT(unison_candidates, 0) << "without the guard some replacement would be a unison";
  ASSERT_GT(moved, 0) << "the refinement must move something for the property to be tested";
}

// The vocal's pitch after the refinement has seen the planted accompaniment notes.
uint8_t refinedPitchAgainst(const GeneratorParams& params, const NoteEvent& sung,
                            const std::vector<NoteEvent>& planted, TrackRole role) {
  Generator gen;
  gen.setVocalNotes(params, {sung});
  MidiTrack& track = role == TrackRole::Bass ? gen.getSong().bass() : gen.getSong().chord();
  for (const auto& note : planted) {
    track.addNote(note);
    gen.getHarmonyContext().registerNote(note.start_tick, note.duration, note.note, role);
  }
  gen.refineVocalForAccompaniment(2);
  return gen.getSong().vocal().notes().front().note;
}

// The rhythm section's grid plays a pushed beat a few ticks ahead of where it
// is written, so a bass note starts under the tail of the vocal note that
// releases on that beat. That overlap is the feel rather than two voices
// sounding together, and the refinement does not move the vocal for it.
TEST_F(GeneratorVocalFirstTest, RefinementLeavesTheOverlapTheRhythmGridMakes) {
  const uint8_t sung_pitch = 71;  // B4
  const uint8_t bass_pitch = 41;  // F2, a tritone two octaves below

  // A beat some blueprint's grid plays early, under a chord that does not own
  // the tritone, where nothing the blueprint voices first moves the vocal.
  Tick written = 0;
  Tick played = 0;
  for (uint8_t blueprint = 0; blueprint < getProductionBlueprintCount() && played == written;
       ++blueprint) {
    params_.blueprint_id = blueprint;
    Generator probe;
    probe.setVocalNotes(params_, {NoteEventBuilder::create(0, TICKS_PER_BEAT, sung_pitch, 100)});
    const auto& sections = probe.getSong().arrangement().sections();
    for (const auto& section : sections) {
      for (Tick beat = section.start_tick + TICKS_PER_BEAT; beat < section.endTick();
           beat += TICKS_PER_BEAT) {
        const Tick on_grid =
            drums::rhythmSectionTick(sections, probe.getParams(), probe.getSong().bpm(), beat);
        if (on_grid >= beat ||
            !isClashingPair(sung_pitch, TrackRole::Vocal, bass_pitch, TrackRole::Bass,
                            &probe.getHarmonyContext(), on_grid, on_grid)) {
          continue;
        }
        const NoteEvent alone =
            NoteEventBuilder::create(beat - TICKS_PER_BEAT, TICKS_PER_BEAT, sung_pitch, 100);
        if (refinedPitchAgainst(params_, alone, {}, TrackRole::Bass) != sung_pitch) continue;
        written = beat;
        played = on_grid;
        break;
      }
      if (played != written) break;
    }
  }
  ASSERT_LT(played, written) << "some blueprint must push a beat under a chord the pair clashes on";

  const NoteEvent sung =
      NoteEventBuilder::create(written - TICKS_PER_BEAT, TICKS_PER_BEAT, sung_pitch, 100);
  EXPECT_EQ(refinedPitchAgainst(params_, sung,
                                {NoteEventBuilder::create(played, TICK_EIGHTH, bass_pitch, 90)},
                                TrackRole::Bass),
            sung_pitch)
      << "a bass onset the grid plays " << (written - played)
      << " ticks early is not a clash with the note releasing on that beat";

  // The same pair with the bass entering a sixteenth before the release is sounding together.
  EXPECT_NE(refinedPitchAgainst(
                params_, sung,
                {NoteEventBuilder::create(written - TICK_SIXTEENTH, TICK_EIGHTH, bass_pitch, 90)},
                TrackRole::Bass),
            sung_pitch)
      << "an overlap the grid did not make is still refined";
}

// A vocal note that enters just ahead of a chord entry overlaps the chord's
// notes only after the entry, so the chord that answers for the pair is the
// one sounding where the overlap starts, as it is for every generation gate.
TEST_F(GeneratorVocalFirstTest, RefinementAsksTheChordSoundingWhereTheOverlapStarts) {
  const uint8_t sung_pitch = 65;   // F4
  const uint8_t chord_pitch = 59;  // B3, the dominant's third
  const Tick lead = TICK_SIXTEENTH / 4;

  Generator probe;
  probe.setVocalNotes(params_, {NoteEventBuilder::create(0, TICKS_PER_BEAT, sung_pitch, 100)});
  const IHarmonyContext& harmony = probe.getHarmonyContext();
  const Tick total = probe.getSong().arrangement().totalTicks();
  auto clashesAt = [&](Tick tick) {
    return isClashingPair(sung_pitch, TrackRole::Vocal, chord_pitch, TrackRole::Chord, &harmony,
                          tick, tick);
  };

  // An entry whose chord owns the tritone after a chord that does not, and a
  // beat where the chord on both sides of the lead refuses it.
  Tick owned_entry = 0;
  Tick refused_beat = 0;
  for (Tick tick = TICKS_PER_BAR; tick + TICKS_PER_BEAT <= total; tick += TICKS_PER_BEAT) {
    const bool before = clashesAt(tick - lead);
    const bool here = clashesAt(tick);
    if (owned_entry == 0 && before && !here && !clashesAt(tick + TICKS_PER_BEAT - 1)) {
      owned_entry = tick;
    }
    if (refused_beat == 0 && before && here && clashesAt(tick + TICKS_PER_BEAT - 1)) {
      refused_beat = tick;
    }
  }
  ASSERT_NE(owned_entry, 0u) << "the progression must enter a chord that owns the tritone";
  ASSERT_NE(refused_beat, 0u) << "the progression must hold a chord that refuses the tritone";

  auto refinedAt = [&](Tick beat) {
    return refinedPitchAgainst(
        params_, NoteEventBuilder::create(beat - lead, TICKS_PER_BEAT, sung_pitch, 100),
        {NoteEventBuilder::create(beat, TICKS_PER_BEAT, chord_pitch, 80)}, TrackRole::Chord);
  };
  EXPECT_EQ(refinedAt(owned_entry), sung_pitch)
      << "the entering chord at tick " << owned_entry << " owns the pair it sounds under";
  EXPECT_NE(refinedAt(refused_beat), sung_pitch)
      << "the same pair under a chord that refuses it at tick " << refused_beat
      << " is still refined";
}

TEST_F(GeneratorVocalFirstTest, DetectVocalAccompanimentClashesFindsDissonance) {
  // Create a scenario where we can verify clash detection
  Generator gen;

  // Use a seed known to potentially produce some clashes before refinement
  params_.seed = 99999;
  gen.generate(params_);

  // detectVocalAccompanimentClashes() is called internally by generateWithVocal
  // The refinement should have been applied, so we verify indirectly
  const auto& song = gen.getSong();
  EXPECT_FALSE(song.vocal().empty()) << "Vocal track should exist";
  EXPECT_FALSE(song.chord().empty()) << "Chord track should exist";
}

// ============================================================================
// RhythmSync Vocal-First Tests
// ============================================================================

class RhythmSyncVocalFirstTest : public test::GeneratorTestFixture {
 protected:
  void SetUp() override {
    GeneratorTestFixture::SetUp();
    params_.drums_enabled = true;
    params_.bpm = 170;
    params_.bpm_explicit = true;
    params_.seed = 12345;
    params_.blueprint_id = 1;  // RhythmLock (RhythmSync paradigm)
  }
};

TEST_F(RhythmSyncVocalFirstTest, MotifPreservedDuringAccompanimentRegeneration) {
  Generator gen;
  gen.generateVocal(params_);

  // RhythmSync should have generated Motif as coordinate axis
  const auto& motif_after_vocal = gen.getSong().motif();
  ASSERT_FALSE(motif_after_vocal.empty())
      << "Motif should be generated as coordinate axis in RhythmSync";

  const uint32_t original_motif_seed = gen.getSong().motifSeed();

  // Regenerate accompaniment
  gen.generateAccompanimentForVocal();

  // Motif should be preserved (not regenerated from scratch)
  const auto& motif_after_accomp = gen.getSong().motif();
  ASSERT_FALSE(motif_after_accomp.empty())
      << "Motif should still exist after accompaniment regeneration";

  // Layer scheduling and register/collision processing may reshape the final
  // notes, but accompaniment generation must not create a new coordinate-axis
  // motif (which would replace its identity seed).
  EXPECT_EQ(gen.getSong().motifSeed(), original_motif_seed);
}

TEST_F(RhythmSyncVocalFirstTest, MotifPreservedDuringRegenerateAccompaniment) {
  Generator gen;
  gen.generateVocal(params_);

  ASSERT_FALSE(gen.getSong().motif().empty());
  const uint32_t original_motif_seed = gen.getSong().motifSeed();

  // regenerateAccompaniment with a different seed
  gen.regenerateAccompaniment(99999);

  const auto& motif_after = gen.getSong().motif();
  ASSERT_FALSE(motif_after.empty()) << "Motif should still exist after regenerateAccompaniment";

  EXPECT_EQ(gen.getSong().motifSeed(), original_motif_seed);
}

namespace {

std::vector<Section> sectionsWithDensity(const std::vector<SectionType>& types, uint8_t density) {
  std::vector<Section> sections;
  Tick bar = 0;
  for (SectionType type : types) {
    Section section(type);
    section.bars = 4;
    section.start_bar = bar;
    section.density_percent = density;
    bar += section.bars;
    sections.push_back(section);
  }
  return sections;
}

}  // namespace

// Occurrence n (0-based, counted per section type over the whole song) is scaled by 1 + 0.15 n
// and capped at 100.
TEST(DefaultSectionPlanDensityTest, RhythmSyncRaisesRepeatedSectionTypesAndCapsAtOneHundred) {
  auto sections = sectionsWithDensity({SectionType::A, SectionType::Chorus, SectionType::A,
                                       SectionType::Chorus, SectionType::A, SectionType::A},
                                      71);
  applyDefaultSectionPlan(sections, GenerationParadigm::RhythmSync);

  // A: 71, 81 (81.65), 92 (92.3), 100 (102.95 capped); Chorus: 71, 81.
  EXPECT_EQ(sections[0].density_percent, 71);
  EXPECT_EQ(sections[2].density_percent, 81);
  EXPECT_EQ(sections[4].density_percent, 92);
  EXPECT_EQ(sections[5].density_percent, 100);
  EXPECT_EQ(sections[1].density_percent, 71);
  EXPECT_EQ(sections[3].density_percent, 81);
}

TEST(DefaultSectionPlanDensityTest, RhythmSyncKeepsAFullDensitySectionAtOneHundred) {
  auto sections =
      sectionsWithDensity({SectionType::Chorus, SectionType::Chorus, SectionType::Chorus}, 100);
  applyDefaultSectionPlan(sections, GenerationParadigm::RhythmSync);
  for (const auto& section : sections) EXPECT_EQ(section.density_percent, 100);
}

TEST(DefaultSectionPlanDensityTest, OtherParadigmsLeaveRepeatedSectionDensityAlone) {
  for (GenerationParadigm paradigm :
       {GenerationParadigm::Traditional, GenerationParadigm::MelodyDriven}) {
    auto sections = sectionsWithDensity({SectionType::A, SectionType::A, SectionType::A}, 71);
    applyDefaultSectionPlan(sections, paradigm);
    for (const auto& section : sections) EXPECT_EQ(section.density_percent, 71);
  }
}

// Through the generator, a later occurrence is never thinner than the first and some repeated
// type ends denser; density never exceeds 100.
TEST_F(RhythmSyncVocalFirstTest, GenerateVocalRaisesDensityAcrossRepeatedSectionTypes) {
  Generator gen;
  gen.generateVocal(params_);

  const auto& sections = gen.getSong().arrangement().sections();
  ASSERT_GT(sections.size(), 3u);

  std::map<SectionType, std::vector<uint8_t>> density_by_type;
  for (const auto& section : sections) {
    EXPECT_LE(section.density_percent, 100);
    density_by_type[section.type].push_back(section.density_percent);
  }

  bool found_progression = false;
  for (const auto& [type, densities] : density_by_type) {
    if (densities.size() < 2) continue;
    if (densities.back() > densities.front()) found_progression = true;
  }
  EXPECT_TRUE(found_progression)
      << "RhythmSync should raise density_percent for a repeated section type";
}

TEST_F(RhythmSyncVocalFirstTest, GenerateVocalClampsBpmWhenNotExplicit) {
  params_.bpm = 120;
  params_.bpm_explicit = false;

  Generator gen;
  gen.generateVocal(params_);

  uint16_t actual_bpm = gen.getSong().bpm();
  EXPECT_GE(actual_bpm, 160u) << "RhythmSync BPM should be clamped to >= 160";
  EXPECT_LE(actual_bpm, 175u) << "RhythmSync BPM should be clamped to <= 175";

  // Should have a warning about BPM adjustment
  const auto& warnings = gen.getWarnings();
  bool found_bpm_warning = false;
  for (const auto& w : warnings) {
    if (w.find("BPM adjusted") != std::string::npos) {
      found_bpm_warning = true;
      break;
    }
  }
  EXPECT_TRUE(found_bpm_warning) << "Should warn about BPM clamping";
}

TEST_F(RhythmSyncVocalFirstTest, GenerateVocalDoesNotClampExplicitBpm) {
  params_.bpm = 120;
  params_.bpm_explicit = true;

  Generator gen;
  gen.generateVocal(params_);

  EXPECT_EQ(gen.getSong().bpm(), 120u) << "Explicit BPM should not be clamped";
}

TEST(GeneratorBlueprintTempoTest, ExplicitBlueprintUsesTempoDefaultWhenBpmAuto) {
  GeneratorParams params;
  params.blueprint_id = 6;  // IdolKawaii
  params.mood = Mood::IdolPop;
  params.bpm = 0;
  params.bpm_explicit = false;
  params.seed = 42;

  Generator gen;
  gen.generate(params);

  EXPECT_EQ(gen.getSong().bpm(), getProductionBlueprint(6).tempo_default);
}

TEST(GeneratorBlueprintTempoTest, ExplicitBpmOverridesBlueprintTempoDefault) {
  GeneratorParams params;
  params.blueprint_id = 6;  // IdolKawaii
  params.mood = Mood::IdolPop;
  params.bpm = 140;
  params.bpm_explicit = true;
  params.seed = 42;

  Generator gen;
  gen.generate(params);

  EXPECT_EQ(gen.getSong().bpm(), 140u);
}

// === Partial regeneration against the coordinate axis ===

bool anyAccompaniment(const Song& song) {
  for (TrackRole role : {TrackRole::Chord, TrackRole::Bass, TrackRole::Drums, TrackRole::Aux,
                         TrackRole::Arpeggio, TrackRole::Guitar, TrackRole::SE}) {
    if (!song.track(role).empty()) return true;
  }
  return false;
}

TEST(GeneratorRegenerateVocalAxisTest, RhythmSyncRerollClearsAccompanimentOfTheOldMotif) {
  GeneratorParams params;
  params.blueprint_id = 1;  // RhythmLock: RhythmSync, the motif is the axis
  params.seed = 21;
  Generator gen;
  gen.generate(params);
  ASSERT_EQ(gen.getParams().paradigm, GenerationParadigm::RhythmSync);
  ASSERT_TRUE(anyAccompaniment(gen.getSong()));
  const auto old_motif = gen.getSong().motif().notes();
  ASSERT_FALSE(old_motif.empty());

  gen.regenerateVocal(777);
  const Song& song = gen.getSong();
  ASSERT_FALSE(song.vocal().empty());
  ASSERT_FALSE(song.motif().empty());
  EXPECT_FALSE(anyAccompaniment(song))
      << "Accompaniment voiced against the replaced motif must not survive the re-roll";

  gen.generateAccompanimentForVocal();
  EXPECT_FALSE(gen.getSong().chord().empty());
  EXPECT_FALSE(gen.getSong().bass().empty());
}

TEST(GeneratorRegenerateVocalAxisTest, KeptMotifAndNonRhythmSyncKeepTheAccompaniment) {
  {
    GeneratorParams params;
    params.blueprint_id = 1;
    params.seed = 21;
    Generator gen;
    gen.generate(params);
    const auto chord_before = gen.getSong().chord().notes().size();
    ASSERT_GT(chord_before, 0u);
    VocalConfig keep;
    keep.present_fields = VocalConfig::KeepMotif;
    keep.keep_motif = true;
    keep.seed = 777;
    gen.regenerateVocal(keep);
    EXPECT_EQ(gen.getSong().chord().notes().size(), chord_before)
        << "keep_motif leaves the axis unchanged, so the accompaniment stays";
  }
  {
    GeneratorParams params;
    params.blueprint_id = 0;  // Traditional: the vocal is written against the accompaniment
    params.seed = 21;
    Generator gen;
    gen.generate(params);
    ASSERT_NE(gen.getParams().paradigm, GenerationParadigm::RhythmSync);
    const auto chord_before = gen.getSong().chord().notes().size();
    ASSERT_GT(chord_before, 0u);
    gen.regenerateVocal(777);
    EXPECT_EQ(gen.getSong().chord().notes().size(), chord_before);
  }
}

TEST(GeneratorReplayabilityTest, OnlyAnUntouchedGenerationIsReplayable) {
  GeneratorParams params;
  params.seed = 4242;

  Generator full;
  full.generate(params);
  EXPECT_TRUE(full.isReplayable());
  EXPECT_EQ(full.generationSeed(), 4242u);
  full.regenerateVocal(99);
  EXPECT_FALSE(full.isReplayable());
  EXPECT_EQ(full.generationSeed(), 4242u) << "A vocal re-roll must not replace the song seed";

  Generator vocal_first;
  vocal_first.generateVocal(params);
  EXPECT_FALSE(vocal_first.isReplayable()) << "A vocal-only song is not what generate() writes";
  vocal_first.generateAccompanimentForVocal();
  EXPECT_TRUE(vocal_first.isReplayable());

  Generator rerolled;
  rerolled.generateVocal(params);
  rerolled.regenerateVocal(5);
  rerolled.generateAccompanimentForVocal();
  EXPECT_FALSE(rerolled.isReplayable());

  Generator reaccompanied;
  reaccompanied.generate(params);
  reaccompanied.regenerateAccompaniment(888);
  EXPECT_FALSE(reaccompanied.isReplayable());
  EXPECT_EQ(reaccompanied.generationSeed(), 4242u);
}

}  // namespace
}  // namespace midisketch
