/**
 * @file fill_generator.cpp
 * @brief Implementation of drum fill generation.
 */

#include "track/drums/fill_generator.h"

#include "core/rng_util.h"
#include "track/drums/drum_constants.h"

namespace midisketch {
namespace drums {

uint8_t getFillStartBeat(SectionEnergy energy) {
  switch (energy) {
    case SectionEnergy::Low:
      return 3;  // Beat 4 only (1 beat fill)
    case SectionEnergy::Medium:
      return 2;  // Beats 3-4 (2 beat fill)
    case SectionEnergy::High:
    case SectionEnergy::Peak:
      return 0;  // Full bar fill
  }
  return 2;  // Default: beat 3
}

size_t preChorusBreakSectionIndex(const std::vector<Section>& sections) {
  size_t entry = sections.size();
  for (size_t scan = sections.size(); scan-- > 0;) {
    if (sections[scan].type == SectionType::Chorus) {
      entry = scan;
      break;
    }
  }
  if (entry == sections.size()) return sections.size();

  // A closing chorus doubled onto itself is entered once. The hold belongs in
  // front of the whole run rather than between its halves.
  while (entry > 0 && sections[entry - 1].type == SectionType::Chorus) --entry;
  if (entry == 0) return sections.size();

  // When the approach cannot carry a hold, the song simply keeps its fills.
  const Section& lead_in = sections[entry - 1];
  // An instrumental bridge marked continuous carries the beat into the sung return.
  if (lead_in.type == SectionType::Bridge && lead_in.drop_style == ChorusDropStyle::Continuous) {
    return sections.size();
  }
  if (lead_in.bars < 2) return sections.size();
  if (!hasTrack(lead_in.track_mask, TrackMask::Drums)) return sections.size();
  if (!hasTrack(sections[entry].track_mask, TrackMask::Drums)) return sections.size();
  return entry - 1;
}

FillType selectFillType(SectionType from, SectionType to, DrumStyle style,
                        SectionEnergy next_energy, std::mt19937& rng) {
  // Sparse style: simple crash or breakdown fill
  if (style == DrumStyle::Sparse) {
    return rng_util::rollRange(rng, 0, 1) == 0 ? FillType::SimpleCrash : FillType::BreakdownFill;
  }

  // Energy-based bias for destination section
  if (next_energy == SectionEnergy::Low) {
    // Low energy destination: subtle fills only
    switch (rng_util::rollRange(rng, 0, 2)) {
      case 0:
        return FillType::SimpleCrash;
      case 1:
        return FillType::BreakdownFill;
      default:
        return FillType::HalfTimeFill;
    }
  }

  if (next_energy == SectionEnergy::Peak) {
    // Peak energy destination: dramatic fills for maximum impact
    switch (rng_util::rollRange(rng, 0, 3)) {
      case 0:
        return FillType::TomDescend;
      case 1:
        return FillType::SnareRoll;
      case 2:
        return FillType::LinearFill;
      default:
        return FillType::FlamsAndDrags;
    }
  }

  // For Medium and High energy: use existing section-type-based logic
  // Determine energy level of transition
  bool to_chorus = (to == SectionType::Chorus);
  bool from_intro = (from == SectionType::Intro);
  bool high_energy = (style == DrumStyle::Rock || style == DrumStyle::FourOnFloor);

  int choice = rng_util::rollRange(rng, 0, 7);

  // Into Chorus: prefer dramatic fills
  if (to_chorus) {
    if (high_energy) {
      switch (choice) {
        case 0:
        case 1:
          return FillType::TomDescend;
        case 2:
          return FillType::SnareRoll;
        case 3:
          return FillType::LinearFill;
        case 4:
          return FillType::BDSnareAlternate;
        case 5:
          return FillType::FlamsAndDrags;
        case 6:
          return FillType::TomShuffle;
        default:
          return FillType::GhostToAccent;
      }
    }
    switch (choice) {
      case 0:
      case 1:
        return FillType::SnareTomCombo;
      case 2:
        return FillType::TomDescend;
      case 3:
        return FillType::GhostToAccent;
      case 4:
        return FillType::HiHatChoke;
      case 5:
        return FillType::LinearFill;
      default:
        return FillType::SnareRoll;
    }
  }

  // From Intro: lighter fills
  if (from_intro) {
    switch (choice) {
      case 0:
      case 1:
        return FillType::SnareRoll;
      case 2:
        return FillType::SimpleCrash;
      case 3:
        return FillType::GhostToAccent;
      case 4:
        return FillType::BreakdownFill;
      default:
        return FillType::HalfTimeFill;
    }
  }

  // Default: random selection weighted by style
  if (high_energy) {
    switch (choice) {
      case 0:
        return FillType::TomDescend;
      case 1:
        return FillType::SnareRoll;
      case 2:
        return FillType::TomAscend;
      case 3:
        return FillType::SnareTomCombo;
      case 4:
        return FillType::LinearFill;
      case 5:
        return FillType::BDSnareAlternate;
      case 6:
        return FillType::FlamsAndDrags;
      default:
        return FillType::TomShuffle;
    }
  }

  switch (choice) {
    case 0:
    case 1:
      return FillType::SnareRoll;
    case 2:
      return FillType::SnareTomCombo;
    case 3:
      return FillType::GhostToAccent;
    case 4:
      return FillType::HiHatChoke;
    case 5:
      return FillType::HalfTimeFill;
    default:
      return FillType::BreakdownFill;
  }
}

bool generateFill(MidiTrack& track, const GrooveGrid& grid, Tick beat_tick, uint8_t beat,
                  FillType fill_type, bool allow_kick) {
  bool wrote = false;
  auto add = [&track, &grid, allow_kick, &wrote](Tick tick, Tick duration, uint8_t note) {
    // A section that silences the kick silences it here too; the rest of the
    // fill still speaks.
    if (note == BD && !allow_kick) {
      return;
    }
    wrote = true;
    const Tick at = grid.resolve(tick);
    // The fill owns the kick slot it lands on: it replaces the kick already
    // there (in practice a bar's downbeat or beat-3 anchor) instead of doubling it.
    if (note == BD) {
      for (auto& existing : track.notes()) {
        if (existing.note == BD && existing.start_tick == at) {
          existing.duration = duration;
          return;
        }
      }
    }
    addDrumNote(track, at, duration, note);
  };

  // Subtle fills write only in the last two beats; the groove plays through the
  // earlier ones, so a fill window opened early by a high-energy section does
  // not turn them into a burst.
  const bool subtle_fill = fill_type == FillType::SimpleCrash ||
                           fill_type == FillType::BreakdownFill ||
                           fill_type == FillType::HalfTimeFill;
  if (beat < 2 && subtle_fill) {
    return false;
  }

  if (beat == 0) {
    add(beat_tick, EIGHTH, BD);
    add(beat_tick + EIGHTH, EIGHTH, SD);
    return true;
  }

  if (beat == 1) {
    add(beat_tick, EIGHTH, SD);
    add(beat_tick + EIGHTH, EIGHTH, TOM_H);
    return true;
  }

  switch (fill_type) {
    case FillType::SnareRoll:
      if (beat == 2) {
        for (int i = 0; i < 4; ++i) {
          add(beat_tick + i * SIXTEENTH, SIXTEENTH, SD);
        }
      } else if (beat == 3) {
        for (int i = 0; i < 3; ++i) {
          add(beat_tick + i * SIXTEENTH, SIXTEENTH, SD);
        }
        add(beat_tick + 3 * SIXTEENTH, SIXTEENTH, SD);
      }
      break;

    case FillType::TomDescend:
      if (beat == 2) {
        add(beat_tick, EIGHTH, SD);
        add(beat_tick + EIGHTH, EIGHTH, TOM_H);
      } else if (beat == 3) {
        add(beat_tick, SIXTEENTH, TOM_H);
        add(beat_tick + SIXTEENTH, SIXTEENTH, TOM_M);
        add(beat_tick + EIGHTH, SIXTEENTH, TOM_M);
        add(beat_tick + EIGHTH + SIXTEENTH, SIXTEENTH, TOM_L);
      }
      break;

    case FillType::TomAscend:
      if (beat == 2) {
        add(beat_tick, EIGHTH, SD);
        add(beat_tick + EIGHTH, EIGHTH, TOM_L);
      } else if (beat == 3) {
        add(beat_tick, SIXTEENTH, TOM_L);
        add(beat_tick + SIXTEENTH, SIXTEENTH, TOM_M);
        add(beat_tick + EIGHTH, SIXTEENTH, TOM_M);
        add(beat_tick + EIGHTH + SIXTEENTH, SIXTEENTH, TOM_H);
      }
      break;

    case FillType::SnareTomCombo:
      if (beat == 2) {
        add(beat_tick, EIGHTH, SD);
        add(beat_tick + EIGHTH, SIXTEENTH, SD);
        add(beat_tick + EIGHTH + SIXTEENTH, SIXTEENTH, TOM_H);
      } else if (beat == 3) {
        add(beat_tick, SIXTEENTH, TOM_M);
        add(beat_tick + SIXTEENTH, SIXTEENTH, SD);
        add(beat_tick + EIGHTH, SIXTEENTH, TOM_L);
        add(beat_tick + EIGHTH + SIXTEENTH, SIXTEENTH, BD);
      }
      break;

    case FillType::SimpleCrash:
      if (beat == 3) {
        add(beat_tick + EIGHTH + SIXTEENTH, SIXTEENTH, BD);
        add(beat_tick + EIGHTH + SIXTEENTH, EIGHTH, CRASH);
      }
      break;

    case FillType::LinearFill:
      if (beat == 2) {
        add(beat_tick, SIXTEENTH, BD);
        add(beat_tick + SIXTEENTH, SIXTEENTH, SD);
        add(beat_tick + 2 * SIXTEENTH, SIXTEENTH, TOM_H);
        add(beat_tick + 3 * SIXTEENTH, SIXTEENTH, TOM_M);
      } else if (beat == 3) {
        add(beat_tick, SIXTEENTH, TOM_L);
        add(beat_tick + SIXTEENTH, SIXTEENTH, SD);
        add(beat_tick + 2 * SIXTEENTH, SIXTEENTH, BD);
        add(beat_tick + 3 * SIXTEENTH, SIXTEENTH, SD);
      }
      break;

    case FillType::GhostToAccent:
      if (beat == 2) {
        add(beat_tick, SIXTEENTH, SD);
        add(beat_tick + SIXTEENTH, SIXTEENTH, SD);
        add(beat_tick + 2 * SIXTEENTH, SIXTEENTH, SD);
        add(beat_tick + 3 * SIXTEENTH, SIXTEENTH, SD);
      } else if (beat == 3) {
        add(beat_tick, EIGHTH, SD);
        add(beat_tick + EIGHTH, EIGHTH, SD);
      }
      break;

    case FillType::BDSnareAlternate:
      if (beat == 2) {
        add(beat_tick, SIXTEENTH, BD);
        add(beat_tick + SIXTEENTH, SIXTEENTH, SD);
        add(beat_tick + 2 * SIXTEENTH, SIXTEENTH, BD);
        add(beat_tick + 3 * SIXTEENTH, SIXTEENTH, SD);
      } else if (beat == 3) {
        add(beat_tick, SIXTEENTH, BD);
        add(beat_tick + SIXTEENTH, SIXTEENTH, SD);
        add(beat_tick + 2 * SIXTEENTH, SIXTEENTH, BD);
        add(beat_tick + 3 * SIXTEENTH, SIXTEENTH, SD);
      }
      break;

    case FillType::HiHatChoke:
      if (beat == 2) {
        add(beat_tick, EIGHTH, OHH);
        add(beat_tick + EIGHTH, EIGHTH, OHH);
      } else if (beat == 3) {
        add(beat_tick, SIXTEENTH, OHH);
        add(beat_tick + SIXTEENTH, SIXTEENTH, CHH);
        add(beat_tick + EIGHTH, EIGHTH, SD);
      }
      break;

    case FillType::TomShuffle:
      if (beat == 2) {
        add(beat_tick, EIGHTH, TOM_H);
        add(beat_tick + EIGHTH + SIXTEENTH / 2, SIXTEENTH, TOM_M);
      } else if (beat == 3) {
        add(beat_tick, EIGHTH, TOM_M);
        add(beat_tick + EIGHTH + SIXTEENTH / 2, SIXTEENTH, TOM_L);
      }
      break;

    case FillType::BreakdownFill:
      if (beat == 3) {
        add(beat_tick + EIGHTH, SIXTEENTH, SD);
      }
      break;

    case FillType::FlamsAndDrags:
      if (beat == 2) {
        add(beat_tick - SIXTEENTH / 4, SIXTEENTH / 4, SD);
        add(beat_tick, EIGHTH, SD);
        add(beat_tick + EIGHTH, SIXTEENTH / 2, SD);
        add(beat_tick + EIGHTH + SIXTEENTH / 2, SIXTEENTH / 2, SD);
        add(beat_tick + EIGHTH + SIXTEENTH, EIGHTH, SD);
      } else if (beat == 3) {
        add(beat_tick - SIXTEENTH / 4, SIXTEENTH / 4, SD);
        add(beat_tick, TICKS_PER_BEAT, SD);
      }
      break;

    case FillType::HalfTimeFill:
      if (beat == 2) {
        add(beat_tick, TICKS_PER_BEAT, SD);
        add(beat_tick, TICKS_PER_BEAT, BD);
      } else if (beat == 3) {
        // Half time answers the beat-3 hit with a delayed pickup instead of a
        // roll, so the last beat still hands an onset to the next section.
        add(beat_tick, EIGHTH, BD);
        add(beat_tick + EIGHTH, EIGHTH, SD);
      }
      break;
  }

  return wrote;
}

}  // namespace drums
}  // namespace midisketch
