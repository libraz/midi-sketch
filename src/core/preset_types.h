/**
 * @file preset_types.h
 * @brief Mood, GeneratorParams, and SongConfig types.
 */

#ifndef MIDISKETCH_CORE_PRESET_TYPES_H
#define MIDISKETCH_CORE_PRESET_TYPES_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/basic_types.h"
#include "core/json_helpers.h"
#include "core/melody_types.h"
#include "core/motif_types.h"
#include "core/section_types.h"

namespace midisketch {

/// @brief Mood/groove preset (24 patterns available).
enum class Mood : uint8_t {
  StraightPop = 0,
  BrightUpbeat,
  EnergeticDance,
  LightRock,
  MidPop,
  EmotionalPop,
  Sentimental,
  Chill,
  Ballad,
  DarkPop,
  Dramatic,
  Nostalgic,
  ModernPop,
  ElectroPop,
  IdolPop,
  Anthem,
  /// Synth-oriented moods
  AnimeHighEnergy,  ///< Anime-style pop (148 BPM, high density)
  Synthwave,        ///< Retro synth (118 BPM, medium density)
  FutureBass,       ///< Future bass (145 BPM, high density)
  CityPop,          ///< City pop (110 BPM, medium density)
  /// Genre expansion moods. Their tempos sit below every blueprint they may draw,
  /// so with bpm = 0 and a drawn blueprint they play at the nearest range edge
  /// (Traditional, 96 BPM); an explicit bpm or blueprint keeps its own tempo.
  RnBNeoSoul,  ///< R&B/Neo-Soul (85-100 BPM, extended chords)
  LatinPop,    ///< Latin Pop (95 BPM, dembow rhythm, tresillo bass)
  Trap,        ///< Trap (70 BPM half-time, 808 sub-bass, hi-hat rolls)
  Lofi         ///< Lo-fi (80 BPM)
};

/// @brief Composition style determines overall musical approach.
enum class CompositionStyle : uint8_t {
  MelodyLead = 0,   ///< Traditional: melody is foreground
  BackgroundMotif,  ///< chord-pulse style: motif is foreground
  SynthDriven       ///< Synth/arpeggio as foreground; no vocal unless generateVocal asks
};

// Note: MotifLength, MotifRhythmDensity, MotifMotion, MotifRepeatScope
// are defined in motif_types.h (included above)

/// @brief Arpeggio pattern direction.
enum class ArpeggioPattern : uint8_t {
  Up,           ///< Ascending notes
  Down,         ///< Descending notes
  UpDown,       ///< Ascending then descending
  Random,       ///< Random order
  Pinwheel,     ///< 1-5-3-5 center alternating expansion
  PedalRoot,    ///< 1-3-1-5-1-7 root repetition
  Alberti,      ///< 1-5-3-5 classical broken chord
  BrokenChord,  ///< 1-3-5-8-5-3 ascending then descending
  Auto = 255    ///< Use the mood/blueprint style default
};

/// @brief Arpeggio note speed.
enum class ArpeggioSpeed : uint8_t {
  Eighth,     ///< 8th notes
  Sixteenth,  ///< 16th notes (default, AnimeHighEnergy-style)
  Triplet,    ///< Triplet feel
  Auto = 255  ///< Use the mood/blueprint style default
};

/// @brief Arpeggio track configuration.
struct ArpeggioParams {
  ArpeggioPattern pattern = ArpeggioPattern::Auto;
  ArpeggioSpeed speed = ArpeggioSpeed::Auto;
  uint8_t octave_range = 2;    ///< 1-3 octaves
  float gate = -1.0f;          ///< Gate length (0.0-1.0), -1 = style default
  bool sync_chord = true;      ///< Sync with chord changes
  uint8_t base_velocity = 90;  ///< Accepted, has no effect (fixed track velocity)

  void writeTo(json::Writer& w) const {
    w.write("pattern", static_cast<int>(pattern))
        .write("speed", static_cast<int>(speed))
        .write("octave_range", static_cast<int>(octave_range))
        .write("gate", gate)
        .write("sync_chord", sync_chord)
        .write("base_velocity", static_cast<int>(base_velocity));
  }

  void readFrom(const json::Parser& p) {
    json::ReadVisitor v{p};
    v("pattern", pattern);
    v("speed", speed);
    v("octave_range", octave_range);
    v("gate", gate);
    v("sync_chord", sync_chord);
    v("base_velocity", base_velocity);
  }
};

/// @brief Genre-specific arpeggio style configuration.
///
/// Different moods/genres benefit from different arpeggio characteristics:
/// - CityPop: Triplet feel, mid register
/// - IdolPop: Fast 16ths, low register for space
/// - Ballad: Slow 8ths, warm electric piano sound
/// - Rock: Driving 8ths, power chord style
struct ArpeggioStyle {
  ArpeggioSpeed speed = ArpeggioSpeed::Sixteenth;  ///< Note duration
  int8_t octave_offset = 0;  ///< Octave offset from vocal center (-24, -12, 0, +12)
  uint8_t gm_program = 81;   ///< GM Program number (default: Saw Lead)
  float gate = 0.8f;         ///< Gate length (0.0-1.0)
  ArpeggioPattern pattern = ArpeggioPattern::Up;  ///< Mood-specific default pattern
};

// Note: MotifParams, MotifChordParams, MotifDrumParams are defined in motif_types.h

/// @brief Shared defaults for song and accompaniment configuration.
inline constexpr float kDefaultChordExtensionSusProbability = 0.2f;
inline constexpr float kDefaultChordExtensionSeventhProbability = 0.15f;
inline constexpr float kDefaultChordExtensionNinthProbability = 0.25f;
inline constexpr float kDefaultChordExtensionTritoneSubProbability = 0.5f;
inline constexpr float kDefaultHumanizeTiming = 0.4f;
inline constexpr float kDefaultHumanizeVelocity = 0.3f;

/// @brief Chord extension configuration.
struct ChordExtensionParams {
  bool enable_sus = false;   ///< Enable sus2/sus4 substitutions
  bool enable_7th = false;   ///< Enable 7th chord extensions
  bool enable_9th = false;   ///< Enable 9th chord extensions
  bool tritone_sub = false;  ///< Enable tritone substitution (V7 -> bII7)
  float sus_probability = kDefaultChordExtensionSusProbability;
  float seventh_probability = kDefaultChordExtensionSeventhProbability;
  float ninth_probability = kDefaultChordExtensionNinthProbability;
  float tritone_sub_probability = kDefaultChordExtensionTritoneSubProbability;

  void writeTo(json::Writer& w) const {
    w.write("enable_sus", enable_sus)
        .write("enable_7th", enable_7th)
        .write("enable_9th", enable_9th)
        .write("tritone_sub", tritone_sub)
        .write("sus_probability", sus_probability)
        .write("seventh_probability", seventh_probability)
        .write("ninth_probability", ninth_probability)
        .write("tritone_sub_probability", tritone_sub_probability);
  }

  void readFrom(const json::Parser& p) {
    enable_sus = p.getBool("enable_sus", false);
    enable_7th = p.getBool("enable_7th", false);
    enable_9th = p.getBool("enable_9th", false);
    tritone_sub = p.getBool("tritone_sub", false);
    sus_probability = p.getFloat("sus_probability", kDefaultChordExtensionSusProbability);
    seventh_probability =
        p.getFloat("seventh_probability", kDefaultChordExtensionSeventhProbability);
    ninth_probability = p.getFloat("ninth_probability", kDefaultChordExtensionNinthProbability);
    tritone_sub_probability =
        p.getFloat("tritone_sub_probability", kDefaultChordExtensionTritoneSubProbability);
  }
};

// Note: MotifVocalParams, MotifData are defined in motif_types.h

/// ============================================================================
/// 5-Layer Architecture Types
/// ============================================================================

/// @brief Style preset combining all constraints.
struct StylePreset {
  uint8_t id;
  const char* name;          ///< Internal name (e.g., "minimal_groove_pop")
  const char* display_name;  ///< Display name (e.g., "Minimal Groove Pop")
  const char* description;   ///< Description for UI

  /// Default values
  StructurePattern default_form;
  uint16_t tempo_min;
  uint16_t tempo_max;
  uint16_t tempo_default;

  /// Vocal attitude settings
  VocalAttitude default_vocal_attitude;
  uint8_t allowed_vocal_attitudes;  ///< Bit flags (ATTITUDE_CLEAN | ...)

  /// Recommended chord progressions (ID array, -1 terminated)
  int8_t recommended_progressions[8];

  /// Constraint parameters
  StyleMelodyParams melody;
};

/// @brief Song configuration replacing GeneratorParams (new API).
struct SongConfig {
  /// Style selection
  uint8_t style_preset_id = 0;
  /// Production blueprint ID. 255 (the default everywhere) = drawn to hold the
  /// style tempo; 0-9 names a blueprint, which plays at its own tempo.
  uint8_t blueprint_id = 255;
  uint8_t mood = 0;            ///< Mood preset ID (0-23)
  bool mood_explicit = false;  ///< True if mood was explicitly set by user

  /// Layer 1: Song base
  Key key = Key::C;
  /// 0 = implicit: a named blueprint's tempo, else the explicit mood's, else the
  /// style preset's (resolveTempo)
  uint16_t bpm = 0;
  uint32_t seed = 0;  ///< 0 = random

  /// Layer 2: Chord progression
  uint8_t chord_progression_id = 255;  ///< 255 = auto-select from style recommendations

  /// Layer 3: Structure
  StructurePattern form = StructurePattern::StandardPop;
  bool form_explicit = false;  ///< True if form was explicitly set by user
  /// Target opening instrumental length in bars for implicit timed RhythmLock (0=default).
  uint8_t intro_bars = 0;
  /// Add a short chorus return in the refrain slot of a long implicit RhythmLock flow.
  bool short_refrain_return = false;
  uint16_t target_duration_seconds = 0;  ///< 0 = use form pattern, >0 = auto-generate structure

  /// Layer 5: Expression
  VocalAttitude vocal_attitude = VocalAttitude::Clean;
  VocalStylePreset vocal_style = VocalStylePreset::Auto;  ///< Vocal style override

  /// Drive feel (0-100): affects timing, velocity, syncopation
  /// 0=laid-back (relaxed), 50=neutral (default), 100=aggressive (driving)
  uint8_t drive_feel = 50;
  bool drive_feel_explicit = false;  ///< True if drive_feel was explicitly set by user

  /// Options
  bool drums_enabled = true;
  bool drums_enabled_explicit = false;  ///< True if user explicitly set drums_enabled
  bool arpeggio_enabled = false;
  bool guitar_enabled = true;  ///< Enable guitar track
  bool skip_vocal = false;     ///< Skip vocal generation (for BGM-first workflow)
  /// Vocal range bounds: internal C-major pitch (sounding = pitch + key)
  uint8_t vocal_low = 60;   ///< C4
  uint8_t vocal_high = 79;  ///< G5

  /// Arpeggio settings
  ArpeggioParams arpeggio;  ///< Pattern, speed, octave range, gate

  /// Chord extensions
  ChordExtensionParams chord_extension;
  bool chord_ext_prob_explicit =
      false;  ///< True if user explicitly set chord extension probabilities

  /// Composition style
  CompositionStyle composition_style = CompositionStyle::MelodyLead;
  bool composition_style_explicit = false;  ///< True if composition_style was explicitly set

  /// Motif chord parameters (for BackgroundMotif style)
  MotifChordParams motif_chord;
  MotifRepeatScope motif_repeat_scope = MotifRepeatScope::FullSong;

  /// Arrangement growth method
  ArrangementGrowth arrangement_growth = ArrangementGrowth::LayerAdd;

  /// Humanization
  bool humanize = false;                               ///< Accepted, has no effect
  float humanize_timing = kDefaultHumanizeTiming;      ///< Accepted (0.0-1.0), has no effect
  float humanize_velocity = kDefaultHumanizeVelocity;  ///< Accepted (0.0-1.0), has no effect

  /// Modulation options (extended)
  ModulationTiming modulation_timing = ModulationTiming::None;
  int8_t modulation_semitones = 2;  ///< +1 to +4 semitones

  /// SE/Call options
  bool se_enabled = true;
  CallSetting call_setting = CallSetting::Auto;  ///< Auto = style-based default
  bool call_notes_enabled = true;                ///< Output calls as notes

  /// Chant/MIX settings (independent)
  IntroChant intro_chant = IntroChant::None;         ///< Chant after Intro
  MixPattern mix_pattern = MixPattern::None;         ///< MIX before last Chorus
  CallDensity call_density = CallDensity::Standard;  ///< Call density in Chorus

  /// === Melody template ===
  MelodyTemplateId melody_template = MelodyTemplateId::Auto;  ///< Auto = use style default

  /// === Melodic complexity and hook control ===
  MelodicComplexity melodic_complexity = MelodicComplexity::Standard;
  HookIntensity hook_intensity = HookIntensity::Normal;
  bool hook_intensity_explicit = false;  ///< True if hook_intensity was explicitly set by user
  VocalGrooveFeel vocal_groove = VocalGrooveFeel::Straight;
  bool vocal_groove_explicit = false;  ///< True if vocal_groove was explicitly set by user

  /// Syncopation control
  bool enable_syncopation = false;           ///< Enable syncopation effects in melody rhythm
  bool enable_syncopation_explicit = false;  ///< True if enable_syncopation was set by user

  /// Energy curve for overall song dynamics
  EnergyCurve energy_curve = EnergyCurve::GradualBuild;

  /// Melody parameter overrides (0/0xFF = use preset default)
  uint8_t melody_max_leap = 0;                     ///< 0=blueprint budget, 1-12=caps it
  uint8_t melody_syncopation_prob = 0xFF;          ///< 0xFF=preset default, 0-100=override
  uint8_t melody_phrase_length = 0;                ///< 0=preset default, 1-8 bars
  uint8_t melody_long_note_ratio = 0xFF;           ///< 0xFF=preset default, 0-100=override
  int8_t melody_chorus_register_shift = INT8_MIN;  ///< INT8_MIN=preset default, -12 to +12
  uint8_t melody_hook_repetition = 0;              ///< 0=preset, 1=off, 2=on
  uint8_t melody_use_leading_tone = 0;             ///< 0/2=table pickups, 1=none

  /// Motif parameter overrides (0=auto/preset, 0xFF=preset for enum fields)
  uint8_t motif_length = 0;             ///< 0=auto, 1/2/4 bars
  uint8_t motif_note_count = 0;         ///< 0=auto, 3-8
  uint8_t motif_motion = 0xFF;          ///< 0xFF=preset, 0-5=override (0=Stepwise..5=Ostinato)
  uint8_t motif_register_high = 0;      ///< 0=auto, 1=low, 2=high
  uint8_t motif_rhythm_density = 0xFF;  ///< 0xFF=preset, 0-2=override (0=Sparse..2=Driving)

  /// === Behavioral Loop (addictive generation) ===
  bool addictive_mode = false;  ///< Enable Behavioral Loop mode (fixed riff, maximum hook)

  /// Mora rhythm mode: 0=Standard, 1=MoraTimed, 2=Auto
  uint8_t mora_rhythm_mode = 2;

  /// Syllabic subdivision rate: 0=style default, 1-100=override %
  uint8_t syllabic_sub_rate = 0;

  /// Visitor-based JSON serialization for config interchange (WASM/CLI/metadata)
  /// Field list is defined once in visitFields; writeTo/readFrom delegate to visitors.
  template <typename Self, typename V>
  static constexpr void visitFields(Self&& self, V&& v) {
    v("style_preset_id", self.style_preset_id);
    v("blueprint_id", self.blueprint_id);
    v("mood", self.mood);
    v("mood_explicit", self.mood_explicit);
    v("key", self.key);
    v("bpm", self.bpm);
    v("seed", self.seed);
    v("chord_progression_id", self.chord_progression_id);
    v("form", self.form);
    v("form_explicit", self.form_explicit);
    v("intro_bars", self.intro_bars);
    v("short_refrain_return", self.short_refrain_return);
    v("target_duration_seconds", self.target_duration_seconds);
    v("vocal_attitude", self.vocal_attitude);
    v("vocal_style", self.vocal_style);
    v("drive_feel", self.drive_feel);
    v("drive_feel_explicit", self.drive_feel_explicit);
    v("drums_enabled", self.drums_enabled);
    v("drums_enabled_explicit", self.drums_enabled_explicit);
    v("arpeggio_enabled", self.arpeggio_enabled);
    v("guitar_enabled", self.guitar_enabled);
    v("skip_vocal", self.skip_vocal);
    v("vocal_low", self.vocal_low);
    v("vocal_high", self.vocal_high);
    v("composition_style", self.composition_style);
    v("composition_style_explicit", self.composition_style_explicit);
    v("motif_repeat_scope", self.motif_repeat_scope);
    v("arrangement_growth", self.arrangement_growth);
    v("humanize", self.humanize);
    v("humanize_timing", self.humanize_timing);
    v("humanize_velocity", self.humanize_velocity);
    v("modulation_timing", self.modulation_timing);
    v("modulation_semitones", self.modulation_semitones);
    v("se_enabled", self.se_enabled);
    v("call_setting", self.call_setting);
    v("call_notes_enabled", self.call_notes_enabled);
    v("intro_chant", self.intro_chant);
    v("mix_pattern", self.mix_pattern);
    v("call_density", self.call_density);
    v("melody_template", self.melody_template);
    v("melodic_complexity", self.melodic_complexity);
    v("hook_intensity", self.hook_intensity);
    v("hook_intensity_explicit", self.hook_intensity_explicit);
    v("vocal_groove", self.vocal_groove);
    v("vocal_groove_explicit", self.vocal_groove_explicit);
    v("enable_syncopation", self.enable_syncopation);
    v("enable_syncopation_explicit", self.enable_syncopation_explicit);
    v("energy_curve", self.energy_curve);
    v("addictive_mode", self.addictive_mode);
    v("mora_rhythm_mode", self.mora_rhythm_mode);
    v("syllabic_sub_rate", self.syllabic_sub_rate);
    // Melody overrides
    v("melody_max_leap", self.melody_max_leap);
    v("melody_syncopation_prob", self.melody_syncopation_prob);
    v("melody_phrase_length", self.melody_phrase_length);
    v("melody_long_note_ratio", self.melody_long_note_ratio);
    v("melody_chorus_register_shift", self.melody_chorus_register_shift);
    v("melody_hook_repetition", self.melody_hook_repetition);
    v("melody_use_leading_tone", self.melody_use_leading_tone);
    // Motif overrides
    v("motif_length", self.motif_length);
    v("motif_note_count", self.motif_note_count);
    v("motif_motion", self.motif_motion);
    v("motif_register_high", self.motif_register_high);
    v("motif_rhythm_density", self.motif_rhythm_density);
    v("chord_ext_prob_explicit", self.chord_ext_prob_explicit);
    // Nested structs
    v.nested("arpeggio", self.arpeggio);
    v.nested("chord_extension", self.chord_extension);
    v.nested("motif_chord", self.motif_chord);
  }

  void writeTo(json::Writer& w) const {
    json::WriteVisitor v{w};
    visitFields(*this, v);
  }

  void readFrom(const json::Parser& p) {
    json::ReadVisitor v{p};
    visitFields(*this, v);
    // Before composition_style_explicit existed, providing composition_style
    // itself meant an explicit override. Preserve that JSON/C API behavior.
    if (p.has("composition_style") && !p.has("composition_style_explicit")) {
      composition_style_explicit = true;
    }
  }
};

/// @brief Input parameters for MIDI generation.
struct GeneratorParams {
  /// Core parameters
  StructurePattern structure = StructurePattern::StandardPop;  ///< Song structure pattern (0-17)
  Mood mood = Mood::StraightPop;                               ///< Mood/groove preset (0-23)
  uint8_t chord_id = 0;                                        ///< Chord progression ID (0-21)
  Key key = Key::C;                                            ///< Output key
  uint8_t style_preset_id = 0;  ///< Style preset ID (for metadata/regeneration)
  uint8_t blueprint_id = 0;     ///< Production blueprint ID (0 = Traditional, 255 = random)
  bool form_explicit = false;   ///< True if form was explicitly set (skip Blueprint section_flow)

  /// Blueprint-derived generation control
  /// These are set by Generator from the resolved blueprint, unconditionally
  /// and before any track is written, so a value assigned by the caller is
  /// overwritten rather than honoured: blueprint_id is what selects them. They
  /// are carried here so the tracks can read them, and stored in the metadata
  /// so a regenerated song reports the blueprint it was actually built with.
  GenerationParadigm paradigm = GenerationParadigm::Traditional;  ///< Generation approach
  RiffPolicy riff_policy = RiffPolicy::Free;                      ///< Riff management policy
  bool drums_sync_vocal = false;        ///< Sync drum kicks/snares to vocal onsets
  bool drums_enabled = true;            ///< Enable drums track
  bool drums_enabled_explicit = false;  ///< True if user explicitly set drums_enabled
  bool skip_vocal = false;              ///< Skip vocal track generation (for BGM-first workflow)
  /// Note: Modulation is controlled via params_.modulation_timing (set from SongConfig)
  /// Vocal range bounds: internal C-major pitch (sounding = pitch + key)
  uint8_t vocal_low = 60;                ///< Vocal range lower bound
  uint8_t vocal_high = 79;               ///< Vocal range upper bound
  uint16_t bpm = 0;                      ///< Tempo (0 = implicit, see resolveTempo)
  uint32_t seed = 0;                     ///< Random seed (0 = auto)
  uint16_t target_duration_seconds = 0;  ///< 0 = use structure pattern, >0 = auto-generate
  /// Target opening instrumental length in bars for implicit timed RhythmLock (0=default).
  uint8_t intro_bars = 0;
  bool short_refrain_return = false;

  /// Composition style
  CompositionStyle composition_style = CompositionStyle::MelodyLead;

  /// Motif parameters (active when BackgroundMotif)
  MotifParams motif;
  MotifChordParams motif_chord;
  MotifDrumParams motif_drum;
  MotifVocalParams motif_vocal;

  /// RhythmSync: MotifContext for register separation (config-based, not vocal-analysis-based).
  /// Set by Coordinator/Generator before Motif generation in RhythmSync paradigm.
  /// @note Transient runtime state, not serialized (excluded from visitFields).
  std::optional<MotifContext> rhythm_sync_motif_ctx;

  /// Arrangement
  ArrangementGrowth arrangement_growth = ArrangementGrowth::LayerAdd;

  /// Chord extensions
  ChordExtensionParams chord_extension;
  /// The mood whose vocabulary chord_extension was resolved under, and whether its
  /// probabilities were the caller's (set by ConfigConverter). An accompaniment
  /// update is resolved under the same two. StraightPop carries no vocabulary, so
  /// hand-built parameters resolve to themselves. Not serialized.
  Mood extension_mood = Mood::StraightPop;
  bool chord_ext_prob_explicit = false;

  /// Arpeggio track
  bool arpeggio_enabled = false;  ///< Enable arpeggio track
  ArpeggioParams arpeggio;        ///< Arpeggio configuration

  /// Guitar track
  bool guitar_enabled = true;  ///< Enable guitar track

  /// Humanization options
  bool humanize = false;                               ///< Accepted, has no effect
  float humanize_timing = kDefaultHumanizeTiming;      ///< Accepted (0.0-1.0), has no effect
  float humanize_velocity = kDefaultHumanizeVelocity;  ///< Accepted (0.0-1.0), has no effect

  /// Vocal expression parameters
  VocalAttitude vocal_attitude = VocalAttitude::Clean;
  VocalStylePreset vocal_style = VocalStylePreset::Auto;  ///< Vocal style preset
  StyleMelodyParams melody_params = {};  ///< Default: 7 semitone leap, unison ok, 0.2 tension

  /// Melody template (Auto = use style default)
  MelodyTemplateId melody_template = MelodyTemplateId::Auto;

  /// Melodic complexity and hook control
  MelodicComplexity melodic_complexity = MelodicComplexity::Standard;
  HookIntensity hook_intensity = HookIntensity::Normal;
  VocalGrooveFeel vocal_groove = VocalGrooveFeel::Straight;

  /// Syncopation control
  bool enable_syncopation = false;  ///< Enable syncopation effects in melody rhythm

  /// Drive feel (0-100): affects timing, velocity, syncopation
  /// 0=laid-back (relaxed), 50=neutral (default), 100=aggressive (driving)
  uint8_t drive_feel = 50;

  /// Behavioral Loop (addictive generation)
  bool addictive_mode = false;  ///< Enable Behavioral Loop mode (fixed riff, maximum hook)

  /// Explicit parameter flags (true = user explicitly set the value)
  bool bpm_explicit = false;  ///< True if BPM was explicitly set (skip RhythmSync clamp)
  /// Implicit tempo reference (explicit mood's, else style preset's): a drawn
  /// blueprint is drawn to hold it and resolveTempo clamps it into that
  /// blueprint's range; a named blueprint's own tempo outranks it.
  uint16_t auto_bpm_fallback = 120;
  bool motif_length_explicit = false;          ///< True if motif length was explicitly set
  bool motif_note_count_explicit = false;      ///< True if motif note_count was explicitly set
  bool motif_motion_explicit = false;          ///< True if motif motion was explicitly set
  bool motif_rhythm_density_explicit = false;  ///< True if motif rhythm_density was explicitly set
  bool melody_max_leap_override = false;  ///< True if melody_max_leap was set; only then it caps
  bool melody_long_note_ratio_override = false;
  bool melody_syncopation_override = false;  ///< True if melody_syncopation_prob was set by user
  bool vocal_style_explicit = false;         ///< True if vocal_style was not Auto in the config
  bool hook_intensity_explicit = false;      ///< True if hook_intensity was explicitly set
  bool drive_feel_explicit = false;          ///< True if drive_feel was explicitly set
  bool vocal_groove_explicit = false;        ///< True if vocal_groove was explicitly set
  bool enable_syncopation_explicit = false;  ///< True if enable_syncopation was explicitly set
  /// True if melody_hook_repetition was set (1 or 2)
  bool melody_hook_repetition_override = false;
  bool melody_chorus_register_shift_override = false;  ///< True if the user set the shift
  bool syllabic_sub_rate_override = false;             ///< True if the user set the rate

  /// Energy curve for overall song dynamics
  /// Controls how section energy is distributed across the song:
  /// - GradualBuild: Standard idol song (Intro low → Chorus peak)
  /// - FrontLoaded: High energy from the start (live-oriented)
  /// - WavePattern: Waves between low and high (ballad style)
  /// - SteadyState: Constant energy throughout (BGM-oriented)
  EnergyCurve energy_curve = EnergyCurve::GradualBuild;

  /// Modulation settings (for metadata/regeneration determinism)
  ModulationTiming modulation_timing = ModulationTiming::None;
  int8_t modulation_semitones = 2;  ///< Key change amount (1-4 semitones)

  /// Blueprint reference for constraint access during generation.
  /// Set by Generator after resolving blueprint. nullptr = no constraints.
  const struct ProductionBlueprint* blueprint_ref = nullptr;

  /// Call/SE settings (for metadata/regeneration determinism)
  bool se_enabled = true;                            ///< SE track enabled
  bool call_enabled = false;                         ///< Call enabled
  bool call_notes_enabled = true;                    ///< Call as MIDI notes
  IntroChant intro_chant = IntroChant::None;         ///< Intro chant pattern
  MixPattern mix_pattern = MixPattern::None;         ///< MIX pattern
  CallDensity call_density = CallDensity::Standard;  ///< Call density

  void writeTo(json::Writer& w) const {
    // Basic fields
    w.write("seed", seed)
        .write("chord_id", static_cast<int>(chord_id))
        .write("structure", static_cast<int>(structure))
        .write("bpm", bpm)
        .write("key", static_cast<int>(key))
        .write("mood", static_cast<int>(mood))
        .write("style_preset_id", static_cast<int>(style_preset_id))
        .write("blueprint_id", static_cast<int>(blueprint_id))
        .write("form_explicit", form_explicit)
        .write("paradigm", static_cast<int>(paradigm))
        .write("riff_policy", static_cast<int>(riff_policy))
        .write("drums_sync_vocal", drums_sync_vocal)
        .write("drums_enabled", drums_enabled)
        .write("skip_vocal", skip_vocal)
        .write("vocal_low", static_cast<int>(vocal_low))
        .write("vocal_high", static_cast<int>(vocal_high))
        .write("target_duration", target_duration_seconds)
        .write("intro_bars", static_cast<int>(intro_bars))
        .write("short_refrain_return", short_refrain_return)
        .write("composition_style", static_cast<int>(composition_style))
        .write("arrangement_growth", static_cast<int>(arrangement_growth))
        .write("arpeggio_enabled", arpeggio_enabled)
        .write("guitar_enabled", guitar_enabled)
        .write("humanize", humanize)
        .write("humanize_timing", humanize_timing)
        .write("humanize_velocity", humanize_velocity)
        .write("vocal_attitude", static_cast<int>(vocal_attitude))
        .write("vocal_style", static_cast<int>(vocal_style))
        .write("melody_template", static_cast<int>(melody_template))
        .write("melodic_complexity", static_cast<int>(melodic_complexity))
        .write("hook_intensity", static_cast<int>(hook_intensity))
        .write("vocal_groove", static_cast<int>(vocal_groove))
        .write("enable_syncopation", enable_syncopation)
        .write("drive_feel", static_cast<int>(drive_feel))
        .write("addictive_mode", addictive_mode)
        .write("energy_curve", static_cast<int>(energy_curve))
        .write("modulation_timing", static_cast<int>(modulation_timing))
        .write("modulation_semitones", static_cast<int>(modulation_semitones))
        .write("se_enabled", se_enabled)
        .write("call_enabled", call_enabled)
        .write("call_notes_enabled", call_notes_enabled)
        .write("intro_chant", static_cast<int>(intro_chant))
        .write("mix_pattern", static_cast<int>(mix_pattern))
        .write("call_density", static_cast<int>(call_density));

    // Nested structures
    w.beginObject("motif");
    motif.writeTo(w);
    w.endObject();

    w.beginObject("motif_chord");
    motif_chord.writeTo(w);
    w.endObject();

    w.beginObject("motif_drum");
    motif_drum.writeTo(w);
    w.endObject();

    w.beginObject("motif_vocal");
    motif_vocal.writeTo(w);
    w.endObject();

    w.beginObject("chord_extension");
    chord_extension.writeTo(w);
    w.endObject();

    w.beginObject("arpeggio");
    arpeggio.writeTo(w);
    w.endObject();

    w.beginObject("melody_params");
    melody_params.writeTo(w);
    w.endObject();
  }

  void readFrom(const json::Parser& p) {
    seed = p.getUint("seed", 0);
    chord_id = static_cast<uint8_t>(p.getInt("chord_id", 0));
    structure = static_cast<StructurePattern>(p.getInt("structure", 0));
    bpm = static_cast<uint16_t>(p.getInt("bpm", 0));
    key = static_cast<Key>(p.getInt("key", 0));
    mood = static_cast<Mood>(p.getInt("mood", 0));
    style_preset_id = static_cast<uint8_t>(p.getInt("style_preset_id", 0));
    blueprint_id = static_cast<uint8_t>(p.getInt("blueprint_id", 0));
    form_explicit = p.getBool("form_explicit", false);
    paradigm = static_cast<GenerationParadigm>(p.getInt("paradigm", 0));
    riff_policy = static_cast<RiffPolicy>(p.getInt("riff_policy", 0));
    drums_sync_vocal = p.getBool("drums_sync_vocal", false);
    drums_enabled = p.getBool("drums_enabled", true);
    skip_vocal = p.getBool("skip_vocal", false);
    vocal_low = static_cast<uint8_t>(p.getInt("vocal_low", 60));
    vocal_high = static_cast<uint8_t>(p.getInt("vocal_high", 79));
    target_duration_seconds = static_cast<uint16_t>(p.getInt("target_duration", 0));
    p.readInteger("intro_bars", intro_bars);
    short_refrain_return = p.getBool("short_refrain_return", false);
    composition_style = static_cast<CompositionStyle>(p.getInt("composition_style", 0));
    arrangement_growth = static_cast<ArrangementGrowth>(p.getInt("arrangement_growth", 0));
    arpeggio_enabled = p.getBool("arpeggio_enabled", false);
    guitar_enabled = p.getBool("guitar_enabled", true);
    humanize = p.getBool("humanize", false);
    humanize_timing = p.getFloat("humanize_timing", kDefaultHumanizeTiming);
    humanize_velocity = p.getFloat("humanize_velocity", kDefaultHumanizeVelocity);
    vocal_attitude = static_cast<VocalAttitude>(p.getInt("vocal_attitude", 0));
    vocal_style = static_cast<VocalStylePreset>(p.getInt("vocal_style", 0));
    melody_template = static_cast<MelodyTemplateId>(p.getInt("melody_template", 0));
    melodic_complexity = static_cast<MelodicComplexity>(p.getInt("melodic_complexity", 1));
    hook_intensity = static_cast<HookIntensity>(p.getInt("hook_intensity", 2));
    vocal_groove = static_cast<VocalGrooveFeel>(p.getInt("vocal_groove", 0));
    enable_syncopation = p.getBool("enable_syncopation", false);
    drive_feel = static_cast<uint8_t>(p.getInt("drive_feel", 50));
    addictive_mode = p.getBool("addictive_mode", false);
    energy_curve = static_cast<EnergyCurve>(p.getInt("energy_curve", 0));
    modulation_timing = static_cast<ModulationTiming>(p.getInt("modulation_timing", 0));
    modulation_semitones = p.getInt8("modulation_semitones", 2);
    se_enabled = p.getBool("se_enabled", true);
    call_enabled = p.getBool("call_enabled", false);
    call_notes_enabled = p.getBool("call_notes_enabled", true);
    intro_chant = static_cast<IntroChant>(p.getInt("intro_chant", 0));
    mix_pattern = static_cast<MixPattern>(p.getInt("mix_pattern", 0));
    call_density = static_cast<CallDensity>(p.getInt("call_density", 2));

    // Nested structures
    if (p.has("motif")) {
      motif.readFrom(p.getObject("motif"));
    }
    if (p.has("motif_chord")) {
      motif_chord.readFrom(p.getObject("motif_chord"));
    }
    if (p.has("motif_drum")) {
      motif_drum.readFrom(p.getObject("motif_drum"));
    }
    if (p.has("motif_vocal")) {
      motif_vocal.readFrom(p.getObject("motif_vocal"));
    }
    if (p.has("chord_extension")) {
      chord_extension.readFrom(p.getObject("chord_extension"));
    }
    if (p.has("arpeggio")) {
      arpeggio.readFrom(p.getObject("arpeggio"));
    }
    if (p.has("melody_params")) {
      melody_params.readFrom(p.getObject("melody_params"));
    }
  }
};

/// @brief Configuration for vocal regeneration.
/// Contains all vocal-related parameters that can be changed during regeneration.
struct VocalConfig {
  enum Field : uint32_t {
    Seed = 1u << 0,
    VocalLow = 1u << 1,
    VocalHigh = 1u << 2,
    VocalAttitudeField = 1u << 3,
    VocalStyleField = 1u << 4,
    MelodyTemplateField = 1u << 5,
    MelodicComplexityField = 1u << 6,
    HookIntensityField = 1u << 7,
    VocalGrooveField = 1u << 8,
    CompositionStyleField = 1u << 9,
    KeepMotif = 1u << 10,
  };

  /// Presence mask meaning "every declared field was supplied". Callers that build
  /// the struct directly always supply a complete configuration, so it is the default;
  /// readFrom replaces it with exactly the key set the JSON contained.
  static constexpr uint32_t kAllFields = ~0u;

  uint32_t present_fields = kAllFields;  ///< Bit N is the Nth field in visitFields.
  uint32_t seed = 0;                     ///< Random seed (0 = new random)
  /// Vocal range bounds: internal C-major pitch (sounding = pitch + key)
  uint8_t vocal_low = 60;   ///< Vocal range lower bound
  uint8_t vocal_high = 79;  ///< Vocal range upper bound
  VocalAttitude vocal_attitude = VocalAttitude::Clean;
  VocalStylePreset vocal_style = VocalStylePreset::Auto;
  MelodyTemplateId melody_template = MelodyTemplateId::Auto;
  MelodicComplexity melodic_complexity = MelodicComplexity::Standard;
  HookIntensity hook_intensity = HookIntensity::Normal;
  VocalGrooveFeel vocal_groove = VocalGrooveFeel::Straight;
  CompositionStyle composition_style = CompositionStyle::MelodyLead;
  bool keep_motif =
      false;  ///< RhythmSync: keep existing Motif as coordinate axis (default: regenerate both)

  template <typename Self, typename V>
  static constexpr void visitFields(Self&& self, V&& v) {
    v("seed", self.seed);
    v("vocal_low", self.vocal_low);
    v("vocal_high", self.vocal_high);
    v("vocal_attitude", self.vocal_attitude);
    v("vocal_style", self.vocal_style);
    v("melody_template", self.melody_template);
    v("melodic_complexity", self.melodic_complexity);
    v("hook_intensity", self.hook_intensity);
    v("vocal_groove", self.vocal_groove);
    v("composition_style", self.composition_style);
    v("keep_motif", self.keep_motif);
  }

  void writeTo(json::Writer& w) const {
    json::WriteVisitor v{w};
    visitFields(*this, v);
  }

  void readFrom(const json::Parser& p) {
    json::ReadVisitor v{p};
    visitFields(*this, v);
    json::PresenceVisitor presence{p};
    visitFields(*this, presence);
    present_fields = presence.mask;
  }

  bool has(Field field) const { return (present_fields & static_cast<uint32_t>(field)) != 0; }
};

static_assert(VocalConfig::KeepMotif == (1u << (json::fieldCount<VocalConfig>() - 1)),
              "VocalConfig::Field must declare one bit per visitFields entry, in that order");

/// @brief Configuration for accompaniment generation/regeneration.
/// Contains all accompaniment-related parameters (drums, arpeggio, chord, humanize, SE, call).
struct AccompanimentConfig {
  enum Field : uint32_t {
    Seed = 1u << 0,
    DrumsEnabled = 1u << 1,
    ArpeggioEnabled = 1u << 2,
    GuitarEnabled = 1u << 3,
    ArpeggioPatternField = 1u << 4,
    ArpeggioSpeedField = 1u << 5,
    ArpeggioOctaveRange = 1u << 6,
    ArpeggioGate = 1u << 7,
    ArpeggioSyncChord = 1u << 8,
    ChordExtSus = 1u << 9,
    ChordExt7th = 1u << 10,
    ChordExt9th = 1u << 11,
    ChordExtTritoneSub = 1u << 12,
    ChordExtSusProb = 1u << 13,
    ChordExt7thProb = 1u << 14,
    ChordExt9thProb = 1u << 15,
    ChordExtTritoneSubProb = 1u << 16,
    Humanize = 1u << 17,
    HumanizeTiming = 1u << 18,
    HumanizeVelocity = 1u << 19,
    SeEnabled = 1u << 20,
    CallEnabled = 1u << 21,
    CallDensity = 1u << 22,
    IntroChant = 1u << 23,
    MixPattern = 1u << 24,
    CallNotesEnabled = 1u << 25,
  };

  /// Presence mask meaning "every declared field was supplied". Callers that build
  /// the struct directly always supply a complete configuration, so it is the default;
  /// readFrom replaces it with exactly the key set the JSON contained.
  static constexpr uint32_t kAllFields = ~0u;

  uint32_t present_fields = kAllFields;  ///< Bit N is the Nth field in visitFields.
  uint32_t seed = 0;                     ///< Random seed for BGM (0 = auto-generate)

  /// Drums
  bool drums_enabled = true;

  /// Arpeggio
  bool arpeggio_enabled = false;

  /// Guitar
  bool guitar_enabled = true;

  uint8_t arpeggio_pattern =
      0;  ///< 0=Up, 1=Down, 2=UpDown, 3=Random, 4=Pinwheel, 5=PedalRoot, 6=Alberti, 7=BrokenChord
  uint8_t arpeggio_speed = 1;         ///< 0=Eighth, 1=Sixteenth, 2=Triplet
  uint8_t arpeggio_octave_range = 2;  ///< 1-3 octaves
  uint8_t arpeggio_gate = 80;         ///< Gate length (0-100)
  bool arpeggio_sync_chord = true;    ///< Sync with chord changes

  /// Chord Extensions
  bool chord_ext_sus = false;
  bool chord_ext_7th = false;
  bool chord_ext_9th = false;
  bool chord_ext_tritone_sub = false;  ///< Enable tritone substitution (V7 -> bII7)
  float chord_ext_sus_prob = kDefaultChordExtensionSusProbability;
  float chord_ext_7th_prob = kDefaultChordExtensionSeventhProbability;
  float chord_ext_9th_prob = kDefaultChordExtensionNinthProbability;
  float chord_ext_tritone_sub_prob = kDefaultChordExtensionTritoneSubProbability;

  /// Humanization
  bool humanize = false;                               ///< Accepted, has no effect
  float humanize_timing = kDefaultHumanizeTiming;      ///< Accepted (0.0-1.0), has no effect
  float humanize_velocity = kDefaultHumanizeVelocity;  ///< Accepted (0.0-1.0), has no effect

  /// SE
  bool se_enabled = true;

  /// Call System
  bool call_enabled = false;
  uint8_t call_density = 2;        ///< CallDensity: 0=None, 1=Minimal, 2=Standard, 3=Intense
  uint8_t intro_chant = 0;         ///< IntroChant: 0=None, 1=Gachikoi, 2=Shouting
  uint8_t mix_pattern = 0;         ///< 0=None, 1=Standard, 2=Tiger
  bool call_notes_enabled = true;  ///< Output call as MIDI notes

  template <typename Self, typename V>
  static constexpr void visitFields(Self&& self, V&& v) {
    v("seed", self.seed);
    v("drums_enabled", self.drums_enabled);
    v("arpeggio_enabled", self.arpeggio_enabled);
    v("guitar_enabled", self.guitar_enabled);
    v("arpeggio_pattern", self.arpeggio_pattern);
    v("arpeggio_speed", self.arpeggio_speed);
    v("arpeggio_octave_range", self.arpeggio_octave_range);
    v("arpeggio_gate", self.arpeggio_gate);
    v("arpeggio_sync_chord", self.arpeggio_sync_chord);
    v("chord_ext_sus", self.chord_ext_sus);
    v("chord_ext_7th", self.chord_ext_7th);
    v("chord_ext_9th", self.chord_ext_9th);
    v("chord_ext_tritone_sub", self.chord_ext_tritone_sub);
    v("chord_ext_sus_prob", self.chord_ext_sus_prob);
    v("chord_ext_7th_prob", self.chord_ext_7th_prob);
    v("chord_ext_9th_prob", self.chord_ext_9th_prob);
    v("chord_ext_tritone_sub_prob", self.chord_ext_tritone_sub_prob);
    v("humanize", self.humanize);
    v("humanize_timing", self.humanize_timing);
    v("humanize_velocity", self.humanize_velocity);
    v("se_enabled", self.se_enabled);
    v("call_enabled", self.call_enabled);
    v("call_density", self.call_density);
    v("intro_chant", self.intro_chant);
    v("mix_pattern", self.mix_pattern);
    v("call_notes_enabled", self.call_notes_enabled);
  }

  void writeTo(json::Writer& w) const {
    json::WriteVisitor v{w};
    visitFields(*this, v);
  }

  void readFrom(const json::Parser& p) {
    json::ReadVisitor v{p};
    visitFields(*this, v);
    json::PresenceVisitor presence{p};
    visitFields(*this, presence);
    present_fields = presence.mask;
  }

  bool has(Field field) const { return (present_fields & static_cast<uint32_t>(field)) != 0; }
};

static_assert(AccompanimentConfig::CallNotesEnabled ==
                  (1u << (json::fieldCount<AccompanimentConfig>() - 1)),
              "AccompanimentConfig::Field must declare one bit per visitFields entry, in that "
              "order");

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_PRESET_TYPES_H
