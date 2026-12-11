/**
 * @file section_modifier_test.cpp
 * @brief Tests for SectionModifier system (Ochisabi, Climactic, Transitional).
 */

#include <gtest/gtest.h>

#include "core/section_types.h"

namespace midisketch {
namespace {

// ============================================================================
// getModifierProperties Tests
// ============================================================================

TEST(SectionModifierTest, ModifierPropertiesNone) {
  ModifierProperties props = getModifierProperties(SectionModifier::None);
  EXPECT_FLOAT_EQ(props.velocity_adjust, 0.0f);
  EXPECT_FLOAT_EQ(props.density_adjust, 0.0f);
  EXPECT_EQ(props.suggested_drum_role, DrumRole::Full);
  EXPECT_EQ(props.backing, BackingDensity::Normal);
}

TEST(SectionModifierTest, ModifierPropertiesOchisabi) {
  ModifierProperties props = getModifierProperties(SectionModifier::Ochisabi);
  EXPECT_FLOAT_EQ(props.velocity_adjust, -0.30f);
  EXPECT_FLOAT_EQ(props.density_adjust, -0.40f);
  EXPECT_EQ(props.suggested_drum_role, DrumRole::FXOnly);
  EXPECT_EQ(props.backing, BackingDensity::Thin);
}

TEST(SectionModifierTest, ModifierPropertiesClimactic) {
  ModifierProperties props = getModifierProperties(SectionModifier::Climactic);
  EXPECT_FLOAT_EQ(props.velocity_adjust, +0.15f);
  EXPECT_FLOAT_EQ(props.density_adjust, +0.25f);
  EXPECT_EQ(props.suggested_drum_role, DrumRole::Full);
  EXPECT_EQ(props.backing, BackingDensity::Thick);
}

TEST(SectionModifierTest, ModifierPropertiesTransitional) {
  ModifierProperties props = getModifierProperties(SectionModifier::Transitional);
  EXPECT_FLOAT_EQ(props.velocity_adjust, -0.10f);
  EXPECT_FLOAT_EQ(props.density_adjust, -0.15f);
  EXPECT_EQ(props.suggested_drum_role, DrumRole::Ambient);
  EXPECT_EQ(props.backing, BackingDensity::Normal);
}

// ============================================================================
// Section::getModifierVelocityMultiplier Tests
// ============================================================================

TEST(SectionModifierTest, ModifierMultiplierNoModifier) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::None;
  section.modifier_intensity = 100;

  EXPECT_FLOAT_EQ(section.getModifierVelocityMultiplier(), 1.0f);
}

TEST(SectionModifierTest, ModifierMultiplierOchisabi) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 100;

  EXPECT_FLOAT_EQ(section.getModifierVelocityMultiplier(), 0.70f);
}

TEST(SectionModifierTest, ModifierMultiplierClimactic) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::Climactic;
  section.modifier_intensity = 100;

  EXPECT_FLOAT_EQ(section.getModifierVelocityMultiplier(), 1.15f);
}

TEST(SectionModifierTest, ModifierMultiplierTransitional) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::Transitional;
  section.modifier_intensity = 100;

  EXPECT_FLOAT_EQ(section.getModifierVelocityMultiplier(), 0.90f);
}

TEST(SectionModifierTest, ModifierMultiplierWithHalfIntensity) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 50;  // 50% intensity

  // Ochisabi at 50% intensity: -30% * 0.5 = -15%
  EXPECT_FLOAT_EQ(section.getModifierVelocityMultiplier(), 0.85f);
}

TEST(SectionModifierTest, ModifierMultiplierWithZeroIntensity) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 0;  // 0% intensity = no effect

  EXPECT_FLOAT_EQ(section.getModifierVelocityMultiplier(), 1.0f);
}

// ============================================================================
// Section::getModifiedDensity Tests
// ============================================================================

TEST(SectionModifierTest, GetModifiedDensityNoModifier) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::None;
  section.modifier_intensity = 100;

  EXPECT_EQ(section.getModifiedDensity(100), 100);
  EXPECT_EQ(section.getModifiedDensity(80), 80);
}

TEST(SectionModifierTest, GetModifiedDensityOchisabi) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 100;

  // Ochisabi: -40% density
  // 100 * (1.0 - 0.40) = 100 * 0.60 = 60
  EXPECT_EQ(section.getModifiedDensity(100), 60);

  // 80 * 0.60 = 48
  EXPECT_EQ(section.getModifiedDensity(80), 48);
}

TEST(SectionModifierTest, GetModifiedDensityClimactic) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::Climactic;
  section.modifier_intensity = 100;

  // Climactic: +25% density
  // 80 * (1.0 + 0.25) = 80 * 1.25 = 100
  EXPECT_EQ(section.getModifiedDensity(80), 100);

  // 100 * 1.25 = 125, clamped to 100
  EXPECT_EQ(section.getModifiedDensity(100), 100);
}

TEST(SectionModifierTest, GetModifiedDensityClampedToMinimum) {
  Section section(SectionType::A);
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 100;

  // Very low input should clamp to minimum (20)
  // 30 * 0.60 = 18, but clamped to 20
  EXPECT_GE(section.getModifiedDensity(30), 20);
}

// ============================================================================
// Section::getEffectiveDrumRole Tests
// ============================================================================

TEST(SectionModifierTest, GetEffectiveDrumRoleNoModifier) {
  Section section(SectionType::A);
  section.drum_role = DrumRole::Full;
  section.modifier = SectionModifier::None;
  section.modifier_intensity = 100;

  EXPECT_EQ(section.getEffectiveDrumRole(), DrumRole::Full);
}

TEST(SectionModifierTest, GetEffectiveDrumRoleOchisabiHighIntensity) {
  Section section(SectionType::A);
  section.drum_role = DrumRole::Full;
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 100;

  // At >= 50% intensity, modifier takes over
  EXPECT_EQ(section.getEffectiveDrumRole(), DrumRole::FXOnly);
}

TEST(SectionModifierTest, GetEffectiveDrumRoleOchisabiLowIntensity) {
  Section section(SectionType::A);
  section.drum_role = DrumRole::Full;
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 40;  // < 50%

  // At < 50% intensity, base drum_role is used
  EXPECT_EQ(section.getEffectiveDrumRole(), DrumRole::Full);
}

TEST(SectionModifierTest, GetEffectiveDrumRoleTransitional) {
  Section section(SectionType::A);
  section.drum_role = DrumRole::Full;
  section.modifier = SectionModifier::Transitional;
  section.modifier_intensity = 100;

  EXPECT_EQ(section.getEffectiveDrumRole(), DrumRole::Ambient);
}

TEST(SectionModifierTest, GetEffectiveDrumRoleClimactic) {
  Section section(SectionType::A);
  section.drum_role = DrumRole::Minimal;
  section.modifier = SectionModifier::Climactic;
  section.modifier_intensity = 100;

  // Climactic always suggests Full drums
  EXPECT_EQ(section.getEffectiveDrumRole(), DrumRole::Full);
}

// ============================================================================
// Section::getEffectiveBackingDensity Tests
// ============================================================================

TEST(SectionModifierTest, GetEffectiveBackingDensityNoModifier) {
  Section section(SectionType::A);
  section.backing_density = BackingDensity::Normal;
  section.modifier = SectionModifier::None;
  section.modifier_intensity = 100;

  EXPECT_EQ(section.getEffectiveBackingDensity(), BackingDensity::Normal);
}

TEST(SectionModifierTest, GetEffectiveBackingDensityOchisabi) {
  Section section(SectionType::A);
  section.backing_density = BackingDensity::Normal;
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 100;

  EXPECT_EQ(section.getEffectiveBackingDensity(), BackingDensity::Thin);
}

TEST(SectionModifierTest, GetEffectiveBackingDensityClimactic) {
  Section section(SectionType::A);
  section.backing_density = BackingDensity::Normal;
  section.modifier = SectionModifier::Climactic;
  section.modifier_intensity = 100;

  EXPECT_EQ(section.getEffectiveBackingDensity(), BackingDensity::Thick);
}

TEST(SectionModifierTest, GetEffectiveBackingDensityLowIntensity) {
  Section section(SectionType::A);
  section.backing_density = BackingDensity::Thick;
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 40;  // < 50%

  // At < 50% intensity, base backing_density is used
  EXPECT_EQ(section.getEffectiveBackingDensity(), BackingDensity::Thick);
}

// ============================================================================
// Integration Tests (Combined Effects)
// ============================================================================

TEST(SectionModifierTest, OchisabiFullEffect) {
  Section section(SectionType::Chorus);
  section.bars = 8;
  section.density_percent = 100;
  section.drum_role = DrumRole::Full;
  section.backing_density = BackingDensity::Normal;
  section.modifier = SectionModifier::Ochisabi;
  section.modifier_intensity = 100;

  // All aspects should reflect Ochisabi
  EXPECT_EQ(section.getModifiedDensity(100), 60);  // -40%
  EXPECT_EQ(section.getEffectiveDrumRole(), DrumRole::FXOnly);
  EXPECT_EQ(section.getEffectiveBackingDensity(), BackingDensity::Thin);
}

TEST(SectionModifierTest, ClimacticFullEffect) {
  Section section(SectionType::Chorus);
  section.bars = 16;
  section.density_percent = 100;
  section.drum_role = DrumRole::Full;
  section.backing_density = BackingDensity::Normal;
  section.modifier = SectionModifier::Climactic;
  section.modifier_intensity = 100;

  // All aspects should reflect Climactic
  EXPECT_EQ(section.getModifiedDensity(100), 100);  // +25% clamped to 100
  EXPECT_EQ(section.getEffectiveDrumRole(), DrumRole::Full);
  EXPECT_EQ(section.getEffectiveBackingDensity(), BackingDensity::Thick);
}

}  // namespace
}  // namespace midisketch
