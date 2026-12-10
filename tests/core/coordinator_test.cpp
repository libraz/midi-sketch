/**
 * @file coordinator_test.cpp
 * @brief Unit tests for Coordinator class.
 */

#include "core/coordinator.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <vector>

#include "core/chord.h"
#include "core/generator.h"
#include "core/harmony_coordinator.h"
#include "core/harmony_timeline_planner.h"
#include "core/i_track_base.h"
#include "core/pitch_utils.h"
#include "core/preset_data.h"
#include "core/song.h"
#include "core/structure.h"

namespace midisketch {
namespace {

// ============================================================================
// Coordinator Basic Tests
// ============================================================================

TEST(CoordinatorTest, InitializeWithDefaultParams) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;

  coord.initialize(params);

  // A named blueprint (the default is Traditional) supplies its own tempo.
  ASSERT_NE(coord.getBlueprint(), nullptr);
  EXPECT_EQ(
      coord.getBpm(),
      resolveTempo(0, false, true, getMoodDefaultBpm(params.mood), *coord.getBlueprint()).first);
  EXPECT_EQ(coord.getParadigm(), GenerationParadigm::Traditional);
  EXPECT_EQ(coord.getRiffPolicy(), RiffPolicy::Free);
}

TEST(CoordinatorTest, AutoSeedIsResolvedBeforeHarmonyPlanning) {
  Coordinator coordinator;
  GeneratorParams params{};
  params.seed = 0;

  coordinator.initialize(params);

  EXPECT_NE(coordinator.getParams().seed, 0u);
}

TEST(CoordinatorTest, ValidateParams_ValidParams) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.vocal_low = 60;
  params.vocal_high = 79;
  params.chord_id = 0;

  coord.initialize(params);
  ValidationResult result = coord.validateParams();

  EXPECT_TRUE(result.valid);
  EXPECT_TRUE(result.errors.empty());
}

TEST(CoordinatorTest, ValidateParams_InvalidChordId) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.chord_id = CHORD_COUNT;  // First invalid ID.

  coord.initialize(params);
  ValidationResult result = coord.validateParams();

  EXPECT_FALSE(result.valid);
  EXPECT_FALSE(result.errors.empty());
}

TEST(CoordinatorTest, ValidateParams_LastChordIdIsValid) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.chord_id = CHORD_COUNT - 1;  // NeapolitanPop

  coord.initialize(params);
  ValidationResult result = coord.validateParams();

  EXPECT_TRUE(result.valid);
  EXPECT_TRUE(result.errors.empty());
}

TEST(CoordinatorTest, ValidateParams_LastBlueprintIdIsValid) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.chord_id = 0;
  params.blueprint_id = getProductionBlueprintCount() - 1;

  coord.initialize(params);
  ValidationResult result = coord.validateParams();

  EXPECT_TRUE(result.valid);
  EXPECT_TRUE(result.errors.empty());
}

TEST(CoordinatorTest, ValidateParams_BlueprintIdPastEndIsInvalid) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.chord_id = 0;
  params.blueprint_id = getProductionBlueprintCount();

  coord.initialize(params);
  ValidationResult result = coord.validateParams();

  EXPECT_FALSE(result.valid);
  EXPECT_FALSE(result.errors.empty());
}

TEST(CoordinatorTest, ValidateParams_SwappedVocalRange) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.vocal_low = 79;
  params.vocal_high = 60;  // Inverted

  coord.initialize(params);
  ValidationResult result = coord.validateParams();

  // Should have a warning but still be valid
  EXPECT_TRUE(result.valid);
  EXPECT_FALSE(result.warnings.empty());
}

// ============================================================================
// Generation Order Tests
// ============================================================================

TEST(CoordinatorTest, GenerationOrder_Traditional) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 0;  // Traditional

  coord.initialize(params);

  std::vector<TrackRole> order = coord.getGenerationOrder();

  // Traditional: Vocal first
  EXPECT_EQ(order[0], TrackRole::Vocal);
  EXPECT_EQ(order[1], TrackRole::Aux);
  EXPECT_EQ(order[2], TrackRole::Motif);
  EXPECT_EQ(order[3], TrackRole::Bass);
  EXPECT_EQ(order[4], TrackRole::Chord);
}

TEST(CoordinatorTest, GenerationOrder_RhythmSync) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 1;  // RhythmLock (RhythmSync paradigm)

  coord.initialize(params);

  std::vector<TrackRole> order = coord.getGenerationOrder();

  // RhythmSync: Motif first as coordinate axis
  EXPECT_EQ(order[0], TrackRole::Motif);
  EXPECT_EQ(order[1], TrackRole::Vocal);
}

// ============================================================================
// Track Priority Tests
// ============================================================================

TEST(CoordinatorTest, TrackPriority_Traditional) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 0;  // Traditional

  coord.initialize(params);

  // Vocal should have highest priority
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Vocal), TrackPriority::Highest);
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Aux), TrackPriority::High);
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Motif), TrackPriority::Medium);
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Bass), TrackPriority::Low);
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Chord), TrackPriority::Lower);
  // Drums should have no pitch collision check
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Drums), TrackPriority::None);
}

TEST(CoordinatorTest, TrackPriority_RhythmSync) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 1;  // RhythmLock (RhythmSync paradigm)

  coord.initialize(params);

  // Motif should have highest priority in RhythmSync
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Motif), TrackPriority::Highest);
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Vocal), TrackPriority::High);
}

// ============================================================================
// RhythmLock Tests
// ============================================================================

TEST(CoordinatorTest, RhythmLockActive_RhythmSyncLocked) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 1;  // RhythmLock blueprint

  coord.initialize(params);

  // Blueprint 1 is RhythmSync + Locked
  EXPECT_TRUE(coord.isRhythmLockActive());
}

TEST(CoordinatorTest, RhythmLockActive_Traditional) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 0;  // Traditional

  coord.initialize(params);

  EXPECT_FALSE(coord.isRhythmLockActive());
}

// ============================================================================
// HarmonyCoordinator Tests
// ============================================================================

TEST(HarmonyCoordinatorTest, DefaultPriorities) {
  HarmonyCoordinator coord;

  EXPECT_EQ(coord.getTrackPriority(TrackRole::Vocal), TrackPriority::Highest);
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Drums), TrackPriority::None);
}

TEST(HarmonyCoordinatorTest, SetTrackPriority) {
  HarmonyCoordinator coord;

  coord.setTrackPriority(TrackRole::Motif, TrackPriority::Highest);

  EXPECT_EQ(coord.getTrackPriority(TrackRole::Motif), TrackPriority::Highest);
}

TEST(HarmonyCoordinatorTest, MustAvoid_HigherPriority) {
  HarmonyCoordinator coord;

  // Set up priorities
  coord.setTrackPriority(TrackRole::Vocal, TrackPriority::Highest);
  coord.setTrackPriority(TrackRole::Chord, TrackPriority::Lower);

  // Mark Vocal as generated
  coord.markTrackGenerated(TrackRole::Vocal);

  // Chord must avoid Vocal (lower priority must avoid higher)
  EXPECT_TRUE(coord.mustAvoid(TrackRole::Chord, TrackRole::Vocal));

  // Vocal doesn't need to avoid Chord (higher priority)
  EXPECT_FALSE(coord.mustAvoid(TrackRole::Vocal, TrackRole::Chord));
}

TEST(HarmonyCoordinatorTest, MustAvoid_NotGenerated) {
  HarmonyCoordinator coord;

  // Set up priorities
  coord.setTrackPriority(TrackRole::Vocal, TrackPriority::Highest);
  coord.setTrackPriority(TrackRole::Chord, TrackPriority::Lower);

  // Don't mark Vocal as generated

  // Chord doesn't need to avoid Vocal (not yet generated)
  EXPECT_FALSE(coord.mustAvoid(TrackRole::Chord, TrackRole::Vocal));
}

TEST(HarmonyCoordinatorTest, MustAvoid_Drums) {
  HarmonyCoordinator coord;

  // Drums have None priority
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Drums), TrackPriority::None);

  // Drums don't participate in pitch collision
  coord.markTrackGenerated(TrackRole::Drums);
  EXPECT_FALSE(coord.mustAvoid(TrackRole::Chord, TrackRole::Drums));
  EXPECT_FALSE(coord.mustAvoid(TrackRole::Drums, TrackRole::Chord));
}

TEST(CoordinatorTest, ExternalInitializePlansChordExtensionsIntoHarmony) {
  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 4;
  chorus.name = "Chorus";
  Arrangement arrangement({chorus});

  GeneratorParams params;
  params.seed = 12345;
  params.chord_id = 0;
  params.mood = Mood::StraightPop;
  params.chord_extension.enable_7th = true;
  params.chord_extension.enable_sus = false;
  params.chord_extension.enable_9th = false;
  params.chord_extension.seventh_probability = 1.0f;

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);

  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);

  EXPECT_TRUE(harmony.hasChordExtensionAt(0));
  EXPECT_EQ(harmony.getChordExtensionAt(0), ChordExtension::Maj7);
}

TEST(CoordinatorTest, ChorusColourObeysTheConfiguredProbabilityAndFamilies) {
  // A section rule may bias which colour a chorus reaches for, but it cannot
  // force one: a zero seventh probability means no seventh anywhere, chorus
  // included, and a ninth never appears when only sevenths were asked for.
  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 8;
  chorus.name = "Chorus";
  Arrangement arrangement({chorus});

  GeneratorParams params;
  params.seed = 12345;
  params.chord_id = 0;
  params.mood = Mood::StraightPop;
  params.chord_extension.enable_7th = true;
  params.chord_extension.enable_sus = false;
  params.chord_extension.enable_9th = false;
  params.chord_extension.seventh_probability = 0.0f;
  params.chord_extension.ninth_probability = 1.0f;

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);
  registerPlannedHarmonyTimeline(arrangement, params, getChordProgression(params.chord_id),
                                 harmony);

  size_t checked = 0;
  for (Tick tick = 0; tick < 8 * TICKS_PER_BAR; tick += TICK_QUARTER) {
    ChordExtension extension = harmony.getChordExtensionAt(tick);
    ++checked;
    EXPECT_NE(extension, ChordExtension::Maj7) << "tick " << tick;
    EXPECT_NE(extension, ChordExtension::Min7) << "tick " << tick;
    EXPECT_NE(extension, ChordExtension::Dom7) << "tick " << tick;
    EXPECT_NE(extension, ChordExtension::Add9) << "tick " << tick;
    EXPECT_NE(extension, ChordExtension::Maj9) << "tick " << tick;
    EXPECT_NE(extension, ChordExtension::Min9) << "tick " << tick;
    EXPECT_NE(extension, ChordExtension::Dom9) << "tick " << tick;
  }
  EXPECT_GT(checked, 0u);
}

TEST(CoordinatorTest, ChorusSecondStatementRestatesTheFirstOnesHarmony) {
  // An eight-bar chorus over a four-chord loop states the loop twice; the hook
  // restated in bars 4-5 has to meet the chords it met in bars 0-1, whatever
  // the planners decided by chance. Bars 6-7 carry the cadence and stay free.
  Section verse(SectionType::B);
  verse.start_tick = 0;
  verse.bars = 4;
  verse.name = "B";
  Section chorus(SectionType::Chorus);
  chorus.start_tick = 4 * TICKS_PER_BAR;
  chorus.bars = 8;
  chorus.name = "Chorus";
  Arrangement arrangement({verse, chorus});

  size_t checked = 0;
  for (Mood mood : {Mood::StraightPop, Mood::IdolPop}) {
    for (uint8_t chord_id = 0; chord_id < 20; ++chord_id) {
      ASSERT_EQ(getChordProgression(chord_id).length, 4);
      for (uint32_t seed = 1; seed <= 8; ++seed) {
        GeneratorParams params;
        params.seed = seed;
        params.chord_id = chord_id;
        params.mood = mood;
        params.chord_extension.enable_7th = true;
        params.chord_extension.enable_9th = true;
        params.chord_extension.seventh_probability = 0.5f;
        params.chord_extension.ninth_probability = 0.5f;
        params.chord_extension.tritone_sub = true;
        params.chord_extension.tritone_sub_probability = 0.5f;

        HarmonyCoordinator harmony;
        harmony.initialize(arrangement, getChordProgression(chord_id), mood);
        registerPlannedHarmonyTimeline(arrangement, params, getChordProgression(chord_id), harmony);

        for (Tick offset = 0; offset < 2 * TICKS_PER_BAR; offset += TICK_EIGHTH) {
          Tick first = chorus.start_tick + offset;
          Tick second = first + 4 * TICKS_PER_BAR;
          ++checked;
          ASSERT_EQ(harmony.getChordDegreeAt(second), harmony.getChordDegreeAt(first))
              << "mood " << static_cast<int>(mood) << " chord " << int(chord_id) << " seed " << seed
              << " offset " << offset;
          ASSERT_EQ(harmony.getChordExtensionAt(second), harmony.getChordExtensionAt(first))
              << "chord " << int(chord_id) << " seed " << seed << " offset " << offset;
          ASSERT_EQ(harmony.isSecondaryDominantAt(second), harmony.isSecondaryDominantAt(first))
              << "chord " << int(chord_id) << " seed " << seed << " offset " << offset;
        }
      }
    }
  }
  EXPECT_GT(checked, 0u);
}

TEST(CoordinatorTest, GenerateAllTracksMarksPriorityTargetsGenerated) {
  Section verse(SectionType::A);
  verse.start_tick = 0;
  verse.bars = 2;
  verse.name = "Verse";
  Arrangement arrangement({verse});

  GeneratorParams params;
  params.seed = 12345;
  params.chord_id = 0;
  params.mood = Mood::StraightPop;

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);

  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);
  Song song;
  coord.generateAllTracks(song);

  EXPECT_TRUE(harmony.mustAvoid(TrackRole::Chord, TrackRole::Vocal));
}

// ============================================================================
// Physical Model Tests
// ============================================================================

TEST(PhysicalModelTest, ClampPitch) {
  PhysicalModel model = PhysicalModels::kElectricBass;

  EXPECT_EQ(model.clampPitch(20), model.pitch_low);    // Below range
  EXPECT_EQ(model.clampPitch(50), 50);                 // Within range
  EXPECT_EQ(model.clampPitch(100), model.pitch_high);  // Above range
}

TEST(PhysicalModelTest, IsPitchInRange) {
  PhysicalModel model = PhysicalModels::kElectricBass;

  EXPECT_FALSE(model.isPitchInRange(20));   // Below range
  EXPECT_TRUE(model.isPitchInRange(50));    // Within range
  EXPECT_FALSE(model.isPitchInRange(100));  // Above range
}

// ============================================================================
// GenerateAllTracks Tests
// ============================================================================

TEST(CoordinatorTest, GenerateAllTracks_ProducesNonEmptyTracks) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 0;  // Traditional
  params.drums_enabled = true;
  params.arpeggio_enabled = true;
  params.skip_vocal = false;

  coord.initialize(params);

  Song song;
  coord.generateAllTracks(song);

  // Main tracks should have notes (except Motif for MelodyLead style)
  EXPECT_GT(song.vocal().notes().size(), 0);
  EXPECT_GT(song.bass().notes().size(), 0);
  EXPECT_GT(song.chord().notes().size(), 0);
  EXPECT_GT(song.drums().notes().size(), 0);
  EXPECT_GT(song.arpeggio().notes().size(), 0);
  // Motif is NOT generated for Traditional/MelodyLead (default) style
  // unless Blueprint section_flow explicitly requires it
  EXPECT_EQ(song.motif().notes().size(), 0);
  EXPECT_GT(song.aux().notes().size(), 0);
}

TEST(CoordinatorTest, GenerateAllTracks_Traditional) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 42;
  params.blueprint_id = 0;  // Traditional paradigm

  coord.initialize(params);

  Song song;
  coord.generateAllTracks(song);

  // Verify paradigm is Traditional
  EXPECT_EQ(coord.getParadigm(), GenerationParadigm::Traditional);

  // All melodic tracks should have notes
  EXPECT_GT(song.vocal().notes().size(), 0);
  EXPECT_GT(song.bass().notes().size(), 0);
  EXPECT_GT(song.chord().notes().size(), 0);
}

TEST(CoordinatorTest, GenerateAllTracks_RhythmSync) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 42;
  params.blueprint_id = 1;  // RhythmLock (RhythmSync paradigm)

  coord.initialize(params);

  Song song;
  coord.generateAllTracks(song);

  // Verify paradigm is RhythmSync
  EXPECT_EQ(coord.getParadigm(), GenerationParadigm::RhythmSync);

  // All melodic tracks should have notes
  EXPECT_GT(song.vocal().notes().size(), 0);
  EXPECT_GT(song.bass().notes().size(), 0);
  EXPECT_GT(song.motif().notes().size(), 0);
}

TEST(CoordinatorTest, GenerateAllTracks_MelodyDriven) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 42;
  params.blueprint_id = 2;  // StoryPop (MelodyDriven paradigm)

  coord.initialize(params);

  Song song;
  coord.generateAllTracks(song);

  // Verify paradigm is MelodyDriven
  EXPECT_EQ(coord.getParadigm(), GenerationParadigm::MelodyDriven);

  // All melodic tracks should have notes
  EXPECT_GT(song.vocal().notes().size(), 0);
  EXPECT_GT(song.bass().notes().size(), 0);
  EXPECT_GT(song.chord().notes().size(), 0);
}

TEST(CoordinatorTest, GenerateAllTracks_SkipDisabledTracks) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 0;
  params.drums_enabled = false;
  params.arpeggio_enabled = false;
  params.skip_vocal = true;

  coord.initialize(params);

  Song song;
  coord.generateAllTracks(song);

  // Disabled tracks should be empty
  EXPECT_EQ(song.drums().notes().size(), 0);
  EXPECT_EQ(song.arpeggio().notes().size(), 0);
  EXPECT_EQ(song.vocal().notes().size(), 0);

  // Other tracks should still have notes
  EXPECT_GT(song.bass().notes().size(), 0);
  EXPECT_GT(song.chord().notes().size(), 0);
}

TEST(CoordinatorTest, GenerateAllTracks_SeedReproducibility) {
  // Generate twice with same seed
  auto generateWithSeed = [](uint32_t seed) {
    Coordinator coord;
    GeneratorParams params;
    params.seed = seed;
    params.blueprint_id = 0;
    coord.initialize(params);

    Song song;
    coord.generateAllTracks(song);
    return song.vocal().notes().size();
  };

  size_t count1 = generateWithSeed(99999);
  size_t count2 = generateWithSeed(99999);

  // Same seed should produce same result
  EXPECT_EQ(count1, count2);

  // Different seed may produce different results (with high probability)
  // Note: We don't assert they're different, just that the same seed is reproducible
  (void)generateWithSeed(88888);  // Just verify it runs without error
}

// ============================================================================
// Generation Order Invariants (documented per-paradigm contract)
// ============================================================================

namespace {
// Helper: index of a role within an order vector (-1 if absent).
int orderIndex(const std::vector<TrackRole>& order, TrackRole role) {
  for (size_t i = 0; i < order.size(); ++i) {
    if (order[i] == role) return static_cast<int>(i);
  }
  return -1;
}
}  // namespace

TEST(CoordinatorTest, GenerationOrder_Traditional_MatchesDocumentedOrder) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 0;  // Traditional
  coord.initialize(params);

  std::vector<TrackRole> order = coord.getGenerationOrder();
  // Documented: Vocal -> Aux -> Motif -> Bass -> Chord -> ... -> Drums -> SE
  EXPECT_LT(orderIndex(order, TrackRole::Vocal), orderIndex(order, TrackRole::Aux));
  EXPECT_LT(orderIndex(order, TrackRole::Aux), orderIndex(order, TrackRole::Motif));
  EXPECT_LT(orderIndex(order, TrackRole::Motif), orderIndex(order, TrackRole::Bass));
  EXPECT_LT(orderIndex(order, TrackRole::Bass), orderIndex(order, TrackRole::Chord));
  // Drums and SE trail all paradigms.
  EXPECT_LT(orderIndex(order, TrackRole::Chord), orderIndex(order, TrackRole::Drums));
  EXPECT_LT(orderIndex(order, TrackRole::Drums), orderIndex(order, TrackRole::SE));
}

TEST(CoordinatorTest, GenerationOrder_RhythmSync_MotifIsCoordinateAxis) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 1;  // RhythmLock (RhythmSync)
  coord.initialize(params);

  std::vector<TrackRole> order = coord.getGenerationOrder();
  // Documented: Motif -> Vocal -> Aux -> Bass -> Chord -> ...
  EXPECT_EQ(order[0], TrackRole::Motif);
  EXPECT_LT(orderIndex(order, TrackRole::Motif), orderIndex(order, TrackRole::Vocal));
  EXPECT_LT(orderIndex(order, TrackRole::Vocal), orderIndex(order, TrackRole::Aux));
  EXPECT_LT(orderIndex(order, TrackRole::Aux), orderIndex(order, TrackRole::Bass));
  EXPECT_LT(orderIndex(order, TrackRole::Bass), orderIndex(order, TrackRole::Chord));
}

TEST(CoordinatorTest, GenerationOrder_MelodyDriven_MotifBeforeBass) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 12345;
  params.blueprint_id = 2;  // StoryPop (MelodyDriven)
  coord.initialize(params);

  ASSERT_EQ(coord.getParadigm(), GenerationParadigm::MelodyDriven);
  std::vector<TrackRole> order = coord.getGenerationOrder();
  // Documented & deliberate (commit 7689487): Vocal -> Aux -> Motif -> Bass ->
  // Chord -> ... Motif precedes Bass so the Bass can avoid Motif collisions.
  EXPECT_EQ(order[0], TrackRole::Vocal);
  EXPECT_LT(orderIndex(order, TrackRole::Vocal), orderIndex(order, TrackRole::Aux));
  EXPECT_LT(orderIndex(order, TrackRole::Aux), orderIndex(order, TrackRole::Motif));
  EXPECT_LT(orderIndex(order, TrackRole::Motif), orderIndex(order, TrackRole::Bass));
  EXPECT_LT(orderIndex(order, TrackRole::Bass), orderIndex(order, TrackRole::Chord));
  // Vocal remains the highest-priority coordinate axis.
  EXPECT_EQ(coord.getTrackPriority(TrackRole::Vocal), TrackPriority::Highest);
}

// ============================================================================
// regenerateTrack: context-completeness
// ============================================================================

TEST(CoordinatorTest, RegenerateBass_ProducesInRangeNotes) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 4242;
  params.blueprint_id = 0;  // Traditional
  coord.initialize(params);

  Song song;
  coord.generateAllTracks(song);
  ASSERT_GT(song.bass().notes().size(), 0u);

  coord.regenerateTrack(TrackRole::Bass, song);

  // Regenerated bass must be non-empty and within the bass physical range.
  const auto& bass_notes = song.bass().notes();
  ASSERT_GT(bass_notes.size(), 0u);
  for (const auto& note : bass_notes) {
    EXPECT_GE(note.note, BASS_LOW);
    EXPECT_LE(note.note, BASS_HIGH);
  }
}

TEST(CoordinatorTest, RegenerateChord_RespectsVocalCeiling) {
  Coordinator coord;
  GeneratorParams params;
  params.seed = 7777;
  params.blueprint_id = 2;  // MelodyDriven: chord adapts to vocal register
  params.vocal_low = 60;
  params.vocal_high = 79;
  coord.initialize(params);

  Song song;
  coord.generateAllTracks(song);
  ASSERT_GT(song.vocal().notes().size(), 0u);
  ASSERT_GT(song.chord().notes().size(), 0u);

  // Regenerate the chord track in isolation. With the context-complete helper,
  // vocal analysis is recomputed from the existing vocal track so the chord
  // keeps its register below the concurrently sounding vocal.
  coord.regenerateTrack(TrackRole::Chord, song);

  const auto& chord_notes = song.chord().notes();
  ASSERT_GT(chord_notes.size(), 0u);

  // For each chord note, no concurrently sounding vocal note should sit below
  // it by more than a small tolerance: the chord must not dominate above the
  // vocal melody. We assert the bulk of chord notes stay at or below the
  // lowest concurrent vocal pitch (allowing brief overlaps at phrase edges).
  const auto& vocal_notes = song.vocal().notes();
  size_t total = 0;
  size_t below_or_equal = 0;
  for (const auto& cn : chord_notes) {
    int vocal_floor = 128;
    for (const auto& vn : vocal_notes) {
      bool overlaps = vn.start_tick < cn.start_tick + cn.duration &&
                      vn.start_tick + vn.duration > cn.start_tick;
      if (overlaps) vocal_floor = std::min(vocal_floor, static_cast<int>(vn.note));
    }
    if (vocal_floor == 128) continue;  // No concurrent vocal
    ++total;
    if (cn.note <= vocal_floor) ++below_or_equal;
  }
  if (total > 0) {
    // At least 80% of concurrent chord notes stay at/below the vocal floor.
    EXPECT_GE(below_or_equal * 100, total * 80)
        << below_or_equal << "/" << total << " chord notes below/at vocal floor";
  }
  // Chord notes must remain within the chord physical range.
  for (const auto& cn : chord_notes) {
    EXPECT_GE(cn.note, CHORD_LOW);
    EXPECT_LE(cn.note, CHORD_HIGH);
  }
}

TEST(CoordinatorTest, RegenerateBass_ReproducibleAcrossInstances) {
  auto run = []() {
    Coordinator coord;
    GeneratorParams params;
    params.seed = 31337;
    params.blueprint_id = 0;
    coord.initialize(params);
    Song song;
    coord.generateAllTracks(song);
    coord.regenerateTrack(TrackRole::Bass, song);
    return song.bass().notes().size();
  };
  EXPECT_EQ(run(), run());
}

// ============================================================================
// Coordinator and Generator resolve the same structure and tempo
// ============================================================================

namespace {

void expectCoordinatorMatchesGenerator(const GeneratorParams& params, const char* label) {
  Generator generator;
  generator.generate(params);
  const auto& generated = generator.getSong().arrangement().sections();

  Coordinator coordinator;
  coordinator.initialize(params);
  const auto& planned = coordinator.getArrangement().sections();

  ASSERT_FALSE(generated.empty()) << label;
  ASSERT_EQ(planned.size(), generated.size()) << label;
  for (size_t idx = 0; idx < generated.size(); ++idx) {
    EXPECT_EQ(planned[idx].type, generated[idx].type) << label << " section " << idx;
    EXPECT_EQ(planned[idx].bars, generated[idx].bars) << label << " section " << idx;
    EXPECT_EQ(planned[idx].start_tick, generated[idx].start_tick) << label << " section " << idx;
  }
  EXPECT_EQ(coordinator.getBpm(), generator.getSong().bpm()) << label;
  EXPECT_EQ(coordinator.getBlueprintId(), generator.getParams().blueprint_id) << label;
}

}  // namespace

TEST(CoordinatorTest, AgreesWithGeneratorOnImplicitTempoForABalladStyle) {
  GeneratorParams params;
  params.seed = 4242;
  params.mood = Mood::Ballad;
  params.bpm = 0;
  params.blueprint_id = 255;
  expectCoordinatorMatchesGenerator(params, "ballad, implicit bpm");
}

TEST(CoordinatorTest, AgreesWithGeneratorOnATargetDuration) {
  GeneratorParams params;
  params.seed = 99;
  params.bpm = 120;
  params.bpm_explicit = true;
  params.target_duration_seconds = 150;
  params.blueprint_id = 0;
  expectCoordinatorMatchesGenerator(params, "target duration");
}

TEST(CoordinatorTest, AgreesWithGeneratorOnANamedBlueprintWithCalls) {
  GeneratorParams params;
  params.seed = 7;
  params.bpm = 0;
  params.blueprint_id = 5;
  params.call_enabled = true;
  params.mix_pattern = MixPattern::Tiger;
  expectCoordinatorMatchesGenerator(params, "named blueprint, calls");
}

TEST(CoordinatorTest, SlotDensitiesCountOnlyTracksTheSongGenerates) {
  // IdolCoolPop's interlude slot names Drums, Bass and Arpeggio; without an
  // arpeggio only the bass backs it.
  for (const bool arpeggio : {false, true}) {
    GeneratorParams params;
    params.blueprint_id = 7;
    params.seed = 3;
    params.arpeggio_enabled = arpeggio;
    Generator gen;
    gen.generate(params);
    const auto& sections = gen.getSong().arrangement().sections();
    size_t interludes = 0;
    for (const auto& section : sections) {
      if (section.type != SectionType::Interlude) continue;
      ++interludes;
      ASSERT_TRUE(hasTrack(section.track_mask, TrackMask::Arpeggio));
      const TrackMask sounding =
          arpeggio ? section.track_mask : section.track_mask & ~TrackMask::Arpeggio;
      EXPECT_EQ(section.backing_density, trackMaskToBackingDensity(sounding))
          << "arpeggio " << arpeggio;
      EXPECT_EQ(section.vocal_density, trackMaskToVocalDensity(sounding))
          << "arpeggio " << arpeggio;
    }
    ASSERT_GT(interludes, 0u) << "the flow must lay out its interlude";
  }
}

// ============================================================================
// Per-section random seeds
// ============================================================================

#define FULL_BAND_SLOT(type, bars, energy, peak) \
  {SectionType::type,                            \
   bars,                                         \
   TrackMask::All,                               \
   EntryPattern::Immediate,                      \
   SectionEnergy::energy,                        \
   70,                                           \
   80,                                           \
   PeakLevel::peak,                              \
   DrumRole::Full}

/// Flow in which every track plays every section, so any one can be masked out.
constexpr SectionSlot kFullBandFlow[] = {
    FULL_BAND_SLOT(Intro, 4, Low, None),     FULL_BAND_SLOT(A, 8, Medium, None),
    FULL_BAND_SLOT(B, 8, Medium, None),      FULL_BAND_SLOT(Chorus, 8, High, Medium),
    FULL_BAND_SLOT(A, 8, Medium, None),      FULL_BAND_SLOT(B, 8, Medium, None),
    FULL_BAND_SLOT(Chorus, 8, High, Medium), FULL_BAND_SLOT(Outro, 4, Medium, None),
};
constexpr size_t kFullBandSections = sizeof(kFullBandFlow) / sizeof(SectionSlot);

#undef FULL_BAND_SLOT

/// Notes of @p role for kFullBandFlow with @p role removed from section @p masked
/// (pass kFullBandSections to mask nothing).
std::vector<NoteEvent> renderFullBand(uint32_t seed, TrackRole role, size_t masked,
                                      std::vector<Section>& sections) {
  SectionSlot flow[kFullBandSections];
  std::copy(std::begin(kFullBandFlow), std::end(kFullBandFlow), std::begin(flow));
  if (masked < kFullBandSections) {
    flow[masked].enabled_tracks = flow[masked].enabled_tracks & ~trackRoleToMask(role);
  }

  // Traditional with a free riff: under a locked riff the bass and the motif
  // restate a section's first statement, so masking it rewrites the restatement.
  ProductionBlueprint blueprint = getProductionBlueprint(0);
  blueprint.section_flow = flow;
  blueprint.section_count = static_cast<uint8_t>(kFullBandSections);

  GeneratorParams params;
  params.seed = seed;
  params.mood = Mood::LightRock;
  params.bpm = 132;
  params.bpm_explicit = true;
  params.blueprint_id = 0;
  params.blueprint_ref = &blueprint;
  params.paradigm = blueprint.paradigm;
  params.riff_policy = blueprint.riff_policy;
  params.drums_enabled = true;
  params.arpeggio_enabled = true;
  params.guitar_enabled = true;
  params.call_enabled = true;
  params.humanize = false;

  sections = buildStructureFromBlueprint(blueprint);
  Arrangement arrangement(sections);
  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);
  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);
  Song song;
  song.setArrangement(arrangement);
  coord.generateAllTracks(song);
  return song.track(role).notes();
}

/// What of a track is compared after the section it was masked out of.
enum class AfterGap {
  Notes,    ///< every note
  Shape,    ///< onset, duration and velocity; the pitch continues from the last one sounded
  Onsets,   ///< onset ticks; what sounds at each follows the pitch that continues
  Nothing,  ///< the section seed decides pitch only, and the pitch continues
};

std::set<Tick> onsetsWithin(const std::vector<NoteEvent>& notes, Tick from, Tick to) {
  std::set<Tick> out;
  for (const auto& note : notes) {
    if (note.start_tick >= from && note.start_tick < to) out.insert(note.start_tick);
  }
  return out;
}

std::vector<std::array<uint32_t, 4>> notesWithin(const std::vector<NoteEvent>& notes, Tick from,
                                                 Tick to, bool with_pitch) {
  std::vector<std::array<uint32_t, 4>> out;
  for (const auto& note : notes) {
    if (note.start_tick < from || note.start_tick >= to) continue;
    out.push_back({note.start_tick, note.duration, note.velocity, with_pitch ? note.note : 0u});
  }
  std::sort(out.begin(), out.end());
  return out;
}

// A writer's dice for one section are that section's alone: taking the track out
// of a section must leave what it plays in the others as it was.
TEST(CoordinatorTest, MaskingATrackOutOfOneSectionLeavesItsOtherSectionsAsTheyWere) {
  struct Writer {
    TrackRole role;
    const char* name;
    AfterGap after;
  };
  // Bass, chord, motif and aux each carry their last pitch across sections with
  // nothing that resets it, so their pitch after a gap is content, not dice.
  // Motif rhythm is one song-level pattern and an aux note can be dropped by the
  // pitch it carries, which leaves neither a property the section seed owns.
  // A chord voice is shortened to its safe end, left out once the voicing has
  // its minimum, or not doubled below a low voice, all by the pitch it carries;
  // only where the chord strikes is the section seed's.
  const Writer writers[] = {
      {TrackRole::Drums, "drums", AfterGap::Notes},
      {TrackRole::Guitar, "guitar", AfterGap::Notes},
      {TrackRole::Arpeggio, "arpeggio", AfterGap::Notes},
      {TrackRole::SE, "se", AfterGap::Notes},
      {TrackRole::Bass, "bass", AfterGap::Shape},
      {TrackRole::Chord, "chord", AfterGap::Onsets},
      {TrackRole::Motif, "motif", AfterGap::Nothing},
      {TrackRole::Aux, "aux", AfterGap::Nothing},
  };

  // Full shape held for the chord in only 235 of 240 cases over seeds 1-40; its
  // onsets hold in 1,200 of 1,200 over seeds 1-200, and differ between
  // neighbouring seeds in 197 of 200. Every writer is asked over the same seeds.
  constexpr uint32_t kSeeds = 12;

  for (const Writer& writer : writers) {
    size_t gaps_that_removed_notes = 0;
    size_t gaps_that_moved_pitch = 0;
    for (uint32_t seed = 1; seed <= kSeeds; ++seed) {
      std::vector<Section> sections;
      const std::vector<NoteEvent> whole =
          renderFullBand(seed, writer.role, kFullBandSections, sections);
      ASSERT_EQ(sections.size(), kFullBandSections);
      const Tick song_end = sections.back().endTick();

      for (size_t masked = 1; masked + 1 < kFullBandSections; ++masked) {
        std::vector<Section> masked_sections;
        const std::vector<NoteEvent> gapped =
            renderFullBand(seed, writer.role, masked, masked_sections);
        const Tick gap_start = sections[masked].start_tick;
        const Tick gap_end = sections[masked].endTick();
        const std::string where = std::string(writer.name) + ", seed " + std::to_string(seed) +
                                  ", masked section " + std::to_string(masked);

        ASSERT_TRUE(notesWithin(gapped, gap_start, gap_end, true).empty()) << where;
        if (!notesWithin(whole, gap_start, gap_end, true).empty()) ++gaps_that_removed_notes;

        // The bar before the gap leads into it (a fill, a call, a tail that
        // yields to the next entry), so it is voiced against what follows.
        const Tick lead_in = gap_start - TICKS_PER_BAR;
        EXPECT_EQ(notesWithin(whole, 0, lead_in, true), notesWithin(gapped, 0, lead_in, true))
            << "before the gap; " << where;

        if (writer.after == AfterGap::Nothing) continue;
        if (writer.after == AfterGap::Onsets) {
          if (notesWithin(whole, gap_end, song_end, true) !=
              notesWithin(gapped, gap_end, song_end, true)) {
            ++gaps_that_moved_pitch;
          }
          EXPECT_EQ(onsetsWithin(whole, gap_end, song_end), onsetsWithin(gapped, gap_end, song_end))
              << "after the gap; " << where;
          continue;
        }
        const bool with_pitch = writer.after == AfterGap::Notes;
        EXPECT_EQ(notesWithin(whole, gap_end, song_end, with_pitch),
                  notesWithin(gapped, gap_end, song_end, with_pitch))
            << "after the gap; " << where;
      }
    }
    EXPECT_GT(gaps_that_removed_notes, 0u) << writer.name << " never played a masked section";
    if (writer.after == AfterGap::Onsets) {
      // The onsets are asked where the carried voicing did change what sounds.
      EXPECT_GT(gaps_that_moved_pitch, 0u) << writer.name << " never moved after a gap";
    }
  }
}

}  // namespace
}  // namespace midisketch
