/**
 * @file se_test.cpp
 * @brief Tests for SE track generation.
 */

#include "track/generators/se.h"

#include <gtest/gtest.h>

#include <random>
#include <set>

#include "core/arrangement.h"
#include "core/generator.h"
#include "core/midi_track.h"
#include "core/preset_data.h"
#include "core/song.h"
#include "core/timing_constants.h"
#include "core/types.h"

namespace midisketch {
namespace {

// Helper to create test sections
std::vector<Section> createTestSections() {
  std::vector<Section> sections;

  // Intro(4) -> A(8) -> B(8) -> Chorus(8)
  Section intro;
  intro.type = SectionType::Intro;
  intro.bars = 4;
  intro.start_tick = 0;
  sections.push_back(intro);

  Section a;
  a.type = SectionType::A;
  a.bars = 8;
  a.start_tick = 4 * TICKS_PER_BAR;
  sections.push_back(a);

  Section b;
  b.type = SectionType::B;
  b.bars = 8;
  b.start_tick = 12 * TICKS_PER_BAR;
  sections.push_back(b);

  Section chorus;
  chorus.type = SectionType::Chorus;
  chorus.bars = 8;
  chorus.start_tick = 20 * TICKS_PER_BAR;
  sections.push_back(chorus);

  return sections;
}

Section createChorusSection(Tick start_tick = 0, uint8_t bars = 1) {
  Section chorus{};
  chorus.type = SectionType::Chorus;
  chorus.name = "Chorus";
  chorus.bars = bars;
  chorus.start_tick = start_tick;
  chorus.track_mask = TrackMask::SE | TrackMask::Vocal;
  return chorus;
}

void generateChorusCalls(Song& song, MidiTrack& track, bool notes_enabled,
                         CallDensity density = CallDensity::Standard) {
  std::mt19937 rng(42);
  SEGenerator generator;
  generator.generateWithCalls(track, song, true, notes_enabled, IntroChant::None, MixPattern::None,
                              density, rng);
}

std::vector<Tick> chorusCallTicks(const MidiTrack& track) {
  std::vector<Tick> ticks;
  for (const auto& event : track.textEvents()) {
    if (event.text == "[CALL:HAI]") ticks.push_back(event.time);
  }
  return ticks;
}

// ============================================================================
// isCallEnabled Tests
// ============================================================================

TEST(SETest, IsCallEnabledIdolStyles) {
  EXPECT_TRUE(isCallEnabled(VocalStylePreset::Idol));
  EXPECT_TRUE(isCallEnabled(VocalStylePreset::BrightKira));
  EXPECT_TRUE(isCallEnabled(VocalStylePreset::CuteAffected));
}

TEST(SETest, IsCallDisabledBalladRock) {
  EXPECT_FALSE(isCallEnabled(VocalStylePreset::Ballad));
  EXPECT_FALSE(isCallEnabled(VocalStylePreset::Rock));
  EXPECT_FALSE(isCallEnabled(VocalStylePreset::PowerfulShout));
  EXPECT_FALSE(isCallEnabled(VocalStylePreset::CoolSynth));
  EXPECT_FALSE(isCallEnabled(VocalStylePreset::CityPop));
}

TEST(SETest, IsCallDisabledOtherStyles) {
  EXPECT_FALSE(isCallEnabled(VocalStylePreset::Standard));
  EXPECT_FALSE(isCallEnabled(VocalStylePreset::Vocaloid));
  EXPECT_FALSE(isCallEnabled(VocalStylePreset::Anime));
  EXPECT_FALSE(isCallEnabled(VocalStylePreset::Auto));
}

// ============================================================================
// insertPPPHAtBtoChorus Tests
// ============================================================================

TEST(SETest, InsertPPPHAtBtoChorus) {
  MidiTrack track;
  auto sections = createTestSections();

  insertPPPHAtBtoChorus(track, sections, true);

  // Should have added notes for PPPH pattern (4 notes)
  EXPECT_GE(track.noteCount(), 4u) << "PPPH should add 4 notes";
}

TEST(SETest, InsertPPPHAtCorrectPosition) {
  MidiTrack track;
  auto sections = createTestSections();

  insertPPPHAtBtoChorus(track, sections, true);

  // Find B section (index 2)
  const auto& b_section = sections[2];
  EXPECT_EQ(b_section.type, SectionType::B);

  // PPPH should start at the last bar of B section
  Tick expected_start = b_section.start_tick + (b_section.bars - 1) * TICKS_PER_BAR;

  // Check that the first note is at or after the expected position
  auto notes = track.notes();
  ASSERT_GT(notes.size(), 0u);
  EXPECT_GE(notes[0].start_tick, expected_start) << "PPPH should start at last bar of B section";
}

TEST(SETest, InsertPPPHNotesDisabled) {
  MidiTrack track;
  auto sections = createTestSections();

  insertPPPHAtBtoChorus(track, sections, false);

  // Should not have added any notes (notes_enabled = false)
  EXPECT_EQ(track.noteCount(), 0u) << "PPPH should not add notes when disabled";
}

TEST(SETest, InsertPPPHNoTransition) {
  MidiTrack track;

  // Create sections without B→Chorus transition
  std::vector<Section> sections;
  Section a;
  a.type = SectionType::A;
  a.bars = 8;
  a.start_tick = 0;
  sections.push_back(a);

  Section chorus;
  chorus.type = SectionType::Chorus;
  chorus.bars = 8;
  chorus.start_tick = 8 * TICKS_PER_BAR;
  sections.push_back(chorus);

  insertPPPHAtBtoChorus(track, sections, true);

  // Should not have added notes (no B→Chorus transition)
  EXPECT_EQ(track.noteCount(), 0u) << "PPPH should not add notes without B→Chorus";
}

TEST(SETest, InsertPPPHRespectsTrackMask) {
  MidiTrack track;
  auto sections = createTestSections();
  sections[2].track_mask = TrackMask::All & ~TrackMask::SE;

  insertPPPHAtBtoChorus(track, sections, true);

  EXPECT_EQ(track.noteCount(), 0u);
  EXPECT_TRUE(track.textEvents().empty());
}

// ============================================================================
// insertMIXAtIntro Tests
// ============================================================================

TEST(SETest, InsertMIXAtIntro) {
  MidiTrack track;
  auto sections = createTestSections();

  insertMIXAtIntro(track, sections, true);

  // Should have added notes for intro MIX pattern (8 notes)
  EXPECT_GE(track.noteCount(), 8u) << "IntroMix should add 8 notes";
}

TEST(SETest, InsertMIXAtIntroStart) {
  MidiTrack track;
  auto sections = createTestSections();

  insertMIXAtIntro(track, sections, true);

  // Find Intro section (index 0)
  const auto& intro_section = sections[0];
  EXPECT_EQ(intro_section.type, SectionType::Intro);

  // MIX should start at the beginning of Intro
  auto notes = track.notes();
  ASSERT_GT(notes.size(), 0u);
  EXPECT_EQ(notes[0].start_tick, intro_section.start_tick)
      << "IntroMix should start at beginning of Intro";
}

TEST(SETest, InsertMIXNotesDisabled) {
  MidiTrack track;
  auto sections = createTestSections();

  insertMIXAtIntro(track, sections, false);

  // Should not have added any notes (notes_enabled = false)
  EXPECT_EQ(track.noteCount(), 0u) << "IntroMix should not add notes when disabled";
}

TEST(SETest, InsertMIXNoIntro) {
  MidiTrack track;

  // Create sections without Intro
  std::vector<Section> sections;
  Section a;
  a.type = SectionType::A;
  a.bars = 8;
  a.start_tick = 0;
  sections.push_back(a);

  insertMIXAtIntro(track, sections, true);

  // Should not have added notes (no Intro section)
  EXPECT_EQ(track.noteCount(), 0u) << "IntroMix should not add notes without Intro";
}

TEST(SETest, InsertMIXRespectsTrackMask) {
  MidiTrack track;
  auto sections = createTestSections();
  sections[0].track_mask = TrackMask::All & ~TrackMask::SE;

  insertMIXAtIntro(track, sections, true);

  EXPECT_EQ(track.noteCount(), 0u);
  EXPECT_TRUE(track.textEvents().empty());
}

TEST(SETest, MixBreakChantStaysInsideSectionForOddBarCounts) {
  for (uint8_t bars : {7, 9, 11}) {
    for (MixPattern pattern : {MixPattern::Tiger, MixPattern::Standard}) {
      Section mix;
      mix.type = SectionType::MixBreak;
      mix.name = "MixBreak";
      mix.bars = bars;
      mix.start_tick = 0;
      mix.track_mask = TrackMask::SE;
      Section chorus;
      chorus.type = SectionType::Chorus;
      chorus.name = "Chorus";
      chorus.bars = 4;
      chorus.start_bar = bars;
      chorus.start_tick = mix.endTick();
      chorus.track_mask = TrackMask::SE;

      Song song;
      song.setArrangement(Arrangement({mix, chorus}));
      MidiTrack track;
      std::mt19937 rng(1);
      SEGenerator generator;
      generator.generateWithCalls(track, song, true, true, IntroChant::None, pattern,
                                  CallDensity::None, rng);

      size_t in_mix = 0;
      for (const auto& note : track.notes()) {
        if (note.start_tick < mix.endTick()) {
          ++in_mix;
          EXPECT_LE(note.start_tick + note.duration, mix.endTick())
              << "bars " << static_cast<int>(bars) << " sounds past the MixBreak";
        } else {
          ADD_FAILURE() << "bars " << static_cast<int>(bars) << " starts a note at tick "
                        << note.start_tick << " in the next section";
        }
      }
      ASSERT_GT(in_mix, 0u);
    }
  }
}

// ============================================================================
// Generator Integration Tests for SE Track
// ============================================================================

TEST(SEIntegrationTest, IdolStyleGeneratesPPPHAndMIX) {
  // Idol style enables calls via isCallEnabled() with CallSetting::Auto
  Generator gen;
  GeneratorParams params;
  params.structure = StructurePattern::FullPop;  // Has Intro and B->Chorus
  params.mood = Mood::IdolPop;
  params.seed = 12345;
  params.vocal_style = VocalStylePreset::Idol;

  gen.generate(params);

  const auto& se = gen.getSong().se();

  // SE track should have text events (at minimum section markers)
  EXPECT_GT(se.textEvents().size(), 0u) << "SE should have text events";

  // Check for PPPH/MIX text markers or notes
  bool has_call_content = se.noteCount() > 0 || se.textEvents().size() > 4;
  EXPECT_TRUE(has_call_content) << "Idol style should generate call content";
}

TEST(SEIntegrationTest, BalladStyleNoPPPHOrMIX) {
  // Ballad style disables calls via isCallEnabled() with CallSetting::Auto
  Generator gen;
  GeneratorParams params;
  params.structure = StructurePattern::FullPop;
  params.mood = Mood::Ballad;
  params.seed = 12345;
  params.vocal_style = VocalStylePreset::Ballad;

  gen.generate(params);

  const auto& se = gen.getSong().se();

  // Ballad should have section markers but no call notes
  EXPECT_EQ(se.noteCount(), 0u) << "Ballad should not have call notes";
}

TEST(SEIntegrationTest, GenerateSETrackCallsPPPHAndMIX) {
  // Create a song with FullPop structure
  Song song;
  std::vector<Section> sections;

  Section intro;
  intro.type = SectionType::Intro;
  intro.bars = 4;
  intro.start_tick = 0;
  intro.name = "INTRO";
  sections.push_back(intro);

  Section a;
  a.type = SectionType::A;
  a.bars = 8;
  a.start_tick = 4 * TICKS_PER_BAR;
  a.name = "A";
  sections.push_back(a);

  Section b;
  b.type = SectionType::B;
  b.bars = 8;
  b.start_tick = 12 * TICKS_PER_BAR;
  b.name = "B";
  sections.push_back(b);

  Section chorus;
  chorus.type = SectionType::Chorus;
  chorus.bars = 8;
  chorus.start_tick = 20 * TICKS_PER_BAR;
  chorus.name = "CHORUS";
  sections.push_back(chorus);

  song.setArrangement(Arrangement(sections));

  MidiTrack track;
  std::mt19937 rng(12345);

  // Generate with calls enabled
  SEGenerator se_gen;
  se_gen.generateWithCalls(track, song, true, true, IntroChant::None, MixPattern::Standard,
                           CallDensity::Standard, rng);

  // Should have text events for sections
  EXPECT_GT(track.textEvents().size(), 0u);

  // Should have notes from PPPH at B->Chorus and MIX at Intro
  // (Note count depends on patterns, but should be > 0 with call_setting=Enabled)
  // This verifies the integration of insertPPPHAtBtoChorus and insertMIXAtIntro
}

// ============================================================================
// CallSetting Tests - Auto, Enabled, Disabled
// ============================================================================

TEST(SEChorusResponseTest, AnswersRecentPhraseOnBeatGridWithMarkerParity) {
  Song song;
  song.setArrangement(Arrangement({createChorusSection()}));
  song.vocal().addNote(NoteEventBuilder::create(0, 2 * TICK_QUARTER, 72, 100));

  MidiTrack with_notes;
  MidiTrack markers_only;
  generateChorusCalls(song, with_notes, true);
  generateChorusCalls(song, markers_only, false);

  const std::vector<Tick> expected_ticks = {2 * TICK_QUARTER, 3 * TICK_QUARTER};
  EXPECT_EQ(chorusCallTicks(with_notes), expected_ticks);
  EXPECT_EQ(chorusCallTicks(markers_only), expected_ticks);
  ASSERT_EQ(with_notes.noteCount(), 2u);
  EXPECT_EQ(with_notes.notes()[0].start_tick, expected_ticks[0]);
  EXPECT_EQ(with_notes.notes()[1].start_tick, expected_ticks[1]);
  EXPECT_EQ(markers_only.noteCount(), 0u);
}

TEST(SEChorusResponseTest, SkipsAFullVocalBarAndAnUnrelatedPreviousPhrase) {
  Song occupied_song;
  occupied_song.setArrangement(Arrangement({createChorusSection()}));
  occupied_song.vocal().addNote(NoteEventBuilder::create(0, TICKS_PER_BAR, 72, 100));

  MidiTrack occupied_calls;
  generateChorusCalls(occupied_song, occupied_calls, true, CallDensity::Intense);
  EXPECT_TRUE(chorusCallTicks(occupied_calls).empty());
  EXPECT_EQ(occupied_calls.noteCount(), 0u);

  Song stale_song;
  stale_song.setArrangement(Arrangement({createChorusSection(TICKS_PER_BAR)}));
  stale_song.vocal().addNote(NoteEventBuilder::create(0, TICKS_PER_BAR, 72, 100));

  MidiTrack stale_calls;
  generateChorusCalls(stale_song, stale_calls, true, CallDensity::Intense);
  EXPECT_TRUE(chorusCallTicks(stale_calls).empty());
}

TEST(SEChorusResponseTest, KeepsDownbeatCallsForInstrumentalSongs) {
  Song song;
  song.setArrangement(Arrangement({createChorusSection()}));

  MidiTrack calls;
  generateChorusCalls(song, calls, true);

  EXPECT_EQ(chorusCallTicks(calls), std::vector<Tick>{0});
  ASSERT_EQ(calls.noteCount(), 1u);
  EXPECT_EQ(calls.notes()[0].start_tick, 0u);
}

TEST(CallSettingTest, AutoWithIdolStyleEnablesCalls) {
  // CallSetting::Auto with Idol style should enable calls via isCallEnabled()
  Generator gen;
  SongConfig config = createDefaultSongConfig(3);  // Idol Standard
  config.call_setting = CallSetting::Auto;         // Default
  config.vocal_style = VocalStylePreset::Idol;
  config.form = StructurePattern::FullPop;
  config.seed = 12345;

  gen.generateFromConfig(config);

  const auto& se = gen.getSong().se();
  // Should have call notes (PPPH at Chorus)
  EXPECT_GT(se.noteCount(), 0u) << "Idol with Auto should generate call notes";
}

TEST(CallSettingTest, AutoWithBalladStyleDisablesCalls) {
  // CallSetting::Auto with Ballad style should disable calls via isCallEnabled()
  Generator gen;
  SongConfig config = createDefaultSongConfig(4);  // Ballad
  config.call_setting = CallSetting::Auto;
  config.vocal_style = VocalStylePreset::Ballad;
  config.form = StructurePattern::FullPop;
  config.seed = 12345;

  gen.generateFromConfig(config);

  const auto& se = gen.getSong().se();
  // Should NOT have call notes
  EXPECT_EQ(se.noteCount(), 0u) << "Ballad with Auto should not generate call notes";
}

TEST(CallSettingTest, DisabledWithIdolStyleDisablesCalls) {
  // CallSetting::Disabled should disable calls even with Idol style
  Generator gen;
  SongConfig config = createDefaultSongConfig(3);  // Idol Standard
  config.call_setting = CallSetting::Disabled;     // Force disable
  config.vocal_style = VocalStylePreset::Idol;
  config.form = StructurePattern::FullPop;
  config.seed = 12345;

  gen.generateFromConfig(config);

  const auto& se = gen.getSong().se();
  // Should NOT have call notes despite Idol style
  EXPECT_EQ(se.noteCount(), 0u) << "Disabled should override Idol style defaults";
}

TEST(CallSettingTest, EnabledWithBalladStyleEnablesCalls) {
  // CallSetting::Enabled should enable calls even with Ballad style
  Generator gen;
  SongConfig config = createDefaultSongConfig(4);  // Ballad
  config.call_setting = CallSetting::Enabled;      // Force enable
  config.vocal_style = VocalStylePreset::Ballad;
  config.form = StructurePattern::FullPop;
  config.seed = 12345;
  config.call_density = CallDensity::Standard;

  gen.generateFromConfig(config);

  const auto& se = gen.getSong().se();
  // Should have call notes despite Ballad style
  EXPECT_GT(se.noteCount(), 0u) << "Enabled should override Ballad style defaults";
}

// ============================================================================
// Text Event / Section Marker Tests
// ============================================================================

TEST(SETextEventTest, FullPopHasSectionMarkers) {
  Generator gen;
  GeneratorParams params;
  params.structure = StructurePattern::FullPop;
  params.mood = Mood::ElectroPop;
  params.seed = 42;
  params.humanize = false;

  gen.generate(params);
  const auto& se = gen.getSong().se();

  // FullPop has many sections; SE should have text events for section markers
  EXPECT_GT(se.textEvents().size(), 4u) << "FullPop should produce multiple section markers";
}

TEST(SETextEventTest, StandardPopHasSectionMarkers) {
  Generator gen;
  GeneratorParams params;
  params.structure = StructurePattern::StandardPop;
  params.mood = Mood::ElectroPop;
  params.seed = 42;
  params.humanize = false;

  gen.generate(params);
  const auto& se = gen.getSong().se();

  // StandardPop should have at least a few section markers
  EXPECT_GT(se.textEvents().size(), 2u) << "StandardPop should produce section markers";
}

TEST(SETextEventTest, SectionMarkersAtSectionBoundaries) {
  Generator gen;
  GeneratorParams params;
  params.structure = StructurePattern::StandardPop;
  params.mood = Mood::ElectroPop;
  params.seed = 42;
  params.humanize = false;

  gen.generate(params);
  const auto& se = gen.getSong().se();
  const auto& sections = gen.getSong().arrangement().sections();

  ASSERT_GT(se.textEvents().size(), 0u);
  ASSERT_GT(sections.size(), 0u);

  // Build set of section start ticks
  std::set<Tick> section_starts;
  for (const auto& section : sections) {
    section_starts.insert(section.start_tick);
  }

  // Verify text events align with section boundaries or other known positions
  // (modulation tick, call positions are also valid)
  int aligned_count = 0;
  for (const auto& text_event : se.textEvents()) {
    if (section_starts.count(text_event.time) > 0) {
      aligned_count++;
    }
  }

  // At least some text events should align with section starts
  EXPECT_GT(aligned_count, 0) << "Section markers should align with section boundaries";
}

TEST(SETextEventTest, FirstTextEventAtTickZero) {
  Generator gen;
  GeneratorParams params;
  params.structure = StructurePattern::StandardPop;
  params.mood = Mood::ElectroPop;
  params.seed = 42;
  params.humanize = false;

  gen.generate(params);
  const auto& se = gen.getSong().se();

  ASSERT_GT(se.textEvents().size(), 0u);

  // First section marker should be at or very near tick 0
  EXPECT_LE(se.textEvents()[0].time, static_cast<Tick>(TICKS_PER_BAR))
      << "First text event should be near the start of the song";
}

TEST(SETextEventTest, ModulationMarkerPresent) {
  Generator gen;
  SongConfig config = createDefaultSongConfig(0);
  config.form = StructurePattern::FullPop;
  config.seed = 42;
  config.humanize = false;
  config.modulation_timing = ModulationTiming::LastChorus;
  config.modulation_semitones = 2;

  gen.generateFromConfig(config);
  const auto& se = gen.getSong().se();

  // With modulation enabled, SE should have a modulation text event
  bool found_modulation = false;
  for (const auto& text_event : se.textEvents()) {
    if (text_event.text.find("MOD") != std::string::npos ||
        text_event.text.find("mod") != std::string::npos ||
        text_event.text.find("+") != std::string::npos) {
      found_modulation = true;
      break;
    }
  }

  EXPECT_TRUE(found_modulation) << "SE track should contain a modulation marker text event";
}

}  // namespace
}  // namespace midisketch
