/**
 * @file percussion_generator.cpp
 * @brief Implementation of auxiliary percussion generation.
 */

#include "track/drums/percussion_generator.h"

#include <algorithm>

#include "core/production_blueprint.h"
#include "core/rng_util.h"
#include "core/timing_constants.h"
#include "track/drums/beat_processors.h"
#include "track/drums/drum_constants.h"

namespace midisketch {
namespace drums {

namespace {

/// @brief Row index of a section type in the per-section percussion table.
int getSectionIndex(SectionType section) {
  switch (section) {
    case SectionType::Intro:
      return 0;
    case SectionType::A:
      return 1;
    case SectionType::B:
      return 2;
    case SectionType::Chorus:
      return 3;
    case SectionType::Bridge:
      return 4;
    case SectionType::Interlude:
      return 5;
    case SectionType::Outro:
      return 6;
    case SectionType::Chant:
      return 7;
    case SectionType::MixBreak:
      return 8;
    case SectionType::Drop:
      return 3;  // Drop uses Chorus-level
  }
  return 1;  // Default to A section level
}

}  // namespace

// Percussion activation table
// [mood_category][section_index]
//
// A peak section (Chorus, MixBreak) always keeps every layer the sections
// leading into it carry and adds to them, so percussion can only widen the
// energy arc, never invert it.
// clang-format off
struct PercActivation {
  bool tambourine;
  bool shaker;
  bool handclap;
};

static constexpr PercActivation PERC_TABLE[5][9] = {
  //            Intro              A                  B                  Chorus             Bridge             Inter              Outro              Chant              Mix
  /* Calm */  {{false,false,false},{false,false,false},{false,false,false},{false,false,false},{false,false,false},{false,false,false},{false,false,false},{false,false,false},{false,false,false}},
  /* Std  */  {{false,false,false},{false,false,false},{false,true, false},{true, true, true },{false,false,false},{false,false,false},{false,false,false},{false,false,false},{true, true, true }},
  /* Ener */  {{false,false,false},{false,true, false},{false,true, false},{true, true, true },{false,false,false},{false,false,false},{false,false,false},{false,false,false},{true, true, true }},
  /* Idol */  {{false,false,false},{false,true, false},{false,true, false},{true, true, true },{false,false,false},{false,false,false},{false,false,false},{false,false,false},{true, true, true }},
  /* Rock */  {{false,false,false},{false,false,false},{false,false,false},{false,false,true },{false,false,false},{false,false,false},{false,false,false},{false,false,false},{false,false,true }},
};
// clang-format on

PercMoodCategory getPercMoodCategory(Mood mood) {
  switch (mood) {
    case Mood::Ballad:
    case Mood::Sentimental:
    case Mood::Chill:
    case Mood::Lofi:
    case Mood::RnBNeoSoul:
      return PercMoodCategory::Calm;
    case Mood::EnergeticDance:
    case Mood::ElectroPop:
    case Mood::FutureBass:
    case Mood::Anthem:
    case Mood::AnimeHighEnergy:
    case Mood::LatinPop:
      return PercMoodCategory::Energetic;
    case Mood::IdolPop:
    case Mood::BrightUpbeat:
    case Mood::MidPop:
      return PercMoodCategory::Idol;
    case Mood::LightRock:
    case Mood::DarkPop:
    case Mood::Dramatic:
    case Mood::Trap:
      return PercMoodCategory::RockDark;
    default:
      return PercMoodCategory::Standard;
  }
}

PercussionConfig getPercussionConfig(Mood mood, SectionType section, PercussionPolicy policy) {
  // Policy::None → all off
  if (policy == PercussionPolicy::None) {
    return {false, false, false, false};
  }

  // Policy::Minimal → handclap only in Chorus/MixBreak/Drop
  if (policy == PercussionPolicy::Minimal) {
    bool is_peak_section = (section == SectionType::Chorus || section == SectionType::MixBreak ||
                            section == SectionType::Drop);
    return {false, false, is_peak_section, false};
  }

  // Standard / Full → table-driven
  int mood_idx = static_cast<int>(getPercMoodCategory(mood));
  int section_idx = getSectionIndex(section);
  const auto& act = PERC_TABLE[mood_idx][section_idx];

  bool shaker_16th = false;
  if (act.shaker) {
    // Full policy or LatinPop mood enables 16th note shaker
    if (policy == PercussionPolicy::Full || mood == Mood::LatinPop) {
      shaker_16th = true;
    }
  }

  return {act.tambourine, act.shaker, act.handclap, shaker_16th};
}

void generateAuxPercussionForBar(MidiTrack& track, Tick bar_start, const PercussionConfig& config,
                                 DrumRole drum_role, std::mt19937& rng, uint16_t bpm,
                                 const GrooveGrid& grid) {
  if (drum_role == DrumRole::Minimal || drum_role == DrumRole::FXOnly) {
    return;
  }

  // The draws below are kept so the random stream is unchanged; a later step removes them.

  // Tambourine: backbeat on beats 2 and 4
  if (config.tambourine) {
    for (int beat = 1; beat <= 3; beat += 2) {
      Tick beat_tick = grid.resolve(bar_start + beat * TICKS_PER_BEAT);
      (void)rng_util::rollFloat(rng, 0.90f, 1.10f);
      addDrumNote(track, beat_tick, EIGHTH, TAMBOURINE);
    }
  }

  // Shaker: density controlled by shaker_16th flag
  // High BPM (>=150) always falls back to 8th note grid regardless of policy
  if (config.shaker) {
    constexpr uint16_t kShakerBPMThreshold = 150;
    bool use_16th = config.shaker_16th && (bpm == 0 || bpm < kShakerBPMThreshold);

    if (use_16th) {
      // 16th note shaker pattern: 4 subdivisions per beat
      for (int beat = 0; beat < 4; ++beat) {
        for (int sub = 0; sub < 4; ++sub) {
          Tick sub_tick = grid.resolve(bar_start + beat * TICKS_PER_BEAT + sub * SIXTEENTH);
          (void)rng_util::rollFloat(rng, 0.90f, 1.10f);
          addDrumNote(track, sub_tick, SIXTEENTH, SHAKER);
        }
      }
    } else {
      // 8th note shaker pattern: 2 subdivisions per beat (default)
      for (int beat = 0; beat < 4; ++beat) {
        for (int sub = 0; sub < 2; ++sub) {
          Tick sub_tick = grid.resolve(bar_start + beat * TICKS_PER_BEAT + sub * TICK_EIGHTH);
          (void)rng_util::rollFloat(rng, 0.90f, 1.10f);
          addDrumNote(track, sub_tick, TICK_EIGHTH, SHAKER);
        }
      }
    }
  }

  // Hand Clap: backbeat on beats 2 and 4, layered with snare
  if (config.handclap) {
    for (int beat = 1; beat <= 3; beat += 2) {
      Tick beat_tick = grid.resolve(bar_start + beat * TICKS_PER_BEAT);
      (void)rng_util::rollFloat(rng, 0.90f, 1.10f);
      addDrumNote(track, beat_tick, EIGHTH, HANDCLAP);
    }
  }
}

}  // namespace drums
}  // namespace midisketch
