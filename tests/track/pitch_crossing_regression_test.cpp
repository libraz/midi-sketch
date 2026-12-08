/**
 * @file pitch_crossing_regression_test.cpp
 * @brief Accompaniment must not sound above the vocal it overlaps.
 *
 * Mirrors scripts/check_pitch_crossing.py: Motif, Aux, Chord, Arpeggio and
 * Guitar notes that temporally overlap a vocal note stay at or below it. The
 * motif is held to this only where motifKeepsUnderVocal() says so: under
 * RhythmSync it is the axis the vocal is written against and keeps the
 * register it was written in.
 *
 * Seeds kept from past violations:
 * - RhythmLock (BP1) seed 10: a pinched search range raised a pitch over the vocal.
 * - IdolStandard (BP4) seed 8: the aux monotony tracker raised A4 to C5 over
 *   an A4 vocal under a section-level ceiling.
 */

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/preset_data.h"
#include "core/section_types.h"
#include "core/types.h"
#include "midisketch.h"

namespace midisketch {
namespace {

struct Crossing {
  std::string track;
  Tick tick;
  uint8_t pitch;
  uint8_t vocal_pitch;
};

// Collect accompaniment notes sounding above a temporally overlapping vocal
// note (threshold 0, same criterion as scripts/check_pitch_crossing.py). The
// motif is included only when it is voiced under the vocal.
std::vector<Crossing> findCrossings(const Song& song, bool motif_keeps_under_vocal) {
  std::vector<Crossing> crossings;
  const auto& vocal_notes = song.vocal().notes();

  const std::pair<const MidiTrack*, const char*> tracks[] = {
      {&song.motif(), "Motif"},       {&song.aux(), "Aux"},       {&song.chord(), "Chord"},
      {&song.arpeggio(), "Arpeggio"}, {&song.guitar(), "Guitar"},
  };

  for (const auto& [track, name] : tracks) {
    if (track == &song.motif() && !motif_keeps_under_vocal) continue;
    for (const auto& note : track->notes()) {
      Tick note_end = note.start_tick + note.duration;
      for (const auto& v_note : vocal_notes) {
        Tick v_end = v_note.start_tick + v_note.duration;
        if (note.start_tick < v_end && note_end > v_note.start_tick && note.note > v_note.note) {
          crossings.push_back({name, note.start_tick, note.note, v_note.note});
          break;
        }
      }
    }
  }
  return crossings;
}

std::string describeCrossings(const std::vector<Crossing>& crossings) {
  std::string out;
  for (const auto& c : crossings) {
    out += c.track + " tick " + std::to_string(c.tick) + " pitch " + std::to_string(c.pitch) +
           " above vocal " + std::to_string(c.vocal_pitch) + "\n";
  }
  return out;
}

// With no vocal or no chord notes there is nothing to cross, so the check must
// be given a song that has both.
void expectNoCrossings(const MidiSketch& sketch, const std::string& label) {
  const Song& song = sketch.getSong();
  ASSERT_FALSE(song.vocal().notes().empty()) << label << ": the vocal is empty";
  ASSERT_FALSE(song.chord().notes().empty()) << label << ": the chord track is empty";
  const auto crossings = findCrossings(song, motifKeepsUnderVocal(sketch.getParams().paradigm));
  EXPECT_TRUE(crossings.empty()) << label << "\n" << describeCrossings(crossings);
}

class PitchCrossingRegressionTest : public ::testing::Test {
 protected:
  void generateSong(uint32_t seed, uint8_t style, uint8_t chord, uint8_t blueprint) {
    SongConfig config = createDefaultSongConfig(style);
    config.seed = seed;
    config.chord_progression_id = chord;
    config.blueprint_id = blueprint;
    sketch_.generateFromConfig(config);
  }

  MidiSketch sketch_;
};

// RhythmLock writes the vocal against its riff, so the riff is the one track
// not held under the vocal; everything voiced after it still is.
TEST_F(PitchCrossingRegressionTest, RhythmLockKeepsEveryTrackButItsAxisRiffAtOrBelowVocal) {
  generateSong(/*seed=*/10, /*style=*/0, /*chord=*/0, /*blueprint=*/1);
  ASSERT_FALSE(motifKeepsUnderVocal(sketch_.getParams().paradigm));
  expectNoCrossings(sketch_, "blueprint=1 seed=10");
}

// IdolStandard aux regression: monotony tracker raised aux above a locally
// lower vocal note (section-level ceiling only).
TEST_F(PitchCrossingRegressionTest, IdolStandardAuxStaysAtOrBelowVocal) {
  generateSong(/*seed=*/8, /*style=*/0, /*chord=*/0, /*blueprint=*/4);
  expectNoCrossings(sketch_, "blueprint=4 seed=8");
}

// Broader safety net across the blueprints that dominated the residual
// violations (RhythmSync BP1/5/7, MelodyDriven BP2/4) and the seeds that
// reproduced them. The MelodyDriven ones carry a motif that is held under the vocal.
TEST_F(PitchCrossingRegressionTest, NoCrossingsAcrossProblemBlueprints) {
  constexpr uint32_t kSeeds[] = {1, 4, 6, 7, 10};
  constexpr uint8_t kBlueprints[] = {1, 2, 4, 5, 7};

  for (uint8_t blueprint : kBlueprints) {
    for (uint32_t seed : kSeeds) {
      generateSong(seed, /*style=*/0, /*chord=*/0, blueprint);
      expectNoCrossings(sketch_,
                        "blueprint=" + std::to_string(blueprint) + " seed=" + std::to_string(seed));
    }
  }
}

}  // namespace
}  // namespace midisketch
