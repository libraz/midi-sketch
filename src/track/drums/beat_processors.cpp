/**
 * @file beat_processors.cpp
 * @brief Implementation of per-beat drum generation processors.
 */

#include "track/drums/beat_processors.h"

#include <algorithm>

#include "core/rng_util.h"
#include "core/swing_quantize.h"
#include "core/timing_constants.h"
#include "track/drums.h"
#include "track/drums/drum_constants.h"
#include "track/drums/ghost_notes.h"

namespace midisketch {
namespace drums {

float getEffectiveDrumSwing(DrumGrooveFeel groove, float swing_amount) {
  if (groove == DrumGrooveFeel::Straight) {
    return 0.0f;
  }
  if (groove == DrumGrooveFeel::Shuffle) {
    return std::min(1.0f, swing_amount * 1.5f);
  }
  return swing_amount;
}

DrumGrooveFeel resolveSectionDrumGroove(Mood mood, GenerationParadigm paradigm,
                                        float section_swing) {
  DrumGrooveFeel groove = getMoodDrumGrooveFeel(mood);
  if (paradigm == GenerationParadigm::RhythmSync && groove == DrumGrooveFeel::Straight &&
      section_swing > 0.0f) {
    return DrumGrooveFeel::Swing;
  }
  return groove;
}

Tick quantizeDrumSwing(Tick tick, DrumGrooveFeel groove, float swing_amount) {
  float actual_swing = getEffectiveDrumSwing(groove, swing_amount);
  if (actual_swing <= 0.0f) {
    return tick;
  }
  return quantizeToSwingGrid(tick, actual_swing, SwingGridResolution::Sixteenth);
}

namespace {

// Local wrapper for timekeeping instrument
uint8_t getTimekeepingInstrumentLocal(SectionType section, DrumRole role, bool use_ride,
                                      uint8_t beat, bool bridge_crossstick_timekeeping) {
  if (bridge_crossstick_timekeeping && use_ride && shouldUseBridgeCrossStick(section, beat)) {
    return SIDESTICK;
  }
  return getDrumRoleHiHatInstrument(role, use_ride);
}

}  // namespace

void generateKickForBeat(MidiTrack& track, const BeatContext& beat_ctx,
                         const KickBeatParams& params) {
  bool play_kick_on = false;
  bool play_kick_and = false;

  switch (beat_ctx.beat) {
    case 0:
      play_kick_on = params.kick.beat1;
      play_kick_and = params.kick.beat1_and;
      break;
    case 1:
      play_kick_on = params.kick.beat2;
      play_kick_and = params.kick.beat2_and;
      break;
    case 2:
      play_kick_on = params.kick.beat3;
      play_kick_and = params.kick.beat3_and;
      break;
    case 3:
      play_kick_on = params.kick.beat4;
      play_kick_and = params.kick.beat4_and;
      break;
  }

  if (params.kick_prob < 1.0f) {
    if (play_kick_on && !rng_util::rollProbability(beat_ctx.rng, params.kick_prob)) {
      play_kick_on = false;
    }
    if (play_kick_and && !rng_util::rollProbability(beat_ctx.rng, params.kick_prob)) {
      play_kick_and = false;
    }
  }

  if (play_kick_on) {
    addKickWithHumanize(track, beat_ctx.grid.resolve(beat_ctx.beat_tick), EIGHTH, beat_ctx.rng,
                        KICK_HUMANIZE_AMOUNT, params.humanize_timing);
  }
  if (play_kick_and) {
    addKickWithHumanize(track, beat_ctx.grid.resolve(beat_ctx.beat_tick + EIGHTH), EIGHTH,
                        beat_ctx.rng, KICK_HUMANIZE_AMOUNT, params.humanize_timing);
  }
}

void generateSnareForBeat(MidiTrack& track, const BeatContext& beat_ctx,
                          const SnareBeatParams& params) {
  uint8_t step = static_cast<uint8_t>(beat_ctx.beat * 4);
  bool snare_on_this_beat;
  if (params.use_groove_snare) {
    snare_on_this_beat = ((params.groove_snare_pattern >> step) & 1) != 0;
  } else if (params.style == DrumStyle::Trap) {
    // Trap carries a half-time backbeat: a single snare on beat 3 rather than
    // the ordinary 2 and 4.
    snare_on_this_beat = (beat_ctx.beat == 2);
  } else {
    snare_on_this_beat = (beat_ctx.beat == 1 || beat_ctx.beat == 3);
  }

  if (snare_on_this_beat && !params.is_intro_first) {
    if (params.bridge_crossstick_timekeeping) {
      return;
    }
    const Tick snare_tick = beat_ctx.grid.resolve(beat_ctx.beat_tick);
    bool promote_sparse_chorus = params.style == DrumStyle::Sparse &&
                                 beat_ctx.section_type == SectionType::Chorus &&
                                 params.role == DrumRole::Full;
    if (promote_sparse_chorus) {
      addDrumNote(track, snare_tick, EIGHTH, SD);
    } else if (params.style == DrumStyle::Sparse || params.role == DrumRole::Ambient) {
      if (params.role != DrumRole::FXOnly && params.role != DrumRole::Minimal) {
        addDrumNote(track, snare_tick, EIGHTH, SIDESTICK);
      }
    } else if (params.snare_prob >= 1.0f) {
      addDrumNote(track, snare_tick, EIGHTH, SD);
    }
  }
}

void generateGhostNotesForBeat(MidiTrack& track, const BeatContext& beat_ctx,
                               const GhostBeatParams& params) {
  auto ghost_positions = selectGhostPositions(beat_ctx.mood, beat_ctx.rng);
  float ghost_prob =
      getGhostDensity(beat_ctx.mood, beat_ctx.section_type, params.backing_density, beat_ctx.bpm);

  if (params.use_euclidean) {
    ghost_prob *= params.groove_ghost_density;
  }
  ghost_prob *= params.density_scale;

  for (auto pos : ghost_positions) {
    int sixteenth_in_beat = (pos == GhostPosition::E) ? 1 : 3;
    float pos_prob = getGhostProbabilityAtPosition(beat_ctx.beat, sixteenth_in_beat, beat_ctx.mood);

    if (rng_util::rollProbability(beat_ctx.rng, ghost_prob * pos_prob)) {
      // Draw kept so the random stream is unchanged; a later step removes it.
      (void)rng_util::rollFloat(beat_ctx.rng, 0.85f, 1.15f);

      Tick ghost_offset = (pos == GhostPosition::E) ? SIXTEENTH : (SIXTEENTH * 3);

      addDrumNote(track, beat_ctx.grid.resolve(beat_ctx.beat_tick + ghost_offset), SIXTEENTH, SD);
    }
  }
}

void generateHiHatForBeat(MidiTrack& track, const BeatContext& beat_ctx,
                          const DrumSectionContext& ctx, const HiHatBeatParams& params) {
  (void)beat_ctx.section_bars;
  if (!shouldPlayHiHat(params.role)) {
    if (ctx.use_foot_hh && (beat_ctx.beat == 0 || beat_ctx.beat == 2)) {
      drawFootHiHatVelocity(beat_ctx.rng);
      addDrumNote(track, beat_ctx.grid.resolve(beat_ctx.beat_tick), EIGHTH, FHH);
    }
    return;
  }

  uint8_t hh_instrument =
      getTimekeepingInstrumentLocal(beat_ctx.section_type, params.role, ctx.use_ride, beat_ctx.beat,
                                    params.bridge_crossstick_timekeeping);
  bool is_dynamic_open_hh_beat = params.bar_has_open_hh && (beat_ctx.beat == params.open_hh_beat);

  switch (ctx.hh_level) {
    case HiHatLevel::Quarter: {
      bool is_intro_rest = (beat_ctx.section_type == SectionType::Intro && beat_ctx.beat != 0);
      const Tick hh_tick = beat_ctx.grid.resolve(beat_ctx.beat_tick);
      if (!is_intro_rest) {
        if (is_dynamic_open_hh_beat) {
          addDrumNote(track, hh_tick, EIGHTH, OHH);
        } else {
          addDrumNote(track, hh_tick, EIGHTH, hh_instrument);
        }
      } else if (ctx.use_foot_hh) {
        drawFootHiHatVelocity(beat_ctx.rng);
        addDrumNote(track, hh_tick, EIGHTH, FHH);
      }
      break;
    }

    case HiHatLevel::Eighth:
      for (int eighth = 0; eighth < 2; ++eighth) {
        Tick hh_tick = beat_ctx.grid.resolve(beat_ctx.beat_tick + eighth * EIGHTH);

        if (beat_ctx.section_type == SectionType::Intro && eighth == 1) {
          if (ctx.use_foot_hh && beat_ctx.beat % 2 == 0) {
            drawFootHiHatVelocity(beat_ctx.rng);
            addDrumNote(track, hh_tick, EIGHTH, FHH);
          }
          continue;
        }

        if (is_dynamic_open_hh_beat && eighth == 0) {
          addDrumNote(track, hh_tick, EIGHTH, OHH);
          continue;
        }

        bool use_open = false;
        if (params.peak_open_hh_24 && (beat_ctx.beat == 1 || beat_ctx.beat == 3) && eighth == 0) {
          use_open = true;
        } else if (ctx.motif_open_hh && eighth == 1) {
          float open_prob = std::clamp(45.0f / beat_ctx.bpm, 0.2f, 0.8f);
          use_open = (beat_ctx.beat == 1 || beat_ctx.beat == 3) &&
                     rng_util::rollProbability(beat_ctx.rng, open_prob);
        } else if (ctx.style == DrumStyle::FourOnFloor && eighth == 1) {
          float open_prob = std::clamp(45.0f / beat_ctx.bpm, 0.15f, 0.8f);
          use_open = (beat_ctx.beat == 1 || beat_ctx.beat == 3) &&
                     rng_util::rollProbability(beat_ctx.rng, open_prob);
        } else if (eighth == 0) {
          use_open = shouldAddOpenHHAccent(beat_ctx.section_type, beat_ctx.beat, beat_ctx.bar,
                                           beat_ctx.rng);
        }

        if (use_open) {
          uint8_t open_hh_note = getHiHatNote(HiHatType::Open);
          addDrumNote(track, hh_tick, EIGHTH, open_hh_note);
        } else {
          addDrumNote(track, hh_tick, EIGHTH / 2, hh_instrument);
        }
      }
      break;

    case HiHatLevel::Sixteenth:
      for (int sixteenth = 0; sixteenth < 4; ++sixteenth) {
        Tick hh_tick = beat_ctx.grid.resolve(beat_ctx.beat_tick + sixteenth * SIXTEENTH);

        drawHiHatVelocityJitter(beat_ctx.rng);

        if (is_dynamic_open_hh_beat && sixteenth == 0) {
          addDrumNote(track, hh_tick, SIXTEENTH, OHH);
          continue;
        }

        if (beat_ctx.beat == 3 && sixteenth == 3) {
          float open_prob = std::clamp(30.0f / beat_ctx.bpm, 0.1f, 0.4f);
          if (rng_util::rollProbability(beat_ctx.rng, open_prob)) {
            addDrumNote(track, hh_tick, SIXTEENTH, OHH);
            continue;
          }
        }

        addDrumNote(track, hh_tick, SIXTEENTH / 2, hh_instrument);
      }
      break;
  }
}

}  // namespace drums
}  // namespace midisketch
