/**
 * @file voice_limit_test.cpp
 * @brief Tests for max_moving_voices limiter in Coordinator.
 *
 * Tests exercise the limiter through the public generateAllTracks() API.
 * max_moving_voices is set on Section objects before generation.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <set>

#include "core/arrangement.h"
#include "core/basic_types.h"
#include "core/chord.h"
#include "core/coordinator.h"
#include "core/harmony_coordinator.h"
#include "core/i_harmony_coordinator.h"
#include "core/i_track_base.h"
#include "core/song.h"
#include "core/timing_constants.h"
#include "core/types.h"
#include "test_helpers/note_event_test_helper.h"

namespace midisketch {
namespace test {

// ============================================================================
// Helpers
// ============================================================================

namespace {

/// @brief Tracks subject to voice limiting. The bass and the arpeggio follow the
///        chord and the riff policy owns the motif's repetition, so none of them is limited.
constexpr TrackRole kLimitedTracks[] = {
    TrackRole::Vocal,
    TrackRole::Chord,
    TrackRole::Aux,
    TrackRole::Guitar,
};
constexpr size_t kLimitedTrackCount = sizeof(kLimitedTracks) / sizeof(kLimitedTracks[0]);

/// @brief Collect sorted note onset offsets within a bar (relative to bar_start).
///
/// Frozen tracks keep the same rhythmic pattern after re-quantization, so
/// we compare note onset timing (not pitches) to determine if a track is
/// independently moving vs harmonically adapted.
std::vector<Tick> getNoteOnsetOffsets(const std::vector<NoteEvent>& notes, Tick bar_start,
                                      Tick bar_end) {
  std::vector<Tick> result;
  for (const auto& note : notes) {
    if (note.start_tick >= bar_start && note.start_tick < bar_end) {
      result.push_back(note.start_tick - bar_start);
    }
  }
  std::sort(result.begin(), result.end());
  // A pitch struck twice at one tick is one onset.
  result.erase(std::unique(result.begin(), result.end()), result.end());
  return result;
}

/// @brief Check if a track is moving between prev_bar and curr_bar.
///
/// A track is "moving" if its rhythmic pattern (note onset timing) differs
/// between bars. Pitch changes from chord-tone re-quantization are not
/// considered independent movement.
bool isMoving(const std::vector<NoteEvent>& notes, Tick prev_bar_start, Tick curr_bar_start) {
  Tick prev_bar_end = prev_bar_start + TICKS_PER_BAR;
  Tick curr_bar_end = curr_bar_start + TICKS_PER_BAR;

  auto prev_onsets = getNoteOnsetOffsets(notes, prev_bar_start, prev_bar_end);
  auto curr_onsets = getNoteOnsetOffsets(notes, curr_bar_start, curr_bar_end);

  return prev_onsets != curr_onsets;
}

/// @brief Count how many harmonic tracks are moving at a given bar transition.
size_t countMovingTracks(const Song& song, Tick prev_bar_start, Tick curr_bar_start) {
  size_t count = 0;
  for (size_t idx = 0; idx < kLimitedTrackCount; ++idx) {
    const auto& notes = song.track(kLimitedTracks[idx]).notes();
    if (isMoving(notes, prev_bar_start, curr_bar_start)) {
      ++count;
    }
  }
  return count;
}

/// @brief Build default params for voice limit testing.
GeneratorParams makeVoiceLimitParams() {
  GeneratorParams params;
  params.structure = StructurePattern::StandardPop;
  params.mood = Mood::ElectroPop;
  params.chord_id = 0;
  params.key = Key::C;
  params.drums_enabled = true;
  params.vocal_low = 60;
  params.vocal_high = 84;
  params.bpm = 120;
  params.seed = 42;
  params.arpeggio_enabled = true;
  params.se_enabled = false;
  params.guitar_enabled = false;
  params.humanize = false;
  return params;
}

/// @brief Generate a song through the Coordinator pipeline with max_moving_voices
///        applied to all sections.
///
/// Steps: build arrangement from params, modify sections' max_moving_voices,
/// then generate via generateAllTracks() which calls applyVoiceLimit internally.
void generateWithVoiceLimit(const GeneratorParams& params, uint8_t max_moving_voices,
                            Song& out_song, Coordinator& out_coord) {
  // Step 1: Initialize coordinator to get the arrangement (with default
  // max_moving_voices=0)
  out_coord.initialize(params);
  const auto& base_sections = out_coord.getArrangement().sections();

  // Step 2: Copy sections and set max_moving_voices
  std::vector<Section> modified_sections = base_sections;
  for (auto& sec : modified_sections) {
    sec.max_moving_voices = max_moving_voices;
  }
  Arrangement modified_arrangement(modified_sections);

  // Step 3: Create a HarmonyCoordinator and initialize the chord progression
  HarmonyCoordinator harmony;
  const auto& progression = getChordProgression(params.chord_id);
  harmony.initialize(modified_arrangement, progression, params.mood);

  // Step 4: Re-initialize coordinator with modified arrangement
  out_coord.initialize(params, modified_arrangement, &harmony, params.seed);

  // Step 5: Generate - this calls applyVoiceLimit internally
  out_coord.generateAllTracks(out_song);
}

}  // namespace

// ============================================================================
// Tests
// ============================================================================

TEST(VoiceLimitTest, MaxMovingVoicesZeroNoEffect) {
  // max_moving_voices=0 (default) should not freeze any tracks
  auto params = makeVoiceLimitParams();

  Song song;
  Coordinator coord;
  generateWithVoiceLimit(params, 0, song, coord);

  // Verify tracks are generated normally
  EXPECT_FALSE(song.vocal().empty());
  EXPECT_FALSE(song.bass().empty());
  EXPECT_FALSE(song.chord().empty());
}

TEST(VoiceLimitTest, MaxMovingVoicesLimitApplied) {
  // Generate with max_moving_voices=2 on all sections
  auto params = makeVoiceLimitParams();

  Song song;
  Coordinator coord;
  generateWithVoiceLimit(params, 2, song, coord);

  // Verify: no more than 2 tracks moving on any bar transition
  const auto& sections = coord.getArrangement().sections();
  for (const auto& sec : sections) {
    if (sec.bars <= 1) continue;
    Tick section_start = sec.start_tick;

    for (uint8_t bar_idx = 1; bar_idx < sec.bars; ++bar_idx) {
      Tick prev_bar = section_start + (bar_idx - 1) * TICKS_PER_BAR;
      Tick curr_bar = section_start + bar_idx * TICKS_PER_BAR;

      size_t moving = countMovingTracks(song, prev_bar, curr_bar);
      EXPECT_LE(moving, 2u) << "Section " << sec.name << " bar " << static_cast<int>(bar_idx)
                            << " has " << moving << " moving tracks (limit=2)";
    }
  }
}

TEST(VoiceLimitTest, MaxMovingVoicesFreezesFromTheBottomOfThePriorityOrder) {
  // The vocal is the one part the limiter may never freeze: an arrangement that
  // repeats the melody's bar has stopped being a song. Every other part is
  // ordered by what a repeated bar costs it, and freezing takes from the bottom
  // of that order, so a part is reached only once every part below it that was
  // moving has already been frozen.
  //
  // The chord sits at the bottom because a comping figure that plays its bar
  // again is how it is written; the guitar sits directly under the vocal because
  // a strummed part repeating its bar is what makes an arrangement sound like a
  // loop. So the guitar cannot be frozen in a song where the chord was left alone.
  //
  // The guitar has to be sounding for that last part to be asked at all. The
  // shared fixture leaves it off and picks a mood whose instrument set has no
  // guitar in it, so both have to be set here; a song without a guitar says
  // nothing about where the guitar sits in the order.
  auto params = makeVoiceLimitParams();
  params.guitar_enabled = true;
  params.mood = Mood::LightRock;

  Song unlimited_song;
  Coordinator unlimited_coord;
  generateWithVoiceLimit(params, 0, unlimited_song, unlimited_coord);

  Song limited_song;
  Coordinator limited_coord;
  generateWithVoiceLimit(params, 2, limited_song, limited_coord);

  auto differs = [](const MidiTrack& a, const MidiTrack& b) {
    if (a.notes().size() != b.notes().size()) return true;
    for (size_t idx = 0; idx < a.notes().size(); ++idx) {
      if (a.notes()[idx].start_tick != b.notes()[idx].start_tick) return true;
      if (a.notes()[idx].note != b.notes()[idx].note) return true;
    }
    return false;
  };

  EXPECT_EQ(unlimited_song.vocal().notes().size(), limited_song.vocal().notes().size())
      << "the voice limiter may not freeze the vocal";
  const auto& vocal_unlimited = unlimited_song.vocal().notes();
  const auto& vocal_limited = limited_song.vocal().notes();
  for (size_t idx = 0; idx < std::min(vocal_unlimited.size(), vocal_limited.size()); ++idx) {
    EXPECT_EQ(vocal_unlimited[idx].start_tick, vocal_limited[idx].start_tick);
    EXPECT_EQ(vocal_unlimited[idx].note, vocal_limited[idx].note);
  }

  // A limit that never bound would make the order below unfalsifiable.
  ASSERT_FALSE(unlimited_song.chord().empty());
  EXPECT_TRUE(differs(unlimited_song.chord(), limited_song.chord()))
      << "the limit did not bind, so nothing here says which part is frozen first";

  ASSERT_FALSE(unlimited_song.guitar().empty())
      << "no guitar was written, so its place in the order was never asked";
  if (differs(unlimited_song.guitar(), limited_song.guitar())) {
    EXPECT_TRUE(differs(unlimited_song.chord(), limited_song.chord()))
        << "the guitar was frozen while the chord, which is below it in the order, was not";
  }
}

namespace {

/// @brief Expect a part that follows the chord to play its writer's notes under
///        a limit of one moving voice that binds on the limited parts.
///
/// Such a part's pitch class changes at every chord change, so it is never the
/// moving voice a limit thins. A frozen bar would only replace what its writer
/// derived with a copy of the bar before it, re-snapped to the new chord.
void expectWritersLineUnderABindingLimit(TrackRole follower) {
  auto params = makeVoiceLimitParams();

  Song unlimited_song;
  Coordinator unlimited_coord;
  generateWithVoiceLimit(params, 0, unlimited_song, unlimited_coord);

  Song limited_song;
  Coordinator limited_coord;
  generateWithVoiceLimit(params, 1, limited_song, limited_coord);

  // The limit has to bind on another part, or the follower was never in reach of it.
  bool another_part_frozen = false;
  for (TrackRole role : kLimitedTracks) {
    const auto& a = unlimited_song.track(role).notes();
    const auto& b = limited_song.track(role).notes();
    if (a.size() != b.size()) {
      another_part_frozen = true;
      continue;
    }
    for (size_t idx = 0; idx < a.size(); ++idx) {
      if (a[idx].start_tick != b[idx].start_tick || a[idx].note != b[idx].note) {
        another_part_frozen = true;
      }
    }
  }
  ASSERT_TRUE(another_part_frozen) << "the limit froze nothing, so the follower was never asked";

  // The chord root has to change from bar to bar, or a copied bar would be the writer's anyway.
  int root_changes = 0;
  const IHarmonyCoordinator& harmony = unlimited_coord.harmony();
  for (const auto& sec : unlimited_coord.getArrangement().sections()) {
    for (uint8_t bar_idx = 1; bar_idx < sec.bars; ++bar_idx) {
      const Tick prev_bar = sec.start_tick + (bar_idx - 1) * TICKS_PER_BAR;
      if (harmony.getChordDegreeAt(prev_bar) !=
          harmony.getChordDegreeAt(prev_bar + TICKS_PER_BAR)) {
        ++root_changes;
      }
    }
  }
  ASSERT_GT(root_changes, 0);

  const auto& writer = unlimited_song.track(follower).notes();
  const auto& heard = limited_song.track(follower).notes();
  ASSERT_FALSE(writer.empty()) << "the follower wrote nothing, so it was never asked";
  ASSERT_EQ(writer.size(), heard.size()) << "a bar of the follower was frozen";
  for (size_t idx = 0; idx < writer.size(); ++idx) {
    EXPECT_EQ(writer[idx].start_tick, heard[idx].start_tick) << "note " << idx;
    EXPECT_EQ(writer[idx].note, heard[idx].note)
        << "note " << idx << " at tick " << writer[idx].start_tick;
  }
}

}  // namespace

TEST(VoiceLimitTest, TheBassPlaysItsWritersLineUnderALimitThatBinds) {
  expectWritersLineUnderABindingLimit(TrackRole::Bass);
}

TEST(VoiceLimitTest, TheArpeggioPlaysItsWritersFigureUnderALimitThatBinds) {
  expectWritersLineUnderABindingLimit(TrackRole::Arpeggio);
}

TEST(VoiceLimitTest, MaxMovingVoicesOnlyAffectsConstrainedSections) {
  // Sections with max_moving_voices=0 should produce identical output
  // to a generation without voice limiting at all.
  auto params = makeVoiceLimitParams();

  Song song_a;
  Coordinator coord_a;
  generateWithVoiceLimit(params, 0, song_a, coord_a);

  Song song_b;
  Coordinator coord_b;
  generateWithVoiceLimit(params, 0, song_b, coord_b);

  // All tracks should be identical
  for (size_t idx = 0; idx < kTrackCount; ++idx) {
    EXPECT_EQ(song_a.tracks()[idx].notes().size(), song_b.tracks()[idx].notes().size())
        << "Track " << idx << " should be identical when max_moving_voices=0";
  }
}

TEST(VoiceLimitTest, MaxMovingVoicesOneFreezesAllButOne) {
  // With max_moving_voices=1, only one track should move at each bar
  auto params = makeVoiceLimitParams();

  Song song;
  Coordinator coord;
  generateWithVoiceLimit(params, 1, song, coord);

  // Verify no more than 1 track moves at each bar transition
  const auto& sections = coord.getArrangement().sections();
  for (const auto& sec : sections) {
    if (sec.bars <= 1) continue;
    Tick section_start = sec.start_tick;

    for (uint8_t bar_idx = 1; bar_idx < sec.bars; ++bar_idx) {
      Tick prev_bar = section_start + (bar_idx - 1) * TICKS_PER_BAR;
      Tick curr_bar = section_start + bar_idx * TICKS_PER_BAR;

      size_t moving = countMovingTracks(song, prev_bar, curr_bar);
      EXPECT_LE(moving, 1u) << "Section " << sec.name << " bar " << static_cast<int>(bar_idx)
                            << " has " << moving << " moving tracks (limit=1)";
    }
  }
}

TEST(VoiceLimitTest, FrozenNotesAreReQuantizedToChordTones) {
  // With voice limiting, frozen (copied) notes should be snapped to the
  // current bar's chord tones, not left as stale pitches from the previous bar.
  auto params = makeVoiceLimitParams();

  Song song;
  Coordinator coord;
  generateWithVoiceLimit(params, 1, song, coord);

  IHarmonyCoordinator& harmony = coord.harmony();
  const auto& sections = coord.getArrangement().sections();

  int checked = 0;
  int chord_tone_count = 0;

  for (const auto& sec : sections) {
    if (sec.bars <= 1) continue;
    Tick section_start = sec.start_tick;

    for (uint8_t bar_idx = 1; bar_idx < sec.bars; ++bar_idx) {
      Tick curr_bar_start = section_start + bar_idx * TICKS_PER_BAR;
      Tick curr_bar_end = curr_bar_start + TICKS_PER_BAR;

      // Check all limited tracks for notes in this bar
      for (size_t ti = 0; ti < kLimitedTrackCount; ++ti) {
        const auto& notes = song.track(kLimitedTracks[ti]).notes();
        for (const auto& note : notes) {
          if (note.start_tick < curr_bar_start || note.start_tick >= curr_bar_end) continue;

          auto chord_tones = harmony.getChordTonesAt(note.start_tick);
          int pc = note.note % 12;
          bool is_ct = false;
          for (int ct : chord_tones) {
            if (ct == pc) {
              is_ct = true;
              break;
            }
          }
          ++checked;
          if (is_ct) ++chord_tone_count;
        }
      }
    }
  }

  // With max_moving_voices=1, many notes are frozen copies that have been
  // re-quantized. The vast majority of notes should land on chord tones.
  // Allow some non-chord-tone notes (passing tones, tensions from non-frozen tracks).
  ASSERT_GT(checked, 0) << "Should have checked at least some notes";
  double chord_tone_ratio = static_cast<double>(chord_tone_count) / static_cast<double>(checked);
  EXPECT_GE(chord_tone_ratio, 0.60)
      << "At least 60% of notes should be chord tones after re-quantization "
      << "(got " << chord_tone_count << "/" << checked << " = " << chord_tone_ratio * 100.0 << "%)";
}

// ============================================================================
// Frozen-bar re-quantization tests (direct applyVoiceLimit API)
// ============================================================================

namespace {

/// @brief An unlimited 2-bar section after the bars under test.
///
/// The song's final bars are rewritten to close on the tonic, so a bar under
/// test that is the song's last would not keep the progression's chord.
Section makeClosingSection(Tick start_bar) {
  Section sec(SectionType::B);
  sec.name = "B";
  sec.bars = 2;
  sec.start_bar = start_bar;
  sec.start_tick = start_bar * TICKS_PER_BAR;
  sec.max_moving_voices = 0;
  return sec;
}

/// @brief Build a 2-bar section at tick 0 with max_moving_voices=1.
std::vector<Section> makeFrozenBarSections() {
  Section sec(SectionType::A);
  sec.name = "A";
  sec.bars = 2;
  sec.start_bar = 0;
  sec.start_tick = 0;
  sec.max_moving_voices = 1;
  return {sec, makeClosingSection(2)};
}

/// @brief Craft a song in which the vocal and `role` both move from bar 0 to bar 1.
///
/// Both change pitch classes between the bars, so both count as "moving" when
/// `role` is limited. With max_moving_voices=1 the one below the vocal is
/// frozen: its bar-1 notes are replaced by copies of bar 0 and re-quantized to
/// the current chord.
///
/// `role` uses F#4 (66, non-diatonic in C major) in bar 0 so re-quantization is
/// guaranteed to change the pitch regardless of which chord is active.
void buildMovingBarsSong(Song& song, TrackRole role) {
  // Vocal: C5 on every beat in bar 0, D5 in bar 1 (moving, stays unfrozen)
  for (int beat = 0; beat < 4; ++beat) {
    song.vocal().addNote(
        NoteEventTestHelper::create(beat * TICKS_PER_BEAT, TICKS_PER_BEAT, 72, 90));
    song.vocal().addNote(
        NoteEventTestHelper::create(TICKS_PER_BAR + beat * TICKS_PER_BEAT, TICKS_PER_BEAT, 74, 90));
  }
  // F#4 on every beat in bar 0, A4 in bar 1
  for (int beat = 0; beat < 4; ++beat) {
    song.track(role).addNote(
        NoteEventTestHelper::create(beat * TICKS_PER_BEAT, TICKS_PER_BEAT, 66, 80));
    song.track(role).addNote(
        NoteEventTestHelper::create(TICKS_PER_BAR + beat * TICKS_PER_BEAT, TICKS_PER_BEAT, 69, 80));
  }
}

/// @brief Run applyVoiceLimit on a crafted song whose aux bar 1 is frozen and
///        return bar-1 aux notes sorted chronologically.
std::vector<NoteEvent> applyVoiceLimitToFrozenAux(Song& song) {
  auto params = makeVoiceLimitParams();
  auto sections = makeFrozenBarSections();
  Arrangement arrangement(sections);

  HarmonyCoordinator harmony;
  const auto& progression = getChordProgression(params.chord_id);
  harmony.initialize(arrangement, progression, params.mood);

  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);

  buildMovingBarsSong(song, TrackRole::Aux);
  coord.applyVoiceLimit(song, sections);

  std::vector<NoteEvent> bar1_notes;
  for (const auto& note : song.aux().notes()) {
    if (note.start_tick >= TICKS_PER_BAR && note.start_tick < 2 * TICKS_PER_BAR) {
      bar1_notes.push_back(note);
    }
  }
  std::sort(bar1_notes.begin(), bar1_notes.end(),
            [](const NoteEvent& a, const NoteEvent& b) { return a.start_tick < b.start_tick; });
  return bar1_notes;
}

/// @brief Freeze a high-register target track while a track above it remains moving.
///
/// Bar 1 of FourChordPop is G major, so B7 remains a valid chord tone.  This
/// makes it possible to distinguish the generator's real high bound from a
/// stale lower limit in the re-quantization path.
/// @param mover A track above `role` in the freeze order, kept moving so that
///        `role` is the one the limiter reaches. Which track that is depends on
///        the order, so the caller names it; the notes are placed on the last
///        beat of each bar, clear of the frozen note under test, since a mover
///        sounding across it would move the vocal ceiling the re-quantization
///        reads and decide the outcome instead of the range under test.
std::vector<NoteEvent> applyVoiceLimitToFrozenHighTrack(Song& song, TrackRole role,
                                                        uint8_t source_pitch, TrackRole mover) {
  auto params = makeVoiceLimitParams();
  auto sections = makeFrozenBarSections();
  Arrangement arrangement(sections);

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);

  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);

  const Tick last_beat = 3 * TICKS_PER_BEAT;
  song.track(mover).addNote(NoteEventTestHelper::create(last_beat, TICKS_PER_BEAT, 60, 80));
  song.track(mover).addNote(
      NoteEventTestHelper::create(TICKS_PER_BAR + last_beat, TICKS_PER_BEAT, 62, 80));
  song.track(role).addNote(NoteEventTestHelper::create(0, TICKS_PER_BEAT, source_pitch, 80));
  song.track(role).addNote(NoteEventTestHelper::create(TICKS_PER_BAR, TICKS_PER_BEAT, 60, 80));

  coord.applyVoiceLimit(song, sections);

  std::vector<NoteEvent> bar1_notes;
  for (const auto& note : song.track(role).notes()) {
    if (note.start_tick >= TICKS_PER_BAR && note.start_tick < 2 * TICKS_PER_BAR) {
      bar1_notes.push_back(note);
    }
  }
  return bar1_notes;
}

}  // namespace

TEST(VoiceLimitRequantizeTest, FrozenBarReplacesNotesWithPreviousBarCopy) {
  Song song;
  auto bar1_notes = applyVoiceLimitToFrozenAux(song);

  // Bar 1's original A4 notes were replaced by copies of bar 0 (one per beat)
  ASSERT_EQ(bar1_notes.size(), 4u);
  for (const auto& note : bar1_notes) {
    EXPECT_NE(note.note, 69) << "Original bar-1 notes should have been removed";
  }
}

TEST(VoiceLimitRequantizeTest, RequantizedPitchChangesFromNonDiatonicSource) {
  Song song;
  auto bar1_notes = applyVoiceLimitToFrozenAux(song);

  // F#4 (66) is not a chord tone of any diatonic C-major chord, so every
  // frozen copy must have been re-quantized to a different pitch.
  ASSERT_EQ(bar1_notes.size(), 4u);
  for (const auto& note : bar1_notes) {
    EXPECT_NE(note.note, 66) << "Non-diatonic frozen pitch must be re-quantized";
  }
}

namespace {

/// @brief Craft a three-bar song whose aux line is fitted to the bar the freeze
///        is about to replace, and run the limiter over it.
///
/// Bar 0 holds one note long enough to reach the first onset of bar 1, and
/// bar 1 holds two shorter ones. Freezing bar 1 replaces those two with a copy
/// of bar 0's single long note, so both the note before the seam and the copy
/// inside it are now longer than the music that follows them.
std::vector<NoteEvent> applyVoiceLimitToLongAuxNote(Song& song) {
  auto params = makeVoiceLimitParams();
  Section sec(SectionType::A);
  sec.name = "A";
  sec.bars = 3;
  sec.start_bar = 0;
  sec.start_tick = 0;
  sec.max_moving_voices = 1;
  std::vector<Section> sections{sec};
  Arrangement arrangement(sections);

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);

  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);

  // Vocal moves every bar, so it outranks the aux and stays unfrozen.
  for (int bar = 0; bar < 3; ++bar) {
    for (int beat = 0; beat < 4; ++beat) {
      song.vocal().addNote(NoteEventTestHelper::create(bar * TICKS_PER_BAR + beat * TICKS_PER_BEAT,
                                                       TICKS_PER_BEAT,
                                                       static_cast<uint8_t>(72 + bar), 90));
    }
  }

  // Aux, as a clean single line: every note ends exactly where the next
  // begins, and the first one is fitted to an onset a bar and a quarter away.
  song.aux().addNote(NoteEventTestHelper::create(0, 2400, 60, 80));
  song.aux().addNote(NoteEventTestHelper::create(2400, 480, 62, 80));
  song.aux().addNote(NoteEventTestHelper::create(2880, 960, 64, 80));
  song.aux().addNote(NoteEventTestHelper::create(2 * TICKS_PER_BAR, TICKS_PER_BAR, 60, 80));

  coord.applyVoiceLimit(song, sections);

  std::vector<NoteEvent> notes = song.aux().notes();
  std::sort(notes.begin(), notes.end(),
            [](const NoteEvent& a, const NoteEvent& b) { return a.start_tick < b.start_tick; });
  return notes;
}

}  // namespace

TEST(VoiceLimitRequantizeTest, AFrozenBarLeavesNoNoteSoundingOverTheNextOnset) {
  Song song;
  const auto notes = applyVoiceLimitToLongAuxNote(song);
  ASSERT_FALSE(notes.empty());

  // The freeze has to have happened, or the invariant below is vacuous: bar 1
  // must no longer hold the two onsets it was written with.
  std::vector<Tick> bar1_onsets;
  for (const auto& note : notes) {
    if (note.start_tick >= TICKS_PER_BAR && note.start_tick < 2 * TICKS_PER_BAR) {
      bar1_onsets.push_back(note.start_tick - TICKS_PER_BAR);
    }
  }
  ASSERT_EQ(bar1_onsets.size(), 1u) << "bar 1 should hold the single onset copied from bar 0";
  EXPECT_EQ(bar1_onsets[0], 0u);

  // The line is a single voice. No note may still be sounding when a later one starts.
  for (size_t i = 0; i < notes.size(); ++i) {
    const Tick end = notes[i].start_tick + notes[i].duration;
    for (size_t j = i + 1; j < notes.size(); ++j) {
      if (notes[j].start_tick == notes[i].start_tick) continue;
      if (notes[j].start_tick >= end) break;
      ADD_FAILURE() << "aux note " << static_cast<int>(notes[i].note) << " at "
                    << notes[i].start_tick << " lasts " << notes[i].duration
                    << " ticks and is still sounding at " << notes[j].start_tick;
      break;
    }
  }
}

#ifdef MIDISKETCH_NOTE_PROVENANCE
TEST(VoiceLimitRequantizeTest, RecordsChordToneSnapTransform) {
  Song song;
  auto bar1_notes = applyVoiceLimitToFrozenAux(song);

  // Every re-quantized note must record the pitch change as a ChordToneSnap
  // transform step so provenance debugging can trace the modification.
  ASSERT_EQ(bar1_notes.size(), 4u);
  for (const auto& note : bar1_notes) {
    if (note.note == 66) continue;  // Not re-quantized (should not happen)

    bool has_snap_step = false;
    for (uint8_t s = 0; s < note.transform_count; ++s) {
      const auto& step = note.transform_steps[s];
      if (step.type == TransformStepType::ChordToneSnap && step.input_pitch == 66) {
        EXPECT_EQ(step.output_pitch, note.note) << "Transform output should match the final pitch";
        has_snap_step = true;
      }
    }
    EXPECT_TRUE(has_snap_step) << "Re-quantized note at tick " << note.start_tick << " (pitch "
                               << static_cast<int>(note.note)
                               << ") must record a ChordToneSnap transform";
  }
}
#endif  // MIDISKETCH_NOTE_PROVENANCE

TEST(VoiceLimitRequantizeTest, BreaksSamePitchRuns) {
  Song song;
  auto bar1_notes = applyVoiceLimitToFrozenAux(song);

  // All four frozen copies share the same source pitch (F#4), so naive
  // nearest-chord-tone snapping would map them all to the same pitch,
  // producing a monotone run. The limiter must diversify the run once it
  // exceeds kMaxFrozenSameRun (3).
  ASSERT_EQ(bar1_notes.size(), 4u);
  std::set<uint8_t> distinct_pitches;
  for (const auto& note : bar1_notes) {
    distinct_pitches.insert(note.note);
  }
  EXPECT_GE(distinct_pitches.size(), 2u)
      << "Re-quantization must not collapse a whole bar onto a single pitch";
}

TEST(VoiceLimitRequantizeTest, RequantizedPitchStaysBelowConcurrentVocal) {
  Song song;
  auto bar1_notes = applyVoiceLimitToFrozenAux(song);

  // The source pitch (F#4=66) is below the concurrent vocal (D5=74).
  // Re-quantization must not push backing notes above the main melody.
  ASSERT_EQ(bar1_notes.size(), 4u);
  for (const auto& note : bar1_notes) {
    EXPECT_LT(note.note, 74) << "Backing note below the vocal must stay below it "
                             << "(tick " << note.start_tick << ")";
  }
}

TEST(VoiceLimitRequantizeTest, AnArpeggioMovingBesideALimitedPartIsNeitherCountedNorFrozen) {
  // The arpeggio follows the chord, so it is outside the limit: with the aux also
  // moving under a limit of one, the aux alone is the moving voice and nothing
  // is frozen. The arpeggio's bar 1 is the note its writer wrote.
  Song song;
  const auto bar1_notes =
      applyVoiceLimitToFrozenHighTrack(song, TrackRole::Arpeggio, 107, TrackRole::Aux);

  ASSERT_EQ(bar1_notes.size(), 1u);
  EXPECT_EQ(bar1_notes.front().note, 60) << "the arpeggio's bar was replaced by a copy";
  EXPECT_EQ(bar1_notes.front().start_tick, TICKS_PER_BAR);
  std::vector<uint8_t> aux_bar1;
  for (const auto& note : song.aux().notes()) {
    if (note.start_tick >= TICKS_PER_BAR && note.start_tick < 2 * TICKS_PER_BAR) {
      aux_bar1.push_back(note.note);
    }
  }
  EXPECT_EQ(aux_bar1, (std::vector<uint8_t>{62}))
      << "the aux was frozen for a budget the arpeggio does not take";
}

TEST(VoiceLimitRequantizeTest, KeepsAGuitarNoteInsideThePhysicalModel) {
  Song song;
  const auto bar1_notes =
      applyVoiceLimitToFrozenHighTrack(song, TrackRole::Guitar, 71, TrackRole::Vocal);

  ASSERT_EQ(bar1_notes.size(), 1u);
  EXPECT_EQ(bar1_notes.front().note, 71)
      << "B4 is a G-major chord tone inside the guitar's range and must not be "
         "truncated by a stale lower limit in the re-quantization path";
}

TEST(VoiceLimitRequantizeTest, PullsAGuitarNoteBackIntoThePhysicalModel) {
  Song song;
  const auto bar1_notes =
      applyVoiceLimitToFrozenHighTrack(song, TrackRole::Guitar, 83, TrackRole::Vocal);

  ASSERT_EQ(bar1_notes.size(), 1u);
  EXPECT_LE(bar1_notes.front().note, PhysicalModels::kElectricGuitar.pitch_high)
      << "The freeze copies a bar from elsewhere in the song, so re-quantization "
         "is the one pass that can place a guitar note the generator would never "
         "write. Its bound is the guitar's own range, which stops at E5.";
}

// A strum is one chord struck at one onset. The freeze re-seats its voices onto
// the chord the copy lands on one at a time, so it has to read them as a stack:
// two voices settling on one pitch leave the chord a voice short once the
// duplicate is removed.
TEST(VoiceLimitRequantizeTest, AFrozenStrumStatesEveryToneOfItsChord) {
  auto params = makeVoiceLimitParams();
  auto sections = makeFrozenBarSections();
  Arrangement arrangement(sections);

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);

  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);

  Song song;
  const Tick last_beat = 3 * TICKS_PER_BEAT;
  song.vocal().addNote(NoteEventTestHelper::create(last_beat, TICKS_PER_BEAT, 60, 80));
  song.vocal().addNote(
      NoteEventTestHelper::create(TICKS_PER_BAR + last_beat, TICKS_PER_BEAT, 62, 80));
  // Bar 1 strums something else than bar 0, so the guitar is moving and the
  // limiter freezes it to a copy of bar 0's F-A-C. Over bar 1's G major the F
  // and the A each lie a whole step from G: re-quantized one string at a time,
  // both land on G and the D is never stated.
  for (uint8_t pitch : {53, 57, 60}) {
    song.guitar().addNote(NoteEventTestHelper::create(0, TICKS_PER_BEAT, pitch, 80));
  }
  for (uint8_t pitch : {50, 57, 62}) {
    song.guitar().addNote(NoteEventTestHelper::create(TICKS_PER_BAR, TICKS_PER_BEAT, pitch, 80));
  }

  coord.applyVoiceLimit(song, sections);

  std::vector<uint8_t> strum;
  for (const auto& note : song.guitar().notes()) {
    if (note.start_tick == TICKS_PER_BAR) strum.push_back(note.note);
  }
  ASSERT_EQ(strum.size(), 3u);
  std::set<int> pitch_classes;
  for (uint8_t pitch : strum) pitch_classes.insert(pitch % 12);
  EXPECT_EQ(pitch_classes, (std::set<int>{7, 11, 2}))
      << "the frozen strum states " << int(strum[0]) << ", " << int(strum[1]) << ", "
      << int(strum[2]);
}

// ============================================================================
// Chord boundaries in a frozen bar
// ============================================================================

namespace {

/// @brief Freeze a chord bar whose destination changes chord where its source
///        does not, and run the limiter over it.
///
/// Bar 0 holds one voicing at the downbeat, bar 1 holds two, so the chord track
/// is moving and freezes down to a copy of bar 0. A secondary dominant is
/// registered over the second half of bar 1 only, so the copy lands in a bar
/// that changes chord where the bar it was written for did not.
std::vector<NoteEvent> applyVoiceLimitToChordBarWithMidBarChange(Song& song, uint8_t chord_pitch,
                                                                 Tick source_duration) {
  auto params = makeVoiceLimitParams();
  Section sec(SectionType::A);
  sec.name = "A";
  sec.bars = 2;
  sec.start_bar = 0;
  sec.start_tick = 0;
  sec.max_moving_voices = 1;
  std::vector<Section> sections{sec, makeClosingSection(2)};
  Arrangement arrangement(sections);

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);
  // The chord changes halfway through bar 1 and nowhere inside bar 0. The
  // degree has to differ from the one already sounding there, or the timeline
  // gains an entry without gaining a change.
  const Tick change = TICKS_PER_BAR + TICKS_PER_BAR / 2;
  const int8_t held = harmony.getChordDegreeAt(TICKS_PER_BAR);
  harmony.registerSecondaryDominant(change, 2 * TICKS_PER_BAR, static_cast<int8_t>((held + 1) % 7));
  EXPECT_EQ(harmony.getNextChordChangeTick(TICKS_PER_BAR), change);

  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);

  // Vocal moves every bar and outranks the chord track, so the chord bar is the
  // one that freezes.
  for (int bar = 0; bar < 2; ++bar) {
    for (int beat = 0; beat < 4; ++beat) {
      song.vocal().addNote(NoteEventTestHelper::create(bar * TICKS_PER_BAR + beat * TICKS_PER_BEAT,
                                                       TICKS_PER_BEAT,
                                                       static_cast<uint8_t>(72 + bar), 90));
    }
  }
  song.chord().addNote(NoteEventTestHelper::create(0, source_duration, chord_pitch, 70));
  // Two onsets against bar 0's one: the chord track is moving and gets frozen.
  song.chord().addNote(
      NoteEventTestHelper::create(TICKS_PER_BAR, TICKS_PER_BAR / 2, chord_pitch, 70));
  song.chord().addNote(NoteEventTestHelper::create(TICKS_PER_BAR + TICKS_PER_BAR / 2,
                                                   TICKS_PER_BAR / 2, chord_pitch, 70));

  coord.applyVoiceLimit(song, sections);

  std::vector<NoteEvent> bar1_notes;
  for (const auto& note : song.chord().notes()) {
    if (note.start_tick >= TICKS_PER_BAR && note.start_tick < 2 * TICKS_PER_BAR) {
      bar1_notes.push_back(note);
    }
  }
  return bar1_notes;
}

}  // namespace

TEST(VoiceLimitRequantizeTest, AFrozenChordVoiceStopsWhereTheChordItSpellsStops) {
  Song song;
  const auto bar1_notes = applyVoiceLimitToChordBarWithMidBarChange(song, 60, TICKS_PER_BAR);

  // The freeze has to have happened or the invariant below is vacuous: bar 1
  // must no longer hold the two onsets it was written with.
  ASSERT_EQ(bar1_notes.size(), 1u) << "bar 1 should hold the single voicing copied from bar 0";
  ASSERT_EQ(bar1_notes.front().start_tick, TICKS_PER_BAR);

  const Tick change = TICKS_PER_BAR + TICKS_PER_BAR / 2;
  const Tick note_end = bar1_notes.front().start_tick + bar1_notes.front().duration;
  EXPECT_LE(note_end, change)
      << "the copy carries a whole-bar length written for a bar that held one chord; "
         "the bar it lands in changes chord halfway through";
  EXPECT_GT(bar1_notes.front().duration, TICKS_PER_BEAT)
      << "clipping at the change must leave the voicing, not erase it";
}

TEST(VoiceLimitRequantizeTest, AFrozenBarKeepsTheLengthWhenTheHarmonyHolds) {
  Song song;
  const auto bar1_notes = applyVoiceLimitToChordBarWithMidBarChange(song, 60, TICKS_PER_BEAT);

  ASSERT_EQ(bar1_notes.size(), 1u);
  ASSERT_EQ(bar1_notes.front().start_tick, TICKS_PER_BAR);
  EXPECT_EQ(bar1_notes.front().duration, TICKS_PER_BEAT)
      << "the copy ends well before the change in the bar it lands in, so the "
         "fit has nothing to take from it";
}

namespace {

/// @brief What a frozen aux copy across a mid-bar chord change was answered with.
struct AuxAcrossChange {
  Tick change;
  ChordTones before;
  ChordTones after;
  std::vector<NoteEvent> bar1_notes;
};

/// @brief Freeze an aux bar whose copy sounds across a chord change no single
///        tone of the first chord survives, and run the limiter over it.
///
/// Bar 1 is G and turns to a secondary dominant halfway through. The aux copies
/// bar 0's single note, written at @p source_start for @p source_duration, into
/// it. Two bass voices over the second half sit a semitone off the G tones
/// nearest the copy, so no G tone holds across the change.
AuxAcrossChange applyVoiceLimitToAuxAcrossChange(Tick source_start, Tick source_duration) {
  auto params = makeVoiceLimitParams();
  Section sec(SectionType::A);
  sec.name = "A";
  sec.bars = 2;
  sec.start_bar = 0;
  sec.start_tick = 0;
  sec.max_moving_voices = 1;
  std::vector<Section> sections{sec, makeClosingSection(2)};
  Arrangement arrangement(sections);

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);
  AuxAcrossChange out{TICKS_PER_BAR + TICKS_PER_BAR / 2, {}, {}, {}};
  const int8_t held = harmony.getChordDegreeAt(TICKS_PER_BAR);
  harmony.registerSecondaryDominant(out.change, 2 * TICKS_PER_BAR,
                                    static_cast<int8_t>((held + 1) % 7));
  EXPECT_EQ(harmony.getNextChordChangeTick(TICKS_PER_BAR), out.change);
  out.before = harmony.getChordTonesAt(TICKS_PER_BAR);
  out.after = harmony.getChordTonesAt(out.change);

  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);

  Song song;
  for (int bar = 0; bar < 2; ++bar) {
    for (int beat = 0; beat < 4; ++beat) {
      song.vocal().addNote(NoteEventTestHelper::create(bar * TICKS_PER_BAR + beat * TICKS_PER_BEAT,
                                                       TICKS_PER_BEAT,
                                                       static_cast<uint8_t>(72 + bar), 90));
    }
  }
  song.aux().addNote(NoteEventTestHelper::create(source_start, source_duration, 64, 80));
  // Two onsets against bar 0's one: the aux is moving and gets frozen.
  song.aux().addNote(NoteEventTestHelper::create(TICKS_PER_BAR, TICKS_PER_BAR / 2, 64, 80));
  song.aux().addNote(NoteEventTestHelper::create(out.change, TICKS_PER_BAR / 2, 64, 80));
  for (uint8_t pitch : {61, 68}) {
    song.bass().addNote(NoteEventTestHelper::create(out.change, TICKS_PER_BAR / 2, pitch, 80));
    harmony.registerNote(out.change, TICKS_PER_BAR / 2, pitch, TrackRole::Bass);
  }

  coord.applyVoiceLimit(song, sections);

  for (const auto& note : song.aux().notes()) {
    if (note.start_tick >= TICKS_PER_BAR && note.start_tick < 2 * TICKS_PER_BAR) {
      out.bar1_notes.push_back(note);
    }
  }
  std::sort(out.bar1_notes.begin(), out.bar1_notes.end(),
            [](const NoteEvent& a, const NoteEvent& b) { return a.start_tick < b.start_tick; });
  return out;
}

bool contains(const ChordTones& tones, int pitch_class) {
  return std::find(tones.begin(), tones.end(), pitch_class) != tones.end();
}

}  // namespace

TEST(VoiceLimitRequantizeTest, AFrozenNoteAcrossAChordChangeIsAnsweredPerChord) {
  // A key tone that holds across the change is in neither chord at once; the
  // copy has to change pitch where the harmony does.
  const auto result = applyVoiceLimitToAuxAcrossChange(0, TICKS_PER_BAR);

  // Bar 1's own notes are E over G too, so a bar the limit left alone fails
  // the membership check below as surely as an unanswered copy does.
  ASSERT_FALSE(result.bar1_notes.empty());
  ASSERT_EQ(result.bar1_notes.front().start_tick, TICKS_PER_BAR);

  Tick covered_to = TICKS_PER_BAR;
  for (const auto& note : result.bar1_notes) {
    EXPECT_EQ(note.start_tick, covered_to) << "the copy is answered, not shortened";
    covered_to = note.start_tick + note.duration;
    if (note.start_tick < result.change) {
      EXPECT_TRUE(contains(result.before, note.note % 12))
          << "aux " << static_cast<int>(note.note) << " from " << note.start_tick
          << " sounds over the first chord without belonging to it";
    }
    if (covered_to > result.change) {
      EXPECT_TRUE(contains(result.after, note.note % 12))
          << "aux " << static_cast<int>(note.note) << " from " << note.start_tick
          << " sounds over the second chord without belonging to it";
    }
  }
  EXPECT_EQ(covered_to, 2 * TICKS_PER_BAR);
}

TEST(VoiceLimitRequantizeTest, AFrozenNotePushedAheadOfAChangeIsNotSplitIntoASliver) {
  // The copy starts a few ticks before the change: an onset pushed ahead of
  // it, not a note heard over the chord it leaves. A split there would leave a
  // sliver over the first chord for the bass's own push to land on, so the
  // copy stays one note.
  constexpr Tick kPush = 20;
  const Tick start_in_bar = TICKS_PER_BAR / 2 - kPush;
  const auto result = applyVoiceLimitToAuxAcrossChange(start_in_bar, TICKS_PER_BAR / 2);

  std::vector<NoteEvent> from_copy;
  for (const auto& note : result.bar1_notes) {
    if (note.start_tick >= TICKS_PER_BAR + start_in_bar) from_copy.push_back(note);
  }
  // The freeze has to have happened or the invariant below is vacuous: bar 1
  // was written with an onset at the change and none before it.
  ASSERT_FALSE(from_copy.empty());
  ASSERT_EQ(from_copy.front().start_tick, TICKS_PER_BAR + start_in_bar);

  EXPECT_EQ(from_copy.size(), 1u) << "the pushed copy was split at the change";
  EXPECT_GT(from_copy.front().start_tick + from_copy.front().duration, result.change);
}

TEST(VoiceLimitRequantizeTest, AMotifThatVariesItsBarIsNeverFrozenAndTheLimitBindsElsewhere) {
  // How much a riff repeats and what it varies is the riff policy's to say. A
  // riff free to vary is varying its bar here, under a limit of one moving voice
  // that the vocal and a chord part also move against: the bar it plays is the
  // one its writer wrote, and the limit binds on the chord.
  auto params = makeVoiceLimitParams();
  auto sections = makeFrozenBarSections();
  Arrangement arrangement(sections);

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);

  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);
  ASSERT_EQ(coord.getRiffPolicy(), RiffPolicy::Free);

  Song song;
  buildMovingBarsSong(song, TrackRole::Motif);
  // A chord part moving C4 -> C#4 under the same limit of one moving voice. C#
  // is outside the key, so a copy re-quantized to the chord cannot land on it.
  for (int beat = 0; beat < 4; ++beat) {
    song.chord().addNote(
        NoteEventTestHelper::create(beat * TICKS_PER_BEAT, TICKS_PER_BEAT, 60, 80));
    song.chord().addNote(
        NoteEventTestHelper::create(TICKS_PER_BAR + beat * TICKS_PER_BEAT, TICKS_PER_BEAT, 61, 80));
  }
  coord.applyVoiceLimit(song, sections);

  std::vector<uint8_t> motif_bar1;
  for (const auto& note : song.motif().notes()) {
    if (note.start_tick >= TICKS_PER_BAR && note.start_tick < 2 * TICKS_PER_BAR) {
      motif_bar1.push_back(note.note);
    }
  }
  EXPECT_EQ(motif_bar1, std::vector<uint8_t>(4, 69)) << "the riff's bar was rewritten";

  size_t chord_bar1 = 0;
  for (const auto& note : song.chord().notes()) {
    if (note.start_tick < TICKS_PER_BAR || note.start_tick >= 2 * TICKS_PER_BAR) continue;
    ++chord_bar1;
    EXPECT_NE(note.note, 61) << "the chord moved although the limit allows one moving voice";
  }
  EXPECT_GT(chord_bar1, 0u);
}

namespace {

/// @brief Notes of a track inside one bar, sorted by onset then pitch.
std::vector<std::pair<Tick, uint8_t>> notesInBar(const MidiTrack& track, int bar) {
  std::vector<std::pair<Tick, uint8_t>> out;
  for (const auto& note : track.notes()) {
    if (note.start_tick >= bar * TICKS_PER_BAR && note.start_tick < (bar + 1) * TICKS_PER_BAR) {
      out.emplace_back(note.start_tick, note.note);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

/// @brief Add one note per onset (offsets in sixteenths) to a bar of a track.
void addBar(MidiTrack& track, int bar, std::initializer_list<int> sixteenths, uint8_t pitch) {
  for (int step : sixteenths) {
    track.addNote(NoteEventTestHelper::create(bar * TICKS_PER_BAR + step * TICK_SIXTEENTH,
                                              TICK_SIXTEENTH, pitch, 80));
  }
}

}  // namespace

TEST(VoiceLimitRequantizeTest, AScheduledEntryIsNeitherFrozenNorCountedWhileMuted) {
  // The aux is scheduled out of bars 0-1 and enters at bar 2. Its notes there
  // are removed after the limit runs, so they are not voices: in bar 1 they
  // must not take the budget from the chord, and at bar 2 the entry is the
  // schedule's change, not motion to freeze into a copy of a muted bar.
  auto params = makeVoiceLimitParams();
  Section sec(SectionType::A);
  sec.name = "A";
  sec.bars = 3;
  sec.start_bar = 0;
  sec.start_tick = 0;
  sec.max_moving_voices = 2;
  sec.layer_events = {LayerEvent(0, TrackMask::All & ~TrackMask::Aux, TrackMask::None),
                      LayerEvent(2, TrackMask::Aux, TrackMask::None)};
  std::vector<Section> sections{sec, makeClosingSection(3)};
  Arrangement arrangement(sections);

  HarmonyCoordinator harmony;
  harmony.initialize(arrangement, getChordProgression(params.chord_id), params.mood);
  Coordinator coord;
  coord.initialize(params, arrangement, &harmony, params.seed);

  Song song;
  // Vocal moves every bar; the chord's rhythm changes at bar 1 only, the
  // guitar's at bar 2 only; the aux has a rhythm of its own in every bar.
  addBar(song.vocal(), 0, {0, 4}, 72);
  addBar(song.vocal(), 1, {0, 8}, 74);
  addBar(song.vocal(), 2, {0, 12}, 76);
  addBar(song.chord(), 0, {0}, 64);
  addBar(song.chord(), 1, {0, 8}, 64);
  addBar(song.chord(), 2, {0, 8}, 64);
  addBar(song.guitar(), 0, {0}, 67);
  addBar(song.guitar(), 1, {0}, 67);
  addBar(song.guitar(), 2, {0, 4}, 67);
  addBar(song.aux(), 0, {2}, 79);
  addBar(song.aux(), 1, {2, 6}, 79);
  addBar(song.aux(), 2, {2, 6, 10}, 79);
  const auto chord_bar1 = notesInBar(song.chord(), 1);
  const auto aux_bar2 = notesInBar(song.aux(), 2);

  coord.applyVoiceLimit(song, sections);

  EXPECT_EQ(notesInBar(song.chord(), 1), chord_bar1)
      << "the chord was frozen for a budget taken by an aux the schedule mutes";
  EXPECT_EQ(notesInBar(song.aux(), 2), aux_bar2)
      << "the aux's entry bar was replaced by a copy of a bar the schedule mutes";
}

TEST(LayerScheduleSilencesTest, NamesExactlyTheRolesTheScheduleRemoves) {
  Section sec(SectionType::A);
  sec.bars = 2;
  // Bar 0 states the full mask (the vocal alone); bar 1 adds every track.
  sec.layer_events = {LayerEvent(0, TrackMask::Vocal, TrackMask::None),
                      LayerEvent(1, TrackMask::All, TrackMask::None)};
  const GenerationParadigm paradigms[] = {GenerationParadigm::Traditional,
                                          GenerationParadigm::RhythmSync,
                                          GenerationParadigm::MelodyDriven};
  for (GenerationParadigm paradigm : paradigms) {
    for (uint8_t idx = 0; idx < kTrackCount; ++idx) {
      const auto role = static_cast<TrackRole>(idx);
      // The vocal keeps its own phrases to the schedule and sings pickups over
      // it, the SE is outside the schedule, and the RhythmSync motif is the
      // axis the vocal is written against: none of them is removed.
      const bool removed =
          role != TrackRole::Vocal && role != TrackRole::SE &&
          !(role == TrackRole::Motif && paradigm == GenerationParadigm::RhythmSync);
      EXPECT_EQ(layerScheduleSilences(sec, 0, role, paradigm), removed)
          << "role " << static_cast<int>(idx) << " paradigm " << static_cast<int>(paradigm);
      EXPECT_FALSE(layerScheduleSilences(sec, 1, role, paradigm))
          << "role " << static_cast<int>(idx) << " is silenced in a bar that adds every track";
    }
  }
  Section unscheduled(SectionType::A);
  unscheduled.bars = 2;
  unscheduled.track_mask = TrackMask::None;
  EXPECT_FALSE(
      layerScheduleSilences(unscheduled, 0, TrackRole::Chord, GenerationParadigm::Traditional))
      << "a section without a schedule silences nothing";
}

}  // namespace test
}  // namespace midisketch
