/**
 * @file tempo_map_test.cpp
 * @brief Tests for the generated tempo and tempo-aware time conversion.
 */

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

#include "core/basic_types.h"
#include "core/generator.h"
#include "core/harmony_coordinator.h"
#include "core/harmony_timeline_planner.h"
#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/song.h"
#include "core/timing_constants.h"
#include "midi/midi_reader.h"
#include "midisketch.h"

using namespace midisketch;

// ============================================================================
// ticksToSecondsWithTempoMap Tests
// ============================================================================

TEST(TicksToSecondsWithTempoMapTest, EmptyMapMatchesBasic) {
  std::vector<TempoEvent> empty;
  double result = ticksToSecondsWithTempoMap(TICKS_PER_BAR, 120.0, empty);
  double expected = ticksToSeconds(TICKS_PER_BAR, 120.0);
  EXPECT_DOUBLE_EQ(result, expected);
}

TEST(TicksToSecondsWithTempoMapTest, SingleTempoChange) {
  // 120 BPM for first 2 bars, then 60 BPM
  std::vector<TempoEvent> map = {{2 * TICKS_PER_BAR, 60}};

  // At the change point: should be same as 120 BPM for 2 bars
  double at_change = ticksToSecondsWithTempoMap(2 * TICKS_PER_BAR, 120.0, map);
  double expected_at_change = ticksToSeconds(2 * TICKS_PER_BAR, 120.0);
  EXPECT_DOUBLE_EQ(at_change, expected_at_change);

  // 1 bar after change at 60 BPM: 2 bars at 120 + 1 bar at 60
  double after_change = ticksToSecondsWithTempoMap(3 * TICKS_PER_BAR, 120.0, map);
  double expected_after = expected_at_change + ticksToSeconds(TICKS_PER_BAR, 60.0);
  EXPECT_NEAR(after_change, expected_after, 0.001);
}

TEST(TicksToSecondsWithTempoMapTest, MultipleTempoChanges) {
  // 120 -> 100 -> 80 BPM
  std::vector<TempoEvent> map = {
      {TICKS_PER_BAR, 100},
      {2 * TICKS_PER_BAR, 80},
  };

  // Before first change
  double before = ticksToSecondsWithTempoMap(TICKS_PER_BAR / 2, 120.0, map);
  EXPECT_NEAR(before, ticksToSeconds(TICKS_PER_BAR / 2, 120.0), 0.001);

  // After both changes: 1 bar at 120 + 1 bar at 100 + 1 bar at 80
  double total = ticksToSecondsWithTempoMap(3 * TICKS_PER_BAR, 120.0, map);
  double expected = ticksToSeconds(TICKS_PER_BAR, 120.0) + ticksToSeconds(TICKS_PER_BAR, 100.0) +
                    ticksToSeconds(TICKS_PER_BAR, 80.0);
  EXPECT_NEAR(total, expected, 0.001);
}

TEST(TicksToSecondsWithTempoMapTest, QueryBeforeAnyChange) {
  std::vector<TempoEvent> map = {{4 * TICKS_PER_BAR, 60}};
  double result = ticksToSecondsWithTempoMap(TICKS_PER_BAR, 120.0, map);
  EXPECT_DOUBLE_EQ(result, ticksToSeconds(TICKS_PER_BAR, 120.0));
}

// ============================================================================
// Tempo in the generated output
// ============================================================================

// Generation writes one tempo for the whole song: a slowdown is expression,
// left to whoever plays the notes. The SMF carries a single tempo event and the
// events JSON keeps its tempo_map field, empty.
TEST(GeneratedTempoTest, EveryBlueprintWritesOneTempoForTheWholeSong) {
  for (uint8_t blueprint = 0; blueprint < getProductionBlueprintCount(); ++blueprint) {
    for (uint32_t seed : {1u, 2u, 20240903u}) {
      MidiSketch sketch;
      sketch.setMidiFormat(MidiFormat::SMF1);
      SongConfig config = createDefaultSongConfig(0);
      config.seed = seed;
      config.blueprint_id = blueprint;
      sketch.generateFromConfig(config);
      const std::string where = "bp" + std::to_string(blueprint) + " seed " + std::to_string(seed);

      MidiReader reader;
      ASSERT_TRUE(reader.read(sketch.getMidi())) << where << ": " << reader.getError();
      EXPECT_EQ(reader.getParsedMidi().tempo_map.size(), 1u) << where;

      const std::string json = sketch.getEventsJson();
      const size_t field = json.find("\"tempo_map\"");
      ASSERT_NE(field, std::string::npos) << where;
      const size_t open = json.find('[', field);
      ASSERT_NE(open, std::string::npos) << where;
      const size_t next = json.find_first_not_of(" \n\t", open + 1);
      ASSERT_NE(next, std::string::npos) << where;
      EXPECT_EQ(json[next], ']') << where << ": tempo_map is not empty";
    }
  }
}

namespace {

bool anyNoteSoundsIn(const Song& song, Tick start, Tick end) {
  for (const auto& track : song.tracks()) {
    for (const auto& note : track.notes()) {
      if (note.start_tick < end && note.start_tick + note.duration > start) return true;
    }
  }
  return false;
}

}  // namespace

TEST(SongEndingTest, EveryBlueprintEndsOnASoundingTonic) {
  for (uint8_t blueprint = 0; blueprint < getProductionBlueprintCount(); ++blueprint) {
    for (uint32_t seed : {1u, 2u}) {
      SongConfig config;
      config.seed = seed;
      config.blueprint_id = blueprint;
      Generator gen;
      gen.generateFromConfig(config);
      const auto& song = gen.getSong();
      const auto& sections = song.arrangement().sections();
      ASSERT_FALSE(sections.empty()) << "bp" << int(blueprint) << " seed " << seed;

      // The plan every track is voiced against, before any later pass edits the timeline.
      const auto& params = gen.getParams();
      const auto& progression = getChordProgression(params.chord_id);
      HarmonyCoordinator planned;
      planned.initialize(song.arrangement(), progression, params.mood);
      registerPlannedHarmonyTimeline(song.arrangement(), params, progression, planned);

      const Section& last = sections.back();
      const Tick final_start = last.endTick() - TICKS_PER_BAR;
      EXPECT_EQ(planned.getChordDegreeAt(final_start), 0)
          << "bp" << int(blueprint) << " seed " << seed << ": final bar is not I";
      EXPECT_EQ(planned.getChordDegreeAt(last.endTick() - 1), 0)
          << "bp" << int(blueprint) << " seed " << seed << ": final bar leaves I";
      if (last.bars >= 2) {
        const int8_t approach = planned.getChordDegreeAt(final_start - TICK_HALF);
        EXPECT_TRUE(approach == 3 || approach == 4)
            << "bp" << int(blueprint) << " seed " << seed << ": final I approached from degree "
            << int(approach);
      }

      for (uint8_t bar = 0; bar < last.bars; ++bar) {
        const Tick bar_start = last.start_tick + bar * TICKS_PER_BAR;
        EXPECT_TRUE(anyNoteSoundsIn(song, bar_start, bar_start + TICKS_PER_BAR))
            << "bp" << int(blueprint) << " seed " << seed << ": bar " << int(bar) << " of the "
            << last.name << " is silent";
      }
    }
  }
}
