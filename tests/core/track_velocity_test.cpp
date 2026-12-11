/**
 * @file track_velocity_test.cpp
 * @brief Every note carries its track's fixed velocity.
 */

#include "core/track_velocity.h"

#include <gtest/gtest.h>

#include <utility>

#include "core/generator.h"
#include "core/preset_data.h"

namespace midisketch {
namespace {

uint8_t expectedVelocity(TrackRole role, const NoteEvent& note) {
  return role == TrackRole::Drums ? drumVelocity(note.note) : trackVelocity(role);
}

TEST(TrackVelocityTest, EveryGeneratedNoteCarriesItsTracksConstant) {
  const Mood moods[] = {Mood::StraightPop, Mood::IdolPop, Mood::Ballad, Mood::EnergeticDance};
  const GenerationParadigm paradigms[] = {GenerationParadigm::Traditional,
                                          GenerationParadigm::MelodyDriven,
                                          GenerationParadigm::RhythmSync};
  size_t notes_checked = 0;
  for (Mood mood : moods) {
    for (GenerationParadigm paradigm : paradigms) {
      GeneratorParams params{};
      params.structure = StructurePattern::FullPop;
      params.mood = mood;
      params.paradigm = paradigm;
      params.seed = 4242;
      params.arpeggio_enabled = true;
      params.guitar_enabled = true;
      params.call_enabled = true;
      params.humanize = true;

      Generator gen;
      gen.generate(params);
      const Song& song = gen.getSong();
      for (size_t index = 0; index < kTrackCount; ++index) {
        const TrackRole role = static_cast<TrackRole>(index);
        for (const NoteEvent& note : song.track(role).notes()) {
          ASSERT_EQ(note.velocity, expectedVelocity(role, note))
              << "role " << index << " mood " << static_cast<int>(mood) << " paradigm "
              << static_cast<int>(paradigm) << " tick " << note.start_tick << " pitch "
              << static_cast<int>(note.note);
          ++notes_checked;
        }
      }
    }
  }
  EXPECT_GT(notes_checked, 0u);
}

TEST(TrackVelocityTest, DrumVelocityHasAnEntryPerKitPiece) {
  const std::pair<uint8_t, uint8_t> pieces[] = {{36, 88}, {37, 56}, {38, 95}, {39, 96}, {42, 40},
                                                {44, 57}, {45, 75}, {46, 75}, {47, 75}, {49, 106},
                                                {50, 75}, {51, 75}, {54, 91}, {82, 53}};
  for (const auto& [piece, velocity] : pieces) {
    EXPECT_EQ(drumVelocity(piece), velocity) << "piece " << static_cast<int>(piece);
  }
}

}  // namespace
}  // namespace midisketch
