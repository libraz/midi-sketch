/**
 * @file groove_grid.cpp
 * @brief Implementation of the shared drum beat grid.
 */

#include "track/drums/groove_grid.h"

#include "core/timing_constants.h"
#include "track/drums.h"
#include "track/drums/beat_processors.h"

namespace midisketch {
namespace drums {

Tick GrooveGrid::resolve(Tick nominal_tick) const {
  if (nominal_tick % TICK_SIXTEENTH != 0) return nominal_tick;
  return quantizeDrumSwing(nominal_tick, groove, swing_amount);
}

GrooveGrid makeGrooveGrid(const Section& section, uint8_t bar, DrumGrooveFeel groove) {
  GrooveGrid grid;
  grid.groove = groove;
  grid.swing_amount = calculateSwingAmount(section.type, bar, section.bars, section.swing_amount);
  grid.bar_start = section.start_tick + bar * TICKS_PER_BAR;
  return grid;
}

Tick rhythmSectionTick(const std::vector<Section>& sections, const GeneratorParams& params,
                       Tick written) {
  for (const auto& section : sections) {
    if (written < section.start_tick || written >= section.endTick()) continue;
    const uint8_t bar = static_cast<uint8_t>((written - section.start_tick) / TICKS_PER_BAR);
    return makeGrooveGrid(
               section, bar,
               resolveSectionDrumGroove(params.mood, params.paradigm, section.swing_amount))
        .resolve(written);
  }
  return written;
}

}  // namespace drums
}  // namespace midisketch
