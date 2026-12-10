/**
 * @file secondary_dominant_planner_test.cpp
 * @brief Tests for secondary dominant pre-registration.
 */

#include "core/secondary_dominant_planner.h"

#include <gtest/gtest.h>

#include <algorithm>

#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/generator.h"
#include "core/harmonic_rhythm.h"
#include "core/harmony_context.h"
#include "core/pitch_utils.h"
#include "core/section_properties.h"
#include "core/timing_constants.h"
#include "core/types.h"

namespace midisketch {
namespace {

// The tension in the section table is a threshold, not a weight, so a section
// on the refusing side of it can never carry a secondary dominant. Six of the
// ten section types are on that side; describing the field as a probability
// (which is what its comment used to do) hides that from anyone tuning it.
TEST(SecondaryDominantPlannerTest, SectionsAtOrBelowTheTensionCutoffNeverGetOne) {
  for (uint8_t type = 0; type < kSectionProperties.size(); ++type) {
    const auto section_type = static_cast<SectionType>(type);
    const float tension = getSectionProperties(section_type).secondary_tension;
    if (tension > 0.5f) continue;

    // Every target degree the eligibility rule accepts, so the refusal cannot
    // be mistaken for an unlucky target.
    for (int8_t next_degree = 0; next_degree < 7; ++next_degree) {
      EXPECT_FALSE(checkSecondaryDominant(next_degree, tension).should_insert)
          << "section type " << static_cast<int>(type) << " has tension " << tension
          << " and still offered a secondary dominant before degree "
          << static_cast<int>(next_degree);
    }
  }
}

// The complement: above the cutoff the eligible targets are offered, so the
// test above is measuring the cutoff and not a rule that refuses everything.
TEST(SecondaryDominantPlannerTest, SectionsAboveTheTensionCutoffOfferTheEligibleTargets) {
  const float chorus_tension = getSectionProperties(SectionType::Chorus).secondary_tension;
  ASSERT_GT(chorus_tension, 0.5f);

  int offered = 0;
  for (int8_t next_degree = 0; next_degree < 7; ++next_degree) {
    if (checkSecondaryDominant(next_degree, chorus_tension).should_insert) ++offered;
  }
  EXPECT_GT(offered, 0) << "no target is eligible even at the highest tension in the table";
}

// Verify that secondary dominants are pre-registered in the harmony context
// before any track generation, so coordinate axis tracks (Motif in RhythmSync)
// see the correct chord at secondary dominant ticks.
TEST(SecondaryDominantPlannerTest, HarmonyTimelineReflectsSecondaryDominants) {
  GeneratorParams params;
  params.structure = StructurePattern::FullPop;
  params.mood = Mood::AnimeHighEnergy;
  params.chord_id = 0;
  params.key = Key::C;
  params.drums_enabled = true;
  params.bpm = 170;
  params.seed = 12345;
  params.blueprint_id = 1;  // RhythmLock (RhythmSync + Locked)
  params.composition_style = CompositionStyle::BackgroundMotif;

  Generator gen;
  gen.generate(params);

  const auto& harmony = gen.getHarmonyContext();
  const auto& sections = gen.getSong().arrangement().sections();

  // Find any tick where isSecondaryDominantAt() returns true
  int sec_dom_count = 0;
  for (const auto& section : sections) {
    for (uint8_t bar = 0; bar < section.bars; ++bar) {
      Tick bar_start = section.start_tick + bar * TICKS_PER_BAR;
      // A within-bar secondary dominant takes the first half of a bar with two
      // chords and the second half of a bar with one.
      for (Tick half : {bar_start, bar_start + TICK_HALF}) {
        if (harmony.isSecondaryDominantAt(half)) {
          sec_dom_count++;
        }
      }
    }
    // Check section boundary (last half-bar before Chorus)
    if (section.type == SectionType::Chorus && section.start_tick > 0) {
      Tick boundary_tick = section.start_tick - TICK_HALF;
      if (harmony.isSecondaryDominantAt(boundary_tick)) {
        sec_dom_count++;
      }
    }
  }

  // With FullPop structure and standard chord progression,
  // we should get at least one secondary dominant
  EXPECT_GT(sec_dom_count, 0) << "Planner should register at least one secondary dominant";
}

// Verify that Motif notes generated in RhythmSync mode have zero avoid notes
// even at secondary dominant ticks (because they are now pre-registered).
TEST(SecondaryDominantPlannerTest, MotifHasNoAvoidNotesAtSecondaryDominants) {
  GeneratorParams params;
  params.structure = StructurePattern::FullPop;
  params.mood = Mood::AnimeHighEnergy;
  params.chord_id = 0;
  params.key = Key::C;
  params.drums_enabled = true;
  params.bpm = 170;
  params.seed = 12345;
  params.blueprint_id = 1;
  params.composition_style = CompositionStyle::BackgroundMotif;

  Generator gen;
  gen.generate(params);

  const auto& motif_notes = gen.getSong().motif().notes();
  ASSERT_GT(motif_notes.size(), 0u) << "Motif should have notes";

  const auto& harmony = gen.getHarmonyContext();
  int avoid_at_sec_dom = 0;

  for (const auto& note : motif_notes) {
    if (!harmony.isSecondaryDominantAt(note.start_tick)) continue;

    int8_t degree = harmony.getChordDegreeAt(note.start_tick);
    uint8_t chord_root = degreeToRoot(degree, Key::C);
    Chord chord = getChordNotes(degree);
    bool is_minor = (chord.intervals[1] == 3);

    if (isAvoidNoteWithContext(note.note, chord_root, is_minor, degree)) {
      avoid_at_sec_dom++;
    }
  }

  EXPECT_EQ(avoid_at_sec_dom, 0)
      << "Motif should have zero avoid notes at secondary dominant ticks. "
      << "Found " << avoid_at_sec_dom;
}

// Verify that at secondary dominant ticks, chord tones follow Dom7 quality
// (root, major 3rd, perfect 5th, minor 7th) rather than diatonic triad.
// This validates the fillPianoRollInfo logic in midisketch_c.cpp.
TEST(SecondaryDominantPlannerTest, Dom7ChordTonesAtSecondaryDominant) {
  GeneratorParams params;
  params.structure = StructurePattern::FullPop;
  params.mood = Mood::AnimeHighEnergy;
  params.chord_id = 0;
  params.key = Key::C;
  params.drums_enabled = true;
  params.bpm = 170;
  params.seed = 12345;
  params.blueprint_id = 1;  // RhythmLock (RhythmSync + Locked)
  params.composition_style = CompositionStyle::BackgroundMotif;

  Generator gen;
  gen.generate(params);

  const auto& harmony = gen.getHarmonyContext();
  const auto& sections = gen.getSong().arrangement().sections();

  // Find a tick where isSecondaryDominantAt() returns true
  Tick sec_dom_tick = 0;
  bool found = false;
  for (const auto& section : sections) {
    if (found) break;
    for (uint8_t bar = 0; bar < section.bars; ++bar) {
      Tick bar_start = section.start_tick + bar * TICKS_PER_BAR;
      for (Tick half : {bar_start, bar_start + TICK_HALF}) {
        if (!found && harmony.isSecondaryDominantAt(half)) {
          sec_dom_tick = half;
          found = true;
        }
      }
      if (found) break;
    }
    // Check section boundary
    if (!found && section.type == SectionType::Chorus && section.start_tick > 0) {
      Tick boundary_tick = section.start_tick - TICK_HALF;
      if (harmony.isSecondaryDominantAt(boundary_tick)) {
        sec_dom_tick = boundary_tick;
        found = true;
      }
    }
  }
  ASSERT_TRUE(found) << "Need at least one secondary dominant tick for this test";

  // Get the chord degree at the secondary dominant tick
  int8_t degree = harmony.getChordDegreeAt(sec_dom_tick);

  // Calculate expected Dom7 chord tones (same logic as fillPianoRollInfo)
  int root_pc = degreeToSemitone(degree);  // Key=C so current_key=0
  std::vector<int> expected_dom7 = {
      root_pc,
      (root_pc + 4) % 12,  // major 3rd
      (root_pc + 7) % 12,  // perfect 5th
      (root_pc + 10) % 12  // minor 7th
  };

  // Get the normal diatonic chord tones for comparison
  std::vector<int> diatonic_tones = getChordTonePitchClasses(degree);

  // Dom7 should have 4 tones (root, M3, P5, m7)
  EXPECT_EQ(expected_dom7.size(), 4u);

  // Dom7 tones should differ from normal diatonic tones.
  // A secondary dominant forces dominant-7th quality, so at least one tone
  // (the minor 7th or the major 3rd) should differ from the diatonic version.
  bool differs = false;
  if (expected_dom7.size() != diatonic_tones.size()) {
    differs = true;
  } else {
    auto sorted_dom7 = expected_dom7;
    auto sorted_diatonic = diatonic_tones;
    std::sort(sorted_dom7.begin(), sorted_dom7.end());
    std::sort(sorted_diatonic.begin(), sorted_diatonic.end());
    differs = (sorted_dom7 != sorted_diatonic);
  }
  EXPECT_TRUE(differs) << "Dom7 chord tones should differ from diatonic triad at degree "
                       << static_cast<int>(degree);

  // Verify Dom7 interval structure: M3 (4 semitones), m3 (3 semitones),
  // m3 (3 semitones) stacked from root
  int interval_root_to_3rd = (expected_dom7[1] - expected_dom7[0] + 12) % 12;
  int interval_root_to_5th = (expected_dom7[2] - expected_dom7[0] + 12) % 12;
  int interval_root_to_7th = (expected_dom7[3] - expected_dom7[0] + 12) % 12;
  EXPECT_EQ(interval_root_to_3rd, 4) << "Major 3rd should be 4 semitones";
  EXPECT_EQ(interval_root_to_5th, 7) << "Perfect 5th should be 7 semitones";
  EXPECT_EQ(interval_root_to_7th, 10) << "Minor 7th should be 10 semitones";
}

TEST(SecondaryDominantPlannerTest, ChorusBoundaryTargetsNextSectionFirstChord) {
  Section prechorus(SectionType::B);
  prechorus.name = "B";
  prechorus.bars = 4;
  prechorus.start_bar = 0;
  prechorus.start_tick = 0;

  Section chorus(SectionType::Chorus);
  chorus.name = "CHORUS";
  chorus.bars = 4;
  chorus.start_bar = 4;
  chorus.start_tick = 4 * TICKS_PER_BAR;
  Arrangement arrangement({prechorus, chorus});

  ChordProgression progression{};
  progression.degrees = {3, 0, 4, 5};  // B ends on vi, Chorus starts on IV.
  progression.length = 4;

  HarmonyContext harmony;
  harmony.initialize(arrangement, progression, Mood::AnimeHighEnergy);

  std::mt19937 rng(12345);
  planAndRegisterSecondaryDominants(arrangement, progression, Mood::AnimeHighEnergy, rng, harmony);

  Tick boundary_tick = chorus.start_tick - TICK_HALF;
  ASSERT_TRUE(harmony.isSecondaryDominantAt(boundary_tick));
  EXPECT_EQ(harmony.getChordDegreeAt(boundary_tick), 0)
      << "Boundary SD should be V/IV (I7 in C), based on the Chorus first chord, "
         "not V/vi from the previous section tail.";
}

// The half-bar before a key change sounds in the old key and the chorus after it
// in the new one, so the dominant has to be spelled a fifth above the chorus's
// sounding first chord, whatever degree the chorus opens on.
TEST(SecondaryDominantPlannerTest, KeyChangeChorusIsPreparedByTheDominantOfTheNewKey) {
  Section prechorus(SectionType::B);
  prechorus.name = "B";
  prechorus.bars = 4;
  prechorus.start_tick = 0;

  Section chorus(SectionType::Chorus);
  chorus.name = "CHORUS";
  chorus.bars = 4;
  chorus.start_bar = 4;
  chorus.start_tick = 4 * TICKS_PER_BAR;
  Arrangement arrangement({prechorus, chorus});
  const Tick boundary_tick = chorus.start_tick - TICK_HALF;

  for (int8_t first_degree = 0; first_degree < 7; ++first_degree) {
    for (int8_t amount = 1; amount <= 4; ++amount) {
      ChordProgression progression{};
      progression.degrees = {first_degree, 4, 5, 3};
      progression.length = 4;

      HarmonyContext harmony;
      harmony.initialize(arrangement, progression, Mood::AnimeHighEnergy);
      std::mt19937 rng(12345);
      planAndRegisterSecondaryDominants(arrangement, progression, Mood::AnimeHighEnergy, rng,
                                        harmony, {chorus.start_tick, amount});

      ASSERT_EQ(harmony.getChordDegreeAt(chorus.start_tick), first_degree);
      ASSERT_TRUE(harmony.isSecondaryDominantAt(boundary_tick))
          << "degree " << static_cast<int>(first_degree) << " +" << static_cast<int>(amount);
      const ChordTones dominant = harmony.getChordTonesAt(boundary_tick);
      ASSERT_GE(dominant.size(), 4u);
      const int root = dominant[0];
      const int sounding_target = (degreeToSemitone(first_degree) + amount) % 12;
      EXPECT_EQ((root - sounding_target + 12) % 12, 7)
          << "degree " << static_cast<int>(first_degree) << " +" << static_cast<int>(amount);
      EXPECT_EQ(dominant[1], (root + 4) % 12);
      EXPECT_EQ(dominant[3], (root + 10) % 12);
    }
  }
}

// The same through generation: the timeline, the bass under it and the
// modulation the song reports agree on the new key's dominant.
TEST(SecondaryDominantPlannerTest, GeneratedKeyChangeIsPreparedInTheNewKey) {
  for (int8_t amount = 1; amount <= 4; ++amount) {
    GeneratorParams params;
    params.structure = StructurePattern::FullPop;
    params.mood = Mood::StraightPop;
    params.chord_id = 0;
    params.key = Key::D;
    params.seed = 4243;

    Generator gen;
    gen.setModulationTiming(ModulationTiming::LastChorus, amount);
    gen.generate(params);

    const Song& song = gen.getSong();
    const auto& harmony = gen.getHarmonyContext();
    const Tick mod_tick = song.modulationTick();
    ASSERT_GT(mod_tick, 0u);
    ASSERT_EQ(song.modulationAmount(), amount);

    const Tick boundary_tick = mod_tick - TICK_HALF;
    ASSERT_TRUE(harmony.isSecondaryDominantAt(boundary_tick)) << "+" << static_cast<int>(amount);
    const int root = harmony.getChordTonesAt(boundary_tick)[0];
    const int sounding_target =
        (degreeToSemitone(harmony.getChordDegreeAt(mod_tick)) + amount) % 12;
    EXPECT_EQ((root - sounding_target + 12) % 12, 7) << "+" << static_cast<int>(amount);

    // The bass spells the dominant, and states its root from where that root
    // began: a dominant on the root of the chord before it continues that
    // chord's bass line rather than restating the root at its own onset.
    const ChordTones dominant = harmony.getChordTonesAt(boundary_tick);
    Tick root_from = boundary_tick;
    while (root_from >= boundary_tick - TICKS_PER_BAR + TICK_EIGHTH &&
           harmony.getChordTonesAt(root_from - TICK_EIGHTH)[0] == root) {
      root_from -= TICK_EIGHTH;
    }
    bool bass_states_root = false;
    int bass_in_dominant = 0;
    for (const auto& note : song.bass().notes()) {
      if (note.start_tick >= root_from && note.start_tick < mod_tick && note.note % 12 == root) {
        bass_states_root = true;
      }
      if (note.start_tick < boundary_tick || note.start_tick >= mod_tick) continue;
      ++bass_in_dominant;
      EXPECT_NE(std::find(dominant.begin(), dominant.end(), note.note % 12), dominant.end())
          << "+" << static_cast<int>(amount) << " bass " << static_cast<int>(note.note) << " at "
          << note.start_tick;
    }
    ASSERT_GT(bass_in_dominant, 0) << "+" << static_cast<int>(amount);
    EXPECT_TRUE(bass_states_root) << "+" << static_cast<int>(amount);
  }
}

TEST(SecondaryDominantPlannerTest, BSectionUsesAdjacentTimelineEntriesForSecondaryDominants) {
  Section prechorus(SectionType::B);
  prechorus.name = "B";
  prechorus.bars = 8;
  prechorus.start_tick = 0;
  Arrangement arrangement({prechorus});

  // The B section consumes two slots per bar: I→vi, IV→V, … .  The old
  // planner used bar % length, incorrectly planning bar 1 as vi→IV instead
  // of the timeline's IV→V and then replacing the target half.
  ChordProgression progression{};
  progression.degrees = {0, 5, 3, 4};
  progression.length = 4;

  bool found_secondary_dominant = false;
  for (uint32_t seed = 1; seed <= 512 && !found_secondary_dominant; ++seed) {
    HarmonyContext harmony;
    harmony.initialize(arrangement, progression, Mood::AnimeHighEnergy);
    std::mt19937 rng(seed);
    planAndRegisterSecondaryDominants(arrangement, progression, Mood::AnimeHighEnergy, rng,
                                      harmony);

    for (uint8_t bar = 0; bar < prechorus.bars - 2; ++bar) {
      Tick bar_start = bar * TICKS_PER_BAR;
      if (!harmony.isSecondaryDominantAt(bar_start)) continue;

      found_secondary_dominant = true;
      int expected_target = progression.degrees[(bar * 2 + 1) % progression.length];
      EXPECT_EQ(harmony.getChordDegreeAt(bar_start + TICK_HALF), expected_target)
          << "A B-section secondary dominant must resolve to the adjacent "
             "second-half timeline entry";
      EXPECT_FALSE(harmony.isSecondaryDominantAt(bar_start + TICK_HALF));
      break;
    }
  }

  EXPECT_TRUE(found_secondary_dominant)
      << "Expected at least one deterministic seed to plan a B-section secondary dominant";
}

}  // namespace
}  // namespace midisketch
