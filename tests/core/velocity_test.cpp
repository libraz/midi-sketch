/**
 * @file velocity_test.cpp
 * @brief Tests for phrase-end stretch, syncopation weights and drive mapping.
 */

#include "core/velocity.h"

#include <gtest/gtest.h>

#include "core/melody_types.h"
#include "core/midi_track.h"

namespace midisketch {
namespace {

// ============================================================================
// Drive as an independent groove-timing control
// ============================================================================

TEST(VelocityTest, GrooveTimingAmountIsZeroAtNeutralDrive) {
  // Neutral drive asks for no push and no lay-back, which is what lets a song
  // that sets no timing options stay exactly on the grid.
  EXPECT_FLOAT_EQ(DriveMapping::getGrooveTimingAmount(50), 0.0f);
}

TEST(VelocityTest, GrooveTimingAmountGrowsTowardBothExtremes) {
  EXPECT_GT(DriveMapping::getGrooveTimingAmount(70), DriveMapping::getGrooveTimingAmount(60));
  EXPECT_GT(DriveMapping::getGrooveTimingAmount(30), DriveMapping::getGrooveTimingAmount(40));
  EXPECT_FLOAT_EQ(DriveMapping::getGrooveTimingAmount(100), 1.0f);
  EXPECT_FLOAT_EQ(DriveMapping::getGrooveTimingAmount(0), 1.0f);
  for (int drive = 0; drive <= 100; ++drive) {
    float amount = DriveMapping::getGrooveTimingAmount(static_cast<uint8_t>(drive));
    EXPECT_GE(amount, 0.0f);
    EXPECT_LE(amount, 1.0f);
  }
}

// ============================================================================
// Phrase End Duration Stretch Tests
// ============================================================================

TEST(VelocityTest, ApplyPhraseEndStretch_EmptyTrack) {
  MidiTrack track;
  std::vector<Section> sections;

  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  // Should not crash on empty track
  applyPhraseEndStretch(track, sections);
  EXPECT_TRUE(track.notes().empty());
}

TEST(VelocityTest, ApplyPhraseEndStretch_EmptySections) {
  MidiTrack track;
  track.addNote(NoteEventBuilder::create(0, 480, 60, 100));

  std::vector<Section> sections;  // Empty

  Tick initial_duration = track.notes()[0].duration;
  // Should not crash on empty sections
  applyPhraseEndStretch(track, sections);
  EXPECT_EQ(track.notes()[0].duration, initial_duration);  // Unchanged
}

TEST(VelocityTest, ApplyPhraseEndStretch_DurationStretch) {
  MidiTrack track;
  std::vector<Section> sections;

  Section section(SectionType::A);  // Base stretch 1.05
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick initial_duration = 120;  // Ends before the phrase end, leaving room to stretch
  // Add note near end of phrase (in the stretch region)
  Tick stretch_note_tick = 4 * TICKS_PER_BAR - TICKS_PER_BEAT / 2;
  track.addNote(NoteEventBuilder::create(stretch_note_tick, initial_duration, 60, 100));

  applyPhraseEndStretch(track, sections);

  // Duration should be stretched (increased)
  EXPECT_GT(track.notes()[0].duration, initial_duration)
      << "Duration should be stretched at phrase end";
  // Stretch should be moderate (1.0x to 1.1x)
  EXPECT_LE(track.notes()[0].duration, static_cast<Tick>(initial_duration * 1.1f))
      << "Stretch should not exceed 10%";
}

TEST(VelocityTest, ApplyPhraseEndStretch_BridgeSectionStrongerStretch) {
  MidiTrack track;
  std::vector<Section> sections;

  Section section(SectionType::Bridge);  // Stronger stretch (1.08)
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick initial_duration = 120;  // Ends before the phrase end, leaving room to stretch
  Tick stretch_note_tick = 4 * TICKS_PER_BAR - TICKS_PER_BEAT / 2;
  track.addNote(NoteEventBuilder::create(stretch_note_tick, initial_duration, 60, 100));

  applyPhraseEndStretch(track, sections);

  // Duration should be stretched more for Bridge section
  EXPECT_GT(track.notes()[0].duration, initial_duration);
}

TEST(VelocityTest, ApplyPhraseEndStretch_StretchStaysInsidePhrase) {
  // The phrase end is a barline the next chord usually starts on, so a note
  // that already reaches it is not carried past it.
  std::vector<Section> sections;
  Section section(SectionType::Bridge);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  const Tick phrase_end = 4 * TICKS_PER_BAR;
  MidiTrack track;
  track.addNote(NoteEventBuilder::create(phrase_end - TICKS_PER_BEAT / 2, TICKS_PER_BEAT / 2, 60,
                                         100));  // Ends exactly at the phrase end
  track.addNote(NoteEventBuilder::create(phrase_end - TICKS_PER_BEAT / 4, 360, 62,
                                         100));  // Already crosses it
  applyPhraseEndStretch(track, sections, 0);

  EXPECT_EQ(track.notes()[0].start_tick + track.notes()[0].duration, phrase_end);
  EXPECT_EQ(track.notes()[1].duration, 360u);
}

TEST(VelocityTest, ApplyPhraseEndStretch_DriveFeelAffectsStretch) {
  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick initial_duration = 120;  // Ends before the phrase end, leaving room to stretch
  Tick stretch_note_tick = 4 * TICKS_PER_BAR - TICKS_PER_BEAT / 2;

  // Test with laid-back drive (should have longer stretch)
  MidiTrack track_laid_back;
  track_laid_back.addNote(NoteEventBuilder::create(stretch_note_tick, initial_duration, 60, 100));
  applyPhraseEndStretch(track_laid_back, sections, 0);  // Laid-back

  // Test with aggressive drive (should have shorter stretch)
  MidiTrack track_aggressive;
  track_aggressive.addNote(NoteEventBuilder::create(stretch_note_tick, initial_duration, 60, 100));
  applyPhraseEndStretch(track_aggressive, sections, 100);  // Aggressive

  // Laid-back should have longer duration than aggressive
  EXPECT_GT(track_laid_back.notes()[0].duration, track_aggressive.notes()[0].duration)
      << "Laid-back should have longer phrase-end duration than aggressive";
}

TEST(VelocityTest, ApplyPhraseEndStretch_DefaultDriveFeelMatchesNeutral) {
  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick initial_duration = 120;  // Ends before the phrase end, leaving room to stretch
  Tick stretch_note_tick = 4 * TICKS_PER_BAR - TICKS_PER_BEAT / 2;

  // Test with default (should be neutral = 50)
  MidiTrack track_default;
  track_default.addNote(NoteEventBuilder::create(stretch_note_tick, initial_duration, 60, 100));
  applyPhraseEndStretch(track_default, sections);  // Default

  // Test with explicit neutral
  MidiTrack track_neutral;
  track_neutral.addNote(NoteEventBuilder::create(stretch_note_tick, initial_duration, 60, 100));
  applyPhraseEndStretch(track_neutral, sections, 50);  // Explicit neutral

  // Both should have same duration
  EXPECT_EQ(track_default.notes()[0].duration, track_neutral.notes()[0].duration)
      << "Default drive_feel should match neutral (50)";
}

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

TEST(VelocityTest, DriveMapping_TimingMultiplier) {
  // Laid-back (0) should have low multiplier
  float laid_back = DriveMapping::getTimingMultiplier(0);
  EXPECT_FLOAT_EQ(laid_back, 0.5f);

  // Neutral (50) should have 1.0 multiplier
  float neutral = DriveMapping::getTimingMultiplier(50);
  EXPECT_FLOAT_EQ(neutral, 1.0f);

  // Aggressive (100) should have high multiplier
  float aggressive = DriveMapping::getTimingMultiplier(100);
  EXPECT_FLOAT_EQ(aggressive, 1.5f);
}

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

TEST(VelocityTest, DriveMapping_PhraseEndStretch) {
  // Laid-back (0) should have longer phrase endings
  float laid_back = DriveMapping::getPhraseEndStretch(0);
  EXPECT_NEAR(laid_back, 1.08f, 0.001f);

  // Neutral (50) should be around 1.05
  float neutral = DriveMapping::getPhraseEndStretch(50);
  EXPECT_NEAR(neutral, 1.05f, 0.01f);

  // Aggressive (100) should have shorter phrase endings
  float aggressive = DriveMapping::getPhraseEndStretch(100);
  EXPECT_NEAR(aggressive, 1.02f, 0.001f);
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
