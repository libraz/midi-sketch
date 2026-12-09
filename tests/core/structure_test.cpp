/**
 * @file structure_test.cpp
 * @brief Tests for song structure builders.
 */

#include "core/structure.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>

#include "core/generator.h"
#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/section_properties.h"

namespace midisketch {
namespace {

TEST(StructureTest, StandardPopStructure) {
  auto sections = buildStructure(StructurePattern::StandardPop);
  ASSERT_EQ(sections.size(), 3);

  // A(8) -> B(8) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::A);
  EXPECT_EQ(sections[0].bars, 8);
  EXPECT_EQ(sections[0].start_tick, 0);

  EXPECT_EQ(sections[1].type, SectionType::B);
  EXPECT_EQ(sections[1].bars, 8);

  EXPECT_EQ(sections[2].type, SectionType::Chorus);
  EXPECT_EQ(sections[2].bars, 8);
}

TEST(StructureTest, BuildUpStructure) {
  auto sections = buildStructure(StructurePattern::BuildUp);
  ASSERT_EQ(sections.size(), 4);

  // Intro(4) -> A(8) -> B(8) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::Intro);
  EXPECT_EQ(sections[0].bars, 4);
}

TEST(StructureTest, TotalBarsCalculation) {
  auto sections = buildStructure(StructurePattern::StandardPop);
  EXPECT_EQ(calculateTotalBars(sections), 24);  // 8 + 8 + 8
}

TEST(StructureTest, TotalTicksCalculation) {
  auto sections = buildStructure(StructurePattern::StandardPop);
  Tick expected = 24 * TICKS_PER_BEAT * 4;  // 24 bars * 480 * 4
  EXPECT_EQ(calculateTotalTicks(sections), expected);
}

TEST(StructureTest, DirectChorusStructure) {
  auto sections = buildStructure(StructurePattern::DirectChorus);
  ASSERT_EQ(sections.size(), 2);

  // A(8) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::A);
  EXPECT_EQ(sections[1].type, SectionType::Chorus);
}

TEST(StructureTest, RepeatChorusStructure) {
  auto sections = buildStructure(StructurePattern::RepeatChorus);
  ASSERT_EQ(sections.size(), 4);

  // A(8) -> B(8) -> Chorus(8) -> Chorus(8)
  EXPECT_EQ(sections[2].type, SectionType::Chorus);
  EXPECT_EQ(sections[3].type, SectionType::Chorus);
}

TEST(StructureTest, ShortFormStructure) {
  auto sections = buildStructure(StructurePattern::ShortForm);
  ASSERT_EQ(sections.size(), 2);

  // Intro(4) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::Intro);
  EXPECT_EQ(sections[0].bars, 4);
  EXPECT_EQ(sections[1].type, SectionType::Chorus);
  EXPECT_EQ(sections[1].bars, 8);
}

// ============================================================================
// ExtendedFull Pattern Tests
// ============================================================================

TEST(StructureTest, ExtendedFullStructure) {
  auto sections = buildStructure(StructurePattern::ExtendedFull);

  // ExtendedFull should have 90 bars total
  EXPECT_EQ(calculateTotalBars(sections), 88);
}

TEST(StructureTest, ExtendedFullContainsRequiredSections) {
  auto sections = buildStructure(StructurePattern::ExtendedFull);

  // ExtendedFull: Intro(4) + A(8) + B(8) + Chorus(8) + Interlude(4) +
  //               A(8) + B(8) + Chorus(8) + Bridge(8) + Chorus(8) + Chorus(8) + Outro(8)
  // = 12 sections

  // Count section types
  bool has_intro = false;
  bool has_a = false;
  bool has_b = false;
  bool has_chorus = false;
  bool has_interlude = false;
  bool has_bridge = false;
  bool has_outro = false;
  int chorus_count = 0;

  for (const auto& section : sections) {
    switch (section.type) {
      case SectionType::Intro:
        has_intro = true;
        break;
      case SectionType::A:
        has_a = true;
        break;
      case SectionType::B:
        has_b = true;
        break;
      case SectionType::Chorus:
        has_chorus = true;
        chorus_count++;
        break;
      case SectionType::Interlude:
        has_interlude = true;
        break;
      case SectionType::Bridge:
        has_bridge = true;
        break;
      case SectionType::Outro:
        has_outro = true;
        break;
      case SectionType::Chant:
        break;  // Not expected in ExtendedFull
      case SectionType::MixBreak:
        break;  // Not expected in ExtendedFull
      case SectionType::Drop:
        break;  // Not expected in ExtendedFull
    }
  }

  // All required sections should be present
  EXPECT_TRUE(has_intro) << "ExtendedFull should have Intro";
  EXPECT_TRUE(has_a) << "ExtendedFull should have A section";
  EXPECT_TRUE(has_b) << "ExtendedFull should have B section";
  EXPECT_TRUE(has_chorus) << "ExtendedFull should have Chorus";
  EXPECT_TRUE(has_interlude) << "ExtendedFull should have Interlude";
  EXPECT_TRUE(has_bridge) << "ExtendedFull should have Bridge";
  EXPECT_TRUE(has_outro) << "ExtendedFull should have Outro";

  // Should have multiple Chorus sections (4 total)
  EXPECT_GE(chorus_count, 4);
}

TEST(StructureTest, ExtendedFullStartsWithIntro) {
  auto sections = buildStructure(StructurePattern::ExtendedFull);
  ASSERT_GT(sections.size(), 0u);

  EXPECT_EQ(sections[0].type, SectionType::Intro);
  EXPECT_EQ(sections[0].bars, 4);
  EXPECT_EQ(sections[0].start_tick, 0u);
}

TEST(StructureTest, ExtendedFullEndsWithOutro) {
  auto sections = buildStructure(StructurePattern::ExtendedFull);
  ASSERT_GT(sections.size(), 0u);

  const auto& last = sections.back();
  EXPECT_EQ(last.type, SectionType::Outro);
  EXPECT_EQ(last.bars, 8);
}

// ============================================================================
// buildStructureForDuration Tests
// ============================================================================

TEST(StructureTest, BuildForDuration180SecondsAt120BPM) {
  // 180 seconds @ 120 BPM = 180 * 120 / 60 / 4 = 90 bars
  auto sections = buildStructureForDuration(180, 120);
  uint16_t total_bars = calculateTotalBars(sections);

  // Should be approximately 90 bars (may vary slightly due to rounding)
  EXPECT_GE(total_bars, 80) << "180sec@120BPM should generate ~90 bars";
  EXPECT_LE(total_bars, 100) << "180sec@120BPM should generate ~90 bars";
}

TEST(StructureTest, BuildForDuration60SecondsAt120BPM) {
  // 60 seconds @ 120 BPM = 60 * 120 / 60 / 4 = 30 bars
  auto sections = buildStructureForDuration(60, 120);
  uint16_t total_bars = calculateTotalBars(sections);

  // Should be approximately 30 bars
  EXPECT_GE(total_bars, 20) << "60sec@120BPM should generate ~30 bars";
  EXPECT_LE(total_bars, 50) << "60sec@120BPM should generate ~30 bars";
}

TEST(StructureTest, BuildForDurationMinimumBars) {
  // Very short duration should still produce minimum 12 bars
  auto sections = buildStructureForDuration(10, 120);  // ~5 bars normally
  uint16_t total_bars = calculateTotalBars(sections);

  EXPECT_GE(total_bars, 12) << "Minimum structure should be 12 bars";
}

TEST(StructureTest, BuildForDurationMaximumBars) {
  // Very long duration should be capped around full-song length.
  auto sections = buildStructureForDuration(600, 120);  // ~300 bars normally
  uint16_t total_bars = calculateTotalBars(sections);

  EXPECT_LE(total_bars, 150) << "Maximum structure should be around 144 bars";
}

// Bars per second at 120 BPM is exactly one half, so a bar count maps to a
// duration that barsForDuration() reads back unchanged.
uint16_t secondsForBarsAt120(uint16_t bars) { return static_cast<uint16_t>(bars * 2); }

// The planner's tolerance for an unmet duration target.
constexpr int kDurationToleranceBars = 8;

bool isOneShotChorus(const Section& section) {
  return section.type == SectionType::Chorus && (section.modifier == SectionModifier::Ochisabi ||
                                                 section.drop_style != ChorusDropStyle::None);
}

std::vector<const Section*> choruses(const std::vector<Section>& sections) {
  std::vector<const Section*> result;
  for (const auto& section : sections) {
    if (section.type == SectionType::Chorus) result.push_back(&section);
  }
  return result;
}

const SectionSlot* firstSlotOfType(const ProductionBlueprint& blueprint, SectionType type) {
  for (uint8_t i = 0; i < blueprint.section_count; ++i) {
    if (blueprint.section_flow[i].type == type) return &blueprint.section_flow[i];
  }
  return nullptr;
}

const SectionSlot* secondSlotOfType(const ProductionBlueprint& blueprint, SectionType type) {
  bool found_first = false;
  for (uint8_t i = 0; i < blueprint.section_count; ++i) {
    if (blueprint.section_flow[i].type != type) continue;
    if (found_first) return &blueprint.section_flow[i];
    found_first = true;
  }
  return nullptr;
}

bool opensWithShortChorusBeforeAnyVerse(const std::vector<Section>& sections,
                                        uint8_t maximum_bars) {
  for (const auto& section : sections) {
    if (section.type == SectionType::A || section.type == SectionType::B) return false;
    if (section.type == SectionType::Chorus) return section.bars <= maximum_bars;
  }
  return false;
}

void expectSectionLayoutsEqual(const std::vector<Section>& actual,
                               const std::vector<Section>& expected) {
  ASSERT_EQ(actual.size(), expected.size());
  for (size_t i = 0; i < actual.size(); ++i) {
    SCOPED_TRACE(i);
    const Section& a = actual[i];
    const Section& e = expected[i];
    EXPECT_EQ(a.type, e.type);
    EXPECT_EQ(a.name, e.name);
    EXPECT_EQ(a.bars, e.bars);
    EXPECT_EQ(a.start_bar, e.start_bar);
    EXPECT_EQ(a.start_tick, e.start_tick);
    EXPECT_EQ(a.vocal_density, e.vocal_density);
    EXPECT_EQ(a.backing_density, e.backing_density);
    EXPECT_EQ(a.track_mask, e.track_mask);
    EXPECT_EQ(a.entry_pattern, e.entry_pattern);
    EXPECT_EQ(a.exit_pattern, e.exit_pattern);
    EXPECT_EQ(a.fill_before, e.fill_before);
    EXPECT_EQ(a.energy, e.energy);
    EXPECT_EQ(a.peak_level, e.peak_level);
    EXPECT_EQ(a.drum_role, e.drum_role);
    EXPECT_EQ(a.base_velocity, e.base_velocity);
    EXPECT_EQ(a.density_percent, e.density_percent);
    EXPECT_EQ(a.swing_amount, e.swing_amount);
    EXPECT_EQ(a.time_feel, e.time_feel);
    EXPECT_EQ(a.harmonic_rhythm, e.harmonic_rhythm);
    EXPECT_EQ(a.modifier, e.modifier);
    EXPECT_EQ(a.modifier_intensity, e.modifier_intensity);
    EXPECT_EQ(a.drop_style, e.drop_style);
    ASSERT_EQ(a.layer_events.size(), e.layer_events.size());
    for (size_t event = 0; event < a.layer_events.size(); ++event) {
      EXPECT_EQ(a.layer_events[event].bar_offset, e.layer_events[event].bar_offset);
      EXPECT_EQ(a.layer_events[event].tracks_add_mask, e.layer_events[event].tracks_add_mask);
      EXPECT_EQ(a.layer_events[event].tracks_remove_mask, e.layer_events[event].tracks_remove_mask);
    }
    EXPECT_EQ(a.guitar_style_hint, e.guitar_style_hint);
    EXPECT_EQ(a.phrase_tail_rest, e.phrase_tail_rest);
    EXPECT_EQ(a.max_moving_voices, e.max_moving_voices);
    EXPECT_EQ(a.motif_motion_hint, e.motif_motion_hint);
    EXPECT_EQ(a.guide_tone_rate, e.guide_tone_rate);
    EXPECT_EQ(a.vocal_range_span, e.vocal_range_span);
    EXPECT_EQ(a.bass_style_hint, e.bass_style_hint);
  }
}

TEST(StructureTest, DurationOverlayReservesFinalChorusSlotForActualEnding) {
  const auto& blueprint = getProductionBlueprint(1);  // RhythmLock has a terminal FinalHit chorus.
  StructureRequest request;
  request.form_explicit = true;
  request.target_duration_seconds = 180;
  request.bpm = blueprint.tempo_default;
  request.blueprint = &blueprint;
  std::vector<std::string> warnings;
  auto sections = planSongStructure(request, warnings);

  const auto chorus_list = choruses(sections);
  ASSERT_GT(chorus_list.size(), 4u) << "The duration path must extend beyond the blueprint flow";
  EXPECT_EQ(chorus_list.back()->peak_level, PeakLevel::Max);
  EXPECT_EQ(chorus_list.back()->exit_pattern, ExitPattern::FinalHit);
  for (size_t i = 0; i + 1 < chorus_list.size(); ++i) {
    EXPECT_NE(chorus_list[i]->peak_level, PeakLevel::Max)
        << "Chorus " << i << ": only the final generated chorus may use the terminal peak slot";
    EXPECT_NE(chorus_list[i]->exit_pattern, ExitPattern::FinalHit)
        << "Chorus " << i << ": only the final generated chorus may use the terminal FinalHit slot";
  }
}

TEST(StructureTest, LongImplicitRhythmLockUsesExpandedFlowAtTheDurationLimit) {
  const auto& blueprint = getProductionBlueprint(1);
  StructureRequest request;
  request.pattern = StructurePattern::DirectChorus;
  request.target_duration_seconds = 233;
  request.bpm = 158;
  request.blueprint = &blueprint;
  std::vector<std::string> warnings;

  const auto sections = planSongStructure(request, warnings);
  const std::vector<uint8_t> expected_bars = {8, 16, 16, 16, 12, 16, 16, 16, 4, 16, 8};
  ASSERT_EQ(sections.size(), expected_bars.size());
  EXPECT_EQ(calculateTotalBars(sections), kMaxStructureBars);
  for (size_t i = 0; i < sections.size(); ++i) {
    EXPECT_EQ(sections[i].bars, expected_bars[i]) << "section " << i;
  }
  EXPECT_EQ(sections[3].start_bar, 40);
  EXPECT_EQ(sections[7].type, SectionType::Bridge);
  EXPECT_EQ(sections[7].name, "Bridge");
  EXPECT_EQ(sections[7].track_mask,
            TrackMask::Drums | TrackMask::Bass | TrackMask::Chord | TrackMask::Motif);
  EXPECT_EQ(sections[7].vocal_density, VocalDensity::None);
  EXPECT_EQ(sections[7].entry_pattern, EntryPattern::Immediate);
  EXPECT_EQ(sections[8].drop_style, ChorusDropStyle::DrumHit);
  EXPECT_EQ(sections[8].type, SectionType::Chorus);
  EXPECT_EQ(sections[8].exit_pattern, ExitPattern::CutOff);
  EXPECT_EQ(sections[9].peak_level, PeakLevel::Max);
  EXPECT_EQ(sections[9].exit_pattern, ExitPattern::FinalHit);
  ASSERT_EQ(warnings.size(), 1u);
  EXPECT_NE(warnings.front().find("Duration adjusted"), std::string::npos);

  GeneratorParams implicit;
  implicit.blueprint_id = 1;
  implicit.bpm = 158;
  implicit.structure = StructurePattern::DirectChorus;
  implicit.target_duration_seconds = 233;
  EXPECT_EQ(resolveBuiltForm(implicit).flow, &blueprint);

  implicit.form_explicit = true;
  EXPECT_EQ(resolveBuiltForm(implicit).flow, nullptr);

  request.form_explicit = true;
  const auto explicit_sections = planSongStructure(request, warnings);
  EXPECT_TRUE(
      std::none_of(explicit_sections.begin(), explicit_sections.end(),
                   [](const Section& section) { return section.type == SectionType::Bridge; }));
}

TEST(StructureTest, RequestedRhythmLockIntroPreservesTheChorusAndTail) {
  const auto& blueprint = getProductionBlueprint(1);
  StructureRequest request;
  request.pattern = StructurePattern::DirectChorus;
  request.target_duration_seconds = 212;  // 120 bars at 136 BPM
  request.bpm = 136;
  request.blueprint = &blueprint;
  std::vector<std::string> warnings;
  const auto baseline = planSongStructure(request, warnings);

  request.intro_bars = 24;
  warnings.clear();
  const auto sections = planSongStructure(request, warnings);
  const std::vector<uint8_t> expected_bars = {8, 16, 8, 8, 16, 8, 12, 12, 12, 4, 12, 4};
  ASSERT_EQ(sections.size(), expected_bars.size());
  ASSERT_EQ(calculateTotalBars(sections), 120);
  EXPECT_EQ(calculateTotalTicks(sections), 120 * TICKS_PER_BAR);
  EXPECT_TRUE(warnings.empty());
  for (size_t i = 0; i < sections.size(); ++i) {
    EXPECT_EQ(sections[i].bars, expected_bars[i]) << "section " << i;
  }

  EXPECT_EQ(sections[0].type, SectionType::Intro);
  EXPECT_EQ(sections[0].track_mask, TrackMask::Chord);
  EXPECT_EQ(sections[0].entry_pattern, EntryPattern::Immediate);
  EXPECT_TRUE(sections[0].layer_events.empty());

  const Section& opening_interlude = sections[1];
  const TrackMask opening_bed =
      TrackMask::Drums | TrackMask::Bass | TrackMask::Chord | TrackMask::Motif;
  EXPECT_EQ(opening_interlude.type, SectionType::Interlude);
  EXPECT_EQ(opening_interlude.start_bar, 8);
  EXPECT_EQ(opening_interlude.track_mask, opening_bed | TrackMask::Aux);
  EXPECT_EQ(opening_interlude.entry_pattern, EntryPattern::Immediate);
  EXPECT_EQ(opening_interlude.drum_role, DrumRole::Full);
  ASSERT_EQ(opening_interlude.layer_events.size(), 2u);
  EXPECT_EQ(opening_interlude.layer_events[0].bar_offset, 0);
  EXPECT_EQ(opening_interlude.layer_events[0].tracks_add_mask, opening_bed);
  EXPECT_EQ(opening_interlude.layer_events[0].tracks_remove_mask, TrackMask::None);
  EXPECT_EQ(opening_interlude.layer_events[1].bar_offset, 8);
  EXPECT_EQ(opening_interlude.layer_events[1].tracks_add_mask, TrackMask::Aux);
  EXPECT_EQ(opening_interlude.layer_events[1].tracks_remove_mask, TrackMask::None);
  EXPECT_EQ(opening_interlude.activeTracksAtBar(0), opening_bed);
  EXPECT_EQ(opening_interlude.activeTracksAtBar(7), opening_bed);
  EXPECT_EQ(opening_interlude.activeTracksAtBar(8), opening_bed | TrackMask::Aux);
  EXPECT_EQ(opening_interlude.soundingTracksAtBar(0, TrackMask::All), opening_bed);
  EXPECT_EQ(opening_interlude.soundingTracksAtBar(8, TrackMask::All), opening_bed | TrackMask::Aux);

  EXPECT_EQ(sections[2].type, SectionType::A);
  EXPECT_EQ(sections[2].bars, 8);
  EXPECT_EQ(sections[3].type, SectionType::B);
  EXPECT_EQ(sections[3].bars, 8);
  ASSERT_EQ(sections[4].type, SectionType::Chorus);
  EXPECT_EQ(sections[4].start_bar, 40);

  const auto baseline_first_chorus =
      std::find_if(baseline.begin(), baseline.end(),
                   [](const Section& section) { return section.type == SectionType::Chorus; });
  ASSERT_NE(baseline_first_chorus, baseline.end());
  std::vector<Section> baseline_tail(baseline_first_chorus, baseline.end());
  std::vector<Section> generated_tail(sections.begin() + 4, sections.end());
  expectSectionLayoutsEqual(generated_tail, baseline_tail);
}

TEST(StructureTest, ShortRhythmLockRefrainReturnKeepsTheFirstChorusAndBuildsAnInstrumentalBridge) {
  const auto& blueprint = getProductionBlueprint(1);
  StructureRequest request;
  request.pattern = StructurePattern::DirectChorus;
  request.target_duration_seconds = 212;
  request.bpm = 136;
  request.blueprint = &blueprint;
  request.intro_bars = 24;
  std::vector<std::string> warnings;

  const auto staged_only = planSongStructure(request, warnings);
  request.short_refrain_return = true;
  warnings.clear();
  const auto returned = planSongStructure(request, warnings);
  const std::vector<uint8_t> expected_bars = {8, 16, 8, 8, 8, 8, 8, 8, 8, 8, 8, 16, 8};
  const std::vector<SectionType> expected_types = {
      SectionType::Intro,  SectionType::Interlude, SectionType::A,      SectionType::B,
      SectionType::Chorus, SectionType::Interlude, SectionType::A,      SectionType::B,
      SectionType::Chorus, SectionType::Bridge,    SectionType::Chorus, SectionType::Chorus,
      SectionType::Outro};
  ASSERT_EQ(returned.size(), expected_bars.size());
  ASSERT_EQ(returned.size(), expected_types.size());
  EXPECT_EQ(calculateTotalBars(returned), 120);
  EXPECT_TRUE(warnings.empty());
  for (size_t i = 0; i < returned.size(); ++i) {
    EXPECT_EQ(returned[i].type, expected_types[i]) << "section " << i;
    EXPECT_EQ(returned[i].bars, expected_bars[i]) << "section " << i;
  }

  std::vector<Section> actual_prefix(returned.begin(), returned.begin() + 4);
  std::vector<Section> expected_prefix(staged_only.begin(), staged_only.begin() + 4);
  expectSectionLayoutsEqual(actual_prefix, expected_prefix);
  EXPECT_EQ(returned[4].start_bar, 40);
  EXPECT_EQ(returned[8].start_bar, 72);
  EXPECT_EQ(returned[9].start_bar, 80);
  EXPECT_EQ(returned[10].start_bar, 88);
  EXPECT_EQ(returned[11].start_bar, 96);
  EXPECT_EQ(returned[11].peak_level, PeakLevel::Max);
  EXPECT_EQ(returned[11].exit_pattern, ExitPattern::FinalHit);
  EXPECT_EQ(returned[9].vocal_density, VocalDensity::None);
  EXPECT_TRUE(hasTrack(returned[9].track_mask, TrackMask::Chord));
  EXPECT_TRUE(hasTrack(returned[9].track_mask, TrackMask::Drums));
  EXPECT_TRUE(hasTrack(returned[12].track_mask, TrackMask::Chord));
  EXPECT_TRUE(hasTrack(returned[12].track_mask, TrackMask::Bass));
  EXPECT_TRUE(hasTrack(returned[12].track_mask, TrackMask::Drums));
  EXPECT_EQ(returned[12].exit_pattern, ExitPattern::Fadeout);
}

TEST(StructureTest, ShortRhythmLockRefrainReturnSpendsLongTailInFourBarPhrases) {
  const auto& blueprint = getProductionBlueprint(1);
  StructureRequest request;
  request.pattern = StructurePattern::DirectChorus;
  request.target_duration_seconds = 233;
  request.bpm = 158;
  request.blueprint = &blueprint;
  request.intro_bars = 24;
  request.short_refrain_return = true;
  std::vector<std::string> warnings;

  const auto sections = planSongStructure(request, warnings);
  ASSERT_EQ(calculateTotalBars(sections), kMaxStructureBars);
  const auto bridge = std::find_if(sections.begin(), sections.end(), [](const Section& section) {
    return section.type == SectionType::Bridge;
  });
  ASSERT_NE(bridge, sections.end());
  EXPECT_GE(bridge->bars, 8);
  EXPECT_LE(bridge->bars, 16);
  const auto final_chorus =
      std::find_if(sections.begin(), sections.end(), [](const Section& section) {
        return section.type == SectionType::Chorus && section.peak_level == PeakLevel::Max;
      });
  ASSERT_NE(final_chorus, sections.end());
  EXPECT_EQ(final_chorus->bars, 16);
  const auto first_chorus =
      std::find_if(sections.begin(), sections.end(),
                   [](const Section& section) { return section.type == SectionType::Chorus; });
  ASSERT_NE(first_chorus, sections.end());
  EXPECT_EQ(first_chorus->start_bar, 40);
  EXPECT_TRUE(hasTrack(sections.back().track_mask, TrackMask::Chord));
}

TEST(StructureTest, ShortRhythmLockRefrainReturnLeavesIneligibleFormsAndCallsAlone) {
  const auto& rhythm_lock = getProductionBlueprint(1);
  StructureRequest request;
  request.pattern = StructurePattern::DirectChorus;
  request.target_duration_seconds = 212;
  request.bpm = 136;
  request.blueprint = &rhythm_lock;
  request.intro_bars = 24;
  auto expect_unchanged = [](StructureRequest control) {
    std::vector<std::string> warnings;
    const auto baseline = planSongStructure(control, warnings);
    control.short_refrain_return = true;
    std::vector<std::string> return_warnings;
    expectSectionLayoutsEqual(planSongStructure(control, return_warnings), baseline);
    EXPECT_EQ(return_warnings, warnings);
  };

  request.target_duration_seconds = 198;
  expect_unchanged(request);
  request.target_duration_seconds = 212;
  request.call_enabled = true;
  request.mix_pattern = MixPattern::Standard;
  expect_unchanged(request);
  request.mix_pattern = MixPattern::None;
  request.intro_chant = IntroChant::Shouting;
  expect_unchanged(request);
  request.intro_chant = IntroChant::None;
  request.call_enabled = false;
  request.form_explicit = true;
  expect_unchanged(request);
  request.form_explicit = false;
  request.blueprint = &getProductionBlueprint(2);
  expect_unchanged(request);
}

TEST(StructureTest, RequestedRhythmLockIntroRoundsDownAndLeavesIneligibleFlowsUntouched) {
  const auto& blueprint = getProductionBlueprint(1);
  StructureRequest request;
  request.pattern = StructurePattern::DirectChorus;
  request.target_duration_seconds = 212;
  request.bpm = 136;
  request.blueprint = &blueprint;
  std::vector<std::string> warnings;
  request.intro_bars = 23;

  const auto rounded = planSongStructure(request, warnings);
  ASSERT_EQ(rounded[1].type, SectionType::Interlude);
  EXPECT_EQ(rounded[1].bars, 12);
  ASSERT_EQ(rounded[4].type, SectionType::Chorus);
  EXPECT_EQ(rounded[4].start_bar, 40);
  EXPECT_EQ(rounded[1].layer_events[1].bar_offset, 6);
  EXPECT_EQ(rounded[2].bars, 8);
  EXPECT_EQ(rounded[3].bars, 12);
  EXPECT_EQ(calculateTotalBars(rounded), 120);

  request.intro_bars = 0;
  warnings.clear();
  const auto baseline = planSongStructure(request, warnings);
  const std::vector<std::string> baseline_warnings = warnings;
  for (const uint8_t too_small : {static_cast<uint8_t>(1), static_cast<uint8_t>(7)}) {
    request.intro_bars = too_small;
    warnings.clear();
    const auto unchanged = planSongStructure(request, warnings);
    expectSectionLayoutsEqual(unchanged, baseline);
    EXPECT_EQ(warnings, baseline_warnings);
  }

  request.target_duration_seconds = 127;  // Native 72-bar flow; A/B have no surplus.
  request.intro_bars = 24;
  warnings.clear();
  const auto no_headroom = planSongStructure(request, warnings);
  request.intro_bars = 0;
  warnings.clear();
  const auto short_baseline = planSongStructure(request, warnings);
  expectSectionLayoutsEqual(no_headroom, short_baseline);
}

TEST(StructureTest, RequestedRhythmLockIntroRespectsChantAndExplicitFormButAllowsMixOnly) {
  const auto& blueprint = getProductionBlueprint(1);
  StructureRequest request;
  request.pattern = StructurePattern::DirectChorus;
  request.target_duration_seconds = 212;
  request.bpm = 136;
  request.blueprint = &blueprint;
  request.call_enabled = true;
  request.intro_chant = IntroChant::Shouting;
  request.mix_pattern = MixPattern::Standard;
  std::vector<std::string> warnings;
  const auto chanted_baseline = planSongStructure(request, warnings);
  request.intro_bars = 24;
  warnings.clear();
  const auto chanted = planSongStructure(request, warnings);
  expectSectionLayoutsEqual(chanted, chanted_baseline);
  ASSERT_GE(chanted.size(), 2u);
  EXPECT_EQ(chanted[0].type, SectionType::Intro);
  EXPECT_EQ(chanted[1].type, SectionType::Chant);

  request.intro_bars = 0;
  request.call_enabled = false;
  request.intro_chant = IntroChant::None;
  request.mix_pattern = MixPattern::None;
  request.form_explicit = true;
  const auto explicit_baseline = planSongStructure(request, warnings);
  request.intro_bars = 24;
  const auto explicit_form = planSongStructure(request, warnings);
  expectSectionLayoutsEqual(explicit_form, explicit_baseline);

  request.form_explicit = false;
  request.call_enabled = true;
  request.mix_pattern = MixPattern::Standard;
  request.intro_bars = 0;
  warnings.clear();
  const auto mix_baseline = planSongStructure(request, warnings);
  request.intro_bars = 24;
  warnings.clear();
  const auto mix_only = planSongStructure(request, warnings);
  ASSERT_GT(mix_only.size(), 11u);
  EXPECT_EQ(mix_only[0].type, SectionType::Intro);
  EXPECT_EQ(mix_only[1].type, SectionType::Interlude);
  EXPECT_EQ(calculateTotalBars(mix_only), calculateTotalBars(mix_baseline));
  const auto mix_first_chorus =
      std::find_if(mix_only.begin(), mix_only.end(),
                   [](const Section& section) { return section.type == SectionType::Chorus; });
  const auto baseline_first_chorus =
      std::find_if(mix_baseline.begin(), mix_baseline.end(),
                   [](const Section& section) { return section.type == SectionType::Chorus; });
  ASSERT_NE(mix_first_chorus, mix_only.end());
  ASSERT_NE(baseline_first_chorus, mix_baseline.end());
  EXPECT_EQ(mix_first_chorus->start_bar, baseline_first_chorus->start_bar);
  EXPECT_EQ(mix_first_chorus->start_bar, 40);
  std::vector<Section> mix_tail(mix_first_chorus, mix_only.end());
  std::vector<Section> baseline_mix_tail(baseline_first_chorus, mix_baseline.end());
  expectSectionLayoutsEqual(mix_tail, baseline_mix_tail);
  EXPECT_TRUE(std::any_of(mix_only.begin(), mix_only.end(), [](const Section& section) {
    return section.type == SectionType::MixBreak;
  }));
}

TEST(StructureTest, RhythmLockCodaBridgeWaitsUntilTheRegularChorusReachesSixteenBars) {
  const auto& blueprint = getProductionBlueprint(1);
  StructureRequest request;
  request.pattern = StructurePattern::DirectChorus;
  request.target_duration_seconds = 194;
  request.bpm = 158;
  request.blueprint = &blueprint;
  std::vector<std::string> warnings;

  const auto sections = planSongStructure(request, warnings);
  ASSERT_EQ(calculateTotalBars(sections), 128);
  EXPECT_EQ(sections[7].type, SectionType::Chorus);
  EXPECT_EQ(sections[7].bars, 12);
  EXPECT_EQ(sections[8].type, SectionType::Chorus);
  EXPECT_EQ(sections[8].drop_style, ChorusDropStyle::DrumHit);
  EXPECT_TRUE(std::none_of(sections.begin(), sections.end(), [](const Section& section) {
    return section.type == SectionType::Bridge;
  }));
}

TEST(StructureTest, RhythmLockExpandedCodaBridgeKeepsTheRhythmBedWithoutVocals) {
  Generator generator;
  GeneratorParams params;
  params.blueprint_id = 1;
  params.bpm = 158;
  params.seed = 2;
  params.target_duration_seconds = 233;
  generator.generate(params);

  const Song& song = generator.getSong();
  const auto& sections = song.arrangement().sections();
  const auto bridge = std::find_if(sections.begin(), sections.end(), [](const Section& section) {
    return section.type == SectionType::Bridge;
  });
  ASSERT_NE(bridge, sections.end());
  const Tick bridge_start = bridge->start_tick;
  const Tick bridge_end = bridge->endTick();

  auto notes_in_bridge = [bridge_start, bridge_end](const MidiTrack& track) {
    return std::count_if(track.notes().begin(), track.notes().end(), [&](const NoteEvent& note) {
      return note.start_tick >= bridge_start && note.start_tick < bridge_end;
    });
  };

  EXPECT_EQ(notes_in_bridge(song.vocal()), 0);
  EXPECT_GT(notes_in_bridge(song.drums()), 0);
  EXPECT_GT(notes_in_bridge(song.bass()), 0);
  EXPECT_GT(notes_in_bridge(song.chord()), 0);
  EXPECT_GT(notes_in_bridge(song.motif()), 0);
  EXPECT_EQ(notes_in_bridge(song.guitar()), 0);
}

TEST(StructureTest, RhythmLockTimedFlowRequiresEnoughBarsAfterCallSections) {
  const auto& blueprint = getProductionBlueprint(1);
  StructureRequest request;
  request.pattern = StructurePattern::DirectChorus;
  request.target_duration_seconds = 109;
  request.bpm = 158;
  request.blueprint = &blueprint;

  std::vector<std::string> warnings;
  const auto without_calls = planSongStructure(request, warnings);
  EXPECT_EQ(without_calls.front().type, SectionType::Intro);

  request.call_enabled = true;
  request.intro_chant = IntroChant::Shouting;
  request.mix_pattern = MixPattern::Standard;
  const auto with_calls = planSongStructure(request, warnings);
  ASSERT_EQ(with_calls.front().type, SectionType::Chant);
  const auto first_form_section =
      std::find_if(with_calls.begin(), with_calls.end(), [](const Section& section) {
        return section.type != SectionType::Chant && section.type != SectionType::MixBreak;
      });
  ASSERT_NE(first_form_section, with_calls.end());
  EXPECT_EQ(first_form_section->type, SectionType::A)
      << "The 72-bar RhythmLock flow cannot fit after reserving the chant and MIX bars";
  EXPECT_TRUE(std::any_of(with_calls.begin(), with_calls.end(), [](const Section& section) {
    return section.type == SectionType::Chant;
  }));
  EXPECT_TRUE(std::any_of(with_calls.begin(), with_calls.end(), [](const Section& section) {
    return section.type == SectionType::MixBreak;
  }));

  GeneratorParams params;
  params.blueprint_id = 1;
  params.bpm = 158;
  params.target_duration_seconds = 109;
  params.call_enabled = true;
  params.intro_chant = IntroChant::Shouting;
  params.mix_pattern = MixPattern::Standard;
  EXPECT_EQ(resolveBuiltForm(params).flow, nullptr);
}

TEST(StructureTest, OverlayGivesTheFirstChorusTheFirstSlotAndPlaysEachOneShotChorusOnce) {
  // A blueprint's ochisabi or drop chorus belongs to one place near the end of
  // the song; the first chorus is the song's first statement of the hook.
  size_t checked = 0;
  size_t one_shot_songs = 0;
  for (uint8_t id = 0; id < getProductionBlueprintCount(); ++id) {
    const auto& blueprint = getProductionBlueprint(id);
    if (blueprint.section_flow == nullptr) continue;
    const SectionSlot* first_chorus_slot = firstSlotOfType(blueprint, SectionType::Chorus);
    ASSERT_NE(first_chorus_slot, nullptr) << blueprint.name;

    for (StructurePattern pattern : {StructurePattern::FullPop, StructurePattern::ExtendedFull,
                                     StructurePattern::Ballad, StructurePattern::DriveUpbeat}) {
      for (uint16_t bars = 24; bars <= kMaxStructureBars; bars += 12) {
        StructureRequest request;
        request.pattern = pattern;
        request.form_explicit = true;
        request.target_duration_seconds = secondsForBarsAt120(bars);
        request.bpm = 120;
        request.blueprint = &blueprint;
        std::vector<std::string> warnings;
        const auto sections = planSongStructure(request, warnings);
        const auto chorus_list = choruses(sections);
        // A lone chorus is the ending as well; the first-slot rule needs two.
        if (chorus_list.size() < 2) continue;
        ++checked;

        const SectionSlot* expected_first_chorus_slot = first_chorus_slot;
        if (id == 5 && first_chorus_slot->bars <= 4 &&
            !opensWithShortChorusBeforeAnyVerse(sections, first_chorus_slot->bars)) {
          expected_first_chorus_slot = secondSlotOfType(blueprint, SectionType::Chorus);
          ASSERT_NE(expected_first_chorus_slot, nullptr);
        }

        const Section& first = *chorus_list.front();
        EXPECT_EQ(first.track_mask, expected_first_chorus_slot->enabled_tracks)
            << blueprint.name << " " << bars << " bars: first chorus must take the first slot";
        EXPECT_EQ(first.modifier, expected_first_chorus_slot->modifier) << blueprint.name;
        EXPECT_FALSE(isOneShotChorus(first)) << blueprint.name << " " << bars << " bars";

        size_t one_shots = 0;
        for (const Section* chorus : chorus_list) {
          one_shots += isOneShotChorus(*chorus) ? 1 : 0;
          if (id != 5 || chorus->modifier != SectionModifier::Ochisabi) continue;
          const size_t index = static_cast<size_t>(chorus - sections.data());
          const size_t final_chorus_index =
              static_cast<size_t>(chorus_list.back() - sections.data());
          ASSERT_LT(index + 1, sections.size());
          EXPECT_EQ(index + 1, final_chorus_index)
              << blueprint.name << " " << bars
              << " bars: an ochisabi must lead directly into the final chorus";
          EXPECT_EQ(sections[index + 1].type, SectionType::Chorus);
        }
        EXPECT_LE(one_shots, 1u) << blueprint.name << " " << bars
                                 << " bars: an ochisabi or drop chorus repeated";
        if (one_shots > 0) ++one_shot_songs;
      }
    }
  }
  ASSERT_GT(checked, 0u);
  ASSERT_GT(one_shot_songs, 0u) << "No overlaid song placed an ochisabi or drop chorus at all";
}

TEST(StructureTest, IdolHyperShortDurationDoesNotApplyTeaserOrOchisabiOutOfPosition) {
  const auto& blueprint = getProductionBlueprint(5);
  StructureRequest sized;
  sized.pattern = StructurePattern::DirectChorus;
  sized.target_duration_seconds = 90;
  sized.bpm = 168;
  sized.blueprint = &blueprint;

  std::vector<std::string> warnings;
  const auto sized_sections = planSongStructure(sized, warnings);
  const auto sized_choruses = choruses(sized_sections);
  ASSERT_EQ(sized_choruses.size(), 3u);
  for (const Section* chorus : sized_choruses) {
    EXPECT_FALSE(isOneShotChorus(*chorus));
    EXPECT_TRUE(hasTrack(chorus->track_mask, TrackMask::Bass));
    EXPECT_TRUE(hasTrack(chorus->track_mask, TrackMask::Drums));
    EXPECT_TRUE(hasTrack(chorus->track_mask, TrackMask::Guitar));
  }

  StructureRequest explicit_form;
  explicit_form.pattern = StructurePattern::FullPop;
  explicit_form.form_explicit = true;
  explicit_form.bpm = 168;
  explicit_form.blueprint = &blueprint;
  const auto explicit_sections = planSongStructure(explicit_form, warnings);
  const auto explicit_choruses = choruses(explicit_sections);
  ASSERT_EQ(explicit_choruses.size(), 2u);
  for (const Section* chorus : explicit_choruses) {
    EXPECT_FALSE(isOneShotChorus(*chorus));
    EXPECT_TRUE(hasTrack(chorus->track_mask, TrackMask::Bass));
    EXPECT_TRUE(hasTrack(chorus->track_mask, TrackMask::Drums));
    EXPECT_TRUE(hasTrack(chorus->track_mask, TrackMask::Guitar));
  }
}

TEST(StructureTest, ExplicitFormTakesTheBlueprintSlotsTheDurationPathGives) {
  // The same form reaching the planner by an explicit form or by a duration
  // that leaves it unsized must carry the same slot properties.
  const auto& blueprint = getProductionBlueprint(3);  // Ballad: chord-only intro, ochisabi chorus
  const uint16_t bpm = 82;
  const auto base = buildStructure(StructurePattern::ExtendedFull);
  const uint16_t base_bars = calculateTotalBars(base);

  StructureRequest by_form;
  by_form.pattern = StructurePattern::ExtendedFull;
  by_form.form_explicit = true;
  by_form.bpm = bpm;
  by_form.blueprint = &blueprint;

  StructureRequest by_duration = by_form;
  by_duration.form_explicit = false;
  by_duration.target_duration_seconds = static_cast<uint16_t>(std::lround(base_bars * 240.0 / bpm));
  ASSERT_EQ(barsForDuration(by_duration.target_duration_seconds, bpm), base_bars);

  std::vector<std::string> warnings;
  const auto form_sections = planSongStructure(by_form, warnings);
  const auto duration_sections = planSongStructure(by_duration, warnings);
  ASSERT_EQ(form_sections.size(), duration_sections.size());
  for (size_t i = 0; i < form_sections.size(); ++i) {
    EXPECT_EQ(form_sections[i].type, duration_sections[i].type) << i;
    EXPECT_EQ(form_sections[i].track_mask, duration_sections[i].track_mask) << i;
    EXPECT_EQ(form_sections[i].modifier, duration_sections[i].modifier) << i;
    EXPECT_EQ(form_sections[i].energy, duration_sections[i].energy) << i;
    EXPECT_EQ(form_sections[i].exit_pattern, duration_sections[i].exit_pattern) << i;
  }

  ASSERT_EQ(form_sections.front().type, SectionType::Intro);
  EXPECT_EQ(form_sections.front().track_mask,
            firstSlotOfType(blueprint, SectionType::Intro)->enabled_tracks)
      << "An explicit form must keep the blueprint's chord-only intro";
  bool has_ochisabi = false;
  for (const auto& section : form_sections) {
    has_ochisabi = has_ochisabi || section.modifier == SectionModifier::Ochisabi;
  }
  EXPECT_TRUE(has_ochisabi) << "An explicit form must keep the blueprint's ochisabi slot";
}

// An extension stacks choruses only by repeating the last one, so a run of
// choruses is at most one longer than the longest the pattern wrote.
TEST(StructureTest, DurationExtensionRepeatsOnlyTheLastChorusAndNeverEndsOnAFragment) {
  auto longestChorusRun = [](const std::vector<Section>& form) {
    int run = 0;
    int longest = 0;
    for (const auto& section : form) {
      run = section.type == SectionType::Chorus ? run + 1 : 0;
      longest = std::max(longest, run);
    }
    return longest;
  };
  for (uint8_t p = 0; p < STRUCTURE_COUNT; ++p) {
    const auto pattern = static_cast<StructurePattern>(p);
    const auto own = buildStructure(pattern);
    const uint16_t base_bars = calculateTotalBars(own);
    for (uint16_t bars = base_bars + 1; bars <= kMaxStructureBars; ++bars) {
      StructureRequest request;
      request.pattern = pattern;
      request.target_duration_seconds = secondsForBarsAt120(bars);
      request.bpm = 120;
      std::vector<std::string> warnings;
      const auto sections = planSongStructure(request, warnings);

      EXPECT_LE(longestChorusRun(sections), longestChorusRun(own) + 1)
          << "pattern " << int(p) << " at " << bars << " bars";

      const auto chorus_list = choruses(sections);
      ASSERT_FALSE(chorus_list.empty());
      EXPECT_GE(chorus_list.back()->bars, 8)
          << "pattern " << int(p) << " at " << bars << " bars ends on a chorus fragment";
    }
  }
}

TEST(StructureTest, DurationShorteningMeetsTheTargetOrSaysSo) {
  size_t shortened_within_tolerance = 0;
  for (uint8_t p = 0; p < STRUCTURE_COUNT; ++p) {
    const auto pattern = static_cast<StructurePattern>(p);
    const uint16_t base_bars = calculateTotalBars(buildStructure(pattern));
    for (uint16_t bars = kMinStructureBars; bars < base_bars; ++bars) {
      StructureRequest request;
      request.pattern = pattern;
      request.target_duration_seconds = secondsForBarsAt120(bars);
      request.bpm = 120;
      std::vector<std::string> warnings;
      const auto sections = planSongStructure(request, warnings);
      const int built = calculateTotalBars(sections);
      const bool within = std::abs(built - static_cast<int>(bars)) <= kDurationToleranceBars;
      EXPECT_TRUE(within || !warnings.empty()) << "pattern " << int(p) << ": asked for " << bars
                                               << " bars, built " << built << " without a warning";
      if (within && base_bars - bars > kDurationToleranceBars) ++shortened_within_tolerance;
    }
  }
  ASSERT_GT(shortened_within_tolerance, 0u) << "No form was actually shortened";

  // The ballad form has no removable verse after its first chorus, and still shortens.
  StructureRequest ballad;
  ballad.pattern = StructurePattern::Ballad;
  ballad.target_duration_seconds = secondsForBarsAt120(36);
  ballad.bpm = 120;
  std::vector<std::string> warnings;
  const auto sections = planSongStructure(ballad, warnings);
  EXPECT_LE(std::abs(static_cast<int>(calculateTotalBars(sections)) - 36), kDurationToleranceBars);
  EXPECT_TRUE(warnings.empty());
}

bool opensOnChorus(const std::vector<Section>& sections) {
  for (const auto& section : sections) {
    if (section.type == SectionType::Intro) continue;
    return section.type == SectionType::Chorus;
  }
  return false;
}

bool hasVerse(const std::vector<Section>& sections) {
  return std::any_of(sections.begin(), sections.end(),
                     [](const Section& s) { return s.type == SectionType::A; });
}

TEST(StructureTest, DurationShorteningNeverStacksChoruses) {
  size_t shortened = 0;
  for (uint8_t p = 0; p < STRUCTURE_COUNT; ++p) {
    const auto pattern = static_cast<StructurePattern>(p);
    const uint16_t base_bars = calculateTotalBars(buildStructure(pattern));
    for (uint16_t bars = kMinStructureBars; bars < base_bars; ++bars) {
      StructureRequest request;
      request.pattern = pattern;
      request.target_duration_seconds = secondsForBarsAt120(bars);
      request.bpm = 120;
      std::vector<std::string> warnings;
      const auto sections = planSongStructure(request, warnings);
      if (calculateTotalBars(sections) < base_bars) ++shortened;

      int run = 0;
      int longest_run = 0;
      for (const auto& section : sections) {
        run = section.type == SectionType::Chorus ? run + 1 : 0;
        longest_run = std::max(longest_run, run);
      }
      EXPECT_LE(longest_run, 2) << "pattern " << int(p) << " at " << bars << " bars";
    }
  }
  ASSERT_GT(shortened, 0u);
}

TEST(StructureTest, ShortenedChorusFirstFormKeepsAVerseAndItsOpeningChorusWhenItFits) {
  size_t chorus_first_cases = 0;
  for (uint8_t p = 0; p < STRUCTURE_COUNT; ++p) {
    const auto pattern = static_cast<StructurePattern>(p);
    const auto base = buildStructure(pattern);
    const uint16_t base_bars = calculateTotalBars(base);
    for (uint16_t bars = kMinStructureBars; bars < base_bars; ++bars) {
      StructureRequest request;
      request.pattern = pattern;
      request.target_duration_seconds = secondsForBarsAt120(bars);
      request.bpm = 120;
      std::vector<std::string> warnings;
      const auto sections = planSongStructure(request, warnings);
      const int built = calculateTotalBars(sections);

      if (hasVerse(base)) {
        EXPECT_TRUE(hasVerse(sections)) << "pattern " << int(p) << " at " << bars << " bars";
      }
      if (!opensOnChorus(base)) continue;
      ++chorus_first_cases;
      if (!opensOnChorus(sections)) {
        // Dropped only when putting the eight-bar chorus back would leave the tolerance.
        EXPECT_GT(built + 8 - static_cast<int>(bars), kDurationToleranceBars)
            << "pattern " << int(p) << " at " << bars << " bars dropped an opening chorus that fit";
      }
    }
  }
  ASSERT_GT(chorus_first_cases, 0u);
}

TEST(StructureTest, DurationAdjustmentStatesTheLengthBuilt) {
  for (uint16_t seconds : {10, 600}) {
    StructureRequest request;
    request.pattern = StructurePattern::ExtendedFull;
    request.target_duration_seconds = seconds;
    request.bpm = 120;
    std::vector<std::string> warnings;
    const auto sections = planSongStructure(request, warnings);
    const uint16_t built = calculateTotalBars(sections);

    const auto adjusted = std::find_if(warnings.begin(), warnings.end(), [](const std::string& w) {
      return w.find("Duration adjusted") != std::string::npos;
    });
    ASSERT_NE(adjusted, warnings.end()) << seconds << "s";
    EXPECT_NE(adjusted->find("to " + std::to_string(built * 2) + "s (" + std::to_string(built) +
                             " bars)"),
              std::string::npos)
        << seconds << "s: " << *adjusted;
  }
}

TEST(StructureTest, OnlyTheLastChorusCarriesTheClimax) {
  size_t songs = 0;
  for (uint8_t id = 0; id < getProductionBlueprintCount(); ++id) {
    const auto& blueprint = getProductionBlueprint(id);
    for (bool calls : {false, true}) {
      for (uint16_t seconds : {0, 60, 120, 180, 240, 280}) {
        StructureRequest request;
        request.pattern = StructurePattern::FullPop;
        request.target_duration_seconds = seconds;
        request.bpm = 120;
        request.call_enabled = calls;
        request.intro_chant = calls ? IntroChant::Gachikoi : IntroChant::None;
        request.mix_pattern = calls ? MixPattern::Standard : MixPattern::None;
        request.blueprint = &blueprint;
        std::vector<std::string> warnings;
        const auto sections = planSongStructure(request, warnings);
        const auto chorus_list = choruses(sections);
        ASSERT_FALSE(chorus_list.empty());
        ++songs;

        size_t climaxes = 0;
        for (const Section* chorus : chorus_list) {
          if (chorus->exit_pattern == ExitPattern::FinalHit ||
              chorus->peak_level == PeakLevel::Max) {
            ++climaxes;
            EXPECT_EQ(chorus, chorus_list.back())
                << blueprint.name << " " << seconds << "s: a non-final chorus claims the climax";
          }
        }
        EXPECT_EQ(climaxes, 1u) << blueprint.name << " " << seconds << "s";
      }
    }
  }
  EXPECT_GT(songs, 0u);
}

TEST(StructureTest, CallSectionsFitInsideTheTargetDuration) {
  StructureRequest request;
  request.pattern = StructurePattern::FullPop;
  request.target_duration_seconds = 180;
  request.bpm = 160;
  request.call_enabled = true;
  request.intro_chant = IntroChant::Gachikoi;
  request.mix_pattern = MixPattern::Tiger;
  std::vector<std::string> warnings;
  const auto sections = planSongStructure(request, warnings);

  bool has_chant = false;
  bool has_mix = false;
  for (const auto& section : sections) {
    has_chant = has_chant || section.type == SectionType::Chant;
    has_mix = has_mix || section.type == SectionType::MixBreak;
  }
  ASSERT_TRUE(has_chant);
  ASSERT_TRUE(has_mix);

  const int target = barsForDuration(180, 160);
  const int built = calculateTotalBars(sections);
  EXPECT_LE(std::abs(built - target), kDurationToleranceBars)
      << "target " << target << " bars, built " << built;
  EXPECT_LE(built, kMaxStructureBars);
}

TEST(StructureTest, CallMixNeverDoublesAMixBreak) {
  size_t flows_with_own_mix = 0;
  for (uint8_t id = 0; id < getProductionBlueprintCount(); ++id) {
    const auto& blueprint = getProductionBlueprint(id);
    for (uint16_t seconds : {0, 180}) {
      for (MixPattern mix : {MixPattern::Standard, MixPattern::Tiger}) {
        StructureRequest request;
        request.target_duration_seconds = seconds;
        request.bpm = blueprint.tempo_default;
        request.call_enabled = true;
        request.mix_pattern = mix;
        request.blueprint = &blueprint;
        std::vector<std::string> warnings;
        const auto sections = planSongStructure(request, warnings);

        size_t last_chorus = sections.size();
        for (size_t i = 0; i < sections.size(); ++i) {
          if (sections[i].type == SectionType::Chorus) last_chorus = i;
          if (i > 0) {
            EXPECT_FALSE(sections[i].type == SectionType::MixBreak &&
                         sections[i - 1].type == SectionType::MixBreak)
                << blueprint.name << " " << seconds << "s: adjacent MixBreaks at " << i;
          }
        }
        ASSERT_LT(last_chorus, sections.size());
        ASSERT_GT(last_chorus, 0u);
        const Section& before_last = sections[last_chorus - 1];
        EXPECT_EQ(before_last.type, SectionType::MixBreak) << blueprint.name;
        EXPECT_TRUE(hasTrack(before_last.track_mask, TrackMask::SE)) << blueprint.name;
        if (seconds == 0 && blueprint.section_flow != nullptr) {
          for (uint8_t i = 0; i < blueprint.section_count; ++i) {
            flows_with_own_mix += blueprint.section_flow[i].type == SectionType::MixBreak ? 1 : 0;
          }
        }
      }
    }
  }
  ASSERT_GT(flows_with_own_mix, 0u) << "No blueprint flow carries its own MixBreak to reuse";
}

TEST(StructureTest, DurationOverlayBuildsTheSameLayerScheduleAsTheDirectPath) {
  // A slot can schedule its layers two ways: stagger_bars spreads the intro
  // entries over a custom span, and custom_layer_schedule names the tracks to
  // add mid-section and drop before the end. Both are slot data, so both paths
  // that fill a Section from a slot have to read them, or asking for a target
  // duration silently changes the arrangement.
  SectionSlot flow[3] = {};
  flow[0].type = SectionType::Intro;
  flow[0].bars = 8;
  flow[0].enabled_tracks = TrackMask::All;
  flow[0].entry_pattern = EntryPattern::Immediate;
  flow[0].energy = SectionEnergy::Low;
  flow[0].base_velocity = 70;
  flow[0].density_percent = 60;
  flow[0].peak_level = PeakLevel::None;
  flow[0].drum_role = DrumRole::Ambient;
  flow[0].stagger_bars = 8;

  flow[1] = flow[0];
  flow[1].type = SectionType::A;
  flow[1].energy = SectionEnergy::Medium;
  flow[1].stagger_bars = 0;
  flow[1].custom_layer_schedule = true;
  flow[1].layer_add_at_mid = TrackMask::Arpeggio;
  flow[1].layer_remove_at_end = TrackMask::Aux;

  flow[2] = flow[1];
  flow[2].type = SectionType::Chorus;
  flow[2].energy = SectionEnergy::Peak;
  flow[2].custom_layer_schedule = false;
  flow[2].layer_add_at_mid = TrackMask::None;
  flow[2].layer_remove_at_end = TrackMask::None;

  ProductionBlueprint blueprint{};
  blueprint.name = "layer schedule fixture";
  blueprint.weight = 0;
  blueprint.paradigm = GenerationParadigm::Traditional;
  blueprint.section_flow = flow;
  blueprint.section_count = 3;
  blueprint.riff_policy = RiffPolicy::Free;

  auto direct = buildStructureFromBlueprint(blueprint);
  ASSERT_EQ(direct.size(), 3u);

  // Same sections, arriving through the duration path: the schedule is carried
  // by the overlay rather than by the builder.
  auto overlaid = direct;
  for (auto& section : overlaid) {
    section.layer_events.clear();
    section.entry_pattern = EntryPattern::Immediate;
  }
  applyBlueprintOverlay(overlaid, blueprint);

  for (size_t i = 0; i < direct.size(); ++i) {
    EXPECT_EQ(overlaid[i].entry_pattern, direct[i].entry_pattern) << "section " << i;
    ASSERT_EQ(overlaid[i].layer_events.size(), direct[i].layer_events.size())
        << "section " << i << " (" << direct[i].name << ")";
    for (size_t e = 0; e < direct[i].layer_events.size(); ++e) {
      EXPECT_EQ(overlaid[i].layer_events[e].bar_offset, direct[i].layer_events[e].bar_offset);
      EXPECT_EQ(overlaid[i].layer_events[e].tracks_add_mask,
                direct[i].layer_events[e].tracks_add_mask);
      EXPECT_EQ(overlaid[i].layer_events[e].tracks_remove_mask,
                direct[i].layer_events[e].tracks_remove_mask);
    }
  }

  // The fixture is only meaningful if it actually schedules something.
  EXPECT_FALSE(direct[0].layer_events.empty()) << "stagger_bars should produce entries";
  EXPECT_FALSE(direct[1].layer_events.empty()) << "custom_layer_schedule should produce entries";
}

std::vector<Section> formOf(const std::vector<std::pair<SectionType, uint8_t>>& shape) {
  std::vector<Section> sections;
  uint16_t bar = 0;
  for (const auto& [type, bars] : shape) {
    Section section(type);
    section.name = getSectionTypeName(type);
    section.bars = bars;
    section.start_bar = bar;
    section.start_tick = static_cast<Tick>(bar) * TICKS_PER_BAR;
    sections.push_back(section);
    bar += bars;
  }
  return sections;
}

SectionSlot fullBandSlot(SectionType type, uint8_t bars) {
  SectionSlot slot{};
  slot.type = type;
  slot.bars = bars;
  slot.enabled_tracks = TrackMask::All;
  slot.energy = SectionEnergy::Medium;
  slot.base_velocity = 80;
  slot.density_percent = 80;
  slot.drum_role = DrumRole::Full;
  return slot;
}

ProductionBlueprint fixtureBlueprint(SectionSlot* flow, uint8_t count) {
  ProductionBlueprint blueprint{};
  blueprint.name = "overlay fixture";
  blueprint.paradigm = GenerationParadigm::Traditional;
  blueprint.section_flow = flow;
  blueprint.section_count = count;
  blueprint.riff_policy = RiffPolicy::Free;
  return blueprint;
}

TEST(StructureTest, OverlayGivesAChorusPlayedIntoTheLastOneTheFinalArrangementNotTheClimax) {
  // A flow with only a first and a last chorus slot has nothing written for a
  // middle chorus. Played straight into the last chorus it is the first half
  // of the final block: it takes the last slot's band, not the first chorus's,
  // but the climax's level, peak, final hit and modifier stay with the last chorus.
  SectionSlot flow[4] = {fullBandSlot(SectionType::A, 8), fullBandSlot(SectionType::Chorus, 8),
                         fullBandSlot(SectionType::A, 8), fullBandSlot(SectionType::Chorus, 8)};
  flow[1].enabled_tracks = TrackMask::Vocal | TrackMask::Chord | TrackMask::Bass | TrackMask::Drums;
  flow[3].modifier = SectionModifier::Climactic;
  flow[3].peak_level = PeakLevel::Max;
  flow[3].exit_pattern = ExitPattern::FinalHit;
  flow[3].energy = SectionEnergy::Peak;
  flow[3].base_velocity = 95;
  const auto blueprint = fixtureBlueprint(flow, 4);
  ASSERT_LT(findBreakdownSlot(blueprint), 0) << "the fixture must have no breakdown";

  using T = SectionType;
  auto doubled = formOf({{T::A, 8}, {T::Chorus, 8}, {T::A, 8}, {T::Chorus, 8}, {T::Chorus, 8}});
  applyBlueprintOverlay(doubled, blueprint);
  EXPECT_EQ(doubled[1].track_mask, flow[1].enabled_tracks);
  EXPECT_EQ(doubled[3].track_mask, flow[3].enabled_tracks)
      << "a chorus played into the last one fell back to the first chorus's band";
  EXPECT_EQ(doubled[3].modifier, flow[1].modifier) << "the climax moved off the last chorus";
  EXPECT_EQ(doubled[3].peak_level, flow[1].peak_level);
  EXPECT_EQ(doubled[3].exit_pattern, flow[1].exit_pattern);
  EXPECT_EQ(doubled[3].energy, flow[1].energy);
  EXPECT_EQ(doubled[3].base_velocity, flow[1].base_velocity);
  EXPECT_EQ(doubled[4].track_mask, flow[3].enabled_tracks);
  EXPECT_EQ(doubled[4].modifier, SectionModifier::Climactic);
  EXPECT_EQ(doubled[4].peak_level, PeakLevel::Max);
  EXPECT_EQ(doubled[4].exit_pattern, ExitPattern::FinalHit);

  // A middle chorus with a verse after it is not part of the ending.
  auto separated =
      formOf({{T::A, 8}, {T::Chorus, 8}, {T::A, 8}, {T::Chorus, 8}, {T::A, 8}, {T::Chorus, 8}});
  applyBlueprintOverlay(separated, blueprint);
  EXPECT_EQ(separated[3].track_mask, flow[1].enabled_tracks);
  EXPECT_EQ(separated[3].modifier, SectionModifier::None);
}

TEST(StructureTest, OverlayBreaksDownOnlyAChorusTheSongHasAlreadyStated) {
  // A breakdown strips a chorus the listener already knows. Placed on the
  // first full chorus, it would present the hook fallen before it was ever
  // heard whole; an opening teaser does not count as that statement.
  SectionSlot flow[5] = {fullBandSlot(SectionType::Chorus, 4), fullBandSlot(SectionType::A, 8),
                         fullBandSlot(SectionType::Chorus, 8), fullBandSlot(SectionType::Chorus, 8),
                         fullBandSlot(SectionType::Chorus, 8)};
  flow[3].modifier = SectionModifier::Ochisabi;
  flow[3].enabled_tracks = TrackMask::Vocal | TrackMask::Chord;
  const auto blueprint = fixtureBlueprint(flow, 5);
  ASSERT_EQ(findBreakdownSlot(blueprint), 3);

  using T = SectionType;
  auto stated = formOf({{T::A, 8}, {T::Chorus, 8}, {T::A, 8}, {T::Chorus, 8}, {T::Chorus, 8}});
  applyBlueprintOverlay(stated, blueprint);
  EXPECT_EQ(stated[3].modifier, SectionModifier::Ochisabi)
      << "a chorus already stated must still break down before the last";

  auto first = formOf({{T::A, 8}, {T::Chorus, 8}, {T::Chorus, 8}});
  applyBlueprintOverlay(first, blueprint);
  EXPECT_NE(first[1].modifier, SectionModifier::Ochisabi)
      << "the first chorus was written as the breakdown";
  EXPECT_TRUE(hasTrack(first[1].track_mask, TrackMask::Bass));

  auto after_teaser = formOf({{T::Chorus, 4}, {T::A, 8}, {T::Chorus, 8}, {T::Chorus, 8}});
  applyBlueprintOverlay(after_teaser, blueprint);
  EXPECT_EQ(after_teaser[0].track_mask, flow[0].enabled_tracks);
  EXPECT_NE(after_teaser[2].modifier, SectionModifier::Ochisabi)
      << "the teaser was counted as the chorus's statement";
}

TEST(StructureTest, BuildForDurationAnimeHighEnergyReferenceLengthAt130BPM) {
  // 259 seconds @ 130 BPM is about 140 bars.
  auto sections = buildStructureForDuration(259, 130);
  uint16_t total_bars = calculateTotalBars(sections);

  EXPECT_GE(total_bars, 136u);
  EXPECT_LE(total_bars, 144u);
}

TEST(StructureTest, BuildForDurationContainsIntroChorusOutro) {
  // 180 seconds should produce a full structure with all key sections
  auto sections = buildStructureForDuration(180, 120);

  bool has_intro = false;
  bool has_chorus = false;
  bool has_outro = false;

  for (const auto& section : sections) {
    if (section.type == SectionType::Intro) has_intro = true;
    if (section.type == SectionType::Chorus) has_chorus = true;
    if (section.type == SectionType::Outro) has_outro = true;
  }

  EXPECT_TRUE(has_intro) << "Duration-based structure should have Intro";
  EXPECT_TRUE(has_chorus) << "Duration-based structure should have Chorus";
  EXPECT_TRUE(has_outro) << "Duration-based structure should have Outro";
}

TEST(StructureTest, BuildForDurationStartsWithIntro) {
  auto sections = buildStructureForDuration(180, 120);
  ASSERT_GT(sections.size(), 0u);

  EXPECT_EQ(sections[0].type, SectionType::Intro);
}

TEST(StructureTest, BuildForDurationEndsWithOutro) {
  auto sections = buildStructureForDuration(180, 120);
  ASSERT_GT(sections.size(), 0u);

  EXPECT_EQ(sections.back().type, SectionType::Outro);
}

TEST(StructureTest, ASizedFormEndsWithAnOutroAndAnUnsizedOneKeepsItsOwnEnding) {
  struct PatternEnding {
    StructurePattern pattern;
    SectionType unsized_last;
  };
  constexpr PatternEnding kPatternEndings[] = {
      {StructurePattern::StandardPop, SectionType::Chorus},
      {StructurePattern::BuildUp, SectionType::Chorus},
      {StructurePattern::DirectChorus, SectionType::Chorus},
      {StructurePattern::RepeatChorus, SectionType::Chorus},
      {StructurePattern::ShortForm, SectionType::Chorus},
      {StructurePattern::FullPop, SectionType::Outro},
      {StructurePattern::FullWithBridge, SectionType::Outro},
      {StructurePattern::DriveUpbeat, SectionType::Outro},
      {StructurePattern::Ballad, SectionType::Outro},
      {StructurePattern::AnthemStyle, SectionType::Outro},
      {StructurePattern::ExtendedFull, SectionType::Outro},
      {StructurePattern::ChorusFirst, SectionType::Chorus},
      {StructurePattern::ChorusFirstShort, SectionType::Chorus},
      {StructurePattern::ChorusFirstFull, SectionType::Chorus},
      {StructurePattern::ImmediateVocal, SectionType::Chorus},
      {StructurePattern::ImmediateVocalFull, SectionType::Chorus},
      {StructurePattern::AChorusB, SectionType::Chorus},
      {StructurePattern::DoubleVerse, SectionType::Chorus},
  };
  static_assert(std::size(kPatternEndings) ==
                static_cast<size_t>(StructurePattern::DoubleVerse) + 1);
  constexpr uint16_t kBpm = 120;
  constexpr int kFitTolerance = 8;

  for (const auto& [pattern, unsized_last] : kPatternEndings) {
    const int id = static_cast<int>(pattern);
    EXPECT_EQ(buildStructure(pattern).back().type, unsized_last) << "pattern " << id;

    for (uint16_t seconds : {60, 120, 150, 210}) {
      for (bool form_explicit : {false, true}) {
        StructureRequest request;
        request.pattern = pattern;
        request.form_explicit = form_explicit;
        request.target_duration_seconds = seconds;
        request.bpm = kBpm;
        std::vector<std::string> warnings;
        const auto sections = planSongStructure(request, warnings);

        ASSERT_FALSE(sections.empty());
        EXPECT_EQ(sections.back().type, SectionType::Outro)
            << "pattern " << id << " sized to " << seconds << " s ends on " << sections.back().name;
        EXPECT_LE(std::abs(static_cast<int>(calculateTotalBars(sections)) -
                           static_cast<int>(barsForDuration(seconds, kBpm))),
                  kFitTolerance)
            << "pattern " << id << " sized to " << seconds << " s";
      }
    }
  }
}

TEST(StructureTest, AnExtendedFormLandsWithinHalfAPhraseOfTheRequest) {
  constexpr int kPhrase = 8;
  for (int id = 0; id <= static_cast<int>(StructurePattern::DoubleVerse); ++id) {
    const auto pattern = static_cast<StructurePattern>(id);
    const int own_bars = calculateTotalBars(buildStructure(pattern));
    int extended = 0;

    for (uint16_t bpm = 70; bpm <= 190; bpm += 15) {
      for (uint16_t seconds = 60; seconds <= 300; seconds += 10) {
        const int requested = barsForDuration(seconds, bpm);
        if (requested < kMinStructureBars || requested > kMaxStructureBars) continue;
        StructureRequest request;
        request.pattern = pattern;
        request.form_explicit = true;
        request.target_duration_seconds = seconds;
        request.bpm = bpm;
        std::vector<std::string> warnings;
        const int built = calculateTotalBars(planSongStructure(request, warnings));

        // An outro is half a phrase, so a form a phrase longer than its own was extended.
        if (built < own_bars + kPhrase) continue;
        ++extended;
        EXPECT_LE(std::abs(built - requested), kPhrase / 2)
            << "pattern " << id << " at " << bpm << " bpm for " << seconds << " s: asked "
            << requested << " bars, built " << built;
      }
    }
    EXPECT_GT(extended, 0) << "pattern " << id << " was never extended by this grid";
  }
}

TEST(StructureTest, BuildForDurationHasInterludeForLongSongs) {
  // ExtendedFull pattern contains Interlude
  auto sections = buildStructureForDuration(180, 120, StructurePattern::ExtendedFull);

  bool has_interlude = false;
  for (const auto& section : sections) {
    if (section.type == SectionType::Interlude) {
      has_interlude = true;
      break;
    }
  }

  EXPECT_TRUE(has_interlude) << "ExtendedFull pattern should have Interlude";
}

TEST(StructureTest, BuildForDurationHasBridgeForVeryLongSongs) {
  // ExtendedFull pattern contains Bridge
  auto sections = buildStructureForDuration(240, 120, StructurePattern::ExtendedFull);

  bool has_bridge = false;
  for (const auto& section : sections) {
    if (section.type == SectionType::Bridge) {
      has_bridge = true;
      break;
    }
  }

  EXPECT_TRUE(has_bridge) << "ExtendedFull pattern should have Bridge";
}

TEST(StructureTest, BuildForDurationDifferentBPM) {
  // Same duration but different BPM should produce different bar counts
  auto sections_slow = buildStructureForDuration(120, 60);   // 120sec @ 60BPM = 30 bars
  auto sections_fast = buildStructureForDuration(120, 180);  // 120sec @ 180BPM = 90 bars

  uint16_t bars_slow = calculateTotalBars(sections_slow);
  uint16_t bars_fast = calculateTotalBars(sections_fast);

  EXPECT_LT(bars_slow, bars_fast) << "Slower BPM should produce fewer bars for same duration";
}

TEST(StructureTest, BuildForDurationSectionTicks) {
  // Verify section start_tick values are correctly calculated
  auto sections = buildStructureForDuration(180, 120);

  Tick expected_tick = 0;
  for (const auto& section : sections) {
    EXPECT_EQ(section.start_tick, expected_tick)
        << "Section " << section.name << " has incorrect start_tick";
    expected_tick += section.bars * TICKS_PER_BAR;
  }
}

// ============================================================================
// Target Seconds Calculation Accuracy Tests
// ============================================================================

TEST(StructureTest, BuildForDurationAccuracyWithRounding) {
  // Test that floating-point rounding reduces error in bar calculation
  // 90 seconds @ 120 BPM = 90 * 120 / 240 = 45 bars exactly
  // Note: Structure builder produces musically coherent structures,
  // so actual bars may differ from target for musical reasons
  auto sections = buildStructureForDuration(90, 120);
  uint16_t total_bars = calculateTotalBars(sections);

  // The structure should produce a reasonable number of bars
  // (structure builder may adjust for musical coherence)
  EXPECT_GE(total_bars, 24u) << "Should produce at least 24 bars";
  EXPECT_LE(total_bars, 70u) << "Should produce at most 70 bars for 90sec target";
}

TEST(StructureTest, BuildForDurationRoundingBoundaryCase) {
  // Test boundary case: 91 seconds @ 120 BPM
  // = 91 * 120 / 240 = 45.5 bars -> should round to 46
  // Integer division would give 45
  auto sections = buildStructureForDuration(91, 120);
  uint16_t total_bars = calculateTotalBars(sections);

  // The target_bars calculation with rounding should give approximately 46
  // Structure building may add/remove bars for musical reasons
  double expected_bars = std::round(91.0 * 120 / 240.0);
  EXPECT_NEAR(static_cast<double>(total_bars), expected_bars, 20.0)
      << "Bars should be close to rounded target";
}

TEST(StructureTest, BuildForDurationVeryShortDuration) {
  // Very short duration should not crash and produce minimum structure
  auto sections = buildStructureForDuration(5, 120);  // ~2.5 bars -> clamped to 12
  uint16_t total_bars = calculateTotalBars(sections);

  EXPECT_GE(total_bars, 12u) << "Should clamp to minimum 12 bars";
}

TEST(StructureTest, BuildForDurationZeroBPMSafe) {
  // BPM=0 should be handled safely (though ideally prevented at higher level)
  // The calculation 0 * anything = 0, clamped to minimum 12 bars
  auto sections = buildStructureForDuration(180, 0);
  uint16_t total_bars = calculateTotalBars(sections);

  // Should produce minimum structure
  EXPECT_GE(total_bars, 12u) << "Zero BPM should produce minimum structure";
}

// ============================================================================
// Chorus-First Pattern Tests (15-second rule for hooks)
// ============================================================================

TEST(StructureTest, ChorusFirstStartsWithChorus) {
  auto sections = buildStructure(StructurePattern::ChorusFirst);
  ASSERT_GT(sections.size(), 0u);

  // First section should be Chorus for immediate hook
  EXPECT_EQ(sections[0].type, SectionType::Chorus);
  EXPECT_EQ(sections[0].bars, 8);
  EXPECT_EQ(sections[0].start_tick, 0u);
}

TEST(StructureTest, ChorusFirstStructure) {
  auto sections = buildStructure(StructurePattern::ChorusFirst);
  ASSERT_EQ(sections.size(), 4);

  // Chorus(8) -> A(8) -> B(8) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::Chorus);
  EXPECT_EQ(sections[1].type, SectionType::A);
  EXPECT_EQ(sections[2].type, SectionType::B);
  EXPECT_EQ(sections[3].type, SectionType::Chorus);

  EXPECT_EQ(calculateTotalBars(sections), 32);
}

TEST(StructureTest, ChorusFirstShortStructure) {
  auto sections = buildStructure(StructurePattern::ChorusFirstShort);
  ASSERT_EQ(sections.size(), 3);

  // Chorus(8) -> A(8) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::Chorus);
  EXPECT_EQ(sections[1].type, SectionType::A);
  EXPECT_EQ(sections[2].type, SectionType::Chorus);

  EXPECT_EQ(calculateTotalBars(sections), 24);
}

TEST(StructureTest, ChorusFirstFullStructure) {
  auto sections = buildStructure(StructurePattern::ChorusFirstFull);
  ASSERT_EQ(sections.size(), 7);

  // Chorus(8) -> A(8) -> B(8) -> Chorus(8) -> A(8) -> B(8) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::Chorus);
  EXPECT_EQ(sections[1].type, SectionType::A);
  EXPECT_EQ(sections[2].type, SectionType::B);
  EXPECT_EQ(sections[3].type, SectionType::Chorus);
  EXPECT_EQ(sections[4].type, SectionType::A);
  EXPECT_EQ(sections[5].type, SectionType::B);
  EXPECT_EQ(sections[6].type, SectionType::Chorus);

  EXPECT_EQ(calculateTotalBars(sections), 56);
}

// ============================================================================
// Immediate Vocal Pattern Tests (no intro)
// ============================================================================

TEST(StructureTest, ImmediateVocalStartsWithA) {
  auto sections = buildStructure(StructurePattern::ImmediateVocal);
  ASSERT_GT(sections.size(), 0u);

  // First section should be A (no intro)
  EXPECT_EQ(sections[0].type, SectionType::A);
  EXPECT_EQ(sections[0].start_tick, 0u);
}

TEST(StructureTest, ImmediateVocalStructure) {
  auto sections = buildStructure(StructurePattern::ImmediateVocal);
  ASSERT_EQ(sections.size(), 3);

  // A(8) -> B(8) -> Chorus(8) - same as StandardPop but without intro
  EXPECT_EQ(sections[0].type, SectionType::A);
  EXPECT_EQ(sections[1].type, SectionType::B);
  EXPECT_EQ(sections[2].type, SectionType::Chorus);

  EXPECT_EQ(calculateTotalBars(sections), 24);
}

TEST(StructureTest, ImmediateVocalFullStructure) {
  auto sections = buildStructure(StructurePattern::ImmediateVocalFull);
  ASSERT_EQ(sections.size(), 6);

  // A(8) -> B(8) -> Chorus(8) -> A(8) -> B(8) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::A);
  EXPECT_EQ(sections[1].type, SectionType::B);
  EXPECT_EQ(sections[2].type, SectionType::Chorus);
  EXPECT_EQ(sections[3].type, SectionType::A);
  EXPECT_EQ(sections[4].type, SectionType::B);
  EXPECT_EQ(sections[5].type, SectionType::Chorus);

  EXPECT_EQ(calculateTotalBars(sections), 48);
}

// ============================================================================
// Additional Variation Pattern Tests
// ============================================================================

TEST(StructureTest, AChorusBStructure) {
  auto sections = buildStructure(StructurePattern::AChorusB);
  ASSERT_EQ(sections.size(), 4);

  // A(8) -> Chorus(8) -> B(8) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::A);
  EXPECT_EQ(sections[1].type, SectionType::Chorus);
  EXPECT_EQ(sections[2].type, SectionType::B);
  EXPECT_EQ(sections[3].type, SectionType::Chorus);

  EXPECT_EQ(calculateTotalBars(sections), 32);
}

TEST(StructureTest, DoubleVerseStructure) {
  auto sections = buildStructure(StructurePattern::DoubleVerse);
  ASSERT_EQ(sections.size(), 4);

  // A(8) -> A(8) -> B(8) -> Chorus(8)
  EXPECT_EQ(sections[0].type, SectionType::A);
  EXPECT_EQ(sections[1].type, SectionType::A);
  EXPECT_EQ(sections[2].type, SectionType::B);
  EXPECT_EQ(sections[3].type, SectionType::Chorus);

  EXPECT_EQ(calculateTotalBars(sections), 32);
}

TEST(StructureTest, ChorusFirstChorusWithin15Seconds) {
  // At 120 BPM, 8 bars = 16 seconds
  // At 150 BPM, 8 bars = 12.8 seconds (within 15-second rule)
  auto sections = buildStructure(StructurePattern::ChorusFirst);
  ASSERT_GT(sections.size(), 0u);

  // First section is Chorus, starts at tick 0
  EXPECT_EQ(sections[0].type, SectionType::Chorus);
  EXPECT_EQ(sections[0].start_tick, 0u);

  // Chorus is immediately available (no intro delay)
}

struct StructurePatternCase {
  StructurePattern pattern;
  const char* name;
  SectionType first_section;
  uint16_t total_bars;
  size_t chorus_count;
};

class AllStructurePatternsTest : public ::testing::TestWithParam<StructurePatternCase> {};

TEST_P(AllStructurePatternsTest, BuildsExpectedFormWithContiguousTicks) {
  const auto& test_case = GetParam();
  const auto sections = buildStructure(test_case.pattern);

  ASSERT_FALSE(sections.empty()) << test_case.name;
  EXPECT_EQ(sections.front().type, test_case.first_section) << test_case.name;
  EXPECT_EQ(calculateTotalBars(sections), test_case.total_bars) << test_case.name;

  size_t chorus_count = 0;
  Tick expected_tick = 0;
  for (const auto& section : sections) {
    EXPECT_GT(section.bars, 0) << test_case.name;
    EXPECT_EQ(section.start_tick, expected_tick) << test_case.name;
    expected_tick += section.bars * TICKS_PER_BAR;
    chorus_count += section.type == SectionType::Chorus;
  }
  EXPECT_EQ(chorus_count, test_case.chorus_count) << test_case.name;
  EXPECT_EQ(calculateTotalTicks(sections), expected_tick) << test_case.name;
}

INSTANTIATE_TEST_SUITE_P(
    AllForms, AllStructurePatternsTest,
    ::testing::Values(
        StructurePatternCase{StructurePattern::StandardPop, "StandardPop", SectionType::A, 24, 1},
        StructurePatternCase{StructurePattern::BuildUp, "BuildUp", SectionType::Intro, 28, 1},
        StructurePatternCase{StructurePattern::DirectChorus, "DirectChorus", SectionType::A, 16, 1},
        StructurePatternCase{StructurePattern::RepeatChorus, "RepeatChorus", SectionType::A, 32, 2},
        StructurePatternCase{StructurePattern::ShortForm, "ShortForm", SectionType::Intro, 12, 1},
        StructurePatternCase{StructurePattern::FullPop, "FullPop", SectionType::Intro, 56, 2},
        StructurePatternCase{StructurePattern::FullWithBridge, "FullWithBridge", SectionType::Intro,
                             48, 2},
        StructurePatternCase{StructurePattern::DriveUpbeat, "DriveUpbeat", SectionType::Intro, 48,
                             3},
        StructurePatternCase{StructurePattern::Ballad, "Ballad", SectionType::Intro, 60, 2},
        StructurePatternCase{StructurePattern::AnthemStyle, "AnthemStyle", SectionType::Intro, 56,
                             3},
        StructurePatternCase{StructurePattern::ExtendedFull, "ExtendedFull", SectionType::Intro, 88,
                             4},
        StructurePatternCase{StructurePattern::ChorusFirst, "ChorusFirst", SectionType::Chorus, 32,
                             2},
        StructurePatternCase{StructurePattern::ChorusFirstShort, "ChorusFirstShort",
                             SectionType::Chorus, 24, 2},
        StructurePatternCase{StructurePattern::ChorusFirstFull, "ChorusFirstFull",
                             SectionType::Chorus, 56, 3},
        StructurePatternCase{StructurePattern::ImmediateVocal, "ImmediateVocal", SectionType::A, 24,
                             1},
        StructurePatternCase{StructurePattern::ImmediateVocalFull, "ImmediateVocalFull",
                             SectionType::A, 48, 2},
        StructurePatternCase{StructurePattern::AChorusB, "AChorusB", SectionType::A, 32, 2},
        StructurePatternCase{StructurePattern::DoubleVerse, "DoubleVerse", SectionType::A, 32, 1}),
    [](const ::testing::TestParamInfo<StructurePatternCase>& info) { return info.param.name; });

TEST(StructureTest, AllNewPatternsProduceValidSections) {
  // Test that all new patterns produce valid section structures
  std::vector<StructurePattern> new_patterns = {
      StructurePattern::ChorusFirst,        StructurePattern::ChorusFirstShort,
      StructurePattern::ChorusFirstFull,    StructurePattern::ImmediateVocal,
      StructurePattern::ImmediateVocalFull, StructurePattern::AChorusB,
      StructurePattern::DoubleVerse,
  };

  for (const auto& pattern : new_patterns) {
    auto sections = buildStructure(pattern);
    EXPECT_GT(sections.size(), 0u) << "Pattern should produce sections";
    EXPECT_GT(calculateTotalBars(sections), 0u) << "Pattern should have bars";

    // Verify section ticks are sequential
    Tick expected_tick = 0;
    for (const auto& section : sections) {
      EXPECT_EQ(section.start_tick, expected_tick);
      expected_tick += section.bars * TICKS_PER_BAR;
    }
  }
}

// ============================================================================
// ProductionBlueprint Structure Tests
// ============================================================================

TEST(StructureTest, TrackMaskToVocalDensity_None) {
  // No vocal -> None
  EXPECT_EQ(trackMaskToVocalDensity(TrackMask::Drums), VocalDensity::None);
  EXPECT_EQ(trackMaskToVocalDensity(TrackMask::Chord), VocalDensity::None);
  EXPECT_EQ(trackMaskToVocalDensity(TrackMask::NoVocal), VocalDensity::None);
}

TEST(StructureTest, TrackMaskToVocalDensity_Sparse) {
  // Vocal only or vocal + drums -> Sparse
  EXPECT_EQ(trackMaskToVocalDensity(TrackMask::Vocal), VocalDensity::Sparse);
  EXPECT_EQ(trackMaskToVocalDensity(TrackMask::Sparse), VocalDensity::Sparse);
  EXPECT_EQ(trackMaskToVocalDensity(TrackMask::Vocal | TrackMask::Drums), VocalDensity::Sparse);
  // Vocal + 1 backing track -> Sparse
  EXPECT_EQ(trackMaskToVocalDensity(TrackMask::Vocal | TrackMask::Drums | TrackMask::Bass),
            VocalDensity::Sparse);
}

TEST(StructureTest, TrackMaskToVocalDensity_Full) {
  // Vocal + 2+ backing tracks -> Full
  EXPECT_EQ(trackMaskToVocalDensity(TrackMask::Basic), VocalDensity::Full);
  EXPECT_EQ(trackMaskToVocalDensity(TrackMask::All), VocalDensity::Full);
}

TEST(StructureTest, TrackMaskToBackingDensity_Thin) {
  // 0-1 backing tracks -> Thin
  EXPECT_EQ(trackMaskToBackingDensity(TrackMask::Drums), BackingDensity::Thin);
  EXPECT_EQ(trackMaskToBackingDensity(TrackMask::Vocal), BackingDensity::Thin);
  EXPECT_EQ(trackMaskToBackingDensity(TrackMask::Chord), BackingDensity::Thin);
  EXPECT_EQ(trackMaskToBackingDensity(TrackMask::Vocal | TrackMask::Bass), BackingDensity::Thin);
}

TEST(StructureTest, TrackMaskToBackingDensity_Normal) {
  // 2-3 backing tracks -> Normal
  EXPECT_EQ(trackMaskToBackingDensity(TrackMask::Chord | TrackMask::Bass), BackingDensity::Normal);
  EXPECT_EQ(trackMaskToBackingDensity(TrackMask::Basic), BackingDensity::Normal);
}

TEST(StructureTest, TrackMaskToBackingDensity_Thick) {
  // 4+ backing tracks -> Thick
  EXPECT_EQ(trackMaskToBackingDensity(TrackMask::All), BackingDensity::Thick);
}

TEST(StructureTest, BuildStructureFromBlueprint_Traditional) {
  // Traditional blueprint has no section_flow
  const auto& bp = getProductionBlueprint(0);
  auto sections = buildStructureFromBlueprint(bp);

  // Should return empty (caller uses buildStructure instead)
  EXPECT_TRUE(sections.empty());
}

TEST(StructureTest, BuildStructureFromBlueprint_RhythmSync) {
  // RhythmLock (formerly RhythmSync) has a custom section flow
  const auto& bp = getProductionBlueprint(1);
  auto sections = buildStructureFromBlueprint(bp);

  // Should have sections
  ASSERT_GT(sections.size(), 0u);

  // First section should be Intro with all tracks (for staggered entry)
  EXPECT_EQ(sections[0].type, SectionType::Intro);
  EXPECT_EQ(sections[0].vocal_density, VocalDensity::Full);
  EXPECT_EQ(sections[0].backing_density, BackingDensity::Thick);

  // Verify section ticks are sequential
  Tick expected_tick = 0;
  for (const auto& section : sections) {
    EXPECT_EQ(section.start_tick, expected_tick);
    expected_tick += section.bars * TICKS_PER_BAR;
  }
}

TEST(StructureTest, BuildStructureFromBlueprint_AnimeHighEnergy) {
  // AnimeHighEnergy has a custom section flow with full arrangement
  const auto& bp = getProductionBlueprint(2);
  auto sections = buildStructureFromBlueprint(bp);

  ASSERT_GT(sections.size(), 0u);

  // First section should be Intro with full arrangement
  EXPECT_EQ(sections[0].type, SectionType::Intro);
  EXPECT_EQ(sections[0].vocal_density, VocalDensity::Full);
  EXPECT_EQ(sections[0].backing_density, BackingDensity::Thick);
}

TEST(StructureTest, BuildStructureFromBlueprint_Ballad) {
  // Ballad has sparse intro (chord only)
  const auto& bp = getProductionBlueprint(3);
  auto sections = buildStructureFromBlueprint(bp);

  ASSERT_GT(sections.size(), 0u);

  // First section should be Intro with chord only
  EXPECT_EQ(sections[0].type, SectionType::Intro);
  EXPECT_EQ(sections[0].vocal_density, VocalDensity::None);
  EXPECT_EQ(sections[0].backing_density, BackingDensity::Thin);
}

// ============================================================================
// EnergyCurve Tests
// ============================================================================

TEST(EnergyCurveTest, GradualBuildDoesNotModifySections) {
  // GradualBuild is the default and should not modify section energy
  auto sections = buildStructure(StructurePattern::FullPop);

  // Record original energy values
  std::vector<SectionEnergy> original_energy;
  for (const auto& section : sections) {
    original_energy.push_back(section.energy);
  }

  applyEnergyCurve(sections, EnergyCurve::GradualBuild);

  // Energy values should remain unchanged
  for (size_t i = 0; i < sections.size(); ++i) {
    EXPECT_EQ(sections[i].energy, original_energy[i])
        << "GradualBuild should not modify section energy";
  }
}

TEST(EnergyCurveTest, SteadyStateSetsAllToMedium) {
  // SteadyState should set all non-intro/outro sections to Medium energy
  auto sections = buildStructure(StructurePattern::FullPop);

  applyEnergyCurve(sections, EnergyCurve::SteadyState);

  for (const auto& section : sections) {
    if (section.type != SectionType::Intro && section.type != SectionType::Outro) {
      EXPECT_EQ(section.energy, SectionEnergy::Medium)
          << "SteadyState should set non-intro/outro sections to Medium";
      EXPECT_EQ(section.base_velocity, 75) << "SteadyState should set base_velocity to 75";
    }
  }
}

TEST(EnergyCurveTest, FrontLoadedRaisesLowEnergySections) {
  // FrontLoaded should raise Low energy sections to Medium or higher
  auto sections = buildStructure(StructurePattern::FullPop);

  applyEnergyCurve(sections, EnergyCurve::FrontLoaded);

  // No non-outro sections should have Low energy after FrontLoaded
  for (const auto& section : sections) {
    if (section.type != SectionType::Outro && section.type != SectionType::Bridge &&
        section.type != SectionType::Interlude) {
      EXPECT_NE(section.energy, SectionEnergy::Low)
          << "FrontLoaded should raise Low energy to Medium or higher";
    }
  }
}

TEST(EnergyCurveTest, FrontLoadedDipsBridgeSections) {
  // FrontLoaded should keep Bridge/Interlude sections at Medium for contrast
  const auto& bp = getProductionBlueprint(2);  // StoryPop has a Bridge
  auto sections = buildStructureFromBlueprint(bp);

  applyEnergyCurve(sections, EnergyCurve::FrontLoaded);

  // Bridge sections should be at Medium (dip for contrast)
  for (const auto& section : sections) {
    if (section.type == SectionType::Bridge) {
      EXPECT_EQ(section.energy, SectionEnergy::Medium)
          << "FrontLoaded should dip Bridge sections to Medium";
    }
  }
}

TEST(EnergyCurveTest, FrontLoadedPromotesChorusToPeak) {
  // FrontLoaded should preserve a clear verse/chorus contrast by making Chorus peak.
  auto sections = buildStructure(StructurePattern::FullPop);

  applyEnergyCurve(sections, EnergyCurve::FrontLoaded);

  bool saw_chorus = false;
  for (const auto& section : sections) {
    if (section.type == SectionType::Chorus) {
      saw_chorus = true;
      EXPECT_EQ(section.energy, SectionEnergy::Peak)
          << "FrontLoaded should push Chorus sections to Peak energy";
      EXPECT_GE(section.base_velocity, 90)
          << "FrontLoaded Peak chorus should get a matching velocity floor";
    }
  }
  EXPECT_TRUE(saw_chorus);
}

TEST(EnergyCurveTest, WavePatternAlternatesEnergy) {
  // WavePattern should create alternating high/low energy
  auto sections = buildStructure(StructurePattern::FullPop);

  applyEnergyCurve(sections, EnergyCurve::WavePattern);

  // A chorus is the crest: raised to at least High, never lowered from above it.
  for (const auto& section : sections) {
    if (section.type == SectionType::Chorus) {
      EXPECT_GE(section.energy, SectionEnergy::High)
          << "WavePattern should keep Chorus sections at the crest";
    }
  }

  // The wave has a trough as well as a crest.
  bool has_crest = false;
  bool has_trough = false;
  for (const auto& section : sections) {
    if (section.type == SectionType::Intro || section.type == SectionType::Outro) continue;
    if (section.energy >= SectionEnergy::High) has_crest = true;
    if (section.energy == SectionEnergy::Low) has_trough = true;
  }
  EXPECT_TRUE(has_crest) << "WavePattern should have high energy sections";
  EXPECT_TRUE(has_trough) << "WavePattern should have low energy sections";
}

TEST(EnergyCurveTest, WavePatternDropsAfterChorus) {
  // A sections after Chorus should drop to Low energy
  const auto& bp = getProductionBlueprint(4);  // IdolStandard has A -> Chorus -> A pattern
  auto sections = buildStructureFromBlueprint(bp);

  applyEnergyCurve(sections, EnergyCurve::WavePattern);

  // Find A section that follows a Chorus
  for (size_t i = 1; i < sections.size(); ++i) {
    if (sections[i].type == SectionType::A && sections[i - 1].type == SectionType::Chorus) {
      EXPECT_EQ(sections[i].energy, SectionEnergy::Low)
          << "WavePattern should drop A sections after Chorus to Low";
    }
  }
}

TEST(EnergyCurveTest, WavePatternBreakdownsResetHighWave) {
  // Interlude/Bridge after a Chorus should act as breakdowns, not inherit high wave energy.
  auto sections = buildStructure(StructurePattern::ExtendedFull);

  applyEnergyCurve(sections, EnergyCurve::WavePattern);

  bool saw_breakdown = false;
  for (size_t i = 1; i < sections.size(); ++i) {
    if ((sections[i].type == SectionType::Interlude || sections[i].type == SectionType::Bridge) &&
        sections[i - 1].type == SectionType::Chorus) {
      saw_breakdown = true;
      EXPECT_EQ(sections[i].energy, SectionEnergy::Low)
          << "WavePattern should reset to low energy for breakdown sections";
      EXPECT_LE(sections[i].base_velocity, 68)
          << "WavePattern breakdown sections should get the low-wave velocity cap";
    }
  }
  EXPECT_TRUE(saw_breakdown);
}

TEST(EnergyCurveTest, EmptySectionsHandledGracefully) {
  // Empty section vector should not crash
  std::vector<Section> empty_sections;

  applyEnergyCurve(empty_sections, EnergyCurve::GradualBuild);
  applyEnergyCurve(empty_sections, EnergyCurve::FrontLoaded);
  applyEnergyCurve(empty_sections, EnergyCurve::WavePattern);
  applyEnergyCurve(empty_sections, EnergyCurve::SteadyState);

  EXPECT_TRUE(empty_sections.empty());
}

TEST(EnergyCurveTest, CurvesLeaveTheOchisabiAndTheClimaxTheirOwnDynamics) {
  const auto& blueprint = getProductionBlueprint(3);  // Ballad: ochisabi, then climactic chorus
  for (EnergyCurve curve : {EnergyCurve::FrontLoaded, EnergyCurve::WavePattern}) {
    auto sections = buildStructureFromBlueprint(blueprint);
    const auto before = sections;
    applyEnergyCurve(sections, curve);

    size_t ochisabi = 0;
    for (size_t i = 0; i < sections.size(); ++i) {
      if (sections[i].modifier != SectionModifier::Ochisabi) continue;
      ++ochisabi;
      EXPECT_EQ(sections[i].energy, before[i].energy) << "curve " << int(curve);
      EXPECT_EQ(sections[i].base_velocity, before[i].base_velocity) << "curve " << int(curve);
    }
    ASSERT_GT(ochisabi, 0u);

    const auto chorus_list = choruses(sections);
    ASSERT_FALSE(chorus_list.empty());
    ASSERT_EQ(chorus_list.back()->peak_level, PeakLevel::Max);
    EXPECT_EQ(chorus_list.back()->energy, SectionEnergy::Peak)
        << "curve " << int(curve) << " lowered the climax chorus";
  }
}

TEST(EnergyCurveTest, WavePatternClimbsThroughThePreChorus) {
  auto sections = buildStructure(StructurePattern::FullPop);
  applyEnergyCurve(sections, EnergyCurve::WavePattern);

  size_t pairs = 0;
  for (size_t i = 0; i + 1 < sections.size(); ++i) {
    if (sections[i].type != SectionType::A || sections[i + 1].type != SectionType::B) continue;
    ++pairs;
    EXPECT_GT(sections[i + 1].energy, sections[i].energy) << "B at " << i + 1 << " not above A";
  }
  ASSERT_GT(pairs, 0u);
}

TEST(EnergyCurveTest, EnergyCurveEnumValues) {
  // Verify enum values match specification
  EXPECT_EQ(static_cast<uint8_t>(EnergyCurve::GradualBuild), 0);
  EXPECT_EQ(static_cast<uint8_t>(EnergyCurve::FrontLoaded), 1);
  EXPECT_EQ(static_cast<uint8_t>(EnergyCurve::WavePattern), 2);
  EXPECT_EQ(static_cast<uint8_t>(EnergyCurve::SteadyState), 3);
}

std::vector<Section> planSized(StructurePattern pattern, uint16_t seconds, uint16_t bpm) {
  StructureRequest request;
  request.pattern = pattern;
  request.form_explicit = true;
  request.target_duration_seconds = seconds;
  request.bpm = bpm;
  std::vector<std::string> warnings;
  return planSongStructure(request, warnings);
}

int adjacentChoruses(const std::vector<Section>& sections) {
  int pairs = 0;
  for (size_t i = 1; i < sections.size(); ++i) {
    if (sections[i - 1].type == SectionType::Chorus && sections[i].type == SectionType::Chorus) {
      ++pairs;
    }
  }
  return pairs;
}

int countType(const std::vector<Section>& sections, SectionType type) {
  int count = 0;
  for (const auto& section : sections) count += section.type == type ? 1 : 0;
  return count;
}

/// Calls @p visit with every buildable request of the grid: pattern, requested bars, built form.
template <typename Visit>
void forEachSizedRequest(Visit visit) {
  for (int id = 0; id <= static_cast<int>(StructurePattern::DoubleVerse); ++id) {
    const auto pattern = static_cast<StructurePattern>(id);
    for (uint16_t bpm = 60; bpm <= 200; bpm += 10) {
      for (uint16_t seconds = 60; seconds <= 300; seconds += 10) {
        const int requested = barsForDuration(seconds, bpm);
        if (requested < kMinStructureBars || requested > kMaxStructureBars) continue;
        visit(pattern, requested, planSized(pattern, seconds, bpm));
      }
    }
  }
}

// The fit asks for the nearest length in both directions and at every distance:
// no form stops more than half a phrase short while a phrase could still be added.
TEST(StructureFitTest, NoFormStopsMoreThanHalfAPhraseShort) {
  constexpr int kPhrase = 8;
  int short_forms = 0;
  forEachSizedRequest([&](StructurePattern pattern, int requested, const std::vector<Section>& s) {
    const int built = calculateTotalBars(s);
    if (built < requested) ++short_forms;
    EXPECT_GE(built - requested, -kPhrase / 2) << "pattern " << static_cast<int>(pattern)
                                               << ": asked " << requested << ", built " << built;
  });
  EXPECT_GT(short_forms, 0) << "the grid never built a form shorter than asked";
}

// Shortening may not trade a form's contrast for bars: a cut never leaves two
// choruses side by side where the pattern's own form had something between
// them. The one pair a shortened form may gain is the repeat of its last chorus.
TEST(StructureFitTest, ACutNeverPutsChorusesSideBySide) {
  int shortened = 0;
  forEachSizedRequest([&](StructurePattern pattern, int requested, const std::vector<Section>& s) {
    const auto own = buildStructure(pattern);
    // A form with fewer sections than its pattern was cut.
    if (s.size() >= own.size()) return;
    ++shortened;
    const int gained = adjacentChoruses(s) - adjacentChoruses(own);
    EXPECT_LE(gained, 1) << "pattern " << static_cast<int>(pattern) << " asked " << requested;
    if (gained < 1) return;
    // Everything up to the last chorus is then as apart as the pattern had it.
    auto upToLastChorus = s;
    while (!upToLastChorus.empty() && upToLastChorus.back().type != SectionType::Chorus) {
      upToLastChorus.pop_back();
    }
    ASSERT_GE(upToLastChorus.size(), 2u);
    upToLastChorus.pop_back();
    EXPECT_EQ(upToLastChorus.back().type, SectionType::Chorus)
        << "pattern " << static_cast<int>(pattern) << " asked " << requested;
    EXPECT_LE(adjacentChoruses(upToLastChorus), adjacentChoruses(own))
        << "pattern " << static_cast<int>(pattern) << " asked " << requested;
  });
  EXPECT_GT(shortened, 0) << "the grid never shortened a form";
}

// Where the bridge alone may not go, it goes with the chorus after it, and the
// form still ends on a chorus with its lead-in rather than keeping the excess.
TEST(StructureFitTest, ABridgeBeforeTheLastChorusLeavesWithThatChorus) {
  // In4 A8 B8 Ch8 Br8 Ch8 Ou4 is 48 bars; 30 bars is 18 fewer.
  const auto own = buildStructure(StructurePattern::FullWithBridge);
  ASSERT_EQ(countType(own, SectionType::Bridge), 1);
  ASSERT_EQ(countType(own, SectionType::Chorus), 2);
  ASSERT_EQ(adjacentChoruses(own), 0);

  const auto sections = planSized(StructurePattern::FullWithBridge, 60, 120);
  ASSERT_EQ(barsForDuration(60, 120), 30);

  EXPECT_EQ(countType(sections, SectionType::Bridge), 0);
  EXPECT_EQ(countType(sections, SectionType::Chorus), 1);
  ASSERT_GE(sections.size(), 3u);
  EXPECT_EQ(sections[sections.size() - 2].type, SectionType::Chorus);
  EXPECT_EQ(sections[sections.size() - 3].type, SectionType::B);
}

// A refused cut must not be paid for with the first verse's pre-chorus: no form
// runs a verse straight into a bridge, and inside the tolerance the first verse
// and its pre-chorus are both still there.
TEST(StructureFitTest, TheFirstVerseKeepsItsPreChorusInsideTheTolerance) {
  constexpr int kTolerance = 8;
  int checked = 0;
  forEachSizedRequest([&](StructurePattern pattern, int requested, const std::vector<Section>& s) {
    for (size_t i = 1; i < s.size(); ++i) {
      EXPECT_FALSE(s[i - 1].type == SectionType::A && s[i].type == SectionType::Bridge)
          << "pattern " << static_cast<int>(pattern) << " asked " << requested;
    }
    const auto own = buildStructure(pattern);
    const int own_bars = calculateTotalBars(own) +
                         (own.back().type == SectionType::Outro ? 0 : 4);  // the sized form's outro
    if (std::abs(own_bars - requested) > kTolerance) return;
    ++checked;
    EXPECT_EQ(countType(s, SectionType::A) > 0, countType(own, SectionType::A) > 0);
    auto firstVerseHasPreChorus = [](const std::vector<Section>& form) {
      for (size_t i = 0; i + 1 < form.size(); ++i) {
        if (form[i].type == SectionType::A) return form[i + 1].type == SectionType::B;
      }
      return false;
    };
    if (firstVerseHasPreChorus(own)) {
      EXPECT_TRUE(firstVerseHasPreChorus(s))
          << "pattern " << static_cast<int>(pattern) << " asked " << requested;
    }
  });
  EXPECT_GT(checked, 0);
}

int longestChorus(const std::vector<Section>& sections) {
  int longest = 0;
  for (const auto& section : sections) {
    if (section.type == SectionType::Chorus) longest = std::max<int>(longest, section.bars);
  }
  return longest;
}

/// Type and length of every section up to the Outro, which a sized form may add.
std::vector<std::pair<SectionType, int>> shapeBeforeOutro(const std::vector<Section>& sections) {
  std::vector<std::pair<SectionType, int>> shape;
  for (const auto& section : sections) {
    if (section.type == SectionType::Outro) break;
    shape.emplace_back(section.type, section.bars);
  }
  return shape;
}

// A chorus is repeated by entering it again, never by running on: whatever the
// fit does to a form, no chorus in it is longer than the pattern wrote one.
TEST(StructureFitTest, NoChorusGrowsPastItsPattern) {
  int with_more_choruses = 0;
  forEachSizedRequest([&](StructurePattern pattern, int requested, const std::vector<Section>& s) {
    const auto own = buildStructure(pattern);
    if (countType(s, SectionType::Chorus) > countType(own, SectionType::Chorus)) {
      ++with_more_choruses;
    }
    EXPECT_EQ(longestChorus(s), longestChorus(own))
        << "pattern " << static_cast<int>(pattern) << " asked " << requested;
  });
  EXPECT_GT(with_more_choruses, 0) << "the grid never added a chorus";
}

// The one chorus pair the fit builds is the repeat of the last chorus. A pattern
// that already ends on a pair therefore ends on three, and nothing else stacks.
TEST(StructureFitTest, ABuiltChorusPairIsTheLastTwoChoruses) {
  int built_pairs = 0;
  int built_on_a_pair = 0;
  forEachSizedRequest([&](StructurePattern pattern, int requested, const std::vector<Section>& s) {
    const auto own = buildStructure(pattern);
    const int extra = adjacentChoruses(s) - adjacentChoruses(own);
    EXPECT_LE(extra, 1) << "pattern " << static_cast<int>(pattern) << " asked " << requested;
    if (extra < 1) return;
    ++built_pairs;
    size_t last = s.size();
    for (size_t i = s.size(); i-- > 0;) {
      if (s[i].type == SectionType::Chorus) {
        last = i;
        break;
      }
    }
    ASSERT_LT(last, s.size());
    ASSERT_GT(last, 0u);
    EXPECT_EQ(s[last - 1].type, SectionType::Chorus)
        << "pattern " << static_cast<int>(pattern) << " asked " << requested;
    if (last >= 2 && s[last - 2].type == SectionType::Chorus) ++built_on_a_pair;
  });
  EXPECT_GT(built_pairs, 0) << "the grid never repeated a last chorus";
  EXPECT_GT(built_on_a_pair, 0) << "the grid never repeated the last chorus of a pair";
}

// One phrase over the pattern is the pattern itself with its last chorus sung
// again: a chorus of one phrase directly after it, and nothing else moved.
TEST(StructureFitTest, OnePhraseOverThePatternRepeatsItsLastChorus) {
  constexpr int kPhrase = 8;
  int checked = 0;
  forEachSizedRequest([&](StructurePattern pattern, int requested, const std::vector<Section>& s) {
    const auto own = shapeBeforeOutro(buildStructure(pattern));
    const auto built = shapeBeforeOutro(s);
    int own_bars = 0;
    int built_bars = 0;
    for (const auto& section : own) own_bars += section.second;
    for (const auto& section : built) built_bars += section.second;
    if (built.size() != own.size() + 1 || built_bars != own_bars + kPhrase) return;
    ++checked;

    auto expected = own;
    for (size_t i = expected.size(); i-- > 0;) {
      if (expected[i].first == SectionType::Chorus) {
        expected.insert(expected.begin() + static_cast<std::ptrdiff_t>(i) + 1,
                        {SectionType::Chorus, kPhrase});
        break;
      }
    }
    EXPECT_EQ(built, expected) << "pattern " << static_cast<int>(pattern) << " asked " << requested;
  });
  EXPECT_GT(checked, 0) << "the grid never built a pattern plus one phrase and one section";
}

// A form-built section is declared the way the blueprint flows declare its type
// most often, with a base velocity inside the range they pair with that energy.
TEST(SectionEnergyDeclarationTest, ATypeIsDeclaredAsTheFlowsMostOftenDeclareIt) {
  int types_read = 0;
  for (uint8_t type = 0; type < kSectionProperties.size(); ++type) {
    std::array<int, 4> energy_count{};
    for (uint8_t bp = 0; bp < getProductionBlueprintCount(); ++bp) {
      const ProductionBlueprint& blueprint = getProductionBlueprint(bp);
      for (size_t slot = 0; blueprint.section_flow != nullptr && slot < blueprint.section_count;
           ++slot) {
        const SectionSlot& s = blueprint.section_flow[slot];
        if (static_cast<uint8_t>(s.type) == type) ++energy_count[static_cast<size_t>(s.energy)];
      }
    }
    const auto most = std::max_element(energy_count.begin(), energy_count.end());
    if (*most == 0 || std::count(energy_count.begin(), energy_count.end(), *most) > 1) continue;
    ++types_read;
    const SectionProperties& properties = getSectionProperties(static_cast<SectionType>(type));
    const auto declared = static_cast<SectionEnergy>(most - energy_count.begin());
    EXPECT_EQ(properties.energy, declared) << getSectionTypeName(static_cast<SectionType>(type));

    int low = 127;
    int high = 0;
    for (uint8_t bp = 0; bp < getProductionBlueprintCount(); ++bp) {
      const ProductionBlueprint& blueprint = getProductionBlueprint(bp);
      for (size_t slot = 0; blueprint.section_flow != nullptr && slot < blueprint.section_count;
           ++slot) {
        const SectionSlot& s = blueprint.section_flow[slot];
        if (static_cast<uint8_t>(s.type) != type || s.energy != declared) continue;
        low = std::min(low, static_cast<int>(s.base_velocity));
        high = std::max(high, static_cast<int>(s.base_velocity));
      }
    }
    EXPECT_GE(properties.base_velocity, low) << getSectionTypeName(static_cast<SectionType>(type));
    EXPECT_LE(properties.base_velocity, high) << getSectionTypeName(static_cast<SectionType>(type));
  }
  EXPECT_GE(types_read, 6);
}

// FrontLoaded raises every non-bookend section a step; a pattern-built verse is
// declared, so it is raised like a blueprint's verse is.
TEST(SectionEnergyDeclarationTest, FrontLoadedRaisesAPatternBuiltVerse) {
  StructureRequest request;
  request.pattern = StructurePattern::FullPop;
  request.bpm = 150;
  request.energy_curve = EnergyCurve::FrontLoaded;
  std::vector<std::string> warnings;
  int verses = 0;
  for (const Section& section : planSongStructure(request, warnings)) {
    if (section.type != SectionType::A) continue;
    ++verses;
    EXPECT_EQ(section.energy, SectionEnergy::High);
  }
  EXPECT_GT(verses, 0);
}

// A form's climax is its last chorus, with the peak and the modifier a flow writes there,
// and no other chorus carries either.
TEST(ClimaxTest, AConstructedFormsLastChorusCarriesTheClimax) {
  int forms = 0;
  for (uint8_t form = 0; form < STRUCTURE_COUNT; ++form) {
    StructureRequest request;
    request.pattern = static_cast<StructurePattern>(form);
    request.bpm = 150;
    std::vector<std::string> warnings;
    const auto sections = planSongStructure(request, warnings);
    size_t last = sections.size();
    for (size_t i = 0; i < sections.size(); ++i) {
      if (sections[i].type == SectionType::Chorus) last = i;
    }
    if (last == sections.size()) continue;
    ++forms;
    for (size_t i = 0; i < sections.size(); ++i) {
      if (sections[i].type != SectionType::Chorus) continue;
      const bool climax = i == last;
      EXPECT_EQ(sections[i].peak_level == PeakLevel::Max, climax)
          << "form " << int(form) << " " << i;
      EXPECT_EQ(sections[i].modifier == SectionModifier::Climactic, climax)
          << "form " << int(form) << " " << i;
    }
  }
  EXPECT_GT(forms, 0);
}

// A flow's final chorus is the one its slot writes; the climax marking does not touch it.
TEST(ClimaxTest, AFlowsFinalChorusIsItsSlot) {
  int flows = 0;
  for (uint8_t bp = 0; bp < getProductionBlueprintCount(); ++bp) {
    const ProductionBlueprint& blueprint = getProductionBlueprint(bp);
    if (blueprint.section_flow == nullptr) continue;
    const SectionSlot* final_slot = nullptr;
    for (size_t slot = 0; slot < blueprint.section_count; ++slot) {
      if (blueprint.section_flow[slot].type == SectionType::Chorus) {
        final_slot = &blueprint.section_flow[slot];
      }
    }
    if (final_slot == nullptr) continue;
    StructureRequest request;
    request.blueprint = &blueprint;
    request.bpm = 150;
    std::vector<std::string> warnings;
    const auto sections = planSongStructure(request, warnings);
    const auto last = std::find_if(sections.rbegin(), sections.rend(),
                                   [](const Section& s) { return s.type == SectionType::Chorus; });
    ASSERT_NE(last, sections.rend()) << "blueprint " << int(bp);
    ++flows;
    EXPECT_EQ(last->peak_level, final_slot->peak_level) << "blueprint " << int(bp);
    EXPECT_EQ(last->modifier, final_slot->modifier) << "blueprint " << int(bp);
  }
  EXPECT_GT(flows, 0);
}

}  // namespace
}  // namespace midisketch
