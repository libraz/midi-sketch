/**
 * @file rhythm_grid_invariant_test.cpp
 * @brief Where the rhythm section may place an onset in a finished song.
 *
 * The kit and the bass play what is written. An onset is accepted only on a named
 * grid: the straight sixteenth, a written triplet subdivision of the beat, the swung
 * position the bar's groove grid gives a sixteenth, and for the kit the thirty-second
 * a fill writes (the tom-shuffle pickup). Anything else is a performance offset the
 * generator no longer applies.
 */

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/generator.h"
#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/timing_constants.h"
#include "track/drums/groove_grid.h"

namespace midisketch {
namespace {

/// The smallest written triplet step (a sixteenth triplet); every coarser triplet is a multiple.
constexpr Tick kTripletStep = TICKS_PER_BEAT / 6;

bool onSixteenth(Tick tick) { return tick % TICK_SIXTEENTH == 0; }

bool onWrittenTriplet(Tick tick) { return tick % kTripletStep == 0; }

/// Drum fills write pickups on the thirty-second (FillType::TomShuffle).
bool onFillThirtySecond(Tick tick) { return tick % (TICK_SIXTEENTH / 2) == 0; }

/// The tick is the bar's swung placement of the sixteenth it follows. Accepted only while the
/// arrangement swings; the grid goes when swing does.
bool onSwungSixteenth(Tick tick, const std::vector<Section>& sections,
                      const GeneratorParams& params) {
  const Tick written = tick - tick % TICK_SIXTEENTH;
  return drums::rhythmSectionTick(sections, params, written) == tick;
}

void expectOnNamedGrid(const MidiTrack& track, bool is_kit, const Generator& gen,
                       const std::string& label) {
  const auto& sections = gen.getSong().arrangement().sections();
  int misplaced = 0;
  for (const auto& note : track.notes()) {
    const Tick tick = note.start_tick;
    if (onSixteenth(tick) || onWrittenTriplet(tick) || (is_kit && onFillThirtySecond(tick)) ||
        onSwungSixteenth(tick, sections, gen.getParams())) {
      continue;
    }
    if (++misplaced <= 3) {
      ADD_FAILURE() << label << ": onset " << tick << " (pitch " << int(note.note)
                    << ") is on no named grid (" << tick % TICK_SIXTEENTH << " past a sixteenth)";
    }
  }
  EXPECT_EQ(misplaced, 0) << label;
}

// drive_feel 100 asked for the strongest pocket the old micro-timing applied, and an unset
// drive is raised on the RhythmSync lead path, so both ends are generated. humanize stays off:
// its kick jitter is a separate control.
TEST(RhythmGridInvariantTest, KitAndBassOnsetsSitOnANamedGrid) {
  for (uint8_t blueprint = 0; blueprint < getProductionBlueprintCount(); ++blueprint) {
    for (uint32_t seed : {1u, 2u}) {
      for (bool drive_set : {false, true}) {
        SongConfig config = createDefaultSongConfig(0);
        config.blueprint_id = blueprint;
        config.seed = seed;
        if (drive_set) {
          config.drive_feel = 100;
          config.drive_feel_explicit = true;
        }
        Generator gen;
        gen.generateFromConfig(config);
        const std::string label = "blueprint " + std::to_string(blueprint) + " seed " +
                                  std::to_string(seed) + (drive_set ? " drive 100" : "");
        expectOnNamedGrid(gen.getSong().drums(), true, gen, label + " drums");
        expectOnNamedGrid(gen.getSong().bass(), false, gen, label + " bass");
      }
    }
  }
}

// The swung grooves come from the moods, so every mood is generated once.
TEST(RhythmGridInvariantTest, EveryMoodKeepsKitAndBassOnANamedGrid) {
  for (uint8_t mood = 0; mood < MOOD_COUNT; ++mood) {
    SongConfig config = createDefaultSongConfig(0);
    config.mood = mood;
    config.mood_explicit = true;
    config.seed = 1;
    Generator gen;
    gen.generateFromConfig(config);
    const std::string label = "mood " + std::to_string(mood);
    expectOnNamedGrid(gen.getSong().drums(), true, gen, label + " drums");
    expectOnNamedGrid(gen.getSong().bass(), false, gen, label + " bass");
  }
}

}  // namespace
}  // namespace midisketch
