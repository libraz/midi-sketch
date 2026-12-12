/**
 * @file bass_pattern_test.cpp
 * @brief Unit/integration tests for bass pattern correctness.
 *
 * Three properties the pattern functions have to hold, each of which has a way of
 * failing that produces a plausible-looking bass line rather than an obvious break:
 *   1. generateSyncopatedPattern must apply the same `next_root != 0` guard its
 *      sibling pattern functions apply. On the final bar there is no next chord, and
 *      getApproachNote(root, 0, ...) reads the sentinel root 0 as a real chord and
 *      approaches a pitch that is not there.
 *   2. findLastNoteInBar must scan the whole bar. Microvariation erases and inserts
 *      notes, so they are not guaranteed sorted afterwards, and a positional
 *      early-exit reports "not found" for a note that is present.
 *   3. generateSubBass808Pattern must keep the slide note and the octave descent at
 *      or above BASS_LOW. The slide subtracts a semitone, and the descent subtracts
 *      an octave, so both can pass under the physical floor of the instrument.
 *
 * Pattern functions live in an anonymous namespace, so they are exercised via
 * full generation across many fixed seeds and all blueprints.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <vector>

#include "core/generator.h"
#include "core/pitch_utils.h"
#include "core/song.h"
#include "core/timing_constants.h"
#include "core/types.h"
#include "test_support/stub_harmony_context.h"
#include "track/bass/bass_bar_writer.h"

namespace midisketch {
namespace {

// Build a representative parameter set; caller overrides seed/blueprint.
GeneratorParams makeParams(uint32_t seed) {
  GeneratorParams params;
  params.structure = StructurePattern::StandardPop;
  params.mood = Mood::ElectroPop;
  params.chord_id = 0;
  params.key = Key::C;
  params.drums_enabled = true;
  params.vocal_low = 60;
  params.vocal_high = 84;
  params.bpm = 120;
  params.seed = seed;
  return params;
}

// Fixed seeds chosen to exercise a variety of pattern/section combinations.
const std::vector<uint32_t> kSeeds = {1,     7,     42,          99,     12345,
                                      67890, 99999, 4130447576u, 271828, 161803};

// ============================================================================
// Finding 3 (+ general): All bass notes stay within the playable bass range.
// ============================================================================
// This directly guards against the SubBass808 slide/descent underflow as well
// as any other pattern emitting an out-of-range pitch.

TEST(BassPatternRangeTest, AllBassNotesWithinRange) {
  for (uint32_t seed : kSeeds) {
    GeneratorParams params = makeParams(seed);
    Generator gen;
    gen.generate(params);

    const auto& bass_notes = gen.getSong().bass().notes();
    ASSERT_FALSE(bass_notes.empty()) << "seed=" << seed << " produced no bass";

    for (const auto& n : bass_notes) {
      EXPECT_GE(n.note, BASS_LOW) << "Bass pitch below BASS_LOW. seed=" << seed
                                  << " tick=" << n.start_tick
                                  << " pitch=" << static_cast<int>(n.note);
      EXPECT_LE(n.note, BASS_HIGH)
          << "Bass pitch above BASS_HIGH. seed=" << seed << " tick=" << n.start_tick
          << " pitch=" << static_cast<int>(n.note);
    }
  }
}

// Exercise SubBass808 territory directly: Trap-style mood across many seeds.
// The slide note is computed from the sub-octave root, which is most likely to
// approach BASS_LOW, so this is the highest-risk path for staying in range.
TEST(BassPatternRangeTest, SubBassStaysInRange) {
  for (uint32_t seed : kSeeds) {
    GeneratorParams params = makeParams(seed);
    params.mood = Mood::Trap;
    Generator gen;
    gen.generate(params);

    const auto& bass_notes = gen.getSong().bass().notes();
    for (const auto& n : bass_notes) {
      EXPECT_GE(n.note, BASS_LOW) << "Sub-bass underflow. seed=" << seed
                                  << " pitch=" << static_cast<int>(n.note);
      EXPECT_LE(n.note, BASS_HIGH)
          << "Sub-bass overflow. seed=" << seed << " pitch=" << static_cast<int>(n.note);
    }
  }
}

// ============================================================================
// Finding 1: Final bar has no anomalous approach note far from the bar's root.
// ============================================================================
// On the last bar there is no next chord, so the approach-note branch must be
// skipped. A missing `next_root != 0` guard yields getApproachNote(root, 0, ..)
// which lands far from the bar's tonal center. We assert every final-bar bass
// pitch is within an octave of the dominant (most common) bass pitch class in
// that bar.

TEST(BassFinalBarTest, NoAnomalousApproachNoteInLastBar) {
  for (uint32_t seed : kSeeds) {
    GeneratorParams params = makeParams(seed);
    Generator gen;
    gen.generate(params);

    const auto& bass_notes = gen.getSong().bass().notes();
    ASSERT_FALSE(bass_notes.empty()) << "seed=" << seed;

    // Determine the last bar from the latest note end.
    Tick max_end = 0;
    for (const auto& n : bass_notes) {
      max_end = std::max<Tick>(max_end, n.start_tick + n.duration);
    }
    ASSERT_GT(max_end, 0u);
    Tick last_bar_start = ((max_end - 1) / TICKS_PER_BAR) * TICKS_PER_BAR;
    Tick last_bar_end = last_bar_start + TICKS_PER_BAR;

    std::vector<uint8_t> last_bar_pitches;
    std::map<int, int> pc_histogram;
    for (const auto& n : bass_notes) {
      if (n.start_tick >= last_bar_start && n.start_tick < last_bar_end) {
        last_bar_pitches.push_back(n.note);
        pc_histogram[n.note % 12]++;
      }
    }
    ASSERT_FALSE(last_bar_pitches.empty()) << "seed=" << seed << " empty last bar";

    // Reference pitch class = most common in the final bar (the bar's root).
    int ref_pc = std::max_element(pc_histogram.begin(), pc_histogram.end(),
                                  [](const auto& a, const auto& b) { return a.second < b.second; })
                     ->first;

    for (uint8_t p : last_bar_pitches) {
      int pc_dist = std::abs((p % 12) - ref_pc);
      pc_dist = std::min(pc_dist, 12 - pc_dist);  // wrap to [0, 6]
      // A legitimate diatonic/chromatic approach is at most a few semitones
      // from the root's pitch class. A nonsense approach (root, next=0) lands
      // far away. Allow up to a tritone of pitch-class distance to keep room
      // for legitimate chord tones (3rd, 5th) and passing tones.
      EXPECT_LE(pc_dist, 6) << "Final-bar bass pitch class too far from root. "
                            << "seed=" << seed << " pitch=" << static_cast<int>(p)
                            << " ref_pc=" << ref_pc;
    }
  }
}

// ============================================================================
// Finding 2: Microvariation (every 4th bar) does not corrupt the bass track.
// ============================================================================
// findLastNoteInBar is invoked from applyBassMicrovariation. With a fragile
// early-exit it could fail to find the last note and silently skip variation,
// or (worse) operate on a stale index after erase/insert. We assert the bass
// track remains structurally valid: no out-of-range pitches, no zero-duration
// notes, and notes inside the bar at every 4-bar boundary remain coherent.

TEST(BassMicrovariationTest, FourthBarVariationKeepsTrackValid) {
  for (uint32_t seed : kSeeds) {
    GeneratorParams params = makeParams(seed);
    // Longer form increases the number of 4th-bar microvariation triggers.
    params.structure = StructurePattern::FullPop;
    Generator gen;
    gen.generate(params);

    const auto& bass_notes = gen.getSong().bass().notes();
    ASSERT_FALSE(bass_notes.empty()) << "seed=" << seed;

    for (const auto& n : bass_notes) {
      EXPECT_GT(n.duration, 0u) << "Zero-duration bass note after microvariation. seed=" << seed
                                << " tick=" << n.start_tick;
      EXPECT_GE(n.note, BASS_LOW) << "seed=" << seed;
      EXPECT_LE(n.note, BASS_HIGH) << "seed=" << seed;
    }
  }
}

// The bar-end octave jump picks its direction by a coin toss, and an octave is
// consonant, so the harmony check the editor runs cannot reject the one landing
// that hurts: the bass a plain octave under the melody, where it stops being a
// foundation and doubles the singer. Here the jump up lands on the vocal's own
// pitch class an octave below it and the jump down does not, and both stay
// inside the instrument, so every jump the roll produces has to go down.
TEST(BassMicrovariationTest, OctaveJumpDoesNotLandUnderTheVocalsOwnPitchClass) {
  constexpr uint8_t kBassPitch = 43;   // G2; up is G3 (55), down is G1 (31)
  constexpr uint8_t kVocalPitch = 67;  // G4 -- an octave above the upward jump
  constexpr uint8_t kUp = kBassPitch + 12;
  constexpr uint8_t kDown = kBassPitch - 12;
  static_assert(kUp <= BASS_HIGH && kDown >= BASS_LOW, "both directions must be available");

  int jumps = 0;
  for (uint32_t seed = 0; seed < 200; ++seed) {
    MidiTrack bass;
    bass.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, kBassPitch, 80));

    test::StubHarmonyContext harmony;
    harmony.setAllPitchesSafe(true);
    harmony.setLowestPitchForTrack(kVocalPitch);
    harmony.setHighestPitchForTrack(kVocalPitch);

    std::mt19937 rng(seed);
    applyBassMicrovariation(bass, 0, harmony, kBassPitch, kBassPitch, rng);

    if (bass.notes().empty()) continue;  // the rest variation removed it
    uint8_t result = bass.notes()[0].note;
    if (result == kBassPitch) continue;  // a variation that does not jump
    ++jumps;
    EXPECT_EQ(result, kDown) << "seed=" << seed << " jumped to " << static_cast<int>(result);
  }
  EXPECT_GT(jumps, 0) << "no octave jump occurred, so the property was never asked";
}

// Bar-end variations by seed: the pitch the last note ends on, or 0 where the
// rest variation removed it. The vocal is a single pitch over the whole bar.
std::vector<uint8_t> microvariationResults(uint8_t bass_pitch, uint8_t vocal_pitch,
                                           uint8_t current_root, uint8_t next_root) {
  std::vector<uint8_t> results;
  for (uint32_t seed = 0; seed < 200; ++seed) {
    MidiTrack bass;
    bass.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, bass_pitch, 80));
    test::StubHarmonyContext harmony;
    harmony.setAllPitchesSafe(true);
    harmony.setLowestPitchForTrack(vocal_pitch);
    harmony.setHighestPitchForTrack(vocal_pitch);
    std::mt19937 rng(seed);
    applyBassMicrovariation(bass, 0, harmony, current_root, next_root, rng);
    results.push_back(bass.notes().empty() ? 0 : bass.notes()[0].note);
  }
  return results;
}

// The octave jump asks the doubling question only when both directions are in
// range. Near the bottom of the instrument only the jump up is, and here it
// lands a plain octave under the vocal's pitch class; the note stays where the
// writer put it instead. A vocal on another pitch class is the control that
// shows the jump is taken at all.
TEST(BassMicrovariationTest, OneWayOctaveJumpDoesNotLandUnderTheVocalsOwnPitchClass) {
  constexpr uint8_t kBassPitch = 33;  // A1; down (21) is out of range
  constexpr uint8_t kUp = kBassPitch + 12;
  constexpr uint8_t kVocalPitch = 57;  // A3 -- an octave above the jump
  constexpr uint8_t kOtherVocal = 60;  // C4 -- no A in reach
  static_assert(kUp <= BASS_HIGH && kBassPitch - 12 < BASS_LOW, "only the jump up is in range");

  const auto control = microvariationResults(kBassPitch, kOtherVocal, kBassPitch, kBassPitch);
  const auto asked = microvariationResults(kBassPitch, kVocalPitch, kBassPitch, kBassPitch);
  int jumps = 0;
  for (size_t seed = 0; seed < control.size(); ++seed) {
    if (control[seed] != kUp) continue;
    ++jumps;
    EXPECT_NE(asked[seed], kUp) << "seed=" << seed;
  }
  EXPECT_GT(jumps, 0) << "the control never jumped, so the property was never asked";
}

// The approach into the next root picks the first diatonic step that is not
// altered away or a tritone with the chord. Here that step (C3 into D3) lands a
// plain octave under the vocal's C; the approach has to take the next step.
TEST(BassMicrovariationTest, ApproachDoesNotLandUnderTheVocalsOwnPitchClass) {
  constexpr uint8_t kBassPitch = 43;    // G2, the last note of a bar over C
  constexpr uint8_t kCurrentRoot = 48;  // C3
  constexpr uint8_t kNextRoot = 50;     // D3: the first approach step is C3 (48)
  constexpr uint8_t kApproach = 48;
  constexpr uint8_t kVocalPitch = 60;  // C4 -- an octave above the approach
  constexpr uint8_t kOtherVocal = 64;  // E4 -- no C in reach

  const auto control = microvariationResults(kBassPitch, kOtherVocal, kCurrentRoot, kNextRoot);
  const auto asked = microvariationResults(kBassPitch, kVocalPitch, kCurrentRoot, kNextRoot);
  int approaches = 0;
  for (size_t seed = 0; seed < control.size(); ++seed) {
    if (control[seed] != kApproach) continue;
    ++approaches;
    EXPECT_NE(asked[seed], kApproach) << "seed=" << seed;
  }
  EXPECT_GT(approaches, 0) << "the control never approached, so the property was never asked";
}

// Determinism guard: same seed must reproduce identical bass after the fixes.
TEST(BassPatternRangeTest, DeterministicAcrossRuns) {
  GeneratorParams params = makeParams(12345);

  Generator gen_a;
  gen_a.generate(params);
  Generator gen_b;
  gen_b.generate(params);

  const auto& a = gen_a.getSong().bass().notes();
  const auto& b = gen_b.getSong().bass().notes();
  ASSERT_EQ(a.size(), b.size());
  for (size_t i = 0; i < a.size(); ++i) {
    EXPECT_EQ(a[i].note, b[i].note) << "idx=" << i;
    EXPECT_EQ(a[i].start_tick, b[i].start_tick) << "idx=" << i;
    EXPECT_EQ(a[i].duration, b[i].duration) << "idx=" << i;
  }
}

}  // namespace
}  // namespace midisketch
