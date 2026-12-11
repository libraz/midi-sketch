/**
 * @file velocity_constants.h
 * @brief Phrase length and syncopation constants used by velocity.cpp.
 */

#ifndef MIDISKETCH_CORE_VELOCITY_CONSTANTS_H
#define MIDISKETCH_CORE_VELOCITY_CONSTANTS_H

namespace midisketch {
namespace velocity {

/// Phrase length in bars for phrase-end detection.
constexpr int kPhraseBars = 4;

// ============================================================================
// Syncopation Weights by Groove Feel
// ============================================================================

/// Base syncopation weight for Straight feel.
constexpr float kSyncoStraight = 0.08f;

/// Syncopation weight for Swing feel.
constexpr float kSyncoSwing = 0.12f;

/// Syncopation weight for Bouncy8th feel.
constexpr float kSyncoBouncy8th = 0.18f;

/// Syncopation weight for OffBeat feel.
constexpr float kSyncoOffBeat = 0.20f;

/// Syncopation weight for Driving16th feel.
constexpr float kSyncoDriving16th = 0.25f;

/// Syncopation weight for Syncopated feel.
constexpr float kSyncoSyncopated = 0.30f;

/// Default syncopation weight.
constexpr float kSyncoDefault = 0.15f;

/// B section syncopation reduction factor.
constexpr float kSyncoBSectionFactor = 0.7f;

/// Chorus syncopation boost factor.
constexpr float kSyncoChorusFactor = 1.2f;

/// Bridge syncopation reduction factor.
constexpr float kSyncoBridgeFactor = 0.85f;

/// Maximum syncopation weight cap.
constexpr float kSyncoMaxWeight = 0.35f;

// ============================================================================
// Contextual Syncopation Adjustments
// ============================================================================

/// Phrase progress threshold for syncopation boost.
constexpr float kSyncoPhraseProgressThreshold = 0.5f;

/// Maximum phrase-position syncopation boost.
constexpr float kSyncoPhraseBoostMax = 0.5f;

/// Backbeat syncopation boost factor.
constexpr float kSyncoBackbeatBoost = 1.15f;

/// Drop section syncopation boost factor.
constexpr float kSyncoDropBoost = 1.1f;

/// Maximum contextual syncopation weight cap.
constexpr float kSyncoContextualMax = 0.40f;

}  // namespace velocity
}  // namespace midisketch

#endif  // MIDISKETCH_CORE_VELOCITY_CONSTANTS_H
