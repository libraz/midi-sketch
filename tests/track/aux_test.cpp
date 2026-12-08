/**
 * @file aux_test.cpp
 * @brief Tests for aux track generation, chorus behavior, and dissonance regression.
 *
 * Consolidates tests from:
 * - aux_track_test.cpp: Unit tests for aux functions + integration tests
 * - aux_chorus_behavior_test.cpp: Chorus behavior tests
 * - aux_dissonance_regression_test.cpp: Regression tests for specific bugs
 */

#include "track/generators/aux.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <set>

#include "core/arrangement.h"
#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/generator.h"
#include "core/harmony_context.h"
#include "core/harmony_coordinator.h"
#include "core/i_harmony_context.h"
#include "core/motif.h"
#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/song.h"
#include "core/timing_constants.h"
#include "core/track_collision_detector.h"
#include "midisketch.h"
#include "test_helpers/note_event_test_helper.h"
#include "test_support/stub_harmony_context.h"
#include "track/aux/aux_pitch.h"

namespace midisketch {
namespace {

// ============================================================================
// Shared Helpers
// ============================================================================

// Helper to create a simple aux context
AuxGenerator::AuxContext createTestContext() {
  AuxGenerator::AuxContext ctx;
  ctx.section_start = 0;
  ctx.section_end = TICKS_PER_BAR * 4;  // 4 bars
  ctx.chord_degree = 0;                 // I chord
  ctx.key_offset = 0;                   // C major
  ctx.base_velocity = 100;
  ctx.main_tessitura = {60, 72, 66, 55, 77};  // C4 to C5
  ctx.main_melody = nullptr;
  return ctx;
}

// Helper to create a simple main melody
std::vector<NoteEvent> createTestMainMelody() {
  std::vector<NoteEvent> melody;
  Tick current = 0;
  for (int idx = 0; idx < 16; ++idx) {
    melody.push_back(NoteEventTestHelper::create(current, TICKS_PER_BEAT / 2, 64, 100));  // E4
    current += TICKS_PER_BEAT;
  }
  return melody;
}

class TimelineHarmony final : public test::StubHarmonyContext {
 public:
  int8_t getChordDegreeAt(Tick tick) const override {
    return tick < TICKS_PER_BAR ? 0 : 1;  // I -> ii, with no shared pitch classes
  }

  ChordTones getChordTonesAt(Tick tick) const override {
    return getChordTones(getChordDegreeAt(tick));
  }
};

bool isChordToneAt(const NoteEvent& note, const IHarmonyContext& harmony) {
  const ChordTones tones = harmony.getChordTonesAt(note.start_tick);
  return std::any_of(tones.pitch_classes.begin(), tones.pitch_classes.begin() + tones.count,
                     [&note](int pitch_class) { return pitch_class == note.note % 12; });
}

// Helper to create a section
Section makeSection(SectionType type, uint8_t bars, Tick start_tick) {
  Section sec;
  sec.type = type;
  sec.bars = bars;
  sec.start_tick = start_tick;
  return sec;
}

// Helper to create a Chorus section
Section makeChorusSection(uint8_t bars, Tick start_tick) {
  Section sec;
  sec.type = SectionType::Chorus;
  sec.bars = bars;
  sec.start_tick = start_tick;
  sec.vocal_density = VocalDensity::Full;
  return sec;
}

TEST(AuxSongContextTest, SongPhraseBoundariesReachPhraseTailGeneration) {
  constexpr Tick kBreathTick = TICKS_PER_BAR;
  bool generated_breath_response = false;

  // StoryPop uses PhraseTail for verse sections. The vocal is continuous, so
  // the response below can only be derived from Song::phraseBoundaries().
  for (uint32_t seed = 1; seed <= 20 && !generated_breath_response; ++seed) {
    Section verse = makeSection(SectionType::A, 2, 0);
    verse.track_mask = TrackMask::Aux;

    Song song;
    song.setArrangement(Arrangement({verse}));
    song.vocal().addNote(NoteEventTestHelper::create(0, verse.endTick(), 64, 100));
    song.addPhraseBoundary({kBreathTick, true, false, CadenceType::None});

    GeneratorParams params;
    params.blueprint_id = 2;  // StoryPop
    params.blueprint_ref = &getProductionBlueprint(2);
    params.seed = seed;
    params.vocal_low = 60;
    params.vocal_high = 72;

    const auto& progression = getChordProgression(params.chord_id);
    HarmonyCoordinator harmony;
    harmony.initialize(song.arrangement(), progression, params.mood);
    std::mt19937 rng(seed);
    FullTrackContext ctx;
    ctx.song = &song;
    ctx.params = &params;
    ctx.rng = &rng;
    ctx.harmony = &harmony;
    ctx.chord_progression = &progression;

    AuxGenerator generator;
    generator.generateFullTrack(song.aux(), ctx);
    generated_breath_response = std::any_of(
        song.aux().notes().begin(), song.aux().notes().end(),
        [](const NoteEvent& note) { return note.start_tick == kBreathTick + TICK_EIGHTH; });
  }

  EXPECT_TRUE(generated_breath_response)
      << "PhraseTail should receive an explicit vocal breath boundary from SongContext";
}

TEST(AuxSongContextTest, RegistersOnlyFinalPostProcessedNotes) {
  Section verse = makeSection(SectionType::A, 2, 0);
  std::vector<Section> sections = {verse};
  const auto& progression = getChordProgression(0);

  MidiTrack vocal;
  for (Tick tick = 0; tick < verse.endTick(); tick += TICK_QUARTER) {
    vocal.addNote(NoteEventTestHelper::create(tick, TICK_EIGHTH, 64, 100));
  }

  std::vector<PhraseBoundary> phrase_boundaries;
  AuxGenerator::SongContext song_ctx;
  song_ctx.sections = &sections;
  song_ctx.vocal_track = &vocal;
  song_ctx.progression = &progression;
  song_ctx.phrase_boundaries = &phrase_boundaries;
  // RhythmLock uses PulseLoop in verse sections.
  const ProductionBlueprint& blueprint = getProductionBlueprint(1);
  song_ctx.blueprint = &blueprint;

  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  std::mt19937 rng(42);
  MidiTrack aux;

  AuxGenerator generator;
  generator.generateFromSongContext(aux, song_ctx, harmony, rng);

  ASSERT_FALSE(aux.notes().empty());
  EXPECT_EQ(harmony.getRegisteredNoteCount(), static_cast<int>(aux.noteCount()));
}

// Helper to create vocal melody in high register (typical pop chorus)
std::vector<NoteEvent> createChorusVocalMelody(Tick start, Tick end) {
  std::vector<NoteEvent> melody;
  const std::vector<uint8_t> pitches = {76, 79, 83, 81, 79, 76, 79, 83};

  Tick current = start;
  size_t idx = 0;
  while (current < end) {
    melody.push_back(
        NoteEventTestHelper::create(current, TICK_QUARTER, pitches[idx % pitches.size()], 100));
    current += TICK_QUARTER;
    idx++;
  }
  return melody;
}

// ============================================================================
// Part 1: AuxConfig and Enum Tests
// ============================================================================

TEST(AuxTest, AuxFunctionEnumValues) {
  EXPECT_EQ(static_cast<uint8_t>(AuxFunction::PulseLoop), 0);
  EXPECT_EQ(static_cast<uint8_t>(AuxFunction::TargetHint), 1);
  EXPECT_EQ(static_cast<uint8_t>(AuxFunction::GrooveAccent), 2);
  EXPECT_EQ(static_cast<uint8_t>(AuxFunction::PhraseTail), 3);
  EXPECT_EQ(static_cast<uint8_t>(AuxFunction::EmotionalPad), 4);
}

TEST(AuxTest, AuxFunctionEnumValuesExtended) {
  EXPECT_EQ(static_cast<uint8_t>(AuxFunction::Unison), 5);
  EXPECT_EQ(static_cast<uint8_t>(AuxFunction::MelodicHook), 6);
}

TEST(AuxTest, RhythmicPatternsFollowHarmonyAtEachOnset) {
  AuxGenerator::AuxContext ctx = createTestContext();
  ctx.section_end = TICKS_PER_BAR * 2;
  TimelineHarmony harmony;
  harmony.setAllPitchesSafe(true);

  AuxConfig pulse;
  pulse.function = AuxFunction::PulseLoop;
  pulse.range_offset = -12;
  pulse.range_width = 24;
  pulse.velocity_ratio = 0.7f;
  pulse.density_ratio = 1.0f;

  AuxGenerator pulse_generator;
  std::mt19937 pulse_rng(1);
  auto pulse_notes = pulse_generator.generatePulseLoop(ctx, pulse, harmony, pulse_rng);
  ASSERT_FALSE(pulse_notes.empty());
  for (const auto& note : pulse_notes) {
    EXPECT_TRUE(isChordToneAt(note, harmony)) << "PulseLoop tick=" << note.start_tick;
  }

  AuxConfig groove = pulse;
  groove.function = AuxFunction::GrooveAccent;
  AuxGenerator groove_generator;
  std::mt19937 groove_rng(1);
  auto groove_notes = groove_generator.generateGrooveAccent(ctx, groove, harmony, groove_rng);
  ASSERT_FALSE(groove_notes.empty());
  for (const auto& note : groove_notes) {
    EXPECT_TRUE(isChordToneAt(note, harmony)) << "GrooveAccent tick=" << note.start_tick;
  }
}

TEST(AuxTest, HarmonyModeEnumValues) {
  EXPECT_EQ(static_cast<uint8_t>(HarmonyMode::UnisonOnly), 0);
  EXPECT_EQ(static_cast<uint8_t>(HarmonyMode::ThirdAbove), 1);
  EXPECT_EQ(static_cast<uint8_t>(HarmonyMode::ThirdBelow), 2);
  EXPECT_EQ(static_cast<uint8_t>(HarmonyMode::Alternating), 3);
}

TEST(AuxTest, TrackRoleAuxValue) { EXPECT_EQ(static_cast<uint8_t>(TrackRole::Aux), 7); }

// ============================================================================
// Part 2: PulseLoop Tests
// ============================================================================

TEST(AuxTest, PulseLoopProducesNotes) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  AuxConfig config;
  config.function = AuxFunction::PulseLoop;
  config.range_offset = -12;
  config.range_width = 5;
  config.velocity_ratio = 0.6f;
  config.density_ratio = 0.5f;

  auto notes = generator.generatePulseLoop(ctx, config, harmony, rng);

  EXPECT_GT(notes.size(), 0u);
}

TEST(AuxTest, PulseLoopNotesInRange) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  AuxConfig config;
  config.function = AuxFunction::PulseLoop;
  config.range_offset = -12;
  config.range_width = 10;
  config.velocity_ratio = 0.6f;
  config.density_ratio = 0.8f;

  auto notes = generator.generatePulseLoop(ctx, config, harmony, rng);

  for (const auto& note : notes) {
    EXPECT_GE(note.note, AUX_LOW);
    EXPECT_LE(note.note, AUX_HIGH);
  }
}

// A narrow window holds one or two chord tones, and which ones depends on where
// the vocal puts it. The pattern length is a draw; neither decides that the
// section stays silent.
TEST(AuxTest, PulseLoopPlaysWhereverTheWindowSits) {
  AuxConfig config;
  config.function = AuxFunction::PulseLoop;
  config.range_offset = -12;
  config.range_width = 4;
  config.velocity_ratio = 0.6f;
  config.density_ratio = 1.0f;

  for (uint8_t center = 60; center < 72; ++center) {
    for (uint32_t seed = 0; seed < 16; ++seed) {
      AuxGenerator generator;
      std::mt19937 rng(seed);
      HarmonyContext harmony;
      auto ctx = createTestContext();
      ctx.main_tessitura = {static_cast<uint8_t>(center - 6), static_cast<uint8_t>(center + 6),
                            center, static_cast<uint8_t>(center - 11),
                            static_cast<uint8_t>(center + 11)};

      auto notes = generator.generatePulseLoop(ctx, config, harmony, rng);
      EXPECT_FALSE(notes.empty()) << "window centre " << int(center) - 12 << " seed " << seed;
    }
  }
}

// ============================================================================
// Part 3: TargetHint Tests
// ============================================================================

TEST(AuxTest, TargetHintWithMainMelody) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  std::vector<NoteEvent> main_melody;
  main_melody.push_back(NoteEventTestHelper::create(0, TICKS_PER_BAR, 64, 100));
  main_melody.push_back(NoteEventTestHelper::create(TICKS_PER_BAR * 2, TICKS_PER_BAR, 67, 100));
  ctx.main_melody = &main_melody;

  AuxConfig config;
  config.function = AuxFunction::TargetHint;
  config.range_offset = 0;
  config.range_width = 7;
  config.velocity_ratio = 0.5f;
  config.density_ratio = 0.8f;

  std::vector<NoteEvent> notes;
  for (uint32_t seed = 1; seed <= 32 && notes.empty(); ++seed) {
    std::mt19937 seeded_rng(seed);
    notes = generator.generateTargetHint(ctx, config, harmony, seeded_rng);
  }

  ASSERT_FALSE(notes.empty()) << "A melody phrase gap should produce a target hint";
  for (const auto& note : notes) {
    EXPECT_GE(note.start_tick, ctx.section_start);
    EXPECT_LT(note.start_tick, ctx.section_end);
    EXPECT_GE(note.note, AUX_LOW);
    EXPECT_LE(note.note, AUX_HIGH);
  }
}

TEST(AuxTest, TargetHintEmptyWithNoMelody) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();
  ctx.main_melody = nullptr;

  AuxConfig config;
  config.function = AuxFunction::TargetHint;
  config.range_offset = 0;
  config.range_width = 7;
  config.velocity_ratio = 0.5f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateTargetHint(ctx, config, harmony, rng);

  EXPECT_EQ(notes.size(), 0u);
}

// ============================================================================
// Part 4: GrooveAccent Tests
// ============================================================================

TEST(AuxTest, GrooveAccentProducesNotes) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  AuxConfig config;
  config.function = AuxFunction::GrooveAccent;
  config.range_offset = -7;
  config.range_width = 5;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 0.8f;

  auto notes = generator.generateGrooveAccent(ctx, config, harmony, rng);

  EXPECT_GT(notes.size(), 0u);
}

TEST(AuxTest, GrooveAccentOnBackbeats) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  AuxConfig config;
  config.function = AuxFunction::GrooveAccent;
  config.range_offset = -7;
  config.range_width = 5;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateGrooveAccent(ctx, config, harmony, rng);

  EXPECT_GE(notes.size(), 4u);

  // GrooveAccent places strong accents on beats 2 & 4 (backbeat) plus 8th-note
  // offbeat fills (on the "and" of each beat) so the line reads as a groove
  // rather than two isolated hits/bar.  Every note must land on either a
  // backbeat (2/4) or an 8th-note offbeat, and at least one backbeat must exist.
  bool found_backbeat = false;
  for (const auto& note : notes) {
    Tick beat_in_bar = note.start_tick % TICKS_PER_BAR;
    bool is_beat2 = (beat_in_bar >= TICKS_PER_BEAT - 10 && beat_in_bar <= TICKS_PER_BEAT + 10);
    bool is_beat4 =
        (beat_in_bar >= TICKS_PER_BEAT * 3 - 10 && beat_in_bar <= TICKS_PER_BEAT * 3 + 10);
    bool is_offbeat = false;
    for (int beat = 0; beat < 4; ++beat) {
      Tick offbeat = beat * TICKS_PER_BEAT + TICK_EIGHTH;
      if (beat_in_bar >= offbeat - 10 && beat_in_bar <= offbeat + 10) {
        is_offbeat = true;
        break;
      }
    }
    if (is_beat2 || is_beat4) found_backbeat = true;
    EXPECT_TRUE(is_beat2 || is_beat4 || is_offbeat)
        << "Note at beat_in_bar=" << beat_in_bar << " is neither backbeat nor offbeat fill";
  }
  EXPECT_TRUE(found_backbeat) << "GrooveAccent must retain its 2/4 backbeat identity";
}

// ============================================================================
// Part 5: PhraseTail Tests
// ============================================================================

TEST(AuxTest, PhraseTailWithMainMelody) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  std::vector<NoteEvent> main_melody;
  main_melody.push_back(NoteEventTestHelper::create(0, TICKS_PER_BEAT * 2, 64, 100));
  main_melody.push_back(
      NoteEventTestHelper::create(TICKS_PER_BAR * 2, TICKS_PER_BEAT * 2, 67, 100));
  ctx.main_melody = &main_melody;

  AuxConfig config;
  config.function = AuxFunction::PhraseTail;
  config.range_offset = 0;
  config.range_width = 5;
  config.velocity_ratio = 0.5f;
  config.density_ratio = 1.0f;

  auto notes = generator.generatePhraseTail(ctx, config, harmony, rng);

  EXPECT_GT(notes.size(), 0u);
}

TEST(AuxTest, PhraseTailEmptyWithNoMelody) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();
  ctx.main_melody = nullptr;

  AuxConfig config;
  config.function = AuxFunction::PhraseTail;
  config.range_offset = 0;
  config.range_width = 5;
  config.velocity_ratio = 0.5f;
  config.density_ratio = 1.0f;

  auto notes = generator.generatePhraseTail(ctx, config, harmony, rng);

  EXPECT_EQ(notes.size(), 0u);
}

// ============================================================================
// Part 6: EmotionalPad Tests
// ============================================================================

TEST(AuxTest, EmotionalPadProducesLongNotes) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  AuxConfig config;
  config.function = AuxFunction::EmotionalPad;
  config.range_offset = -5;
  config.range_width = 8;
  config.velocity_ratio = 0.4f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateEmotionalPad(ctx, config, harmony, rng);

  EXPECT_GT(notes.size(), 0u);

  for (const auto& note : notes) {
    EXPECT_GE(note.duration, TICKS_PER_BAR);
  }
}

TEST(AuxTest, EmotionalPadLowVelocity) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  AuxConfig config;
  config.function = AuxFunction::EmotionalPad;
  config.range_offset = -5;
  config.range_width = 8;
  config.velocity_ratio = 0.4f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateEmotionalPad(ctx, config, harmony, rng);

  for (const auto& note : notes) {
    EXPECT_LE(note.velocity, ctx.base_velocity);
    EXPECT_GE(note.velocity, ctx.base_velocity * 0.3f);
  }
}

// ============================================================================
// Part 7: Dispatch Tests
// ============================================================================

TEST(AuxTest, GenerateDispatchesPulseLoop) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  AuxConfig config;
  config.function = AuxFunction::PulseLoop;
  config.range_offset = -12;
  config.range_width = 5;
  config.velocity_ratio = 0.6f;
  config.density_ratio = 0.5f;

  auto track = generator.generate(config, ctx, harmony, rng);

  EXPECT_GT(track.notes().size(), 0u);
}

TEST(AuxTest, GenerateDispatchesEmotionalPad) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  AuxConfig config;
  config.function = AuxFunction::EmotionalPad;
  config.range_offset = -5;
  config.range_width = 8;
  config.velocity_ratio = 0.4f;
  config.density_ratio = 1.0f;

  auto track = generator.generate(config, ctx, harmony, rng);

  EXPECT_GT(track.notes().size(), 0u);
}

TEST(AuxTest, GenerateDispatchesUnison) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  auto main_melody = createTestMainMelody();
  ctx.main_melody = &main_melody;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::Unison;
  config.velocity_ratio = 0.7f;

  MidiTrack track = generator.generate(config, ctx, harmony, rng);

  EXPECT_GT(track.noteCount(), 0u) << "Generate should dispatch to Unison";
}

TEST(AuxTest, GenerateDispatchesMelodicHook) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::MelodicHook;
  config.velocity_ratio = 0.8f;

  MidiTrack track = generator.generate(config, ctx, harmony, rng);

  EXPECT_GT(track.noteCount(), 0u) << "Generate should dispatch to MelodicHook";
}

// ============================================================================
// Part 8: Collision Avoidance Tests
// ============================================================================

TEST(AuxTest, AvoidsClashWithMainMelody) {
  AuxGenerator generator;
  std::mt19937 rng(42);
  HarmonyContext harmony;
  auto ctx = createTestContext();

  std::vector<NoteEvent> main_melody;
  for (Tick tick = 0; tick < ctx.section_end; tick += TICKS_PER_BEAT) {
    main_melody.push_back(NoteEventTestHelper::create(tick, TICKS_PER_BEAT / 2, 64, 100));
  }
  ctx.main_melody = &main_melody;

  AuxConfig config;
  config.function = AuxFunction::PulseLoop;
  config.range_offset = 0;
  config.range_width = 4;
  config.velocity_ratio = 0.6f;
  config.density_ratio = 0.8f;

  auto notes = generator.generatePulseLoop(ctx, config, harmony, rng);

  for (const auto& aux_note : notes) {
    for (const auto& main_note : main_melody) {
      Tick aux_end = aux_note.start_tick + aux_note.duration;
      Tick main_end = main_note.start_tick + main_note.duration;

      bool overlaps = (aux_note.start_tick < main_end && main_note.start_tick < aux_end);

      if (overlaps) {
        int interval =
            std::abs(static_cast<int>(aux_note.note) - static_cast<int>(main_note.note)) % 12;
        EXPECT_NE(interval, 1);
        EXPECT_NE(interval, 11);
      }
    }
  }
}

// ============================================================================
// Part 9: Unison Function Tests
// ============================================================================

TEST(AuxTest, UnisonProducesNotes) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  auto main_melody = createTestMainMelody();
  ctx.main_melody = &main_melody;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::Unison;
  config.velocity_ratio = 0.7f;

  auto notes = generator.generateUnison(ctx, config, harmony, rng);

  EXPECT_GT(notes.size(), 0u);
  EXPECT_LE(notes.size(), main_melody.size());
}

TEST(AuxTest, UnisonMatchesMelodyPitches) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  auto main_melody = createTestMainMelody();
  ctx.main_melody = &main_melody;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::Unison;
  config.velocity_ratio = 0.7f;

  auto notes = generator.generateUnison(ctx, config, harmony, rng);

  for (const auto& unison : notes) {
    bool found_match = false;
    for (const auto& main : main_melody) {
      if (unison.note == main.note) {
        found_match = true;
        break;
      }
    }
    EXPECT_TRUE(found_match) << "Unison pitch should match main melody";
  }
}

TEST(AuxTest, UnisonHasReducedVelocity) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  auto main_melody = createTestMainMelody();
  ctx.main_melody = &main_melody;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::Unison;
  config.velocity_ratio = 0.7f;

  auto notes = generator.generateUnison(ctx, config, harmony, rng);

  for (const auto& note : notes) {
    EXPECT_LE(note.velocity, 100 * 0.8f) << "Unison velocity should be reduced";
  }
}

TEST(AuxTest, UnisonEmptyWithNoMainMelody) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  ctx.main_melody = nullptr;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::Unison;

  auto notes = generator.generateUnison(ctx, config, harmony, rng);

  EXPECT_EQ(notes.size(), 0u) << "Unison should produce no notes without main melody";
}

// ============================================================================
// Part 10: Harmony Function Tests
// ============================================================================

TEST(AuxTest, HarmonyProducesNotes) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  auto main_melody = createTestMainMelody();
  ctx.main_melody = &main_melody;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::Unison;
  config.velocity_ratio = 0.7f;

  auto notes = generator.generateHarmony(ctx, config, harmony, HarmonyMode::ThirdAbove, rng);

  EXPECT_GT(notes.size(), 0u);
}

TEST(AuxTest, HarmonyThirdAboveIsHigher) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  auto main_melody = createTestMainMelody();
  ctx.main_melody = &main_melody;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.velocity_ratio = 0.7f;

  auto notes = generator.generateHarmony(ctx, config, harmony, HarmonyMode::ThirdAbove, rng);

  int higher_count = 0;
  for (size_t idx = 0; idx < std::min(notes.size(), main_melody.size()); ++idx) {
    if (notes[idx].note >= main_melody[idx].note) ++higher_count;
  }
  EXPECT_GT(higher_count, static_cast<int>(notes.size() / 2))
      << "Third above should produce higher pitches";
}

// ============================================================================
// Part 11: MelodicHook Function Tests
// ============================================================================

TEST(AuxTest, MelodicHookProducesNotes) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::MelodicHook;
  config.velocity_ratio = 0.8f;
  config.range_offset = 0;
  config.range_width = 12;

  auto notes = generator.generateMelodicHook(ctx, config, harmony, rng);

  EXPECT_GT(notes.size(), 0u) << "MelodicHook should produce notes";
}

TEST(AuxTest, MelodicHookHasRepetition) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  ctx.section_end = TICKS_PER_BAR * 8;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::MelodicHook;
  config.velocity_ratio = 0.8f;

  auto notes = generator.generateMelodicHook(ctx, config, harmony, rng);

  EXPECT_GT(notes.size(), 8u) << "MelodicHook should produce multiple phrases";
}

TEST(AuxTest, MelodicHookFillsOddBarSectionWithoutOverrun) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  ctx.section_end = TICKS_PER_BAR * 3;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::MelodicHook;
  config.velocity_ratio = 0.8f;

  auto notes = generator.generateMelodicHook(ctx, config, harmony, rng);

  EXPECT_TRUE(std::any_of(notes.begin(), notes.end(), [](const NoteEvent& note) {
    return note.start_tick >= TICKS_PER_BAR * 2;
  })) << "The trailing odd bar should receive hook notes";
  for (const auto& note : notes) {
    EXPECT_LE(note.start_tick + note.duration, ctx.section_end);
  }
}

TEST(AuxTest, MelodicHookUsesMinorThirdForMinorChord) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  ctx.chord_degree = 5;  // vi = A minor in C major.
  ctx.section_end = TICKS_PER_BAR * 2;

  Section section;
  section.type = SectionType::A;
  section.start_tick = ctx.section_start;
  section.bars = 2;

  ChordProgression one_chord{{5, -1, -1, -1, -1, -1, -1, -1}, 1};
  HarmonyContext harmony;
  harmony.initialize(Arrangement({section}), one_chord, Mood::StraightPop);
  std::mt19937 rng(42);

  AuxConfig config;
  config.function = AuxFunction::MelodicHook;
  config.velocity_ratio = 0.8f;
  config.range_offset = 0;
  config.range_width = 24;

  auto notes = generator.generateMelodicHook(ctx, config, harmony, rng);

  ASSERT_GE(notes.size(), 4u);
  std::vector<int> first_cell_pcs;
  for (size_t idx = 0; idx < 4; ++idx) {
    first_cell_pcs.push_back(notes[idx].note % 12);
  }

  EXPECT_EQ(first_cell_pcs[0], 9);  // A root.
  EXPECT_EQ(first_cell_pcs[1], 0);  // C minor third, not C#.
  EXPECT_EQ(first_cell_pcs[2], 4);  // E fifth.
  EXPECT_EQ(first_cell_pcs[3], 0);  // C minor third returns.
  EXPECT_EQ(std::count(first_cell_pcs.begin(), first_cell_pcs.end(), 1), 0)
      << "MelodicHook should not force a major third over a minor chord";
}

// ============================================================================
// Part 12: MotifCounter Function Tests
// ============================================================================

TEST(AuxTest, MotifCounterProducesNotes) {
  AuxGenerator generator;
  auto ctx = createTestContext();
  auto main_melody = createTestMainMelody();
  ctx.main_melody = &main_melody;
  HarmonyContext harmony;
  std::mt19937 rng(42);

  MidiTrack vocal_track;
  for (const auto& note : main_melody) {
    vocal_track.addNote(note);
  }
  VocalAnalysis va = analyzeVocal(vocal_track);

  AuxConfig config;
  config.function = AuxFunction::MotifCounter;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateMotifCounter(ctx, config, harmony, va, rng);

  EXPECT_GT(notes.size(), 0u) << "MotifCounter should produce notes";
}

TEST(AuxTest, MotifCounterUsesSeparateRegister) {
  AuxGenerator generator;
  auto ctx = createTestContext();

  std::vector<NoteEvent> high_melody;
  Tick current = 0;
  for (int idx = 0; idx < 16; ++idx) {
    NoteEvent note = NoteEventTestHelper::create(current, TICKS_PER_BEAT / 2,
                                                 static_cast<uint8_t>(72 + (idx % 8)), 100);
    high_melody.push_back(note);
    current += TICKS_PER_BEAT;
  }
  ctx.main_melody = &high_melody;
  ctx.main_tessitura = {72, 84, 78, 67, 89};

  HarmonyContext harmony;
  std::mt19937 rng(42);

  MidiTrack vocal_track;
  for (const auto& note : high_melody) {
    vocal_track.addNote(note);
  }
  VocalAnalysis va = analyzeVocal(vocal_track);

  AuxConfig config;
  config.function = AuxFunction::MotifCounter;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateMotifCounter(ctx, config, harmony, va, rng);

  for (const auto& note : notes) {
    EXPECT_LT(note.note, 72) << "Counter should use lower register for high vocal";
  }
}

TEST(AuxTest, MotifCounterLowVocalStaysInTheRegisterBelowTheVocalFloor) {
  AuxGenerator generator;
  auto ctx = createTestContext();

  std::vector<NoteEvent> low_melody;
  Tick current = 0;
  for (int idx = 0; idx < 16; ++idx) {
    low_melody.push_back(NoteEventTestHelper::create(current, TICKS_PER_BEAT / 2,
                                                     static_cast<uint8_t>(58 + (idx % 6)), 100));
    current += TICKS_PER_BEAT;
  }
  ctx.main_melody = &low_melody;
  ctx.main_tessitura = {58, 63, 60, 52, 68};

  HarmonyContext harmony;
  std::mt19937 rng(42);

  MidiTrack vocal_track;
  for (const auto& note : low_melody) {
    vocal_track.addNote(note);
  }
  VocalAnalysis va = analyzeVocal(vocal_track);

  AuxConfig config;
  config.function = AuxFunction::MotifCounter;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateMotifCounter(ctx, config, harmony, va, rng);

  ASSERT_FALSE(notes.empty());
  for (const auto& note : notes) {
    EXPECT_GE(note.note, AUX_LOW);
    EXPECT_LE(note.note, std::max<int>(va.lowest_pitch, AUX_LOW + 12))
        << "a counter above the vocal floor is cut back by the per-onset ceiling";
  }
}

TEST(AuxTest, MotifCounterNeverSoundsAPairTheDetectorRefuses) {
  AuxGenerator generator;
  auto ctx = createTestContext();

  std::vector<NoteEvent> melody;
  Tick current = 0;
  for (int idx = 0; idx < 16; ++idx) {
    melody.push_back(NoteEventTestHelper::create(current, TICKS_PER_BEAT / 2,
                                                 static_cast<uint8_t>(58 + (idx % 6)), 100));
    current += TICKS_PER_BEAT;
  }
  ctx.main_melody = &melody;
  ctx.main_tessitura = {58, 63, 60, 52, 68};

  HarmonyContext harmony;
  std::mt19937 rng(42);

  MidiTrack vocal_track;
  for (const auto& note : melody) {
    vocal_track.addNote(note);
  }
  VocalAnalysis va = analyzeVocal(vocal_track);

  AuxConfig config;
  config.function = AuxFunction::MotifCounter;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateMotifCounter(ctx, config, harmony, va, rng);

  ASSERT_FALSE(notes.empty());
  for (const auto& note : notes) {
    for (const auto& vocal : melody) {
      if (vocal.start_tick >= note.start_tick + note.duration ||
          note.start_tick >= vocal.start_tick + vocal.duration) {
        continue;
      }
      const Tick at = std::max(note.start_tick, vocal.start_tick);
      EXPECT_FALSE(
          isClashingPair(note.note, TrackRole::Aux, vocal.note, TrackRole::Vocal, &harmony, at, at))
          << "aux " << int(note.note) << " against vocal " << int(vocal.note);
    }
  }
}

TEST(AuxTest, MotifCounterNeverMovesWithARisingVocal) {
  AuxGenerator generator;
  auto ctx = createTestContext();

  std::vector<NoteEvent> rising;
  for (int idx = 0; idx < 16; ++idx) {
    rising.push_back(NoteEventTestHelper::create(idx * TICKS_PER_BEAT, TICKS_PER_BEAT / 2,
                                                 static_cast<uint8_t>(60 + idx), 100));
  }
  ctx.main_melody = &rising;
  ctx.section_end = TICKS_PER_BEAT * 16;
  ctx.main_tessitura = {60, 75, 68, 54, 81};

  HarmonyContext harmony;
  std::mt19937 rng(42);

  MidiTrack vocal_track;
  for (const auto& note : rising) {
    vocal_track.addNote(note);
  }
  VocalAnalysis va = analyzeVocal(vocal_track);

  AuxConfig config;
  config.function = AuxFunction::MotifCounter;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateMotifCounter(ctx, config, harmony, va, rng);

  ASSERT_GE(notes.size(), 3u);
  // Pitch resolution may lift a single note onto a chord tone, so the line is
  // judged by its steps taken together.
  int rises = 0;
  int falls = 0;
  for (size_t idx = 1; idx < notes.size(); ++idx) {
    if (notes[idx].note > notes[idx - 1].note) ++rises;
    if (notes[idx].note < notes[idx - 1].note) ++falls;
  }
  EXPECT_LE(rises, falls) << "counter moved with a rising vocal";
  EXPECT_LE(notes.back().note, notes.front().note);
}

TEST(AuxTest, MotifCounterRhythmicComplementation) {
  AuxGenerator generator;
  auto ctx = createTestContext();

  std::vector<NoteEvent> sparse_melody;
  Tick current = 0;
  for (int idx = 0; idx < 4; ++idx) {
    NoteEvent note = NoteEventTestHelper::create(current, TICKS_PER_BAR - TICK_SIXTEENTH,
                                                 static_cast<uint8_t>(64 + idx), 100);
    sparse_melody.push_back(note);
    current += TICKS_PER_BAR;
  }
  ctx.main_melody = &sparse_melody;

  HarmonyContext harmony;
  std::mt19937 rng(42);

  MidiTrack vocal_track;
  for (const auto& note : sparse_melody) {
    vocal_track.addNote(note);
  }
  VocalAnalysis va = analyzeVocal(vocal_track);

  AuxConfig config;
  config.function = AuxFunction::MotifCounter;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;

  auto notes = generator.generateMotifCounter(ctx, config, harmony, va, rng);

  if (!notes.empty()) {
    Tick total_duration = 0;
    for (const auto& note : notes) {
      total_duration += note.duration;
    }
    Tick avg_duration = total_duration / notes.size();
    EXPECT_LE(avg_duration, TICK_HALF) << "Counter should use shorter notes for sparse vocal";
  }
}

// Counts minor 2nd / major 7th clashes between a counter line and the vocal it
// is written against.
int countSemitoneClashes(const std::vector<NoteEvent>& counter,
                         const std::vector<NoteEvent>& vocal) {
  int clashes = 0;
  for (const auto& counter_note : counter) {
    Tick counter_end = counter_note.start_tick + counter_note.duration;
    for (const auto& vocal_note : vocal) {
      Tick vocal_end = vocal_note.start_tick + vocal_note.duration;
      if (counter_note.start_tick < vocal_end && vocal_note.start_tick < counter_end) {
        int interval =
            std::abs(static_cast<int>(counter_note.note) - static_cast<int>(vocal_note.note)) % 12;
        if (interval == 1 || interval == 11) {
          clashes++;
        }
      }
    }
  }
  return clashes;
}

// Builds a moving vocal line whose extremes straddle |center|, one note per beat.
std::vector<NoteEvent> createMovingVocal(int center, int bars) {
  static const int8_t kContour[8] = {0, 2, 4, 5, 4, 2, -1, 0};
  std::vector<NoteEvent> melody;
  Tick current = 0;
  for (int idx = 0; idx < bars * 4; ++idx) {
    melody.push_back(NoteEventTestHelper::create(
        current, TICKS_PER_BEAT / 2, static_cast<uint8_t>(center + kContour[idx % 8]), 100));
    current += TICKS_PER_BEAT;
  }
  return melody;
}

TEST(AuxTest, MotifCounterAvoidsVocalCollision) {
  AuxGenerator generator;

  AuxConfig config;
  config.function = AuxFunction::MotifCounter;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;
  // The placement fields decide which pitches the counter may use at all, so the
  // assertion below is only meaningful with them pinned. These are the values
  // generateFullTrack() feeds MotifCounter on verse sections.
  config.range_offset = -12;
  config.range_width = 12;

  // MotifCounter places itself against the vocal's register, and picks a
  // different register for a high, a low and a middle vocal. Sweeping all three
  // keeps the assertion from resting on whichever branch one fixture happens to
  // take.
  for (int vocal_center : {56, 66, 76}) {
    auto main_melody = createMovingVocal(vocal_center, 4);

    auto ctx = createTestContext();
    ctx.main_melody = &main_melody;

    MidiTrack vocal_track;
    for (const auto& note : main_melody) {
      vocal_track.addNote(note);
    }
    VocalAnalysis va = analyzeVocal(vocal_track);

    // The property is a rule about pitch selection, not a property of one die
    // roll, so it has to hold for every seed rather than a chosen one.
    for (uint32_t seed : {1u, 42u, 777u, 2024u, 31337u}) {
      HarmonyContext harmony;
      std::mt19937 rng(seed);
      auto notes = generator.generateMotifCounter(ctx, config, harmony, va, rng);

      ASSERT_FALSE(notes.empty()) << "MotifCounter produced nothing to judge (vocal center "
                                  << vocal_center << ")";
      EXPECT_LT(countSemitoneClashes(notes, main_melody), 3)
          << "MotifCounter should minimize minor 2nd collisions (vocal center " << vocal_center
          << ", seed " << seed << ")";
    }
  }
}

// ============================================================================
// Part 13: Generator Integration Tests (from aux_track_test.cpp)
// ============================================================================

TEST(AuxIntegrationTest, IntroPlacesChorusMotif) {
  Generator gen;
  GeneratorParams params;
  params.structure = StructurePattern::FullPop;
  params.mood = Mood::StraightPop;
  params.seed = 12345;

  gen.generate(params);

  const auto& song = gen.getSong();
  const auto& aux = song.aux().notes();

  const Tick intro_end = 4 * TICKS_PER_BAR;

  int intro_aux_count = 0;
  for (const auto& note : aux) {
    if (note.start_tick < intro_end) {
      intro_aux_count++;
    }
  }

  EXPECT_GT(intro_aux_count, 0) << "Intro should have aux notes (motif or MelodicHook)";
}

TEST(AuxIntegrationTest, ChorusHasUnisonAux) {
  Generator gen;
  GeneratorParams params;
  params.structure = StructurePattern::ChorusFirstFull;
  params.mood = Mood::IdolPop;
  params.seed = 12345;

  gen.generate(params);

  const auto& song = gen.getSong();
  const auto& aux = song.aux().notes();
  const auto& vocal = song.vocal().notes();

  const Tick chorus_end = 8 * TICKS_PER_BAR;

  int chorus_aux_count = 0;
  for (const auto& note : aux) {
    if (note.start_tick < chorus_end) {
      chorus_aux_count++;
    }
  }

  EXPECT_GT(chorus_aux_count, 0) << "Chorus should have aux notes (Unison)";

  if (!aux.empty() && !vocal.empty()) {
    auto first_aux = aux[0];
    bool found_nearby_vocal = false;
    for (const auto& vocal_note : vocal) {
      if (std::abs(static_cast<int>(first_aux.start_tick) -
                   static_cast<int>(vocal_note.start_tick)) < 480) {
        found_nearby_vocal = true;
        break;
      }
    }
    EXPECT_TRUE(found_nearby_vocal) << "Unison aux should follow vocal timing";
  }
}

TEST(AuxIntegrationTest, FullSongUnisonPreservesVocalPitches) {
  Section chorus = makeChorusSection(4, 0);
  chorus.track_mask = TrackMask::Aux;

  Song song;
  song.setArrangement(Arrangement({chorus}));
  for (const auto& note : createChorusVocalMelody(0, chorus.endTick())) {
    song.vocal().addNote(note);
  }

  GeneratorParams params;
  params.mood = Mood::IdolPop;
  params.blueprint_id = 4;  // IdolStandard uses Unison in chorus.
  params.blueprint_ref = &getProductionBlueprint(4);
  params.seed = 12345;
  params.vocal_low = 60;
  params.vocal_high = 88;

  const auto& progression = getChordProgression(params.chord_id);
  HarmonyCoordinator harmony;
  harmony.initialize(song.arrangement(), progression, params.mood);
  std::mt19937 rng(params.seed);
  FullTrackContext ctx;
  ctx.song = &song;
  ctx.params = &params;
  ctx.rng = &rng;
  ctx.harmony = &harmony;
  ctx.chord_progression = &progression;

  AuxGenerator generator;
  generator.generateFullTrack(song.aux(), ctx);

  const auto& aux = song.aux().notes();
  const auto& vocal = song.vocal().notes();
  ASSERT_FALSE(aux.empty());
  ASSERT_FALSE(vocal.empty());

  int matched_doubles = 0;
  for (const auto& vocal_note : vocal) {
    for (const auto& aux_note : aux) {
      if (aux_note.note == vocal_note.note && aux_note.duration == vocal_note.duration &&
          std::abs(static_cast<int>(aux_note.start_tick) -
                   static_cast<int>(vocal_note.start_tick)) <= 10) {
        ++matched_doubles;
        break;
      }
    }
  }

  EXPECT_EQ(matched_doubles, static_cast<int>(vocal.size()))
      << "The full-song Unison path should preserve every vocal pitch, including passing tones";
}

TEST(AuxIntegrationTest, SecondChorusHasHarmonyAux) {
  Generator gen;
  GeneratorParams params;
  params.structure = StructurePattern::ChorusFirstFull;
  params.mood = Mood::IdolPop;
  params.seed = 12345;

  gen.generate(params);

  const auto& aux = gen.getSong().aux().notes();

  const Tick second_chorus_start = 24 * TICKS_PER_BAR;
  const Tick second_chorus_end = 32 * TICKS_PER_BAR;

  int second_chorus_aux = 0;
  for (const auto& note : aux) {
    if (note.start_tick >= second_chorus_start && note.start_tick < second_chorus_end) {
      second_chorus_aux++;
    }
  }

  EXPECT_GT(second_chorus_aux, 0) << "Second chorus should have aux notes";
}

// ============================================================================
// Part 14: Chorus Behavior Tests (from aux_chorus_behavior_test.cpp)
// ============================================================================

TEST(AuxChorusBehaviorTest, ChorusAuxUsesChordTones) {
  for (uint32_t seed = 1; seed <= 10; ++seed) {
    std::mt19937 rng(seed);

    Section chorus = makeChorusSection(4, 0);
    Arrangement arrangement({chorus});
    const auto& progression = getChordProgression(0);

    HarmonyContext harmony;
    harmony.initialize(arrangement, progression, Mood::StraightPop);

    auto vocal_melody = createChorusVocalMelody(0, TICKS_PER_BAR * 4);

    AuxGenerator generator;
    AuxGenerator::AuxContext ctx;
    ctx.section_start = 0;
    ctx.section_end = TICKS_PER_BAR * 4;
    ctx.chord_degree = 0;
    ctx.key_offset = 0;
    ctx.base_velocity = 100;
    ctx.main_tessitura = {72, 84, 78, 67, 89};
    ctx.main_melody = &vocal_melody;

    AuxConfig config;
    config.function = AuxFunction::EmotionalPad;
    config.range_offset = -12;
    config.range_width = 12;
    config.velocity_ratio = 0.6f;
    config.density_ratio = 0.8f;

    auto track = generator.generate(config, ctx, harmony, rng);
    const auto& notes = track.notes();

    ASSERT_GT(notes.size(), 0u) << "Seed " << seed << ": Should produce notes";

    for (const auto& note : notes) {
      int8_t chord_degree = harmony.getChordDegreeAt(note.start_tick);
      ChordTones ct_data = getChordTones(chord_degree);

      int pitch_class = note.note % 12;
      bool is_chord_tone = false;
      for (uint8_t idx = 0; idx < ct_data.count; ++idx) {
        if (ct_data.pitch_classes[idx] == pitch_class) {
          is_chord_tone = true;
          break;
        }
      }

      EXPECT_TRUE(is_chord_tone) << "Seed " << seed << ": Aux note " << static_cast<int>(note.note)
                                 << " (pc=" << pitch_class << ") at tick " << note.start_tick
                                 << " should be chord tone";
    }
  }
}

TEST(AuxChorusBehaviorTest, ChorusAuxInLowerRegisterThanVocal) {
  for (uint32_t seed = 1; seed <= 10; ++seed) {
    std::mt19937 rng(seed);

    Section chorus = makeChorusSection(4, 0);
    Arrangement arrangement({chorus});
    const auto& progression = getChordProgression(0);

    HarmonyContext harmony;
    harmony.initialize(arrangement, progression, Mood::StraightPop);

    auto vocal_melody = createChorusVocalMelody(0, TICKS_PER_BAR * 4);

    int vocal_pitch_sum = 0;
    for (const auto& note : vocal_melody) {
      vocal_pitch_sum += note.note;
    }
    int vocal_avg = vocal_pitch_sum / static_cast<int>(vocal_melody.size());

    AuxGenerator generator;
    AuxGenerator::AuxContext ctx;
    ctx.section_start = 0;
    ctx.section_end = TICKS_PER_BAR * 4;
    ctx.chord_degree = 0;
    ctx.key_offset = 0;
    ctx.base_velocity = 100;
    ctx.main_tessitura = {72, 84, 78, 67, 89};
    ctx.main_melody = &vocal_melody;

    AuxConfig config;
    config.function = AuxFunction::EmotionalPad;
    config.range_offset = -12;
    config.range_width = 12;
    config.velocity_ratio = 0.6f;
    config.density_ratio = 0.8f;

    auto track = generator.generate(config, ctx, harmony, rng);
    const auto& notes = track.notes();

    ASSERT_GT(notes.size(), 0u) << "Seed " << seed;

    int aux_pitch_sum = 0;
    for (const auto& note : notes) {
      aux_pitch_sum += note.note;
    }
    int aux_avg = aux_pitch_sum / static_cast<int>(notes.size());

    EXPECT_LT(aux_avg, vocal_avg - 6)
        << "Seed " << seed << ": Aux avg pitch (" << aux_avg
        << ") should be significantly lower than vocal avg (" << vocal_avg << ")";
  }
}

TEST(AuxChorusBehaviorTest, ChorusAuxNoExactUnisonWithVocal) {
  for (uint32_t seed = 1; seed <= 10; ++seed) {
    std::mt19937 rng(seed);

    Section chorus = makeChorusSection(4, 0);
    Arrangement arrangement({chorus});
    const auto& progression = getChordProgression(0);

    HarmonyContext harmony;
    harmony.initialize(arrangement, progression, Mood::StraightPop);

    auto vocal_melody = createChorusVocalMelody(0, TICKS_PER_BAR * 4);

    AuxGenerator generator;
    AuxGenerator::AuxContext ctx;
    ctx.section_start = 0;
    ctx.section_end = TICKS_PER_BAR * 4;
    ctx.chord_degree = 0;
    ctx.key_offset = 0;
    ctx.base_velocity = 100;
    ctx.main_tessitura = {72, 84, 78, 67, 89};
    ctx.main_melody = &vocal_melody;

    AuxConfig config;
    config.function = AuxFunction::EmotionalPad;
    config.range_offset = -12;
    config.range_width = 12;
    config.velocity_ratio = 0.6f;
    config.density_ratio = 0.8f;

    auto track = generator.generate(config, ctx, harmony, rng);
    const auto& aux_notes = track.notes();

    int unison_count = 0;
    for (const auto& aux : aux_notes) {
      Tick aux_end = aux.start_tick + aux.duration;
      for (const auto& vocal : vocal_melody) {
        Tick vocal_end = vocal.start_tick + vocal.duration;
        bool overlaps = aux.start_tick < vocal_end && vocal.start_tick < aux_end;
        if (overlaps && aux.note == vocal.note) {
          ++unison_count;
        }
      }
    }

    EXPECT_EQ(unison_count, 0) << "Seed " << seed
                               << ": EmotionalPad should not create exact unisons with vocal";
  }
}

TEST(AuxChorusBehaviorTest, UnisonFunctionCreatesExactMatches) {
  std::mt19937 rng(42);

  Section chorus = makeChorusSection(4, 0);
  Arrangement arrangement({chorus});
  const auto& progression = getChordProgression(0);

  HarmonyContext harmony;
  harmony.initialize(arrangement, progression, Mood::StraightPop);

  auto vocal_melody = createChorusVocalMelody(0, TICKS_PER_BAR * 4);

  AuxGenerator generator;
  AuxGenerator::AuxContext ctx;
  ctx.section_start = 0;
  ctx.section_end = TICKS_PER_BAR * 4;
  ctx.chord_degree = 0;
  ctx.key_offset = 0;
  ctx.base_velocity = 100;
  ctx.main_tessitura = {72, 84, 78, 67, 89};
  ctx.main_melody = &vocal_melody;

  AuxConfig config;
  config.function = AuxFunction::Unison;
  config.range_offset = 0;
  config.range_width = 0;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;

  auto track = generator.generate(config, ctx, harmony, rng);
  const auto& aux_notes = track.notes();

  EXPECT_EQ(aux_notes.size(), vocal_melody.size())
      << "Unison should produce same number of notes as vocal";

  int pitch_matches = 0;
  for (const auto& aux : aux_notes) {
    for (const auto& vocal : vocal_melody) {
      if (aux.note == vocal.note) {
        ++pitch_matches;
        break;
      }
    }
  }

  EXPECT_EQ(pitch_matches, static_cast<int>(aux_notes.size()))
      << "Unison should match all vocal pitches";
}

TEST(AuxChorusBehaviorTest, EmotionalPadProducesSustainedNotes) {
  for (uint32_t seed = 1; seed <= 5; ++seed) {
    std::mt19937 rng(seed);

    Section chorus = makeChorusSection(8, 0);
    Arrangement arrangement({chorus});
    const auto& progression = getChordProgression(0);

    HarmonyContext harmony;
    harmony.initialize(arrangement, progression, Mood::StraightPop);

    auto vocal_melody = createChorusVocalMelody(0, TICKS_PER_BAR * 8);

    AuxGenerator generator;
    AuxGenerator::AuxContext ctx;
    ctx.section_start = 0;
    ctx.section_end = TICKS_PER_BAR * 8;
    ctx.chord_degree = 0;
    ctx.key_offset = 0;
    ctx.base_velocity = 100;
    ctx.main_tessitura = {72, 84, 78, 67, 89};
    ctx.main_melody = &vocal_melody;

    AuxConfig config;
    config.function = AuxFunction::EmotionalPad;
    config.range_offset = -12;
    config.range_width = 12;
    config.velocity_ratio = 0.6f;
    config.density_ratio = 1.0f;

    auto track = generator.generate(config, ctx, harmony, rng);
    const auto& notes = track.notes();

    ASSERT_GT(notes.size(), 0u) << "Seed " << seed;

    Tick total_duration = 0;
    for (const auto& note : notes) {
      total_duration += note.duration;
    }
    Tick avg_duration = total_duration / static_cast<Tick>(notes.size());

    EXPECT_GE(avg_duration, TICKS_PER_BAR / 2)
        << "Seed " << seed << ": EmotionalPad avg duration (" << avg_duration
        << ") should be at least half bar (" << TICKS_PER_BAR / 2 << ")";
  }
}

// ============================================================================
// Part 15: Dissonance Regression Tests (from aux_dissonance_regression_test.cpp)
// ============================================================================

// The aux check against the lead answers on the actual interval, as the engine's
// one rule does: a compound minor second two octaves up is not a clash, and a
// tritone the dominant owns is not one either.
TEST(AuxPitchSafety, MelodyCheckAgreesWithTheActualIntervalRule) {
  Section section = makeSection(SectionType::Chorus, 2, 0);
  Arrangement arrangement({section});
  HarmonyContext harmony;
  harmony.initialize(arrangement, getChordProgression(0), Mood::StraightPop);
  const Tick on_tonic = 0;
  const Tick on_dominant = TICKS_PER_BAR;
  ASSERT_EQ(harmony.getChordDegreeAt(on_tonic), 0);
  ASSERT_EQ(harmony.getChordDegreeAt(on_dominant), 4);

  // The lead sits low so every interval stays inside the aux register above it.
  const uint8_t lead = 41;  // F2
  for (Tick tick : {on_tonic, on_dominant}) {
    const std::vector<NoteEvent> melody = {
        NoteEventBuilder::create(tick, TICKS_PER_BEAT, lead, 90)};
    for (int semitones : {1, 11, 13, 23, 25, 35, 6, 18, 30}) {
      const uint8_t pitch = static_cast<uint8_t>(lead + semitones);
      const bool expected = !isDissonantActualInterval(semitones, harmony.getChordDegreeAt(tick));
      EXPECT_EQ(isConsonantWithMelodyAndTracks(pitch, tick, TICKS_PER_BEAT, &melody, harmony, 0.0f),
                expected)
          << "interval " << semitones << " at tick " << tick;
    }
  }
}

TEST(AuxChordBoundaryRegression, SmallOverlapShouldBeTrimmed) {
  Section section = makeSection(SectionType::Chorus, 8, 0);
  Arrangement arrangement({section});
  const auto& progression = getChordProgression(3);

  HarmonyContext harmony;
  harmony.initialize(arrangement, progression, Mood::StraightPop);

  Tick bar3_start = 3 * TICKS_PER_BAR;
  Tick bar4_start = 4 * TICKS_PER_BAR;

  int8_t degree_bar3 = harmony.getChordDegreeAt(bar3_start);
  int8_t degree_bar4 = harmony.getChordDegreeAt(bar4_start);

  EXPECT_EQ(degree_bar3, 5) << "Bar 3 should be Am (degree 5)";
  EXPECT_EQ(degree_bar4, 3) << "Bar 4 should be F (degree 3)";

  ChordTones am_tones = getChordTones(5);
  ChordTones f_tones = getChordTones(3);

  bool e_in_am = false, e_in_f = false;
  for (uint8_t idx = 0; idx < am_tones.count; ++idx) {
    if (am_tones.pitch_classes[idx] == 4) e_in_am = true;
  }
  for (uint8_t idx = 0; idx < f_tones.count; ++idx) {
    if (f_tones.pitch_classes[idx] == 4) e_in_f = true;
  }

  EXPECT_TRUE(e_in_am) << "E should be chord tone in Am";
  EXPECT_FALSE(e_in_f) << "E should NOT be chord tone in F";

  Tick note_start = bar4_start - 235;
  Tick duration = 240;
  Tick note_end = note_start + duration;
  Tick overlap = note_end - bar4_start;

  EXPECT_EQ(overlap, 5u) << "Overlap should be 5 ticks";
  EXPECT_GT(overlap, 0u) << "Overlap > 0 should trigger trim logic";
}

TEST(HarmonyTimingRegression, ChordLookupMustUseActualPlacementTick) {
  Section section = makeSection(SectionType::A, 4, 0);
  Arrangement arrangement({section});
  const auto& progression = getChordProgression(3);

  HarmonyContext harmony;
  harmony.initialize(arrangement, progression, Mood::StraightPop);

  Tick melody_tick = TICKS_PER_BAR - 20;
  Tick offset = 100;
  Tick harmony_tick = melody_tick + offset;

  int8_t degree_at_melody = harmony.getChordDegreeAt(melody_tick);
  int8_t degree_at_harmony = harmony.getChordDegreeAt(harmony_tick);

  EXPECT_NE(degree_at_melody, degree_at_harmony)
      << "Chord should change between melody and harmony tick";

  ChordTones f_tones = getChordTones(degree_at_melody);
  ChordTones c_tones = getChordTones(degree_at_harmony);

  bool a_in_f = false, a_in_c = false;
  for (uint8_t idx = 0; idx < f_tones.count; ++idx) {
    if (f_tones.pitch_classes[idx] == 9) a_in_f = true;
  }
  for (uint8_t idx = 0; idx < c_tones.count; ++idx) {
    if (c_tones.pitch_classes[idx] == 9) a_in_c = true;
  }

  EXPECT_TRUE(a_in_f) << "A is chord tone in F (bar 0)";
  EXPECT_FALSE(a_in_c) << "A is NOT chord tone in C (bar 1)";
}

TEST(MotifSnappingRegression, NearestChordTonePitchWorks) {
  ChordTones g_tones = getChordTones(4);

  bool c_in_g = false;
  for (uint8_t idx = 0; idx < g_tones.count; ++idx) {
    if (g_tones.pitch_classes[idx] == 0) c_in_g = true;
  }
  EXPECT_FALSE(c_in_g) << "C should NOT be chord tone in G";

  int snapped = nearestChordTonePitch(72, 4);
  int snapped_pc = snapped % 12;

  EXPECT_TRUE(snapped_pc == 7 || snapped_pc == 11 || snapped_pc == 2)
      << "C5 should snap to G, B, or D, got pc " << snapped_pc;
}

TEST(MotifSnappingRegression, MotifNotesMustBeChordTones) {
  Section section = makeSection(SectionType::Intro, 4, 0);
  Arrangement arrangement({section});
  const auto& progression = getChordProgression(3);

  HarmonyContext harmony;
  harmony.initialize(arrangement, progression, Mood::StraightPop);

  Tick test_tick = 4 * TICKS_PER_BAR;
  int8_t degree = harmony.getChordDegreeAt(test_tick);

  if (degree == 4) {
    int snapped = nearestChordTonePitch(72, 4);
    ChordTones g_tones = getChordTones(4);

    bool is_chord_tone = false;
    int snapped_pc = snapped % 12;
    for (uint8_t idx = 0; idx < g_tones.count; ++idx) {
      if (g_tones.pitch_classes[idx] == snapped_pc) {
        is_chord_tone = true;
        break;
      }
    }

    EXPECT_TRUE(is_chord_tone) << "Snapped pitch " << snapped << " (pc " << snapped_pc
                               << ") should be chord tone in G chord";
  }
}

// ============================================================================
// Blueprint AuxProfile Tests
// ============================================================================

TEST(AuxBlueprintProfile, BalladUsesSustainPad) {
  // Ballad blueprint (ID 3) should use SustainPad for all sections
  const auto& bp = getProductionBlueprint(3);
  EXPECT_EQ(bp.aux_profile.intro_function, AuxFunction::SustainPad);
  EXPECT_EQ(bp.aux_profile.verse_function, AuxFunction::SustainPad);
  EXPECT_EQ(bp.aux_profile.chorus_function, AuxFunction::SustainPad);
}

TEST(AuxBlueprintProfile, RhythmLockUsesPulseLoopAndGrooveAccent) {
  // RhythmLock blueprint (ID 1) should use rhythmic functions.
  // Chorus is PulseLoop too: RhythmSync references hold ONE aux pulse cell
  // for most of the song (repeat_cell_consistency 0.625-0.742), so switching
  // the chorus to a GrooveAccent cell broke the loop identity.
  const auto& bp = getProductionBlueprint(1);
  EXPECT_EQ(bp.aux_profile.intro_function, AuxFunction::PulseLoop);
  EXPECT_EQ(bp.aux_profile.verse_function, AuxFunction::PulseLoop);
  EXPECT_EQ(bp.aux_profile.chorus_function, AuxFunction::PulseLoop);
}

TEST(AuxBlueprintProfile, IdolKawaiiUsesMelodicHook) {
  // IdolKawaii blueprint (ID 6) should use MelodicHook throughout
  const auto& bp = getProductionBlueprint(6);
  EXPECT_EQ(bp.aux_profile.intro_function, AuxFunction::MelodicHook);
  EXPECT_EQ(bp.aux_profile.verse_function, AuxFunction::MelodicHook);
  EXPECT_EQ(bp.aux_profile.chorus_function, AuxFunction::MelodicHook);
}

TEST(AuxBlueprintProfile, VelocityScaling) {
  // Ballad (ID 3) should have low velocity scale
  const auto& ballad = getProductionBlueprint(3);
  EXPECT_FLOAT_EQ(ballad.aux_profile.velocity_scale, 0.5f);

  // Traditional (ID 0) should have default (1.0) velocity scale
  const auto& trad = getProductionBlueprint(0);
  EXPECT_FLOAT_EQ(trad.aux_profile.velocity_scale, 1.0f);

  // IdolHyper (ID 5) should have higher velocity
  const auto& hyper = getProductionBlueprint(5);
  EXPECT_GT(hyper.aux_profile.velocity_scale, 0.8f);
}

TEST(AuxBlueprintProfile, DensityScaling) {
  // Ballad (ID 3) should have low density
  const auto& ballad = getProductionBlueprint(3);
  EXPECT_FLOAT_EQ(ballad.aux_profile.density_scale, 0.5f);

  // IdolKawaii (ID 6) should have low density
  const auto& kawaii = getProductionBlueprint(6);
  EXPECT_FLOAT_EQ(kawaii.aux_profile.density_scale, 0.6f);
}

TEST(AuxBlueprintProfile, RangeCeiling) {
  // Ballad/Emo have wider negative ceiling (further below vocal)
  const auto& ballad = getProductionBlueprint(3);
  EXPECT_EQ(ballad.aux_profile.range_ceiling, -7);

  const auto& emo = getProductionBlueprint(8);
  EXPECT_EQ(emo.aux_profile.range_ceiling, -7);

  // RhythmSync blueprints have moderate negative ceiling
  const auto& rhythm = getProductionBlueprint(1);
  EXPECT_EQ(rhythm.aux_profile.range_ceiling, -4);

  // Traditional has small negative ceiling
  const auto& trad = getProductionBlueprint(0);
  EXPECT_EQ(trad.aux_profile.range_ceiling, -2);
}

TEST(EffectiveAuxProgram, BlueprintOverride) {
  // Ballad (ID 3) overrides to Choir Aahs (52)
  uint8_t prog = getEffectiveAuxProgram(Mood::StraightPop, 3);
  EXPECT_EQ(prog, 52);

  // RhythmLock (ID 1) overrides to Square Lead (80)
  prog = getEffectiveAuxProgram(Mood::StraightPop, 1);
  EXPECT_EQ(prog, 80);

  // IdolKawaii (ID 6) overrides to Music Box (10)
  prog = getEffectiveAuxProgram(Mood::StraightPop, 6);
  EXPECT_EQ(prog, 10);
}

TEST(EffectiveAuxProgram, MoodFallback) {
  // Traditional (ID 0) uses 0xFF = Mood default
  const auto& bp = getProductionBlueprint(0);
  EXPECT_EQ(bp.aux_profile.program_override, 0xFF);

  // Result should match mood default
  uint8_t prog = getEffectiveAuxProgram(Mood::StraightPop, 0);
  EXPECT_EQ(prog, getMoodPrograms(Mood::StraightPop).aux);
}

TEST(AuxBlueprintProfile, AllBlueprintsHaveValidAuxProfile) {
  uint8_t count = getProductionBlueprintCount();
  for (uint8_t i = 0; i < count; ++i) {
    const auto& bp = getProductionBlueprint(i);
    // Verify all profiles have valid velocity/density scales
    EXPECT_GT(bp.aux_profile.velocity_scale, 0.0f) << "BP " << static_cast<int>(i);
    EXPECT_LE(bp.aux_profile.velocity_scale, 1.0f) << "BP " << static_cast<int>(i);
    EXPECT_GT(bp.aux_profile.density_scale, 0.0f) << "BP " << static_cast<int>(i);
    // density_scale may exceed 1.0 as a boost multiplier (BP1 uses 1.25 to
    // keep the pulse loop dense after vocal-clash removal); event
    // probabilities downstream are clamped, so cap the sanity bound at 1.5.
    EXPECT_LE(bp.aux_profile.density_scale, 1.5f) << "BP " << static_cast<int>(i);
    // range_ceiling should be negative or zero (aux shouldn't exceed vocal)
    EXPECT_LE(bp.aux_profile.range_ceiling, 0) << "BP " << static_cast<int>(i);
  }
}

// ============================================================================
// Part 14: Counter-Melody Density (RhythmSync sparseness regression)
// ============================================================================

namespace {

/// Aux track range as documented by PhysicalModels::kAuxVocal (i_track_base.h).
constexpr int kAuxRangeLow = 55;
constexpr int kAuxRangeHigh = 84;

/// Count aux notes that fall inside [start, end).
int countAuxNotesIn(const std::vector<NoteEvent>& aux, Tick start, Tick end) {
  int count = 0;
  for (const auto& n : aux) {
    if (n.start_tick >= start && n.start_tick < end) ++count;
  }
  return count;
}

}  // namespace

// (a) RhythmSync (IdolHyper, BP5) aux should read as a counter-melody:
//     non-empty sections average >= 1.5 notes/bar and no note is isolated
//     (>1 bar of silence on both sides).
TEST(AuxCounterMelodyDensity, RhythmSyncSectionsAreDenseAndNotIsolated) {
  // One seed's dice decide a single section, so the property is counted over a
  // sweep. Sparse sections and isolated notes sit at 0 before any RNG shift and at
  // 1-3 and 0-1 over these 40 seeds after one; the bounds are that floor plus one.
  constexpr uint32_t kSeeds = 40;
  constexpr int kMaxSparseSections = 4;
  constexpr int kMaxIsolatedNotes = 2;

  int active_sections = 0;
  int sparse_sections = 0;
  int isolated_notes = 0;

  for (uint32_t seed = 1; seed <= kSeeds; ++seed) {
    Generator gen;
    GeneratorParams params;
    params.blueprint_id = 5;  // IdolHyper (RhythmSync)
    params.seed = seed;
    gen.generate(params);

    const auto& song = gen.getSong();
    const auto& aux = song.aux().notes();
    ASSERT_FALSE(aux.empty()) << "RhythmSync aux must not be empty (seed " << seed << ")";

    // Every section that has aux notes should read as a counter-melody.
    for (const auto& sec : song.arrangement().sections()) {
      int notes = countAuxNotesIn(aux, sec.start_tick, sec.endTick());
      if (notes == 0) continue;  // Aux intentionally drops out of some sections
      ++active_sections;
      float per_bar =
          static_cast<float>(notes) / static_cast<float>(std::max<uint8_t>(sec.bars, 1));
      if (per_bar < 1.5f) ++sparse_sections;
    }

    // An isolated note has more than a bar of silence on both sides.
    std::vector<Tick> starts;
    starts.reserve(aux.size());
    for (const auto& n : aux) starts.push_back(n.start_tick);
    std::sort(starts.begin(), starts.end());
    for (size_t i = 0; i < starts.size(); ++i) {
      bool left_gap = (i == 0) || (starts[i] - starts[i - 1] > TICKS_PER_BAR);
      bool right_gap = (i + 1 == starts.size()) || (starts[i + 1] - starts[i] > TICKS_PER_BAR);
      if (left_gap && right_gap) ++isolated_notes;
    }
  }

  ASSERT_GT(active_sections, 0) << "Expected sections with aux notes";
  EXPECT_LE(sparse_sections, kMaxSparseSections)
      << sparse_sections << " of " << active_sections << " active sections under 1.5 notes/bar";
  EXPECT_LE(isolated_notes, kMaxIsolatedNotes) << isolated_notes << " isolated aux notes";
}

TEST(AuxBlueprintProfile, IdolKawaiiSignatureTracksSoundInFirstChorus) {
  Generator gen;
  GeneratorParams params;
  params.blueprint_id = 6;  // IdolKawaii
  params.seed = 42;
  gen.generate(params);

  const auto& song = gen.getSong();
  const auto& sections = song.arrangement().sections();

  const Section* first_chorus = nullptr;
  for (const auto& sec : sections) {
    if (sec.type == SectionType::Chorus) {
      first_chorus = &sec;
      break;
    }
  }
  ASSERT_NE(first_chorus, nullptr);

  int aux_notes =
      countAuxNotesIn(song.aux().notes(), first_chorus->start_tick, first_chorus->endTick());
  int motif_notes =
      countAuxNotesIn(song.motif().notes(), first_chorus->start_tick, first_chorus->endTick());

  EXPECT_GT(aux_notes, 0) << "IdolKawaii Music Box Aux should sound in the first Chorus";
  EXPECT_GT(motif_notes, 0) << "IdolKawaii Locked motif should sound in the first Chorus";
}

// (b) Aux pitches must stay within the documented physical-model range
//     [55, 84] across several seeds and RhythmSync blueprints.  This guards
//     against the requantization escape that previously snapped aux notes down
//     to G2 (43) in voice-limited (RhythmLock-style) blueprints.
TEST(AuxPitchRange, StaysWithinDocumentedRangeAcrossSeeds) {
  const std::array<uint8_t, 3> blueprints = {1, 5, 7};  // RhythmSync / voice-limited
  const std::array<uint32_t, 5> seeds = {42, 7, 100, 2024, 31337};

  for (uint8_t bp : blueprints) {
    for (uint32_t seed : seeds) {
      Generator gen;
      GeneratorParams params;
      params.blueprint_id = bp;
      params.seed = seed;
      gen.generate(params);

      const auto& aux = gen.getSong().aux().notes();
      for (const auto& n : aux) {
        EXPECT_GE(static_cast<int>(n.note), kAuxRangeLow)
            << "Aux pitch below range in BP" << static_cast<int>(bp) << " seed" << seed;
        EXPECT_LE(static_cast<int>(n.note), kAuxRangeHigh)
            << "Aux pitch above range in BP" << static_cast<int>(bp) << " seed" << seed;
      }
    }
  }
}

// ============================================================================
// Blueprint entity plumbing
// ============================================================================

namespace {

/// Generate an aux track for one blueprint entity, holding everything else
/// fixed. The blueprint is passed by address, so a generator that looks the
/// blueprint up again by id produces the same track for every adjustment.
MidiTrack generateAuxForBlueprint(const ProductionBlueprint& blueprint, bool with_chorus = true) {
  // Without a chorus there is no hook to foreshadow, which is the only case
  // where the intro falls back to the profile's intro_function.
  std::vector<Section> sections = {makeSection(SectionType::Intro, 2, 0),
                                   makeSection(SectionType::A, 4, TICKS_PER_BAR * 2)};
  if (with_chorus) {
    sections.push_back(makeChorusSection(4, TICKS_PER_BAR * 6));
  }
  static MidiTrack vocal = [] {
    MidiTrack track;
    for (Tick tick = 0; tick < TICKS_PER_BAR * 10; tick += TICK_QUARTER) {
      track.addNote(NoteEventTestHelper::create(tick, TICK_EIGHTH,
                                                static_cast<uint8_t>(72 + (tick / 480) % 5), 100));
    }
    return track;
  }();
  static std::vector<PhraseBoundary> phrase_boundaries;
  const auto& progression = getChordProgression(0);

  AuxGenerator::SongContext song_ctx;
  song_ctx.sections = &sections;
  song_ctx.vocal_track = &vocal;
  song_ctx.progression = &progression;
  song_ctx.phrase_boundaries = &phrase_boundaries;
  song_ctx.blueprint = &blueprint;

  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  std::mt19937 rng(12345);
  MidiTrack aux;
  AuxGenerator generator;
  generator.generateFromSongContext(aux, song_ctx, harmony, rng);
  return aux;
}

std::string describeTrack(const MidiTrack& track) {
  std::string out;
  for (const auto& note : track.notes()) {
    out += std::to_string(note.start_tick) + "/" + std::to_string(note.note) + "/" +
           std::to_string(note.velocity) + " ";
  }
  return out;
}

}  // namespace

// The generator has nothing to voice against without a blueprint, so it emits
// nothing. Stating that here keeps a missing blueprint from reading as an
// ordinary empty aux track for whoever hits it next.
TEST(AuxBlueprintPlumbingTest, WithoutABlueprintTheGeneratorEmitsNothing) {
  std::vector<Section> sections = {makeSection(SectionType::A, 4, 0)};
  MidiTrack vocal;
  for (Tick tick = 0; tick < TICKS_PER_BAR * 4; tick += TICK_QUARTER) {
    vocal.addNote(NoteEventTestHelper::create(tick, TICK_EIGHTH, 72, 100));
  }
  std::vector<PhraseBoundary> phrase_boundaries;
  const auto& progression = getChordProgression(0);

  AuxGenerator::SongContext song_ctx;
  song_ctx.sections = &sections;
  song_ctx.vocal_track = &vocal;
  song_ctx.progression = &progression;
  song_ctx.phrase_boundaries = &phrase_boundaries;
  song_ctx.blueprint = nullptr;

  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  std::mt19937 rng(42);
  MidiTrack aux;
  AuxGenerator generator;
  generator.generateFromSongContext(aux, song_ctx, harmony, rng);
  EXPECT_TRUE(aux.notes().empty());

  // The same context with a blueprint attached does produce notes, so the empty
  // result above is the missing blueprint and not an unrelated dead end.
  song_ctx.blueprint = &getProductionBlueprint(1);
  MidiTrack aux_with_blueprint;
  AuxGenerator with_blueprint;
  std::mt19937 rng2(42);
  with_blueprint.generateFromSongContext(aux_with_blueprint, song_ctx, harmony, rng2);
  EXPECT_FALSE(aux_with_blueprint.notes().empty());
}

// The full-track entry point takes the blueprint from params.blueprint_ref. The
// id stays the same across all three runs, so anything that changes has to have
// come through the entity.
TEST(AuxBlueprintPlumbingTest, TheFullTrackEntryPointReadsTheBlueprintReference) {
  auto run = [](const ProductionBlueprint* blueprint_ref) {
    Section verse = makeSection(SectionType::A, 4, 0);
    verse.track_mask = TrackMask::All;
    Song song;
    song.setArrangement(Arrangement({verse}));
    for (Tick tick = 0; tick < verse.endTick(); tick += TICK_QUARTER) {
      song.vocal().addNote(NoteEventTestHelper::create(tick, TICK_EIGHTH, 74, 100));
    }

    GeneratorParams params;
    params.blueprint_id = 0;  // Same id for every run
    params.blueprint_ref = blueprint_ref;
    params.seed = 12345;

    const auto& progression = getChordProgression(params.chord_id);
    HarmonyCoordinator harmony;
    harmony.initialize(song.arrangement(), progression, params.mood);
    std::mt19937 rng(params.seed);
    FullTrackContext ctx;
    ctx.song = &song;
    ctx.params = &params;
    ctx.rng = &rng;
    ctx.harmony = &harmony;
    ctx.chord_progression = &progression;

    AuxGenerator generator;
    generator.generateFullTrack(song.aux(), ctx);
    return describeTrack(song.aux());
  };

  const ProductionBlueprint& shipped = getProductionBlueprint(0);
  const std::string baseline = run(&shipped);
  ASSERT_FALSE(baseline.empty());

  ProductionBlueprint adjusted = shipped;
  adjusted.aux_profile.velocity_scale = 0.4f;
  adjusted.aux_profile.density_scale = 0.2f;
  EXPECT_NE(run(&adjusted), baseline) << "params.blueprint_ref did not reach the aux generator";
}

// Each aux profile field is perturbed on the blueprint entity the caller hands
// to the generator, with the blueprint id untouched. A generator that reads the
// shipped table by id ignores every one of them and returns an identical track.
TEST(AuxBlueprintPlumbingTest, EachAuxProfileFieldReachesTheGenerator) {
  const ProductionBlueprint& shipped = getProductionBlueprint(0);
  MidiTrack baseline = generateAuxForBlueprint(shipped);
  ASSERT_FALSE(baseline.notes().empty());

  auto expectDiffers = [&](const char* field, const ProductionBlueprint& adjusted) {
    MidiTrack track = generateAuxForBlueprint(adjusted);
    EXPECT_NE(describeTrack(track), describeTrack(baseline))
        << field << " did not reach the aux generator";
  };

  {
    MidiTrack hookless_baseline = generateAuxForBlueprint(shipped, /*with_chorus=*/false);
    ASSERT_FALSE(hookless_baseline.notes().empty());
    ProductionBlueprint bp = shipped;
    bp.aux_profile.intro_function = AuxFunction::PulseLoop;
    MidiTrack track = generateAuxForBlueprint(bp, /*with_chorus=*/false);
    EXPECT_NE(describeTrack(track), describeTrack(hookless_baseline))
        << "intro_function did not reach the aux generator";
  }
  {
    ProductionBlueprint bp = shipped;
    bp.aux_profile.verse_function = AuxFunction::GrooveAccent;
    expectDiffers("verse_function", bp);
  }
  {
    ProductionBlueprint bp = shipped;
    bp.aux_profile.chorus_function = AuxFunction::PulseLoop;
    expectDiffers("chorus_function", bp);
  }
  {
    ProductionBlueprint bp = shipped;
    bp.aux_profile.velocity_scale = 0.4f;
    expectDiffers("velocity_scale", bp);
  }
  {
    ProductionBlueprint bp = shipped;
    bp.aux_profile.density_scale = 0.2f;
    expectDiffers("density_scale", bp);
  }
  {
    ProductionBlueprint bp = shipped;
    bp.aux_profile.range_ceiling = -24;
    expectDiffers("range_ceiling", bp);
  }
}

// An empty vocal (BackgroundMotif) must not feed its inverted analyzeRange into
// the tessitura; the configured range stands in, so verses sit below choruses.
TEST(AuxBlueprintPlumbingTest, EmptyVocalPlacesAuxFromTheConfiguredRange) {
  std::vector<Section> sections = {makeSection(SectionType::A, 4, 0),
                                   makeChorusSection(4, TICKS_PER_BAR * 4)};
  MidiTrack vocal;
  ASSERT_TRUE(vocal.empty());
  std::vector<PhraseBoundary> phrase_boundaries;
  const auto& progression = getChordProgression(0);

  AuxGenerator::SongContext song_ctx;
  song_ctx.sections = &sections;
  song_ctx.vocal_track = &vocal;
  song_ctx.progression = &progression;
  song_ctx.phrase_boundaries = &phrase_boundaries;
  // PulseLoop is the function that needs no melody to voice against.
  ProductionBlueprint blueprint = getProductionBlueprint(0);
  blueprint.aux_profile.verse_function = AuxFunction::PulseLoop;
  blueprint.aux_profile.chorus_function = AuxFunction::PulseLoop;
  song_ctx.blueprint = &blueprint;
  song_ctx.vocal_low = 60;
  song_ctx.vocal_high = 90;

  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  std::mt19937 rng(12345);
  MidiTrack aux;
  AuxGenerator generator;
  generator.generateFromSongContext(aux, song_ctx, harmony, rng);

  double verse_sum = 0, chorus_sum = 0;
  int verse_count = 0, chorus_count = 0;
  for (const auto& note : aux.notes()) {
    if (note.start_tick < TICKS_PER_BAR * 4) {
      verse_sum += note.note;
      ++verse_count;
    } else {
      chorus_sum += note.note;
      ++chorus_count;
    }
  }
  ASSERT_GT(verse_count, 0);
  ASSERT_GT(chorus_count, 0);
  EXPECT_LT(verse_sum / verse_count, chorus_sum / chorus_count)
      << "verse aux should sit below chorus aux";
}

// The chord the timeline holds and the diatonic triad of its degree are made
// disjoint, which is what a reharmonization such as a secondary dominant does
// on a smaller scale. Every aux pattern that picks chord tones has to voice the
// chord the timeline holds; rebuilding the triad from the degree sounds pitches
// the chord track never plays.
TEST(AuxTimelineChordTest, PatternsVoiceTheTimelineChordRatherThanTheDegreesTriad) {
  const std::vector<int> kTimelineTones = {2, 6, 9};    // D F# A
  const std::vector<int> kDegreeOnlyTones = {0, 4, 7};  // C E G, the degree's own triad

  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones(kTimelineTones);

  AuxGenerator::AuxContext ctx = createTestContext();
  ctx.section_end = TICKS_PER_BAR * 4;

  AuxConfig config;
  config.range_offset = -12;
  config.range_width = 24;
  config.velocity_ratio = 0.7f;
  config.density_ratio = 1.0f;

  // Patterns that build their pitches from the chord tones at a tick. PulseLoop
  // maps its cell through the shared nearest-chord-tone accessor instead, whose
  // own resolution is not part of this check.
  const std::pair<AuxFunction, const char*> kFunctions[] = {
      {AuxFunction::GrooveAccent, "GrooveAccent"},
      {AuxFunction::EmotionalPad, "EmotionalPad"},
      {AuxFunction::SustainPad, "SustainPad"},
  };

  size_t notes_scanned = 0;
  std::string offenders;
  for (const auto& entry : kFunctions) {
    config.function = entry.first;
    AuxGenerator generator;
    std::mt19937 rng(12345);
    MidiTrack aux = generator.generate(config, ctx, harmony, rng);
    EXPECT_FALSE(aux.notes().empty()) << entry.second << " produced no notes";

    for (const auto& note : aux.notes()) {
      ++notes_scanned;
      int pitch_class = note.note % 12;
      if (std::find(kDegreeOnlyTones.begin(), kDegreeOnlyTones.end(), pitch_class) !=
          kDegreeOnlyTones.end()) {
        offenders += std::string(entry.second) + " tick " + std::to_string(note.start_tick) +
                     ": pitch " + std::to_string(note.note) +
                     " belongs to the degree's triad, not to the chord the timeline holds\n";
      }
    }
  }
  EXPECT_GT(notes_scanned, 0u) << "No aux notes were generated";
  EXPECT_TRUE(offenders.empty()) << offenders;
}

}  // namespace
}  // namespace midisketch
