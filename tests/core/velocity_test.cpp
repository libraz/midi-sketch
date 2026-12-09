/**
 * @file velocity_test.cpp
 * @brief Tests for velocity calculations.
 */

#include "core/velocity.h"

#include <gtest/gtest.h>

#include <cmath>
#include <set>

#include "core/emotion_curve.h"
#include "core/melody_types.h"
#include "core/midi_track.h"
#include "core/section_properties.h"
#include "core/velocity_constants.h"

namespace midisketch {
namespace {

// ============================================================================
// getMoodVelocityAdjustment Tests
// ============================================================================

TEST(VelocityTest, MoodVelocityAdjustmentHighEnergy) {
  // High energy moods should have adjustment > 1.0
  EXPECT_GT(getMoodVelocityAdjustment(Mood::EnergeticDance), 1.0f);
  EXPECT_GT(getMoodVelocityAdjustment(Mood::IdolPop), 1.0f);
  EXPECT_GT(getMoodVelocityAdjustment(Mood::AnimeHighEnergy), 1.0f);
  EXPECT_GT(getMoodVelocityAdjustment(Mood::FutureBass), 1.0f);
}

TEST(VelocityTest, MoodVelocityAdjustmentLowEnergy) {
  // Low energy moods should have adjustment < 1.0
  EXPECT_LT(getMoodVelocityAdjustment(Mood::Ballad), 1.0f);
  EXPECT_LT(getMoodVelocityAdjustment(Mood::Sentimental), 1.0f);
  EXPECT_LT(getMoodVelocityAdjustment(Mood::Chill), 1.0f);
}

TEST(VelocityTest, MoodVelocityAdjustmentNeutral) {
  // Default moods should return 1.0
  EXPECT_FLOAT_EQ(getMoodVelocityAdjustment(Mood::StraightPop), 1.0f);
}

TEST(VelocityTest, MoodVelocityAdjustmentMedium) {
  // Medium moods
  EXPECT_FLOAT_EQ(getMoodVelocityAdjustment(Mood::Dramatic), 1.05f);
  EXPECT_FLOAT_EQ(getMoodVelocityAdjustment(Mood::Synthwave), 0.95f);
  EXPECT_FLOAT_EQ(getMoodVelocityAdjustment(Mood::CityPop), 0.95f);
}

// ============================================================================
// Type default energy Tests
// ============================================================================

TEST(VelocityTest, SectionEnergyAllTypes) {
  // The framing sections are the quiet ones; the chorus and its kin are the loudest.
  for (SectionType type :
       {SectionType::Intro, SectionType::Interlude, SectionType::Outro, SectionType::Chant}) {
    EXPECT_EQ(getSectionProperties(type).energy, SectionEnergy::Low);
  }
  for (SectionType type : {SectionType::Chorus, SectionType::Drop}) {
    EXPECT_EQ(getSectionProperties(type).energy, SectionEnergy::Peak);
  }
  EXPECT_LT(getSectionProperties(SectionType::MixBreak).energy,
            getSectionProperties(SectionType::Chorus).energy);
}

/// A section of @p type spanning @p bars from tick 0.
Section spanning(SectionType type, uint8_t bars) {
  Section section(type);
  section.start_tick = 0;
  section.bars = bars;
  return section;
}

// A MIX declared below the chorus it follows is eased into, not entered level.
TEST(VelocityTest, AChorusIntoAMixBreakEasesOffInItsLastBar) {
  MidiTrack track;
  track.addNote(
      NoteEventBuilder::create(TICKS_PER_BAR + TICKS_PER_BAR / 2, TICKS_PER_BEAT, 60, 100));
  applyTransitionDynamics(track, spanning(SectionType::Chorus, 2), Section(SectionType::MixBreak));
  ASSERT_EQ(track.notes().size(), 1u);
  EXPECT_LT(track.notes()[0].velocity, 100);
}

// Two choruses of one type step the way their declared energies step.
TEST(VelocityTest, AChorusIntoAChorusFollowsTheirDeclaredEnergies) {
  auto shaped = [](SectionEnergy from_energy, SectionEnergy to_energy) {
    MidiTrack track;
    track.addNote(
        NoteEventBuilder::create(TICKS_PER_BAR + TICKS_PER_BAR / 2, TICKS_PER_BEAT, 60, 100));
    Section from = spanning(SectionType::Chorus, 2);
    from.energy = from_energy;
    Section to(SectionType::Chorus);
    to.energy = to_energy;
    applyTransitionDynamics(track, from, to);
    return track.notes()[0].velocity;
  };
  EXPECT_EQ(shaped(SectionEnergy::High, SectionEnergy::High), 100);
  EXPECT_LT(shaped(SectionEnergy::Peak, SectionEnergy::High), 100);
  EXPECT_NE(shaped(SectionEnergy::High, SectionEnergy::Peak), 100);
  EXPECT_GT(shaped(SectionEnergy::High, SectionEnergy::Peak),
            shaped(SectionEnergy::Peak, SectionEnergy::High));
}

// ============================================================================
// calculateVelocity Tests
// ============================================================================

TEST(VelocityTest, CalculateVelocityReturnsBoundedValue) {
  // Test that all section/beat/mood combinations return valid MIDI velocity
  for (auto section : {SectionType::Intro, SectionType::A, SectionType::B, SectionType::Chorus,
                       SectionType::Outro}) {
    for (uint8_t beat = 0; beat < 4; ++beat) {
      for (auto mood : {Mood::StraightPop, Mood::Ballad, Mood::EnergeticDance}) {
        uint8_t vel = calculateVelocity(section, beat, mood);
        EXPECT_GE(vel, 1);
        EXPECT_LE(vel, 127);
      }
    }
  }
}

TEST(VelocityTest, CalculateVelocityChorusHigherThanVerse) {
  uint8_t vel_verse = calculateVelocity(SectionType::A, 0, Mood::StraightPop);
  uint8_t vel_chorus = calculateVelocity(SectionType::Chorus, 0, Mood::StraightPop);
  EXPECT_GT(vel_chorus, vel_verse);
}

// ============================================================================
// VelocityBalance Tests
// ============================================================================

TEST(VelocityTest, VelocityBalanceAllRoles) {
  EXPECT_FLOAT_EQ(VelocityBalance::getMultiplier(TrackRole::Vocal), 1.0f);
  EXPECT_FLOAT_EQ(VelocityBalance::getMultiplier(TrackRole::Chord), 0.75f);
  EXPECT_FLOAT_EQ(VelocityBalance::getMultiplier(TrackRole::Bass), 0.85f);
  EXPECT_FLOAT_EQ(VelocityBalance::getMultiplier(TrackRole::Drums), 0.90f);
  EXPECT_FLOAT_EQ(VelocityBalance::getMultiplier(TrackRole::Motif), 0.70f);
  EXPECT_FLOAT_EQ(VelocityBalance::getMultiplier(TrackRole::Arpeggio), 0.85f);
  EXPECT_FLOAT_EQ(VelocityBalance::getMultiplier(TrackRole::Aux), 0.65f);
  EXPECT_FLOAT_EQ(VelocityBalance::getMultiplier(TrackRole::SE), 1.0f);
}

// ============================================================================
// applyTransitionDynamics Tests
// ============================================================================

TEST(VelocityTest, TransitionDynamicsNoChangeOnSameEnergy) {
  MidiTrack track;
  track.addNote(NoteEventBuilder::create(0, 480, 60, 80));
  track.addNote(NoteEventBuilder::create(480, 480, 62, 80));

  // A to A holds its declared energy, no change expected
  applyTransitionDynamics(track, spanning(SectionType::A, 1), Section(SectionType::A));

  // Velocities should remain unchanged
  EXPECT_EQ(track.notes()[0].velocity, 80);
  EXPECT_EQ(track.notes()[1].velocity, 80);
}

TEST(VelocityTest, TransitionDynamicsCrescendoToChorus) {
  MidiTrack track;
  // Add notes in the last bar of B section
  Tick section_end = 2 * TICKS_PER_BAR;
  Tick transition_start = section_end - TICKS_PER_BAR;

  track.addNote(NoteEventBuilder::create(0, 480, 60, 80));                 // Before transition
  track.addNote(NoteEventBuilder::create(transition_start, 480, 62, 80));  // Start of transition
  track.addNote(NoteEventBuilder::create(transition_start + TICKS_PER_BAR / 2, 480, 64,
                                         80));  // Middle of transition

  // B to Chorus applies crescendo across entire B section
  applyTransitionDynamics(track, spanning(SectionType::B, 2), Section(SectionType::Chorus));

  // Note in transition region should have modified velocity
  EXPECT_NE(track.notes()[1].velocity, 80);
  EXPECT_NE(track.notes()[2].velocity, 80);
}

TEST(VelocityTest, TransitionDynamicsDecrescendo) {
  MidiTrack track;

  // Add note in middle of the bar (not at the start where multiplier=1.0)
  track.addNote(NoteEventBuilder::create(TICKS_PER_BAR / 2, 480, 60, 80));

  // Chorus to A is a decrescendo (Peak -> Medium)
  applyTransitionDynamics(track, spanning(SectionType::Chorus, 1), Section(SectionType::A));

  // Note at midpoint should have reduced velocity (between 1.0 and 0.75)
  EXPECT_LT(track.notes()[0].velocity, 80);
}

TEST(VelocityTest, TransitionDynamicsEmptyTrack) {
  MidiTrack track;

  // Should not crash on empty track
  applyTransitionDynamics(track, spanning(SectionType::B, 1), Section(SectionType::Chorus));

  EXPECT_TRUE(track.notes().empty());
}

// ============================================================================
// applyAllTransitionDynamics Tests
// ============================================================================

TEST(VelocityTest, AllTransitionDynamicsNoSections) {
  std::vector<MidiTrack*> tracks;
  std::vector<Section> sections;

  // Should not crash with empty sections
  applyAllTransitionDynamics(tracks, sections);
}

TEST(VelocityTest, AllTransitionDynamicsSingleSection) {
  MidiTrack track;
  track.addNote(NoteEventBuilder::create(0, 480, 60, 80));

  std::vector<MidiTrack*> tracks = {&track};

  Section s(SectionType::A);
  s.start_tick = 0;
  s.bars = 8;
  std::vector<Section> sections = {s};

  // Single section - no transitions
  applyAllTransitionDynamics(tracks, sections);

  // Velocity unchanged (no transitions)
  EXPECT_EQ(track.notes()[0].velocity, 80);
}

TEST(VelocityTest, AllTransitionDynamicsMultipleSections) {
  MidiTrack track;
  // Note in B section (before chorus)
  track.addNote(NoteEventBuilder::create(8 * TICKS_PER_BAR - TICKS_PER_BAR / 2, 480, 60, 80));

  std::vector<MidiTrack*> tracks = {&track};

  Section s1(SectionType::B);
  Section s2(SectionType::Chorus);
  s1.start_tick = 0;
  s1.bars = 8;

  s2.start_tick = 8 * TICKS_PER_BAR;
  s2.bars = 8;

  std::vector<Section> sections = {s1, s2};

  applyAllTransitionDynamics(tracks, sections);

  // Note should be modified due to B -> Chorus crescendo
  EXPECT_NE(track.notes()[0].velocity, 80);
}

TEST(VelocityTest, AllTransitionDynamicsNullTrack) {
  std::vector<MidiTrack*> tracks = {nullptr};

  Section s1(SectionType::A);
  Section s2(SectionType::B);
  s1.start_tick = 0;
  s1.bars = 8;
  s2.start_tick = 8 * TICKS_PER_BAR;
  s2.bars = 8;

  std::vector<Section> sections = {s1, s2};

  // Should not crash with null track pointer
  applyAllTransitionDynamics(tracks, sections);
}

// ============================================================================
// VelocityRatio Constants Tests
// ============================================================================

TEST(VelocityTest, VelocityRatioOrdering) {
  // Accent should be highest
  EXPECT_GT(VelocityRatio::ACCENT, VelocityRatio::NORMAL);
  EXPECT_GT(VelocityRatio::NORMAL, VelocityRatio::WEAK_BEAT);
  EXPECT_GT(VelocityRatio::WEAK_BEAT, VelocityRatio::SOFT);
  EXPECT_GT(VelocityRatio::SOFT, VelocityRatio::TENSION);
  EXPECT_GT(VelocityRatio::TENSION, VelocityRatio::BACKGROUND);
  EXPECT_GT(VelocityRatio::BACKGROUND, VelocityRatio::VERY_SOFT);
  EXPECT_GT(VelocityRatio::VERY_SOFT, VelocityRatio::GHOST);
}

TEST(VelocityTest, VelocityRatioRange) {
  // All ratios should be between 0 and 1
  EXPECT_GT(VelocityRatio::ACCENT, 0.0f);
  EXPECT_LE(VelocityRatio::ACCENT, 1.0f);
  EXPECT_GT(VelocityRatio::GHOST, 0.0f);
  EXPECT_LE(VelocityRatio::GHOST, 1.0f);
}

// ============================================================================
// New Velocity Functions Tests
// ============================================================================

TEST(VelocityTest, GetPeakVelocityMultiplier) {
  // None should return 1.0
  EXPECT_FLOAT_EQ(getPeakVelocityMultiplier(PeakLevel::None), 1.0f);

  // Medium should return 1.05
  EXPECT_FLOAT_EQ(getPeakVelocityMultiplier(PeakLevel::Medium), 1.05f);

  // Max should return 1.10
  EXPECT_FLOAT_EQ(getPeakVelocityMultiplier(PeakLevel::Max), 1.10f);
}

TEST(VelocityTest, GetEffectiveSectionEnergy) {
  Section section(SectionType::A);

  // Explicit Medium must not be mistaken for an unset value.
  section.energy = SectionEnergy::Medium;
  EXPECT_EQ(getEffectiveSectionEnergy(section), SectionEnergy::Medium);

  // Explicit energy should override
  section.energy = SectionEnergy::Peak;
  EXPECT_EQ(getEffectiveSectionEnergy(section), SectionEnergy::Peak);

  section.energy = SectionEnergy::Low;
  EXPECT_EQ(getEffectiveSectionEnergy(section), SectionEnergy::Low);
}

TEST(VelocityTest, SectionVelocityScaleIsNeutralAtDefaults) {
  Section section(SectionType::A);
  section.energy = SectionEnergy::Peak;
  section.peak_level = PeakLevel::None;
  section.base_velocity = 80;
  section.modifier = SectionModifier::None;

  // Every control at its neutral value must leave generated velocity alone.
  EXPECT_FLOAT_EQ(getSectionVelocityScale(section), 1.0f);
}

TEST(VelocityTest, SectionVelocityScaleBlendsCorrelatedBaseAndEnergy) {
  Section section(SectionType::A);
  section.energy = SectionEnergy::Medium;
  section.peak_level = PeakLevel::None;
  section.base_velocity = 76;
  section.modifier = SectionModifier::None;

  const float base_scale = 76.0f / velocity::kNeutralBaseVelocity;
  const float energy_scale = getSectionEnergyMultiplier(section.energy);
  const float expected = std::sqrt(base_scale * energy_scale);

  EXPECT_FLOAT_EQ(getSectionVelocityScale(section), expected);
  EXPECT_GT(expected, base_scale * energy_scale);
  EXPECT_LT(expected, base_scale);
}

TEST(VelocityTest, SectionVelocityScaleIsMonotonicAroundNeutralBaseAndAcrossEnergyTiers) {
  const SectionEnergy energies[] = {SectionEnergy::Low, SectionEnergy::Medium, SectionEnergy::High,
                                    SectionEnergy::Peak};
  for (SectionEnergy energy : energies) {
    Section section(SectionType::A);
    section.energy = energy;
    section.peak_level = PeakLevel::None;
    section.modifier = SectionModifier::None;

    section.base_velocity = 79;
    const float below_neutral = getSectionVelocityScale(section);
    section.base_velocity = 80;
    const float at_neutral = getSectionVelocityScale(section);
    section.base_velocity = 81;
    const float above_neutral = getSectionVelocityScale(section);

    EXPECT_LT(below_neutral, at_neutral) << "energy=" << static_cast<int>(energy);
    EXPECT_LT(at_neutral, above_neutral) << "energy=" << static_cast<int>(energy);
  }

  for (uint8_t base_velocity : {79, 80, 81}) {
    Section section(SectionType::A);
    section.base_velocity = base_velocity;
    section.peak_level = PeakLevel::None;
    section.modifier = SectionModifier::None;

    section.energy = SectionEnergy::Low;
    const float low = getSectionVelocityScale(section);
    section.energy = SectionEnergy::Medium;
    const float medium = getSectionVelocityScale(section);
    section.energy = SectionEnergy::High;
    const float high = getSectionVelocityScale(section);
    section.energy = SectionEnergy::Peak;
    const float peak = getSectionVelocityScale(section);

    EXPECT_LT(low, medium) << "base_velocity=" << static_cast<int>(base_velocity);
    EXPECT_LT(medium, high) << "base_velocity=" << static_cast<int>(base_velocity);
    EXPECT_LT(high, peak) << "base_velocity=" << static_cast<int>(base_velocity);
  }
}

TEST(VelocityTest, SectionVelocityScaleRisesWithEnergy) {
  Section section(SectionType::A);
  section.peak_level = PeakLevel::None;
  section.base_velocity = 80;

  section.energy = SectionEnergy::Low;
  float low = getSectionVelocityScale(section);
  section.energy = SectionEnergy::Medium;
  float medium = getSectionVelocityScale(section);
  section.energy = SectionEnergy::High;
  float high = getSectionVelocityScale(section);
  section.energy = SectionEnergy::Peak;
  float peak = getSectionVelocityScale(section);

  EXPECT_LT(low, medium);
  EXPECT_LT(medium, high);
  EXPECT_LT(high, peak);
}

TEST(VelocityTest, SectionVelocityScaleRisesWithPeakLevel) {
  Section section(SectionType::Chorus);
  section.energy = SectionEnergy::Peak;
  section.base_velocity = 80;

  section.peak_level = PeakLevel::None;
  float none = getSectionVelocityScale(section);
  section.peak_level = PeakLevel::Medium;
  float medium = getSectionVelocityScale(section);
  section.peak_level = PeakLevel::Max;
  float max = getSectionVelocityScale(section);

  EXPECT_LT(none, medium);
  EXPECT_LT(medium, max);
}

TEST(VelocityTest, SectionVelocityScaleFollowsModifier) {
  Section section(SectionType::Chorus);
  section.energy = SectionEnergy::Peak;
  section.base_velocity = 80;
  section.modifier_intensity = 100;

  section.modifier = SectionModifier::None;
  float none = getSectionVelocityScale(section);
  section.modifier = SectionModifier::Ochisabi;
  float ochisabi = getSectionVelocityScale(section);
  section.modifier = SectionModifier::Transitional;
  float transitional = getSectionVelocityScale(section);
  section.modifier = SectionModifier::Climactic;
  float climactic = getSectionVelocityScale(section);

  // The documented adjustments are -30% / -10% / +15% around no modifier.
  EXPECT_LT(ochisabi, transitional);
  EXPECT_LT(transitional, none);
  EXPECT_LT(none, climactic);
}

TEST(VelocityTest, SectionDynamicsScalesProductionNotes) {
  Section quiet(SectionType::A);
  quiet.energy = SectionEnergy::Peak;
  quiet.start_tick = 0;
  quiet.bars = 1;
  quiet.base_velocity = 60;
  Section loud = quiet;
  loud.type = SectionType::Chorus;
  loud.start_tick = TICKS_PER_BAR;
  loud.base_velocity = 100;

  MidiTrack track;
  track.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 60, 80));
  track.addNote(NoteEventBuilder::create(TICKS_PER_BAR, TICKS_PER_BEAT, 60, 80));
  std::vector<MidiTrack*> tracks = {&track};

  applySectionDynamics(tracks, {quiet, loud});

  ASSERT_EQ(track.notes().size(), 2u);
  EXPECT_EQ(track.notes()[0].velocity,
            static_cast<int>(std::lround(80 * getSectionVelocityScale(quiet))));
  EXPECT_EQ(track.notes()[1].velocity,
            static_cast<int>(std::lround(80 * getSectionVelocityScale(loud))));
}

// ============================================================================
// C1: getBarVelocityMultiplier Tests
// ============================================================================

TEST(VelocityTest, BarVelocityMultiplier4BarPhrasePattern) {
  // For non-Chorus/B sections, the 4-bar phrase pattern should be:
  // bar 0 -> 0.75, bar 1 -> 0.833, bar 2 -> 0.917, bar 3 -> 1.00
  // (section_curve is 1.0 for non-Chorus/B types)
  // Wider range (0.75→1.00) for more audible dynamic shaping
  float bar0 = getBarVelocityMultiplier(0, 4, SectionType::A);
  float bar1 = getBarVelocityMultiplier(1, 4, SectionType::A);
  float bar2 = getBarVelocityMultiplier(2, 4, SectionType::A);
  float bar3 = getBarVelocityMultiplier(3, 4, SectionType::A);
  EXPECT_NEAR(bar0, 0.75f, 0.01f);
  EXPECT_NEAR(bar1, 0.833f, 0.01f);
  EXPECT_NEAR(bar2, 0.917f, 0.01f);
  EXPECT_NEAR(bar3, 1.00f, 0.01f);
  // Monotonically increasing
  EXPECT_LT(bar0, bar1);
  EXPECT_LT(bar1, bar2);
  EXPECT_LT(bar2, bar3);
}

TEST(VelocityTest, BarVelocityMultiplier4BarPhrasePatternRepeats) {
  // The 4-bar phrase pattern should repeat for longer sections
  // Bar 4 should behave like bar 0, bar 5 like bar 1, etc.
  float bar4 = getBarVelocityMultiplier(4, 8, SectionType::A);
  float bar5 = getBarVelocityMultiplier(5, 8, SectionType::A);
  float bar6 = getBarVelocityMultiplier(6, 8, SectionType::A);
  float bar7 = getBarVelocityMultiplier(7, 8, SectionType::A);
  EXPECT_NEAR(bar4, 0.75f, 0.01f);
  EXPECT_NEAR(bar5, 0.833f, 0.01f);
  EXPECT_NEAR(bar6, 0.917f, 0.01f);
  EXPECT_NEAR(bar7, 1.00f, 0.01f);
}

TEST(VelocityTest, BarVelocityMultiplierChorusCrescendo) {
  // In an 8-bar Chorus, bar 0 should have a lower multiplier than bar 7
  // due to section-level crescendo (0.88 + 0.24 * progress)
  int total_bars = 8;
  float mult_bar0 = getBarVelocityMultiplier(0, total_bars, SectionType::Chorus);
  float mult_bar7 = getBarVelocityMultiplier(7, total_bars, SectionType::Chorus);
  EXPECT_LT(mult_bar0, mult_bar7);

  // Bar 0: phrase_curve=0.75, section_curve=0.88 -> 0.75*0.88 = 0.66
  // Bar 7: phrase_curve=1.00, section_curve=0.88+0.24*(7/8) -> 1.00*1.09 = 1.09
  EXPECT_LT(mult_bar0, 0.70f);
  EXPECT_GT(mult_bar7, 1.00f);
}

TEST(VelocityTest, BarVelocityMultiplierBSectionCrescendo) {
  // In an 8-bar B section, bar 0 should be less than bar 7
  // due to pre-chorus build (0.95 + 0.05 * progress)
  int total_bars = 8;
  float mult_bar0 = getBarVelocityMultiplier(0, total_bars, SectionType::B);
  float mult_bar7 = getBarVelocityMultiplier(7, total_bars, SectionType::B);
  EXPECT_LT(mult_bar0, mult_bar7);
}

// ============================================================================
// C7: applyBarVelocityCurve Tests
// ============================================================================

TEST(VelocityTest, ApplyBarVelocityCurveChorusCrescendo) {
  // Create a track with notes at bar 0 and bar 3 within a Chorus section
  MidiTrack track;
  Section section(SectionType::Chorus);
  section.start_tick = 0;
  section.bars = 4;

  // Add notes with identical initial velocity
  uint8_t initial_vel = 100;
  track.addNote(NoteEventBuilder::create(0, 480, 60, initial_vel));                  // Bar 0
  track.addNote(NoteEventBuilder::create(3 * TICKS_PER_BAR, 480, 64, initial_vel));  // Bar 3

  applyBarVelocityCurve(track, section);

  // Bar 0 note should have lower velocity than bar 3 note due to crescendo
  EXPECT_LT(track.notes()[0].velocity, track.notes()[1].velocity);
}

TEST(VelocityTest, ApplyBarVelocityCurveModifiesVelocities) {
  // Verify that the function actually modifies velocities (not a no-op)
  MidiTrack track;
  Section section(SectionType::Chorus);
  section.start_tick = 0;
  section.bars = 8;

  uint8_t initial_vel = 100;
  track.addNote(NoteEventBuilder::create(0, 480, 60, initial_vel));  // Bar 0, should be reduced

  applyBarVelocityCurve(track, section);

  // Bar 0 in Chorus: phrase_curve=0.85, section_curve=0.92 -> ~78
  // Velocity should be noticeably reduced from initial 100
  EXPECT_LT(track.notes()[0].velocity, initial_vel);
}

TEST(VelocityTest, ApplyBarVelocityCurveIgnoresNotesOutsideSection) {
  MidiTrack track;
  Section section(SectionType::Chorus);
  section.start_tick = 4 * TICKS_PER_BAR;  // Section starts at bar 4
  section.bars = 4;

  uint8_t initial_vel = 100;
  track.addNote(
      NoteEventBuilder::create(0, 480, 60, initial_vel));  // Before section - should not change

  applyBarVelocityCurve(track, section);

  // Note outside section should remain unchanged
  EXPECT_EQ(track.notes()[0].velocity, initial_vel);
}

TEST(VelocityTest, ApplyBarVelocityCurveEmptyTrack) {
  MidiTrack track;
  Section section(SectionType::Chorus);
  section.start_tick = 0;
  section.bars = 4;

  // Should not crash on empty track
  applyBarVelocityCurve(track, section);
  EXPECT_TRUE(track.notes().empty());
}

// An outro longer than its closing decrescendo keeps the phrase curve before it.
TEST(VelocityTest, ALongOutroKeepsThePhraseCurveBeforeItsDecrescendo) {
  Section outro(SectionType::Outro);
  outro.start_tick = 0;
  outro.bars = 8;
  MidiTrack track;
  for (int bar = 0; bar < 8; ++bar) {
    track.addNote(NoteEventBuilder::create(bar * TICKS_PER_BAR, 480, 60, 100));
  }
  applyBarVelocityCurve(track, outro);
  for (int bar = 0; bar < 8; ++bar) {
    const int expected =
        bar < 4 ? static_cast<int>(100 * getBarVelocityMultiplier(bar, 8, SectionType::Outro))
                : 100;
    EXPECT_EQ(track.notes()[bar].velocity, expected) << "bar " << bar;
  }
}

// A song that ends on a chorus has no closing decrescendo, so its curve is unchanged.
TEST(VelocityTest, AChorusEndingKeepsItsPhraseCurve) {
  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 4;
  MidiTrack track;
  for (int bar = 0; bar < 4; ++bar) {
    track.addNote(NoteEventBuilder::create(bar * TICKS_PER_BAR, 480, 60, 100));
  }
  applyBarVelocityCurve(track, chorus);
  for (int bar = 0; bar < 4; ++bar) {
    EXPECT_EQ(track.notes()[bar].velocity,
              static_cast<int>(100 * getBarVelocityMultiplier(bar, 4, SectionType::Chorus)))
        << "bar " << bar;
  }
}

TEST(VelocityTest, EnergyLiftSectionEntryAvoidsPhraseHeadDip) {
  MidiTrack track;

  Section pre_chorus(SectionType::B);
  pre_chorus.start_tick = 0;
  pre_chorus.bars = 4;
  pre_chorus.energy = SectionEnergy::Low;

  Section chorus(SectionType::Chorus);
  chorus.start_tick = 4 * TICKS_PER_BAR;
  chorus.bars = 4;
  chorus.energy = SectionEnergy::High;

  uint8_t initial_vel = 100;
  track.addNote(NoteEventBuilder::create(3 * TICKS_PER_BAR, 480, 60, initial_vel));
  track.addNote(NoteEventBuilder::create(chorus.start_tick, 480, 64, initial_vel));

  std::vector<MidiTrack*> tracks = {&track};
  std::vector<Section> sections = {pre_chorus, chorus};
  applyAllBarVelocityCurves(tracks, sections);

  EXPECT_GE(track.notes()[1].velocity, track.notes()[0].velocity)
      << "A higher-energy chorus entry should not become quieter than the preceding setup bar";
}

// ============================================================================
// EmotionCurve Integration Tests (Task 3.5)
// ============================================================================

TEST(VelocityTest, CalculateVelocityCeilingLowTension) {
  // Low tension (0.0-0.3) should reduce ceiling to 80-100% of base
  uint8_t base = 100;
  uint8_t ceiling_0 = calculateVelocityCeiling(base, 0.0f);
  uint8_t ceiling_03 = calculateVelocityCeiling(base, 0.3f);

  EXPECT_LE(ceiling_0, 80);  // At tension 0.0, ceiling is ~80%
  EXPECT_LE(ceiling_03, 100);
  EXPECT_GE(ceiling_03, ceiling_0);  // Ceiling increases with tension
}

TEST(VelocityTest, CalculateVelocityCeilingMediumTension) {
  // Medium tension (0.3-0.7) should have ceiling at 100%
  uint8_t base = 100;
  uint8_t ceiling = calculateVelocityCeiling(base, 0.5f);
  EXPECT_EQ(ceiling, base);
}

TEST(VelocityTest, CalculateVelocityCeilingHighTension) {
  // High tension (0.7-1.0) allows ceiling up to 120% of base
  uint8_t base = 100;
  uint8_t ceiling_07 = calculateVelocityCeiling(base, 0.7f);
  uint8_t ceiling_10 = calculateVelocityCeiling(base, 1.0f);

  EXPECT_GE(ceiling_07, 100);
  EXPECT_GT(ceiling_10, ceiling_07);  // Ceiling increases with tension
  EXPECT_LE(ceiling_10, 127);         // Capped at MIDI max
}

// ============================================================================
// Percussion velocity ceiling
// ============================================================================

/// @brief Fill a track with one note per velocity from 1 to 127.
static MidiTrack fullVelocitySweep() {
  MidiTrack track;
  for (int v = 1; v <= 127; ++v) {
    track.addNote(NoteEventBuilder::create(v * TICKS_PER_BEAT, TICKS_PER_BEAT / 4, 36,
                                           static_cast<uint8_t>(v)));
  }
  return track;
}

TEST(VelocityTest, PercussionCeilingLeavesNothingAboveIt) {
  for (uint8_t ceiling : {80, 100, 110, 120}) {
    MidiTrack track = fullVelocitySweep();
    applyPercussionVelocityCeiling(track, ceiling);
    for (const auto& note : track.notes()) {
      EXPECT_LE(note.velocity, ceiling) << "ceiling=" << static_cast<int>(ceiling);
      EXPECT_GE(note.velocity, 1);
    }
  }
}

TEST(VelocityTest, PercussionCeilingKeepsTheQuietHalfExact) {
  // Ghost notes are a different sound, not a quieter one, so the bottom of the
  // kit must come through untouched.
  constexpr uint8_t kCeiling = 80;
  MidiTrack track = fullVelocitySweep();
  applyPercussionVelocityCeiling(track, kCeiling);

  const int knee = static_cast<int>(kCeiling * velocity::kCeilingKneeRatio);
  ASSERT_GT(knee, 40) << "the knee must sit above the ghost-note range to be meaningful";
  for (const auto& note : track.notes()) {
    int original = static_cast<int>(note.start_tick / TICKS_PER_BEAT);
    if (original <= knee) {
      EXPECT_EQ(note.velocity, original) << "a hit below the knee was moved";
    }
  }
}

TEST(VelocityTest, PercussionCeilingNeverSwapsTwoHits) {
  // The loud half is folded rather than cut, so an accent stays above the hit it
  // was already louder than. A clip cannot promise this: it collapses every
  // value above the ceiling onto one.
  for (uint8_t ceiling : {80, 100, 110, 120}) {
    MidiTrack track = fullVelocitySweep();
    applyPercussionVelocityCeiling(track, ceiling);
    const auto& notes = track.notes();
    for (size_t i = 1; i < notes.size(); ++i) {
      EXPECT_LE(notes[i - 1].velocity, notes[i].velocity)
          << "ceiling=" << static_cast<int>(ceiling) << " at index " << i;
    }
  }
}

TEST(VelocityTest, PercussionCeilingPilesFarLessOntoTheCeiling) {
  // The same input through both routes. Clipping drops every hit above the
  // ceiling onto the ceiling itself, so the loud half of the kit becomes one
  // sound; folding sends only the very top there.
  constexpr uint8_t kCeiling = 80;
  MidiTrack folded = fullVelocitySweep();
  applyPercussionVelocityCeiling(folded, kCeiling);
  MidiTrack clipped = fullVelocitySweep();
  clampTrackVelocity(clipped, kCeiling);

  auto pinned = [](const MidiTrack& t, uint8_t value) {
    size_t count = 0;
    for (const auto& note : t.notes()) count += (note.velocity == value);
    return count;
  };

  size_t folded_at_ceiling = pinned(folded, kCeiling);
  size_t clipped_at_ceiling = pinned(clipped, kCeiling);
  // Rounding lets the top handful of inputs share the ceiling; the loud half of
  // the range does not.
  EXPECT_LE(folded_at_ceiling, 3u) << "the fold piled the top of the kit onto the ceiling";
  EXPECT_GT(clipped_at_ceiling, 10 * folded_at_ceiling)
      << "the comparison is only meaningful if clipping really does pile up";
}

TEST(VelocityTest, PercussionCeilingFollowsTheDeclaredValue) {
  // The same kit through two declared ceilings. If the declared number did not
  // reach the notes the two would come out identical, which is the shape the
  // defect had: the value was declared and the kit never saw it.
  MidiTrack low = fullVelocitySweep();
  applyPercussionVelocityCeiling(low, 80);
  MidiTrack high = fullVelocitySweep();
  applyPercussionVelocityCeiling(high, 100);

  ASSERT_EQ(low.notes().size(), high.notes().size());
  int differing = 0;
  uint8_t low_peak = 0;
  uint8_t high_peak = 0;
  for (size_t i = 0; i < low.notes().size(); ++i) {
    differing += (low.notes()[i].velocity != high.notes()[i].velocity);
    low_peak = std::max(low_peak, low.notes()[i].velocity);
    high_peak = std::max(high_peak, high.notes()[i].velocity);
  }
  EXPECT_GT(differing, 0) << "the declared ceiling never reached the notes";
  EXPECT_EQ(low_peak, 80);
  EXPECT_EQ(high_peak, 100);
}

TEST(VelocityTest, PercussionCeilingIsANoOpWithoutOne) {
  MidiTrack track = fullVelocitySweep();
  MidiTrack untouched = fullVelocitySweep();
  applyPercussionVelocityCeiling(track, 127);
  ASSERT_EQ(track.notes().size(), untouched.notes().size());
  for (size_t i = 0; i < track.notes().size(); ++i) {
    EXPECT_EQ(track.notes()[i].velocity, untouched.notes()[i].velocity);
  }
}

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

TEST(VelocityTest, GetChordTonePreferenceBoost) {
  // Low resolution need should allow non-chord tones
  float boost_low = getChordTonePreferenceBoost(0.1f);
  EXPECT_FLOAT_EQ(boost_low, 0.0f);

  // High resolution need should favor chord tones
  float boost_high = getChordTonePreferenceBoost(0.9f);
  EXPECT_GT(boost_high, 0.15f);
  EXPECT_LE(boost_high, 0.3f);
}

// ============================================================================
// Micro-Dynamics Tests (Proposal D)
// ============================================================================

TEST(VelocityTest, GetBeatMicroCurve_Beat1Strongest) {
  // Beat 1 (position 0.0) should be the strongest
  // Index = (0.0 * 4) % 16 = 0 -> kCurve16[0] = 1.10f
  float beat1 = getBeatMicroCurve(0.0f);
  EXPECT_FLOAT_EQ(beat1, 1.10f);
}

TEST(VelocityTest, GetBeatMicroCurve_Beat2Weak) {
  // Beat 2 (position 1.0) should be weak
  // Index = (1.0 * 4) % 16 = 4 -> kCurve16[4] = 0.97f
  float beat2 = getBeatMicroCurve(1.0f);
  EXPECT_FLOAT_EQ(beat2, 0.97f);
}

TEST(VelocityTest, GetBeatMicroCurve_Beat3SecondaryAccent) {
  // Beat 3 (position 2.0) should be medium-strong
  // Index = (2.0 * 4) % 16 = 8 -> kCurve16[8] = 1.05f
  float beat3 = getBeatMicroCurve(2.0f);
  EXPECT_FLOAT_EQ(beat3, 1.05f);
}

TEST(VelocityTest, GetBeatMicroCurve_Beat4Weakest) {
  // Beat 4 (position 3.0) should be the weakest
  // Index = (3.0 * 4) % 16 = 12 -> kCurve16[12] = 0.94f
  float beat4 = getBeatMicroCurve(3.0f);
  EXPECT_FLOAT_EQ(beat4, 0.94f);
}

TEST(VelocityTest, GetBeatMicroCurve_WrapsCorrectly) {
  // Position 4.0 should wrap to beat 1
  // Index = (4.0 * 4) % 16 = 16 % 16 = 0 -> kCurve16[0] = 1.10f
  float beat1_wrapped = getBeatMicroCurve(4.0f);
  EXPECT_FLOAT_EQ(beat1_wrapped, 1.10f);

  // Position 5.5: index = (5.5 * 4) % 16 = 22 % 16 = 6 -> kCurve16[6] = 0.93f
  // This is the 3rd 16th of beat 2 (medium position within beat 2)
  float mid_beat2 = getBeatMicroCurve(5.5f);
  EXPECT_FLOAT_EQ(mid_beat2, 0.93f);
}

TEST(VelocityTest, ApplyBeatMicroDynamics_ModifiesVelocity) {
  MidiTrack track;

  // Add notes on each beat
  uint8_t initial_vel = 100;
  track.addNote(NoteEventBuilder::create(0, 480, 60, initial_vel));                   // Beat 1
  track.addNote(NoteEventBuilder::create(TICKS_PER_BEAT, 480, 62, initial_vel));      // Beat 2
  track.addNote(NoteEventBuilder::create(2 * TICKS_PER_BEAT, 480, 64, initial_vel));  // Beat 3
  track.addNote(NoteEventBuilder::create(3 * TICKS_PER_BEAT, 480, 65, initial_vel));  // Beat 4

  applyBeatMicroDynamics(track);

  // Beat 1 should be boosted (1.08 * 100 = 108)
  EXPECT_GT(track.notes()[0].velocity, initial_vel);

  // Beat 4 should be reduced (0.92 * 100 = 92)
  EXPECT_LT(track.notes()[3].velocity, initial_vel);
}

TEST(VelocityTest, ApplyBeatMicroDynamics_PreservesMusicalRelations) {
  MidiTrack track;

  uint8_t initial_vel = 100;
  track.addNote(NoteEventBuilder::create(0, 480, 60, initial_vel));                   // Beat 1
  track.addNote(NoteEventBuilder::create(TICKS_PER_BEAT, 480, 62, initial_vel));      // Beat 2
  track.addNote(NoteEventBuilder::create(2 * TICKS_PER_BEAT, 480, 64, initial_vel));  // Beat 3
  track.addNote(NoteEventBuilder::create(3 * TICKS_PER_BEAT, 480, 65, initial_vel));  // Beat 4

  applyBeatMicroDynamics(track);

  // Beat 1 (strongest) > Beat 3 (secondary) > Beat 2 (weak) > Beat 4 (weakest)
  EXPECT_GT(track.notes()[0].velocity, track.notes()[2].velocity);  // Beat 1 > Beat 3
  EXPECT_GT(track.notes()[2].velocity, track.notes()[1].velocity);  // Beat 3 > Beat 2
  EXPECT_GT(track.notes()[1].velocity, track.notes()[3].velocity);  // Beat 2 > Beat 4
}

TEST(VelocityTest, ApplyBeatMicroDynamics_EmptyTrack) {
  MidiTrack track;
  // Should not crash on empty track
  applyBeatMicroDynamics(track);
  EXPECT_TRUE(track.notes().empty());
}

TEST(VelocityTest, ApplyPhraseEndDecay_ReducesEndVelocity) {
  MidiTrack track;
  std::vector<Section> sections;

  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;  // One 4-bar phrase
  sections.push_back(section);

  // Add notes throughout the section
  uint8_t initial_vel = 100;
  for (int bar = 0; bar < 4; ++bar) {
    track.addNote(NoteEventBuilder::create(bar * TICKS_PER_BAR, 480, 60, initial_vel));
  }
  // Add note in the last beat (decay region)
  // For 4-bar section: phrase_end = 4*1920 = 7680, decay_start = 7680 - 480 = 7200
  // So we need a note at tick >= 7200 and < 7680
  // Place note halfway through the decay region: 7200 + 240 = 7440
  Tick decay_region_start = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  Tick decay_note_tick = decay_region_start + TICKS_PER_BEAT / 2;  // Middle of last beat
  track.addNote(NoteEventBuilder::create(decay_note_tick, 240, 60, initial_vel));

  applyPhraseEndDecay(track, sections);

  // Notes at start should be unchanged (bar 0, beat 1 = tick 0)
  EXPECT_EQ(track.notes()[0].velocity, initial_vel);

  // Note in decay region should be reduced
  // decay_factor = 1.0 - (1.0 - 0.85) * 0.5 = 1.0 - 0.075 = 0.925
  // Expected velocity ≈ 100 * 0.925 = 92-93
  EXPECT_LT(track.notes()[4].velocity, initial_vel)
      << "Decay note velocity: " << static_cast<int>(track.notes()[4].velocity) << " at tick "
      << decay_note_tick << " (decay_start=" << decay_region_start << ")";
  EXPECT_GE(track.notes()[4].velocity, 85);  // Should be around 92
}

TEST(VelocityTest, ApplyPhraseEndDecay_MultiplePhrases) {
  MidiTrack track;
  std::vector<Section> sections;

  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 8;  // Two 4-bar phrases
  sections.push_back(section);

  uint8_t initial_vel = 100;
  // Add notes at phrase ends
  track.addNote(NoteEventBuilder::create(4 * TICKS_PER_BAR - TICKS_PER_BEAT / 2, 480, 60,
                                         initial_vel));  // End of phrase 1
  track.addNote(NoteEventBuilder::create(8 * TICKS_PER_BAR - TICKS_PER_BEAT / 2, 480, 60,
                                         initial_vel));  // End of phrase 2

  applyPhraseEndDecay(track, sections);

  // Both phrase-end notes should be decayed
  EXPECT_LT(track.notes()[0].velocity, initial_vel);
  EXPECT_LT(track.notes()[1].velocity, initial_vel);
}

TEST(VelocityTest, ApplyPhraseEndDecay_EmptyTrack) {
  MidiTrack track;
  std::vector<Section> sections;

  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  // Should not crash on empty track
  applyPhraseEndDecay(track, sections);
  EXPECT_TRUE(track.notes().empty());
}

TEST(VelocityTest, ApplyPhraseEndDecay_EmptySections) {
  MidiTrack track;
  track.addNote(NoteEventBuilder::create(0, 480, 60, 100));

  std::vector<Section> sections;  // Empty

  uint8_t initial_vel = track.notes()[0].velocity;
  // Should not crash on empty sections
  applyPhraseEndDecay(track, sections);
  EXPECT_EQ(track.notes()[0].velocity, initial_vel);  // Unchanged
}

// ============================================================================
// Continuous Velocity Curve Tests
// ============================================================================

TEST(VelocityTest, BarVelocityMultiplierContinuousCurve) {
  // Test that velocity curve is continuous (no discrete jumps)
  // The curve should smoothly increase from 0.75 to 1.0 across 4 bars
  float prev_mult = 0.0f;
  for (int bar = 0; bar < 4; ++bar) {
    float mult = getBarVelocityMultiplier(bar, 8, SectionType::A);
    // Each bar should be >= previous bar (monotonically increasing within phrase)
    EXPECT_GE(mult, prev_mult) << "Bar " << bar << " should be >= bar " << (bar - 1);
    // Should be in valid range
    EXPECT_GE(mult, 0.75f) << "Bar " << bar << " multiplier too low";
    EXPECT_LE(mult, 1.0f) << "Bar " << bar << " multiplier too high";
    prev_mult = mult;
  }
}

TEST(VelocityTest, BarVelocityMultiplierRangeCheck) {
  // First bar should be near minimum (0.75)
  float bar0 = getBarVelocityMultiplier(0, 8, SectionType::A);
  EXPECT_GE(bar0, 0.75f);
  EXPECT_LE(bar0, 0.85f);

  // Last bar of phrase should be near maximum (1.0)
  float bar3 = getBarVelocityMultiplier(3, 8, SectionType::A);
  EXPECT_GE(bar3, 0.95f);
  EXPECT_LE(bar3, 1.0f);
}

// ============================================================================
// Phrase End Duration Stretch Tests
// ============================================================================

TEST(VelocityTest, ApplyPhraseEndDecay_DurationStretch) {
  MidiTrack track;
  std::vector<Section> sections;

  Section section(SectionType::A);  // Base stretch 1.05
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick initial_duration = 120;  // Ends before the phrase end, leaving room to stretch
  // Add note near end of phrase (in decay region)
  Tick decay_note_tick = 4 * TICKS_PER_BAR - TICKS_PER_BEAT / 2;
  track.addNote(NoteEventBuilder::create(decay_note_tick, initial_duration, 60, 100));

  applyPhraseEndDecay(track, sections);

  // Duration should be stretched (increased)
  EXPECT_GT(track.notes()[0].duration, initial_duration)
      << "Duration should be stretched at phrase end";
  // Stretch should be moderate (1.0x to 1.1x)
  EXPECT_LE(track.notes()[0].duration, static_cast<Tick>(initial_duration * 1.1f))
      << "Stretch should not exceed 10%";
}

TEST(VelocityTest, ApplyPhraseEndDecay_BridgeSectionStrongerStretch) {
  MidiTrack track;
  std::vector<Section> sections;

  Section section(SectionType::Bridge);  // Stronger stretch (1.08)
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick initial_duration = 120;  // Ends before the phrase end, leaving room to stretch
  Tick decay_note_tick = 4 * TICKS_PER_BAR - TICKS_PER_BEAT / 2;
  track.addNote(NoteEventBuilder::create(decay_note_tick, initial_duration, 60, 100));

  applyPhraseEndDecay(track, sections);

  // Duration should be stretched more for Bridge section
  EXPECT_GT(track.notes()[0].duration, initial_duration);
}

TEST(VelocityTest, ApplyPhraseEndDecay_StretchStaysInsidePhrase) {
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
  applyPhraseEndDecay(track, sections, 0);

  EXPECT_EQ(track.notes()[0].start_tick + track.notes()[0].duration, phrase_end);
  EXPECT_EQ(track.notes()[1].duration, 360u);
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

TEST(VelocityTest, DriveMapping_VelocityAttack) {
  // Laid-back (0) should have softer attack
  float laid_back = DriveMapping::getVelocityAttack(0);
  EXPECT_FLOAT_EQ(laid_back, 0.9f);

  // Neutral (50) should have 1.0 multiplier
  float neutral = DriveMapping::getVelocityAttack(50);
  EXPECT_FLOAT_EQ(neutral, 1.0f);

  // Aggressive (100) should have harder attack
  float aggressive = DriveMapping::getVelocityAttack(100);
  EXPECT_FLOAT_EQ(aggressive, 1.1f);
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

TEST(VelocityTest, ApplyPhraseEndDecay_DriveFeelAffectsStretch) {
  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick initial_duration = 120;  // Ends before the phrase end, leaving room to stretch
  Tick decay_note_tick = 4 * TICKS_PER_BAR - TICKS_PER_BEAT / 2;

  // Test with laid-back drive (should have longer stretch)
  MidiTrack track_laid_back;
  track_laid_back.addNote(NoteEventBuilder::create(decay_note_tick, initial_duration, 60, 100));
  applyPhraseEndDecay(track_laid_back, sections, 0);  // Laid-back

  // Test with aggressive drive (should have shorter stretch)
  MidiTrack track_aggressive;
  track_aggressive.addNote(NoteEventBuilder::create(decay_note_tick, initial_duration, 60, 100));
  applyPhraseEndDecay(track_aggressive, sections, 100);  // Aggressive

  // Laid-back should have longer duration than aggressive
  EXPECT_GT(track_laid_back.notes()[0].duration, track_aggressive.notes()[0].duration)
      << "Laid-back should have longer phrase-end duration than aggressive";
}

TEST(VelocityTest, ApplyPhraseEndDecay_DefaultDriveFeelMatchesNeutral) {
  std::vector<Section> sections;
  Section section(SectionType::A);
  section.start_tick = 0;
  section.bars = 4;
  sections.push_back(section);

  Tick initial_duration = 120;  // Ends before the phrase end, leaving room to stretch
  Tick decay_note_tick = 4 * TICKS_PER_BAR - TICKS_PER_BEAT / 2;

  // Test with default (should be neutral = 50)
  MidiTrack track_default;
  track_default.addNote(NoteEventBuilder::create(decay_note_tick, initial_duration, 60, 100));
  applyPhraseEndDecay(track_default, sections);  // Default

  // Test with explicit neutral
  MidiTrack track_neutral;
  track_neutral.addNote(NoteEventBuilder::create(decay_note_tick, initial_duration, 60, 100));
  applyPhraseEndDecay(track_neutral, sections, 50);  // Explicit neutral

  // Both should have same duration
  EXPECT_EQ(track_default.notes()[0].duration, track_neutral.notes()[0].duration)
      << "Default drive_feel should match neutral (50)";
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
// Phrase Note Velocity Curve Tests
// ============================================================================

TEST(VelocityTest, GetPhraseNoteVelocityCurve_SingleNote) {
  // Single note should return 1.0 (no curve)
  float result = getPhraseNoteVelocityCurve(0, 1, ContourType::Plateau);
  EXPECT_FLOAT_EQ(result, 1.0f);
}

TEST(VelocityTest, GetPhraseNoteVelocityCurve_StartLowerThanClimax) {
  int total = 10;

  // First note should be lower than mid-phrase note
  float first = getPhraseNoteVelocityCurve(0, total, ContourType::Plateau);
  float mid = getPhraseNoteVelocityCurve(7, total, ContourType::Plateau);  // Near 75% climax

  EXPECT_LT(first, mid) << "First note should be quieter than climax region";
}

TEST(VelocityTest, GetPhraseNoteVelocityCurve_EndLowerThanClimax) {
  int total = 10;

  // Last note should be lower than climax
  float last = getPhraseNoteVelocityCurve(9, total, ContourType::Plateau);
  float mid = getPhraseNoteVelocityCurve(7, total, ContourType::Plateau);

  EXPECT_LT(last, mid) << "Last note should be quieter than climax region";
}

TEST(VelocityTest, GetPhraseNoteVelocityCurve_PeakContourEarlierClimax) {
  int total = 10;

  // For Peak contour, climax is at 60% (progress ~0.6)
  // For Plateau contour, climax is at 75% (progress ~0.75)
  // Note 5 has progress 5/9 = 0.556, closer to Peak's climax
  float peak_at_5 = getPhraseNoteVelocityCurve(5, total, ContourType::Peak);
  float plateau_at_5 = getPhraseNoteVelocityCurve(5, total, ContourType::Plateau);

  // At progress ~0.55, Peak is near its climax while Plateau is still building
  EXPECT_GT(peak_at_5, plateau_at_5)
      << "Peak contour should be louder at position 5 (near its 60% climax)";
}

TEST(VelocityTest, GetPhraseNoteVelocityCurve_ValidRange) {
  // All values should be within reasonable range
  for (int i = 0; i < 20; ++i) {
    for (auto contour : {ContourType::Ascending, ContourType::Descending, ContourType::Peak,
                         ContourType::Valley, ContourType::Plateau}) {
      float result = getPhraseNoteVelocityCurve(i, 20, contour);
      EXPECT_GE(result, 0.85f) << "Should not go below 0.85";
      EXPECT_LE(result, 1.10f) << "Should not exceed 1.10";
    }
  }
}

TEST(VelocityTest, GetPhraseNoteVelocityCurve_CrescendoDecrescendo) {
  int total = 12;
  ContourType contour = ContourType::Plateau;  // Climax at 75%

  // Verify crescendo in first part
  float note2 = getPhraseNoteVelocityCurve(2, total, contour);
  float note4 = getPhraseNoteVelocityCurve(4, total, contour);
  float note6 = getPhraseNoteVelocityCurve(6, total, contour);

  EXPECT_LT(note2, note4) << "Should crescendo in early phrase";
  EXPECT_LT(note4, note6) << "Should continue crescendo toward climax";

  // Verify decrescendo in last part
  float note9 = getPhraseNoteVelocityCurve(9, total, contour);
  float note11 = getPhraseNoteVelocityCurve(11, total, contour);

  EXPECT_GT(note9, note11) << "Should decrescendo after climax";
}

// ============================================================================
// VocalPhysicsParams Tests
// ============================================================================

TEST(VocalPhysicsParamsTest, UltraVocaloidNoPhysics) {
  // UltraVocaloid should have no human physics (completely mechanical)
  auto params = getVocalPhysicsParams(VocalStylePreset::UltraVocaloid);
  EXPECT_FLOAT_EQ(params.timing_scale, 0.0f);
  EXPECT_FLOAT_EQ(params.breath_scale, 0.0f);
  EXPECT_FLOAT_EQ(params.pitch_bend_scale, 0.0f);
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
  EXPECT_GT(params.pitch_bend_scale, 0.0f);
  EXPECT_LT(params.pitch_bend_scale, 1.0f);
  EXPECT_TRUE(params.requires_breath);
}

TEST(VocalPhysicsParamsTest, StandardFullPhysics) {
  // Standard should have full human physics
  auto params = getVocalPhysicsParams(VocalStylePreset::Standard);
  EXPECT_FLOAT_EQ(params.timing_scale, 1.0f);
  EXPECT_FLOAT_EQ(params.breath_scale, 1.0f);
  EXPECT_FLOAT_EQ(params.pitch_bend_scale, 1.0f);
  EXPECT_TRUE(params.requires_breath);
  EXPECT_EQ(params.max_phrase_bars, 8);
}

TEST(VocalPhysicsParamsTest, BalladEnhancedPhysics) {
  // Ballad should have enhanced human physics (more expressive)
  auto params = getVocalPhysicsParams(VocalStylePreset::Ballad);
  EXPECT_GT(params.timing_scale, 1.0f);      // More timing variation
  EXPECT_GT(params.breath_scale, 1.0f);      // Longer breaths
  EXPECT_GT(params.pitch_bend_scale, 1.0f);  // More pitch expression
  EXPECT_TRUE(params.requires_breath);
  EXPECT_LT(params.max_phrase_bars, 8);  // Shorter phrases for emotional phrasing
}

TEST(VocalPhysicsParamsTest, IdolReducedPhysics) {
  // Idol should have slightly reduced physics (more agile)
  auto params = getVocalPhysicsParams(VocalStylePreset::Idol);
  EXPECT_LT(params.timing_scale, 1.0f);
  EXPECT_LT(params.breath_scale, 1.0f);
  EXPECT_LT(params.pitch_bend_scale, 1.0f);
  EXPECT_TRUE(params.requires_breath);
}

TEST(VocalPhysicsParamsTest, RockStandardTimingStrongerBend) {
  // Rock should have standard timing but stronger pitch expression
  auto params = getVocalPhysicsParams(VocalStylePreset::Rock);
  EXPECT_FLOAT_EQ(params.timing_scale, 1.0f);
  EXPECT_GT(params.pitch_bend_scale, 1.0f);  // More aggressive pitch expression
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
