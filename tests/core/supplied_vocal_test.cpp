/**
 * @file supplied_vocal_test.cpp
 * @brief A vocal handed in by the caller comes back from the accompaniment pass as it went in.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <tuple>
#include <vector>

#include "core/pitch_utils.h"
#include "core/preset_data.h"
#include "core/rhythm_sync_lead.h"
#include "midisketch.h"
#include "test_helpers/note_event_test_helper.h"

namespace midisketch {
namespace {

using NoteKey = std::tuple<Tick, uint8_t, Tick>;

std::vector<NoteKey> keysOf(const std::vector<NoteEvent>& notes) {
  std::vector<NoteKey> keys;
  keys.reserve(notes.size());
  for (const auto& note : notes) keys.emplace_back(note.start_tick, note.note, note.duration);
  std::sort(keys.begin(), keys.end());
  return keys;
}

/// The vocal as it sounds, which is the space a caller reads and supplies it in.
std::vector<NoteEvent> soundingVocal(const MidiSketch& sketch) {
  std::vector<NoteEvent> notes = sketch.getSong().vocal().notes();
  for (auto& note : notes) {
    note.note = transposeAndModulate(note.note, sketch.getParams().key,
                                     sketch.getSong().modulationAt(note.start_tick));
  }
  return notes;
}

/// What the studio's editor sends back: onset, length and pitch, every velocity 100.
std::vector<NoteEvent> asEdited(const std::vector<NoteEvent>& notes) {
  std::vector<NoteEvent> edited;
  edited.reserve(notes.size());
  for (const auto& note : notes) {
    edited.push_back(NoteEventTestHelper::create(note.start_tick, note.duration, note.note, 100));
  }
  return edited;
}

/// The RhythmSync lead setting (vocaloid-drive on RhythmLock) and a Traditional song.
SongConfig rhythmSyncLeadConfig() {
  SongConfig config = createDefaultSongConfig(14);
  config.blueprint_id = 1;
  config.seed = 4242;
  return config;
}

SongConfig traditionalConfig() {
  SongConfig config = createDefaultSongConfig(0);
  config.blueprint_id = 0;
  config.seed = 4242;
  return config;
}

std::vector<NoteEvent> accompanied(const SongConfig& config, const std::vector<NoteEvent>& vocal) {
  MidiSketch sketch;
  EXPECT_TRUE(sketch.setVocalNotes(config, vocal));
  sketch.generateAccompanimentForVocal();
  EXPECT_FALSE(sketch.getSong().bass().empty());
  EXPECT_FALSE(sketch.getSong().chord().empty());
  return soundingVocal(sketch);
}

struct LeadSetting {
  bool rhythm_sync_lead;
  bool keyed;  ///< F major with a whole-step lift into the last chorus
};

class SuppliedVocalTest : public ::testing::TestWithParam<LeadSetting> {
 protected:
  SongConfig config() const {
    SongConfig config = GetParam().rhythm_sync_lead ? rhythmSyncLeadConfig() : traditionalConfig();
    if (GetParam().keyed) {
      config.key = Key::F;
      config.modulation_timing = ModulationTiming::LastChorus;
      config.modulation_semitones = 2;
    }
    return config;
  }
};

// The studio round trip: a finished vocal, edited to nothing, is sent back and
// accompanied again, twice.
TEST_P(SuppliedVocalTest, AFinishedVocalSentBackComesBackNoteForNote) {
  MidiSketch donor;
  donor.generateVocal(config());
  donor.generateAccompanimentForVocal();
  ASSERT_EQ(isRhythmSyncLeadSetting(donor.getParams(), config().blueprint_id),
            GetParam().rhythm_sync_lead);
  ASSERT_EQ(donor.getSong().modulationTick() > 0, GetParam().keyed);
  const auto sent = asEdited(soundingVocal(donor));
  ASSERT_FALSE(sent.empty());

  const auto first = accompanied(config(), sent);
  EXPECT_EQ(keysOf(first), keysOf(sent));
  const auto second = accompanied(config(), asEdited(first));
  EXPECT_EQ(keysOf(second), keysOf(sent));
}

// A line no finishing pass would leave alone: the vocal pass's rhythm on one
// pitch, which runs far past the vocal's own same-pitch cap.
TEST_P(SuppliedVocalTest, AnUnfinishedLineComesBackNoteForNote) {
  MidiSketch donor;
  donor.generateVocal(config());
  auto line = asEdited(soundingVocal(donor));
  ASSERT_GT(line.size(), 8u);
  for (auto& note : line) note.note = 64;

  EXPECT_EQ(keysOf(accompanied(config(), line)), keysOf(line));
}

INSTANTIATE_TEST_SUITE_P(LeadSettings, SuppliedVocalTest,
                         ::testing::Values(LeadSetting{true, false}, LeadSetting{false, false},
                                           LeadSetting{true, true}, LeadSetting{false, true}),
                         [](const ::testing::TestParamInfo<LeadSetting>& info) {
                           return std::string(info.param.rhythm_sync_lead ? "RhythmSyncLead"
                                                                          : "Traditional") +
                                  (info.param.keyed ? "InFWithModulation" : "");
                         });

// The vocal pass's own line is still finished against the band, including
// after a supplied vocal was replaced by a generated one.
TEST(SuppliedVocalTest, AGeneratedVocalIsStillFinished) {
  const SongConfig config = rhythmSyncLeadConfig();
  MidiSketch sketch;
  sketch.generateVocal(config);
  const auto drafted = keysOf(sketch.getSong().vocal().notes());
  sketch.generateAccompanimentForVocal();
  EXPECT_NE(keysOf(sketch.getSong().vocal().notes()), drafted);

  MidiSketch replaced;
  replaced.setVocalNotes(config, soundingVocal(sketch));
  replaced.regenerateVocal(config.seed);
  const auto redrafted = keysOf(replaced.getSong().vocal().notes());
  replaced.generateAccompanimentForVocal();
  EXPECT_NE(keysOf(replaced.getSong().vocal().notes()), redrafted);
}

}  // namespace
}  // namespace midisketch
