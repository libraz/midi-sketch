/**
 * @file cc_event_test.cpp
 * @brief Tests for MIDI CC event infrastructure and the static track pan.
 */

#include <gtest/gtest.h>

#include <algorithm>

#include "core/generator.h"
#include "core/midi_track.h"
#include "core/structure.h"
#include "core/types.h"
#include "midi/midi_writer.h"

namespace midisketch {
namespace {

// ============================================================================
// CCEvent struct tests
// ============================================================================

TEST(CCEventTest, DefaultConstruction) {
  CCEvent event{};
  EXPECT_EQ(event.tick, 0u);
  EXPECT_EQ(event.cc, 0);
  EXPECT_EQ(event.value, 0);
}

TEST(CCEventTest, AggregateInitialization) {
  CCEvent event{480, MidiCC::kPan, 100};
  EXPECT_EQ(event.tick, 480u);
  EXPECT_EQ(event.cc, MidiCC::kPan);
  EXPECT_EQ(event.value, 100);
}

TEST(CCEventTest, MidiCCConstants) { EXPECT_EQ(MidiCC::kPan, 10); }

// ============================================================================
// MidiTrack CC support tests
// ============================================================================

TEST(MidiTrackCCTest, AddCCEvent) {
  MidiTrack track;
  track.addCC(0, MidiCC::kPan, 100);

  EXPECT_FALSE(track.empty());
  EXPECT_EQ(track.ccEvents().size(), 1u);
  EXPECT_EQ(track.ccEvents()[0].tick, 0u);
  EXPECT_EQ(track.ccEvents()[0].cc, MidiCC::kPan);
  EXPECT_EQ(track.ccEvents()[0].value, 100);
}

TEST(MidiTrackCCTest, MultipleCCEvents) {
  MidiTrack track;
  track.addCC(0, MidiCC::kPan, 64);
  track.addCC(480, MidiCC::kPan, 100);
  track.addCC(960, MidiCC::kPan, 80);

  EXPECT_EQ(track.ccEvents().size(), 3u);
  EXPECT_EQ(track.ccEvents()[0].value, 64);
  EXPECT_EQ(track.ccEvents()[1].value, 100);
  EXPECT_EQ(track.ccEvents()[2].value, 80);
}

TEST(MidiTrackCCTest, EmptyWithOnlyCC) {
  MidiTrack track;
  EXPECT_TRUE(track.empty());

  track.addCC(0, MidiCC::kPan, 100);
  EXPECT_FALSE(track.empty());
}

TEST(MidiTrackCCTest, ClearRemovesCCEvents) {
  MidiTrack track;
  track.addNote(NoteEventBuilder::create(0, 480, 60, 100));
  track.addCC(0, MidiCC::kPan, 100);

  track.clear();

  EXPECT_TRUE(track.empty());
  EXPECT_EQ(track.ccEvents().size(), 0u);
  EXPECT_EQ(track.noteCount(), 0u);
}

TEST(MidiTrackCCTest, LastTickIncludesCCEvents) {
  MidiTrack track;
  track.addNote(NoteEventBuilder::create(0, 480, 60, 100));
  track.addCC(1920, MidiCC::kPan, 64);

  // CC event at tick 1920 is after note end (480)
  EXPECT_EQ(track.lastTick(), 1920u);
}

TEST(MidiTrackCCTest, SliceIncludesCCEvents) {
  MidiTrack track;
  track.addNote(NoteEventBuilder::create(0, 480, 60, 100));
  track.addNote(NoteEventBuilder::create(960, 480, 64, 100));
  track.addCC(0, MidiCC::kPan, 64);
  track.addCC(480, MidiCC::kPan, 100);
  track.addCC(960, MidiCC::kPan, 80);
  track.addCC(1440, MidiCC::kPan, 64);

  auto sliced = track.slice(480, 1440);

  // Notes: only [960, 1440) fits entirely within [480, 1440)
  EXPECT_EQ(sliced.noteCount(), 1u);
  // CC events: tick 480 and 960 are in range [480, 1440)
  EXPECT_EQ(sliced.ccEvents().size(), 2u);
  // Ticks should be adjusted relative to fromTick
  EXPECT_EQ(sliced.ccEvents()[0].tick, 0u);    // 480 - 480
  EXPECT_EQ(sliced.ccEvents()[1].tick, 480u);  // 960 - 480
}

TEST(MidiTrackCCTest, AppendIncludesCCEvents) {
  MidiTrack track1;
  track1.addCC(0, MidiCC::kPan, 64);

  MidiTrack track2;
  track2.addCC(0, MidiCC::kPan, 100);
  track2.addCC(480, MidiCC::kPan, 80);

  track1.append(track2, 1920);

  EXPECT_EQ(track1.ccEvents().size(), 3u);
  EXPECT_EQ(track1.ccEvents()[0].tick, 0u);
  EXPECT_EQ(track1.ccEvents()[1].tick, 1920u);
  EXPECT_EQ(track1.ccEvents()[2].tick, 2400u);
}

TEST(MidiTrackCCTest, MutableCCEventsAccess) {
  MidiTrack track;
  track.addCC(960, MidiCC::kPan, 100);
  track.addCC(0, MidiCC::kPan, 64);

  // Sort CC events using mutable accessor
  auto& cc_events = track.ccEvents();
  std::sort(cc_events.begin(), cc_events.end(),
            [](const CCEvent& evt_a, const CCEvent& evt_b) { return evt_a.tick < evt_b.tick; });

  EXPECT_EQ(track.ccEvents()[0].tick, 0u);
  EXPECT_EQ(track.ccEvents()[1].tick, 960u);
}

// ============================================================================
// MIDI Writer CC output tests
// ============================================================================

// Helper: Find CC event bytes in MIDI data for a given channel and CC number
bool findCCEvent(const std::vector<uint8_t>& data, uint8_t channel, uint8_t cc_number,
                 uint8_t* out_value = nullptr) {
  uint8_t status_byte = 0xB0 | channel;
  for (size_t idx = 0; idx + 2 < data.size(); ++idx) {
    if (data[idx] == status_byte && data[idx + 1] == cc_number) {
      if (out_value) {
        *out_value = data[idx + 2];
      }
      return true;
    }
  }
  return false;
}

// Count CC events in MIDI data for a given channel and CC number
size_t countCCEvents(const std::vector<uint8_t>& data, uint8_t channel, uint8_t cc_number) {
  uint8_t status_byte = 0xB0 | channel;
  size_t count = 0;
  for (size_t idx = 0; idx + 2 < data.size(); ++idx) {
    if (data[idx] == status_byte && data[idx + 1] == cc_number) {
      ++count;
    }
  }
  return count;
}

TEST(MidiWriterCCTest, CCEventWrittenInSMF1) {
  MidiWriter writer;
  Song song;
  song.setBpm(120);

  // Add a note and a CC event to vocal track
  song.vocal().addNote(NoteEventBuilder::create(0, 480, 60, 100));
  song.vocal().addCC(0, MidiCC::kPan, 100);

  writer.build(song, Key::C, Mood::StraightPop, "", MidiFormat::SMF1);
  auto data = writer.toBytes();

  // Should contain CC event on channel 0 (vocal)
  uint8_t cc_value = 0;
  EXPECT_TRUE(findCCEvent(data, 0, MidiCC::kPan, &cc_value));
  EXPECT_EQ(cc_value, 100);
}

TEST(MidiWriterCCTest, MultipleCCEventsWritten) {
  MidiWriter writer;
  Song song;
  song.setBpm(120);

  song.vocal().addNote(NoteEventBuilder::create(0, 1920, 60, 100));
  song.vocal().addCC(0, MidiCC::kPan, 64);
  song.vocal().addCC(480, MidiCC::kPan, 80);
  song.vocal().addCC(960, MidiCC::kPan, 100);
  song.vocal().addCC(1440, MidiCC::kPan, 80);

  writer.build(song, Key::C, Mood::StraightPop, "", MidiFormat::SMF1);
  auto data = writer.toBytes();

  // Should have 4 CC events on channel 0
  size_t cc_count = countCCEvents(data, 0, MidiCC::kPan);
  EXPECT_EQ(cc_count, 4u);
}

TEST(MidiWriterCCTest, CCEventsOnDifferentChannels) {
  MidiWriter writer;
  Song song;
  song.setBpm(120);

  song.vocal().addNote(NoteEventBuilder::create(0, 480, 60, 100));
  song.vocal().addCC(0, MidiCC::kPan, 100);

  song.bass().addNote(NoteEventBuilder::create(0, 480, 48, 90));
  song.bass().addCC(0, MidiCC::kPan, 80);

  writer.build(song, Key::C, Mood::StraightPop, "", MidiFormat::SMF1);
  auto data = writer.toBytes();

  // CC on channel 0 (vocal)
  uint8_t vocal_cc = 0;
  EXPECT_TRUE(findCCEvent(data, 0, MidiCC::kPan, &vocal_cc));
  EXPECT_EQ(vocal_cc, 100);

  // CC on channel 2 (bass)
  uint8_t bass_cc = 0;
  EXPECT_TRUE(findCCEvent(data, 2, MidiCC::kPan, &bass_cc));
  EXPECT_EQ(bass_cc, 80);
}

TEST(MidiWriterCCTest, NoCCEventsProducesCleanOutput) {
  MidiWriter writer;
  Song song;
  song.setBpm(120);

  song.vocal().addNote(NoteEventBuilder::create(0, 480, 60, 100));

  writer.build(song, Key::C, Mood::StraightPop, "", MidiFormat::SMF1);
  auto data = writer.toBytes();

  // No CC events should be present
  EXPECT_FALSE(findCCEvent(data, 0, MidiCC::kPan));
}

// ============================================================================
// Track Panning (CC#10) tests
// ============================================================================

TEST(TrackPanningTest, PanValuesSetAtTickZero) {
  Generator generator;
  GeneratorParams params;
  params.seed = 42;
  params.mood = Mood::StraightPop;
  params.chord_id = 0;
  params.structure = StructurePattern::StandardPop;
  params.composition_style = CompositionStyle::MelodyLead;
  params.bpm = 120;

  generator.generate(params);
  const Song& song = generator.getSong();

  // Helper to find pan CC at tick 0
  auto find_pan_at_zero = [](const MidiTrack& track) -> int {
    for (const auto& cc_evt : track.ccEvents()) {
      if (cc_evt.cc == MidiCC::kPan && cc_evt.tick == 0) {
        return static_cast<int>(cc_evt.value);
      }
    }
    return -1;  // Not found
  };

  // Core tracks always have notes
  EXPECT_EQ(find_pan_at_zero(song.vocal()), 64) << "Vocal should be center";
  EXPECT_EQ(find_pan_at_zero(song.bass()), 64) << "Bass should be center";
  EXPECT_EQ(find_pan_at_zero(song.chord()), 52) << "Chord should be slight left";
  EXPECT_EQ(find_pan_at_zero(song.aux()), 84) << "Aux should be right";

  // Arpeggio/Motif may be empty depending on seed/blueprint; pan only applied if notes exist
  if (!song.arpeggio().notes().empty()) {
    EXPECT_EQ(find_pan_at_zero(song.arpeggio()), 76) << "Arpeggio should be slight right";
  }
  if (!song.motif().notes().empty()) {
    EXPECT_EQ(find_pan_at_zero(song.motif()), 44) << "Motif should be left";
  }
}

TEST(TrackPanningTest, PanValuesInValidRange) {
  Generator generator;
  GeneratorParams params;
  params.seed = 99;
  params.mood = Mood::StraightPop;
  params.chord_id = 0;
  params.structure = StructurePattern::StandardPop;
  params.composition_style = CompositionStyle::MelodyLead;
  params.bpm = 120;

  generator.generate(params);
  const Song& song = generator.getSong();

  // All pan CC values must be 0-127
  auto check_pan_range = [](const MidiTrack& track, const char* track_name) {
    for (const auto& cc_evt : track.ccEvents()) {
      if (cc_evt.cc == MidiCC::kPan) {
        EXPECT_LE(cc_evt.value, 127)
            << track_name << " pan value out of range at tick " << cc_evt.tick;
      }
    }
  };

  check_pan_range(song.vocal(), "Vocal");
  check_pan_range(song.bass(), "Bass");
  check_pan_range(song.chord(), "Chord");
  check_pan_range(song.motif(), "Motif");
  check_pan_range(song.arpeggio(), "Arpeggio");
  check_pan_range(song.aux(), "Aux");
}

TEST(TrackPanningTest, DrumsDoNotHavePanning) {
  Generator generator;
  GeneratorParams params;
  params.seed = 42;
  params.mood = Mood::StraightPop;
  params.chord_id = 0;
  params.structure = StructurePattern::StandardPop;
  params.composition_style = CompositionStyle::MelodyLead;
  params.bpm = 120;

  generator.generate(params);
  const Song& song = generator.getSong();

  // Drums should not have pan CC events from applyTrackPanning
  bool drums_has_pan = false;
  for (const auto& cc_evt : song.drums().ccEvents()) {
    if (cc_evt.cc == MidiCC::kPan) {
      drums_has_pan = true;
      break;
    }
  }
  EXPECT_FALSE(drums_has_pan) << "Drums should not receive panning CC from PostProcessor";
}

// ============================================================================
// Generation writes no time-varying controller
// ============================================================================

// Program change and the static per-track pan are the only controls a generated
// song carries: no expression, modulation, brightness, volume or pedal curve.
TEST(GeneratedControllersTest, OnlyStaticPanIsWritten) {
  for (Mood mood : {Mood::StraightPop, Mood::Ballad, Mood::Sentimental}) {
    Generator generator;
    GeneratorParams params;
    params.seed = 42;
    params.mood = mood;
    params.chord_id = 0;
    params.structure = StructurePattern::StandardPop;
    params.composition_style = CompositionStyle::MelodyLead;
    generator.generate(params);
    const Song& song = generator.getSong();

    size_t pans = 0;
    for (const MidiTrack* track :
         {&song.vocal(), &song.bass(), &song.chord(), &song.motif(), &song.arpeggio(), &song.aux(),
          &song.guitar(), &song.drums(), &song.se()}) {
      for (const auto& cc_evt : track->ccEvents()) {
        EXPECT_EQ(cc_evt.cc, MidiCC::kPan) << "mood " << static_cast<int>(mood);
        EXPECT_EQ(cc_evt.tick, 0u) << "mood " << static_cast<int>(mood);
        ++pans;
      }
    }
    EXPECT_GT(pans, 0u) << "the pan is still written";
  }
}

}  // namespace
}  // namespace midisketch
