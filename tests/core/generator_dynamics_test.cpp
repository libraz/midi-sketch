/**
 * @file generator_dynamics_test.cpp
 * @brief Tests for section energy declarations and the humanize switches.
 */

#include <gtest/gtest.h>

#include "core/generator.h"
#include "core/section_properties.h"

namespace midisketch {
namespace {

TEST(GeneratorEnergyTest, SectionEnergyLevels) {
  // Energy should increase from Intro to Chorus
  auto energy = [](SectionType type) { return getSectionProperties(type).energy; };
  EXPECT_LT(energy(SectionType::Intro), energy(SectionType::A));
  EXPECT_LT(energy(SectionType::A), energy(SectionType::B));
  EXPECT_LT(energy(SectionType::B), energy(SectionType::Chorus));
}

TEST(GeneratorEnergyTest, FramingSectionsAreLowAndChorusKinArePeak) {
  for (SectionType type :
       {SectionType::Intro, SectionType::Interlude, SectionType::Outro, SectionType::Chant}) {
    EXPECT_EQ(getSectionProperties(type).energy, SectionEnergy::Low) << getSectionTypeName(type);
  }
  for (SectionType type : {SectionType::Chorus, SectionType::Drop}) {
    EXPECT_EQ(getSectionProperties(type).energy, SectionEnergy::Peak) << getSectionTypeName(type);
  }
  EXPECT_LT(getSectionProperties(SectionType::MixBreak).energy,
            getSectionProperties(SectionType::Chorus).energy);
}

// ============================================================================
// Humanize Tests
// ============================================================================

TEST(GeneratorTest, HumanizeDisabledByDefault) {
  Generator gen;
  GeneratorParams params{};
  params.structure = StructurePattern::ShortForm;
  params.mood = Mood::StraightPop;
  params.seed = 42;

  gen.generate(params);

  // Humanize is disabled by default for deterministic/predictable output
  EXPECT_FALSE(gen.getParams().humanize);
}

}  // namespace
}  // namespace midisketch
