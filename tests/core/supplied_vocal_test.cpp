/**
 * @file supplied_vocal_test.cpp
 * @brief A vocal handed in by the caller comes back from the accompaniment pass as it went in.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <tuple>
#include <vector>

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
  sketch.setVocalNotes(config, vocal);
  sketch.generateAccompanimentForVocal();
  EXPECT_FALSE(sketch.getSong().bass().empty());
  EXPECT_FALSE(sketch.getSong().chord().empty());
  return sketch.getSong().vocal().notes();
}

class SuppliedVocalTest : public ::testing::TestWithParam<bool> {
 protected:
  SongConfig config() const { return GetParam() ? rhythmSyncLeadConfig() : traditionalConfig(); }
};

// The studio round trip: a finished vocal, edited to nothing, is sent back and
// accompanied again, twice.
TEST_P(SuppliedVocalTest, AFinishedVocalSentBackComesBackNoteForNote) {
  MidiSketch donor;
  donor.generateVocal(config());
  donor.generateAccompanimentForVocal();
  ASSERT_EQ(isRhythmSyncLeadSetting(donor.getParams(), config().blueprint_id), GetParam());
  const auto sent = asEdited(donor.getSong().vocal().notes());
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
  auto line = asEdited(donor.getSong().vocal().notes());
  ASSERT_GT(line.size(), 8u);
  for (auto& note : line) note.note = 64;

  EXPECT_EQ(keysOf(accompanied(config(), line)), keysOf(line));
}

INSTANTIATE_TEST_SUITE_P(LeadSettings, SuppliedVocalTest, ::testing::Values(true, false),
                         [](const ::testing::TestParamInfo<bool>& info) {
                           return info.param ? "RhythmSyncLead" : "Traditional";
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
  replaced.setVocalNotes(config, sketch.getSong().vocal().notes());
  replaced.regenerateVocal(config.seed);
  const auto redrafted = keysOf(replaced.getSong().vocal().notes());
  replaced.generateAccompanimentForVocal();
  EXPECT_NE(keysOf(replaced.getSong().vocal().notes()), redrafted);
}

}  // namespace
}  // namespace midisketch
