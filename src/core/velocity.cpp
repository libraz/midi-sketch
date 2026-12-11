/**
 * @file velocity.cpp
 * @brief Section modifier query and syncopation weights.
 */

#include "core/velocity.h"

#include <algorithm>

#include "core/melody_types.h"
#include "core/velocity_constants.h"

namespace midisketch {

bool isOchisabiSection(const Section& section) {
  return section.modifier == SectionModifier::Ochisabi && section.modifier_intensity >= 50;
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
