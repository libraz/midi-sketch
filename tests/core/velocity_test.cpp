/**
 * @file velocity_test.cpp
 * @brief Tests for syncopation weights and drive mapping.
 */

#include "core/velocity.h"

#include <gtest/gtest.h>

#include "core/melody_types.h"

namespace midisketch {
namespace {

// ============================================================================
// Syncopation Weight Tests
// ============================================================================

TEST(VelocityTest, GetSyncopationWeight_BaseValues) {
  // Syncopated groove should have highest base weight
  EXPECT_GT(getSyncopationWeight(VocalGrooveFeel::Syncopated, SectionType::A),
            getSyncopationWeight(VocalGrooveFeel::Straight, SectionType::A));

  // Straight groove should have lowest base weight
  float straight = getSyncopationWeight(VocalGrooveFeel::Straight, SectionType::A);
  EXPECT_LE(straight, 0.10f);
}

TEST(VelocityTest, GetSyncopationWeight_SectionModulation) {
  VocalGrooveFeel groove = VocalGrooveFeel::OffBeat;

  // Chorus should boost syncopation
  float chorus = getSyncopationWeight(groove, SectionType::Chorus);
  float verse = getSyncopationWeight(groove, SectionType::A);
  EXPECT_GT(chorus, verse) << "Chorus should have higher syncopation than verse";

  // B section should suppress syncopation
  float b_section = getSyncopationWeight(groove, SectionType::B);
  EXPECT_LT(b_section, verse) << "B section should have lower syncopation than verse";
}

TEST(VelocityTest, GetSyncopationWeight_ClampedRange) {
  // Even with maximum settings, should be clamped to 0.35
  float max_synco = getSyncopationWeight(VocalGrooveFeel::Syncopated, SectionType::Chorus);
  EXPECT_LE(max_synco, 0.36f) << "Syncopation weight should be clamped";
  EXPECT_GE(max_synco, 0.30f) << "Maximum syncopation should be significant";
}

// ============================================================================
// Drive Mapping Tests
// ============================================================================

TEST(VelocityTest, DriveMapping_SyncopationBoost) {
  // Laid-back (0) should reduce syncopation
  float laid_back = DriveMapping::getSyncopationBoost(0);
  EXPECT_FLOAT_EQ(laid_back, 0.8f);

  // Neutral (50) should have 1.0 multiplier
  float neutral = DriveMapping::getSyncopationBoost(50);
  EXPECT_FLOAT_EQ(neutral, 1.0f);

  // Aggressive (100) should boost syncopation
  float aggressive = DriveMapping::getSyncopationBoost(100);
  EXPECT_FLOAT_EQ(aggressive, 1.2f);
}

// ============================================================================
// Human Body Timing Model Tests
// ============================================================================

TEST(VelocityTest, DriveMapping_HighPitchDelay_BelowCenter) {
  // Notes at or below tessitura center should have no delay
  uint8_t center = 67;                                        // G4
  EXPECT_EQ(DriveMapping::getHighPitchDelay(60, center), 0);  // C4
  EXPECT_EQ(DriveMapping::getHighPitchDelay(67, center), 0);  // G4 (center)
  EXPECT_EQ(DriveMapping::getHighPitchDelay(50, center), 0);  // Below center
}

TEST(VelocityTest, DriveMapping_HighPitchDelay_AboveCenter) {
  // Notes above tessitura center should have delay proportional to distance
  uint8_t center = 67;  // G4

  // 1 semitone above: 1 tick delay
  EXPECT_EQ(DriveMapping::getHighPitchDelay(68, center), 1);

  // 5 semitones above: 5 ticks delay
  EXPECT_EQ(DriveMapping::getHighPitchDelay(72, center), 5);

  // 10 semitones above: 10 ticks delay
  EXPECT_EQ(DriveMapping::getHighPitchDelay(77, center), 10);
}

TEST(VelocityTest, DriveMapping_HighPitchDelay_CappedAt12) {
  // Delay should be capped at 12 ticks maximum
  uint8_t center = 60;  // C4

  // 15 semitones above: capped at 12
  EXPECT_EQ(DriveMapping::getHighPitchDelay(75, center), 12);

  // 20 semitones above: still capped at 12
  EXPECT_EQ(DriveMapping::getHighPitchDelay(80, center), 12);
}

TEST(VelocityTest, DriveMapping_LeapLandingDelay_SmallIntervals) {
  // Small intervals (under perfect 4th) should have no delay
  EXPECT_EQ(DriveMapping::getLeapLandingDelay(0), 0);  // Unison
  EXPECT_EQ(DriveMapping::getLeapLandingDelay(2), 0);  // Major 2nd
  EXPECT_EQ(DriveMapping::getLeapLandingDelay(4), 0);  // Major 3rd
}

TEST(VelocityTest, DriveMapping_LeapLandingDelay_MediumIntervals) {
  // Medium intervals (5-6 semitones) should have 4 ticks delay
  EXPECT_EQ(DriveMapping::getLeapLandingDelay(5), 4);  // Perfect 4th
  EXPECT_EQ(DriveMapping::getLeapLandingDelay(6), 4);  // Tritone
}

TEST(VelocityTest, DriveMapping_LeapLandingDelay_LargeIntervals) {
  // Large intervals (7+ semitones) should have 8 ticks delay
  EXPECT_EQ(DriveMapping::getLeapLandingDelay(7), 8);   // Perfect 5th
  EXPECT_EQ(DriveMapping::getLeapLandingDelay(12), 8);  // Octave
  EXPECT_EQ(DriveMapping::getLeapLandingDelay(19), 8);  // Octave + 5th
}

TEST(VelocityTest, DriveMapping_PostBreathDelay_WithBreath) {
  // Post-breath notes should have 6 ticks delay
  EXPECT_EQ(DriveMapping::getPostBreathDelay(true), 6);
}

TEST(VelocityTest, DriveMapping_PostBreathDelay_WithoutBreath) {
  // Notes without preceding breath should have no delay
  EXPECT_EQ(DriveMapping::getPostBreathDelay(false), 0);
}

// ============================================================================
// Drive Feel Integration Tests
// ============================================================================

TEST(VelocityTest, GetSyncopationWeight_DriveFeelModulation) {
  VocalGrooveFeel groove = VocalGrooveFeel::OffBeat;
  SectionType section = SectionType::A;

  // Laid-back (0) should reduce syncopation by 0.8x
  float laid_back = getSyncopationWeight(groove, section, 0);

  // Neutral (50) should be baseline
  float neutral = getSyncopationWeight(groove, section, 50);

  // Aggressive (100) should boost syncopation by 1.2x
  float aggressive = getSyncopationWeight(groove, section, 100);

  EXPECT_LT(laid_back, neutral) << "Laid-back should have less syncopation than neutral";
  EXPECT_GT(aggressive, neutral) << "Aggressive should have more syncopation than neutral";

  // Verify the ratios match DriveMapping
  EXPECT_NEAR(laid_back / neutral, 0.8f, 0.01f) << "Laid-back should be 0.8x of neutral";
  EXPECT_NEAR(aggressive / neutral, 1.2f, 0.01f) << "Aggressive should be 1.2x of neutral";
}

// ============================================================================
// Contextual Syncopation Weight Tests
// ============================================================================

TEST(VelocityTest, GetContextualSyncopationWeight_BaseWeightPreserved) {
  // At phrase start (progress=0) and beat 0, should return approximately base weight
  float base = 0.20f;
  float result = getContextualSyncopationWeight(base, 0.0f, 0, SectionType::A);
  // No phrase boost at progress=0, no backbeat boost at beat 0
  EXPECT_NEAR(result, base, 0.01f);
}

TEST(VelocityTest, GetContextualSyncopationWeight_PhraseProgressBoost) {
  float base = 0.20f;

  // Early in phrase (progress=0.3) - no boost
  float early = getContextualSyncopationWeight(base, 0.3f, 0, SectionType::A);

  // Late in phrase (progress=0.9) - should have boost
  float late = getContextualSyncopationWeight(base, 0.9f, 0, SectionType::A);

  EXPECT_GT(late, early) << "Late phrase should have higher syncopation than early";
  // Progress 0.9 -> factor 0.8, boost 1.24x
  EXPECT_GT(late, base * 1.2f) << "Late phrase boost should be significant";
}

TEST(VelocityTest, GetContextualSyncopationWeight_BackbeatBoost) {
  float base = 0.20f;
  float progress = 0.3f;  // Fixed progress to isolate beat effect

  // Downbeat (beat 0) - no backbeat boost
  float beat0 = getContextualSyncopationWeight(base, progress, 0, SectionType::A);

  // Backbeat (beat 1) - should have boost
  float beat1 = getContextualSyncopationWeight(base, progress, 1, SectionType::A);

  // Downbeat (beat 2) - no backbeat boost
  float beat2 = getContextualSyncopationWeight(base, progress, 2, SectionType::A);

  // Backbeat (beat 3) - should have boost
  float beat3 = getContextualSyncopationWeight(base, progress, 3, SectionType::A);

  EXPECT_GT(beat1, beat0) << "Beat 2 (backbeat) should be higher than beat 1";
  EXPECT_GT(beat3, beat2) << "Beat 4 (backbeat) should be higher than beat 3";
  EXPECT_NEAR(beat1, beat3, 0.01f) << "Both backbeats should have same boost";
}

TEST(VelocityTest, GetContextualSyncopationWeight_DropSectionBoost) {
  float base = 0.20f;
  float progress = 0.5f;

  float verse = getContextualSyncopationWeight(base, progress, 0, SectionType::A);
  float drop = getContextualSyncopationWeight(base, progress, 0, SectionType::Drop);

  EXPECT_GT(drop, verse) << "Drop section should have higher syncopation";
}

TEST(VelocityTest, GetContextualSyncopationWeight_ClampToMax) {
  // High base weight + late phrase + backbeat should still be clamped
  float high_base = 0.35f;
  float result = getContextualSyncopationWeight(high_base, 0.95f, 1, SectionType::Drop);

  EXPECT_LE(result, 0.40f) << "Should be clamped to maximum";
}

// ============================================================================
// VocalPhysicsParams Tests
// ============================================================================

TEST(VocalPhysicsParamsTest, UltraVocaloidNoPhysics) {
  // UltraVocaloid should have no human physics (completely mechanical)
  auto params = getVocalPhysicsParams(VocalStylePreset::UltraVocaloid);
  EXPECT_FLOAT_EQ(params.timing_scale, 0.0f);
  EXPECT_FLOAT_EQ(params.breath_scale, 0.0f);
  EXPECT_FALSE(params.requires_breath);
  EXPECT_EQ(params.max_phrase_bars, 255);  // Essentially no forced breath
}

TEST(VocalPhysicsParamsTest, VocaloidPartialPhysics) {
  // Vocaloid should have partial human physics (imitation)
  auto params = getVocalPhysicsParams(VocalStylePreset::Vocaloid);
  EXPECT_GT(params.timing_scale, 0.0f);
  EXPECT_LT(params.timing_scale, 1.0f);
  EXPECT_GT(params.breath_scale, 0.0f);
  EXPECT_LT(params.breath_scale, 1.0f);
  EXPECT_TRUE(params.requires_breath);
}

TEST(VocalPhysicsParamsTest, StandardFullPhysics) {
  // Standard should have full human physics
  auto params = getVocalPhysicsParams(VocalStylePreset::Standard);
  EXPECT_FLOAT_EQ(params.timing_scale, 1.0f);
  EXPECT_FLOAT_EQ(params.breath_scale, 1.0f);
  EXPECT_TRUE(params.requires_breath);
  EXPECT_EQ(params.max_phrase_bars, 8);
}

TEST(VocalPhysicsParamsTest, BalladEnhancedPhysics) {
  // Ballad should have enhanced human physics (more expressive)
  auto params = getVocalPhysicsParams(VocalStylePreset::Ballad);
  EXPECT_GT(params.timing_scale, 1.0f);  // More timing variation
  EXPECT_GT(params.breath_scale, 1.0f);  // Longer breaths
  EXPECT_TRUE(params.requires_breath);
  EXPECT_LT(params.max_phrase_bars, 8);  // Shorter phrases for emotional phrasing
}

TEST(VocalPhysicsParamsTest, IdolReducedPhysics) {
  // Idol should have slightly reduced physics (more agile)
  auto params = getVocalPhysicsParams(VocalStylePreset::Idol);
  EXPECT_LT(params.timing_scale, 1.0f);
  EXPECT_LT(params.breath_scale, 1.0f);
  EXPECT_TRUE(params.requires_breath);
}

TEST(VocalPhysicsParamsTest, RockKeepsStandardTiming) {
  // Rock keeps standard timing
  auto params = getVocalPhysicsParams(VocalStylePreset::Rock);
  EXPECT_FLOAT_EQ(params.timing_scale, 1.0f);
  EXPECT_TRUE(params.requires_breath);
}

TEST(VocalPhysicsParamsTest, AutoAndCityPopDefaultToStandard) {
  // Auto and CityPop should use standard human physics
  auto auto_params = getVocalPhysicsParams(VocalStylePreset::Auto);
  auto citypop_params = getVocalPhysicsParams(VocalStylePreset::CityPop);

  EXPECT_FLOAT_EQ(auto_params.timing_scale, 1.0f);
  EXPECT_FLOAT_EQ(citypop_params.timing_scale, 1.0f);
  EXPECT_FLOAT_EQ(auto_params.breath_scale, 1.0f);
  EXPECT_FLOAT_EQ(citypop_params.breath_scale, 1.0f);
}

}  // namespace
}  // namespace midisketch
