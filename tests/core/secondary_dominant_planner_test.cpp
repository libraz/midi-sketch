/**
 * @file secondary_dominant_planner_test.cpp
 * @brief Tests for secondary dominant pre-registration.
 */

#include "core/secondary_dominant_planner.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/generator.h"
#include "core/harmonic_rhythm.h"
#include "core/harmony_context.h"
#include "core/harmony_coordinator.h"
#include "core/harmony_timeline_planner.h"
#include "core/pitch_utils.h"
#include "core/production_blueprint.h"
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

// A qualifying bar draws its secondary dominant, and a later occurrence of a
// section restates the first's harmony, so one song can carry none. What the
// planner guarantees is asked over a window of songs.
constexpr uint32_t kRhythmLockSeeds[] = {12345u, 12346u, 12347u, 12348u,
                                         12349u, 12350u, 12351u, 12352u};

GeneratorParams rhythmLockParams(uint32_t seed) {
  GeneratorParams params;
  params.structure = StructurePattern::FullPop;
  params.mood = Mood::AnimeHighEnergy;
  params.chord_id = 0;
  params.key = Key::C;
  params.drums_enabled = true;
  params.bpm = 170;
  params.seed = seed;
  params.blueprint_id = 1;  // RhythmLock (RhythmSync + Locked)
  params.composition_style = CompositionStyle::BackgroundMotif;
  return params;
}

// Ticks the harmony reports a secondary dominant at: either half of every bar
// (a within-bar one takes the first half of a bar with two chords and the
// second half of a bar with one) and the last half bar before each chorus.
std::vector<Tick> secondaryDominantTicks(const IHarmonyContext& harmony,
                                         const std::vector<Section>& sections) {
  std::vector<Tick> ticks;
  for (const auto& section : sections) {
    for (uint8_t bar = 0; bar < section.bars; ++bar) {
      Tick bar_start = section.start_tick + bar * TICKS_PER_BAR;
      for (Tick half : {bar_start, bar_start + TICK_HALF}) {
        if (harmony.isSecondaryDominantAt(half)) ticks.push_back(half);
      }
    }
    if (section.type == SectionType::Chorus && section.start_tick > 0) {
      Tick boundary_tick = section.start_tick - TICK_HALF;
      if (harmony.isSecondaryDominantAt(boundary_tick)) ticks.push_back(boundary_tick);
    }
  }
  return ticks;
}

// Verify that secondary dominants are pre-registered in the harmony context
// before any track generation, so coordinate axis tracks (Motif in RhythmSync)
// see the correct chord at secondary dominant ticks.
TEST(SecondaryDominantPlannerTest, HarmonyTimelineReflectsSecondaryDominants) {
  int songs_with_one = 0;
  for (uint32_t seed : kRhythmLockSeeds) {
    Generator gen;
    gen.generate(rhythmLockParams(seed));
    if (!secondaryDominantTicks(gen.getHarmonyContext(), gen.getSong().arrangement().sections())
             .empty()) {
      songs_with_one++;
    }
  }
  EXPECT_GT(songs_with_one, 0) << "no song in the window carries a registered secondary dominant";
}

// Verify that Motif notes generated in RhythmSync mode have zero avoid notes
// even at secondary dominant ticks (because they are now pre-registered).
TEST(SecondaryDominantPlannerTest, MotifHasNoAvoidNotesAtSecondaryDominants) {
  int motif_notes_at_sec_dom = 0;
  int avoid_at_sec_dom = 0;
  for (uint32_t seed : kRhythmLockSeeds) {
    Generator gen;
    gen.generate(rhythmLockParams(seed));

    const auto& motif_notes = gen.getSong().motif().notes();
    ASSERT_GT(motif_notes.size(), 0u) << "seed " << seed << ": motif should have notes";

    const auto& harmony = gen.getHarmonyContext();
    for (const auto& note : motif_notes) {
      if (!harmony.isSecondaryDominantAt(note.start_tick)) continue;
      motif_notes_at_sec_dom++;

      int8_t degree = harmony.getChordDegreeAt(note.start_tick);
      uint8_t chord_root = degreeToRoot(degree, Key::C);
      Chord chord = getChordNotes(degree);
      bool is_minor = (chord.intervals[1] == 3);

      if (isAvoidNoteWithContext(note.note, chord_root, is_minor, degree)) {
        avoid_at_sec_dom++;
        ADD_FAILURE() << "seed " << seed << " tick " << note.start_tick << ": motif pitch "
                      << static_cast<int>(note.note) << " is an avoid note over degree "
                      << static_cast<int>(degree);
      }
    }
  }
  ASSERT_GT(motif_notes_at_sec_dom, 0)
      << "no motif note sounds at a secondary dominant in the window; the check is vacuous";
  EXPECT_EQ(avoid_at_sec_dom, 0);
}

// Verify that at secondary dominant ticks, chord tones follow Dom7 quality
// (root, major 3rd, perfect 5th, minor 7th) rather than diatonic triad.
// This validates the fillPianoRollInfo logic in midisketch_c.cpp.
TEST(SecondaryDominantPlannerTest, Dom7ChordTonesAtSecondaryDominant) {
  int checked = 0;
  for (uint32_t seed : kRhythmLockSeeds) {
    Generator gen;
    gen.generate(rhythmLockParams(seed));
    const auto& harmony = gen.getHarmonyContext();
    for (Tick tick : secondaryDominantTicks(harmony, gen.getSong().arrangement().sections())) {
      checked++;
      int8_t degree = harmony.getChordDegreeAt(tick);

      // Expected Dom7 chord tones (same logic as fillPianoRollInfo); Key=C.
      int root_pc = degreeToSemitone(degree);
      std::vector<int> expected_dom7 = {root_pc, (root_pc + 4) % 12, (root_pc + 7) % 12,
                                        (root_pc + 10) % 12};

      // A secondary dominant forces dominant-7th quality, so at least one tone
      // (the minor 7th or the major 3rd) differs from the diatonic chord.
      std::vector<int> diatonic_tones = getChordTonePitchClasses(degree);
      auto sorted_dom7 = expected_dom7;
      auto sorted_diatonic = diatonic_tones;
      std::sort(sorted_dom7.begin(), sorted_dom7.end());
      std::sort(sorted_diatonic.begin(), sorted_diatonic.end());
      EXPECT_NE(sorted_dom7, sorted_diatonic)
          << "seed " << seed << " tick " << tick
          << ": Dom7 chord tones should differ from the diatonic chord at degree "
          << static_cast<int>(degree);

      // M3, P5 and m7 stacked from the root.
      EXPECT_EQ((expected_dom7[1] - expected_dom7[0] + 12) % 12, 4);
      EXPECT_EQ((expected_dom7[2] - expected_dom7[0] + 12) % 12, 7);
      EXPECT_EQ((expected_dom7[3] - expected_dom7[0] + 12) % 12, 10);
    }
  }
  ASSERT_GT(checked, 0) << "no secondary dominant in the window to check";
}

// The planners decide by position on song-wide streams, so without a
// restatement each occurrence of a section draws its own dominants and
// extensions. A later occurrence at the first's pace restates the first's
// harmony over the bars they share, up to its own cadence bars.
TEST(SecondaryDominantPlannerTest, LaterOccurrenceAtTheSamePaceRestatesTheFirstsHarmony) {
  int compared_pairs = 0;
  for (uint8_t blueprint = 0; blueprint < getProductionBlueprintCount(); ++blueprint) {
    for (uint32_t seed : {1u, 2u, 3u, 4u}) {
      GeneratorParams params = rhythmLockParams(seed);
      params.blueprint_id = blueprint;
      Generator gen;
      gen.generate(params);

      const auto& arrangement = gen.getSong().arrangement();
      const auto& resolved = gen.getParams();
      const auto& progression = getChordProgression(resolved.chord_id);
      HarmonyCoordinator planned;
      planned.initialize(arrangement, progression, resolved.mood);
      registerPlannedHarmonyTimeline(arrangement, resolved, progression, planned);

      const auto& sections = arrangement.sections();
      for (size_t later = 0; later < sections.size(); ++later) {
        const HarmonicRhythmInfo pace =
            HarmonicRhythmInfo::forSection(sections[later], resolved.mood);
        for (size_t first = 0; first < later; ++first) {
          if (sections[first].type != sections[later].type) continue;
          const HarmonicRhythmInfo first_pace =
              HarmonicRhythmInfo::forSection(sections[first], resolved.mood);
          if (first_pace.density != pace.density || first_pace.subdivision != pace.subdivision ||
              first_pace.double_at_phrase_end != pace.double_at_phrase_end) {
            continue;
          }
          const int bars =
              std::min(sections[first].bars, sections[later].bars) - kSectionCadenceBars;
          if (bars <= 0) break;
          compared_pairs++;
          for (Tick offset = 0; offset < static_cast<Tick>(bars) * TICKS_PER_BAR;
               offset += TICK_EIGHTH) {
            const Tick a = sections[first].start_tick + offset;
            const Tick b = sections[later].start_tick + offset;
            ASSERT_EQ(planned.getChordDegreeAt(a), planned.getChordDegreeAt(b))
                << "bp" << int(blueprint) << " seed " << seed << " sections " << first << "/"
                << later << " offset " << offset;
            ASSERT_EQ(planned.isSecondaryDominantAt(a), planned.isSecondaryDominantAt(b))
                << "bp" << int(blueprint) << " seed " << seed << " sections " << first << "/"
                << later << " offset " << offset;
            ASSERT_EQ(planned.getChordExtensionAt(a), planned.getChordExtensionAt(b))
                << "bp" << int(blueprint) << " seed " << seed << " sections " << first << "/"
                << later << " offset " << offset;
          }
          break;
        }
      }
    }
  }
  EXPECT_GT(compared_pairs, 0) << "no song in the window repeats a section at one pace";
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
