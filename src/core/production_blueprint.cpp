/**
 * @file production_blueprint.cpp
 * @brief Production blueprint presets and selection functions.
 */

#include "core/production_blueprint.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>

#include "core/preset_data.h"
#include "core/rng_util.h"

namespace midisketch {

// ============================================================================
// Section Flow Definitions
// ============================================================================

namespace {

constexpr TrackMask RHYTHMLOCK_DENSE_SYNTH_BED =
    TrackMask::Vocal | TrackMask::Chord | TrackMask::Bass | TrackMask::Motif | TrackMask::Arpeggio |
    TrackMask::Aux | TrackMask::Drums | TrackMask::Guitar | TrackMask::SE;

// RhythmLock-style section flow: rhythm-synced, staggered intro build
// Uses Pushed time_feel for tight rhythm sync, with the native drop chorus as the
// deliberate full-stop accent.
// New field legend (appended after ChorusDropStyle when non-default):
// stagger_bars, custom_layer_schedule, layer_add_at_mid, layer_remove_at_end,
// guitar_style_hint(GT), phrase_tail_rest(PT), max_moving_voices(MV),
// motif_motion_hint(MM), guide_tone_rate(GR), vocal_range_span(VS)
constexpr uint8_t DRUM_STYLE_HINT_FOUR_ON_FLOOR = static_cast<uint8_t>(DrumStyle::FourOnFloor) + 1;
constexpr SectionSlot RHYTHMLOCK_FLOW[] = {
    // Intro: all tracks with staggered entry, atmospheric drums
    {SectionType::Intro, 4, TrackMask::All, EntryPattern::Stagger, SectionEnergy::Low, 60, 50,
     PeakLevel::None, DrumRole::Ambient, -1.0f, SectionModifier::None, 100, ExitPattern::None,
     TimeFeel::OnBeat, 1.0f, ChorusDropStyle::None},

    // A melody: full rhythm bed, PedalTone guitar, Ostinato motif, voice limit=2, guide tone 50%
    {SectionType::A,
     8,
     RHYTHMLOCK_DENSE_SYNTH_BED,
     EntryPattern::GradualBuild,
     SectionEnergy::Medium,
     76,
     92,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::Pushed,
     1.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     false,
     2,
     6,
     50,
     0},

    // B melody: full rhythm bed, PedalTone, voice limit=3, guide tone 60%; sustains into the hook
    {SectionType::B,
     8,
     RHYTHMLOCK_DENSE_SYNTH_BED,
     EntryPattern::Immediate,
     SectionEnergy::High,
     84,
     100,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::Sustain,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::Continuous,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     false,
     3,
     0,
     60,
     0},

    // Chorus: dense synth rhythm bed, voice limit=3, guide tone 55%
    {SectionType::Chorus,
     8,
     RHYTHMLOCK_DENSE_SYNTH_BED,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     90,
     100,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     5,
     false,
     3,
     0,
     55,
     0},

    // Interlude: keep a low motif bed under drums so the form breathes without
    // becoming a full-arrangement hole.
    {SectionType::Interlude, 4,
     TrackMask::Drums | TrackMask::Bass | TrackMask::Chord | TrackMask::Motif,
     EntryPattern::Immediate, SectionEnergy::Low, 65, 60, PeakLevel::None, DrumRole::Ambient, -1.0f,
     SectionModifier::None, 100, ExitPattern::None, TimeFeel::OnBeat, 1.0f, ChorusDropStyle::None},

    // 2nd A melody: full rhythm bed, PedalTone, Ostinato, voice limit=2, guide tone 50%
    {SectionType::A,
     8,
     RHYTHMLOCK_DENSE_SYNTH_BED,
     EntryPattern::Immediate,
     SectionEnergy::Medium,
     80,
     96,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::Pushed,
     1.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     false,
     2,
     6,
     50,
     0},

    // 2nd B melody: full rhythm bed, PedalTone, voice limit=3, guide tone 60%; sustains into hook
    {SectionType::B,
     8,
     RHYTHMLOCK_DENSE_SYNTH_BED,
     EntryPattern::GradualBuild,
     SectionEnergy::High,
     88,
     100,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::Sustain,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::Continuous,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     false,
     3,
     0,
     60,
     0},

    // 2nd Chorus: dense synth rhythm bed, voice limit=3, guide tone 55%
    {SectionType::Chorus,
     8,
     RHYTHMLOCK_DENSE_SYNTH_BED,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     92,
     100,
     PeakLevel::Medium,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     5,
     false,
     3,
     0,
     55,
     0},

    // Drop chorus: a drum hit, then the refrain over a thinner bed that keeps its harmony,
    // at the harmonic pace of every other chorus.
    {SectionType::Chorus, 4,
     TrackMask::Vocal | TrackMask::Chord | TrackMask::Drums | TrackMask::Bass | TrackMask::Motif |
         TrackMask::SE,
     EntryPattern::Immediate, SectionEnergy::High, 85, 70, PeakLevel::None, DrumRole::Full, -1.0f,
     SectionModifier::None, 100, ExitPattern::CutOff, TimeFeel::OnBeat, 0.5f,
     ChorusDropStyle::DrumHit},

    // Last chorus: dense synth rhythm bed, voice limit=4 (relaxed), guide tone 55%
    {SectionType::Chorus,
     8,
     RHYTHMLOCK_DENSE_SYNTH_BED,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     95,
     100,
     PeakLevel::Max,
     DrumRole::Full,
     -1.0f,
     SectionModifier::Climactic,
     100,
     ExitPattern::FinalHit,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     6,
     false,
     4,
     0,
     55,
     0},

    // Outro: the riff fades out over bass and kit (all defaults)
    {SectionType::Outro, 4, TrackMask::Drums | TrackMask::Bass | TrackMask::Motif,
     EntryPattern::Immediate, SectionEnergy::Low, 60, 50, PeakLevel::None, DrumRole::Ambient, -1.0f,
     SectionModifier::None, 100, ExitPattern::Fadeout, TimeFeel::OnBeat, 2.0f,
     ChorusDropStyle::None},
};

// StoryPop-style section flow: melody-driven, full arrangement
// Uses OnBeat time_feel for precise pop timing, Subtle drops for smooth transitions
constexpr SectionSlot STORYPOP_FLOW[] = {
    // Intro: full arrangement (all defaults)
    {SectionType::Intro, 4, TrackMask::All, EntryPattern::Immediate, SectionEnergy::Medium, 70, 80,
     PeakLevel::None, DrumRole::Full, -1.0f, SectionModifier::None, 100, ExitPattern::None,
     TimeFeel::OnBeat, 1.0f, ChorusDropStyle::None},

    // A melody: PedalTone, Ostinato motif, voice limit=2, guide tone 60%, vocal range 15st
    {SectionType::A,
     8,
     TrackMask::All,
     EntryPattern::Immediate,
     SectionEnergy::Medium,
     75,
     85,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     1.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     true,
     2,
     6,
     60,
     15},

    // B melody: PedalTone, voice limit=3, guide tone 70%, vocal range 15st, phrase tail rest
    {SectionType::B,
     8,
     TrackMask::All,
     EntryPattern::GradualBuild,
     SectionEnergy::High,
     82,
     90,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::Sustain,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::Subtle,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     true,
     3,
     0,
     70,
     15},

    // Chorus: RhythmChord, voice limit=3, guide tone 65%, vocal range 15st
    {SectionType::Chorus,
     8,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     90,
     100,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     5,
     false,
     3,
     0,
     65,
     15},

    // 2nd A melody: PedalTone, Ostinato, voice limit=2, guide tone 60%, vocal range 15st
    {SectionType::A,
     8,
     TrackMask::All,
     EntryPattern::Immediate,
     SectionEnergy::Medium,
     77,
     85,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     1.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     true,
     2,
     6,
     60,
     15},

    // 2nd B melody: PedalTone, voice limit=3, guide tone 70%, vocal range 15st, phrase tail rest
    {SectionType::B,
     8,
     TrackMask::All,
     EntryPattern::GradualBuild,
     SectionEnergy::High,
     85,
     92,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::Sustain,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::Subtle,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     true,
     3,
     0,
     70,
     15},

    // 2nd Chorus: RhythmChord, voice limit=3, guide tone 65%, vocal range 15st
    {SectionType::Chorus,
     8,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     92,
     100,
     PeakLevel::Medium,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     5,
     false,
     3,
     0,
     65,
     15},

    // Bridge: sparse, guide tone 70%, vocal range 15st, phrase tail rest
    {SectionType::Bridge,
     8,
     TrackMask::Vocal | TrackMask::Chord | TrackMask::Drums,
     EntryPattern::Immediate,
     SectionEnergy::High,
     78,
     75,
     PeakLevel::None,
     DrumRole::Minimal,
     -1.0f,
     SectionModifier::Transitional,
     100,
     ExitPattern::Sustain,
     TimeFeel::LaidBack,
     1.0f,
     ChorusDropStyle::Dramatic,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     0,
     true,
     2,
     0,
     70,
     15},

    // Last chorus: RhythmChord, voice limit=3, guide tone 65%, vocal range 15st
    {SectionType::Chorus,
     8,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     95,
     100,
     PeakLevel::Max,
     DrumRole::Full,
     -1.0f,
     SectionModifier::Climactic,
     100,
     ExitPattern::FinalHit,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     5,
     false,
     3,
     0,
     65,
     15},

    // Outro (all defaults)
    {SectionType::Outro, 4, TrackMask::All, EntryPattern::Immediate, SectionEnergy::Low, 65, 70,
     PeakLevel::None, DrumRole::Full, -1.0f, SectionModifier::None, 100, ExitPattern::Fadeout,
     TimeFeel::LaidBack, 2.0f, ChorusDropStyle::None},
};

// Ballad-style section flow: gradual build, sparse intro
// Light swing (0.15f) throughout for gentle sway feel
// Uses LaidBack time_feel for relaxed timing, sparse harmonic_rhythm (2.0) in intro
constexpr SectionSlot BALLAD_FLOW[] = {
    // Intro: chord only (all defaults)
    {SectionType::Intro, 4, TrackMask::Chord | TrackMask::SE, EntryPattern::Immediate,
     SectionEnergy::Low, 60, 60, PeakLevel::None, DrumRole::Full, 0.15f, SectionModifier::None, 100,
     ExitPattern::None, TimeFeel::LaidBack, 2.0f, ChorusDropStyle::None},

    // A melody: Fingerpick, voice limit=2, guide tone 70%, vocal range 15st, phrase tail rest
    {SectionType::A,
     8,
     TrackMask::Vocal | TrackMask::Chord | TrackMask::Bass,
     EntryPattern::Immediate,
     SectionEnergy::Low,
     65,
     70,
     PeakLevel::None,
     DrumRole::Full,
     0.15f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::LaidBack,
     1.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     1,
     true,
     2,
     0,
     70,
     15},

    // B melody: Fingerpick, voice limit=2, guide tone 70%, vocal range 15st, phrase tail rest
    {SectionType::B,
     8,
     TrackMask::Basic | TrackMask::SE,
     EntryPattern::GradualBuild,
     SectionEnergy::Medium,
     70,
     75,
     PeakLevel::None,
     DrumRole::Minimal,
     0.15f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::LaidBack,
     1.0f,
     ChorusDropStyle::Subtle,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     1,
     true,
     2,
     0,
     70,
     15},

    // Chorus: Strum, voice limit=2, guide tone 65%, vocal range 15st, phrase tail rest
    // Aux pads under the first chorus, as under the last
    {SectionType::Chorus,
     8,
     TrackMask::Basic | TrackMask::Aux | TrackMask::SE,
     EntryPattern::GradualBuild,
     SectionEnergy::High,
     78,
     80,
     PeakLevel::None,
     DrumRole::Full,
     0.2f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::LaidBack,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     true,
     2,
     0,
     65,
     15},

    // Interlude: the band keeps playing under the keys
    {SectionType::Interlude, 4, TrackMask::Chord | TrackMask::Bass | TrackMask::Drums,
     EntryPattern::Immediate, SectionEnergy::Low, 60, 55, PeakLevel::None, DrumRole::Minimal, 0.15f,
     SectionModifier::None, 100, ExitPattern::None, TimeFeel::LaidBack, 2.0f,
     ChorusDropStyle::None},

    // 2nd A melody: Fingerpick, voice limit=2, guide tone 70%, vocal range 15st, phrase tail rest
    {SectionType::A,
     8,
     TrackMask::Basic,
     EntryPattern::Immediate,
     SectionEnergy::Low,
     67,
     72,
     PeakLevel::None,
     DrumRole::Minimal,
     0.15f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::LaidBack,
     1.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     1,
     true,
     2,
     0,
     70,
     15},

    // 2nd B melody: Fingerpick, voice limit=2, guide tone 70%, vocal range 15st, phrase tail rest
    {SectionType::B,
     8,
     TrackMask::Basic | TrackMask::SE,
     EntryPattern::GradualBuild,
     SectionEnergy::Medium,
     73,
     80,
     PeakLevel::None,
     DrumRole::Full,
     0.2f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::LaidBack,
     1.0f,
     ChorusDropStyle::Subtle,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     1,
     true,
     2,
     0,
     70,
     15},

    // Ochisabi Chorus: stripped to vocal + keys, voice limit=2, guide tone 65%, vocal range 15st
    {SectionType::Chorus,
     8,
     TrackMask::Vocal | TrackMask::Chord | TrackMask::SE,
     EntryPattern::GradualBuild,
     SectionEnergy::High,
     82,
     90,
     PeakLevel::Medium,
     DrumRole::Full,
     0.25f,
     SectionModifier::Ochisabi,
     100,
     ExitPattern::None,
     TimeFeel::LaidBack,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     false,
     2,
     0,
     65,
     15},

    // Last chorus: Strum, voice limit=3 (relaxed), guide tone 60%, vocal range 18st (wider)
    {SectionType::Chorus,
     8,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     90,
     100,
     PeakLevel::Max,
     DrumRole::Full,
     0.3f,
     SectionModifier::Climactic,
     100,
     ExitPattern::FinalHit,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     false,
     3,
     0,
     60,
     18},

    // Outro: fade out (all defaults)
    {SectionType::Outro, 8, TrackMask::Chord, EntryPattern::Immediate, SectionEnergy::Low, 55, 50,
     PeakLevel::None, DrumRole::Full, 0.1f, SectionModifier::None, 100, ExitPattern::Fadeout,
     TimeFeel::LaidBack, 2.0f, ChorusDropStyle::None},
};

// IdolStandard: Classic idol pop - memorable melody, gradual energy build
// Structure: Intro(4) -> A(8) -> B(8) -> Chorus(8) -> A(8) -> B(8) -> Chorus(8)
//            -> Bridge(8) -> LastChorus(16) -> Outro(4) = 80 bars
// Uses OnBeat time_feel for clean idol pop timing, Subtle drops for smooth transitions
constexpr SectionSlot IDOL_STANDARD_FLOW[] = {
    // Intro: keys over kick and hat
    {SectionType::Intro, 4, TrackMask::Chord | TrackMask::Drums | TrackMask::SE,
     EntryPattern::Immediate, SectionEnergy::Low, 60, 50, PeakLevel::None, DrumRole::Minimal, -1.0f,
     SectionModifier::None, 100, ExitPattern::None, TimeFeel::OnBeat, 1.0f, ChorusDropStyle::None},

    // A melody: Strum, voice limit=3, guide tone 55%, phrase tail rest
    // Bass joins from 1st A: idol references keep bass through verses
    {SectionType::A,
     8,
     TrackMask::Vocal | TrackMask::Drums | TrackMask::Chord | TrackMask::Bass,
     EntryPattern::GradualBuild,
     SectionEnergy::Low,
     65,
     60,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     1.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     true,
     3,
     0,
     55,
     0},

    // B melody: Strum, voice limit=3, guide tone 65%, phrase tail rest
    // Guitar/Aux/Motif join here: idol references keep comping through the pre-chorus
    {SectionType::B,
     8,
     TrackMask::Vocal | TrackMask::Drums | TrackMask::Bass | TrackMask::Chord | TrackMask::Guitar |
         TrackMask::Aux | TrackMask::Motif | TrackMask::SE,
     EntryPattern::GradualBuild,
     SectionEnergy::Medium,
     72,
     75,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::Sustain,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::Subtle,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     true,
     3,
     0,
     65,
     0,
     4},

    // First Chorus: Strum, no voice limit, guide tone 60%, Driving bass (8th pulse)
    {SectionType::Chorus,
     8,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::High,
     82,
     90,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     false,
     0,
     0,
     60,
     0,
     4},

    // 2nd A melody: Strum, voice limit=3, guide tone 55%, phrase tail rest
    // Guitar+Motif join from 2nd A (energy escalation vs 1st A)
    {SectionType::A,
     8,
     TrackMask::Vocal | TrackMask::Drums | TrackMask::Chord | TrackMask::Bass | TrackMask::Guitar |
         TrackMask::Motif,
     EntryPattern::Immediate,
     SectionEnergy::Medium,
     68,
     65,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     1.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     true,
     3,
     0,
     55,
     0},

    // 2nd B melody: Strum, voice limit=3, guide tone 65%, phrase tail rest
    // Guitar/Aux/Motif join: final build before last choruses
    {SectionType::B,
     8,
     TrackMask::Vocal | TrackMask::Drums | TrackMask::Bass | TrackMask::Chord | TrackMask::Guitar |
         TrackMask::Aux | TrackMask::Motif | TrackMask::SE,
     EntryPattern::GradualBuild,
     SectionEnergy::High,
     75,
     80,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::Sustain,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::Subtle,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     true,
     3,
     0,
     65,
     0,
     4},

    // 2nd Chorus: Strum, no voice limit, guide tone 60%, SlapPop bass
    {SectionType::Chorus,
     8,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::High,
     85,
     95,
     PeakLevel::Medium,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     false,
     0,
     0,
     60,
     0,
     16},

    // Bridge: sparse, voice limit=2, guide tone 70%, phrase tail rest
    {SectionType::Bridge,
     8,
     TrackMask::Vocal | TrackMask::Chord | TrackMask::Drums,
     EntryPattern::Immediate,
     SectionEnergy::Medium,
     70,
     70,
     PeakLevel::None,
     DrumRole::Minimal,
     -1.0f,
     SectionModifier::Transitional,
     100,
     ExitPattern::Sustain,
     TimeFeel::LaidBack,
     1.0f,
     ChorusDropStyle::Dramatic,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     0,
     true,
     2,
     0,
     70,
     0},

    // Last Chorus: Strum, no voice limit, guide tone 60%, Driving bass (8th pulse)
    {SectionType::Chorus,
     16,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     95,
     100,
     PeakLevel::Max,
     DrumRole::Full,
     -1.0f,
     SectionModifier::Climactic,
     100,
     ExitPattern::FinalHit,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     false,
     0,
     0,
     60,
     0,
     4},

    // Outro (all defaults)
    {SectionType::Outro, 4, TrackMask::Drums | TrackMask::Chord, EntryPattern::Immediate,
     SectionEnergy::Low, 60, 50, PeakLevel::None, DrumRole::Ambient, -1.0f, SectionModifier::None,
     100, ExitPattern::Fadeout, TimeFeel::LaidBack, 2.0f, ChorusDropStyle::None},
};

// IdolHyper's repeated sections grow from a short chorus teaser into two full
// refrains, an instrumental break, an ochisabi reprise, and a final peak.
constexpr SectionSlot makeIdolHyperSlot(SectionType type, uint8_t bars, TrackMask tracks,
                                        EntryPattern entry, SectionEnergy energy,
                                        uint8_t base_velocity, uint8_t density, PeakLevel peak,
                                        DrumRole drums) {
  SectionSlot slot{};
  slot.type = type;
  slot.bars = bars;
  slot.enabled_tracks = tracks;
  slot.entry_pattern = entry;
  slot.energy = energy;
  slot.base_velocity = base_velocity;
  slot.density_percent = density;
  slot.peak_level = peak;
  slot.drum_role = drums;
  slot.swing_amount = 0.5f;
  slot.time_feel = TimeFeel::Pushed;
  // Keep the same harmonic pace under the teaser and every return of its melody.
  slot.harmonic_rhythm = 0.5f;
  return slot;
}

constexpr SectionSlot IDOL_HYPER_INTRO = [] {
  auto slot = makeIdolHyperSlot(SectionType::Intro, 2, TrackMask::All, EntryPattern::DropIn,
                                SectionEnergy::High, 85, 90, PeakLevel::None, DrumRole::Full);
  slot.guitar_style_hint = 5;  // RhythmChord
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_TEASER = [] {
  auto slot = makeIdolHyperSlot(
      SectionType::Chorus, 4,
      TrackMask::Vocal | TrackMask::Chord | TrackMask::Bass | TrackMask::Motif | TrackMask::Drums |
          TrackMask::SE | TrackMask::Arpeggio,
      EntryPattern::DropIn, SectionEnergy::High, 78, 76, PeakLevel::None, DrumRole::Minimal);
  slot.swing_amount = 0.35f;
  slot.max_moving_voices = 3;
  slot.guide_tone_rate = 55;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_VERSE_ONE = [] {
  auto slot = makeIdolHyperSlot(SectionType::A, 8,
                                TrackMask::Vocal | TrackMask::Chord | TrackMask::Bass |
                                    TrackMask::Motif | TrackMask::Drums | TrackMask::SE,
                                EntryPattern::Immediate, SectionEnergy::Medium, 68, 68,
                                PeakLevel::None, DrumRole::Minimal);
  slot.swing_amount = 0.0f;
  slot.time_feel = TimeFeel::OnBeat;
  slot.phrase_tail_rest = true;
  slot.max_moving_voices = 2;
  slot.guide_tone_rate = 50;
  slot.harmonic_rhythm = 1.0f;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_PRECHORUS_ONE = [] {
  auto slot = makeIdolHyperSlot(SectionType::B, 4, TrackMask::All & ~TrackMask::Aux,
                                EntryPattern::GradualBuild, SectionEnergy::High, 84, 90,
                                PeakLevel::None, DrumRole::Full);
  slot.swing_amount = 0.45f;
  slot.exit_pattern = ExitPattern::Sustain;
  slot.drop_style = ChorusDropStyle::Continuous;
  slot.phrase_tail_rest = false;
  slot.max_moving_voices = 3;
  slot.guide_tone_rate = 60;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_FULL_CHORUS_ONE = [] {
  auto slot = makeIdolHyperSlot(SectionType::Chorus, 8, TrackMask::All, EntryPattern::DropIn,
                                SectionEnergy::Peak, 90, 100, PeakLevel::None, DrumRole::Full);
  slot.max_moving_voices = 3;
  slot.guitar_style_hint = 5;  // RhythmChord
  slot.guide_tone_rate = 55;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_VERSE_TWO = [] {
  auto slot = makeIdolHyperSlot(
      SectionType::A, 8,
      TrackMask::Vocal | TrackMask::Chord | TrackMask::Bass | TrackMask::Motif | TrackMask::Aux |
          TrackMask::Drums | TrackMask::Guitar | TrackMask::SE,
      EntryPattern::Immediate, SectionEnergy::High, 74, 78, PeakLevel::None, DrumRole::Full);
  slot.swing_amount = 0.2f;
  slot.time_feel = TimeFeel::Pushed;
  slot.guitar_style_hint = 5;  // RhythmChord enters in the second verse
  slot.phrase_tail_rest = true;
  slot.max_moving_voices = 3;
  slot.guide_tone_rate = 52;
  slot.harmonic_rhythm = 1.0f;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_PRECHORUS_TWO = [] {
  auto slot = IDOL_HYPER_PRECHORUS_ONE;
  slot.base_velocity = 88;
  slot.density_percent = 94;
  slot.enabled_tracks = TrackMask::All;
  slot.drop_style = ChorusDropStyle::Brief;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_FULL_CHORUS_TWO = [] {
  auto slot = IDOL_HYPER_FULL_CHORUS_ONE;
  slot.base_velocity = 93;
  slot.peak_level = PeakLevel::Medium;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_MIX_BREAK = [] {
  auto slot = makeIdolHyperSlot(
      SectionType::MixBreak, 4,
      TrackMask::Chord | TrackMask::Bass | TrackMask::Motif | TrackMask::Drums | TrackMask::SE,
      EntryPattern::Immediate, SectionEnergy::High, 80, 82, PeakLevel::None, DrumRole::Full);
  slot.swing_amount = 0.3f;
  slot.time_feel = TimeFeel::OnBeat;
  slot.exit_pattern = ExitPattern::CutOff;
  slot.harmonic_rhythm = 1.0f;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_OCHISABI = [] {
  auto slot = makeIdolHyperSlot(
      SectionType::Chorus, 4, TrackMask::Vocal | TrackMask::Chord | TrackMask::SE,
      EntryPattern::DropIn, SectionEnergy::High, 66, 62, PeakLevel::None, DrumRole::FXOnly);
  slot.modifier = SectionModifier::Ochisabi;
  slot.swing_amount = 0.0f;
  slot.time_feel = TimeFeel::OnBeat;
  slot.max_moving_voices = 2;
  slot.guide_tone_rate = 55;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_FINAL_CHORUS = [] {
  auto slot = makeIdolHyperSlot(SectionType::Chorus, 12, TrackMask::All, EntryPattern::DropIn,
                                SectionEnergy::Peak, 98, 100, PeakLevel::Max, DrumRole::Full);
  slot.modifier = SectionModifier::Climactic;
  slot.exit_pattern = ExitPattern::FinalHit;
  slot.guitar_style_hint = 6;  // TremoloPick
  slot.bass_style_hint = 17;   // FastRun
  slot.guide_tone_rate = 55;
  return slot;
}();

constexpr SectionSlot IDOL_HYPER_FLOW[] = {
    IDOL_HYPER_INTRO,         IDOL_HYPER_TEASER,          IDOL_HYPER_VERSE_ONE,
    IDOL_HYPER_PRECHORUS_ONE, IDOL_HYPER_FULL_CHORUS_ONE, IDOL_HYPER_VERSE_TWO,
    IDOL_HYPER_PRECHORUS_TWO, IDOL_HYPER_FULL_CHORUS_TWO, IDOL_HYPER_MIX_BREAK,
    IDOL_HYPER_OCHISABI,      IDOL_HYPER_FINAL_CHORUS,
};

// IdolKawaii: Sweet, bouncy idol pop - restrained dynamics, cute vibe
// Structure: Intro(4) -> A(8) -> Chorus(8) -> A(8) -> Chorus(8) -> CuteBreak(4)
//            -> LastChorus(12) = 52 bars
// Uses OnBeat time_feel for bouncy feel, Subtle drops for gentle transitions
constexpr SectionSlot IDOL_KAWAII_FLOW[] = {
    // Intro: soft, cute (all defaults)
    {SectionType::Intro, 4,
     TrackMask::Chord | TrackMask::Drums | TrackMask::Aux | TrackMask::Motif | TrackMask::SE,
     EntryPattern::Immediate, SectionEnergy::Low, 55, 50, PeakLevel::None, DrumRole::Minimal, -1.0f,
     SectionModifier::None, 100, ExitPattern::None, TimeFeel::OnBeat, 1.0f, ChorusDropStyle::None},

    // A melody: Fingerpick, voice limit=2, guide tone 60%, vocal range 12st, phrase tail rest
    {SectionType::A,
     8,
     TrackMask::Vocal | TrackMask::Drums | TrackMask::Chord | TrackMask::Aux | TrackMask::Motif,
     EntryPattern::Immediate,
     SectionEnergy::Low,
     60,
     60,
     PeakLevel::None,
     DrumRole::Minimal,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     1.0f,
     ChorusDropStyle::Subtle,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     1,
     true,
     2,
     0,
     60,
     12},

    // First Chorus: Strum, voice limit=3, guide tone 55%, vocal range 12st
    {SectionType::Chorus,
     8,
     TrackMask::Vocal | TrackMask::Drums | TrackMask::Chord | TrackMask::Bass | TrackMask::Aux |
         TrackMask::Motif | TrackMask::SE,
     EntryPattern::DropIn,
     SectionEnergy::Medium,
     70,
     75,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     false,
     3,
     0,
     55,
     12},

    // 2nd A melody: Fingerpick, voice limit=2, guide tone 60%, vocal range 12st, phrase tail rest
    {SectionType::A,
     8,
     TrackMask::Vocal | TrackMask::Drums | TrackMask::Chord | TrackMask::Bass | TrackMask::Aux |
         TrackMask::Motif,
     EntryPattern::Immediate,
     SectionEnergy::Medium,
     65,
     65,
     PeakLevel::None,
     DrumRole::Minimal,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     1.0f,
     ChorusDropStyle::Subtle,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     1,
     true,
     2,
     0,
     60,
     12},

    // 2nd Chorus: the band stays in; the break after it is the one stripped section
    // voice limit=3, guide tone 55%, vocal range 12st
    {SectionType::Chorus,
     8,
     TrackMask::Vocal | TrackMask::Drums | TrackMask::Chord | TrackMask::Bass | TrackMask::Aux |
         TrackMask::Motif | TrackMask::SE,
     EntryPattern::DropIn,
     SectionEnergy::High,
     75,
     80,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     false,
     3,
     0,
     55,
     12},

    // Cute Break (all defaults)
    {SectionType::Interlude, 4, TrackMask::Chord | TrackMask::Vocal | TrackMask::Aux,
     EntryPattern::Immediate, SectionEnergy::Low, 55, 50, PeakLevel::None, DrumRole::Minimal, -1.0f,
     SectionModifier::None, 100, ExitPattern::None, TimeFeel::LaidBack, 2.0f,
     ChorusDropStyle::Subtle},

    // Last Chorus: Strum, voice limit=3, guide tone 55%, vocal range 12st
    {SectionType::Chorus,
     12,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::High,
     80,
     85,
     PeakLevel::Max,
     DrumRole::Full,
     -1.0f,
     SectionModifier::Climactic,
     100,
     ExitPattern::FinalHit,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     false,
     3,
     0,
     55,
     12},
};

// IdolCoolPop: Cool, stylish idol pop - four-on-floor, uniform dynamics
// Structure: Intro(8) -> A(8) -> Chorus(8) -> B(8) -> Chorus(8) -> DanceBreak(8)
//            -> LastChorus(16) = 64 bars
// Straight timing (0.0f) for tight four-on-floor dance feel
// Uses Pushed time_feel for driving energy, Dramatic drop for tension
constexpr SectionSlot IDOL_COOLPOP_FLOW[] = {
    // Intro: PedalTone, voice limit=3
    {SectionType::Intro,
     8,
     TrackMask::All,
     EntryPattern::Stagger,
     SectionEnergy::Medium,
     75,
     80,
     PeakLevel::None,
     DrumRole::Full,
     0.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     false,
     3,
     0,
     0,
     0},

    // A melody: PedalTone, voice limit=3, guide tone 50%
    {SectionType::A,
     8,
     TrackMask::All,
     EntryPattern::Immediate,
     SectionEnergy::Medium,
     78,
     85,
     PeakLevel::None,
     DrumRole::Full,
     0.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     false,
     3,
     0,
     50,
     0},

    // First Chorus: RhythmChord, voice limit=3, guide tone 50%
    {SectionType::Chorus,
     8,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::High,
     85,
     90,
     PeakLevel::None,
     DrumRole::Full,
     0.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     5,
     false,
     3,
     0,
     50,
     0},

    // B melody: PedalTone, voice limit=3, guide tone 55%, phrase tail rest
    {SectionType::B,
     8,
     TrackMask::All,
     EntryPattern::Immediate,
     SectionEnergy::Medium,
     80,
     85,
     PeakLevel::None,
     DrumRole::Full,
     0.0f,
     SectionModifier::None,
     100,
     ExitPattern::CutOff,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::Dramatic,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     4,
     true,
     3,
     0,
     55,
     0},

    // 2nd Chorus: RhythmChord, voice limit=3, guide tone 50%
    {SectionType::Chorus,
     8,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::High,
     88,
     95,
     PeakLevel::Medium,
     DrumRole::Full,
     0.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     5,
     false,
     3,
     0,
     50,
     0},

    // Dance Break (all defaults)
    {SectionType::Interlude, 8, TrackMask::Drums | TrackMask::Bass | TrackMask::Arpeggio,
     EntryPattern::Immediate, SectionEnergy::High, 85, 95, PeakLevel::None, DrumRole::Full, 0.0f,
     SectionModifier::None, 100, ExitPattern::CutOff, TimeFeel::Pushed, 0.5f,
     ChorusDropStyle::DrumHit},

    // Last Chorus: SweepArpeggio, no voice limit, guide tone 50%
    {SectionType::Chorus,
     16,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     92,
     100,
     PeakLevel::Max,
     DrumRole::Full,
     0.0f,
     SectionModifier::Climactic,
     100,
     ExitPattern::FinalHit,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     7,
     false,
     0,
     0,
     50,
     0},
};

// IdolEmo: Emotional idol pop - quiet start, explosive finish
// Structure: Intro(4) -> A(8) -> B(8) -> Chorus(8) -> QuietA(4) -> Build(8)
//            -> LastChorus(16) -> Outro(4) = 60 bars
// Uses LaidBack time_feel for intimate sections, Pushed for climax
constexpr SectionSlot IDOL_EMO_FLOW[] = {
    // Intro: chord only (all defaults)
    {SectionType::Intro, 4, TrackMask::Chord | TrackMask::SE, EntryPattern::Immediate,
     SectionEnergy::Low, 55, 50, PeakLevel::None, DrumRole::Ambient, -1.0f, SectionModifier::None,
     100, ExitPattern::None, TimeFeel::LaidBack, 2.0f, ChorusDropStyle::None},

    // A melody: Fingerpick, voice limit=2, guide tone 70%, vocal range 12st, phrase tail rest
    {SectionType::A,
     8,
     TrackMask::Vocal | TrackMask::Chord | TrackMask::Bass,
     EntryPattern::Immediate,
     SectionEnergy::Low,
     58,
     55,
     PeakLevel::None,
     DrumRole::Ambient,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::LaidBack,
     1.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     1,
     true,
     2,
     0,
     70,
     12},

    // B melody: Strum, voice limit=3, guide tone 65%, vocal range 15st, phrase tail rest
    {SectionType::B,
     8,
     TrackMask::Basic | TrackMask::SE,
     EntryPattern::GradualBuild,
     SectionEnergy::Medium,
     65,
     65,
     PeakLevel::None,
     DrumRole::Minimal,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::Sustain,
     TimeFeel::LaidBack,
     1.0f,
     ChorusDropStyle::Subtle,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     true,
     3,
     0,
     65,
     15},

    // First Chorus: PowerChord, voice limit=3, guide tone 60%
    // Aux pads under the first chorus, as under the last
    {SectionType::Chorus,
     8,
     TrackMask::Vocal | TrackMask::Drums | TrackMask::Chord | TrackMask::Bass | TrackMask::Aux |
         TrackMask::SE,
     EntryPattern::DropIn,
     SectionEnergy::High,
     78,
     80,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     3,
     false,
     3,
     0,
     60,
     0},

    // Quiet A: Fingerpick, voice limit=2, guide tone 70%, vocal range 12st, phrase tail
    // rest
    {SectionType::A,
     4,
     TrackMask::Basic,
     EntryPattern::Immediate,
     SectionEnergy::Low,
     55,
     50,
     PeakLevel::None,
     DrumRole::Minimal,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::None,
     TimeFeel::LaidBack,
     2.0f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     1,
     true,
     2,
     0,
     70,
     12},

    // Build: Strum, voice limit=3, guide tone 65%, phrase tail rest
    {SectionType::B,
     8,
     TrackMask::All,
     EntryPattern::GradualBuild,
     SectionEnergy::High,
     75,
     85,
     PeakLevel::None,
     DrumRole::Full,
     -1.0f,
     SectionModifier::None,
     100,
     ExitPattern::CutOff,
     TimeFeel::OnBeat,
     0.5f,
     ChorusDropStyle::Dramatic,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     2,
     true,
     3,
     0,
     65,
     0},

    // Last Chorus: RhythmChord, voice limit=4 (relaxed), guide tone 55%
    {SectionType::Chorus,
     16,
     TrackMask::All,
     EntryPattern::DropIn,
     SectionEnergy::Peak,
     95,
     100,
     PeakLevel::Max,
     DrumRole::Full,
     -1.0f,
     SectionModifier::Climactic,
     100,
     ExitPattern::FinalHit,
     TimeFeel::Pushed,
     0.5f,
     ChorusDropStyle::None,
     0,
     false,
     TrackMask::None,
     TrackMask::None,
     5,
     false,
     4,
     0,
     55,
     0},

    // Outro (all defaults)
    {SectionType::Outro, 4, TrackMask::Chord | TrackMask::Vocal, EntryPattern::Immediate,
     SectionEnergy::Low, 55, 50, PeakLevel::None, DrumRole::Ambient, -1.0f, SectionModifier::None,
     100, ExitPattern::Fadeout, TimeFeel::LaidBack, 2.0f, ChorusDropStyle::None},
};

}  // namespace

// ============================================================================
// Blueprint Presets
// ============================================================================

namespace {

// Vocal styles an Auto vocal style resolves to. A blueprint is a production
// identity, and the singer is part of it: resolving from the style preset alone
// gave every blueprint the same singer for a given seed.

constexpr VocalStyleWeight RHYTHMLOCK_VOCAL_STYLES[] = {
    {VocalStylePreset::Vocaloid, 35},
    {VocalStylePreset::UltraVocaloid, 15},
    {VocalStylePreset::CoolSynth, 25},
    {VocalStylePreset::Anime, 25},
};

constexpr VocalStyleWeight BALLAD_VOCAL_STYLES[] = {
    {VocalStylePreset::Ballad, 70},
    {VocalStylePreset::Standard, 30},
};

constexpr VocalStyleWeight IDOL_STANDARD_VOCAL_STYLES[] = {
    {VocalStylePreset::Idol, 50},
    {VocalStylePreset::BrightKira, 30},
    {VocalStylePreset::CuteAffected, 20},
};

constexpr VocalStyleWeight IDOL_HYPER_VOCAL_STYLES[] = {
    {VocalStylePreset::Idol, 35},
    {VocalStylePreset::Vocaloid, 25},
    {VocalStylePreset::UltraVocaloid, 15},
    {VocalStylePreset::BrightKira, 25},
};

constexpr VocalStyleWeight IDOL_KAWAII_VOCAL_STYLES[] = {
    {VocalStylePreset::CuteAffected, 50},
    {VocalStylePreset::Idol, 30},
    {VocalStylePreset::BrightKira, 20},
};

constexpr VocalStyleWeight IDOL_COOLPOP_VOCAL_STYLES[] = {
    {VocalStylePreset::CoolSynth, 40},
    {VocalStylePreset::Idol, 25},
    {VocalStylePreset::Vocaloid, 20},
    {VocalStylePreset::KPop, 15},
};

constexpr VocalStyleWeight IDOL_EMO_VOCAL_STYLES[] = {
    {VocalStylePreset::Anime, 40},
    {VocalStylePreset::Idol, 35},
    {VocalStylePreset::Vocaloid, 25},
};

constexpr ProductionBlueprint BLUEPRINTS[] = {
    // 0: Traditional (backward compatible)
    {
        "Traditional",
        42,  // weight: 42%
        GenerationParadigm::Traditional,
        nullptr,
        0,  // Use existing StructurePattern
        RiffPolicy::Free,
        false,                                // drums_sync_vocal
        false,                                // drums_required
        true,                                 // intro_kick
        true,                                 // intro_bass
        40,                                   // intro_stagger_percent
        30,                                   // euclidean_drums_percent
        PercussionPolicy::Standard,           // percussion_policy
        false,                                // addictive_mode
        0,                                    // mood_mask: all moods allowed
        {127, 108, 12, false,                 // max_velocity, max_pitch, max_leap, prefer_stepwise
         InstrumentSkillLevel::Intermediate,  // bass_skill
         InstrumentSkillLevel::Intermediate,  // keys_skill
         InstrumentModelMode::ConstraintsOnly,  // instrument_mode
         false,                                 // guitar_below_vocal
         0.3f},                                 // ritardando_amount (Traditional: default)
        // aux_profile: Mood default program, default scaling, MelodicHook in
        // choruses instead of a pad: pop references carry an active aux line
        // there (1.9-6.7 notes/bar); EmotionalPad measured ~0.7
        {0xFF, AuxFunction::MelodicHook, AuxFunction::MotifCounter, AuxFunction::MelodicHook, 1.0f,
         1.0f, -2},
        122,
        96,
        150,
    },

    // 1: RhythmLock (rhythm-synced, RhythmSync-oriented)
    {
        "RhythmLock",
        14,  // weight: 14%
        GenerationParadigm::RhythmSync,
        RHYTHMLOCK_FLOW,
        static_cast<uint8_t>(sizeof(RHYTHMLOCK_FLOW) / sizeof(RHYTHMLOCK_FLOW[0])),
        RiffPolicy::Locked,
        true,                    // drums_sync_vocal
        true,                    // drums_required (RhythmSync needs drums)
        false,                   // intro_kick (no kick in intro)
        false,                   // intro_bass (no bass in intro)
        70,                      // intro_stagger_percent (high chance for staggered build)
        50,                      // euclidean_drums_percent (rhythm-sync benefits from euclidean)
        PercussionPolicy::Full,  // percussion_policy (high energy, rhythm-driven)
        false,                   // addictive_mode
        0,                       // mood_mask: all moods allowed
        {127, 108, 9, false,     // max_velocity, max_pitch, max_leap, prefer_stepwise
         InstrumentSkillLevel::Advanced,  // bass_skill
         InstrumentSkillLevel::Advanced,  // keys_skill
         InstrumentModelMode::Full,       // instrument_mode
         true,                            // guitar_below_vocal
         0.15f},                          // ritardando_amount (RhythmLock: tight rhythm, subtle)
        // aux_profile: Square Lead, PulseLoop throughout: RhythmSync references
        // hold ONE aux pulse cell for most of the song (repeat_cell_consistency
        // 0.625-0.742), so the chorus keeps the same loop instead of switching
        // to a GrooveAccent cell. density 1.0: references show 2.9+ notes/bar.
        {80, AuxFunction::PulseLoop, AuxFunction::PulseLoop, AuxFunction::PulseLoop, 0.8f, 1.25f,
         -4},
        168,
        160,
        175,
        RHYTHMLOCK_VOCAL_STYLES,
        static_cast<uint8_t>(sizeof(RHYTHMLOCK_VOCAL_STYLES) / sizeof(RHYTHMLOCK_VOCAL_STYLES[0])),
    },

    // 2: StoryPop (melody-driven story pop)
    {
        "StoryPop",
        10,  // weight: 10%
        GenerationParadigm::MelodyDriven,
        STORYPOP_FLOW,
        static_cast<uint8_t>(sizeof(STORYPOP_FLOW) / sizeof(STORYPOP_FLOW[0])),
        RiffPolicy::Evolving,
        false,                                // drums_sync_vocal
        false,                                // drums_required
        true,                                 // intro_kick
        true,                                 // intro_bass
        50,                                   // intro_stagger_percent
        40,                                   // euclidean_drums_percent
        PercussionPolicy::Minimal,            // percussion_policy (story focus, minimal percussion)
        false,                                // addictive_mode
        0,                                    // mood_mask: all moods allowed
        {127, 108, 12, false,                 // max_velocity, max_pitch, max_leap, prefer_stepwise
         InstrumentSkillLevel::Intermediate,  // bass_skill
         InstrumentSkillLevel::Intermediate,  // keys_skill
         InstrumentModelMode::ConstraintsOnly,  // instrument_mode
         true,                                  // guitar_below_vocal
         0.3f},                                 // ritardando_amount (StoryPop: narrative ending)
        // aux_profile: Mood default, PhraseTail for gap-filling, gentle EmotionalPad chorus
        {0xFF, AuxFunction::MelodicHook, AuxFunction::PhraseTail, AuxFunction::EmotionalPad, 0.7f,
         0.75f, -2},
        128,
        112,
        148,
    },

    // 3: Ballad (sparse, emotional)
    {
        "Ballad",
        4,  // weight: 4%
        GenerationParadigm::MelodyDriven,
        BALLAD_FLOW,
        static_cast<uint8_t>(sizeof(BALLAD_FLOW) / sizeof(BALLAD_FLOW[0])),
        RiffPolicy::Free,
        false,                   // drums_sync_vocal
        false,                   // drums_required
        false,                   // intro_kick
        false,                   // intro_bass
        60,                      // intro_stagger_percent
        20,                      // euclidean_drums_percent (keep simple patterns for ballad)
        PercussionPolicy::None,  // percussion_policy (ballad: no aux percussion)
        false,                   // addictive_mode
        // mood_mask: EmotionalPop(5), Sentimental(6), Chill(7), Ballad(8), Nostalgic(11)
        (1u << 5) | (1u << 6) | (1u << 7) | (1u << 8) | (1u << 11),
        {100, 84, 9, true,  // max_vel=100, max_pitch=C6(84), prefer_stepwise for lyrical flow
         InstrumentSkillLevel::Beginner,        // bass_skill
         InstrumentSkillLevel::Beginner,        // keys_skill
         InstrumentModelMode::ConstraintsOnly,  // instrument_mode
         true,                                  // guitar_below_vocal
         0.4f},                                 // ritardando_amount (Ballad: dramatic slowdown)
        // aux_profile: Choir Aahs, SustainPad throughout, very quiet and sparse
        {52, AuxFunction::SustainPad, AuxFunction::SustainPad, AuxFunction::SustainPad, 0.5f, 0.5f,
         -7},
        82,
        68,
        98,
        BALLAD_VOCAL_STYLES,
        static_cast<uint8_t>(sizeof(BALLAD_VOCAL_STYLES) / sizeof(BALLAD_VOCAL_STYLES[0])),
    },

    // 4: IdolStandard (classic idol pop: memorable melody, gradual build)
    {
        "IdolStandard",
        10,  // weight: 10%
        GenerationParadigm::MelodyDriven,
        IDOL_STANDARD_FLOW,
        static_cast<uint8_t>(sizeof(IDOL_STANDARD_FLOW) / sizeof(IDOL_STANDARD_FLOW[0])),
        RiffPolicy::Evolving,
        false,                                  // drums_sync_vocal
        false,                                  // drums_required
        true,                                   // intro_kick
        false,                                  // intro_bass
        70,                                     // intro_stagger_percent (gradual build concept)
        35,                                     // euclidean_drums_percent
        PercussionPolicy::Standard,             // percussion_policy (classic idol)
        false,                                  // addictive_mode
        0,                                      // mood_mask: all moods allowed
        {127, 108, 10, false,                   // max_leap=10 for memorable melodies
         InstrumentSkillLevel::Intermediate,    // bass_skill
         InstrumentSkillLevel::Intermediate,    // keys_skill
         InstrumentModelMode::ConstraintsOnly,  // instrument_mode
         false,                                 // guitar_below_vocal
         0.25f,                                 // ritardando_amount (IdolStandard)
         10},  // motif_note_count: busy idol synth riff (refs 4.8-9 notes/bar)
        // aux_profile: Mood default, PhraseTail verse, Unison chorus for idol power
        // density 1.0: idol references show aux lines at 2.9-10.3 notes/bar
        {0xFF, AuxFunction::MelodicHook, AuxFunction::PhraseTail, AuxFunction::Unison, 0.90f, 1.0f,
         -2},
        150,
        138,
        168,
        IDOL_STANDARD_VOCAL_STYLES,
        static_cast<uint8_t>(sizeof(IDOL_STANDARD_VOCAL_STYLES) /
                             sizeof(IDOL_STANDARD_VOCAL_STYLES[0])),
    },

    // 5: IdolHyper (high BPM, chorus-first, high density)
    {
        "IdolHyper",
        6,  // weight: 6%
        GenerationParadigm::RhythmSync,
        IDOL_HYPER_FLOW,
        static_cast<uint8_t>(sizeof(IDOL_HYPER_FLOW) / sizeof(IDOL_HYPER_FLOW[0])),
        RiffPolicy::Locked,
        true,                    // drums_sync_vocal
        true,                    // drums_required (RhythmSync needs drums)
        true,                    // intro_kick
        true,                    // intro_bass
        0,                       // intro_stagger_percent (2-bar intro, too short)
        60,                      // euclidean_drums_percent (high energy, synth-like patterns)
        PercussionPolicy::Full,  // percussion_policy (high energy, full percussion)
        false,                   // addictive_mode
        // mood_mask: EnergeticDance(2), ElectroPop(13), IdolPop(14), FutureBass(18)
        (1u << 2) | (1u << 13) | (1u << 14) | (1u << 18),
        {110, 96, 12, false,              // max_vel=110, max_pitch=C7(96), max_leap=12
         InstrumentSkillLevel::Advanced,  // bass_skill
         InstrumentSkillLevel::Advanced,  // keys_skill
         InstrumentModelMode::Full,       // instrument_mode
         true,                            // guitar_below_vocal
         0.1f},                           // ritardando_amount (IdolHyper: minimal, high-energy)
        // aux_profile: Square Lead, PulseLoop/GrooveAccent, high energy punch
        {80, AuxFunction::GrooveAccent, AuxFunction::PulseLoop, AuxFunction::GrooveAccent, 0.85f,
         0.9f, -4},
        168,
        160,
        175,
        IDOL_HYPER_VOCAL_STYLES,
        static_cast<uint8_t>(sizeof(IDOL_HYPER_VOCAL_STYLES) / sizeof(IDOL_HYPER_VOCAL_STYLES[0])),
    },

    // 6: IdolKawaii (sweet, bouncy, restrained)
    {
        "IdolKawaii",
        5,  // weight: 5%
        GenerationParadigm::MelodyDriven,
        IDOL_KAWAII_FLOW,
        static_cast<uint8_t>(sizeof(IDOL_KAWAII_FLOW) / sizeof(IDOL_KAWAII_FLOW[0])),
        RiffPolicy::Locked,
        false,  // drums_sync_vocal: false for MelodyDriven (drums follow vocal phrases)
        false,  // drums_required: MelodyDriven doesn't require drums
        false,  // intro_kick
        false,  // intro_bass
        40,     // intro_stagger_percent
        25,     // euclidean_drums_percent (simple bouncy patterns)
        PercussionPolicy::Minimal,  // percussion_policy (kawaii: clap only)
        false,                      // addictive_mode
        // mood_mask: BrightUpbeat(1), IdolPop(14), AnimeHighEnergy(16)
        (1u << 1) | (1u << 14) | (1u << 16),
        {80, 86, 7, true,  // max_vel=80, max_pitch=D6(86), max_leap=7, prefer_stepwise
         InstrumentSkillLevel::Beginner,        // bass_skill
         InstrumentSkillLevel::Beginner,        // keys_skill
         InstrumentModelMode::ConstraintsOnly,  // instrument_mode
         true,                                  // guitar_below_vocal
         0.2f,                                  // ritardando_amount (IdolKawaii: soft ending)
         8},                                    // motif_note_count: bouncy but restrained
        // aux_profile: Music Box, MelodicHook throughout for cute sparkle, low density
        {10, AuxFunction::MelodicHook, AuxFunction::MelodicHook, AuxFunction::MelodicHook, 0.6f,
         0.6f, -5},
        132,
        124,
        146,
        IDOL_KAWAII_VOCAL_STYLES,
        static_cast<uint8_t>(sizeof(IDOL_KAWAII_VOCAL_STYLES) /
                             sizeof(IDOL_KAWAII_VOCAL_STYLES[0])),
    },

    // 7: IdolCoolPop (cool, four-on-floor, uniform)
    {
        "IdolCoolPop",
        5,  // weight: 5%
        GenerationParadigm::RhythmSync,
        IDOL_COOLPOP_FLOW,
        static_cast<uint8_t>(sizeof(IDOL_COOLPOP_FLOW) / sizeof(IDOL_COOLPOP_FLOW[0])),
        RiffPolicy::Locked,
        false,  // drums_sync_vocal
        true,   // drums_required (four-on-floor needs drums)
        true,   // intro_kick
        true,   // intro_bass
        80,     // intro_stagger_percent (8-bar intro, full effect)
        // euclidean_drums_percent: the euclidean kick path excludes four-on-floor,
        // so here this only reaches the euclidean snare and the ghost notes
        70,
        PercussionPolicy::Full,           // percussion_policy (funky, full percussion)
        false,                            // addictive_mode
        0,                                // mood_mask: all moods allowed
        {120, 108, 9, false,              // max_vel=120, max_leap=9 for controlled coolness
         InstrumentSkillLevel::Advanced,  // bass_skill
         InstrumentSkillLevel::Advanced,  // keys_skill
         InstrumentModelMode::Full,       // instrument_mode
         true,                            // guitar_below_vocal
         0.15f, 0, DRUM_STYLE_HINT_FOUR_ON_FLOOR},  // drum_style_hint: four-on-floor
        // aux_profile: Square Lead, PulseLoop/GrooveAccent, cool driving energy
        {80, AuxFunction::PulseLoop, AuxFunction::PulseLoop, AuxFunction::GrooveAccent, 0.8f, 0.85f,
         -4},
        170,
        160,
        178,
        IDOL_COOLPOP_VOCAL_STYLES,
        static_cast<uint8_t>(sizeof(IDOL_COOLPOP_VOCAL_STYLES) /
                             sizeof(IDOL_COOLPOP_VOCAL_STYLES[0])),
    },

    // 8: IdolEmo (quiet→explosive, emotional, late peak)
    {
        "IdolEmo",
        4,  // weight: 4%
        GenerationParadigm::MelodyDriven,
        IDOL_EMO_FLOW,
        static_cast<uint8_t>(sizeof(IDOL_EMO_FLOW) / sizeof(IDOL_EMO_FLOW[0])),
        RiffPolicy::Locked,
        false,                   // drums_sync_vocal
        false,                   // drums_required
        false,                   // intro_kick
        false,                   // intro_bass
        50,                      // intro_stagger_percent
        20,                      // euclidean_drums_percent (emotional, simple patterns)
        PercussionPolicy::None,  // percussion_policy (emotional: no aux percussion)
        false,                   // addictive_mode
        // mood_mask: EmotionalPop(5), Sentimental(6), Ballad(8)
        (1u << 5) | (1u << 6) | (1u << 8),
        {127, 108, 12, false,                   // default (emotional dynamics need full range)
         InstrumentSkillLevel::Intermediate,    // bass_skill
         InstrumentSkillLevel::Intermediate,    // keys_skill
         InstrumentModelMode::ConstraintsOnly,  // instrument_mode
         true,                                  // guitar_below_vocal
         0.35f,                                 // ritardando_amount (IdolEmo: emotional slowdown)
         10},  // motif_note_count: busy riff for explosive chorus energy
        // aux_profile: Choir Aahs, SustainPad throughout, very quiet and sparse
        {52, AuxFunction::SustainPad, AuxFunction::SustainPad, AuxFunction::SustainPad, 0.55f, 0.5f,
         -7},
        96,
        82,
        116,
        IDOL_EMO_VOCAL_STYLES,
        static_cast<uint8_t>(sizeof(IDOL_EMO_VOCAL_STYLES) / sizeof(IDOL_EMO_VOCAL_STYLES[0])),
    },

    // 9: BehavioralLoop (addictive, highly repetitive hooks)
    {
        "BehavioralLoop",
        0,  // weight: 0% (explicit selection only, not random)
        // RhythmSync, not Traditional: the riff is this blueprint's identity, and
        // under Traditional the Motif gate in Coordinator::shouldSkipTrack has no
        // reason to keep it -- a blueprint with no section_flow and a non-RhythmSync
        // paradigm skips Motif outright, so LockedPitch and addictive_mode below
        // described a riff that was never generated.
        GenerationParadigm::RhythmSync,
        nullptr,
        0,                                      // Use existing StructurePattern
        RiffPolicy::LockedPitch,                // Fixed riff patterns
        false,                                  // drums_sync_vocal
        false,                                  // drums_required
        true,                                   // intro_kick
        true,                                   // intro_bass
        40,                                     // intro_stagger_percent
        30,                                     // euclidean_drums_percent
        PercussionPolicy::Standard,             // percussion_policy
        true,                                   // addictive_mode - enables Behavioral Loop
        0,                                      // mood_mask: all moods allowed
        {127, 108, 12, false,                   // default constraints
         InstrumentSkillLevel::Intermediate,    // bass_skill
         InstrumentSkillLevel::Intermediate,    // keys_skill
         InstrumentModelMode::ConstraintsOnly,  // instrument_mode
         false,                                 // guitar_below_vocal
         0.3f},                                 // ritardando_amount (BehavioralLoop: default)
        // aux_profile: Mood default, PulseLoop for addictive loop feel
        {0xFF, AuxFunction::MelodicHook, AuxFunction::PulseLoop, AuxFunction::PulseLoop, 0.9f, 0.9f,
         -2},
        128,
        100,
        170,
    },
};

constexpr uint8_t BLUEPRINT_COUNT =
    static_cast<uint8_t>(sizeof(BLUEPRINTS) / sizeof(BLUEPRINTS[0]));

/// @brief Instantiate the field walk so its exhaustiveness is checked here.
///
/// visitBlueprintFields() decomposes every blueprint struct with structured
/// bindings, which only compiles when the identifier list matches the members
/// exactly. Instantiating it in this translation unit means a member added to
/// the table without being given a role breaks this build rather than waiting
/// for a test to be compiled. Nothing calls it, so the linker drops it.
[[maybe_unused]] void checkBlueprintFieldTableIsComplete() {
  visitBlueprintFields(BLUEPRINTS[0], [](BlueprintFieldRole, const char*, const auto&) {});
}

}  // namespace

// ============================================================================
// API Implementation
// ============================================================================

const ProductionBlueprint& getProductionBlueprint(uint8_t id) {
  if (id >= BLUEPRINT_COUNT) {
    return BLUEPRINTS[0];  // Fallback to Traditional
  }
  return BLUEPRINTS[id];
}

uint8_t getProductionBlueprintCount() { return BLUEPRINT_COUNT; }

TrackMask backingLayers(TrackMask mask, SectionType type, const AuxProfile& aux) {
  const bool verse =
      type == SectionType::A || type == SectionType::B || type == SectionType::Bridge;
  if (verse && aux.verse_function == AuxFunction::PhraseTail) return mask & ~TrackMask::Aux;
  return mask;
}

bool slotHasKit(const SectionSlot& slot) {
  return hasTrack(slot.enabled_tracks, TrackMask::Drums) && slot.drum_role != DrumRole::FXOnly;
}

int findBreakdownSlot(const ProductionBlueprint& blueprint) {
  int last_chorus = -1;
  for (int i = 0; i < blueprint.section_count; ++i) {
    if (blueprint.section_flow[i].type == SectionType::Chorus) last_chorus = i;
  }
  if (last_chorus < 1) return -1;
  const SectionSlot& slot = blueprint.section_flow[last_chorus - 1];
  const bool stripped =
      slot.modifier == SectionModifier::Ochisabi ||
      !hasTrack(slot.enabled_tracks, TrackMask::Bass) || !slotHasKit(slot) ||
      (slot.type == SectionType::Chorus && !hasTrack(slot.enabled_tracks, TrackMask::Chord));
  return stripped ? last_chorus - 1 : -1;
}

uint8_t selectProductionBlueprint(std::mt19937& rng, uint8_t explicit_id) {
  // If explicit ID is specified and valid, use it
  if (explicit_id < BLUEPRINT_COUNT) {
    return explicit_id;
  }

  // Calculate total weight
  uint32_t total_weight = 0;
  for (uint8_t i = 0; i < BLUEPRINT_COUNT; ++i) {
    total_weight += BLUEPRINTS[i].weight;
  }

  if (total_weight == 0) {
    return 0;  // Fallback to Traditional
  }

  // Random selection based on weights
  uint32_t roll =
      static_cast<uint32_t>(rng_util::rollRange(rng, 0, static_cast<int>(total_weight - 1)));

  uint32_t cumulative = 0;
  for (uint8_t i = 0; i < BLUEPRINT_COUNT; ++i) {
    cumulative += BLUEPRINTS[i].weight;
    if (roll < cumulative) {
      return i;
    }
  }

  return 0;  // Fallback
}

uint8_t selectProductionBlueprintForMood(std::mt19937& rng, uint8_t explicit_id, uint8_t mood,
                                         uint16_t implicit_bpm) {
  if (explicit_id < BLUEPRINT_COUNT) {
    return explicit_id;
  }

  auto mood_compatible = [mood](uint8_t id) {
    uint32_t mask = BLUEPRINTS[id].mood_mask;
    return mask == 0 || (mask & (1u << mood)) != 0;
  };
  auto plays_at_implicit_tempo = [implicit_bpm](uint8_t id) {
    const auto& bp = BLUEPRINTS[id];
    return implicit_bpm == 0 || bp.tempo_min == 0 || bp.tempo_max == 0 ||
           (bp.tempo_min <= implicit_bpm && implicit_bpm <= bp.tempo_max);
  };

  auto draw = [&rng](auto&& eligible) -> std::optional<uint8_t> {
    uint32_t total_weight = 0;
    for (uint8_t i = 0; i < BLUEPRINT_COUNT; ++i) {
      if (eligible(i)) total_weight += BLUEPRINTS[i].weight;
    }
    if (total_weight == 0) return std::nullopt;

    uint32_t roll =
        static_cast<uint32_t>(rng_util::rollRange(rng, 0, static_cast<int>(total_weight - 1)));
    uint32_t cumulative = 0;
    for (uint8_t i = 0; i < BLUEPRINT_COUNT; ++i) {
      if (!eligible(i)) continue;
      cumulative += BLUEPRINTS[i].weight;
      if (roll < cumulative) return i;
    }
    return std::nullopt;
  };

  if (auto id = draw([&](uint8_t i) { return mood_compatible(i) && plays_at_implicit_tempo(i); })) {
    return *id;
  }
  // No compatible blueprint holds the implicit tempo, so draw among those whose
  // range comes nearest it: resolveTempo clamps to that range's edge.
  auto tempo_distance = [implicit_bpm](uint8_t id) {
    const auto& bp = BLUEPRINTS[id];
    if (implicit_bpm == 0 || bp.tempo_min == 0 || bp.tempo_max == 0) return 0;
    return std::max({0, bp.tempo_min - implicit_bpm, implicit_bpm - bp.tempo_max});
  };
  int nearest = std::numeric_limits<int>::max();
  for (uint8_t i = 0; i < BLUEPRINT_COUNT; ++i) {
    if (mood_compatible(i)) nearest = std::min(nearest, tempo_distance(i));
  }
  if (auto id =
          draw([&](uint8_t i) { return mood_compatible(i) && tempo_distance(i) == nearest; })) {
    return *id;
  }
  return selectProductionBlueprint(rng, explicit_id);
}

uint8_t resolveProductionBlueprintId(uint32_t seed, uint8_t explicit_id, uint8_t mood,
                                     uint16_t implicit_bpm) {
  // Not zero-guarded: the guard would redraw the blueprint of the one seed that
  // equals the salt.
  std::mt19937 blueprint_rng(seed ^ rng_util::stream_salt::kBlueprint);
  return selectProductionBlueprintForMood(blueprint_rng, explicit_id, mood, implicit_bpm);
}

std::pair<uint16_t, std::optional<std::string>> resolveTempo(uint16_t bpm, bool bpm_explicit,
                                                             bool blueprint_explicit,
                                                             uint16_t implicit_bpm,
                                                             const ProductionBlueprint& blueprint) {
  if (bpm != 0) {
    return clampBlueprintBpm(bpm, blueprint, bpm_explicit);
  }
  if (blueprint_explicit && blueprint.tempo_default > 0) {
    return {blueprint.tempo_default, std::nullopt};
  }
  uint16_t resolved = implicit_bpm > 0 ? implicit_bpm : blueprint.tempo_default;
  if (blueprint.tempo_min > 0 && blueprint.tempo_max > 0) {
    resolved = std::clamp(resolved, blueprint.tempo_min, blueprint.tempo_max);
  }
  return {resolved, std::nullopt};
}

const char* getProductionBlueprintName(uint8_t id) {
  if (id >= BLUEPRINT_COUNT) {
    return "Unknown";
  }
  return BLUEPRINTS[id].name;
}

uint8_t findProductionBlueprintByName(const char* name) {
  if (name == nullptr) {
    return 255;
  }

  // Case-insensitive comparison
  for (uint8_t i = 0; i < BLUEPRINT_COUNT; ++i) {
    const char* blueprint_name = BLUEPRINTS[i].name;
    size_t len = std::strlen(name);

    if (std::strlen(blueprint_name) != len) {
      continue;
    }

    bool match = true;
    for (size_t j = 0; j < len; ++j) {
      if (std::tolower(static_cast<unsigned char>(name[j])) !=
          std::tolower(static_cast<unsigned char>(blueprint_name[j]))) {
        match = false;
        break;
      }
    }

    if (match) {
      return i;
    }
  }

  return 255;  // Not found
}

bool isMoodCompatible(uint8_t blueprint_id, uint8_t mood) {
  if (blueprint_id >= BLUEPRINT_COUNT) {
    return true;  // Unknown blueprint allows all moods
  }
  uint32_t mask = BLUEPRINTS[blueprint_id].mood_mask;
  if (mask == 0) {
    return true;  // 0 = all moods valid
  }
  return (mask & (1u << mood)) != 0;
}

}  // namespace midisketch
