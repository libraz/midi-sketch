/**
 * @file velocity.cpp
 * @brief Section modifier query, phrase-end stretch and syncopation weights.
 */

#include "core/velocity.h"

#include <algorithm>
#include <limits>

#include "core/melody_types.h"
#include "core/midi_track.h"
#include "core/velocity_constants.h"

namespace midisketch {

bool isOchisabiSection(const Section& section) {
  return section.modifier == SectionModifier::Ochisabi && section.modifier_intensity >= 50;
}

void applyPhraseEndStretch(MidiTrack& track, const std::vector<Section>& sections,
                           uint8_t drive_feel) {
  auto& notes = track.notes();
  if (notes.empty() || sections.empty()) return;

  // Duration stretch is controlled by drive_feel:
  // - Low drive (0): longer phrase endings (1.08x) for laid-back feel
  // - Neutral (50): moderate stretch (1.05x)
  // - High drive (100): shorter phrase endings (1.02x) for urgency
  float base_stretch = DriveMapping::getPhraseEndStretch(drive_feel);

  for (const auto& section : sections) {
    Tick section_start = section.start_tick;
    Tick section_end = section.endTick();

    // Determine duration stretch factor based on section type and drive_feel
    // Ballad-style sections (slow, emotional) get additional stretch
    float duration_stretch = base_stretch;
    if (section.type == SectionType::Bridge || section.type == SectionType::Outro) {
      duration_stretch += 0.03f;  // Additional 3% stretch for emotional sections
    }

    // Process each 4-bar phrase within the section
    for (int phrase_start_bar = 0; phrase_start_bar < section.bars;
         phrase_start_bar += velocity::kPhraseBars) {
      // Calculate phrase boundaries
      int phrase_end_bar =
          std::min(phrase_start_bar + velocity::kPhraseBars, static_cast<int>(section.bars));
      Tick phrase_start = section_start + phrase_start_bar * TICKS_PER_BAR;
      Tick phrase_end = section_start + phrase_end_bar * TICKS_PER_BAR;

      // Stretch the notes of the last beat of the last bar
      Tick decay_start = phrase_end - TICKS_PER_BEAT;
      if (decay_start < phrase_start) continue;

      for (auto& note : notes) {
        if (note.start_tick >= decay_start && note.start_tick < phrase_end &&
            note.start_tick >= section_start && note.start_tick < section_end) {
          float position_in_decay = static_cast<float>(note.start_tick - decay_start) /
                                    static_cast<float>(TICKS_PER_BEAT);

          // Gradual stretch: increases toward phrase end for natural "exhale" feeling
          float stretch_progress = position_in_decay;  // 0.0 at start, 1.0 at end
          float effective_stretch = 1.0f + (duration_stretch - 1.0f) * stretch_progress;
          // The exhale stays inside its phrase: a note that already reaches the
          // phrase end would otherwise be carried into the next bar's chord.
          // It never eats into a rest that follows the note (a reserved breath).
          Tick stretched_duration = static_cast<Tick>(note.duration * effective_stretch);
          const Tick note_end = note.start_tick + note.duration;
          Tick next_start = std::numeric_limits<Tick>::max();
          for (const auto& other : notes) {
            if (other.start_tick > note.start_tick)
              next_start = std::min(next_start, other.start_tick);
          }
          const bool rest_follows =
              next_start != std::numeric_limits<Tick>::max() && next_start >= note_end;
          const Tick limit = rest_follows ? note_end : phrase_end;
          const Tick room = std::max(note.duration, limit - note.start_tick);
          note.duration = std::min(stretched_duration, room);
        }
      }
    }
  }
}

// ============================================================================
// Syncopation Weight (VocalGrooveFeel + SectionType)
// ============================================================================

float getSyncopationWeight(VocalGrooveFeel feel, SectionType section, uint8_t drive_feel) {
  float base = velocity::kSyncoDefault;

  switch (feel) {
    case VocalGrooveFeel::Syncopated:
      base = velocity::kSyncoSyncopated;
      break;
    case VocalGrooveFeel::Driving16th:
      base = velocity::kSyncoDriving16th;
      break;
    case VocalGrooveFeel::OffBeat:
      base = velocity::kSyncoOffBeat;
      break;
    case VocalGrooveFeel::Bouncy8th:
      base = velocity::kSyncoBouncy8th;
      break;
    case VocalGrooveFeel::Swing:
      base = velocity::kSyncoSwing;
      break;
    case VocalGrooveFeel::Straight:
    default:
      base = velocity::kSyncoStraight;
      break;
  }

  // Apply drive-based syncopation boost:
  // - Low drive (0): less syncopation, more on-beat (0.8x)
  // - Neutral (50): no change (1.0x)
  // - High drive (100): more syncopation, more groove (1.2x)
  float synco_boost = DriveMapping::getSyncopationBoost(drive_feel);
  base *= synco_boost;

  // Section-aware adjustment:
  // - B sections: suppress syncopation for tension buildup (cleaner rhythm)
  // - Chorus: enhance syncopation for energy and drive
  // - Bridge: moderate reduction for contrast
  switch (section) {
    case SectionType::B:
      base *= velocity::kSyncoBSectionFactor;
      break;
    case SectionType::Chorus:
    case SectionType::Drop:
      base *= velocity::kSyncoChorusFactor;
      break;
    case SectionType::Bridge:
      base *= velocity::kSyncoBridgeFactor;
      break;
    default:
      break;  // No adjustment for A, Intro, Outro, etc.
  }

  // Clamp to valid range
  return base > velocity::kSyncoMaxWeight ? velocity::kSyncoMaxWeight : base;
}

// ============================================================================
// Contextual Syncopation Weight
// ============================================================================

float getContextualSyncopationWeight(float base_weight, float phrase_progress, int beat_in_bar,
                                     SectionType section) {
  // Start with base weight
  float adjusted = base_weight;

  // Phrase position boost: more syncopation in latter half of phrase
  // Creates natural momentum building toward phrase climax ("tame→burst" / build-up→release
  // pattern) Progress 0.5-1.0 maps to multiplier 1.0-1.5 (increased for catchier feel)
  if (phrase_progress > velocity::kSyncoPhraseProgressThreshold) {
    float progress_factor = (phrase_progress - velocity::kSyncoPhraseProgressThreshold) * 2.0f;
    float phrase_boost = 1.0f + progress_factor * velocity::kSyncoPhraseBoostMax;
    adjusted *= phrase_boost;
  }

  // Beat position boost: emphasize backbeat positions (beat 2 and 4)
  // In pop music, syncopation on backbeats creates groove
  // beat_in_bar: 0=beat 1, 1=beat 2, 2=beat 3, 3=beat 4
  if (beat_in_bar == 1 || beat_in_bar == 3) {
    adjusted *= velocity::kSyncoBackbeatBoost;
  }

  // Section-specific adjustments (complement getSyncopationWeight)
  // Chorus Drop gets extra syncopation boost for dance feel
  if (section == SectionType::Drop) {
    adjusted *= velocity::kSyncoDropBoost;
  }

  // Clamp to maximum (prevent excessive syncopation)
  return std::min(adjusted, velocity::kSyncoContextualMax);
}

}  // namespace midisketch
