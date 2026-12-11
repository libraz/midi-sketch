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

TEST(GeneratorTest, HumanizeTimingWithinBounds) {
  Generator gen;
  GeneratorParams params{};
  params.structure = StructurePattern::ShortForm;
  params.mood = Mood::StraightPop;
  params.seed = 42;
  params.humanize = true;
  params.humanize_timing = 1.0f;  // Maximum timing variation

  gen.generate(params);
  const auto& notes = gen.getSong().vocal().notes();

  // Ticks are unsigned, so a humanize offset that pushed a note before the song
  // start would wrap to a huge value rather than go negative. Bounding the tick
  // by the arrangement length is what catches that.
  ASSERT_FALSE(notes.empty()) << "No vocal notes to check timing on";
  const Tick song_end = gen.getSong().arrangement().totalTicks();
  for (const auto& note : notes) {
    EXPECT_LT(note.start_tick, song_end) << "Humanized note landed outside the arrangement";
  }
}

TEST(GeneratorTest, HumanizeParametersIndependent) {
  GeneratorParams params{};
  params.structure = StructurePattern::ShortForm;
  params.mood = Mood::StraightPop;
  params.seed = 42;
  params.vocal_low = 48;
  params.vocal_high = 72;
  params.humanize = true;

  // Generate with timing only
  Generator gen_timing;
  params.humanize_timing = 1.0f;
  gen_timing.generate(params);
  const auto& notes_timing = gen_timing.getSong().vocal().notes();

  // Generate without humanize for baseline
  Generator gen_base;
  params.humanize = false;
  gen_base.generate(params);
  const auto& notes_base = gen_base.getSong().vocal().notes();

  ASSERT_EQ(notes_timing.size(), notes_base.size());
}

}  // namespace
}  // namespace midisketch
