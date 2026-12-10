#include "track/generators/guitar.h"

#include <algorithm>
#include <random>
#include <vector>

#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/harmonic_rhythm.h"
#include "core/i_harmony_context.h"
#include "core/note_creator.h"
#include "core/pitch_utils.h"
#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/rng_util.h"
#include "core/section_iteration_helper.h"
#include "core/song.h"
#include "core/timing_constants.h"
#include "core/velocity.h"
#include "core/velocity_constants.h"
#include "instrument/fretted/guitar_model.h"
#include "track/accompaniment_ceiling.h"

namespace midisketch {

// ============================================================================
// Guitar range constants
// ============================================================================

// Guitar plays in mid register to avoid vocal collision. E2 (40) to E5 (76)
// covers the practical strumming range. The bounds come from the physical
// model rather than repeating the numbers: passes that run after generation
// read the model, so a second copy here would let this track leave a range its
// own generator never writes in.
static constexpr uint8_t kGuitarLow = PhysicalModels::kElectricGuitar.pitch_low;    // E2
static constexpr uint8_t kGuitarHigh = PhysicalModels::kElectricGuitar.pitch_high;  // E5

// Base octave for chord voicings (C3)
static constexpr uint8_t kBaseOctave = 48;

/// @brief The chord to strum at a tick, as the shared timeline states it.
///
/// The progression array is what the song was planned from, not what it ends
/// up playing: secondary dominants, tritone substitutions and the chord
/// extensions are all registered on the timeline before any track generates,
/// and reading the array instead strums the chord that was replaced. Every
/// other pitched track asks the timeline, so a guitar that does not is the one
/// voice stating a different harmony from the rest of the band.
struct StrummedChord {
  int8_t degree;
  uint8_t root;
  Chord chord;
};

StrummedChord chordToStrumAt(const IHarmonyContext& harmony, Tick tick) {
  const int8_t degree = harmony.getChordDegreeAt(tick);
  return {degree, degreeToRoot(degree, Key::C),
          getExtendedChord(degree, harmony.getChordExtensionAt(tick))};
}

// ============================================================================
// Style helpers
// ============================================================================

GuitarStyle guitarStyleFromProgram(uint8_t program) {
  switch (program) {
    case kGmNylonGuitar:
      return GuitarStyle::Fingerpick;
    case kGmOverdrivenGuitar:
      return GuitarStyle::PowerChord;
    case kGmCleanGuitar:
    default:
      return GuitarStyle::Strum;
  }
}

// ============================================================================
// Chord voicing helpers
// ============================================================================

/// Build chord pitches in guitar range from root and chord intervals.
static std::vector<uint8_t> buildGuitarChordPitches(uint8_t root, const Chord& chord,
                                                    GuitarStyle style) {
  std::vector<uint8_t> pitches;

  if (style == GuitarStyle::PowerChord) {
    // Power chord: root + the chord's own 5th (diminished on vii and #IVdim)
    uint8_t r = root;
    while (r < kBaseOctave) r += 12;
    while (r >= kBaseOctave + 12) r -= 12;
    pitches.push_back(r);
    // Keep the fifth within guitar range. If above kGuitarHigh, fold it down an
    // octave below the root so the chord stays in range.
    int fifth = static_cast<int>(r) + chord.intervals[2];
    if (fifth > kGuitarHigh) fifth -= 12;
    if (fifth >= kGuitarLow && fifth <= kGuitarHigh) {
      pitches.push_back(static_cast<uint8_t>(fifth));
    }
    return pitches;
  }

  // Full chord voicing
  uint8_t r = root;
  r = static_cast<uint8_t>(normalizeToOctave(r, kBaseOctave));

  for (uint8_t i = 0; i < chord.note_count; ++i) {
    if (chord.intervals[i] >= 0) {
      uint8_t pitch = r + chord.intervals[i];
      if (pitch >= kGuitarLow && pitch <= kGuitarHigh) {
        pitches.push_back(pitch);
      }
    }
  }

  // If too few notes, add octave doubling of root
  if (pitches.size() < 2 && !pitches.empty()) {
    uint8_t octave_up = pitches[0] + 12;
    if (octave_up <= kGuitarHigh) {
      pitches.push_back(octave_up);
    }
  }

  return pitches;
}

/// @brief The chord material to voice at an onset, refreshed when it changes.
///
/// A bar is one rhythmic unit and does not have to be one harmonic unit: a
/// secondary dominant, a half-bar change or a reharmonised beat lands inside
/// it. Reading the chord once when the bar is entered therefore keeps strumming
/// what the bar opened with for the rest of it, and the guitar becomes the one
/// voice stating a different harmony from the band -- which is the failure
/// StrummedChord exists to prevent, one level up from where it was prevented.
///
/// Every onset asks instead. The answer is rebuilt only when the timeline's
/// chord actually differs, so the common bar costs one comparison per note, and
/// the rhythm grid stays anchored to the bar: nothing here decides *when* a note
/// sounds, only what it spells.
class OnsetVoicing {
 public:
  OnsetVoicing(const IHarmonyContext& harmony, GuitarStyle style)
      : harmony_(harmony), style_(style) {}

  /// @brief Point the voicing at an onset, rebuilding it if the chord changed.
  /// @return true when the chord differs from the previous onset's
  bool moveTo(Tick tick) {
    const int8_t degree = harmony_.getChordDegreeAt(tick);
    const ChordExtension extension = harmony_.getChordExtensionAt(tick);
    if (resolved_ && degree == degree_ && extension == extension_) {
      return false;
    }
    resolved_ = true;
    degree_ = degree;
    extension_ = extension;
    const StrummedChord chord = chordToStrumAt(harmony_, tick);
    root_ = chord.root;
    fifth_interval_ = chord.chord.intervals[2];
    pitches_ = buildGuitarChordPitches(root_, chord.chord, style_);
    return true;
  }

  /// @brief Root of the chord sounding at the last onset asked about.
  uint8_t root() const { return root_; }

  /// @brief Semitones from that root to the chord's fifth (6 on a diminished chord).
  int fifthInterval() const { return fifth_interval_; }

  /// @brief Chord pitches in guitar range, empty when the chord has none there.
  const std::vector<uint8_t>& pitches() const { return pitches_; }

 private:
  const IHarmonyContext& harmony_;
  GuitarStyle style_;
  bool resolved_ = false;
  int8_t degree_ = -1;
  ChordExtension extension_ = ChordExtension::None;
  uint8_t root_ = 0;
  int fifth_interval_ = 7;
  std::vector<uint8_t> pitches_;
};

/// @brief Find a consonant pitch for a sustained chordal hit.
///
/// Guitar strums and power chords are vertical harmony, so a tone that clashes
/// must not be remapped to an arbitrary nearby pitch (that creates intra-chord
/// dissonance). Instead, try the original pitch first, then octave displacements
/// (+12, -12) that preserve the pitch class, keeping the note within the guitar
/// range. Returns the first consonant candidate, or 0 if none is safe (caller
/// should then drop the tone).
///
/// Preserving the pitch class is not on its own enough to keep the chord clean.
/// An octave that clears the other tracks can land a semitone from a voice this
/// same strum has already placed -- a seventh folded down beside the root it
/// belongs to is still a semitone -- and no detector downstream compares two
/// notes of one track at different onsets, which a raked strum always is. The
/// voices placed so far are therefore part of the question, and the chord
/// decides what counts as too close, exactly as it does for the chord track.
///
/// @param harmony Harmony context for consonance checking
/// @param desired Desired pitch (chord tone)
/// @param pos Onset tick
/// @param dur Note duration
/// @param range_high Effective upper bound (vocal-aware ceiling)
/// @param placed Voices of this same hit already resolved
/// @return Consonant pitch in [kGuitarLow, range_high], or 0 if none found
static uint8_t resolveSustainedChordPitch(IHarmonyContext& harmony, uint8_t desired, Tick pos,
                                          Tick dur, uint8_t range_high,
                                          const std::vector<uint8_t>& placed) {
  // Candidate order: original, octave up, octave down. Pitch class is preserved
  // so the candidate remains a valid chord tone. Octave-up is preferred over
  // octave-down so the alternative keeps headroom for downstream octave
  // adjustments (post-processing voice limiting can shift notes down an octave).
  const int candidates[] = {static_cast<int>(desired), static_cast<int>(desired) + 12,
                            static_cast<int>(desired) - 12};
  // Floor for octave-down candidates: leave one octave of headroom above
  // kGuitarLow so a later -12 octave shift cannot push below the physical low.
  const int octave_down_floor = kGuitarLow + 12;
  const ChordTones tones = harmony.getChordTonesAt(pos);
  for (int cand : candidates) {
    if (cand < kGuitarLow || cand > range_high) continue;
    // Octave-down candidate must stay clear of the bottom octave.
    if (cand < static_cast<int>(desired) && cand < octave_down_floor) continue;
    uint8_t p = static_cast<uint8_t>(cand);
    bool clusters = false;
    for (uint8_t other : placed) {
      if (isVoicingCluster(p, other, tones)) {
        clusters = true;
        break;
      }
    }
    if (clusters) continue;
    if (harmony.isConsonantWithOtherTracks(p, pos, dur, TrackRole::Guitar)) {
      return p;
    }
  }
  return 0;  // No consonant octave available
}

/// @brief The order a strum sounds its notes in: the order the pick meets the
///        strings.
///
/// The six-string model answers which string each pitch sits on, and that is
/// the answer this needs -- but only when it can voice the whole chord. When it
/// cannot, the chord still has to be played, so fall back to the order a hand
/// would sound it in anyway: a down-stroke runs from the lowest note up, an
/// up-stroke from the highest note down. Returning nothing instead would delete
/// every voice of the chord, which is the one outcome worse than an awkward
/// fingering.
static std::vector<uint8_t> orderPlayableStrum(const std::vector<uint8_t>& pitches, bool upstroke) {
  std::vector<std::pair<uint8_t, uint8_t>> by_string;
  by_string.reserve(pitches.size());

  GuitarModel guitar;
  FretboardState state(guitar.getStringCount());
  Fingering fingering = guitar.findChordFingering(pitches, state);
  const bool voiced = fingering.isValid() && fingering.assignments.size() == pitches.size();
  for (size_t idx = 0; idx < pitches.size(); ++idx) {
    // Without a fingering, sort on the pitch itself: on a guitar the strings
    // rise with the notes, so it is the same order the model would have given.
    by_string.emplace_back(voiced ? fingering.assignments[idx].position.string : pitches[idx],
                           pitches[idx]);
  }
  std::sort(by_string.begin(), by_string.end(), [upstroke](const auto& lhs, const auto& rhs) {
    return upstroke ? lhs.first > rhs.first : lhs.first < rhs.first;
  });

  std::vector<uint8_t> ordered;
  ordered.reserve(by_string.size());
  for (const auto& [string, pitch] : by_string) {
    (void)string;
    ordered.push_back(pitch);
  }
  return ordered;
}

// ============================================================================
// Velocity calculation
// ============================================================================

static uint8_t calculateGuitarVelocity(uint8_t base, SectionType section, GuitarStyle style,
                                       int beat_pos) {
  float section_mult = getSectionVelocityMultiplier(section);

  // Style-specific base adjustment
  float style_mult = 1.0f;
  switch (style) {
    case GuitarStyle::Fingerpick:
      style_mult = 0.75f;  // Softer for fingerpicking
      break;
    case GuitarStyle::Strum:
      style_mult = 0.85f;
      break;
    case GuitarStyle::PowerChord:
      style_mult = 1.0f;  // Full energy for power chords
      break;
    case GuitarStyle::PedalTone:
      style_mult = 0.70f;  // Subdued pedal tone
      break;
    case GuitarStyle::RhythmChord:
      style_mult = 0.90f;  // Near full energy rhythm chord
      break;
    case GuitarStyle::TremoloPick:
      style_mult = 0.65f;  // Moderate tremolo
      break;
    case GuitarStyle::SweepArpeggio:
      style_mult = 0.70f;  // Sweep energy
      break;
  }

  // Downbeat accent
  float accent = (beat_pos == 0) ? 1.1f : 1.0f;

  int velocity = static_cast<int>(base * section_mult * style_mult * accent);
  return static_cast<uint8_t>(std::clamp(velocity, velocity::kGuitarVelocityFloor, 120));
}

// ============================================================================
// Vocal ceiling helper
// ============================================================================

/// @brief Get effective high pitch for guitar, capped by vocal register.
///
/// Binds the guitar's range and margin to the shared derivation in
/// accompaniment_ceiling.h, which is where the rule itself lives.
///
/// Two bounds meet here and both have to hold. The shared derivation follows the
/// vocal sounding at this onset; @p section_high is the section-wide bound a
/// blueprint asks for with guitar_below_vocal, which also applies while the
/// vocal rests. Every style resolves its pitches through this one function so
/// the bound cannot depend on which pattern happens to be playing. The result
/// never drops below an octave above kGuitarLow, so every chord tone keeps a place.
///
/// @param harmony Harmony context for vocal pitch lookup
/// @param onset_start Start tick of the note onset window
/// @param onset_end End tick of the note onset window
/// @param section_high Section-wide upper bound (kGuitarHigh when unconstrained)
/// @return Effective maximum pitch for guitar at this onset
static uint8_t getEffectiveHighForVocal(const IHarmonyContext& harmony, Tick onset_start,
                                        Tick onset_end, uint8_t section_high) {
  return ceilingKeepingAnOctave(
      std::min(section_high, resolveVocalCeiling(harmony, onset_start, onset_end, kGuitarLow,
                                                 kGuitarHigh, VocalCeilingMargin::kGuitar)),
      kGuitarLow);
}

/// Create a guitar note, refusing a resolution that lands on the vocal's own pitch.
static void addGuitarNote(MidiTrack& track, IHarmonyContext& harmony, NoteOptions opts) {
  opts.register_to_harmony = false;
  auto result = createNote(harmony, opts);
  if (!result || vocalSoundsPitch(harmony, result->note, result->start_tick,
                                  result->start_tick + result->duration)) {
    return;
  }
  track.addNote(*result);
  harmony.registerNote(result->start_tick, result->duration, result->note, opts.role);
}

// ============================================================================
// Pattern generation per style
// ============================================================================

/// Fingerpick pattern: individual chord tones in arpeggiated pattern.
/// Pattern: R-5-3-5-3-5-R-5 across 8th notes (2-note voicings alternate R and the upper tone).
static void generateFingerpickBar(MidiTrack& track, IHarmonyContext& harmony, Tick bar_start,
                                  Tick bar_end, SectionType section, uint8_t base_vel,
                                  uint8_t section_high) {
  // 8 eighth notes per bar
  static constexpr int kNotesPerBar = 8;
  // Fingerpick pattern indices into the ascending voicing, wrapped by its size
  // For a 3-note chord (R,3,5): 0,2,1,2,1,2,0,2
  static constexpr int kPattern3[] = {0, 2, 1, 2, 1, 2, 0, 2};
  // For a 2-note chord: 0,1,0,1,0,1,0,1
  static constexpr int kPattern2[] = {0, 1, 0, 1, 0, 1, 0, 1};

  Tick note_dur = static_cast<Tick>(TICK_EIGHTH * 0.85f);  // Slight legato
  OnsetVoicing voicing(harmony, GuitarStyle::Fingerpick);

  for (int i = 0; i < kNotesPerBar; ++i) {
    Tick pos = bar_start + i * TICK_EIGHTH;
    if (pos + note_dur > bar_end) break;

    voicing.moveTo(pos);
    const std::vector<uint8_t>& pitches = voicing.pitches();
    if (pitches.empty()) continue;

    int idx;
    if (pitches.size() >= 3) {
      idx = kPattern3[i] % static_cast<int>(pitches.size());
    } else {
      idx = kPattern2[i] % static_cast<int>(pitches.size());
    }

    int beat_pos = i / 2;  // Which beat (0-3)
    uint8_t vel = calculateGuitarVelocity(base_vel, section, GuitarStyle::Fingerpick, beat_pos);

    // Per-onset vocal ceiling: guitar should not exceed vocal register
    uint8_t effective_high = getEffectiveHighForVocal(harmony, pos, pos + note_dur, section_high);

    NoteOptions opts;
    opts.start = pos;
    opts.duration = note_dur;
    opts.desired_pitch = pitches[idx];
    opts.velocity = vel;
    opts.role = TrackRole::Guitar;
    opts.preference = PitchPreference::PreferChordTones;
    opts.range_low = kGuitarLow;
    opts.range_high = effective_high;
    opts.source = NoteSource::Guitar;
    opts.chord_boundary = GuitarGenerator::kChordBoundary;

    addGuitarNote(track, harmony, opts);
  }
}

/// Strum pattern: chordal strums on rhythmic grid.
/// Normal: D-x-DU-D-x-DU (D=downstrum, U=upstrum, x=rest)
/// High/Peak energy: straight 8th down-up strumming (J-pop chorus comping)
static void generateStrumBar(MidiTrack& track, IHarmonyContext& harmony, Tick bar_start,
                             Tick bar_end, SectionType section, SectionEnergy energy,
                             uint8_t base_vel, std::mt19937& rng, uint8_t section_high) {
  // Normal strum rhythm: 8th note grid, hits on beats 1, 2.5, 3, 4.5
  // (positions 0, 3, 4, 7 in 8th-note grid)
  static constexpr int kStrumPositionsNormal[] = {0, 3, 4, 7};
  // Dense strum rhythm: straight 8ths for high-energy sections
  static constexpr int kStrumPositionsDense[] = {0, 1, 2, 3, 4, 5, 6, 7};

  bool dense = (energy == SectionEnergy::High || energy == SectionEnergy::Peak);
  const int* strum_positions = dense ? kStrumPositionsDense : kStrumPositionsNormal;
  int strum_count = dense ? 8 : 4;

  OnsetVoicing voicing(harmony, GuitarStyle::Strum);

  for (int s = 0; s < strum_count; ++s) {
    Tick pos = bar_start + strum_positions[s] * TICK_EIGHTH;
    // A stroke needs at least a cut's worth of room to be a stroke.
    if (pos + TICK_SIXTEENTH > bar_end) break;

    bool is_upstroke = (strum_positions[s] % 2 == 1);

    // The space is measured against the pattern's next slot, not the next
    // stroke that survives the skip below. A skipped stroke is a rest in the
    // figure; letting the previous chord grow into it would turn the variation
    // into a different rhythm instead of a thinner one.
    const Tick next_pos =
        (s + 1 < strum_count) ? bar_start + strum_positions[s + 1] * TICK_EIGHTH : bar_end;
    const Tick strum_dur =
        guitar_detail::strumNoteDuration(is_upstroke, dense, std::min(next_pos, bar_end) - pos);

    // Occasional skip for groove variation
    // (20% on weak positions normally; 25% on upstrokes in dense mode)
    if (dense) {
      if (is_upstroke && rng_util::rollRange(rng, 0, 3) == 0) continue;
    } else {
      if (s > 0 && rng_util::rollRange(rng, 0, 5) == 0) continue;
    }

    int beat_pos = strum_positions[s] / 2;
    uint8_t vel = calculateGuitarVelocity(base_vel, section, GuitarStyle::Strum, beat_pos);

    // Upstrokes are lighter for natural strumming feel
    if (dense && is_upstroke) {
      vel = static_cast<uint8_t>(std::max(40, static_cast<int>(vel) - 10));
    }

    // Per-onset vocal ceiling
    uint8_t effective_high = getEffectiveHighForVocal(harmony, pos, pos + strum_dur, section_high);

    // Resolve chord tones, then validate the voicing against the physical
    // six-string model and emit them in string order with a short rake.
    // For chordal strums, pre-check each pitch against other tracks. Rather than
    // letting collision avoidance remap to an arbitrary pitch (which can cause
    // intra-chord dissonance, e.g. B3→C4 next to D4), try the original pitch
    // then octave displacements that preserve the pitch class. Only drop the
    // tone if no octave is consonant, keeping voicings >= 3 voices when possible.
    voicing.moveTo(pos);
    const std::vector<uint8_t>& pitches = voicing.pitches();
    if (pitches.empty()) continue;

    std::vector<uint8_t> placed;
    placed.reserve(pitches.size());
    for (uint8_t pitch : pitches) {
      uint8_t safe =
          resolveSustainedChordPitch(harmony, pitch, pos, strum_dur, effective_high, placed);
      if (safe == 0) continue;  // No consonant octave: drop this tone

      // Avoid duplicate pitches within the same strum (octave fold may collide).
      if (std::find(placed.begin(), placed.end(), safe) != placed.end()) continue;
      placed.push_back(safe);
    }
    placed = orderPlayableStrum(placed, is_upstroke);
    for (size_t string_idx = 0; string_idx < placed.size(); ++string_idx) {
      const uint8_t safe = placed[string_idx];
      const Tick note_start = pos + static_cast<Tick>(string_idx) * kStringRakeTicks;
      NoteOptions opts;
      opts.start = note_start;
      opts.duration = std::max<Tick>(1, pos + strum_dur - note_start);
      opts.desired_pitch = safe;
      opts.velocity = vel;
      opts.role = TrackRole::Guitar;
      opts.preference = PitchPreference::NoCollisionCheck;  // Already verified safe
      opts.range_low = kGuitarLow;
      opts.range_high = effective_high;
      opts.source = NoteSource::Guitar;
      opts.chord_boundary = GuitarGenerator::kChordBoundary;

      addGuitarNote(track, harmony, opts);
    }
  }
}

/// Power chord pattern: root+5th on half-note downstrokes.
static void generatePowerChordBar(MidiTrack& track, IHarmonyContext& harmony, Tick bar_start,
                                  Tick bar_end, SectionType section, uint8_t base_vel,
                                  uint8_t section_high) {
  OnsetVoicing voicing(harmony, GuitarStyle::PowerChord);

  // 2 half-note hits per bar
  for (int beat = 0; beat < 2; ++beat) {
    Tick pos = bar_start + beat * TICK_HALF;
    Tick dur = static_cast<Tick>(TICK_HALF * 0.9f);  // Sustain
    if (pos + dur > bar_end) dur = bar_end - pos;
    if (dur <= 0) break;

    uint8_t vel = calculateGuitarVelocity(base_vel, section, GuitarStyle::PowerChord, beat * 2);

    // Per-onset vocal ceiling
    uint8_t effective_high = getEffectiveHighForVocal(harmony, pos, pos + dur, section_high);

    // Power chord: pre-check each pitch; try octave displacement before dropping
    // (same strategy as strum) to keep root+5th intact when possible.
    voicing.moveTo(pos);
    const std::vector<uint8_t>& pitches = voicing.pitches();
    if (pitches.empty()) continue;

    std::vector<uint8_t> placed;
    placed.reserve(pitches.size());
    for (uint8_t pitch : pitches) {
      uint8_t safe = resolveSustainedChordPitch(harmony, pitch, pos, dur, effective_high, placed);
      if (safe == 0) continue;

      if (std::find(placed.begin(), placed.end(), safe) != placed.end()) continue;
      placed.push_back(safe);
    }
    placed = orderPlayableStrum(placed, false);
    for (size_t string_idx = 0; string_idx < placed.size(); ++string_idx) {
      const uint8_t safe = placed[string_idx];
      const Tick note_start = pos + static_cast<Tick>(string_idx) * kStringRakeTicks;
      NoteOptions opts;
      opts.start = note_start;
      opts.duration = std::max<Tick>(1, pos + dur - note_start);
      opts.desired_pitch = safe;
      opts.velocity = vel;
      opts.role = TrackRole::Guitar;
      opts.preference = PitchPreference::NoCollisionCheck;
      opts.range_low = kGuitarLow;
      opts.range_high = effective_high;
      opts.source = NoteSource::Guitar;
      opts.chord_boundary = GuitarGenerator::kChordBoundary;

      addGuitarNote(track, harmony, opts);
    }
  }
}

/// PedalTone pattern: 16th note root pedal with octave variation.
/// Pattern per bar (4 beats x 4 sixteenths):
///   Lo Lo Lo Hi | Lo Lo Hi Lo | Lo Lo Lo Hi | Lo Hi Lo Lo
/// Lo = root, Hi = root+12. Occasional 5th/octave decoration.
static void generatePedalToneBar(MidiTrack& track, IHarmonyContext& harmony, Tick bar_start,
                                 Tick bar_end, SectionType section, uint8_t base_vel,
                                 std::mt19937& rng, uint8_t section_high) {
  // 16 sixteenth notes per bar
  static constexpr int kNotesPerBar = 16;
  // Octave pattern: 0=Lo, 1=Hi
  //   beat1: L L L H  beat2: L L H L  beat3: L L L H  beat4: L H L L
  static constexpr int kOctavePattern[kNotesPerBar] = {0, 0, 0, 1, 0, 0, 1, 0,
                                                       0, 0, 0, 1, 0, 1, 0, 0};

  Tick note_dur = static_cast<Tick>(TICK_SIXTEENTH * 0.55f);
  OnsetVoicing voicing(harmony, GuitarStyle::PedalTone);

  // Decoration chance: 5-10% on non-accent positions

  for (int pos_idx = 0; pos_idx < kNotesPerBar; ++pos_idx) {
    Tick pos = bar_start + pos_idx * TICK_SIXTEENTH;
    if (pos + note_dur > bar_end) break;

    // A pedal tone is the chord's root held under the bar. When the chord
    // changes inside the bar, the root the pedal states changes with it.
    voicing.moveTo(pos);
    const uint8_t base_root = static_cast<uint8_t>(normalizeToOctave(voicing.root(), kBaseOctave));

    int beat_pos = pos_idx / 4;  // Which beat (0-3)
    uint8_t vel = calculateGuitarVelocity(base_vel, section, GuitarStyle::PedalTone, beat_pos);

    // Accent: beat heads (pos_idx % 4 == 0) are stronger
    if (pos_idx % 4 != 0) {
      vel = static_cast<uint8_t>(std::max(40, static_cast<int>(vel) - 8));
    }

    // Determine pitch: base root or octave up
    uint8_t pitch = base_root;
    if (kOctavePattern[pos_idx] == 1) {
      pitch = base_root + 12;
    }

    // Occasional decoration on non-accent positions: the chord's 5th
    bool is_accent = (pos_idx % 4 == 0);
    if (!is_accent && rng_util::rollRange(rng, 0, 14) == 0) {  // ~7% chance
      pitch = static_cast<uint8_t>(base_root + voicing.fifthInterval());
    }

    // Clamp to guitar range
    if (pitch > kGuitarHigh) pitch -= 12;
    if (pitch < kGuitarLow) pitch += 12;

    // Per-onset vocal ceiling
    uint8_t effective_high = getEffectiveHighForVocal(harmony, pos, pos + note_dur, section_high);

    NoteOptions opts;
    opts.start = pos;
    opts.duration = note_dur;
    opts.desired_pitch = pitch;
    opts.velocity = vel;
    opts.role = TrackRole::Guitar;
    opts.preference = PitchPreference::PreferChordTones;
    opts.range_low = kGuitarLow;
    opts.range_high = effective_high;
    opts.source = NoteSource::Guitar;
    opts.chord_boundary = GuitarGenerator::kChordBoundary;

    addGuitarNote(track, harmony, opts);
  }
}

/// RhythmChord pattern: 16th note root+5th power chord with skip variation.
/// ~25% skip on weak 16th positions (positions where beat_pos % 4 != 0).
static void generateRhythmChordBar(MidiTrack& track, IHarmonyContext& harmony, Tick bar_start,
                                   Tick bar_end, SectionType section, uint8_t base_vel,
                                   std::mt19937& rng, uint8_t section_high) {
  static constexpr int kNotesPerBar = 16;
  Tick note_dur = static_cast<Tick>(TICK_SIXTEENTH * 0.70f);
  OnsetVoicing voicing(harmony, GuitarStyle::RhythmChord);

  for (int pos_idx = 0; pos_idx < kNotesPerBar; ++pos_idx) {
    Tick pos = bar_start + pos_idx * TICK_SIXTEENTH;
    if (pos + note_dur > bar_end) break;

    // ~25% skip on weak 16th positions
    bool is_beat_head = (pos_idx % 4 == 0);
    if (!is_beat_head && rng_util::rollRange(rng, 0, 3) == 0) continue;

    // Root and fifth of the chord sounding here, not of the one the bar opened
    // with: a comping figure that keeps the old root under a new chord states a
    // harmony no other track is playing.
    voicing.moveTo(pos);
    const uint8_t base_root = static_cast<uint8_t>(normalizeToOctave(voicing.root(), kBaseOctave));
    const uint8_t fifth = static_cast<uint8_t>(base_root + voicing.fifthInterval());

    int beat_pos = pos_idx / 4;
    uint8_t vel = calculateGuitarVelocity(base_vel, section, GuitarStyle::RhythmChord, beat_pos);

    // Per-onset vocal ceiling
    uint8_t effective_high = getEffectiveHighForVocal(harmony, pos, pos + note_dur, section_high);

    // Root + 5th (2 simultaneous notes), pre-check consonance
    for (uint8_t pitch : {base_root, fifth}) {
      if (pitch > kGuitarHigh || pitch < kGuitarLow) continue;
      if (!harmony.isConsonantWithOtherTracks(pitch, pos, note_dur, TrackRole::Guitar)) {
        continue;
      }

      NoteOptions opts;
      opts.start = pos;
      opts.duration = note_dur;
      opts.desired_pitch = pitch;
      opts.velocity = vel;
      opts.role = TrackRole::Guitar;
      opts.preference = PitchPreference::NoCollisionCheck;  // Already verified safe
      opts.range_low = kGuitarLow;
      opts.range_high = effective_high;
      opts.source = NoteSource::Guitar;
      opts.chord_boundary = GuitarGenerator::kChordBoundary;

      addGuitarNote(track, harmony, opts);
    }
  }
}

/// TremoloPick pattern: 32nd note tremolo picking with diatonic scale runs.
/// 32 notes per bar (60 tick intervals), ascending 4 + descending 4 wave pattern.
/// Gate: 55% (33 ticks). Beat-head accent (every 8 notes).
static void generateTremoloPickBar(MidiTrack& track, IHarmonyContext& harmony, Tick bar_start,
                                   Tick bar_end, SectionType section, uint8_t base_vel,
                                   std::mt19937& /*rng*/, uint8_t section_high) {
  static constexpr int kNotesPerBar = 32;
  Tick note_dur = static_cast<Tick>(TICK_32ND * 0.55f);  // 33 ticks
  OnsetVoicing voicing(harmony, GuitarStyle::TremoloPick);

  // C major scale tones for diatonic stepping
  static constexpr int kScaleUp[] = {0, 2, 4, 5, 7, 9, 11, 12};
  static constexpr int kScaleDown[] = {12, 11, 9, 7, 5, 4, 2, 0};

  for (int pos_idx = 0; pos_idx < kNotesPerBar; ++pos_idx) {
    Tick pos = bar_start + pos_idx * TICK_32ND;
    if (pos + note_dur > bar_end) break;

    // The run is measured from the root of the chord sounding at this note.
    voicing.moveTo(pos);
    const uint8_t base_root = static_cast<uint8_t>(normalizeToOctave(voicing.root(), kBaseOctave));

    // Wave pattern: groups of 8 notes, alternating ascending/descending
    int group = pos_idx / 8;
    int within = pos_idx % 8;
    bool ascending = (group % 2 == 0);
    int interval = ascending ? kScaleUp[within] : kScaleDown[within];

    // Per-onset vocal ceiling
    uint8_t effective_high = getEffectiveHighForVocal(harmony, pos, pos + note_dur, section_high);

    // The run is diatonic to the song's C-major internal pitch space, not to
    // a major scale transposed from the current chord root. In particular, a
    // vi chord must not turn the C-major F/G into F#/G#. A tone the sounding
    // chord itself alters (G# in E7) takes the place of the key tone it
    // displaces, or the run states the key's chord against it.
    const auto alterations =
        getChromaticAlterations(harmony.getChordDegreeAt(pos), harmony.getChordExtensionAt(pos));
    auto onRunScale = [&](int candidate) {
      const int pc = candidate % 12;
      for (const auto& a : alterations) {
        if (pc == a.altered_pc) return true;
        if (pc == a.diatonic_pc) return false;
      }
      return snapToNearestScaleTone(candidate, 0) == candidate;
    };
    auto toRunScale = [&](int candidate) {
      const int pc = candidate % 12;
      for (const auto& a : alterations) {
        if (pc == a.diatonic_pc) {
          int step = (a.altered_pc - a.diatonic_pc + 12) % 12;
          return candidate + (step > 6 ? step - 12 : step);
        }
      }
      return candidate;
    };
    const int scale_pitch =
        toRunScale(snapToNearestScaleTone(static_cast<int>(base_root) + interval, 0));
    // Apply the vocal ceiling before snapping. Clamping after scale selection
    // can turn a C-major tone into a chromatic range-edge pitch (for example,
    // G4 into F#4 at a ceiling of 66).
    const int ceiling_limited = std::min(scale_pitch, static_cast<int>(effective_high));
    uint8_t pitch = static_cast<uint8_t>(
        std::clamp(toRunScale(snapToNearestScaleTone(ceiling_limited, 0)),
                   static_cast<int>(kGuitarLow), static_cast<int>(kGuitarHigh)));

    // Velocity: beat-head accent (every 8 notes), others -10
    int beat_pos = pos_idx / 8;
    uint8_t vel = calculateGuitarVelocity(base_vel, section, GuitarStyle::TremoloPick, beat_pos);
    if (pos_idx % 8 != 0) {
      vel = static_cast<uint8_t>(std::max(40, static_cast<int>(vel) - 10));
    }

    // Keep the run on its scale even when the desired tone clashes. Resolve only
    // to another safe tone of it; the generic resolver may pick a chromatic
    // neighbor to satisfy collision constraints.
    std::optional<uint8_t> safe_pitch;
    for (int delta = 0; delta <= 12 && !safe_pitch; ++delta) {
      for (int signed_delta : {delta == 0 ? 0 : -delta, delta}) {
        int candidate = static_cast<int>(pitch) + signed_delta;
        if (candidate < static_cast<int>(kGuitarLow) ||
            candidate > static_cast<int>(effective_high) || !onRunScale(candidate)) {
          continue;
        }
        if (harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(candidate), pos, note_dur,
                                               TrackRole::Guitar)) {
          safe_pitch = static_cast<uint8_t>(candidate);
          break;
        }
      }
    }
    if (!safe_pitch) continue;

    NoteOptions opts;
    opts.start = pos;
    opts.duration = note_dur;
    opts.desired_pitch = *safe_pitch;
    opts.velocity = vel;
    opts.role = TrackRole::Guitar;
    // The candidate was pre-checked above, so preserve its pitch.
    opts.preference = PitchPreference::NoCollisionCheck;
    opts.range_low = kGuitarLow;
    opts.range_high = effective_high;
    opts.source = NoteSource::Guitar;
    opts.chord_boundary = GuitarGenerator::kChordBoundary;

    addGuitarNote(track, harmony, opts);
  }
}

/// SweepArpeggio pattern: 32nd note sweep arpeggios across chord tones.
/// Up-sweep (8 notes) then down-sweep (8 notes), repeated for 4 beats.
/// Gate: 70% (42 ticks). Accent on sweep starts.
static void generateSweepArpeggioBar(MidiTrack& track, IHarmonyContext& harmony, Tick bar_start,
                                     Tick bar_end, SectionType section, uint8_t base_vel,
                                     uint8_t section_high) {
  static constexpr int kNotesPerBar = 32;
  Tick note_dur = static_cast<Tick>(TICK_32ND * 0.70f);  // 42 ticks

  OnsetVoicing voicing(harmony, GuitarStyle::SweepArpeggio);
  std::vector<uint8_t> sweep_pitches;
  // Expand chord tones across 2 octaves for sweep material. Rebuilt only when
  // the chord under the sweep changes, which for most bars is once.
  auto rebuildSweepPitches = [&]() {
    sweep_pitches.clear();
    for (int oct = -1; oct <= 1; ++oct) {
      for (uint8_t pitch : voicing.pitches()) {
        int expanded = static_cast<int>(pitch) + oct * 12;
        if (expanded >= kGuitarLow && expanded <= kGuitarHigh) {
          sweep_pitches.push_back(static_cast<uint8_t>(expanded));
        }
      }
    }
    std::sort(sweep_pitches.begin(), sweep_pitches.end());
    // Remove duplicates
    sweep_pitches.erase(std::unique(sweep_pitches.begin(), sweep_pitches.end()),
                        sweep_pitches.end());
  };

  for (int pos_idx = 0; pos_idx < kNotesPerBar; ++pos_idx) {
    Tick pos = bar_start + pos_idx * TICK_32ND;
    if (pos + note_dur > bar_end) break;

    if (voicing.moveTo(pos)) rebuildSweepPitches();
    if (sweep_pitches.empty()) continue;

    // Beat-level direction: even beats = up, odd beats = down
    int beat = pos_idx / 8;
    int within = pos_idx % 8;
    bool ascending = (beat % 2 == 0);

    // Map position within 8-note group to sweep pitch
    size_t sweep_size = sweep_pitches.size();
    size_t idx;
    if (sweep_size <= 1) {
      idx = 0;
    } else {
      // Scale within to sweep_pitches range
      float frac = static_cast<float>(within) / 7.0f;
      if (!ascending) frac = 1.0f - frac;
      idx = static_cast<size_t>(frac * (sweep_size - 1));
      idx = std::min(idx, sweep_size - 1);
    }

    uint8_t pitch = sweep_pitches[idx];

    // Per-onset vocal ceiling. The sweep material spans two octaves above and
    // below the chord tones, so a sweep that starts under the vocal still
    // reaches over it near the top of its arc. Fold the note down an octave
    // rather than dropping it -- a hole in a 32nd-note sweep is audible where
    // an octave displacement is not -- and skip only when the folded note
    // would leave the instrument.
    uint8_t effective_high = getEffectiveHighForVocal(harmony, pos, pos + note_dur, section_high);
    if (pitch > effective_high) {
      if (pitch < kGuitarLow + 12) continue;
      pitch -= 12;
      if (pitch > effective_high) continue;
    }

    // Velocity: accent on sweep start (first note of each 8-note group)
    int beat_pos = beat;
    uint8_t vel = calculateGuitarVelocity(base_vel, section, GuitarStyle::SweepArpeggio, beat_pos);
    if (within == 0) {
      vel = static_cast<uint8_t>(std::min(120, static_cast<int>(vel) + 8));
    }

    // Pre-check consonance (same as strum - skip unsafe rather than remap)
    if (!harmony.isConsonantWithOtherTracks(pitch, pos, note_dur, TrackRole::Guitar)) {
      continue;
    }

    NoteOptions opts;
    opts.start = pos;
    opts.duration = note_dur;
    opts.desired_pitch = pitch;
    opts.velocity = vel;
    opts.role = TrackRole::Guitar;
    opts.preference = PitchPreference::NoCollisionCheck;  // Already verified safe
    opts.range_low = kGuitarLow;
    opts.range_high = effective_high;
    opts.source = NoteSource::Guitar;
    opts.chord_boundary = GuitarGenerator::kChordBoundary;

    addGuitarNote(track, harmony, opts);
  }
}

// ============================================================================
// GuitarGenerator implementation
// ============================================================================

void GuitarGenerator::doGenerateFullTrack(MidiTrack& track, const FullTrackContext& ctx) {
  const auto& params = *ctx.params;
  const auto& sections = ctx.song->arrangement().sections();
  if (sections.empty()) return;

  // Check mood sentinel
  const auto& progs = getMoodPrograms(params.mood);
  if (progs.guitar == 0xFF) return;

  GuitarStyle base_style = guitarStyleFromProgram(progs.guitar);

  const auto& progression = getChordProgression(params);
  auto& rng = *ctx.rng;

  uint8_t base_vel = 80;

  // guitar_below_vocal: section-wide pitch ceiling from blueprint constraints
  bool guitar_below_vocal =
      (params.blueprint_ref != nullptr && params.blueprint_ref->constraints.guitar_below_vocal);
  uint8_t section_guitar_high = kGuitarHigh;  // Updated per section

  // Helper to generate one half-bar with the appropriate style. Each style
  // reads the chord at the onset it is about to write, so nothing harmonic is
  // decided here: this range says only *when* the style may play.
  auto generateHalf = [&](Tick start, Tick end, SectionType sec_type, SectionEnergy energy,
                          GuitarStyle cur_style) {
    switch (cur_style) {
      case GuitarStyle::Fingerpick:
        generateFingerpickBar(track, *ctx.harmony, start, end, sec_type, base_vel,
                              section_guitar_high);
        break;
      case GuitarStyle::Strum:
        generateStrumBar(track, *ctx.harmony, start, end, sec_type, energy, base_vel, rng,
                         section_guitar_high);
        break;
      case GuitarStyle::PowerChord:
        generatePowerChordBar(track, *ctx.harmony, start, end, sec_type, base_vel,
                              section_guitar_high);
        break;
      case GuitarStyle::PedalTone:
        generatePedalToneBar(track, *ctx.harmony, start, end, sec_type, base_vel, rng,
                             section_guitar_high);
        break;
      case GuitarStyle::RhythmChord:
        generateRhythmChordBar(track, *ctx.harmony, start, end, sec_type, base_vel, rng,
                               section_guitar_high);
        break;
      case GuitarStyle::TremoloPick:
        generateTremoloPickBar(track, *ctx.harmony, start, end, sec_type, base_vel, rng,
                               section_guitar_high);
        break;
      case GuitarStyle::SweepArpeggio:
        generateSweepArpeggioBar(track, *ctx.harmony, start, end, sec_type, base_vel,
                                 section_guitar_high);
        break;
    }
  };

  const std::vector<uint32_t> section_seeds = rng_util::drawSectionSeeds(rng, sections.size());

  forEachSectionBar(
      sections, params.mood, TrackMask::Guitar,
      [&](const Section& sec, size_t sec_idx, SectionType, const HarmonicRhythmInfo&) {
        rng.seed(section_seeds[sec_idx]);
        // Compute section-wide guitar ceiling for guitar_below_vocal
        if (guitar_below_vocal) {
          uint8_t vocal_low = ctx.harmony->getLowestPitchForTrackInRange(
              sec.start_tick, sec.endTick(), TrackRole::Vocal);
          if (vocal_low > 0 && vocal_low > kGuitarLow + 2) {
            section_guitar_high = std::min(kGuitarHigh, static_cast<uint8_t>(vocal_low - 2));
          } else {
            section_guitar_high = kGuitarHigh;  // No vocal or too low
          }
        } else {
          section_guitar_high = kGuitarHigh;
        }
      },
      [&](const BarContext& bc) {
        if (isEndingBar(bc.section, bc.bar_index)) return;
        // Resolve style: section hint overrides base style
        GuitarStyle style = (bc.section.guitar_style_hint > 0)
                                ? static_cast<GuitarStyle>(bc.section.guitar_style_hint - 1)
                                : base_style;

        Tick half_bar = bc.bar_start + TICKS_PER_BAR / 2;

        // Phrase tail rest: reduce density in tail bars, silence last bar's second half
        if (bc.section.phrase_tail_rest && isPhraseTail(bc.bar_index, bc.section.bars)) {
          if (isLastBar(bc.bar_index, bc.section.bars)) {
            // Last bar: stop where this track's tail silence begins. The offset
            // is the track's own constant so a later pass writing into this bar
            // can ask for it rather than restate it.
            Tick silence_start =
                bc.bar_start + phraseTailSilenceOffset(bc.section.phrase_tail_rest, bc.bar_index,
                                                       bc.section.bars,
                                                       GuitarGenerator::kPhraseTailSilence);
            generateHalf(bc.bar_start, silence_start, bc.section.type, bc.section.energy, style);
            return;
          }
          // Penultimate bar: both halves use the same style; the bar is split so each half
          // voices its own onsets
          generateHalf(bc.bar_start, half_bar, bc.section.type, bc.section.energy, style);
          generateHalf(half_bar, bc.bar_end, bc.section.type, bc.section.energy, style);
          return;
        }

        bool should_split = shouldSplitPhraseEnd(bc.bar_index, bc.section.bars, progression.length,
                                                 bc.harmonic, bc.section.type, params.mood);
        bool split = should_split || bc.harmonic.subdivision == 2;

        // Generate first half (or full bar)
        generateHalf(bc.bar_start, split ? half_bar : bc.bar_end, bc.section.type,
                     bc.section.energy, style);

        // Generate the second half separately when the phrasing calls for it.
        // The chord is no longer a reason to split: each onset reads it.
        if (split) {
          generateHalf(half_bar, bc.bar_end, bc.section.type, bc.section.energy, style);
        }
      });
}

namespace guitar_detail {

Tick strumNoteDuration(bool upstroke, bool continuous_figure, Tick gap) {
  if (upstroke && continuous_figure) {
    return std::min<Tick>(gap, TICK_SIXTEENTH);
  }
  constexpr Tick kRingFloor = TICK_EIGHTH * 3 / 4;
  return std::min<Tick>(gap, std::max<Tick>(gap / 2, kRingFloor));
}

}  // namespace guitar_detail

}  // namespace midisketch
