/**
 * @file post_processor_test.cpp
 * @brief Tests for post-processing functions (chorus drop, ritardando, final hit).
 */

#include "core/post_processor.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <set>
#include <vector>

#include "core/arrangement.h"
#include "core/chord.h"
#include "core/emotion_curve.h"
#include "core/harmony_context.h"
#include "core/i_chord_lookup.h"
#include "core/midi_track.h"
#include "core/note_source.h"
#include "core/post_processing_pipeline.h"
#include "core/preset_data.h"
#include "core/preset_types.h"
#include "core/section_properties.h"
#include "core/section_types.h"
#include "core/song.h"
#include "core/timing_constants.h"
#include "core/track_base.h"
#include "core/track_clash_gates.h"
#include "core/types.h"
#include "core/velocity.h"
#include "midisketch.h"
#include "test_support/stub_harmony_context.h"
#include "test_support/test_helpers.h"

namespace midisketch {
namespace {

// GM Drum Map constants
constexpr uint8_t KICK = 36;
constexpr uint8_t SNARE = 38;
constexpr uint8_t CRASH = 49;

/// A rhythm section played exactly as written.
const std::function<Tick(Tick)> kWrittenGrid = [](Tick tick) { return tick; };
/// A rhythm section played ahead of the written tick.
const std::function<Tick(Tick)> kEarlyGrid = [](Tick tick) { return tick - 9; };

// ============================================================================
// applyChorusDrop Tests
// ============================================================================

class ChorusDropTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // Create B section followed by Chorus
    Section b_section(SectionType::B);
    b_section.start_tick = 0;
    b_section.bars = 8;
    b_section.name = "B";

    Section chorus(SectionType::Chorus);
    chorus.start_tick = 8 * TICKS_PER_BAR;
    chorus.bars = 8;
    chorus.name = "Chorus";

    sections_ = {b_section, chorus};
  }

  std::vector<Section> sections_;
};

TEST_F(ChorusDropTest, TruncatesMelodicTracksInLastBeat) {
  // At B->Chorus transition, melodic tracks should have notes truncated
  // in the last beat (480 ticks) of the B section

  // Create chord track with notes extending through the drop zone
  MidiTrack chord_track;
  Tick drop_zone_start = 8 * TICKS_PER_BAR - TICKS_PER_BEAT;  // Last beat of B section
  // Note starting before drop zone, extending into it
  chord_track.addNote(
      NoteEventBuilder::create(drop_zone_start - TICKS_PER_BEAT, TICKS_PER_BEAT * 2, 60, 80));
  // Note starting in drop zone
  chord_track.addNote(
      NoteEventBuilder::create(drop_zone_start + TICKS_PER_BEAT / 2, TICKS_PER_BEAT / 2, 64, 80));

  MidiTrack drum_track;
  // Not processed by applyChorusDrop directly

  std::vector<MidiTrack*> tracks = {&chord_track};
  PostProcessor::applyChorusDrop(tracks, sections_, &drum_track);

  // Verify note starting before drop zone is truncated at drop zone boundary
  bool found_truncated = false;
  bool found_removed = true;
  for (const auto& note : chord_track.notes()) {
    if (note.start_tick < drop_zone_start) {
      // This note should be truncated
      EXPECT_LE(note.start_tick + note.duration, drop_zone_start)
          << "Note extending into drop zone should be truncated";
      found_truncated = true;
    }
    if (note.start_tick >= drop_zone_start && note.start_tick < 8 * TICKS_PER_BAR) {
      // Notes starting in drop zone should be removed
      found_removed = false;
    }
  }

  EXPECT_TRUE(found_truncated) << "Should have truncated notes";
  EXPECT_TRUE(found_removed) << "Notes starting in drop zone should be removed";
}

TEST_F(ChorusDropTest, PipelineIncludesAuxInDropZone) {
  Song song;
  song.setArrangement(Arrangement(sections_));

  Tick drop_zone_start = 8 * TICKS_PER_BAR - TICKS_PER_BEAT;
  song.aux().addNote(
      NoteEventBuilder::create(drop_zone_start - TICKS_PER_BEAT, TICKS_PER_BEAT * 2, 72, 80));
  song.aux().addNote(
      NoteEventBuilder::create(drop_zone_start + TICKS_PER_BEAT / 2, TICKS_PER_BEAT / 2, 76, 80));

  GeneratorParams params;
  params.humanize = false;

  test::StubHarmonyContext harmony;
  EmotionCurve emotion_curve;
  emotion_curve.plan(sections_, Mood::ModernPop);

  PostProcessingPipeline pipeline;
  PostProcessingPipeline::Context ctx{song, params, harmony, nullptr, emotion_curve};
  pipeline.run(ctx);

  bool found_truncated = false;
  for (const auto& note : song.aux().notes()) {
    EXPECT_FALSE(note.start_tick >= drop_zone_start && note.start_tick < 8 * TICKS_PER_BAR)
        << "Aux notes starting in the drop zone should be removed";
    if (note.start_tick < drop_zone_start) {
      EXPECT_LE(note.start_tick + note.duration, drop_zone_start)
          << "Aux notes extending into the drop zone should be truncated";
      found_truncated = true;
    }
  }

  EXPECT_TRUE(found_truncated);
}

TEST(PostProcessingPipelineTest, GradualBuildEntryDoesNotFadeLeadVocal) {
  Section intro(SectionType::Intro);
  intro.start_tick = 0;
  intro.bars = 2;
  intro.entry_pattern = EntryPattern::GradualBuild;

  Song song;
  song.setArrangement(Arrangement({intro}));
  song.vocal().addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 60, 100));
  song.chord().addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 60, 100));

  GeneratorParams params;
  params.humanize = false;
  params.mood = Mood::StraightPop;

  test::StubHarmonyContext harmony;
  EmotionCurve emotion_curve;
  emotion_curve.plan(song.arrangement().sections(), params.mood);

  PostProcessingPipeline pipeline;
  PostProcessingPipeline::Context ctx{song, params, harmony, nullptr, emotion_curve};
  pipeline.run(ctx);

  ASSERT_FALSE(song.vocal().notes().empty());
  ASSERT_FALSE(song.chord().notes().empty());

  EXPECT_GT(song.vocal().notes()[0].velocity, 70u)
      << "Lead vocal should not receive GradualBuild's 60% backing-track entry fade";
  EXPECT_LT(song.chord().notes()[0].velocity, song.vocal().notes()[0].velocity)
      << "Backing chord should still receive the GradualBuild entry fade";
}

namespace {

/// @brief Which of the arrival fixture's parts a run writes.
struct ArrivalParts {
  bool vocal = true;
  bool backing = true;
};

/// @brief Run the post-processing pipeline over a verse that steps up into a pre-chorus.
///
/// Each bar holds four quarter notes per written part at the given velocity, on the
/// chord and bass for the backing and on the vocal; the arrival is bar 2.
Song runArrivalPipeline(uint8_t backing_tail, uint8_t backing_entry, uint8_t vocal_tail,
                        uint8_t vocal_entry, ArrivalParts parts = {}) {
  Section verse(SectionType::A);
  verse.start_tick = 0;
  verse.bars = 2;
  verse.energy = SectionEnergy::Medium;
  Section pre_chorus(SectionType::B);
  pre_chorus.start_tick = 2 * TICKS_PER_BAR;
  pre_chorus.bars = 2;
  pre_chorus.energy = SectionEnergy::High;

  Song song;
  song.setArrangement(Arrangement({verse, pre_chorus}));
  auto fill = [](MidiTrack& track, Tick bar_start, uint8_t velocity, uint8_t pitch) {
    for (int beat = 0; beat < 4; ++beat) {
      track.addNote(NoteEventBuilder::create(bar_start + beat * TICKS_PER_BEAT, TICKS_PER_BEAT / 2,
                                             pitch, velocity));
    }
  };
  const Tick tail = TICKS_PER_BAR;
  const Tick entry = 2 * TICKS_PER_BAR;
  if (parts.backing) {
    fill(song.chord(), tail, backing_tail, 64);
    fill(song.chord(), entry, backing_entry, 64);
    fill(song.bass(), tail, backing_tail, 36);
    fill(song.bass(), entry, backing_entry, 36);
  }
  if (parts.vocal) {
    fill(song.vocal(), tail, vocal_tail, 72);
    fill(song.vocal(), entry, vocal_entry, 72);
  }

  GeneratorParams params;
  params.humanize = false;
  params.mood = Mood::StraightPop;

  test::StubHarmonyContext harmony;
  EmotionCurve emotion_curve;
  emotion_curve.plan(song.arrangement().sections(), params.mood);

  PostProcessingPipeline pipeline;
  PostProcessingPipeline::Context ctx{song, params, harmony, nullptr, emotion_curve};
  pipeline.run(ctx);
  return song;
}

/// @brief Mean velocity of the chord and bass notes starting inside one bar.
float backingBarMean(const Song& song, Tick bar_start) {
  int total = 0;
  int count = 0;
  for (const MidiTrack* track : {&song.chord(), &song.bass()}) {
    for (const auto& note : track->notes()) {
      if (note.start_tick < bar_start || note.start_tick >= bar_start + TICKS_PER_BAR) continue;
      total += note.velocity;
      ++count;
    }
  }
  return (count > 0) ? static_cast<float>(total) / static_cast<float>(count) : 0.0f;
}

std::vector<uint8_t> velocitiesOf(const MidiTrack& track) {
  std::vector<uint8_t> velocities;
  for (const auto& note : track.notes()) velocities.push_back(note.velocity);
  return velocities;
}

}  // namespace

TEST(PostProcessingPipelineTest, EntryLiftRaisesTheBackingAndLeavesALoudVocalEntryAsWritten) {
  // The backing enters an arrival well below its own tail while the singer's entry
  // is loud. The backing must still reach its tail, and the vocal must keep the
  // level its own writer and passes gave it.
  Song song = runArrivalPipeline(100, 60, 80, 110);
  Song vocal_alone = runArrivalPipeline(100, 60, 80, 110, {true, false});

  EXPECT_GE(backingBarMean(song, 2 * TICKS_PER_BAR), backingBarMean(song, TICKS_PER_BAR));
  EXPECT_EQ(velocitiesOf(song.vocal()), velocitiesOf(vocal_alone.vocal()));
}

TEST(PostProcessingPipelineTest, EntryLiftLeavesAQuietVocalEntryOverAFullBackingAlone) {
  // Only the vocal enters below its tail; the backing already arrives above its
  // own. Neither part is lifted.
  Song song = runArrivalPipeline(80, 90, 100, 50);
  Song vocal_alone = runArrivalPipeline(80, 90, 100, 50, {true, false});
  Song backing_alone = runArrivalPipeline(80, 90, 100, 50, {false, true});

  ASSERT_GE(backingBarMean(backing_alone, 2 * TICKS_PER_BAR),
            backingBarMean(backing_alone, TICKS_PER_BAR));
  EXPECT_EQ(velocitiesOf(song.vocal()), velocitiesOf(vocal_alone.vocal()));
  EXPECT_EQ(velocitiesOf(song.chord()), velocitiesOf(backing_alone.chord()));
  EXPECT_EQ(velocitiesOf(song.bass()), velocitiesOf(backing_alone.bass()));
}

TEST_F(ChorusDropTest, PreservesVocalTrack) {
  // Vocal track should NOT be truncated (preserved for pre-chorus lift effect)
  // Note: The applyChorusDrop function does not know which track is vocal,
  // so if vocal is passed in the tracks vector, it WOULD be processed.
  // The caller must exclude vocal from the tracks vector.
  // This test verifies that only passed tracks are modified.

  MidiTrack melodic_track;
  Tick drop_zone_start = 8 * TICKS_PER_BAR - TICKS_PER_BEAT;
  melodic_track.addNote(
      NoteEventBuilder::create(drop_zone_start - TICKS_PER_BEAT, TICKS_PER_BEAT * 2, 60, 80));

  MidiTrack vocal_track;
  vocal_track.addNote(
      NoteEventBuilder::create(drop_zone_start - TICKS_PER_BEAT, TICKS_PER_BEAT * 2, 72, 100));

  // Only pass melodic track, not vocal
  std::vector<MidiTrack*> tracks = {&melodic_track};
  PostProcessor::applyChorusDrop(tracks, sections_, nullptr);

  // Melodic track should be truncated
  bool melodic_truncated = false;
  for (const auto& note : melodic_track.notes()) {
    if (note.start_tick < drop_zone_start) {
      if (note.start_tick + note.duration <= drop_zone_start) {
        melodic_truncated = true;
      }
    }
  }
  EXPECT_TRUE(melodic_truncated) << "Melodic track should be truncated";

  // Vocal track should be preserved (not passed to applyChorusDrop)
  EXPECT_EQ(vocal_track.notes().size(), 1u) << "Vocal track should be unchanged";
  EXPECT_GT(vocal_track.notes()[0].duration, TICKS_PER_BEAT)
      << "Vocal note duration should be unchanged";
}

TEST_F(ChorusDropTest, DrumTrackRemainsUnaffected) {
  // Drum track notes should NOT be truncated (fill remains)

  MidiTrack drum_track;
  Tick drop_zone_start = 8 * TICKS_PER_BAR - TICKS_PER_BEAT;
  // Add drum notes in the drop zone
  drum_track.addNote(NoteEventBuilder::create(drop_zone_start, TICKS_PER_BEAT / 4, KICK, 100));
  drum_track.addNote(NoteEventBuilder::create(drop_zone_start + TICKS_PER_BEAT / 4,
                                              TICKS_PER_BEAT / 4, SNARE, 90));
  drum_track.addNote(NoteEventBuilder::create(drop_zone_start + TICKS_PER_BEAT / 2,
                                              TICKS_PER_BEAT / 4, SNARE, 95));

  MidiTrack chord_track;
  chord_track.addNote(
      NoteEventBuilder::create(drop_zone_start - TICKS_PER_BEAT, TICKS_PER_BEAT * 2, 60, 80));

  size_t original_drum_count = drum_track.notes().size();
  std::vector<MidiTrack*> tracks = {&chord_track};

  // drum_track is passed separately and should NOT be modified
  PostProcessor::applyChorusDrop(tracks, sections_, &drum_track);

  // Verify drum track is unchanged
  EXPECT_EQ(drum_track.notes().size(), original_drum_count)
      << "Drum notes should remain after chorus drop";

  // Verify drum notes in drop zone still exist
  int drums_in_drop_zone = 0;
  for (const auto& note : drum_track.notes()) {
    if (note.start_tick >= drop_zone_start) {
      drums_in_drop_zone++;
    }
  }
  EXPECT_GT(drums_in_drop_zone, 0) << "Drum fill should remain in drop zone";
}

TEST_F(ChorusDropTest, OnlyAffectsBToChorusTransition) {
  // Create A -> B section (no Chorus following)
  Section a_section(SectionType::A);
  a_section.start_tick = 0;
  a_section.bars = 8;

  Section b_section(SectionType::B);
  b_section.start_tick = 8 * TICKS_PER_BAR;
  b_section.bars = 8;

  std::vector<Section> no_chorus_sections = {a_section, b_section};

  MidiTrack chord_track;
  Tick b_last_beat = 16 * TICKS_PER_BAR - TICKS_PER_BEAT;
  chord_track.addNote(
      NoteEventBuilder::create(b_last_beat - TICKS_PER_BEAT, TICKS_PER_BEAT * 2, 60, 80));
  chord_track.addNote(
      NoteEventBuilder::create(b_last_beat + TICKS_PER_BEAT / 2, TICKS_PER_BEAT / 2, 64, 80));

  size_t original_count = chord_track.notes().size();
  Tick original_duration = chord_track.notes()[0].duration;

  std::vector<MidiTrack*> tracks = {&chord_track};
  PostProcessor::applyChorusDrop(tracks, no_chorus_sections, nullptr);

  // Notes should be unchanged since there's no Chorus following B
  EXPECT_EQ(chord_track.notes().size(), original_count)
      << "Notes should not be removed when no Chorus follows";
  EXPECT_EQ(chord_track.notes()[0].duration, original_duration)
      << "Note duration should be unchanged when no Chorus follows";
}

// ============================================================================
// applyRitDecrescendo Tests
// ============================================================================

class RitDecrescendoTest : public ::testing::Test {
 protected:
  void SetUp() override {
    Section outro(SectionType::Outro);
    outro.start_tick = 0;
    outro.bars = 8;
    outro.name = "Outro";

    sections_ = {outro};
  }

  std::vector<Section> sections_;
};

TEST_F(RitDecrescendoTest, VelocityDecrescendo) {
  // Velocities should decrease in the ritardando zone (decrescendo)
  // Duration should NOT change (tempo-based ritardando handles that)

  MidiTrack track;
  Tick rit_zone_start = 4 * TICKS_PER_BAR;  // Last 4 bars start
  uint8_t original_velocity = 100;
  Tick original_duration = TICKS_PER_BEAT;

  track.addNote(NoteEventBuilder::create(rit_zone_start, original_duration, 60, original_velocity));
  track.addNote(NoteEventBuilder::create(rit_zone_start + 2 * TICKS_PER_BAR, original_duration, 64,
                                         original_velocity));
  track.addNote(NoteEventBuilder::create(8 * TICKS_PER_BAR - TICKS_PER_BAR, original_duration, 67,
                                         original_velocity));

  std::vector<MidiTrack*> tracks = {&track};
  PostProcessor::applyRitDecrescendo(tracks, sections_);

  const auto& notes = track.notes();
  ASSERT_EQ(notes.size(), 3u);

  // Duration should be unchanged
  for (const auto& note : notes) {
    EXPECT_EQ(note.duration, original_duration) << "Duration should not be modified by decrescendo";
  }

  // First note: minimal reduction
  EXPECT_LE(notes[0].velocity, original_velocity) << "Velocity should not increase";

  // Middle note: more reduction
  EXPECT_LT(notes[1].velocity, notes[0].velocity) << "Middle note velocity should be lower";

  // The ending bar holds the level the decrescendo reached at the downbeat before it.
  EXPECT_EQ(notes[2].velocity, notes[1].velocity) << "The arrival should hold the last level";
  EXPECT_GE(notes[2].velocity, 30u) << "Velocity should not go below minimum threshold";
}

// Over an outro the closing decrescendo is the only shape: its bars wind down through
// the bar before the ending bar, and the ending bar holds that level.
TEST(RitDecrescendoOwnershipTest, AnOutroWindsDownOnceIntoItsEndingBar) {
  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 4;
  Section outro(SectionType::Outro);
  outro.start_tick = 4 * TICKS_PER_BAR;
  outro.bars = 4;
  const std::vector<Section> sections = {chorus, outro};

  MidiTrack track;
  for (int bar = 0; bar < 4; ++bar) {
    track.addNote(
        NoteEventBuilder::create(outro.start_tick + bar * TICKS_PER_BAR, TICKS_PER_BEAT, 60, 100));
  }
  std::vector<MidiTrack*> tracks = {&track};
  applyAllBarVelocityCurves(tracks, sections);
  PostProcessor::applyRitDecrescendo(tracks, sections);

  const auto& notes = track.notes();
  ASSERT_EQ(notes.size(), 4u);
  EXPECT_GE(notes[0].velocity, notes[1].velocity);
  EXPECT_GE(notes[1].velocity, notes[2].velocity);
  EXPECT_GT(notes[0].velocity, notes[2].velocity);
  EXPECT_EQ(notes[3].velocity, notes[2].velocity);
}

TEST_F(RitDecrescendoTest, OnlyAffectsOutroSection) {
  Section a_section(SectionType::A);
  a_section.start_tick = 0;
  a_section.bars = 8;

  std::vector<Section> non_outro_sections = {a_section};

  MidiTrack track;
  Tick original_duration = TICKS_PER_BEAT;
  uint8_t original_velocity = 100;
  track.addNote(
      NoteEventBuilder::create(4 * TICKS_PER_BAR, original_duration, 60, original_velocity));
  track.addNote(
      NoteEventBuilder::create(6 * TICKS_PER_BAR, original_duration, 64, original_velocity));

  std::vector<MidiTrack*> tracks = {&track};
  PostProcessor::applyRitDecrescendo(tracks, non_outro_sections);

  const auto& notes = track.notes();
  for (const auto& note : notes) {
    EXPECT_EQ(note.duration, original_duration)
        << "Duration should be unchanged in non-Outro section";
    EXPECT_EQ(note.velocity, original_velocity)
        << "Velocity should be unchanged in non-Outro section";
  }
}

// ============================================================================
// applyEnhancedFinalHit Tests
// ============================================================================

class EnhancedFinalHitTest : public ::testing::Test {
 protected:
  void SetUp() override {
    section_.start_tick = 0;
    section_.bars = 4;
    section_.exit_pattern = ExitPattern::FinalHit;
  }

  Section section_{SectionType::Outro};
  /// Permissive harmony: nothing clashes, no chord change, no boundary. Each
  /// test states the one constraint it is about on top of that.
  test::StubHarmonyContext harmony_;
};

TEST_F(EnhancedFinalHitTest, AddsKickAndCrashOnFinalBeat) {
  // On final beat, kick and crash should be present with velocity 110+

  MidiTrack drum_track;
  // Add some existing drum notes
  drum_track.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT / 2, KICK, 80));
  drum_track.addNote(NoteEventBuilder::create(TICKS_PER_BEAT, TICKS_PER_BEAT / 2, SNARE, 85));

  PostProcessor::applyEnhancedFinalHit(nullptr, &drum_track, nullptr, section_, harmony_,
                                       kWrittenGrid);

  Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;

  bool has_kick = false;
  bool has_crash = false;

  for (const auto& note : drum_track.notes()) {
    if (note.start_tick >= final_beat_start) {
      if (note.note == KICK) {
        has_kick = true;
        EXPECT_GE(note.velocity, 110u) << "Kick on final beat should have velocity 110+";
      }
      if (note.note == CRASH) {
        has_crash = true;
        EXPECT_GE(note.velocity, 110u) << "Crash on final beat should have velocity 110+";
      }
    }
  }

  EXPECT_TRUE(has_kick) << "Should have kick on final beat";
  EXPECT_TRUE(has_crash) << "Should have crash on final beat";
}

TEST_F(EnhancedFinalHitTest, ChordTrackSustainsFinalChordWhenNothingShortensIt) {
  // The section ends on the chord it states, so the final-beat voices are
  // written all the way to the section end. What can shorten that is harmony:
  // a clash with another track, or the chord itself moving before the end.
  // With neither present, the whole beat sustains.
  MidiTrack chord_track;
  Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  Tick original_duration = TICKS_PER_BEAT / 2;

  // Add chord notes on final beat
  chord_track.addNote(NoteEventBuilder::create(final_beat_start, original_duration, 60, 80));  // C
  chord_track.addNote(NoteEventBuilder::create(final_beat_start, original_duration, 64, 80));  // E
  chord_track.addNote(NoteEventBuilder::create(final_beat_start, original_duration, 67, 80));  // G

  Tick section_end = 4 * TICKS_PER_BAR;
  ASSERT_EQ(harmony_.getMaxSafeEnd(final_beat_start, 60, TrackRole::Chord, section_end),
            section_end)
      << "the fixture must let the sustain reach the section end";
  ASSERT_EQ(harmony_.analyzeChordBoundary(60, final_beat_start, TICKS_PER_BEAT).boundary_tick, 0u)
      << "the fixture must hold one chord through the final beat";

  PostProcessor::applyEnhancedFinalHit(nullptr, nullptr, &chord_track, section_, harmony_,
                                       kWrittenGrid);

  for (const auto& note : chord_track.notes()) {
    if (note.start_tick >= final_beat_start) {
      // Notes should be extended to section end
      Tick note_end = note.start_tick + note.duration;
      EXPECT_EQ(note_end, section_end)
          << "Chord notes on final beat should be sustained to section end";
      EXPECT_GE(note.velocity, 110u) << "Chord notes on final beat should have velocity 110+";
    }
  }
}

TEST_F(EnhancedFinalHitTest, TheFinalSustainStopsWhereTheChordItSpellsStops) {
  // The sustain is what the section ends on, so it is written toward the
  // section end. When the harmony moves again before that, a voice carried the
  // whole way spells the previous chord over the last one. Every note in this
  // track was created under ChordBoundaryPolicy::ClipAtBoundary, and the
  // extension has to answer the same question the creation did.
  Section section = section_;
  Arrangement arrangement({section});
  HarmonyContext harmony;
  harmony.initialize(arrangement, getChordProgression(0), Mood::StraightPop);

  const Tick section_end = 4 * TICKS_PER_BAR;
  const Tick last_bar_start = section_end - TICKS_PER_BAR;
  const Tick change_tick = section_end - TICKS_PER_BEAT;
  harmony.registerSecondaryDominant(change_tick, section_end, 2);
  ASSERT_EQ(harmony.getNextChordChangeTick(last_bar_start), change_tick)
      << "the fixture must move the harmony inside the last bar";

  MidiTrack chord_track;
  chord_track.addNote(NoteEventBuilder::create(last_bar_start, TICKS_PER_BEAT, 60, 80));
  harmony.registerTrack(chord_track, TrackRole::Chord);

  PostProcessor::applyEnhancedFinalHit(nullptr, nullptr, &chord_track, section, harmony,
                                       kWrittenGrid);

  ASSERT_EQ(chord_track.notes().size(), 1u);
  const NoteEvent& note = chord_track.notes()[0];
  EXPECT_LE(note.start_tick + note.duration, change_tick)
      << "the sustain reached " << note.start_tick + note.duration << ", past the chord change at "
      << change_tick;
  EXPECT_GT(note.duration, TICKS_PER_BEAT)
      << "the note should still be lengthened, just not past the chord it states";
}

TEST_F(EnhancedFinalHitTest, AnExtendedVoiceStopsWhereItsPitchIsStruckAgain) {
  // The last bar restates its chord on every beat. A voice stretched to the
  // section end is still sounding under each later strike of its own pitch,
  // and one channel sounds a pitch once: the output would hold the first
  // strike for the bar and never strike the final beat.
  MidiTrack chord_track;
  const Tick section_end = 4 * TICKS_PER_BAR;
  const Tick last_bar_start = section_end - TICKS_PER_BAR;
  const Tick final_beat_start = section_end - TICKS_PER_BEAT;
  for (Tick beat = last_bar_start; beat < section_end; beat += TICKS_PER_BEAT) {
    for (uint8_t pitch : {uint8_t{60}, uint8_t{64}, uint8_t{67}}) {
      chord_track.addNote(NoteEventBuilder::create(beat, TICKS_PER_BEAT / 2, pitch, 80));
    }
  }
  // A voice the bar does not strike again is free to ring through.
  const uint8_t held_pitch = 72;
  chord_track.addNote(NoteEventBuilder::create(last_bar_start, TICKS_PER_BEAT / 2, held_pitch, 80));

  PostProcessor::applyEnhancedFinalHit(nullptr, nullptr, &chord_track, section_, harmony_,
                                       kWrittenGrid);

  for (const auto& note : chord_track.notes()) {
    const Tick end = note.start_tick + note.duration;
    if (note.start_tick >= final_beat_start || note.note == held_pitch) {
      EXPECT_EQ(end, section_end) << "pitch " << static_cast<int>(note.note) << " struck at "
                                  << note.start_tick << " has nothing after it to stop for";
    } else {
      EXPECT_LE(end, note.start_tick + TICKS_PER_BEAT)
          << "pitch " << static_cast<int>(note.note) << " struck at " << note.start_tick
          << " rings to " << end << ", past the next strike of its own pitch";
    }
  }

  size_t strikes = 0;
  for (const auto& event : chord_track.toMidiEvents(0)) {
    if ((event.status & 0xF0) == 0x90) ++strikes;
  }
  EXPECT_EQ(strikes, chord_track.notes().size()) << "every strike the bar holds reaches the output";
}

TEST_F(EnhancedFinalHitTest, BoostsBassVelocity) {
  // Bass notes on final beat should have velocity 110+

  MidiTrack bass_track;
  Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;

  // Add bass note on final beat
  bass_track.addNote(NoteEventBuilder::create(final_beat_start, TICKS_PER_BEAT, 36, 80));

  PostProcessor::applyEnhancedFinalHit(&bass_track, nullptr, nullptr, section_, harmony_,
                                       kWrittenGrid);

  for (const auto& note : bass_track.notes()) {
    if (note.start_tick >= final_beat_start) {
      EXPECT_GE(note.velocity, 110u) << "Bass note on final beat should have velocity 110+";
    }
  }
}

// A bass note the grid plays ahead of the final beat is the final hit: it is
// lifted, and no second note is struck under it on the written beat.
TEST_F(EnhancedFinalHitTest, ABassNotePlayedEarlyIsTheFinalHit) {
  const Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  MidiTrack bass_track;
  bass_track.addNote(
      NoteEventBuilder::create(kEarlyGrid(final_beat_start), TICKS_PER_BEAT, 36, 80));

  PostProcessor::applyEnhancedFinalHit(&bass_track, nullptr, nullptr, section_, harmony_,
                                       kEarlyGrid);

  ASSERT_EQ(bass_track.notes().size(), 1u);
  EXPECT_EQ(bass_track.notes()[0].start_tick, kEarlyGrid(final_beat_start));
  EXPECT_GE(bass_track.notes()[0].velocity, 110u);
}

// The kit is on the same grid: a kick and a crash played early are the final
// hit, and neither is struck again on the written beat.
TEST_F(EnhancedFinalHitTest, AKickAndCrashPlayedEarlyAreTheFinalHit) {
  const Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  MidiTrack drum_track;
  drum_track.addNote(
      NoteEventBuilder::create(kEarlyGrid(final_beat_start), TICKS_PER_BEAT / 2, KICK, 80));
  drum_track.addNote(
      NoteEventBuilder::create(kEarlyGrid(final_beat_start), TICKS_PER_BEAT, CRASH, 80));

  PostProcessor::applyEnhancedFinalHit(nullptr, &drum_track, nullptr, section_, harmony_,
                                       kEarlyGrid);

  ASSERT_EQ(drum_track.notes().size(), 2u);
  for (const auto& note : drum_track.notes()) {
    EXPECT_EQ(note.start_tick, kEarlyGrid(final_beat_start)) << "note " << int(note.note);
    EXPECT_GE(note.velocity, 110u) << "note " << int(note.note);
  }
}

// A note the pass strikes goes where the grid plays the final beat, so the
// added kick, crash and bass root share one tick with the rest of the kit.
TEST_F(EnhancedFinalHitTest, AddedNotesAreStruckOnThePlayedFinalBeat) {
  const Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  const Tick played = kEarlyGrid(final_beat_start);
  MidiTrack bass_track;
  MidiTrack drum_track;
  drum_track.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT / 2, KICK, 80));

  PostProcessor::applyEnhancedFinalHit(&bass_track, &drum_track, nullptr, section_, harmony_,
                                       kEarlyGrid);

  ASSERT_EQ(bass_track.notes().size(), 1u);
  EXPECT_EQ(bass_track.notes()[0].start_tick, played);
  EXPECT_EQ(bass_track.notes()[0].start_tick + bass_track.notes()[0].duration, 4 * TICKS_PER_BAR);
  size_t struck = 0;
  for (const auto& note : drum_track.notes()) {
    if (note.start_tick == 0) continue;
    ++struck;
    EXPECT_EQ(note.start_tick, played) << "note " << int(note.note);
  }
  EXPECT_EQ(struck, 2u);
}

// The hit is a tick, not a beat. A kick speaks and stops, so one on the last
// sixteenth is a pickup and the kit is still owed its kick on the beat. A crash
// rings: one later in the beat stands for the beat, and a second would double
// it. The pickup keeps the level it was written at.
TEST_F(EnhancedFinalHitTest, AKickLaterInTheBeatIsNotTheHitAndACrashThereIsNotDoubled) {
  const Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  const Tick pickup = final_beat_start + 3 * TICK_SIXTEENTH;
  MidiTrack drum_track;
  drum_track.addNote(NoteEventBuilder::create(pickup, TICK_SIXTEENTH, KICK, 80));
  drum_track.addNote(NoteEventBuilder::create(pickup, TICK_SIXTEENTH, CRASH, 80));

  PostProcessor::applyEnhancedFinalHit(nullptr, &drum_track, nullptr, section_, harmony_,
                                       kWrittenGrid);

  size_t kicks_on_hit = 0;
  size_t crashes = 0;
  for (const auto& note : drum_track.notes()) {
    if (note.note == KICK && note.start_tick == final_beat_start) ++kicks_on_hit;
    if (note.note == CRASH) ++crashes;
    if (note.start_tick == pickup) {
      EXPECT_EQ(note.velocity, 80u) << "pickup " << int(note.note);
    }
  }
  EXPECT_EQ(kicks_on_hit, 1u);
  EXPECT_EQ(crashes, 1u);
}

// With no crash anywhere in the beat the hit gets its own, on the tick, beside
// the kick a later kick did not stand in for.
TEST_F(EnhancedFinalHitTest, ACrashIsStruckOnTheHitWhenNoneSoundsInTheBeat) {
  const Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  MidiTrack drum_track;
  drum_track.addNote(
      NoteEventBuilder::create(final_beat_start + 3 * TICK_SIXTEENTH, TICK_SIXTEENTH, KICK, 80));

  PostProcessor::applyEnhancedFinalHit(nullptr, &drum_track, nullptr, section_, harmony_,
                                       kWrittenGrid);

  size_t kicks_on_hit = 0;
  size_t crashes_on_hit = 0;
  size_t crashes = 0;
  for (const auto& note : drum_track.notes()) {
    if (note.note == CRASH) ++crashes;
    if (note.start_tick != final_beat_start) continue;
    if (note.note == KICK) ++kicks_on_hit;
    if (note.note == CRASH) ++crashes_on_hit;
  }
  EXPECT_EQ(kicks_on_hit, 1u);
  EXPECT_EQ(crashes_on_hit, 1u);
  EXPECT_EQ(crashes, 1u);
}

// The same for the bass: the root is struck on the beat, rings until the bass's
// own pickup and no further, and the pickup is not lifted to the hit's level.
TEST_F(EnhancedFinalHitTest, ABassPickupIsNotTheHitAndEndsTheRootStruckBeforeIt) {
  const Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  const Tick pickup = final_beat_start + TICK_EIGHTH;
  MidiTrack bass_track;
  bass_track.addNote(NoteEventBuilder::create(pickup, TICK_EIGHTH, 43, 80));

  PostProcessor::applyEnhancedFinalHit(&bass_track, nullptr, nullptr, section_, harmony_,
                                       kWrittenGrid);

  ASSERT_EQ(bass_track.notes().size(), 2u);
  for (const auto& note : bass_track.notes()) {
    if (note.start_tick == pickup) {
      EXPECT_EQ(note.velocity, 80u);
    } else {
      EXPECT_EQ(note.start_tick, final_beat_start);
      EXPECT_EQ(note.start_tick + note.duration, pickup);
      EXPECT_GT(note.velocity, 80u);
    }
  }
}

// One level for the hit, whichever track strikes it, and only for the strike on
// the hit: a later strike in the beat stays as written in the bass, the kit and
// the chord alike.
TEST_F(EnhancedFinalHitTest, TheHitHasOneLevelAndOnlyTheHitTakesIt) {
  const Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  const Tick later = final_beat_start + TICK_EIGHTH;
  MidiTrack bass_track;
  MidiTrack drum_track;
  MidiTrack chord_track;
  for (Tick tick : {final_beat_start, later}) {
    bass_track.addNote(NoteEventBuilder::create(tick, TICK_EIGHTH, 36, 70));
    drum_track.addNote(NoteEventBuilder::create(tick, TICK_EIGHTH, KICK, 75));
    drum_track.addNote(NoteEventBuilder::create(tick, TICK_EIGHTH, SNARE, 76));
    drum_track.addNote(NoteEventBuilder::create(tick, TICK_EIGHTH, CRASH, 77));
  }
  chord_track.addNote(NoteEventBuilder::create(final_beat_start, TICK_EIGHTH, 60, 60));
  chord_track.addNote(NoteEventBuilder::create(later, TICK_EIGHTH, 64, 61));

  PostProcessor::applyEnhancedFinalHit(&bass_track, &drum_track, &chord_track, section_, harmony_,
                                       kWrittenGrid);

  std::set<uint8_t> hit_levels;
  size_t later_strikes = 0;
  for (const MidiTrack* track : {&bass_track, &drum_track, &chord_track}) {
    for (const auto& note : track->notes()) {
      if (note.start_tick == final_beat_start) {
        hit_levels.insert(note.velocity);
      } else {
        ++later_strikes;
        EXPECT_LT(note.velocity, 80u) << "pitch " << int(note.note) << " after the hit";
      }
    }
  }
  EXPECT_EQ(later_strikes, 5u);
  ASSERT_EQ(hit_levels.size(), 1u) << "the bass, the kit and the chord share the hit's level";
  EXPECT_GT(*hit_levels.begin(), 80u);
}

TEST(EnhancedFinalHitCorpusTest, NoSectionEndsOnAChordVoiceFromTheChordBefore) {
  // Read off generated songs rather than a fixture: the sustain is written into
  // the last bar of every section that ends on a final hit, and a voice carried
  // past the chord change there sounds the previous chord under the last one.
  size_t songs = 0;
  size_t notes_in_last_bars = 0;
  for (int blueprint = 0; blueprint < 10; ++blueprint) {
    for (uint32_t seed : {11u, 22u, 33u}) {
      SongConfig config = createDefaultSongConfig(0);
      config.seed = seed;
      config.blueprint_id = static_cast<uint8_t>(blueprint);

      MidiSketch sketch;
      sketch.generateFromConfig(config);
      const Song& song = sketch.getSong();
      const IHarmonyContext& harmony = sketch.getHarmonyContext();
      ++songs;

      for (const Section& section : song.arrangement().sections()) {
        const Tick end = section.start_tick + static_cast<Tick>(section.bars) * TICKS_PER_BAR;
        const Tick last_bar = end > TICKS_PER_BAR ? end - TICKS_PER_BAR : 0;
        for (const NoteEvent& note : song.chord().notes()) {
          if (note.start_tick < last_bar || note.start_tick >= end) continue;
          ++notes_in_last_bars;
          const ChordBoundaryInfo info =
              harmony.analyzeChordBoundary(note.note, note.start_tick, note.duration);
          if (info.boundary_tick == 0) continue;
          EXPECT_EQ(info.overlap_ticks, 0u)
              << "blueprint " << blueprint << " seed " << seed << ": chord "
              << static_cast<int>(note.note) << " at " << note.start_tick << " sounds "
              << info.overlap_ticks << " ticks past the chord change at " << info.boundary_tick;
        }
      }
    }
  }
  ASSERT_EQ(songs, 30u);
  ASSERT_GT(notes_in_last_bars, 0u) << "the corpus must reach the notes this asserts about";
}

TEST_F(EnhancedFinalHitTest, OnlyAppliesWhenExitPatternIsFinalHit) {
  // Should not modify tracks if exit_pattern is not FinalHit

  Section other_section(SectionType::Outro);
  other_section.start_tick = 0;
  other_section.bars = 4;
  other_section.exit_pattern = ExitPattern::None;

  MidiTrack drum_track;
  size_t original_count = drum_track.notes().size();

  PostProcessor::applyEnhancedFinalHit(nullptr, &drum_track, nullptr, other_section, harmony_,
                                       kWrittenGrid);

  EXPECT_EQ(drum_track.notes().size(), original_count)
      << "Should not add notes when exit_pattern is not FinalHit";
}

TEST_F(EnhancedFinalHitTest, AddsMissingKickOnFinalBeat) {
  // If no kick exists on final beat, one should be added

  MidiTrack drum_track;
  // Add notes but NOT on the final beat
  drum_track.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT / 2, KICK, 80));
  drum_track.addNote(NoteEventBuilder::create(TICKS_PER_BAR, TICKS_PER_BEAT / 2, SNARE, 85));

  PostProcessor::applyEnhancedFinalHit(nullptr, &drum_track, nullptr, section_, harmony_,
                                       kWrittenGrid);

  Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  Tick section_end = 4 * TICKS_PER_BAR;

  bool has_kick_on_final = false;
  for (const auto& note : drum_track.notes()) {
    if (note.note == KICK && note.start_tick >= final_beat_start && note.start_tick < section_end) {
      has_kick_on_final = true;
      EXPECT_GE(note.velocity, 110u) << "Added kick should have velocity 110+";
      break;
    }
  }

  EXPECT_TRUE(has_kick_on_final) << "Should add kick on final beat if missing";
}

// ============================================================================
// SustainPatternTest Tests
// ============================================================================

class SustainPatternTest : public ::testing::Test {
 protected:
  void SetUp() override {
    section_.start_tick = 0;
    section_.bars = 4;
    section_.exit_pattern = ExitPattern::Sustain;
  }

  Section section_{SectionType::B};
};

TEST_F(SustainPatternTest, ExtendsSingleNoteToSectionEnd) {
  // Single chord in last bar should extend to section end
  MidiTrack track;
  Tick section_end = 4 * TICKS_PER_BAR;
  Tick last_bar_start = section_end - TICKS_PER_BAR;

  // Add single chord at start of last bar
  track.addNote(NoteEventBuilder::create(last_bar_start, TICKS_PER_BEAT, 60, 80));  // C
  track.addNote(NoteEventBuilder::create(last_bar_start, TICKS_PER_BEAT, 64, 80));  // E
  track.addNote(NoteEventBuilder::create(last_bar_start, TICKS_PER_BEAT, 67, 80));  // G

  std::vector<MidiTrack*> tracks = {&track};
  std::vector<Section> sections = {section_};
  PostProcessor::applyAllExitPatterns(tracks, sections);

  // All notes should extend to section end
  for (const auto& note : track.notes()) {
    Tick note_end = note.start_tick + note.duration;
    EXPECT_EQ(note_end, section_end) << "Single chord notes should extend to section end";
  }
}

TEST_F(SustainPatternTest, PreventsSustainOverlapWithMultipleChords) {
  // Two chords per bar (subdivision=2): G at beats 1-2, Am at beats 3-4
  // G should NOT extend past Am's start
  MidiTrack track;
  Tick section_end = 4 * TICKS_PER_BAR;
  Tick last_bar_start = section_end - TICKS_PER_BAR;
  Tick half_bar = TICKS_PER_BAR / 2;

  // First chord (G) at beat 1 of last bar
  track.addNote(NoteEventBuilder::create(last_bar_start, half_bar, 67, 80));  // G
  track.addNote(NoteEventBuilder::create(last_bar_start, half_bar, 71, 80));  // B
  track.addNote(NoteEventBuilder::create(last_bar_start, half_bar, 74, 80));  // D

  // Second chord (Am) at beat 3 of last bar
  Tick second_chord_start = last_bar_start + half_bar;
  track.addNote(NoteEventBuilder::create(second_chord_start, half_bar, 69, 80));  // A
  track.addNote(NoteEventBuilder::create(second_chord_start, half_bar, 72, 80));  // C
  track.addNote(NoteEventBuilder::create(second_chord_start, half_bar, 76, 80));  // E

  std::vector<MidiTrack*> tracks = {&track};
  std::vector<Section> sections = {section_};
  PostProcessor::applyAllExitPatterns(tracks, sections);

  // Check that first chord notes end at or before second chord start
  // Check that second chord notes extend to section end
  for (const auto& note : track.notes()) {
    Tick note_end = note.start_tick + note.duration;
    if (note.start_tick == last_bar_start) {
      // First chord should NOT extend past second chord start
      EXPECT_LE(note_end, second_chord_start) << "First chord should not overlap with second chord";
    } else if (note.start_tick == second_chord_start) {
      // Second chord should extend to section end
      EXPECT_EQ(note_end, section_end) << "Second chord should extend to section end";
    }
  }
}

TEST_F(SustainPatternTest, HandlesNotesAlreadyExtendedBeyondNextNote) {
  // Edge case: note with duration that already extends past next note's start
  MidiTrack track;
  Tick section_end = 4 * TICKS_PER_BAR;
  Tick last_bar_start = section_end - TICKS_PER_BAR;

  // First note with very long duration (extends past next note)
  track.addNote(NoteEventBuilder::create(last_bar_start, TICKS_PER_BAR, 60, 80));

  // Second note at half bar
  Tick second_note_start = last_bar_start + TICKS_PER_BAR / 2;
  track.addNote(NoteEventBuilder::create(second_note_start, TICKS_PER_BEAT, 64, 80));

  std::vector<MidiTrack*> tracks = {&track};
  std::vector<Section> sections = {section_};
  PostProcessor::applyAllExitPatterns(tracks, sections);

  // First note should be truncated to second note's start
  // Second note should extend to section end
  for (const auto& note : track.notes()) {
    Tick note_end = note.start_tick + note.duration;
    if (note.start_tick == last_bar_start) {
      EXPECT_EQ(note_end, second_note_start)
          << "First note should be truncated to second note's start";
    } else if (note.start_tick == second_note_start) {
      EXPECT_EQ(note_end, section_end) << "Second note should extend to section end";
    }
  }
}

TEST_F(SustainPatternTest, HandlesNotesOutsideLastBar) {
  // Notes outside the last bar should not be affected
  MidiTrack track;
  Tick section_end = 4 * TICKS_PER_BAR;
  Tick last_bar_start = section_end - TICKS_PER_BAR;
  Tick original_duration = TICKS_PER_BEAT;

  // Note before last bar (should be unchanged)
  track.addNote(
      NoteEventBuilder::create(last_bar_start - TICKS_PER_BAR, original_duration, 60, 80));

  // Note in last bar (should be extended)
  track.addNote(NoteEventBuilder::create(last_bar_start, original_duration, 64, 80));

  std::vector<MidiTrack*> tracks = {&track};
  std::vector<Section> sections = {section_};
  PostProcessor::applyAllExitPatterns(tracks, sections);

  for (const auto& note : track.notes()) {
    if (note.start_tick < last_bar_start) {
      // Note before last bar should be unchanged
      EXPECT_EQ(note.duration, original_duration) << "Notes before last bar should not be modified";
    } else {
      // Note in last bar should be extended to section end
      Tick note_end = note.start_tick + note.duration;
      EXPECT_EQ(note_end, section_end) << "Notes in last bar should extend to section end";
    }
  }
}

// ============================================================================
// Integration Tests
// ============================================================================

TEST(PostProcessorIntegrationTest, ChorusDropAndRitDecrescendoDoNotInterfere) {
  // Test that both effects can be applied to different sections without conflict

  Section b_section(SectionType::B);
  b_section.start_tick = 0;
  b_section.bars = 8;

  Section chorus(SectionType::Chorus);
  chorus.start_tick = 8 * TICKS_PER_BAR;
  chorus.bars = 8;

  Section outro(SectionType::Outro);
  outro.start_tick = 16 * TICKS_PER_BAR;
  outro.bars = 4;

  std::vector<Section> sections = {b_section, chorus, outro};

  MidiTrack track;
  // Add notes in B section (affected by chorus drop)
  Tick b_drop_zone = 8 * TICKS_PER_BAR - TICKS_PER_BEAT;
  track.addNote(NoteEventBuilder::create(b_drop_zone - TICKS_PER_BEAT, TICKS_PER_BEAT * 2, 60, 80));

  // Add notes in Outro section (affected by decrescendo)
  Tick outro_rit_zone = 20 * TICKS_PER_BAR - 4 * TICKS_PER_BAR;
  track.addNote(NoteEventBuilder::create(outro_rit_zone, TICKS_PER_BEAT, 72, 90));
  track.addNote(NoteEventBuilder::create(19 * TICKS_PER_BAR, TICKS_PER_BEAT, 72, 90));

  std::vector<MidiTrack*> tracks = {&track};

  // Apply both effects
  PostProcessor::applyChorusDrop(tracks, sections, nullptr);
  PostProcessor::applyRitDecrescendo(tracks, sections);

  // Verify both effects were applied appropriately
  bool found_truncated_b = false;
  bool found_decrescendo_outro = false;

  for (const auto& note : track.notes()) {
    if (note.start_tick < 8 * TICKS_PER_BAR) {
      Tick note_end = note.start_tick + note.duration;
      if (note_end <= b_drop_zone) {
        found_truncated_b = true;
      }
    }
    // Outro notes should have reduced velocity (decrescendo)
    if (note.start_tick >= outro_rit_zone) {
      if (note.velocity < 90) {
        found_decrescendo_outro = true;
      }
    }
  }

  EXPECT_TRUE(found_truncated_b) << "B section note should be truncated by chorus drop";
  EXPECT_TRUE(found_decrescendo_outro)
      << "Outro note should have reduced velocity from decrescendo";
}

// ============================================================================
// Enhanced FinalHit Bass Pitch Resolution Tests
// ============================================================================

TEST_F(EnhancedFinalHitTest, BassPitchUsesCollisionCheckWhenHarmonyProvided) {
  // When harmony context reports collision for default C2 (36), the function
  // should find a safe alternative via getSafePitchCandidates.

  test::StubHarmonyContext harmony;
  // Mark all pitches as unsafe to force collision resolution
  harmony.setAllPitchesSafe(false);
  // Provide chord tones so getSafePitchCandidates can find alternatives
  harmony.setChordTones({0, 4, 7});  // C major triad

  MidiTrack bass_track;  // Empty - no existing bass note on final beat

  PostProcessor::applyEnhancedFinalHit(&bass_track, nullptr, nullptr, section_, harmony,
                                       kWrittenGrid);

  // Bass note should still be added (collision check is best-effort)
  EXPECT_FALSE(bass_track.notes().empty())
      << "Should still add bass note even when collision detected";

  // Verify it was placed on the final beat
  Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  bool has_final_bass = false;
  for (const auto& note : bass_track.notes()) {
    if (note.start_tick == final_beat_start) {
      has_final_bass = true;
    }
  }
  EXPECT_TRUE(has_final_bass) << "Bass note should be on final beat";
}

TEST_F(EnhancedFinalHitTest, BassPitchUnchangedWhenSafe) {
  // When harmony context reports the default pitch as safe,
  // the bass note should keep the default C2 (36).

  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordTones({0, 4, 7});

  MidiTrack bass_track;  // Empty - forces adding a new note

  PostProcessor::applyEnhancedFinalHit(&bass_track, nullptr, nullptr, section_, harmony,
                                       kWrittenGrid);

  Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  for (const auto& note : bass_track.notes()) {
    if (note.start_tick == final_beat_start) {
      EXPECT_EQ(note.note, 36u) << "Bass note should remain C2 (36) when pitch is safe";
    }
  }
}

TEST_F(EnhancedFinalHitTest, AddedBassNoteIsRegisteredWithHarmony) {
  // A pitched note this pass creates has to become visible to the harmony
  // context, or every later query reasons about a texture that is missing it.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordTones({0, 4, 7});

  MidiTrack bass_track;  // Empty - forces a new note
  int before = harmony.getRegisteredNoteCount();

  PostProcessor::applyEnhancedFinalHit(&bass_track, nullptr, nullptr, section_, harmony,
                                       kWrittenGrid);

  ASSERT_FALSE(bass_track.notes().empty());
  EXPECT_GT(harmony.getRegisteredNoteCount(), before)
      << "The final-hit bass note was added to the track without being registered";
}

TEST_F(EnhancedFinalHitTest, AddedBassNoteIsRegisteredEvenWhenNothingIsSafe) {
  // The ending keeps its bass when no pitch is safe, and that fallback note is
  // registered too: a note that sounds must never be invisible to harmony.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(false);
  harmony.setChordTones({0, 4, 7});

  MidiTrack bass_track;
  int before = harmony.getRegisteredNoteCount();

  PostProcessor::applyEnhancedFinalHit(&bass_track, nullptr, nullptr, section_, harmony,
                                       kWrittenGrid);

  ASSERT_FALSE(bass_track.notes().empty());
  EXPECT_GT(harmony.getRegisteredNoteCount(), before)
      << "The fallback final-hit bass note bypassed harmony registration";
}

TEST_F(EnhancedFinalHitTest, BassFallsBackToTheRootWhenNoPitchIsSafe) {
  // An ending without its bass is worse than an ending whose bass is not the
  // pitch the search would have preferred, so when the search finds nothing the
  // default C2 root goes in rather than nothing at all.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(false);
  harmony.setChordTones({0, 4, 7});

  MidiTrack bass_track;  // Empty

  PostProcessor::applyEnhancedFinalHit(&bass_track, nullptr, nullptr, section_, harmony,
                                       kWrittenGrid);

  Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  bool has_final_bass = false;
  for (const auto& note : bass_track.notes()) {
    if (note.start_tick == final_beat_start) {
      has_final_bass = true;
      EXPECT_EQ(note.note, 36u) << "Bass note should be C2 (36) when the search found nothing safe";
    }
  }
  EXPECT_TRUE(has_final_bass) << "The ending must keep its bass even when no pitch is safe";
}

// ============================================================================
// Provenance Tests
// ============================================================================

#ifdef MIDISKETCH_NOTE_PROVENANCE

TEST_F(EnhancedFinalHitTest, AddedNotesHavePostProcessProvenance) {
  // Notes added by applyEnhancedFinalHit should have provenance set

  MidiTrack bass_track;
  MidiTrack drum_track;
  // Add a note so drum_track is not empty (required for applyEnhancedFinalHit)
  drum_track.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT / 2, KICK, 80));

  harmony_.setChordDegree(4);

  PostProcessor::applyEnhancedFinalHit(&bass_track, &drum_track, nullptr, section_, harmony_,
                                       kWrittenGrid);

  Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;

  // The bass note is pitched, so it is created through the harmony-aware API
  // and its provenance names the chord it was created under. The drum notes
  // below are unpitched and carry no chord.
  for (const auto& note : bass_track.notes()) {
    if (note.start_tick >= final_beat_start) {
      EXPECT_EQ(note.prov_source, static_cast<uint8_t>(NoteSource::PostProcess))
          << "Added bass note should have PostProcess provenance";
      EXPECT_EQ(note.prov_lookup_tick, final_beat_start)
          << "prov_lookup_tick should match start tick";
      EXPECT_EQ(note.prov_original_pitch, note.note)
          << "prov_original_pitch should match note pitch";
      EXPECT_EQ(note.prov_chord_degree, 4)
          << "prov_chord_degree should record the degree harmony reported at the final beat";
    }
  }

  // Check drum notes provenance (kick and crash)
  for (const auto& note : drum_track.notes()) {
    if (note.start_tick >= final_beat_start) {
      EXPECT_EQ(note.prov_source, static_cast<uint8_t>(NoteSource::PostProcess))
          << "Added drum note should have PostProcess provenance";
      EXPECT_EQ(note.prov_lookup_tick, final_beat_start)
          << "prov_lookup_tick should match start tick";
      EXPECT_EQ(note.prov_original_pitch, note.note)
          << "prov_original_pitch should match note pitch";
      EXPECT_EQ(note.prov_chord_degree, -1) << "an unpitched drum note names no chord";
    }
  }
}

TEST_F(EnhancedFinalHitTest, BassPitchProvenanceTracksOriginalWhenCollisionResolved) {
  // When collision resolution changes the pitch, prov_original_pitch should
  // still record the default C2 (36) for debugging.

  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(false);
  harmony.setChordTones({0, 4, 7});

  MidiTrack bass_track;

  PostProcessor::applyEnhancedFinalHit(&bass_track, nullptr, nullptr, section_, harmony,
                                       kWrittenGrid);

  Tick final_beat_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  for (const auto& note : bass_track.notes()) {
    if (note.start_tick == final_beat_start) {
      EXPECT_EQ(note.prov_original_pitch, 36u)
          << "prov_original_pitch should record original C2 before collision resolution";
      EXPECT_EQ(note.prov_source, static_cast<uint8_t>(NoteSource::PostProcess))
          << "Source should be PostProcess";
    }
  }
}

TEST_F(ChorusDropTest, DrumHitCrashHasPostProcessProvenance) {
  // Crash cymbal added by DrumHit style should have provenance set

  MidiTrack track;
  // Add notes in B section
  track.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 60, 80));

  MidiTrack drum_track;
  // Add a note so drum_track is not empty
  drum_track.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT / 2, KICK, 80));

  std::vector<MidiTrack*> tracks = {&track};

  // Apply with DrumHit style to add crash at chorus entry
  PostProcessor::applyChorusDrop(tracks, sections_, &drum_track, ChorusDropStyle::DrumHit);

  Tick chorus_start = sections_[1].start_tick;

  bool found_crash = false;
  for (const auto& note : drum_track.notes()) {
    if (note.start_tick == chorus_start && note.note == CRASH) {
      found_crash = true;
      EXPECT_EQ(note.prov_source, static_cast<uint8_t>(NoteSource::PostProcess))
          << "Added crash should have PostProcess provenance";
      EXPECT_EQ(note.prov_lookup_tick, chorus_start)
          << "prov_lookup_tick should match chorus start";
      EXPECT_EQ(note.prov_original_pitch, CRASH) << "prov_original_pitch should be CRASH";
      EXPECT_EQ(note.prov_chord_degree, -1)
          << "prov_chord_degree should be -1 for PostProcessor notes";
    }
  }

  EXPECT_TRUE(found_crash) << "DrumHit style should add crash at chorus entry";
}

#endif  // MIDISKETCH_NOTE_PROVENANCE

// ============================================================================
// Micro-Timing Offset Tests
// ============================================================================

TEST(MicroTimingTest, VocalTimingVariesByPhrasePosition) {
  // Vocal timing offsets are capped to ±2 ticks for pitch accuracy.
  // Human body timing model still runs, but final offset is clamped.
  MidiTrack vocal, bass, drums;

  // Create 4-bar section
  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  // Add notes at different phrase positions
  Tick phrase_start_tick = 0;
  vocal.addNote(NoteEventBuilder::create(phrase_start_tick, TICKS_PER_BEAT, 60, 80));
  Tick phrase_middle_tick = TICKS_PER_BAR * 2;
  vocal.addNote(NoteEventBuilder::create(phrase_middle_tick, TICKS_PER_BEAT, 62, 80));
  Tick phrase_end_tick = TICKS_PER_BAR * 3;
  vocal.addNote(NoteEventBuilder::create(phrase_end_tick, TICKS_PER_BEAT, 64, 80));

  Tick orig_start = vocal.notes()[0].start_tick;
  Tick orig_middle = vocal.notes()[1].start_tick;
  Tick orig_end = vocal.notes()[2].start_tick;

  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, &sections);

  // All vocal offsets capped to ±2 ticks
  // Ticks are unsigned, so a backward shift would wrap instead of going
  // negative and slip past a non-negativity check. The offsets are compared as
  // signed values so that "forward lean" is actually what is asserted.
  int start_offset = static_cast<int>(vocal.notes()[0].start_tick) - static_cast<int>(orig_start);
  int middle_offset = static_cast<int>(vocal.notes()[1].start_tick) - static_cast<int>(orig_middle);
  int end_offset = static_cast<int>(vocal.notes()[2].start_tick) - static_cast<int>(orig_end);

  EXPECT_GE(start_offset, 0) << "Vocal offset should be non-negative (forward lean)";
  EXPECT_LE(start_offset, 2) << "Vocal offset capped at +2";
  EXPECT_GE(middle_offset, 0);
  EXPECT_LE(middle_offset, 2);
  EXPECT_GE(end_offset, 0);
  EXPECT_LE(end_offset, 2);
}

TEST(MicroTimingTest, VocalTimingDisabled) {
  // Vocal timing offsets are disabled: vocal is a reference track
  // (Vocaloid=precise, recorded=pre-humanized). No offset applied.
  MidiTrack vocal, bass, drums;

  Tick start_tick = TICKS_PER_BAR;
  vocal.addNote(NoteEventBuilder::create(start_tick, TICKS_PER_BEAT, 60, 80));

  Tick orig = vocal.notes()[0].start_tick;

  // Apply without sections (nullptr)
  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, nullptr);

  // Vocal timing is disabled - no offset applied
  EXPECT_EQ(vocal.notes()[0].start_tick, orig) << "Vocal timing disabled, no offset";
}

TEST(MicroTimingTest, BassAlwaysLaysBack) {
  // Bass should always get +4 offset regardless of sections.
  MidiTrack vocal, bass, drums;

  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick start_tick = TICKS_PER_BAR;
  bass.addNote(NoteEventBuilder::create(start_tick, TICKS_PER_BEAT, 36, 80));

  Tick orig = bass.notes()[0].start_tick;

  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, &sections);

  EXPECT_EQ(bass.notes()[0].start_tick, orig + 4) << "Bass should lay back by 4 ticks";
}

TEST(MicroTimingTest, DrumTimingByInstrument) {
  // Hi-hat pushes ahead, snare lays back, kick is tight
  // Now with beat-position-aware timing for enhanced "pocket" feel
  MidiTrack vocal, bass, drums;

  constexpr uint8_t HH = 42;  // Closed hi-hat
  constexpr uint8_t SD = 38;  // Snare
  constexpr uint8_t BD = 36;  // Kick

  Tick start = TICKS_PER_BAR;  // Beat 0 (downbeat)
  drums.addNote(NoteEventBuilder::create(start, 60, HH, 80));
  drums.addNote(NoteEventBuilder::create(start, 60, SD, 80));
  drums.addNote(NoteEventBuilder::create(start, 60, BD, 80));

  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, nullptr);

  // Find each drum note
  // At beat 0 (downbeat), timing offsets are:
  // - Hi-hat: -8 (standard push)
  // - Snare: +4 (not on beat 1 or 3, so standard layback)
  // - Kick: -1 (tight on downbeat for anchor)
  for (const auto& note : drums.notes()) {
    if (note.note == HH) {
      EXPECT_EQ(note.start_tick, start - 8) << "Hi-hat should push ahead by 8";
    } else if (note.note == SD) {
      EXPECT_EQ(note.start_tick, start + 4) << "Snare should lay back by 4 on downbeat";
    } else if (note.note == BD) {
      EXPECT_EQ(note.start_tick, start - 1) << "Kick should be tight (-1) on downbeat";
    }
  }
}

// ============================================================================
// Drive Feel Integration Tests for Micro-Timing
// ============================================================================

TEST(MicroTimingTest, DriveFeelScalesTimingOffsets) {
  // Test that drive_feel properly scales timing offsets
  constexpr uint8_t HH = 42;

  Tick start = TICKS_PER_BAR;

  // Laid-back (drive=0): offsets should be halved (0.5x)
  MidiTrack vocal_laid, bass_laid, drums_laid;
  drums_laid.addNote(NoteEventBuilder::create(start, 60, HH, 80));
  bass_laid.addNote(NoteEventBuilder::create(start, 60, 36, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_laid, bass_laid, drums_laid, nullptr, 0);

  // Neutral (drive=50): offsets should be 1.0x
  MidiTrack vocal_neutral, bass_neutral, drums_neutral;
  drums_neutral.addNote(NoteEventBuilder::create(start, 60, HH, 80));
  bass_neutral.addNote(NoteEventBuilder::create(start, 60, 36, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_neutral, bass_neutral, drums_neutral, nullptr, 50);

  // Aggressive (drive=100): offsets should be 1.5x
  MidiTrack vocal_agg, bass_agg, drums_agg;
  drums_agg.addNote(NoteEventBuilder::create(start, 60, HH, 80));
  bass_agg.addNote(NoteEventBuilder::create(start, 60, 36, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_agg, bass_agg, drums_agg, nullptr, 100);

  // Hi-hat offsets: base=-8, so laid-back=-4, neutral=-8, aggressive=-12
  EXPECT_EQ(drums_laid.notes()[0].start_tick, start - 4)
      << "Laid-back hi-hat should push ahead by 4 (0.5x of 8)";
  EXPECT_EQ(drums_neutral.notes()[0].start_tick, start - 8)
      << "Neutral hi-hat should push ahead by 8 (1.0x)";
  EXPECT_EQ(drums_agg.notes()[0].start_tick, start - 12)
      << "Aggressive hi-hat should push ahead by 12 (1.5x of 8)";

  // Bass offsets: base=+4, so laid-back=+2, neutral=+4, aggressive=+6
  EXPECT_EQ(bass_laid.notes()[0].start_tick, start + 2)
      << "Laid-back bass should lay back by 2 (0.5x of 4)";
  EXPECT_EQ(bass_neutral.notes()[0].start_tick, start + 4)
      << "Neutral bass should lay back by 4 (1.0x)";
  EXPECT_EQ(bass_agg.notes()[0].start_tick, start + 6)
      << "Aggressive bass should lay back by 6 (1.5x of 4)";
}

TEST(MicroTimingTest, DriveFeelAffectsVocalPhraseOffsets) {
  // Vocal offsets are capped to ±2 regardless of drive_feel.
  // Drive feel still affects drums/bass but vocal stays tight.
  MidiTrack vocal, bass, drums;

  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick phrase_start = 0;
  vocal.addNote(NoteEventBuilder::create(phrase_start, TICKS_PER_BEAT, 60, 80));

  Tick orig = vocal.notes()[0].start_tick;

  // With aggressive drive (100), vocal offset is still capped to ±2
  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, &sections, 100);

  int offset = static_cast<int>(vocal.notes()[0].start_tick) - static_cast<int>(orig);
  EXPECT_GE(offset, 0) << "Vocal offset should be non-negative";
  EXPECT_LE(offset, 2) << "Vocal offset capped at +2 even with aggressive drive";
}

TEST(MicroTimingTest, ANotePlayedLateEndsByTheArrangementsEnd) {
  MidiTrack vocal, bass, drums;

  std::vector<Section> sections;
  Section section(SectionType::Outro);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);
  const Tick arrangement_end = section.endTick();

  // Both are written to the arrangement's end; the last beat's snare is laid back.
  const Tick last_beat = arrangement_end - TICKS_PER_BEAT;
  bass.addNote(NoteEventBuilder::create(last_beat, TICKS_PER_BEAT, 36, 80));
  drums.addNote(NoteEventBuilder::create(last_beat, TICKS_PER_BEAT, SNARE, 80));

  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, &sections, 100);

  ASSERT_GT(bass.notes()[0].start_tick, last_beat) << "the bass was not laid back";
  ASSERT_GT(drums.notes()[0].start_tick, last_beat) << "the snare was not laid back";
  EXPECT_EQ(bass.notes()[0].start_tick + bass.notes()[0].duration, arrangement_end);
  EXPECT_EQ(drums.notes()[0].start_tick + drums.notes()[0].duration, arrangement_end);
}

TEST(MicroTimingTest, DefaultDriveFeelMatchesNeutral) {
  constexpr uint8_t HH = 42;
  Tick start = TICKS_PER_BAR;

  // Default (no drive_feel specified)
  MidiTrack vocal_def, bass_def, drums_def;
  drums_def.addNote(NoteEventBuilder::create(start, 60, HH, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_def, bass_def, drums_def, nullptr);

  // Explicit neutral (drive_feel = 50)
  MidiTrack vocal_neutral, bass_neutral, drums_neutral;
  drums_neutral.addNote(NoteEventBuilder::create(start, 60, HH, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_neutral, bass_neutral, drums_neutral, nullptr, 50);

  // Both should have same offset
  EXPECT_EQ(drums_def.notes()[0].start_tick, drums_neutral.notes()[0].start_tick)
      << "Default drive_feel should match neutral (50)";
}

// ============================================================================
// Human Body Timing Model Tests
// ============================================================================

TEST(PostProcessorTest, HighPitchTimingDelay) {
  // Vocal offsets capped to ±2 ticks. High pitch delay is computed internally
  // but the final output is clamped, so both low and high notes stay within cap.
  MidiTrack vocal, bass, drums;

  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick start = TICKS_PER_BAR;
  vocal.addNote(NoteEventBuilder::create(start, TICKS_PER_BEAT, 60, 80));
  vocal.addNote(NoteEventBuilder::create(start + TICKS_PER_BEAT, TICKS_PER_BEAT, 80, 80));

  Tick orig_low = vocal.notes()[0].start_tick;
  Tick orig_high = vocal.notes()[1].start_tick;

  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, &sections);

  int low_offset = static_cast<int>(vocal.notes()[0].start_tick) - static_cast<int>(orig_low);
  int high_offset = static_cast<int>(vocal.notes()[1].start_tick) - static_cast<int>(orig_high);

  // Both offsets are within ±2 cap
  EXPECT_GE(low_offset, 0);
  EXPECT_LE(low_offset, 2);
  EXPECT_GE(high_offset, 0);
  EXPECT_LE(high_offset, 2);
}

TEST(PostProcessorTest, LeapLandingTimingDelay) {
  // Vocal offsets capped to ±2 ticks. Leap delay is computed internally
  // but clamped, so both step and leap notes stay within cap.
  MidiTrack vocal, bass, drums;

  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick start = TICKS_PER_BAR;
  vocal.addNote(NoteEventBuilder::create(start, TICKS_PER_BEAT, 60, 80));
  vocal.addNote(NoteEventBuilder::create(start + TICKS_PER_BEAT, TICKS_PER_BEAT, 62, 80));
  vocal.addNote(NoteEventBuilder::create(start + 2 * TICKS_PER_BEAT, TICKS_PER_BEAT, 74, 80));

  Tick orig_step = vocal.notes()[1].start_tick;
  Tick orig_leap = vocal.notes()[2].start_tick;

  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, &sections);

  int step_offset = static_cast<int>(vocal.notes()[1].start_tick) - static_cast<int>(orig_step);
  int leap_offset = static_cast<int>(vocal.notes()[2].start_tick) - static_cast<int>(orig_leap);

  // Both offsets within ±2 cap
  EXPECT_GE(step_offset, 0);
  EXPECT_LE(step_offset, 2);
  EXPECT_GE(leap_offset, 0);
  EXPECT_LE(leap_offset, 2);
}

TEST(PostProcessorTest, PostBreathSoftStart) {
  // Vocal offsets capped to ±2 ticks. Post-breath delay is computed internally
  // but clamped, so all notes stay within the cap.
  MidiTrack vocal, bass, drums;

  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick start = TICKS_PER_BAR;
  vocal.addNote(NoteEventBuilder::create(start, TICKS_PER_BEAT, 67, 80));
  vocal.addNote(NoteEventBuilder::create(start + TICKS_PER_BEAT, TICKS_PER_BEAT, 67, 80));
  vocal.addNote(NoteEventBuilder::create(start + 3 * TICKS_PER_BEAT, TICKS_PER_BEAT, 67, 80));

  Tick orig_first = vocal.notes()[0].start_tick;
  Tick orig_second = vocal.notes()[1].start_tick;
  Tick orig_third = vocal.notes()[2].start_tick;

  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, &sections);

  int first_offset = static_cast<int>(vocal.notes()[0].start_tick) - static_cast<int>(orig_first);
  int second_offset = static_cast<int>(vocal.notes()[1].start_tick) - static_cast<int>(orig_second);
  int third_offset = static_cast<int>(vocal.notes()[2].start_tick) - static_cast<int>(orig_third);

  // All vocal offsets within ±2 cap
  EXPECT_GE(first_offset, 0);
  EXPECT_LE(first_offset, 2);
  EXPECT_GE(second_offset, 0);
  EXPECT_LE(second_offset, 2);
  EXPECT_GE(third_offset, 0);
  EXPECT_LE(third_offset, 2);
}

TEST(PostProcessorTest, HumanBodyTimingCombined) {
  // Vocal offsets capped to ±2 ticks. All three human body timing effects
  // (high pitch, leap, post-breath) still compute internally, but the final
  // offset is clamped to keep vocal on-grid.
  MidiTrack vocal, bass, drums;

  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick start = TICKS_PER_BAR;
  vocal.addNote(NoteEventBuilder::create(start, TICKS_PER_BEAT, 60, 80));
  vocal.addNote(NoteEventBuilder::create(start + 3 * TICKS_PER_BEAT, TICKS_PER_BEAT, 84, 80));

  Tick orig_high = vocal.notes()[1].start_tick;

  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, &sections);

  int offset = static_cast<int>(vocal.notes()[1].start_tick) - static_cast<int>(orig_high);

  // Combined offset capped to ±2 ticks
  EXPECT_GE(offset, 0) << "Vocal offset should be non-negative";
  EXPECT_LE(offset, 2) << "Vocal offset capped at +2 even with combined delays";
}

// ============================================================================
// Motif-Vocal Clash Resolution Tests
// ============================================================================

TEST(PostProcessorTest, FixMotifHarmonyClashesUsesFinalAccompanimentState) {
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 1;
  Arrangement arrangement({section});

  HarmonyContext harmony;
  harmony.initialize(arrangement, getChordProgression(0), Mood::StraightPop);

  MidiTrack chord;
  chord.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 64, 80));  // E4
  harmony.registerTrack(chord, TrackRole::Chord);

  MidiTrack motif;
  motif.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 62, 80));  // D4, M2 below E4
  MidiTrack vocal;

  PostProcessor::fixMotifHarmonyClashes(motif, vocal, harmony);

  ASSERT_EQ(motif.noteCount(), 1u);
  EXPECT_NE(motif.notes()[0].note, 62);
  EXPECT_TRUE(harmony.isConsonantWithOtherTracks(motif.notes()[0].note, 0, TICKS_PER_BEAT,
                                                 TrackRole::Motif));
}

TEST(PostProcessorTest, FixMotifVocalClashesResolveMinor2nd) {
  // Motif C4 (48) clashing with Vocal B3 (47) - minor 2nd below
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 48, 80));  // C4
  vocal.addNote(NoteEventBuilder::create(0, 480, 47, 80));  // B3 (minor 2nd below)

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);  // C major (chord tones: C, E, G -> pitch classes 0, 4, 7)

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  // Motif should snap to nearest chord tone (C, E, or G)
  // From C4 (48), nearest chord tones are C4 (48), E3 (40 - far), G3 (43), E4 (52), G4 (55)
  // The algorithm should pick a chord tone that doesn't clash
  int pc = motif.notes()[0].note % 12;
  EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7)
      << "Motif pitch class should be C(0), E(4), or G(7), got " << pc;
}

TEST(PostProcessorTest, FixMotifVocalClashesResolveMajor7th) {
  // Motif C4 (60) clashing with Vocal B4 (71) - major 7th above
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4
  vocal.addNote(NoteEventBuilder::create(0, 480, 71, 80));  // B4 (major 7th above)

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);  // C major

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  // Motif C4 clashes with Vocal B4 -> should snap to chord tone
  int pc = motif.notes()[0].note % 12;
  EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7)
      << "Motif pitch class should be C(0), E(4), or G(7), got " << pc;
}

TEST(PostProcessorTest, FixMotifVocalClashesResolveMajor2ndClose) {
  // Motif D4 (62) clashing with Vocal C4 (60) - major 2nd in close voicing
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 62, 80));  // D4
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4 (major 2nd below)

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);  // C major (chord tones: C, E, G)

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  // Motif D4 clashes with Vocal C4 -> should snap to chord tone
  int pc = motif.notes()[0].note % 12;
  EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7)
      << "Motif pitch class should be C(0), E(4), or G(7), got " << pc;
}

TEST(PostProcessorTest, FixMotifVocalClashesKeepsTheTritoneTheChordIsSpelledWith) {
  // Motif F4 against a vocal B4 over a G7. The two are the seventh and the
  // third of the chord written on the timeline, so the tritone between them is
  // the dominant sounding through two voices and not a collision to resolve.
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 65, 80));  // F4, the seventh
  vocal.addNote(NoteEventBuilder::create(0, 480, 71, 80));  // B4, the third

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(4);             // V
  harmony.setChordTones({7, 11, 2, 5});  // G B D F

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  EXPECT_EQ(motif.notes()[0].note, 65) << "The seventh a dominant is named for was rewritten away";
}

TEST(PostProcessorTest, FixMotifVocalClashesStillResolvesATritoneTheChordDoesNotContain) {
  // The same two pitches over a C major triad, which contains neither of them.
  // Nothing accounts for the tritone there, so it is resolved -- what decides
  // is the chord, not the interval, and the pair above is not excused by being
  // a tritone.
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 65, 80));  // F4
  vocal.addNote(NoteEventBuilder::create(0, 480, 71, 80));  // B4

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);         // I
  harmony.setChordTones({0, 4, 7});  // C E G

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  int pc = motif.notes()[0].note % 12;
  EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7)
      << "Motif pitch class should be C(0), E(4), or G(7), got " << pc;
}

TEST(PostProcessorTest, FixMotifVocalClashesLowersMajor9thAboveVocal) {
  // Motif D5 (74) vs Vocal C4 (60) - major 9th (14 semitones).
  // The interval is not a close-voicing dissonance, but the motif sits a 9th
  // ABOVE the vocal, which buries the melody. An accompanying motif is
  // lowered to at or below the concurrent vocal.
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 74, 80));  // D5
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4 (major 9th = 14 semitones)

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  // Motif must no longer cross above the vocal.
  EXPECT_LE(motif.notes()[0].note, 60)
      << "Motif crossing a 9th above the vocal should be lowered to at or below the vocal";
}

TEST(PostProcessorTest, FixMotifVocalClashesLeavesACoordinateAxisMotifAboveTheVocal) {
  // The same consonant ninth above the vocal. A coordinate-axis motif is the
  // line the vocal was written against, so its register is not folded.
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 74, 80));  // D5
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, false);

  EXPECT_EQ(motif.notes()[0].note, 74);
}

TEST(PostProcessorTest, FixMotifVocalClashesStillResolvesAClashOnACoordinateAxisMotif) {
  // Only the register fold is withheld: a minor 2nd against the vocal is
  // resolved whichever way the motif is voiced.
  for (bool keep_under_vocal : {true, false}) {
    MidiTrack motif, vocal;
    motif.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4
    vocal.addNote(NoteEventBuilder::create(0, 480, 61, 80));  // C#4

    test::StubHarmonyContext harmony;
    harmony.setChordDegree(0);

    PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, keep_under_vocal);

    const int interval = std::abs(static_cast<int>(motif.notes()[0].note) - 61);
    EXPECT_NE(motif.notes()[0].note, 60) << "keep_under_vocal " << keep_under_vocal;
    EXPECT_NE(interval % 12, 1) << "keep_under_vocal " << keep_under_vocal;
    EXPECT_NE(interval % 12, 11) << "keep_under_vocal " << keep_under_vocal;
  }
}

TEST(PostProcessorTest, OnlyTheRhythmSyncMotifIsFreeOfTheVocalCeiling) {
  EXPECT_FALSE(motifKeepsUnderVocal(GenerationParadigm::RhythmSync));
  EXPECT_TRUE(motifKeepsUnderVocal(GenerationParadigm::Traditional));
  EXPECT_TRUE(motifKeepsUnderVocal(GenerationParadigm::MelodyDriven));
}

TEST(PostProcessorTest, FixMotifVocalClashesIgnoresConsonant) {
  // Motif C4 clashing with Vocal G4 - perfect 5th (consonant, should NOT change)
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4
  vocal.addNote(NoteEventBuilder::create(0, 480, 67, 80));  // G4 (perfect 5th - consonant)

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  // No change expected for consonant interval
  EXPECT_EQ(motif.notes()[0].note, 60) << "Consonant interval should not be modified";
}

TEST(PostProcessorTest, FixMotifVocalClashesHandlesNoOverlap) {
  // Motif and vocal don't overlap in time - no change expected
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 60, 80));    // C4 at tick 0-480
  vocal.addNote(NoteEventBuilder::create(960, 480, 61, 80));  // C#4 at tick 960-1440 (no overlap)

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  // No change expected - notes don't overlap
  EXPECT_EQ(motif.notes()[0].note, 60) << "Non-overlapping notes should not be modified";
}

TEST(PostProcessorTest, FixMotifVocalClashesUpdatesProvenance) {
  // Verify provenance is updated when fixing clashes
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 48, 80));  // C4
  vocal.addNote(NoteEventBuilder::create(0, 480, 47, 80));  // B3 (minor 2nd clash)

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  // Check provenance was updated. Two passes act on this note:
  // 1. Dissonance pass: C3 (48) clashes with vocal B2 (47, m2) and the only
  //    non-clashing in-register chord tone is E4 (64) -> 48 becomes 64.
  // 2. Crossing pass: 64 sits far above the vocal; the relaxed-floor
  //    resolution lowers it to E3 (52) to minimize the register crossing.
  // The chain (48 -> 64 -> 52) is in the transform steps, so recording the
  // second pass's input in prov_original_pitch would only restate a step the
  // note already carries -- and would lose the one thing no step records, the
  // pitch the generator chose. The first pass to move a note owns the field.
  const auto& note = motif.notes()[0];
  EXPECT_EQ(note.note, 52) << "Crossing pass should lower the resolution toward the vocal";
#ifdef MIDISKETCH_NOTE_PROVENANCE
  EXPECT_EQ(note.prov_source, static_cast<uint8_t>(NoteSource::CollisionAvoid))
      << "Provenance source should be CollisionAvoid";
  EXPECT_EQ(note.prov_original_pitch, 48)
      << "Original pitch must stay the pitch the note was created with";
  EXPECT_EQ(note.prov_chord_degree, 0) << "Chord degree should be recorded";
#endif
}

// Core fix test: Motif is already a chord tone but clashes with vocal
// This was the root cause of the IdolHyper dissonance bug (seed 88888)
TEST(PostProcessorTest, FixMotifVocalClashesWhenMotifIsChordTone) {
  // G major chord (degree 4 = V): chord tones are G(7), B(11), D(2)
  // Motif B3 (59) is a chord tone, but clashes with Vocal C4 (60) - minor 2nd
  // The old code would snap B3 to nearest chord tone (B3), leaving clash unresolved
  // The fix should move to a different chord tone (G or D) at different octave
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 59, 80));  // B3 - chord tone of G major
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4 - creates minor 2nd clash

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(4);  // G major (V chord): G-B-D

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  // Result should NOT clash with vocal (C4 = 60)
  // Must be chord tone (G, B, or D) and NOT create minor 2nd/major 7th/major 2nd with C4
  uint8_t result = motif.notes()[0].note;
  int interval = std::abs(static_cast<int>(result) - 60);
  int interval_class = interval % 12;

  // Check it's a chord tone
  int pc = result % 12;
  EXPECT_TRUE(pc == 7 || pc == 11 || pc == 2)
      << "Result should be chord tone (G=7, B=11, D=2), got pc=" << pc;

  // Check no dissonance with C4 (60)
  bool is_dissonant = (interval_class == 1) ||                 // minor 2nd
                      (interval_class == 11) ||                // major 7th
                      (interval_class == 2 && interval < 12);  // major 2nd close
  EXPECT_FALSE(is_dissonant) << "Result pitch " << static_cast<int>(result)
                             << " should not clash with vocal C4 (60), interval=" << interval;
}

// Test: When nearest chord tone would also clash, find alternative octave
TEST(PostProcessorTest, FixMotifVocalClashesAvoidsNearestWhenItClashes) {
  // C major chord (degree 0): chord tones are C(0), E(4), G(7)
  // Motif D4 (62) clashes with Vocal C4 (60) - major 2nd
  // Nearest chord tone to D4 is C4 or E4
  // But C4 would be unison with vocal, E4 (64) creates major 3rd (ok)
  // The fix should prefer E4 or G4 over C4 if C4 would create new issues
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 62, 80));  // D4
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4 - major 2nd clash

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);  // C major

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  uint8_t result = motif.notes()[0].note;
  int pc = result % 12;

  // Should be chord tone
  EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7)
      << "Result should be chord tone (C=0, E=4, G=7), got pc=" << pc;

  // Check no dissonance with C4
  int interval = std::abs(static_cast<int>(result) - 60);
  int interval_class = interval % 12;
  bool is_dissonant =
      (interval_class == 1) || (interval_class == 11) || (interval_class == 2 && interval < 12);
  EXPECT_FALSE(is_dissonant) << "Result should not create dissonance with vocal";
}

// Test: Octave displacement to avoid clash
TEST(PostProcessorTest, FixMotifVocalClashesUsesOctaveDisplacement) {
  // Am chord (degree 5 = vi): chord tones are A(9), C(0), E(4)
  // Motif B4 (71) clashes with Vocal C5 (72) - minor 2nd
  // The fix should find a chord tone that doesn't create dissonance
  // Note: Unison (same pitch) is musically acceptable, not dissonant
  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, 480, 71, 80));  // B4
  vocal.addNote(NoteEventBuilder::create(0, 480, 72, 80));  // C5 - minor 2nd clash

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(5);  // Am (vi chord): A-C-E

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  uint8_t result = motif.notes()[0].note;
  int pc = result % 12;

  // Should be chord tone (A, C, or E)
  EXPECT_TRUE(pc == 9 || pc == 0 || pc == 4)
      << "Result should be Am chord tone (A=9, C=0, E=4), got pc=" << pc;

  // Should not create dissonance with vocal (unison is OK)
  int interval = std::abs(static_cast<int>(result) - 72);
  int interval_class = interval % 12;
  bool is_dissonant =
      (interval_class == 1) || (interval_class == 11) || (interval_class == 2 && interval < 12);
  EXPECT_FALSE(is_dissonant) << "Result should not create dissonance with vocal C5";
}

// Test: Multiple motif notes with different clashes in same track
TEST(PostProcessorTest, FixMotifVocalClashesHandlesMultipleNotes) {
  MidiTrack motif, vocal;
  // Multiple motif notes at different times
  motif.addNote(NoteEventBuilder::create(0, 480, 59, 80));     // B3 - will clash with vocal C4
  motif.addNote(NoteEventBuilder::create(960, 480, 65, 80));   // F4 - will clash with vocal E4
  motif.addNote(NoteEventBuilder::create(1920, 480, 67, 80));  // G4 - consonant, no change needed

  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));     // C4 - minor 2nd with B3
  vocal.addNote(NoteEventBuilder::create(960, 480, 64, 80));   // E4 - minor 2nd with F4
  vocal.addNote(NoteEventBuilder::create(1920, 480, 67, 80));  // G4 - unison with G4 (ok)

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);  // C major throughout

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  // First note (B3) should be resolved
  int interval1 = std::abs(static_cast<int>(motif.notes()[0].note) - 60);
  int ic1 = interval1 % 12;
  EXPECT_FALSE(ic1 == 1 || ic1 == 11 || (ic1 == 2 && interval1 < 12))
      << "First motif note should not clash with C4";

  // Second note (F4) should be resolved
  int interval2 = std::abs(static_cast<int>(motif.notes()[1].note) - 64);
  int ic2 = interval2 % 12;
  EXPECT_FALSE(ic2 == 1 || ic2 == 11 || (ic2 == 2 && interval2 < 12))
      << "Second motif note should not clash with E4";

  // Third note should remain G4 (unison is ok)
  EXPECT_EQ(motif.notes()[2].note, 67) << "Third note (G4 unison) should not change";
}

// Regression test: IdolHyper seed 88888 scenario
// This reproduces the actual bug where B3 (chord tone of G major) clashed with C4
// The old code would not change B3 because it was already a chord tone
TEST(PostProcessorTest, RegressionIdolHyperSeed88888) {
  // Reproduces the clash at tick 30720 from IdolHyper seed 88888:
  // - Chord changes from C major to G major at tick 30720
  // - Vocal C4 is sustained across the chord change
  // - Motif B3 is generated on G major (B is chord tone)
  // - B3 vs C4 = minor 2nd clash
  MidiTrack motif, vocal;

  // Simulate the overlapping notes at tick 30720
  motif.addNote(NoteEventBuilder::create(30720, 240, 59, 80));  // B3 - chord tone of G major
  vocal.addNote(
      NoteEventBuilder::create(30715, 480, 60, 80));  // C4 - sustained, overlaps with motif

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(4);  // G major (V chord): G-B-D

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  uint8_t result = motif.notes()[0].note;

  // Verify: result should be chord tone of G major
  int pc = result % 12;
  EXPECT_TRUE(pc == 7 || pc == 11 || pc == 2)
      << "Result should be G major chord tone (G=7, B=11, D=2), got pc=" << pc;

  // Verify: result should NOT clash with C4 (60)
  int interval = std::abs(static_cast<int>(result) - 60);
  int interval_class = interval % 12;
  bool is_dissonant = (interval_class == 1) ||                 // minor 2nd
                      (interval_class == 11) ||                // major 7th
                      (interval_class == 2 && interval < 12);  // major 2nd close
  EXPECT_FALSE(is_dissonant) << "B3 (59) should be moved to avoid clash with C4 (60), result="
                             << static_cast<int>(result);

  // Verify: specifically should NOT remain B3 (59) which was the bug
  EXPECT_NE(result, 59) << "Should not remain B3 (59) which creates minor 2nd with C4 (60)";
}

// An octave shift changes every actual interval to the other tracks: G5 sits a
// compound minor second (25) above a bass F#3, which is consonant, and G4 sits a
// minor ninth (13) above it, which is not. Every chord tone under the vocal is
// blocked too, so the crossing has no consonant answer and is kept -- a crossing
// is a warning, a moved note that clashes is deleted by the harmony sweep.
TEST(PostProcessorTest, FixMotifVocalClashesKeepsACrossingTheOctaveShiftWouldTurnIntoAClash) {
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 1;
  Arrangement arrangement({section});
  HarmonyContext harmony;
  harmony.initialize(arrangement, getChordProgression(0), Mood::StraightPop);
  ASSERT_EQ(harmony.getChordDegreeAt(0), 0);
  harmony.registerNote(0, TICKS_PER_BEAT, 54, TrackRole::Bass);   // F#3
  harmony.registerNote(0, TICKS_PER_BEAT, 65, TrackRole::Chord);  // F4

  MidiTrack motif, vocal;
  motif.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 79, 80));  // G5, above the vocal
  vocal.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 72, 80));  // C5
  ASSERT_TRUE(harmony.isConsonantWithOtherTracks(79, 0, TICKS_PER_BEAT, TrackRole::Motif));
  ASSERT_FALSE(harmony.isConsonantWithOtherTracks(67, 0, TICKS_PER_BEAT, TrackRole::Motif));

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);
  ASSERT_EQ(motif.notes().size(), 1u);
  EXPECT_EQ(motif.notes()[0].note, 79) << "the shift to G4 would clash with the bass";

  PostProcessor::fixMotifHarmonyClashes(motif, vocal, harmony);
  ASSERT_EQ(motif.notes().size(), 1u) << "a note left consonant is not erased";
  EXPECT_EQ(motif.notes()[0].note, 79);
}

// ============================================================================
// fixTrackVocalClashes Tests (unified vocal clash resolution)
// ============================================================================

TEST(PostProcessorTest, FixTrackVocalClashesRemovesMinor2ndForChord) {
  // Chord note C4 (60) clashes with Vocal B3 (59) - minor 2nd
  MidiTrack chord, vocal;
  chord.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4
  vocal.addNote(NoteEventBuilder::create(0, 480, 59, 80));  // B3

  PostProcessor::fixTrackVocalClashes(chord, vocal, TrackRole::Chord);

  // Chord note should be removed (minor 2nd is dissonant)
  EXPECT_EQ(chord.notes().size(), 0u) << "Chord note clashing by minor 2nd should be removed";
}

TEST(PostProcessorTest, FixTrackVocalClashesRemovesMajor7thForAux) {
  // Aux note B4 (71) clashes with Vocal C4 (60) - major 7th
  MidiTrack aux, vocal;
  aux.addNote(NoteEventBuilder::create(0, 480, 71, 80));    // B4
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4

  PostProcessor::fixTrackVocalClashes(aux, vocal, TrackRole::Aux);

  EXPECT_EQ(aux.notes().size(), 0u) << "Aux note clashing by major 7th should be removed";
}

TEST(PostProcessorTest, FixTrackVocalClashesRemovesCloseMajor2ndForChord) {
  // Chord note D4 (62) clashes with Vocal C4 (60) - close major 2nd (interval = 2)
  MidiTrack chord, vocal;
  chord.addNote(NoteEventBuilder::create(0, 480, 62, 80));  // D4
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4

  PostProcessor::fixTrackVocalClashes(chord, vocal, TrackRole::Chord);

  EXPECT_EQ(chord.notes().size(), 0u) << "Chord note clashing by close major 2nd should be removed";
}

TEST(PostProcessorTest, FixTrackVocalClashesSkipsCloseMajor2ndForBass) {
  // Bass note D2 (38) with Vocal C4 (60) - major 2nd but wide separation
  // Bass should NOT be removed for close major 2nd because octave separation
  // makes this interval acceptable. (interval = 22, interval_class = 2, but
  // include_close_major_2nd is false for Bass)
  MidiTrack bass, vocal;
  bass.addNote(NoteEventBuilder::create(0, 480, 62, 80));   // D4
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4

  PostProcessor::fixTrackVocalClashes(bass, vocal, TrackRole::Bass);

  // Bass should keep the note (close M2 skipped for Bass)
  EXPECT_EQ(bass.notes().size(), 1u) << "Bass note should NOT be removed for close major 2nd";
}

TEST(PostProcessorTest, FixTrackVocalClashesRemovesMinor2ndForBass) {
  // Bass note B3 (59) with Vocal C4 (60) - minor 2nd (always dissonant)
  MidiTrack bass, vocal;
  bass.addNote(NoteEventBuilder::create(0, 480, 59, 80));   // B3
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4

  PostProcessor::fixTrackVocalClashes(bass, vocal, TrackRole::Bass);

  // Minor 2nd is always removed even for Bass
  EXPECT_EQ(bass.notes().size(), 0u) << "Bass note clashing by minor 2nd should still be removed";
}

TEST(PostProcessorTest, FixTrackVocalClashesRemovesMinor2ndForGuitar) {
  // Guitar note C4 (60) clashes with Vocal B3 (59) - minor 2nd
  MidiTrack guitar, vocal;
  guitar.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4
  vocal.addNote(NoteEventBuilder::create(0, 480, 59, 80));   // B3

  PostProcessor::fixTrackVocalClashes(guitar, vocal, TrackRole::Guitar);

  EXPECT_EQ(guitar.notes().size(), 0u) << "Guitar note clashing by minor 2nd should be removed";
}

TEST(PostProcessorTest, FixTrackVocalClashesPreservesConsonantInterval) {
  // Chord note G4 (67) with Vocal C4 (60) - perfect 5th (consonant)
  MidiTrack chord, vocal;
  chord.addNote(NoteEventBuilder::create(0, 480, 67, 80));  // G4
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4

  PostProcessor::fixTrackVocalClashes(chord, vocal, TrackRole::Chord);

  EXPECT_EQ(chord.notes().size(), 1u) << "Consonant interval (perfect 5th) should not be removed";
}

// ============================================================================
// Chord-tone exemption in the vocal/reference clash passes
// ============================================================================

/// @brief Two chords in sequence so the sounding chord depends on the tick.
class ChordChangeLookup : public IChordLookup {
 public:
  ChordChangeLookup(std::vector<int> first_tones, std::vector<int> second_tones, Tick boundary)
      : first_tones_(std::move(first_tones)),
        second_tones_(std::move(second_tones)),
        boundary_(boundary) {}

  int8_t getChordDegreeAt(Tick tick) const override { return tick < boundary_ ? 4 : 0; }

  ChordTones getChordTonesAt(Tick tick) const override {
    const std::vector<int>& tones = tick < boundary_ ? first_tones_ : second_tones_;
    ChordTones result{};
    result.pitch_classes.fill(-1);
    result.count = static_cast<uint8_t>(std::min<size_t>(tones.size(), 5));
    std::copy_n(tones.begin(), result.count, result.pitch_classes.begin());
    return result;
  }

  Tick getNextChordChangeTick(Tick /*after*/) const override { return boundary_; }

 private:
  std::vector<int> first_tones_;
  std::vector<int> second_tones_;
  Tick boundary_;
};

TEST(PostProcessorTest, FixTrackVocalClashesKeepsTritoneInsideDominantSeventh) {
  // A dominant seventh carries a tritone between its third and its seventh.
  // Over G7 (G-B-D-F) the chord's F4 (65) stands a tritone from the vocal's
  // B3 (59), but both are tones of the chord being sounded, so the pair is the
  // seventh chord rather than a clash.
  MidiTrack chord, vocal;
  chord.addNote(NoteEventBuilder::create(0, 480, 65, 80));  // F4 - seventh of G7
  vocal.addNote(NoteEventBuilder::create(0, 480, 59, 80));  // B3 - third of G7

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(4);             // V chord
  harmony.setChordTones({7, 11, 2, 5});  // G-B-D-F

  PostProcessor::fixTrackVocalClashes(chord, vocal, TrackRole::Chord, &harmony);

  EXPECT_EQ(chord.notes().size(), 1u)
      << "The seventh of the sounding chord should survive its tritone against the vocal";
  if (!chord.notes().empty()) {
    EXPECT_EQ(chord.notes()[0].note, 65) << "The surviving note should be the original F4";
  }
}

TEST(PostProcessorTest, FixTrackVocalClashesRemovesTritoneWithoutChordLookup) {
  // Same fixture as the previous test with no harmony timeline supplied. The
  // interval alone decides, so the tone that made the chord a seventh chord is
  // taken. This is what shows the exemption is what saved it above.
  MidiTrack chord, vocal;
  chord.addNote(NoteEventBuilder::create(0, 480, 65, 80));  // F4
  vocal.addNote(NoteEventBuilder::create(0, 480, 59, 80));  // B3

  PostProcessor::fixTrackVocalClashes(chord, vocal, TrackRole::Chord);

  EXPECT_EQ(chord.notes().size(), 0u)
      << "Without a chord lookup the tritone should be removed by interval alone";
}

TEST(PostProcessorTest, FixTrackVocalClashesTakesASemitoneEvenBetweenChordTones) {
  // Cmaj7 owns both a B and the C above it, so the pair is two tones of the
  // sounding chord a semitone apart. The chord excuses the tritone above and
  // the whole step, but not this: a minor 2nd beats audibly whichever voices
  // state it, which is what the voicing rule and the cross-track check both
  // say. Voiced an octave wider the same two tones are a minor 9th and are
  // taken for the same reason.
  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);             // I chord
  harmony.setChordTones({0, 4, 7, 11});  // C-E-G-B

  MidiTrack chord, vocal;
  chord.addNote(NoteEventBuilder::create(0, 480, 72, 80));  // C5 - the root
  vocal.addNote(NoteEventBuilder::create(0, 480, 71, 80));  // B4 - the seventh
  PostProcessor::fixTrackVocalClashes(chord, vocal, TrackRole::Chord, &harmony);
  EXPECT_EQ(chord.notes().size(), 0u)
      << "A minor 2nd between two tones of the chord is still a pair this pass takes";

  MidiTrack wide_chord, wide_vocal;
  wide_chord.addNote(NoteEventBuilder::create(0, 480, 72, 80));  // C5
  wide_vocal.addNote(NoteEventBuilder::create(0, 480, 59, 80));  // B3, a minor 9th below
  PostProcessor::fixTrackVocalClashes(wide_chord, wide_vocal, TrackRole::Chord, &harmony);
  EXPECT_EQ(wide_chord.notes().size(), 0u)
      << "The minor 9th is a compound minor 2nd and the chord does not excuse it either";

  // The whole step the same chord owns between its seventh and its root a
  // register apart is not taken, which is what shows the exemption still works.
  MidiTrack kept_chord, kept_vocal;
  kept_chord.addNote(NoteEventBuilder::create(0, 480, 71, 80));  // B4 - the seventh
  kept_vocal.addNote(NoteEventBuilder::create(0, 480, 69, 80));  // A4, outside the chord
  harmony.setChordTones({0, 4, 7, 11, 9});                       // add the sixth so A belongs
  PostProcessor::fixTrackVocalClashes(kept_chord, kept_vocal, TrackRole::Chord, &harmony);
  EXPECT_EQ(kept_chord.notes().size(), 1u)
      << "A whole step between two tones of the chord is the chord and survives";
}

TEST(PostProcessorTest, FixTrackVocalClashesRemovesClashWhenOnlyOneVoiceIsChordTone) {
  // Over G7 the vocal's B3 (59) is the chord's third but the chord track's
  // C4 (60) is not a chord tone at all, so their minor 2nd is a genuine clash
  // and the exemption must not cover it.
  MidiTrack chord, vocal;
  chord.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4 - not in G7
  vocal.addNote(NoteEventBuilder::create(0, 480, 59, 80));  // B3 - third of G7

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(4);             // V chord
  harmony.setChordTones({7, 11, 2, 5});  // G-B-D-F

  PostProcessor::fixTrackVocalClashes(chord, vocal, TrackRole::Chord, &harmony);

  EXPECT_EQ(chord.notes().size(), 0u)
      << "A clash in which only one voice is a chord tone should still be removed";
}

TEST(PostProcessorTest, FixTrackVocalClashesReadsChordAtOverlapStart) {
  // The chord note begins under G7, where it and the vocal are both chord
  // tones, but the two voices only meet after the chord has turned to C major,
  // where neither pitch belongs. The chord sounding where they overlap is the
  // one that decides.
  constexpr Tick kBoundary = TICK_QUARTER;
  // The two have to sound together for longer than the tail gate will take, or
  // this pass hands the pair over and never reaches the question the test is
  // about. Derived from the gate's own boundary rather than written again, so
  // a fixture cannot come to rest exactly on it unnoticed.
  constexpr Tick kOverlap = kTailGateMaxOverlap + TICK_SIXTEENTH;
  MidiTrack chord, vocal;
  chord.addNote(NoteEventBuilder::create(0, kBoundary + kOverlap, 65, 80));  // F4 across the change
  vocal.addNote(NoteEventBuilder::create(kBoundary, kOverlap, 59, 80));      // B3 after the change

  ChordChangeLookup lookup({7, 11, 2, 5}, {0, 4, 7}, kBoundary);  // G7 then C major

  PostProcessor::fixTrackVocalClashes(chord, vocal, TrackRole::Chord, &lookup);

  EXPECT_EQ(chord.notes().size(), 0u)
      << "The exemption should read the chord where the notes overlap, not where the note starts";
}

// ============================================================================
// fixTrackReferenceClashes Tests
// ============================================================================

TEST(PostProcessorTest, FixTrackReferenceClashesKeepsMajorSeventhInsideChord) {
  // A major seventh chord stands a major 7th between its root and its seventh.
  // Over Cmaj7 the arpeggio's B4 (71) against the reference's C4 (60) is that
  // interval, and both are chord tones, so the seventh survives.
  MidiTrack arpeggio, reference;
  arpeggio.addNote(NoteEventBuilder::create(0, 480, 71, 80));   // B4 - seventh of Cmaj7
  reference.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4 - root of Cmaj7

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);             // I chord
  harmony.setChordTones({0, 4, 7, 11});  // C-E-G-B

  PostProcessor::fixTrackReferenceClashes(arpeggio, reference, TrackRole::Arpeggio, &harmony);

  EXPECT_EQ(arpeggio.notes().size(), 1u)
      << "The seventh of the sounding chord should survive its major 7th against the reference";
  if (!arpeggio.notes().empty()) {
    EXPECT_EQ(arpeggio.notes()[0].note, 71) << "The surviving note should be the original B4";
  }
}

TEST(PostProcessorTest, FixTrackReferenceClashesRemovesMajorSeventhWithoutChordLookup) {
  // Same fixture with no harmony timeline: the major 7th decides on its own.
  MidiTrack arpeggio, reference;
  arpeggio.addNote(NoteEventBuilder::create(0, 480, 71, 80));   // B4
  reference.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4

  PostProcessor::fixTrackReferenceClashes(arpeggio, reference, TrackRole::Arpeggio);

  EXPECT_EQ(arpeggio.notes().size(), 0u)
      << "Without a chord lookup the major 7th should be removed by interval alone";
}

TEST(PostProcessorTest, FixTrackReferenceClashesRemovesClashWhenOnlyOneVoiceIsChordTone) {
  // Over Cmaj7 the reference's C4 (60) is the root but the arpeggio's C#4 (61)
  // is foreign, so their minor 2nd is a genuine clash.
  MidiTrack arpeggio, reference;
  arpeggio.addNote(NoteEventBuilder::create(0, 480, 61, 80));   // C#4 - not in Cmaj7
  reference.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4 - root of Cmaj7

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);             // I chord
  harmony.setChordTones({0, 4, 7, 11});  // C-E-G-B

  PostProcessor::fixTrackReferenceClashes(arpeggio, reference, TrackRole::Arpeggio, &harmony);

  EXPECT_EQ(arpeggio.notes().size(), 0u)
      << "A clash in which only one voice is a chord tone should still be removed";
}
// ============================================================================
// fixInterTrackClashes Tests (goto removal verification)
// ============================================================================

TEST(PostProcessorTest, FixInterTrackClashesRemovesChordBassMinor2nd) {
  // Chord C4 (60) clashes with Bass B3 (59) - minor 2nd
  MidiTrack chord, bass, motif;
  chord.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4
  bass.addNote(NoteEventBuilder::create(0, 480, 59, 80));   // B3

  PostProcessor::fixInterTrackClashes(chord, bass, motif);

  EXPECT_EQ(chord.notes().size(), 0u)
      << "Chord note clashing with bass by minor 2nd should be removed";
}

TEST(PostProcessorTest, FixInterTrackClashesRemovesChordMotifMinor2nd) {
  // Chord C4 (60) clashes with Motif B3 (59) - minor 2nd
  MidiTrack chord, bass, motif;
  chord.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4
  motif.addNote(NoteEventBuilder::create(0, 480, 59, 80));  // B3

  PostProcessor::fixInterTrackClashes(chord, bass, motif);

  EXPECT_EQ(chord.notes().size(), 0u)
      << "Chord note clashing with motif by minor 2nd should be removed";
}

TEST(PostProcessorTest, FixInterTrackClashesRemovesOnceForBothClashes) {
  // Chord C4 (60) clashes with BOTH Bass B3 (59) and Motif Db4 (61)
  // Should be removed only once (not duplicated in removal list)
  MidiTrack chord, bass, motif;
  chord.addNote(NoteEventBuilder::create(0, 480, 60, 80));  // C4
  bass.addNote(NoteEventBuilder::create(0, 480, 59, 80));   // B3 - minor 2nd with chord
  motif.addNote(NoteEventBuilder::create(0, 480, 61, 80));  // Db4 - minor 2nd with chord

  PostProcessor::fixInterTrackClashes(chord, bass, motif);

  EXPECT_EQ(chord.notes().size(), 0u)
      << "Chord note clashing with both bass and motif should be removed";
}

TEST(PostProcessorTest, FixInterTrackClashesPreservesConsonantNotes) {
  // Chord E4 (64) with Bass C3 (48) - major 3rd + octave (consonant)
  // Chord E4 (64) with Motif G4 (67) - minor 3rd (consonant)
  MidiTrack chord, bass, motif;
  chord.addNote(NoteEventBuilder::create(0, 480, 64, 80));  // E4
  bass.addNote(NoteEventBuilder::create(0, 480, 48, 80));   // C3
  motif.addNote(NoteEventBuilder::create(0, 480, 67, 80));  // G4

  PostProcessor::fixInterTrackClashes(chord, bass, motif);

  EXPECT_EQ(chord.notes().size(), 1u) << "Consonant chord note should be preserved";
}

TEST(PostProcessorTest, FixInterTrackClashesHandlesMultipleNotes) {
  // Multiple chord notes, some clashing, some not
  MidiTrack chord, bass, motif;
  chord.addNote(NoteEventBuilder::create(0, 480, 60, 80));    // C4 - clashes with B3
  chord.addNote(NoteEventBuilder::create(0, 480, 64, 80));    // E4 - no clash
  chord.addNote(NoteEventBuilder::create(480, 480, 67, 80));  // G4 - clashes with Ab4
  bass.addNote(NoteEventBuilder::create(0, 480, 59, 80));     // B3 - minor 2nd with C4
  motif.addNote(NoteEventBuilder::create(480, 480, 68, 80));  // Ab4 - minor 2nd with G4

  PostProcessor::fixInterTrackClashes(chord, bass, motif);

  // C4 and G4 should be removed, E4 should remain
  EXPECT_EQ(chord.notes().size(), 1u) << "Only consonant note should remain after clash removal";
  EXPECT_EQ(chord.notes()[0].note, 64) << "E4 (consonant) should be the remaining note";
}

// ============================================================================
// Per-Section ChorusDropStyle Tests
// ============================================================================

class PerSectionDropStyleTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // Create B section with explicit drop_style followed by Chorus
    b_section_.start_tick = 0;
    b_section_.bars = 8;
    b_section_.name = "B";
    b_section_.drop_style = ChorusDropStyle::None;  // Will be set per-test

    chorus_.start_tick = 8 * TICKS_PER_BAR;
    chorus_.bars = 8;
    chorus_.name = "Chorus";
  }

  Section b_section_{SectionType::B};
  Section chorus_{SectionType::Chorus};
};

TEST_F(PerSectionDropStyleTest, UsesSectionDropStyleWhenSet) {
  // When section has explicit drop_style, it should be used
  b_section_.drop_style = ChorusDropStyle::Dramatic;
  std::vector<Section> sections = {b_section_, chorus_};

  MidiTrack chord_track;
  Tick drop_zone_start = 8 * TICKS_PER_BAR - TICKS_PER_BEAT;
  chord_track.addNote(
      NoteEventBuilder::create(drop_zone_start + TICKS_PER_BEAT / 2, TICKS_PER_BEAT / 2, 60, 80));

  MidiTrack drum_track;
  drum_track.addNote(NoteEventBuilder::create(drop_zone_start, TICKS_PER_BEAT / 4, KICK, 100));

  std::vector<MidiTrack*> tracks = {&chord_track};

  // Call with default_style=Subtle, but section has Dramatic
  PostProcessor::applyChorusDrop(tracks, sections, &drum_track, ChorusDropStyle::Subtle);

  // Dramatic style should truncate drum track too
  bool drum_in_drop_zone = false;
  for (const auto& note : drum_track.notes()) {
    if (note.start_tick >= drop_zone_start && note.start_tick < 8 * TICKS_PER_BAR) {
      drum_in_drop_zone = true;
    }
  }
  EXPECT_FALSE(drum_in_drop_zone) << "Dramatic drop_style should truncate drum track in drop zone";
}

TEST_F(PerSectionDropStyleTest, FallsBackToDefaultForBSectionWithNone) {
  // When B section has None drop_style, default_style should be used
  b_section_.drop_style = ChorusDropStyle::None;
  std::vector<Section> sections = {b_section_, chorus_};

  MidiTrack chord_track;
  Tick drop_zone_start = 8 * TICKS_PER_BAR - TICKS_PER_BEAT;
  chord_track.addNote(
      NoteEventBuilder::create(drop_zone_start + TICKS_PER_BEAT / 2, TICKS_PER_BEAT / 2, 60, 80));

  MidiTrack drum_track;
  drum_track.addNote(NoteEventBuilder::create(drop_zone_start, TICKS_PER_BEAT / 4, KICK, 100));
  size_t orig_drum_count = drum_track.notes().size();

  std::vector<MidiTrack*> tracks = {&chord_track};

  // Call with default_style=Subtle (doesn't truncate drums)
  PostProcessor::applyChorusDrop(tracks, sections, &drum_track, ChorusDropStyle::Subtle);

  // Subtle style should NOT truncate drum track
  EXPECT_EQ(drum_track.notes().size(), orig_drum_count)
      << "Subtle (default) drop_style should NOT truncate drum track";

  // But melodic tracks should still be truncated
  bool chord_in_drop_zone = false;
  for (const auto& note : chord_track.notes()) {
    if (note.start_tick >= drop_zone_start && note.start_tick < 8 * TICKS_PER_BAR) {
      chord_in_drop_zone = true;
    }
  }
  EXPECT_FALSE(chord_in_drop_zone) << "Chord track should be truncated in drop zone";
}

TEST_F(PerSectionDropStyleTest, ContinuousPreservesBackingThroughTheChorusEntry) {
  b_section_.drop_style = ChorusDropStyle::Continuous;
  std::vector<Section> sections = {b_section_, chorus_};

  MidiTrack chord_track;
  const Tick note_start = b_section_.endTick() - TICKS_PER_BEAT;
  chord_track.addNote(NoteEventBuilder::create(note_start, TICKS_PER_BEAT, 60, 80));
  std::vector<MidiTrack*> tracks = {&chord_track};

  PostProcessor::applyChorusDrop(tracks, sections, nullptr, ChorusDropStyle::Subtle);

  ASSERT_EQ(chord_track.noteCount(), 1u);
  EXPECT_EQ(chord_track.notes()[0].start_tick, note_start);
  EXPECT_EQ(chord_track.notes()[0].duration, TICKS_PER_BEAT);
}

TEST_F(PerSectionDropStyleTest, BriefCutsBackingForHalfBeatAndLeavesDrumsFlowing) {
  b_section_.drop_style = ChorusDropStyle::Brief;
  std::vector<Section> sections = {b_section_, chorus_};

  const Tick section_end = b_section_.endTick();
  const Tick note_start = section_end - TICKS_PER_BEAT;
  MidiTrack chord_track;
  chord_track.addNote(NoteEventBuilder::create(note_start, TICKS_PER_BEAT, 60, 80));
  chord_track.addNote(
      NoteEventBuilder::create(section_end - TICKS_PER_BEAT / 4, TICKS_PER_BEAT / 4, 64, 80));
  MidiTrack drum_track;
  drum_track.addNote(NoteEventBuilder::create(note_start, TICKS_PER_BEAT, KICK, 100));
  std::vector<MidiTrack*> tracks = {&chord_track};

  PostProcessor::applyChorusDrop(tracks, sections, &drum_track, ChorusDropStyle::Dramatic);

  ASSERT_EQ(chord_track.noteCount(), 1u);
  EXPECT_EQ(chord_track.notes()[0].start_tick, note_start);
  EXPECT_EQ(chord_track.notes()[0].duration, TICKS_PER_BEAT / 2);
  ASSERT_EQ(drum_track.noteCount(), 1u);
  EXPECT_EQ(drum_track.notes()[0].duration, TICKS_PER_BEAT);
}

TEST_F(PerSectionDropStyleTest, DrumHitAddsCrashAtChorusEntry) {
  // DrumHit style should add crash cymbal at chorus entry
  b_section_.drop_style = ChorusDropStyle::DrumHit;
  std::vector<Section> sections = {b_section_, chorus_};

  MidiTrack chord_track;
  MidiTrack drum_track;
  drum_track.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT / 2, KICK, 80));  // Existing note

  std::vector<MidiTrack*> tracks = {&chord_track};
  PostProcessor::applyChorusDrop(tracks, sections, &drum_track, ChorusDropStyle::Subtle);

  Tick chorus_start = chorus_.start_tick;
  bool has_crash = false;
  for (const auto& note : drum_track.notes()) {
    if (note.start_tick == chorus_start && note.note == CRASH) {
      has_crash = true;
      EXPECT_GE(note.velocity, 100u) << "Crash at chorus entry should have strong velocity";
    }
  }
  EXPECT_TRUE(has_crash) << "DrumHit style should add crash cymbal at chorus entry";
}

TEST_F(PerSectionDropStyleTest, NoneDropStyleSkipsSection) {
  // Non-B section with explicit None drop_style should be skipped
  Section interlude(SectionType::Interlude);
  interlude.start_tick = 0;
  interlude.bars = 4;
  interlude.drop_style = ChorusDropStyle::None;  // Explicit None

  std::vector<Section> sections = {interlude, chorus_};

  MidiTrack chord_track;
  Tick section_end = 4 * TICKS_PER_BAR;
  chord_track.addNote(
      NoteEventBuilder::create(section_end - TICKS_PER_BEAT, TICKS_PER_BEAT, 60, 80));
  Tick orig_duration = chord_track.notes()[0].duration;

  std::vector<MidiTrack*> tracks = {&chord_track};
  PostProcessor::applyChorusDrop(tracks, sections, nullptr, ChorusDropStyle::Subtle);

  // Note should be unchanged since Interlude has explicit None
  EXPECT_EQ(chord_track.notes()[0].duration, orig_duration)
      << "Interlude with None drop_style should not be processed";
}

TEST_F(PerSectionDropStyleTest, ExplicitDropStyleOnInterludeIsApplied) {
  // Interlude with explicit Dramatic drop_style should be processed
  Section interlude(SectionType::Interlude);
  interlude.start_tick = 0;
  interlude.bars = 4;
  interlude.drop_style = ChorusDropStyle::Dramatic;  // Explicit Dramatic

  chorus_.start_tick = 4 * TICKS_PER_BAR;
  std::vector<Section> sections = {interlude, chorus_};

  MidiTrack chord_track;
  Tick drop_zone = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  chord_track.addNote(
      NoteEventBuilder::create(drop_zone + TICKS_PER_BEAT / 2, TICKS_PER_BEAT / 2, 60, 80));

  std::vector<MidiTrack*> tracks = {&chord_track};
  PostProcessor::applyChorusDrop(tracks, sections, nullptr, ChorusDropStyle::Subtle);

  // Note in drop zone should be removed
  bool note_in_drop_zone = false;
  for (const auto& note : chord_track.notes()) {
    if (note.start_tick >= drop_zone && note.start_tick < 4 * TICKS_PER_BAR) {
      note_in_drop_zone = true;
    }
  }
  EXPECT_FALSE(note_in_drop_zone)
      << "Interlude with explicit Dramatic drop_style should process drop zone";
}

TEST_F(PerSectionDropStyleTest, MultipleSectionsWithDifferentDropStyles) {
  // Test multiple B sections with different drop styles
  Section b1(SectionType::B);
  b1.start_tick = 0;
  b1.bars = 8;
  b1.drop_style = ChorusDropStyle::Subtle;

  Section chorus1(SectionType::Chorus);
  chorus1.start_tick = 8 * TICKS_PER_BAR;
  chorus1.bars = 8;

  Section b2(SectionType::B);
  b2.start_tick = 16 * TICKS_PER_BAR;
  b2.bars = 8;
  b2.drop_style = ChorusDropStyle::Dramatic;

  Section chorus2(SectionType::Chorus);
  chorus2.start_tick = 24 * TICKS_PER_BAR;
  chorus2.bars = 8;

  std::vector<Section> sections = {b1, chorus1, b2, chorus2};

  MidiTrack drum_track;
  // Add drum notes in both drop zones
  Tick drop1 = 8 * TICKS_PER_BAR - TICKS_PER_BEAT;
  Tick drop2 = 24 * TICKS_PER_BAR - TICKS_PER_BEAT;
  drum_track.addNote(NoteEventBuilder::create(drop1, TICKS_PER_BEAT / 4, KICK, 100));
  drum_track.addNote(NoteEventBuilder::create(drop2, TICKS_PER_BEAT / 4, KICK, 100));

  MidiTrack chord_track;
  std::vector<MidiTrack*> tracks = {&chord_track};

  PostProcessor::applyChorusDrop(tracks, sections, &drum_track, ChorusDropStyle::None);

  // Count drum notes in each drop zone
  int drums_in_drop1 = 0;
  int drums_in_drop2 = 0;
  for (const auto& note : drum_track.notes()) {
    if (note.start_tick >= drop1 && note.start_tick < 8 * TICKS_PER_BAR) {
      drums_in_drop1++;
    }
    if (note.start_tick >= drop2 && note.start_tick < 24 * TICKS_PER_BAR) {
      drums_in_drop2++;
    }
  }

  // B1 has Subtle: drum notes should remain
  EXPECT_GT(drums_in_drop1, 0) << "Subtle drop_style should NOT truncate drum track";

  // B2 has Dramatic: drum notes should be removed
  EXPECT_EQ(drums_in_drop2, 0) << "Dramatic drop_style should truncate drum track";
}

// ============================================================================
// DrumStyle-based Timing Profile Tests
// ============================================================================

TEST(DrumTimingProfileTest, StandardProfileMatchesDocumentedPocketDirections) {
  constexpr uint8_t HH = 42;
  constexpr uint8_t SD = 38;
  constexpr uint8_t BD = 36;

  Tick start = TICKS_PER_BAR;  // Beat 0 (downbeat)

  MidiTrack vocal, bass, drums;
  drums.addNote(NoteEventBuilder::create(start, 60, HH, 80));
  drums.addNote(NoteEventBuilder::create(start, 60, SD, 80));
  drums.addNote(NoteEventBuilder::create(start, 60, BD, 80));

  // Explicitly pass DrumStyle::Standard
  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, nullptr, 50,
                                         VocalStylePreset::Standard, DrumStyle::Standard);

  for (const auto& note : drums.notes()) {
    if (note.note == HH) {
      EXPECT_EQ(note.start_tick, start - 8) << "Standard profile: HH should be 8 ticks early";
    } else if (note.note == SD) {
      EXPECT_EQ(note.start_tick, start + 4) << "Standard profile: snare should be 4 ticks late";
    } else if (note.note == BD) {
      EXPECT_EQ(note.start_tick, start - 1) << "Standard profile: kick on downbeat should be -1";
    }
  }
}

TEST(DrumTimingProfileTest, SparseProducesSmallerOffsetsThanStandard) {
  // Sparse (Ballad) profile should have smaller absolute offsets for
  // a more subtle, relaxed groove feel.
  constexpr uint8_t HH = 42;
  constexpr uint8_t SD = 38;
  constexpr uint8_t BD = 36;

  // Use beat 1 (backbeat) for snare comparison
  Tick beat1 = TICKS_PER_BAR + TICKS_PER_BEAT;

  // Standard profile
  MidiTrack vocal_std, bass_std, drums_std;
  drums_std.addNote(NoteEventBuilder::create(beat1, 60, HH, 80));
  drums_std.addNote(NoteEventBuilder::create(beat1, 60, SD, 80));
  drums_std.addNote(NoteEventBuilder::create(beat1, 60, BD, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_std, bass_std, drums_std, nullptr, 50,
                                         VocalStylePreset::Standard, DrumStyle::Standard);

  // Sparse profile
  MidiTrack vocal_sparse, bass_sparse, drums_sparse;
  drums_sparse.addNote(NoteEventBuilder::create(beat1, 60, HH, 80));
  drums_sparse.addNote(NoteEventBuilder::create(beat1, 60, SD, 80));
  drums_sparse.addNote(NoteEventBuilder::create(beat1, 60, BD, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_sparse, bass_sparse, drums_sparse, nullptr, 50,
                                         VocalStylePreset::Standard, DrumStyle::Sparse);

  // Compare absolute offsets: Sparse should be smaller
  for (size_t idx = 0; idx < drums_std.notes().size(); ++idx) {
    int std_offset = static_cast<int>(drums_std.notes()[idx].start_tick) - static_cast<int>(beat1);
    int sparse_offset =
        static_cast<int>(drums_sparse.notes()[idx].start_tick) - static_cast<int>(beat1);
    EXPECT_LE(std::abs(sparse_offset), std::abs(std_offset))
        << "Sparse offset for note " << static_cast<int>(drums_sparse.notes()[idx].note)
        << " should be <= Standard offset in magnitude";
  }
}

TEST(DrumTimingProfileTest, SynthProducesNearZeroKickOffsets) {
  // Synth profile should have near-zero kick offsets for precision feel.
  constexpr uint8_t BD = 36;

  Tick downbeat = TICKS_PER_BAR;  // Beat 0

  MidiTrack vocal, bass, drums;
  drums.addNote(NoteEventBuilder::create(downbeat, 60, BD, 80));
  PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, nullptr, 50,
                                         VocalStylePreset::Standard, DrumStyle::Synth);

  int kick_offset = static_cast<int>(drums.notes()[0].start_tick) - static_cast<int>(downbeat);
  EXPECT_EQ(kick_offset, 0) << "Synth profile: kick on downbeat should have zero offset";
}

TEST(DrumTimingProfileTest, UpbeatProducesLargerHiHatPush) {
  // Upbeat (Idol) profile should have larger hi-hat push for driving feel.
  constexpr uint8_t HH = 42;

  // Use offbeat position on beat 2 for strongest push comparison
  Tick offbeat = TICKS_PER_BAR + TICKS_PER_BEAT + TICKS_PER_BEAT / 2;

  // Standard profile
  MidiTrack vocal_std, bass_std, drums_std;
  drums_std.addNote(NoteEventBuilder::create(offbeat, 60, HH, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_std, bass_std, drums_std, nullptr, 50,
                                         VocalStylePreset::Standard, DrumStyle::Standard);

  // Upbeat profile
  MidiTrack vocal_up, bass_up, drums_up;
  drums_up.addNote(NoteEventBuilder::create(offbeat, 60, HH, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_up, bass_up, drums_up, nullptr, 50,
                                         VocalStylePreset::Standard, DrumStyle::Upbeat);

  int std_offset = static_cast<int>(drums_std.notes()[0].start_tick) - static_cast<int>(offbeat);
  int up_offset = static_cast<int>(drums_up.notes()[0].start_tick) - static_cast<int>(offbeat);

  EXPECT_LT(up_offset, std_offset) << "Upbeat profile should have larger hi-hat push than Standard";
}

TEST(DrumTimingProfileTest, AllProfilesReturnValidProfiles) {
  // Verify that all 8 DrumStyle values produce valid profiles without crash.
  constexpr DrumStyle all_styles[] = {
      DrumStyle::Sparse, DrumStyle::Standard, DrumStyle::FourOnFloor, DrumStyle::Upbeat,
      DrumStyle::Rock,   DrumStyle::Synth,    DrumStyle::Trap,        DrumStyle::Latin,
  };

  constexpr uint8_t HH = 42;
  constexpr uint8_t SD = 38;
  constexpr uint8_t BD = 36;

  for (auto style : all_styles) {
    MidiTrack vocal, bass, drums;
    Tick start = TICKS_PER_BAR;
    drums.addNote(NoteEventBuilder::create(start, 60, HH, 80));
    drums.addNote(NoteEventBuilder::create(start, 60, SD, 80));
    drums.addNote(NoteEventBuilder::create(start, 60, BD, 80));

    // Should not crash
    PostProcessor::applyMicroTimingOffsets(vocal, bass, drums, nullptr, 50,
                                           VocalStylePreset::Standard, style);

    // Verify notes still exist
    EXPECT_EQ(drums.notes().size(), 3u)
        << "All 3 drum notes should remain for style " << static_cast<int>(style);

    // Verify tick values are reasonable (within +/-50 of original)
    for (const auto& note : drums.notes()) {
      int offset = static_cast<int>(note.start_tick) - static_cast<int>(start);
      EXPECT_GE(offset, -50) << "Offset too negative for style " << static_cast<int>(style);
      EXPECT_LE(offset, 50) << "Offset too positive for style " << static_cast<int>(style);
    }
  }
}

TEST(DrumTimingProfileTest, DriveFeelAppliesOnTopOfProfile) {
  // Verify that drive_feel multiplier is applied on top of profile values.
  constexpr uint8_t HH = 42;
  Tick start = TICKS_PER_BAR;

  // Sparse profile with aggressive drive (1.5x)
  MidiTrack vocal_agg, bass_agg, drums_agg;
  drums_agg.addNote(NoteEventBuilder::create(start, 60, HH, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_agg, bass_agg, drums_agg, nullptr, 100,
                                         VocalStylePreset::Standard, DrumStyle::Sparse);

  // Sparse profile with laid-back drive (0.5x)
  MidiTrack vocal_laid, bass_laid, drums_laid;
  drums_laid.addNote(NoteEventBuilder::create(start, 60, HH, 80));
  PostProcessor::applyMicroTimingOffsets(vocal_laid, bass_laid, drums_laid, nullptr, 0,
                                         VocalStylePreset::Standard, DrumStyle::Sparse);

  int agg_offset = static_cast<int>(drums_agg.notes()[0].start_tick) - static_cast<int>(start);
  int laid_offset = static_cast<int>(drums_laid.notes()[0].start_tick) - static_cast<int>(start);

  // Aggressive drive should produce larger absolute offsets than laid-back
  EXPECT_LT(agg_offset, laid_offset)
      << "Aggressive drive should amplify Sparse hi-hat push more than laid-back";
}

// ============================================================================
// synchronizeBassKick Tests
// ============================================================================

class BassKickSyncTest : public ::testing::Test {
 protected:
  static constexpr Tick kNoEnd = std::numeric_limits<Tick>::max();
  MidiTrack bass_;
  MidiTrack drums_;
};

TEST_F(BassKickSyncTest, SnapsNearbyBassNoteToKick) {
  // Kick at tick 480, bass note at tick 500 (20 ticks away)
  drums_.addNote(NoteEventBuilder::create(480, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(500, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  // Standard tolerance is 48, so 20 ticks should snap
  EXPECT_EQ(bass_.notes()[0].start_tick, 480u) << "Bass note within tolerance should snap to kick";
}

TEST_F(BassKickSyncTest, DoesNotSnapBeyondTolerance) {
  // Kick at tick 480, bass note at tick 580 (100 ticks away)
  drums_.addNote(NoteEventBuilder::create(480, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(580, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  // 100 ticks exceeds Standard tolerance of 48
  EXPECT_EQ(bass_.notes()[0].start_tick, 580u) << "Bass note beyond tolerance should not be moved";
}

TEST_F(BassKickSyncTest, AlreadyAlignedNotMoved) {
  // Both at tick 960
  drums_.addNote(NoteEventBuilder::create(960, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(960, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  EXPECT_EQ(bass_.notes()[0].start_tick, 960u) << "Already-aligned bass note should stay put";
}

TEST_F(BassKickSyncTest, SnapsToNearestKick) {
  // Two kicks at 480 and 960, bass note at 930 (closer to 960)
  drums_.addNote(NoteEventBuilder::create(480, 60, KICK, 100));
  drums_.addNote(NoteEventBuilder::create(960, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(930, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  EXPECT_EQ(bass_.notes()[0].start_tick, 960u) << "Bass note should snap to the nearest kick";
}

TEST_F(BassKickSyncTest, ANoteMovedOntoALaterKickEndsByTheArrangementsEnd) {
  const Tick arrangement_end = 4 * TICKS_PER_BAR;
  const Tick kick = arrangement_end - 200;
  drums_.addNote(NoteEventBuilder::create(kick, 60, KICK, 100));
  // Written to the arrangement's end, 20 ticks before the kick.
  bass_.addNote(NoteEventBuilder::create(kick - 20, 220, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, arrangement_end, DrumStyle::Standard);

  const auto& note = bass_.notes()[0];
  ASSERT_EQ(note.start_tick, kick) << "the note was not moved onto the kick";
  EXPECT_EQ(note.start_tick + note.duration, arrangement_end)
      << "the moved note ends at " << note.start_tick + note.duration << ", the arrangement at "
      << arrangement_end;
}

TEST_F(BassKickSyncTest, IgnoresNonKickDrumNotes) {
  // Only snare at tick 480, no kick
  drums_.addNote(NoteEventBuilder::create(480, 60, SNARE, 100));
  bass_.addNote(NoteEventBuilder::create(500, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  EXPECT_EQ(bass_.notes()[0].start_tick, 500u)
      << "Bass note should not snap to non-kick drum notes";
}

TEST_F(BassKickSyncTest, EmptyDrumsDoesNothing) {
  bass_.addNote(NoteEventBuilder::create(500, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  EXPECT_EQ(bass_.notes()[0].start_tick, 500u) << "Empty drums should leave bass unchanged";
}

TEST_F(BassKickSyncTest, SparseStyleHasLooseTolerance) {
  // Kick at 480, bass at 540 (60 ticks away)
  // Standard tolerance=48 would reject, but Sparse tolerance=72 should accept
  drums_.addNote(NoteEventBuilder::create(480, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(540, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Sparse);

  EXPECT_EQ(bass_.notes()[0].start_tick, 480u)
      << "Sparse style should use looser tolerance (72 ticks)";
}

TEST_F(BassKickSyncTest, ElectronicStyleHasTightTolerance) {
  // Kick at 480, bass at 510 (30 ticks away)
  // FourOnFloor tolerance=24 should reject 30 ticks
  drums_.addNote(NoteEventBuilder::create(480, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(510, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::FourOnFloor);

  EXPECT_EQ(bass_.notes()[0].start_tick, 510u)
      << "FourOnFloor style should use tight tolerance (24 ticks)";
}

TEST_F(BassKickSyncTest, ElectronicStyleSnapsWithinTightTolerance) {
  // Kick at 480, bass at 500 (20 ticks away, within 24)
  drums_.addNote(NoteEventBuilder::create(480, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(500, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::FourOnFloor);

  EXPECT_EQ(bass_.notes()[0].start_tick, 480u)
      << "FourOnFloor style should snap within tight tolerance";
}

TEST_F(BassKickSyncTest, MultipleBassNotesProcessedIndependently) {
  // Two kicks at 480 and 1920
  drums_.addNote(NoteEventBuilder::create(480, 60, KICK, 100));
  drums_.addNote(NoteEventBuilder::create(1920, 60, KICK, 100));

  // Bass note near first kick, another far from any kick
  bass_.addNote(NoteEventBuilder::create(500, 240, 36, 80));
  bass_.addNote(NoteEventBuilder::create(1200, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  EXPECT_EQ(bass_.notes()[0].start_tick, 480u) << "First bass note should snap to nearby kick";
  EXPECT_EQ(bass_.notes()[1].start_tick, 1200u)
      << "Second bass note should stay (too far from any kick)";
}

TEST_F(BassKickSyncTest, BassBeforeKickSnapsForward) {
  // Kick at 480, bass at 460 (bass is 20 ticks before kick)
  drums_.addNote(NoteEventBuilder::create(480, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(460, 240, 36, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  EXPECT_EQ(bass_.notes()[0].start_tick, 480u)
      << "Bass note slightly before kick should snap forward to kick";
}

TEST_F(BassKickSyncTest, DoesNotSnapForwardIntoNextBassNote) {
  drums_.addNote(NoteEventBuilder::create(480, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(460, 240, 36, 80));  // Ends exactly at next note.
  bass_.addNote(NoteEventBuilder::create(700, 240, 38, 80));

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  EXPECT_EQ(bass_.notes()[0].start_tick, 460u)
      << "Forward snapping must not overlap the following bass note.";
}

TEST_F(BassKickSyncTest, DoesNotSnapBackwardIntoPreviousBassNote) {
  drums_.addNote(NoteEventBuilder::create(460, 60, KICK, 100));
  bass_.addNote(NoteEventBuilder::create(0, 480, 36, 80));
  bass_.addNote(NoteEventBuilder::create(500, 240, 38, 80));  // Starts after the previous note.

  PostProcessor::synchronizeBassKick(bass_, drums_, kNoEnd, DrumStyle::Standard);

  EXPECT_EQ(bass_.notes()[1].start_tick, 500u)
      << "Backward snapping must not overlap the preceding bass note.";
}

// ============================================================================
// Arrangement Holes Tests
// Now tests TrackBase::removeArrangementHoleNotes() instead of PostProcessor
// ============================================================================

// Test-only TrackBase subclass that exposes removeArrangementHoleNotes()
class TestTrackForHoles : public TrackBase {
 public:
  explicit TestTrackForHoles(TrackRole role) : role_(role) {}
  TrackRole getRole() const override { return role_; }
  TrackPriority getDefaultPriority() const override { return TrackPriority::None; }
  PhysicalModel getPhysicalModel() const override { return {}; }
  ChordBoundaryPolicy getChordBoundaryPolicy() const override { return ChordBoundaryPolicy::None; }
  void doGenerateFullTrack(MidiTrack&, const FullTrackContext&) override {}

  void applyHoles(MidiTrack& track, const FullTrackContext& ctx) {
    removeArrangementHoleNotes(track, ctx);
  }

 private:
  TrackRole role_;
};

class ArrangementHolesTest : public ::testing::Test {
 protected:
  Song song_;
  FullTrackContext ctx_;

  void SetUp() override { ctx_.song = &song_; }

  void applyHoles(MidiTrack& track, TrackRole role) {
    TestTrackForHoles gen(role);
    gen.applyHoles(track, ctx_);
  }
};

TEST_F(ArrangementHolesTest, ChorusMaxPeakMutesBackgroundFinalTwoBeats) {
  // 8-bar chorus with Max peak level
  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 8;
  chorus.peak_level = PeakLevel::Max;
  song_.setArrangement(Arrangement({chorus}));

  Tick section_end = chorus.endTick();                 // 8 * 1920 = 15360
  Tick hole_start = section_end - TICKS_PER_BEAT * 2;  // last 2 beats

  // Notes in the hole zone
  MidiTrack motif, arpeggio, aux, chord;
  motif.addNote(NoteEventBuilder::create(hole_start, 240, 60, 80));
  arpeggio.addNote(NoteEventBuilder::create(hole_start + 240, 240, 64, 80));
  aux.addNote(NoteEventBuilder::create(hole_start + 480, 240, 67, 80));

  // Notes before the hole zone (should survive)
  motif.addNote(NoteEventBuilder::create(0, 480, 60, 80));
  chord.addNote(NoteEventBuilder::create(0, 480, 64, 80));

  applyHoles(motif, TrackRole::Motif);
  applyHoles(arpeggio, TrackRole::Arpeggio);
  applyHoles(aux, TrackRole::Aux);
  applyHoles(chord, TrackRole::Chord);

  // Notes in hole zone should be removed
  EXPECT_EQ(motif.notes().size(), 1u) << "Motif should keep note before hole, remove note in hole";
  EXPECT_EQ(arpeggio.notes().size(), 0u) << "Arpeggio note in hole should be removed";
  EXPECT_EQ(aux.notes().size(), 0u) << "Aux note in hole should be removed";
  // Chord should be unaffected (chorus holes only mute motif/arpeggio/aux/guitar)
  EXPECT_EQ(chord.notes().size(), 1u) << "Chord should be unaffected by chorus hole";
}

TEST_F(ArrangementHolesTest, ChorusNonMaxPeakNotAffected) {
  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 8;
  chorus.peak_level = PeakLevel::None;  // Not Max
  song_.setArrangement(Arrangement({chorus}));

  Tick section_end = chorus.endTick();
  Tick hole_start = section_end - TICKS_PER_BEAT * 2;

  MidiTrack motif;
  motif.addNote(NoteEventBuilder::create(hole_start, 240, 60, 80));

  applyHoles(motif, TrackRole::Motif);

  EXPECT_EQ(motif.notes().size(), 1u) << "Non-Max chorus should not mute notes";
}

TEST_F(ArrangementHolesTest, BridgeMutesFirstTwoBeats) {
  Section bridge(SectionType::Bridge);
  bridge.start_tick = 0;
  bridge.bars = 4;
  song_.setArrangement(Arrangement({bridge}));

  Tick hole_end = TICKS_PER_BEAT * 2;

  // Notes in hole zone (bridge first 2 beats)
  MidiTrack motif, arpeggio, chord, bass;
  motif.addNote(NoteEventBuilder::create(0, 480, 60, 80));
  arpeggio.addNote(NoteEventBuilder::create(240, 240, 64, 80));
  chord.addNote(NoteEventBuilder::create(0, 960, 48, 80));
  bass.addNote(NoteEventBuilder::create(0, 480, 36, 80));

  // Notes after hole zone (should survive)
  motif.addNote(NoteEventBuilder::create(hole_end, 480, 60, 80));
  bass.addNote(NoteEventBuilder::create(hole_end, 480, 36, 80));

  applyHoles(motif, TrackRole::Motif);
  applyHoles(arpeggio, TrackRole::Arpeggio);
  applyHoles(chord, TrackRole::Chord);
  applyHoles(bass, TrackRole::Bass);

  EXPECT_EQ(motif.notes().size(), 1u) << "Motif: keep note after hole, remove note in hole";
  EXPECT_EQ(arpeggio.notes().size(), 0u) << "Arpeggio in hole should be removed";
  EXPECT_EQ(chord.notes().size(), 0u) << "Chord in hole should be removed (bridge)";
  EXPECT_EQ(bass.notes().size(), 1u) << "Bass: keep note after hole, remove note in hole";
}

TEST_F(ArrangementHolesTest, EmptySectionsDoNothing) {
  // Empty arrangement (no sections)
  MidiTrack motif;
  motif.addNote(NoteEventBuilder::create(0, 480, 60, 80));

  applyHoles(motif, TrackRole::Motif);
  EXPECT_EQ(motif.notes().size(), 1u);
}

TEST_F(ArrangementHolesTest, VocalNotAffected) {
  Section bridge(SectionType::Bridge);
  bridge.start_tick = 0;
  bridge.bars = 4;
  song_.setArrangement(Arrangement({bridge}));

  MidiTrack vocal;
  vocal.addNote(NoteEventBuilder::create(0, 480, 60, 80));

  applyHoles(vocal, TrackRole::Vocal);
  EXPECT_EQ(vocal.notes().size(), 1u) << "Vocal should never be affected by arrangement holes";
}

TEST_F(ArrangementHolesTest, DrumsNotAffected) {
  Section bridge(SectionType::Bridge);
  bridge.start_tick = 0;
  bridge.bars = 4;
  song_.setArrangement(Arrangement({bridge}));

  MidiTrack drums;
  drums.addNote(NoteEventBuilder::create(0, 480, 36, 80));

  applyHoles(drums, TrackRole::Drums);
  EXPECT_EQ(drums.notes().size(), 1u) << "Drums should never be affected by arrangement holes";
}

// ============================================================================
// smoothLargeLeaps Tests
// ============================================================================

class SmoothLargeLeapsTest : public ::testing::Test {
 protected:
  MidiTrack track_;
};

TEST_F(SmoothLargeLeapsTest, NoNotesDoesNothing) {
  PostProcessor::smoothLargeLeaps(track_);
  EXPECT_TRUE(track_.notes().empty());
}

TEST_F(SmoothLargeLeapsTest, SingleNoteDoesNothing) {
  track_.addNote(NoteEventBuilder::create(0, 480, 60, 80));
  PostProcessor::smoothLargeLeaps(track_);
  EXPECT_EQ(track_.notes().size(), 1u);
}

TEST_F(SmoothLargeLeapsTest, SmallLeapsPreserved) {
  // C4 -> E4 -> G4 (4st, 3st) - all within 12 semitones
  track_.addNote(NoteEventBuilder::create(0, 480, 60, 80));
  track_.addNote(NoteEventBuilder::create(480, 480, 64, 80));
  track_.addNote(NoteEventBuilder::create(960, 480, 67, 80));
  PostProcessor::smoothLargeLeaps(track_);
  EXPECT_EQ(track_.notes().size(), 3u);
}

TEST_F(SmoothLargeLeapsTest, ExactOctavePreserved) {
  // C4 -> C5 (12 semitones exactly) - at the boundary, preserved
  track_.addNote(NoteEventBuilder::create(0, 480, 60, 80));
  track_.addNote(NoteEventBuilder::create(480, 480, 72, 80));
  PostProcessor::smoothLargeLeaps(track_);
  EXPECT_EQ(track_.notes().size(), 2u);
}

TEST_F(SmoothLargeLeapsTest, LargeLeapNoteRemoved) {
  // C4 -> C4+2oct (24 semitones) - too large, second note removed
  track_.addNote(NoteEventBuilder::create(0, 480, 60, 80));
  track_.addNote(NoteEventBuilder::create(480, 480, 84, 80));
  PostProcessor::smoothLargeLeaps(track_);
  EXPECT_EQ(track_.notes().size(), 1u);
  EXPECT_EQ(track_.notes()[0].note, 60);
}

TEST_F(SmoothLargeLeapsTest, DownwardLargeLeapRemoved) {
  // G5 -> G3 (-24 semitones) - too large
  track_.addNote(NoteEventBuilder::create(0, 480, 79, 80));
  track_.addNote(NoteEventBuilder::create(480, 480, 55, 80));
  PostProcessor::smoothLargeLeaps(track_);
  EXPECT_EQ(track_.notes().size(), 1u);
  EXPECT_EQ(track_.notes()[0].note, 79);
}

TEST_F(SmoothLargeLeapsTest, CascadingRemovalHandled) {
  // A(60) -> B(62) -> C(86) -> D(64)
  // First pass: B->C (24st) removes C, creating B(62)->D(64) which is fine
  track_.addNote(NoteEventBuilder::create(0, 480, 60, 80));
  track_.addNote(NoteEventBuilder::create(480, 480, 62, 80));
  track_.addNote(NoteEventBuilder::create(960, 480, 86, 80));
  track_.addNote(NoteEventBuilder::create(1440, 480, 64, 80));
  PostProcessor::smoothLargeLeaps(track_);
  EXPECT_EQ(track_.notes().size(), 3u);
  EXPECT_EQ(track_.notes()[0].note, 60);
  EXPECT_EQ(track_.notes()[1].note, 62);
  EXPECT_EQ(track_.notes()[2].note, 64);
}

TEST_F(SmoothLargeLeapsTest, CascadingRemovalWithNewLeap) {
  // A(60) -> B(80) -> C(55) - removing B creates A(60)->C(55) which is 5st (ok)
  // But if A(60) -> B(80) -> C(40), removing B creates A(60)->C(40) = 20st -> C removed too
  track_.addNote(NoteEventBuilder::create(0, 480, 60, 80));
  track_.addNote(NoteEventBuilder::create(480, 480, 80, 80));
  track_.addNote(NoteEventBuilder::create(960, 480, 40, 80));
  PostProcessor::smoothLargeLeaps(track_);
  EXPECT_EQ(track_.notes().size(), 1u);  // Only A remains
  EXPECT_EQ(track_.notes()[0].note, 60);
}

TEST_F(SmoothLargeLeapsTest, UnsortedNotesGetSorted) {
  // Notes added out of order should be sorted first
  track_.addNote(NoteEventBuilder::create(960, 480, 67, 80));  // G4
  track_.addNote(NoteEventBuilder::create(0, 480, 60, 80));    // C4
  track_.addNote(NoteEventBuilder::create(480, 480, 64, 80));  // E4
  PostProcessor::smoothLargeLeaps(track_);
  EXPECT_EQ(track_.notes().size(), 3u);
  // Should be sorted by tick
  EXPECT_EQ(track_.notes()[0].start_tick, 0u);
  EXPECT_EQ(track_.notes()[1].start_tick, 480u);
  EXPECT_EQ(track_.notes()[2].start_tick, 960u);
}

TEST_F(SmoothLargeLeapsTest, CustomMaxSemitones) {
  // With max_semitones=6, even a 7st leap should be removed
  track_.addNote(NoteEventBuilder::create(0, 480, 60, 80));    // C4
  track_.addNote(NoteEventBuilder::create(480, 480, 67, 80));  // G4 (7st)
  PostProcessor::smoothLargeLeaps(track_, 6);
  EXPECT_EQ(track_.notes().size(), 1u);
}

// ============================================================================
// Regression: Aux Large Leap at Section Boundaries (seed=17, bp=5)
// ============================================================================

TEST_F(SmoothLargeLeapsTest, NoLeapIsJudgedAcrossAPhraseRest) {
  // Intro notes (high register ~72-76)
  track_.addNote(NoteEventBuilder::create(0, 240, 72, 70));
  track_.addNote(NoteEventBuilder::create(240, 240, 72, 70));
  track_.addNote(NoteEventBuilder::create(480, 240, 76, 70));
  track_.addNote(NoteEventBuilder::create(960, 240, 72, 70));
  track_.addNote(NoteEventBuilder::create(1440, 240, 76, 70));

  // More than a bar of rest, then the chorus line enters low (~55-57).
  track_.addNote(NoteEventBuilder::create(3840, 1920, 57, 60));
  track_.addNote(NoteEventBuilder::create(5760, 1920, 55, 60));
  track_.addNote(NoteEventBuilder::create(7680, 1920, 57, 60));

  PostProcessor::smoothLargeLeaps(track_);

  // 76 -> 57 is 19 semitones, but across the rest it is a new phrase entering,
  // not a leap inside one.
  EXPECT_EQ(track_.notes().size(), 8u);
}

TEST_F(SmoothLargeLeapsTest, PersistentRegisterShiftIsKept) {
  // A line that moves up more than an octave and stays there. Every note after
  // the shift is also more than an octave from the last note before it, so
  // judging each against that note alone deletes the whole remainder.
  const uint8_t pitches[] = {57, 59, 60, 74, 76, 74, 72, 74};
  Tick tick = 0;
  for (uint8_t pitch : pitches) {
    track_.addNote(NoteEventBuilder::create(tick, TICKS_PER_BEAT, pitch, 70));
    tick += TICKS_PER_BEAT;
  }
  ASSERT_GT(std::abs(74 - 60), 12);

  PostProcessor::smoothLargeLeaps(track_);

  ASSERT_EQ(track_.notes().size(), std::size(pitches));
  for (size_t idx = 0; idx < std::size(pitches); ++idx) {
    EXPECT_EQ(track_.notes()[idx].note, pitches[idx]) << idx;
  }
}

TEST_F(SmoothLargeLeapsTest, AnIsolatedSpikeInsideAPhraseIsStillRemoved) {
  track_.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 60, 70));
  track_.addNote(NoteEventBuilder::create(TICKS_PER_BEAT, TICKS_PER_BEAT, 79, 70));
  track_.addNote(NoteEventBuilder::create(2 * TICKS_PER_BEAT, TICKS_PER_BEAT, 62, 70));

  PostProcessor::smoothLargeLeaps(track_);

  ASSERT_EQ(track_.notes().size(), 2u);
  EXPECT_EQ(track_.notes()[0].note, 60);
  EXPECT_EQ(track_.notes()[1].note, 62);
}

TEST(PostProcessorTest, FixMotifVocalClashesPinchedRangeResolvesBelowVocal) {
  // Pinched-range crossing regression (RhythmLock seed 10): motif A4 (69)
  // sits above a sustained vocal D4 (62). Over an Am chord (degree 5: A, C,
  // E) the strict register [MOTIF_LOW=60, ceiling=62] contains only C4 (60),
  // which clashes with the vocal (M2), so the crossing previously survived.
  // The relaxed floor (one octave below MOTIF_LOW) must resolve to a chord
  // tone at or below the vocal (A3=57 expected).
  MidiTrack motif, vocal;
  vocal.addNote(NoteEventBuilder::create(0, 1920, 62, 80));  // D4 sustain
  motif.addNote(NoteEventBuilder::create(0, 480, 69, 80));   // A4 above vocal

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(5);  // vi = Am: pitch classes 9, 0, 4

  PostProcessor::fixMotifVocalClashes(motif, vocal, harmony, true);

  EXPECT_LE(motif.notes()[0].note, 62)
      << "Crossing note must be resolved to at or below the vocal, got "
      << static_cast<int>(motif.notes()[0].note);
  int pc = motif.notes()[0].note % 12;
  EXPECT_TRUE(pc == 9 || pc == 0 || pc == 4)
      << "Resolution must be an Am chord tone, got pitch class " << pc;
}

// ============================================================================
// Motif Repeated-Pitch Run Breaking Tests (fixMotifRepeatedPitches)
// ============================================================================

TEST(PostProcessorTest, FixMotifRepeatedPitchesBreaksLongRun) {
  // 8 consecutive E4 (64) quarter notes with no overlapping vocal.
  MidiTrack motif, vocal;
  for (int i = 0; i < 8; ++i) {
    motif.addNote(NoteEventBuilder::create(static_cast<Tick>(i) * 480, 480, 64, 80));
  }

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);  // C major: C, E, G

  PostProcessor::fixMotifRepeatedPitches(motif, vocal, harmony, 5);

  EXPECT_LE(test::longestSamePitchRun(motif).length, 5)
      << "Run of 8 must be broken at the threshold";
  for (const auto& note : motif.notes()) {
    int pc = note.note % 12;
    EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7)
        << "Replacement must be a chord tone, got pitch " << static_cast<int>(note.note);
  }
}

TEST(PostProcessorTest, FixMotifRepeatedPitchesKeepsShortRuns) {
  // A run exactly at the threshold must be left untouched.
  MidiTrack motif, vocal;
  for (int i = 0; i < 5; ++i) {
    motif.addNote(NoteEventBuilder::create(static_cast<Tick>(i) * 480, 480, 64, 80));
  }

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);

  PostProcessor::fixMotifRepeatedPitches(motif, vocal, harmony, 5);

  for (const auto& note : motif.notes()) {
    EXPECT_EQ(note.note, 64) << "Run at the threshold must not be modified";
  }
}

TEST(PostProcessorTest, FixMotifRepeatedPitchesRespectsVocalCeilingPinch) {
  // Pinched range: the vocal holds C4 (60) == MOTIF_LOW across the whole run,
  // so the strict range [MOTIF_LOW, ceiling] contains no alternative chord
  // tone (observed in BP1/BP5: 10-14 unison repeats). The relaxed floor must
  // break the run with a chord tone BELOW the vocal, never above it.
  MidiTrack motif, vocal;
  vocal.addNote(NoteEventBuilder::create(0, 10 * 480, 60, 80));  // C4 sustain
  for (int i = 0; i < 10; ++i) {
    motif.addNote(NoteEventBuilder::create(static_cast<Tick>(i) * 480, 480, 60, 80));
  }

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);  // C major: candidates below 60 are G3 (55), E3 (52)

  PostProcessor::fixMotifRepeatedPitches(motif, vocal, harmony, 5);

  EXPECT_LE(test::longestSamePitchRun(motif).length, 5) << "Pinched-range run must still be broken";
  for (const auto& note : motif.notes()) {
    EXPECT_LE(note.note, 60) << "Run-breaking must not cross above the vocal";
    int pc = note.note % 12;
    EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7)
        << "Replacement must be a chord tone, got pitch " << static_cast<int>(note.note);
  }
}

TEST(PostProcessorTest, FixMotifRepeatedPitchesSkipsOctaveStacks) {
  // Octave-doubled onsets (two notes at the same tick) are a texture, not a
  // melodic run; they must be left untouched.
  MidiTrack motif, vocal;
  for (int i = 0; i < 8; ++i) {
    Tick start = static_cast<Tick>(i) * 480;
    motif.addNote(NoteEventBuilder::create(start, 480, 60, 80));
    motif.addNote(NoteEventBuilder::create(start, 480, 72, 80));
  }

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);

  PostProcessor::fixMotifRepeatedPitches(motif, vocal, harmony, 5);

  for (const auto& note : motif.notes()) {
    EXPECT_TRUE(note.note == 60 || note.note == 72)
        << "Stacked onsets must not be modified, got " << static_cast<int>(note.note);
  }
}

TEST(PostProcessorTest, FixMotifRepeatedPitchesRejectsCloseSecondsAgainstAux) {
  MidiTrack motif, vocal, aux;
  for (int i = 0; i < 8; ++i) {
    motif.addNote(
        NoteEventBuilder::create(static_cast<Tick>(i) * TICK_QUARTER, TICK_QUARTER, 64, 80));
  }

  // The collision detector only knows registered tracks in this unit test.
  // Populate the separate Aux input with close seconds around every C-major
  // replacement register, so accepting any replacement would prove the Aux
  // guard was skipped.
  for (uint8_t pitch = 36; pitch <= 96; ++pitch) {
    const uint8_t pitch_class = pitch % 12;
    if (pitch_class == 0 || pitch_class == 4 || pitch_class == 7) {
      aux.addNote(NoteEventBuilder::create(0, 8 * TICK_QUARTER, pitch + 1, 80));
      aux.addNote(NoteEventBuilder::create(0, 8 * TICK_QUARTER, pitch + 2, 80));
    }
  }

  test::StubHarmonyContext harmony;
  harmony.setChordDegree(0);
  PostProcessor::fixMotifRepeatedPitches(motif, vocal, harmony, 5, &aux);

  EXPECT_EQ(test::longestSamePitchRun(motif).length, 8)
      << "All chord-tone replacements form a close second with Aux and must be rejected";
}

TEST(PostProcessorTest, SectionVelocityHumanizationUsesSingleCappedPass) {
  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 1;

  MidiTrack capped_track;
  capped_track.addNote(NoteEventBuilder::create(TICK_EIGHTH, TICK_EIGHTH, 60, 100));
  std::vector<MidiTrack*> tracks = {&capped_track};
  std::mt19937 capped_rng(42);
  PostProcessor::applySectionAwareVelocityHumanization(tracks, {chorus}, 1.0f, capped_rng);

  EXPECT_GE(capped_track.notes()[0].velocity, 94);
  EXPECT_LE(capped_track.notes()[0].velocity, 106)
      << "Chorus variation must remain within its single ±6% pass";

  MidiTrack disabled_track;
  disabled_track.addNote(NoteEventBuilder::create(TICK_EIGHTH, TICK_EIGHTH, 60, 100));
  std::vector<MidiTrack*> disabled_tracks = {&disabled_track};
  std::mt19937 disabled_rng(42);
  PostProcessor::applySectionAwareVelocityHumanization(disabled_tracks, {chorus}, 0.0f,
                                                       disabled_rng);

  EXPECT_EQ(disabled_track.notes()[0].velocity, 100);
}

}  // namespace
}  // namespace midisketch
