/**
 * @file generator.cpp
 * @brief Main MIDI generator orchestrating multi-track song creation.
 *
 * Generation order varies by CompositionStyle:
 * - MelodyLead: Vocal/Aux→Motif→Bass→Chord→Drums→Arp→SE
 * - BackgroundMotif: Motif→Bass→Chord→Drums→Arp→SE (BGM mode, no vocal)
 * - SynthDriven: Bass→Chord→Drums→Arp→SE (synth-driven BGM)
 *
 * Critical: Bass is generated BEFORE Chord so that Chord voicing can see bass notes
 * and avoid major 7th clashes via buildBassPitchMask().
 *
 * HarmonyContext tracks note placement to avoid inter-track collisions.
 */

#include "core/generator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <vector>

#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/collision_resolver.h"
#include "core/config_converter.h"
#include "core/coordinator.h"
#include "core/harmony_coordinator.h"
#include "core/harmony_timeline_planner.h"
#include "core/modulation_calculator.h"
#include "core/mood_utils.h"
#include "core/motif_types.h"
#include "core/note_creator.h"
#include "core/overlap_note_filter.h"
#include "core/pitch_utils.h"
#include "core/post_processor.h"
#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/rewrite_pitch_guard.h"
#include "core/rhythm_sync_lead.h"
#include "core/rng_util.h"
#include "core/secondary_dominant_planner.h"
#include "core/structure.h"
#include "core/sustain_trimmer.h"
#include "core/swing_quantize.h"
#include "core/timing_constants.h"
#include "core/track_clash_gates.h"
#include "core/track_collision_detector.h"
#include "core/track_pitch_editor.h"
#include "core/track_registration_guard.h"
#include "core/track_separation.h"
#include "core/velocity_helper.h"
#include "track/bass/bass_articulation.h"
#include "track/drums/groove_grid.h"
#include "track/generators/aux.h"
#include "track/generators/motif.h"
#include "track/generators/vocal.h"
#include "track/melody/melody_utils.h"
#include "track/melody/rhythm_generator.h"
#include "track/motif/motif_rhythm.h"
#include "track/vocal/vocal_analysis.h"
#include "track/vocal/vocal_helpers.h"
#include "track/vocal/vocal_post_process.h"

namespace midisketch {

namespace {

void deduplicatePitchOnsets(MidiTrack& track);

// A transition can mute the note that connected the verse to a repeated
// chorus syllable. Keep the chorus figure intact and approach it from the
// register already sung in the preceding section.
// Called after the last pass of an entry that moves or shortens a vocal note.
void renderVocalBends(Song& song, const GeneratorParams& params) {
  renderVocalPitchBends(song.vocal(), params, &song.arrangement().sections());
}

void connectChorusEntries(Song& song, const GeneratorParams& params, IHarmonyContext& harmony) {
  auto& notes = song.vocal().notes();
  const auto& arrangement = song.arrangement();
  const int budget = melody::resolveContextMaxLeap(params);
  for (const auto& section : arrangement.sections()) {
    if (section.type != SectionType::Chorus) continue;
    auto entry = std::lower_bound(notes.begin(), notes.end(), section.start_tick,
                                  [](const NoteEvent& n, Tick t) { return n.start_tick < t; });
    if (entry == notes.end() || entry == notes.begin() || entry->start_tick >= section.endTick() ||
        !entry->is_syllabic_subdivision)
      continue;
    auto& approach = *(entry - 1);
    const int limit = melody::getEffectiveMaxInterval(section.type, budget);
    // Compare in the sounding key when a modulation falls between the syllables.
    const int approach_key = song.modulationAt(approach.start_tick);
    const int entry_pitch = entry->note + song.modulationAt(entry->start_tick) - approach_key;
    if (approach.is_syllabic_subdivision || std::abs(entry_pitch - approach.note) <= limit) {
      continue;
    }
    const Section* from = arrangement.sectionAtBar(tickToBar(approach.start_tick));
    if (!from) continue;
    int low = approach.note, high = approach.note;
    for (auto it = entry; it != notes.begin() && (it - 1)->start_tick >= from->start_tick;) {
      --it;
      low = std::min<int>(low, it->note);
      high = std::max<int>(high, it->note);
    }
    low = std::max(low, entry_pitch - limit);
    high = std::min(high, entry_pitch + limit);
    const int approach_limit = melody::getEffectiveMaxInterval(from->type, budget);
    if (entry - notes.begin() >= 2) {
      const auto& preceding = *(entry - 2);
      const int preceding_pitch =
          preceding.note + song.modulationAt(preceding.start_tick) - approach_key;
      low = std::max(low, preceding_pitch - approach_limit);
      high = std::min(high, preceding_pitch + approach_limit);
    }
    if (low > high) continue;
    const auto context =
        melody::neighborhoodAt(notes, static_cast<size_t>(entry - notes.begin() - 1));
    const int pitch =
        melody::resolveLeapWithinBound(harmony, context, approach.note, approach_limit, low, high);
    if (pitch == approach.note ||
        isAvoidNoteOverSpan(pitch, approach.start_tick, approach.duration, harmony))
      continue;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    approach.recordPitchMove(TransformStepType::IntervalFix, approach.note,
                             static_cast<uint8_t>(pitch));
#endif
    approach.note = static_cast<uint8_t>(pitch);
  }
}

void reregisterTrack(IHarmonyCoordinator& harmony, MidiTrack& track, TrackRole role) {
  harmony.clearNotesForTrack(role);
  harmony.registerTrack(track, role);
}

void reregisterTracks(IHarmonyCoordinator& harmony,
                      std::initializer_list<std::pair<MidiTrack*, TrackRole>> tracks) {
  for (const auto& tr : tracks) {
    reregisterTrack(harmony, *tr.first, tr.second);
  }
}
void trimBassBoundaryOverhangs(MidiTrack& bass, const IHarmonyContext& harmony);

}  // anonymous namespace

namespace {

/// The RhythmSync lead treatment over converted parameters; a field the caller set stays as set.
void applyRhythmSyncLeadParams(GeneratorParams& params) {
  if (!params.vocal_style_explicit && params.vocal_style != VocalStylePreset::Vocaloid) {
    // The style's melody controls travel with it, so re-derive them and carry over what the
    // caller pinned.
    const StyleMelodyParams chosen = params.melody_params;
    params.vocal_style = VocalStylePreset::Vocaloid;
    ConfigConverter::applyVocalStylePreset(params);
    if (params.melody_max_leap_override) {
      params.melody_params.max_leap_interval = chosen.max_leap_interval;
    }
    if (params.melody_syncopation_override) {
      params.melody_params.syncopation_prob = chosen.syncopation_prob;
    }
    if (params.melody_hook_repetition_override) {
      params.melody_params.hook_repetition = chosen.hook_repetition;
    }
    if (params.melody_chorus_register_shift_override) {
      params.melody_params.chorus_register_shift = chosen.chorus_register_shift;
    }
    if (params.syllabic_sub_rate_override) {
      params.melody_params.syllabic_sub_ratio = chosen.syllabic_sub_ratio;
    }
    // The syncopation master switch outranks the style, as in ConfigConverter::convert.
    if (!params.enable_syncopation) {
      params.melody_params.syncopation_prob = 0.0f;
      params.melody_params.allow_bar_crossing = false;
    }
  }
  if (params.melody_template == MelodyTemplateId::Auto) {
    params.melody_template = MelodyTemplateId::RunUpTarget;
  }
  if (!params.hook_intensity_explicit) params.hook_intensity = HookIntensity::Maximum;
  if (!params.vocal_groove_explicit) params.vocal_groove = VocalGrooveFeel::Driving16th;
  if (!params.drive_feel_explicit) params.drive_feel = std::max<uint8_t>(params.drive_feel, 88);
  if (!params.melody_max_leap_override) {
    params.melody_params.max_leap_interval =
        std::max<uint8_t>(params.melody_params.max_leap_interval, 12);
  }
  params.melody_params.note_density = std::max(params.melody_params.note_density, 1.25f);
  const bool syncopation_off = !params.enable_syncopation && params.enable_syncopation_explicit;
  if (!params.melody_syncopation_override && !syncopation_off) {
    params.melody_params.syncopation_prob = std::max(params.melody_params.syncopation_prob, 0.30f);
  }
  if (!params.melody_hook_repetition_override) params.melody_params.hook_repetition = true;
  params.melody_params.disable_vowel_constraints = true;
}

/// Fold the fields @p from carries into the accumulated vocal updates.
void mergeVocalUpdates(VocalConfig& into, const VocalConfig& from) {
  using F = VocalConfig;
  if (from.has(F::VocalLow)) into.vocal_low = from.vocal_low;
  if (from.has(F::VocalHigh)) into.vocal_high = from.vocal_high;
  if (from.has(F::VocalAttitudeField)) into.vocal_attitude = from.vocal_attitude;
  if (from.has(F::VocalStyleField) && from.vocal_style != VocalStylePreset::Auto) {
    into.vocal_style = from.vocal_style;
    into.present_fields |= F::VocalStyleField;
  }
  if (from.has(F::MelodyTemplateField) && from.melody_template != MelodyTemplateId::Auto) {
    into.melody_template = from.melody_template;
    into.present_fields |= F::MelodyTemplateField;
  }
  if (from.has(F::MelodicComplexityField)) into.melodic_complexity = from.melodic_complexity;
  if (from.has(F::HookIntensityField)) into.hook_intensity = from.hook_intensity;
  if (from.has(F::VocalGrooveField)) into.vocal_groove = from.vocal_groove;
  if (from.has(F::CompositionStyleField)) into.composition_style = from.composition_style;
  constexpr uint32_t kMerged = F::VocalLow | F::VocalHigh | F::VocalAttitudeField |
                               F::MelodicComplexityField | F::HookIntensityField |
                               F::VocalGrooveField | F::CompositionStyleField;
  into.present_fields |= from.present_fields & kMerged;
}

/// Melody controls the preset, style and complexity produce, in ConfigConverter's order.
void deriveMelodyControls(GeneratorParams& params) {
  params.melody_params = getStylePreset(params.style_preset_id).melody;
  ConfigConverter::applyVocalStylePreset(params);
  ConfigConverter::applyMelodicComplexity(params);
  if (!params.enable_syncopation) {
    params.melody_params.syncopation_prob = 0.0f;
    params.melody_params.allow_bar_crossing = false;
  }
}

/// Parameters a vocal take derives from the song's original parameters plus every update so far.
///
/// Style and complexity are applied to the preset's melody, never to controls already derived
/// from them. A control the base holds that its own style/complexity would not produce is a
/// caller override and carries over.
GeneratorParams rebuildVocalParams(const GeneratorParams& base, const VocalConfig& updates) {
  GeneratorParams baseline = base;
  deriveMelodyControls(baseline);

  GeneratorParams next = base;
  if (updates.has(VocalConfig::VocalStyleField)) {
    next.vocal_style = updates.vocal_style;
    next.vocal_style_explicit = true;
  }
  if (updates.has(VocalConfig::MelodicComplexityField)) {
    next.melodic_complexity = updates.melodic_complexity;
  }
  deriveMelodyControls(next);

  // The controls ConfigConverter::convert lets a SongConfig override after deriving them.
  const auto carry = [&](auto StyleMelodyParams::*field) {
    if (base.melody_params.*field != baseline.melody_params.*field) {
      next.melody_params.*field = base.melody_params.*field;
    }
  };
  carry(&StyleMelodyParams::max_leap_interval);
  carry(&StyleMelodyParams::syncopation_prob);
  carry(&StyleMelodyParams::phrase_length_bars);
  carry(&StyleMelodyParams::long_note_ratio);
  carry(&StyleMelodyParams::chorus_register_shift);
  carry(&StyleMelodyParams::hook_repetition);
  carry(&StyleMelodyParams::use_leading_tone);
  carry(&StyleMelodyParams::syllabic_sub_ratio);
  carry(&StyleMelodyParams::mora_rhythm_mode);
  return next;
}

}  // namespace

Generator::Generator()
    : harmony_context_(std::make_unique<HarmonyCoordinator>()),
      coordinator_(std::make_unique<Coordinator>()) {}

Generator::Generator(std::unique_ptr<IHarmonyCoordinator> harmony_context)
    : harmony_context_(std::move(harmony_context)), coordinator_(std::make_unique<Coordinator>()) {}

const VocalAnalysis* Generator::getCachedVocalAnalysis() {
  if (!vocal_analysis_cache_ && !song_.vocal().notes().empty()) {
    vocal_analysis_cache_ = analyzeVocal(song_.vocal());
  }
  return vocal_analysis_cache_ ? &*vocal_analysis_cache_ : nullptr;
}

uint32_t Generator::resolveSeed(uint32_t seed) {
  if (seed == 0) {
    return static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count());
  }
  return seed;
}

// ============================================================================
// Initialization Helpers (reduce code duplication)
// ============================================================================

void Generator::initializeBlueprint(uint32_t seed) {
  // A drawn blueprint has to be one that plays at the implicit BPM.
  blueprint_explicit_ = params_.blueprint_id < getProductionBlueprintCount();
  const uint16_t implicit_bpm = params_.bpm == 0 ? implicitBpm(params_) : 0;
  resolved_blueprint_id_ = resolveProductionBlueprintId(
      seed, params_.blueprint_id, static_cast<uint8_t>(params_.mood), implicit_bpm);
  blueprint_ = &getProductionBlueprint(resolved_blueprint_id_);
  params_.blueprint_id = resolved_blueprint_id_;

  // Copy blueprint settings to params for track generation
  params_.paradigm = blueprint_->paradigm;
  params_.riff_policy = blueprint_->riff_policy;
  params_.drums_sync_vocal = blueprint_->drums_sync_vocal;

  // Store blueprint reference for constraint access during generation
  params_.blueprint_ref = blueprint_;

  // Blueprint motif density override (idol riffs are busier than the default)
  if (blueprint_->constraints.motif_note_count > 0 && !params_.motif_note_count_explicit) {
    params_.motif.note_count = blueprint_->constraints.motif_note_count;
  }

  // Force drums on if blueprint requires it (unless user explicitly disabled)
  if (blueprint_->drums_required && !(params_.drums_enabled_explicit && !params_.drums_enabled)) {
    params_.drums_enabled = true;
  }

  // Addictive mode comes either from the blueprint or from the caller. The riff
  // it promises is a verbatim one, so it resolves to LockedPitch; LockedContour
  // would let each section revoice the pitches and break that promise.
  if (blueprint_->addictive_mode || params_.addictive_mode) {
    params_.addictive_mode = true;
    params_.riff_policy = RiffPolicy::LockedPitch;
    if (!params_.hook_intensity_explicit) params_.hook_intensity = HookIntensity::Maximum;
  }

  if (isRhythmSyncLeadSetting(params_, resolved_blueprint_id_)) {
    applyRhythmSyncLeadParams(params_);
  }

  // Validate mood compatibility with blueprint
  uint8_t mood_idx = static_cast<uint8_t>(params_.mood);
  if (!isMoodCompatible(resolved_blueprint_id_, mood_idx)) {
    // Log warning but don't block generation
    warnings_.push_back("Mood " + std::to_string(mood_idx) + " may not be optimal for blueprint " +
                        blueprint_->name);
  }
}

void Generator::configureRhythmSyncMotif() {
  if (params_.paradigm == GenerationParadigm::RhythmSync) {
    // Select rhythm template based on effective BPM (always apply)
    uint16_t effective_bpm = params_.bpm > 0 ? params_.bpm : getMoodDefaultBpm(params_.mood);
    bool daybreak_drive = (resolved_blueprint_id_ == 1);
    bool idol_chant_drive = (resolved_blueprint_id_ == 5 || resolved_blueprint_id_ == 7);
    std::mt19937 template_rng(
        rng_util::saltedSeed(params_.seed, rng_util::stream_salt::kRhythmTemplate));
    params_.motif.rhythm_template = motif_detail::selectRhythmSyncTemplate(
        effective_bpm, template_rng,
        daybreak_drive || isRhythmSyncLeadSetting(params_, resolved_blueprint_id_),
        idol_chant_drive);
    const auto& tmpl = motif_detail::getTemplateConfig(params_.motif.rhythm_template);
    // Only override values that were not explicitly set by user
    if (!params_.motif_note_count_explicit) {
      params_.motif.note_count = tmpl.note_count;
    }
    if (!params_.motif_rhythm_density_explicit) {
      params_.motif.rhythm_density = tmpl.effective_density;
    }
    if (!params_.motif_length_explicit) {
      // HalfNoteSparse spans 2 bars; all other templates fit in 1 bar
      params_.motif.length = (params_.motif.rhythm_template == MotifRhythmTemplate::HalfNoteSparse)
                                 ? MotifLength::Bars2
                                 : MotifLength::Bars1;
    }
  }
}

void Generator::configureAddictiveMotif() {
  if (params_.addictive_mode) {
    // Behavioral Loop: 1-bar dense pattern for maximum repetition, in every
    // field the caller left to the defaults.
    if (!params_.motif_rhythm_density_explicit) {
      params_.motif.rhythm_density = MotifRhythmDensity::Driving;
    }
    if (!params_.motif_note_count_explicit) {
      params_.motif.note_count = 8;  // Dense eighth-note pattern
    }
    // A tight loop is a request for a short pattern, not a claim about the one
    // already chosen. The half-note template physically states two bars, and
    // recording it as one bar does not shorten it - it only leaves every length
    // read off this field contradicting the notes.
    if (!params_.motif_length_explicit &&
        params_.motif.rhythm_template != MotifRhythmTemplate::HalfNoteSparse) {
      params_.motif.length = MotifLength::Bars1;
    }
  }
}

void Generator::warnInactiveMelodyControls() {
  // A locked vocal takes its onsets from the riff and a mora-timed one from the
  // mora generator, so neither reads the template's rhythm or these two ratios.
  const bool locked = shouldLockVocalRhythm(params_);
  const bool mora_timed = melody::resolveMoraMode(params_.melody_params.mora_rhythm_mode,
                                                  params_.vocal_style) == MoraRhythmMode::MoraTimed;
  const bool template_explicit = base_params_.melody_template != MelodyTemplateId::Auto;
  if (locked && template_explicit) {
    warnings_.push_back(
        "melodyTemplate does not shape the rhythm-locked RhythmSync vocal; it only sets how "
        "often a restated hook is varied");
  }
  if ((locked || mora_timed) &&
      (params_.melody_long_note_ratio_override || params_.melody_syncopation_override)) {
    warnings_.push_back(std::string("melodyLongNoteRatio and melodySyncopationProb have no effect "
                                    "on a ") +
                        (locked ? "rhythm-locked RhythmSync" : "mora-timed") + " vocal rhythm");
  }
}

void Generator::validateVocalRange() {
  // Clamp to valid MIDI range first
  params_.vocal_low = std::clamp(params_.vocal_low, VOCAL_LOW_MIN, VOCAL_HIGH_MAX);
  params_.vocal_high = std::clamp(params_.vocal_high, VOCAL_LOW_MIN, VOCAL_HIGH_MAX);
  // Then swap if low > high (could happen after clamping extreme values)
  if (params_.vocal_low > params_.vocal_high) {
    std::swap(params_.vocal_low, params_.vocal_high);
  }
}

uint16_t Generator::resolveAndClampBpm() {
  auto [bpm, warn] = resolveTempo(params_.bpm, params_.bpm_explicit, blueprint_explicit_,
                                  implicitBpm(params_), *blueprint_);
  if (warn) warnings_.push_back(*warn);
  song_.setBpm(bpm);
  params_.bpm = bpm;  // Propagate clamped BPM to params for Coordinator
  return bpm;
}

void Generator::applyAccompanimentConfig(const AccompanimentConfig& config) {
  if (config.has(AccompanimentConfig::DrumsEnabled)) {
    // A caller-supplied value outranks a blueprint's drums_required, as in the SongConfig.
    params_.drums_enabled = config.drums_enabled;
    params_.drums_enabled_explicit = true;
  }
  if (config.has(AccompanimentConfig::ArpeggioEnabled))
    params_.arpeggio_enabled = config.arpeggio_enabled;
  if (config.has(AccompanimentConfig::GuitarEnabled))
    params_.guitar_enabled = config.guitar_enabled;
  if (config.has(AccompanimentConfig::ArpeggioPatternField))
    params_.arpeggio.pattern = static_cast<ArpeggioPattern>(config.arpeggio_pattern);
  if (config.has(AccompanimentConfig::ArpeggioSpeedField))
    params_.arpeggio.speed = static_cast<ArpeggioSpeed>(config.arpeggio_speed);
  if (config.has(AccompanimentConfig::ArpeggioOctaveRange))
    params_.arpeggio.octave_range = config.arpeggio_octave_range;
  if (config.has(AccompanimentConfig::ArpeggioGate))
    params_.arpeggio.gate = config.arpeggio_gate == 255 ? -1.0f : config.arpeggio_gate / 100.0f;
  if (config.has(AccompanimentConfig::ArpeggioSyncChord))
    params_.arpeggio.sync_chord = config.arpeggio_sync_chord;
  // The extensions are resolved exactly as the song config's were, under the same
  // mood vocabulary, so the band's harmony at the vocal's settings is the vocal's.
  ChordExtensionParams requested = params_.chord_extension;
  if (config.has(AccompanimentConfig::ChordExtSus)) requested.enable_sus = config.chord_ext_sus;
  if (config.has(AccompanimentConfig::ChordExt7th)) requested.enable_7th = config.chord_ext_7th;
  if (config.has(AccompanimentConfig::ChordExt9th)) requested.enable_9th = config.chord_ext_9th;
  if (config.has(AccompanimentConfig::ChordExtTritoneSub))
    requested.tritone_sub = config.chord_ext_tritone_sub;
  if (config.has(AccompanimentConfig::ChordExtSusProb))
    requested.sus_probability = config.chord_ext_sus_prob;
  if (config.has(AccompanimentConfig::ChordExt7thProb))
    requested.seventh_probability = config.chord_ext_7th_prob;
  if (config.has(AccompanimentConfig::ChordExt9thProb))
    requested.ninth_probability = config.chord_ext_9th_prob;
  if (config.has(AccompanimentConfig::ChordExtTritoneSubProb))
    requested.tritone_sub_probability = config.chord_ext_tritone_sub_prob;
  params_.chord_extension = ConfigConverter::resolveChordExtensions(
      requested, params_.extension_mood, params_.chord_ext_prob_explicit);
  if (config.has(AccompanimentConfig::Humanize)) params_.humanize = config.humanize;
  if (config.has(AccompanimentConfig::HumanizeTiming))
    params_.humanize_timing = config.humanize_timing;
  if (config.has(AccompanimentConfig::HumanizeVelocity))
    params_.humanize_velocity = config.humanize_velocity;
  if (config.has(AccompanimentConfig::SeEnabled)) params_.se_enabled = config.se_enabled;
  if (config.has(AccompanimentConfig::CallEnabled)) params_.call_enabled = config.call_enabled;
  if (config.has(AccompanimentConfig::CallDensity))
    params_.call_density = static_cast<CallDensity>(config.call_density);
  if (config.has(AccompanimentConfig::IntroChant))
    params_.intro_chant = static_cast<IntroChant>(config.intro_chant);
  if (config.has(AccompanimentConfig::MixPattern))
    params_.mix_pattern = static_cast<MixPattern>(config.mix_pattern);
  if (config.has(AccompanimentConfig::CallNotesEnabled))
    params_.call_notes_enabled = config.call_notes_enabled;
}

void Generator::clearAccompanimentTracks() {
  song_.clearTrack(TrackRole::Aux);
  song_.clearTrack(TrackRole::Bass);
  song_.clearTrack(TrackRole::Chord);
  song_.clearTrack(TrackRole::Drums);
  song_.clearTrack(TrackRole::Arpeggio);
  // RhythmSync: preserve Motif as coordinate axis (Vocal is synced to it)
  if (params_.paradigm != GenerationParadigm::RhythmSync) {
    song_.clearTrack(TrackRole::Motif);
  }
  song_.clearTrack(TrackRole::SE);
  song_.clearTrack(TrackRole::Guitar);

  // Reset the harmony context completely, NOT just clearNotes().
  //
  // clearNotes() only resets the collision detector; it leaves the
  // ChordProgressionTracker untouched. By the time we reach here the tracker
  // already contains secondary-dominant splits: either the vocal-first
  // generateVocal() path pre-registered them, or a prior accompaniment pass
  // registered them via Coordinator::initialize(). The upcoming
  // generateAllTracksViaCoordinator() will call the 4-arg
  // Coordinator::initialize(), which registers secondary dominants AGAIN on the
  // same tracker. registerSecondaryDominant() mutates the chord list by
  // splitting chords, so a second pass on an already-split tracker corrupts the
  // progression (duplicated/over-split sec-dom spans).
  //
  // Re-initializing rebuilds the chord tracker from the pristine progression
  // (resetting all sec-dom splits) and clears notes, satisfying the contract in
  // Coordinator::initialize() that the tracker must NOT already contain
  // secondary-dominant splits when that overload runs.
  const auto& progression = getChordProgression(params_);
  harmony_context_->initialize(song_.arrangement(), progression, params_.mood);
  harmony_context_->registerTrack(song_.vocal(), TrackRole::Vocal);
  if (params_.paradigm == GenerationParadigm::RhythmSync && !song_.motif().empty()) {
    harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);
  }
}

std::vector<Section> Generator::buildSongStructure(uint16_t bpm) {
  // Explicit forms select their pattern. Long implicit RhythmLock durations use
  // its sized blueprint flow when the call-reserved bar budget can hold it.
  StructureRequest request;
  request.pattern = params_.structure;
  request.form_explicit = params_.form_explicit;
  request.target_duration_seconds = params_.target_duration_seconds;
  request.intro_bars = params_.intro_bars;
  request.short_refrain_return = params_.short_refrain_return;
  request.bpm = bpm;
  request.call_enabled = params_.call_enabled;
  request.intro_chant = params_.intro_chant;
  request.mix_pattern = params_.mix_pattern;
  request.addictive_mode = params_.addictive_mode;
  request.energy_curve = params_.energy_curve;
  request.blueprint = blueprint_;
  return planSongStructure(request, warnings_);
}

void Generator::generateFromConfig(const SongConfig& config) {
  // Convert SongConfig to GeneratorParams (single source of truth)
  GeneratorParams params = ConfigConverter::convert(config);
  generate(params);
}

void Generator::acceptParams(const GeneratorParams& params) {
  params_ = params;
  base_params_ = params;
  vocal_updates_ = VocalConfig{};
  vocal_updates_.present_fields = 0;

  // A pre-set modulation belongs to this generation only; an earlier
  // generation's modulation left in params_ is not a pre-set.
  if (pending_modulation_ && params.modulation_timing == ModulationTiming::None) {
    params_.modulation_timing = pending_modulation_->first;
    params_.modulation_semitones = pending_modulation_->second;
  }
  pending_modulation_.reset();
}

uint16_t Generator::initializeGenerationState() {
  warnings_.clear();
  invalidateVocalAnalysisCache();
  // Reset the cached drum grid so a second generate() call on the same Generator
  // instance does not reuse the previous call's grid (which would carry the wrong
  // sections/mood/paradigm). It is only recomputed for RhythmSync below, so a
  // stale value from a prior RhythmSync run could otherwise leak into a
  // Traditional run.
  drum_grid_.reset();
  validateVocalRange();

  // Initialize seed
  uint32_t seed = resolveSeed(params_.seed);
  // Persist the resolved auto-seed so every consumer of GeneratorParams
  // (metadata, CLI summaries, and subsequent regeneration) observes the seed
  // that actually drove this generation.
  params_.seed = seed;
  generation_seed_ = seed;
  harmony_plan_seed_ = seed;
  song_.setMelodySeed(seed);
  song_.setMotifSeed(seed);

  // Initialize blueprint, then resolve BPM BEFORE motif template selection:
  // RhythmSync clamps BPM to 160-175, and selectRhythmSyncTemplate() weights
  // depend on the final BPM band. Selecting the template from the unclamped
  // mood-default BPM (<130) used to force the slow-band weights (MixedGroove/
  // HalfNoteSparse heavy, ChordPulseStabs ~1%) for every RhythmSync song.
  initializeBlueprint(seed);
  warnInactiveMelodyControls();
  uint16_t bpm = resolveAndClampBpm();
  configureRhythmSyncMotif();
  configureAddictiveMotif();

  // Build song structure
  std::vector<Section> sections = buildSongStructure(bpm);

  applyDefaultSectionPlan(sections, params_.paradigm);

  song_.setArrangement(Arrangement(sections));
  song_.clearAll();

  // Plan emotion curve for song-wide coherence
  emotion_curve_.plan(sections, params_.mood);

  // Apply emotion curve fill hints to sections
  if (emotion_curve_.isPlanned()) {
    bool sections_updated = false;
    for (size_t i = 0; i + 1 < sections.size(); ++i) {
      auto hint = emotion_curve_.getTransitionHint(i);
      if (hint.use_fill && !sections[i + 1].fill_before) {
        sections[i + 1].fill_before = true;
        sections_updated = true;
      }
    }
    if (sections_updated) {
      song_.setArrangement(Arrangement(sections));
    }
  }

  // Plan tempo map for ritardando (before harmony init, uses arrangement only)
  planTempoMap();

  // Initialize harmony context
  const auto& progression = getChordProgression(params_);
  harmony_context_->initialize(song_.arrangement(), progression, params_.mood);

  // Calculate modulation for all composition styles
  calculateModulation();

  // Pre-compute drum grid for RhythmSync paradigm
  if (params_.paradigm == GenerationParadigm::RhythmSync) {
    computeDrumGrid();
  }

  return bpm;
}

void Generator::generateAllTracksViaCoordinator() {
  // Initialize Coordinator with external dependencies
  coordinator_->initialize(params_, song_.arrangement(), harmony_context_.get(),
                           harmony_plan_seed_);

  // Generate all tracks in paradigm-determined order
  coordinator_->generateAllTracks(song_);

  // BGM-only mode: resolve any chord-arpeggio clashes
  bool auto_enable_arpeggio = (params_.composition_style == CompositionStyle::SynthDriven);
  if ((params_.arpeggio_enabled || auto_enable_arpeggio) &&
      (params_.composition_style == CompositionStyle::BackgroundMotif ||
       params_.composition_style == CompositionStyle::SynthDriven)) {
    resolveArpeggioChordClashes();
  }

  // The bass shares the rhythm section's grid. Swing and time feel are
  // properties of the arrangement rather than of humanization, so the bass
  // takes them whenever the kit does, and it takes them from the same place:
  // each note asks the grid the drums used for its bar, at the same amount.
  // Scaling the amount down for the bass would separate it from the kick,
  // which this grid places at the full amount, so no role factor is applied.
  placeBassOnGrid(
      song_.bass().notes(),
      [&](Tick written) {
        return drums::rhythmSectionTick(song_.arrangement().sections(), params_, song_.bpm(),
                                        written);
      },
      *harmony_context_, song_.arrangement().totalTicks());
}

void Generator::applyPostProcessingEffects() {
  // Apply layer scheduling (per-bar track activation/deactivation)
  applyLayerSchedule();

  // Layer scheduling removes notes after generation. Refresh the collision
  // registry immediately so post-processing never reasons about notes that the
  // arrangement mask has already muted.
  reregisterTracks(*harmony_context_, {{&song_.vocal(), TrackRole::Vocal},
                                       {&song_.chord(), TrackRole::Chord},
                                       {&song_.aux(), TrackRole::Aux},
                                       {&song_.bass(), TrackRole::Bass},
                                       {&song_.guitar(), TrackRole::Guitar},
                                       {&song_.motif(), TrackRole::Motif},
                                       {&song_.arpeggio(), TrackRole::Arpeggio}});

  // Run the post-processing pipeline (staggered entry, velocity shaping,
  // transitions, final adjustments, expression curves, humanization)
  PostProcessingPipeline::Context pp_ctx{song_, params_, *harmony_context_, blueprint_,
                                         emotion_curve_};
  post_pipeline_.run(pp_ctx);

  if (isRhythmSyncLeadSetting(params_, resolved_blueprint_id_)) {
    // The lead DNA rewrites vocal (and motif) pitches without an
    // inter-track collision check. That is intentional: the vocal is the
    // coordinate axis ("melody is king"), so the resolution direction is to fix
    // the ACCOMPANIMENT side against the new vocal. The fixTrackVocalClashes
    // calls below cover every clash pair against the rewritten vocal
    // (chord/aux/bass/guitar via fixTrackVocalClashes, motif via
    // fixMotifVocalClashes), so no vocal-side recheck is required here.
    //
    // What those calls cover is dissonance, and that is narrower than what the
    // accompaniment was written to. The bass clears the vocal's pitch class by
    // two octaves, and an octave is consonant, so a vocal that moves onto a
    // bass note's pitch class is not a pair anything below asks about. No such
    // pair survives to the output today, but it is not this comment that keeps
    // it out: the sweep that finds them scans the pitch the bass writer chose,
    // and it is only silent because nothing has moved onto one lately.
    // A supplied vocal keeps the pitches it was handed; only the riff is shaped.
    if (!song_.vocalSupplied()) {
      stampRhythmSyncLeadVocal(song_.vocal(), song_.arrangement().sections(), params_,
                               *harmony_context_);
    }
    shapeRhythmSyncLeadMotif(song_.motif(), song_.vocal(), song_.arrangement().sections(),
                             *harmony_context_);
    // Re-register vocal/motif BEFORE breaking pitch runs: the DNA rewrite
    // changed both tracks, so the consonance checks inside breakLongPitchRuns
    // must see the new pitches. Checking against the stale (pre-DNA)
    // registration rejects every alternative as a phantom clash and leaves
    // long same-pitch runs unbroken.
    harmony_context_->clearNotesForTrack(TrackRole::Vocal);
    harmony_context_->registerTrack(song_.vocal(), TrackRole::Vocal);
    harmony_context_->clearNotesForTrack(TrackRole::Motif);
    harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);
    if (!song_.vocalSupplied()) {
      // Same cap as everywhere else the vocal's runs are bounded.
      breakLongPitchRuns(song_.vocal(), *harmony_context_, params_.vocal_low, params_.vocal_high,
                         kVocalMaxSamePitchRun, TrackRole::Vocal, song_.arrangement().sections(),
                         realizedChorusPeaks(song_.vocal().notes(), song_.arrangement().sections()),
                         melody::resolveContextMaxLeap(params_));
      // breakLongPitchRuns may have changed vocal pitches; refresh once more so
      // the accompaniment-side clash fixes below see the final vocal.
      harmony_context_->clearNotesForTrack(TrackRole::Vocal);
      harmony_context_->registerTrack(song_.vocal(), TrackRole::Vocal);
    }
  }

  // Capture the locked riff identity NOW, after intentional register shaping
  // but before the per-note collision passes below scatter it.
  // restoreMotifRiffFromReference pulls divergent notes back to this reference
  // at the end of the pipeline wherever the final state allows.
  MotifRiffReference riff_reference;
  if (shouldRestoreLockedMotifRiff(params_) && !song_.motif().empty()) {
    riff_reference = captureMotifRiffReference(song_.motif());
  }

  // FINAL STEP: Fix inter-track clashes that may occur after all post-processing.
  // Must run AFTER humanization (which shifts note timing) and all duration
  // extensions (applyEnhancedFinalHit, ritardando, etc.).
  trimBassBoundaryOverhangs(song_.bass(), *harmony_context_);
  PostProcessor::fixTrackVocalClashes(song_.chord(), song_.vocal(), TrackRole::Chord,
                                      harmony_context_.get());
  PostProcessor::fixTrackVocalClashes(song_.aux(), song_.vocal(), TrackRole::Aux,
                                      harmony_context_.get());
  PostProcessor::fixTrackVocalClashes(song_.bass(), song_.vocal(), TrackRole::Bass,
                                      harmony_context_.get());
  PostProcessor::fixTrackVocalClashes(song_.guitar(), song_.vocal(), TrackRole::Guitar,
                                      harmony_context_.get());
  if (isRhythmSyncLeadSetting(params_, resolved_blueprint_id_)) {
    strengthenRhythmLockBassDrive(song_.bass(), song_.arrangement().sections());
    PostProcessor::fixTrackVocalClashes(song_.bass(), song_.vocal(), TrackRole::Bass,
                                        harmony_context_.get());
    // Duck the riff under the lead FIRST, as a bar-coherent transposition.
    // Running the per-note clash fixer before the duck would rewrite motif
    // pitches individually against a vocal the riff is about to move away
    // from, scattering the riff for no benefit; after the duck only true
    // residual dissonances remain for the per-note fixer.
    duckMotifUnderLead(song_.motif(), song_.vocal(), *harmony_context_);
    PostProcessor::fixMotifVocalClashes(song_.motif(), song_.vocal(), *harmony_context_,
                                        motifKeepsUnderVocal(params_.paradigm));
    tameStandaloneMotifSections(song_.motif(), song_.vocal(), song_.arrangement().sections(),
                                *harmony_context_);
    // RhythmSync treats the motif as the coordinate axis.  Bass was generated
    // against it already, so do not scatter the locked riff with a second,
    // per-note motif-side bass repair at the end of the pipeline.
    // Coordinate-axis generation already bounds monotone runs before this
    // post-processing phase; avoid a second per-note rewrite of the locked
    // riff here.
  } else {
    PostProcessor::fixMotifVocalClashes(song_.motif(), song_.vocal(), *harmony_context_,
                                        motifKeepsUnderVocal(params_.paradigm));
  }

  // Re-sync harmony context after the batch of fixTrack*/fixMotif* (and the
  // RhythmSync-specific) passes above. Those passes remove/modify notes in
  // Chord/Aux/Bass/Guitar/Motif directly on the tracks without updating the
  // harmony context, so the registered state is stale. Every later query
  // (fixTrackReferenceClashes, fixInterTrackClashes,
  // trimVocalSustainsAtUnsafeChordChanges, and the vocal-first
  // refineVocalForAccompaniment) must see fresh state. Done in ALL paradigms;
  // the RhythmSync branch no longer double-registers Bass/Motif.
  reregisterTracks(*harmony_context_, {{&song_.chord(), TrackRole::Chord},
                                       {&song_.aux(), TrackRole::Aux},
                                       {&song_.bass(), TrackRole::Bass},
                                       {&song_.guitar(), TrackRole::Guitar},
                                       {&song_.motif(), TrackRole::Motif}});

  // First riff restore: pull the motif back toward the captured riff BEFORE
  // the aux/arpeggio/guitar reference-clash passes below resolve those tracks
  // against it. Resolving them against a scattered motif locks the scatter
  // in: the accompaniment then occupies pitches that conflict with the riff's
  // reference realization, and the final restore can no longer take it back.
  // A second restore at the end of the pipeline undoes the scatter added by
  // the later motif-mutating passes (fixMotifRepeatedPitches etc.).
  if (shouldRestoreLockedMotifRiff(params_) && !riff_reference.empty()) {
    restoreMotifRiffFromReference(song_.motif(), song_.vocal(), song_.aux(), riff_reference,
                                  *harmony_context_);
    harmony_context_->clearNotesForTrack(TrackRole::Motif);
    harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);
  }
  if (isRhythmSyncLeadSetting(params_, resolved_blueprint_id_)) {
    // The DNA rewrite above may have dropped the vocal register below chord
    // voicings and aux lines that were built under the original (higher)
    // vocal. Consonant crossings survive fixTrackVocalClashes, so lower them
    // here.
    lowerTrackCrossingsUnderVocal(song_.chord(), song_.vocal(), *harmony_context_,
                                  TrackRole::Chord);
    harmony_context_->clearNotesForTrack(TrackRole::Chord);
    harmony_context_->registerTrack(song_.chord(), TrackRole::Chord);
    lowerTrackCrossingsUnderVocal(song_.aux(), song_.vocal(), *harmony_context_, TrackRole::Aux);
    harmony_context_->clearNotesForTrack(TrackRole::Aux);
    harmony_context_->registerTrack(song_.aux(), TrackRole::Aux);
  }
  PostProcessor::fixTrackReferenceClashes(song_.aux(), song_.motif(), TrackRole::Aux,
                                          harmony_context_.get());
  PostProcessor::fixTrackReferenceClashes(song_.aux(), song_.chord(), TrackRole::Aux,
                                          harmony_context_.get());
  PostProcessor::fixInterTrackClashes(song_.chord(), song_.bass(), song_.motif(),
                                      harmony_context_.get());

  // The generic chord cleanup above does not alter the motif.  Keep the
  // BGM-only motif clear of close seconds and tritones against the final bass;
  // RhythmSync keeps its motif as the coordinate axis instead.
  if (!isRhythmSyncLeadSetting(params_, resolved_blueprint_id_) &&
      params_.paradigm != GenerationParadigm::RhythmSync) {
    separateMotifFromBass(song_.motif(), song_.vocal(), song_.bass(), *harmony_context_);
    harmony_context_->clearNotesForTrack(TrackRole::Motif);
    harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);
  }

  // Final cleanup: fix any remaining vocal overlaps
  if (!song_.vocalSupplied()) {
    PostProcessor::fixVocalOverlaps(song_.vocal());
    trimVocalSustainsAtUnsafeChordChanges(song_.vocal(), *harmony_context_);
  }

  // Smooth large leaps in Aux track caused by note removal in earlier passes
  // (fixTrackVocalClashes, etc.)
  PostProcessor::smoothLargeLeaps(song_.aux());

  auto& arpeggio_notes = song_.arpeggio().notes();
  arpeggio_notes.erase(std::remove_if(arpeggio_notes.begin(), arpeggio_notes.end(),
                                      [](const NoteEvent& note) { return note.note < 48; }),
                       arpeggio_notes.end());
  deduplicatePitchOnsets(song_.arpeggio());
  if (params_.paradigm == GenerationParadigm::RhythmSync ||
      params_.vocal_style == VocalStylePreset::Idol ||
      params_.vocal_style == VocalStylePreset::BrightKira ||
      params_.vocal_style == VocalStylePreset::CuteAffected) {
    PostProcessor::fixTrackReferenceClashes(song_.arpeggio(), song_.vocal(), TrackRole::Arpeggio,
                                            harmony_context_.get());
    PostProcessor::fixTrackReferenceClashes(song_.arpeggio(), song_.motif(), TrackRole::Arpeggio,
                                            harmony_context_.get());
    PostProcessor::fixTrackReferenceClashes(song_.arpeggio(), song_.chord(), TrackRole::Arpeggio,
                                            harmony_context_.get());
    PostProcessor::fixTrackReferenceClashes(song_.arpeggio(), song_.aux(), TrackRole::Arpeggio,
                                            harmony_context_.get());
    removeComfortClashesAgainstReference(song_.arpeggio(), song_.vocal(), *harmony_context_);
    removeComfortClashesAgainstReference(song_.arpeggio(), song_.motif(), *harmony_context_);
    removeComfortClashesAgainstReference(song_.arpeggio(), song_.chord(), *harmony_context_);
    removeComfortClashesAgainstReference(song_.arpeggio(), song_.aux(), *harmony_context_);
    deduplicatePitchOnsets(song_.arpeggio());

    PostProcessor::fixTrackReferenceClashes(song_.guitar(), song_.vocal(), TrackRole::Guitar,
                                            harmony_context_.get());
    PostProcessor::fixTrackReferenceClashes(song_.guitar(), song_.motif(), TrackRole::Guitar,
                                            harmony_context_.get());
    PostProcessor::fixTrackReferenceClashes(song_.guitar(), song_.chord(), TrackRole::Guitar,
                                            harmony_context_.get());
    PostProcessor::fixTrackReferenceClashes(song_.guitar(), song_.aux(), TrackRole::Guitar,
                                            harmony_context_.get());
    separateGuitarFromBass(song_.guitar(), song_.bass(), *harmony_context_, [&](Tick written) {
      return drums::rhythmSectionTick(song_.arrangement().sections(), params_, song_.bpm(),
                                      written);
    });
    removeComfortClashesAgainstReference(song_.guitar(), song_.vocal(), *harmony_context_);
    removeComfortClashesAgainstReference(song_.guitar(), song_.motif(), *harmony_context_);
    removeComfortClashesAgainstReference(song_.guitar(), song_.chord(), *harmony_context_);
    removeComfortClashesAgainstReference(song_.guitar(), song_.aux(), *harmony_context_);
    deduplicatePitchOnsets(song_.guitar());
  }

  // Final harmony re-sync: the reference/inter-track clash passes and arpeggio/
  // guitar cleanup above further mutated accompaniment tracks after the earlier
  // re-registration. Re-register all harmonic accompaniment tracks so any later
  // consumer (notably the vocal-first refineVocalForAccompaniment, which queries
  // the harmony context for every accompaniment track) observes fresh state.
  reregisterTracks(*harmony_context_, {{&song_.chord(), TrackRole::Chord},
                                       {&song_.aux(), TrackRole::Aux},
                                       {&song_.bass(), TrackRole::Bass},
                                       {&song_.guitar(), TrackRole::Guitar},
                                       {&song_.motif(), TrackRole::Motif},
                                       {&song_.arpeggio(), TrackRole::Arpeggio}});

  // Final vocal monotony guard for every paradigm: the chord-tone snap and
  // collision passes above resolve pitches individually toward the safest
  // chord tone, which can merge neighboring notes into one long same-pitch
  // run (observed: 11 consecutive A5s on BP1 without the AnimeHighEnergy
  // lead setting). The RhythmSync lead branch already ran this right after
  // the DNA rewrite; run it here for every path so a degenerate stuck-note
  // line cannot reach the final output. Alternatives are consonance-checked
  // against the freshly registered accompaniment, so no new clash can be
  // introduced; the crossing/motif passes below see the corrected vocal.
  if (!song_.vocalSupplied()) {
    connectChorusEntries(song_, params_, *harmony_context_);
    harmony_context_->clearNotesForTrack(TrackRole::Vocal);
    harmony_context_->registerTrack(song_.vocal(), TrackRole::Vocal);
    // The cap is the vocal's own, not a second opinion: this pass runs last, so
    // a number written here decides the finished line whatever the vocal's own
    // run-breaker was told. Holding a lower one here is what kept the longest
    // run at exactly four in every reference category.
    breakLongPitchRuns(song_.vocal(), *harmony_context_, params_.vocal_low, params_.vocal_high,
                       kVocalMaxSamePitchRun, TrackRole::Vocal, song_.arrangement().sections(),
                       realizedChorusPeaks(song_.vocal().notes(), song_.arrangement().sections()),
                       melody::resolveContextMaxLeap(params_));
    harmony_context_->clearNotesForTrack(TrackRole::Vocal);
    harmony_context_->registerTrack(song_.vocal(), TrackRole::Vocal);
  }

  // Final guarantee: the inter-track clash passes above (fixInterTrackClashes,
  // fixTrackReferenceClashes) can raise motif pitches to dodge chord/bass,
  // re-introducing motif-above-vocal crossings. Run the motif-vocal
  // resolution once more as the last motif-modifying step so an accompanying
  // motif never crosses above the vocal in the final output. Idempotent for
  // the dissonance side. A coordinate-axis motif is not folded under the vocal
  // here, and the RhythmSync lead setting is skipped altogether (handled by
  // duckMotifUnderLead and friends above).
  if (!isRhythmSyncLeadSetting(params_, resolved_blueprint_id_)) {
    PostProcessor::fixMotifVocalClashes(song_.motif(), song_.vocal(), *harmony_context_,
                                        motifKeepsUnderVocal(params_.paradigm));
    harmony_context_->clearNotesForTrack(TrackRole::Motif);
    harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);
  }

  // Break residual same-pitch runs in the motif. The clash/crossing passes
  // above resolve each pitch individually toward the highest safe chord tone
  // under the vocal floor, which can merge neighboring runs into one long
  // monotone line (observed: 10-11 identical onsets on BP5/7). The fix is
  // run-aware and ceiling-aware: it picks a different chord tone at or below
  // the overlapping vocal, so it cannot reintroduce a clash or a crossing.
  // Threshold 5 matches the generation-side valves (kCoordAxisMonotonyThreshold
  // in motif.cpp, breakLongPitchRuns above).
  constexpr int kMaxMotifSamePitchRun = 5;
  // RhythmSync has already applied its bar-aware run guard above.  The
  // generic fixer resolves each note independently and therefore destroys a
  // locked coordinate riff's bar shape; applying it is only necessary for
  // melody-led/background motifs.
  if (params_.paradigm != GenerationParadigm::RhythmSync) {
    PostProcessor::fixMotifRepeatedPitches(song_.motif(), song_.vocal(), *harmony_context_,
                                           kMaxMotifSamePitchRun, &song_.aux());
    harmony_context_->clearNotesForTrack(TrackRole::Motif);
    harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);
  }

  // Final register-crossing resolution for every paradigm: the collision and
  // run-breaking passes above resolve pitches individually and can push an
  // accompaniment note well above the concurrent vocal (observed: a motif
  // collision rewrite landing a 10-semitone crossing). Octave-drop such notes
  // back under the vocal where a consonant drop exists. The RhythmSync motif
  // is the coordinate axis and is governed by duckMotifUnderLead instead.
  // Arpeggio is excluded: its high sparkle register above the vocal is
  // intentional (octave-dropping it collapses runs onto a single pitch).
  {
    std::vector<std::pair<MidiTrack*, TrackRole>> crossing_tracks = {
        {&song_.chord(), TrackRole::Chord},
        {&song_.aux(), TrackRole::Aux},
        {&song_.guitar(), TrackRole::Guitar},
    };
    if (!isRhythmSyncLeadSetting(params_, resolved_blueprint_id_)) {
      crossing_tracks.emplace_back(&song_.motif(), TrackRole::Motif);
    }
    for (const auto& tr : crossing_tracks) {
      lowerTrackCrossingsUnderVocal(*tr.first, song_.vocal(), *harmony_context_, tr.second);
      harmony_context_->clearNotesForTrack(tr.second);
      harmony_context_->registerTrack(*tr.first, tr.second);
    }
  }

  // The crossing pass above can octave-shift Guitar into a close second with
  // Aux/Chord/Motif after the earlier reference-clash cleanup. Re-run the
  // collision-safe reference pass against the final accompaniment pitches.
  PostProcessor::fixTrackReferenceClashes(song_.guitar(), song_.vocal(), TrackRole::Guitar,
                                          harmony_context_.get());
  PostProcessor::fixTrackReferenceClashes(song_.guitar(), song_.motif(), TrackRole::Guitar,
                                          harmony_context_.get());
  PostProcessor::fixTrackReferenceClashes(song_.guitar(), song_.chord(), TrackRole::Guitar,
                                          harmony_context_.get());
  PostProcessor::fixTrackReferenceClashes(song_.guitar(), song_.aux(), TrackRole::Guitar,
                                          harmony_context_.get());
  harmony_context_->clearNotesForTrack(TrackRole::Guitar);
  harmony_context_->registerTrack(song_.guitar(), TrackRole::Guitar);

  // Restore locked riff identity scattered by the per-note collision passes
  // above. Must run as the LAST pitch-mutating motif step so later passes
  // cannot re-scatter the riff; every stamp is consonance-verified, so no
  // clash-fixing pass needs to run after it. Re-register the motif so the
  // tail-trim pass below sees fresh state.
  if (shouldRestoreLockedMotifRiff(params_) && !riff_reference.empty()) {
    restoreMotifRiffFromReference(song_.motif(), song_.vocal(), song_.aux(), riff_reference,
                                  *harmony_context_);
    harmony_context_->clearNotesForTrack(TrackRole::Motif);
    harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);
  }

  // Every motif pitch mutation is complete. Validate the final line against
  // the final accompaniment registry so late rewrites cannot bypass the
  // generation-time collision checks.
  PostProcessor::fixMotifHarmonyClashes(song_.motif(), song_.vocal(), *harmony_context_);
  harmony_context_->clearNotesForTrack(TrackRole::Motif);
  harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);

  // Post-generation pitch rewrites above resolve against the chord at each
  // note's start tick; a long motif note re-pitched there can sustain into a
  // chromatically different chord (deeper than the tail-trim window below).
  // The registry holds durations too, so the passes after this one must see
  // the released tail rather than the sustain it replaced.
  trimSustainsAtDissonantChordChanges(song_.motif(), *harmony_context_);
  harmony_context_->clearNotesForTrack(TrackRole::Motif);
  harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);

  // Bass synchronization and late chord-duration alignment can create a
  // bass/chord overlap after the earlier inter-track pass. Preserve registered
  // structural chord tones, but remove any newly exposed non-structural clash
  // before the final duration-only tail trim.
  PostProcessor::fixInterTrackClashes(song_.chord(), song_.bass(), song_.motif(),
                                      harmony_context_.get());
  harmony_context_->clearNotesForTrack(TrackRole::Chord);
  harmony_context_->registerTrack(song_.chord(), TrackRole::Chord);

  // Collision repair can move a bass anchor away from the active harmony.
  // Restore strong-beat chord tones only after every pitch-mutating
  // accompaniment pass, choosing among all playable consonant voicings.
  anchorBassStrongBeats(song_.bass(), song_.arrangement().sections(), *harmony_context_);
  harmony_context_->clearNotesForTrack(TrackRole::Bass);
  harmony_context_->registerTrack(song_.bass(), TrackRole::Bass);

  // Settle what each track states against itself before the cross-track gate:
  // no pass above is responsible for that pair, and any of them can leave one.
  resolveSameTrackClusters(song_, *harmony_context_);

  // Very last note-mutating step: every pass above can leave a short
  // always-dissonant tail overlap, and a same-onset pair one of them has to
  // give way to. The gate re-registers what it leaves behind, so the context
  // still describes the song after it runs.
  trimClashingNoteTails(song_, *harmony_context_);
  renderVocalBends(song_, params_);
}

void Generator::generate(const GeneratorParams& params) {
  acceptParams(params);

  // Initialize all state.
  initializeGenerationState();

  // Generate all tracks.
  generateAllTracksViaCoordinator();

  // Apply post-processing.
  applyPostProcessingEffects();

  replayable_ = true;
  vocal_first_pending_ = false;
}

// ============================================================================
// Vocal-First Generation API
// ============================================================================

/**
 * @brief Generate only the vocal track without accompaniment.
 *
 * First step of trial-and-error workflow: vocal→evaluate→regenerate→add accompaniment.
 * Skips collision avoidance so vocal uses full creative range.
 */
void Generator::generateVocal(const GeneratorParams& params) {
  acceptParams(params);
  initializeGenerationState();

  // Match full generation's exact planned harmonic timeline before designing
  // the vocal, so its preview remains valid when accompaniment is added.
  const auto& progression = getChordProgression(params_);
  registerPlannedHarmonyTimeline(song_.arrangement(), params_, progression, *harmony_context_);

  // RhythmSync: generate Motif first as coordinate axis
  // Vocal will use the Motif's rhythm pattern for quantization
  if (params_.paradigm == GenerationParadigm::RhythmSync) {
    generateMotif(params_.seed);
  }

  // Generate vocal track with collision avoidance skipped
  // (no other tracks exist yet besides Motif, so collision avoidance is meaningless)
  // BUT we still pass harmony_context_ for chord-aware melody generation
  VocalGenerator vocal_gen;

  // Build FullTrackContext
  std::mt19937 vocal_rng(rng_util::trackStreamSeed(params_.seed, TrackRole::Vocal));
  FullTrackContext ctx = buildBaseContext(vocal_rng);
  ctx.drum_grid = getDrumGrid();

  // RhythmSync: pass Motif as coordinate axis for Vocal generation
  if (params_.paradigm == GenerationParadigm::RhythmSync && !song_.motif().empty()) {
    ctx.motif_track = &song_.motif();
  }

  vocal_gen.generateFullTrack(song_.vocal(), ctx);
  renderVocalBends(song_, params_);

  replayable_ = false;
  vocal_first_pending_ = true;
}

void Generator::regenerateVocal(uint32_t new_seed) {
  regenerateVocalTake(resolveSeed(new_seed), params_.paradigm == GenerationParadigm::RhythmSync);
}

void Generator::regenerateVocalTake(uint32_t seed, bool regenerate_motif) {
  // The take seed drives the tracks generated from here on; the song keeps
  // generation_seed_, which is what its metadata names.
  params_.seed = seed;
  song_.setMelodySeed(seed);
  replayable_ = false;
  vocal_first_pending_ = false;

  // Replace the vocal atomically in both the song and collision registry.
  // registerTrack() is additive, so clearing only the MIDI track would leave
  // the previous take as a permanent phantom collision source.
  harmony_context_->clearNotesForTrack(TrackRole::Vocal);
  song_.clearTrack(TrackRole::Vocal);
  invalidateVocalAnalysisCache();

  if (regenerate_motif) {
    // Every accompaniment track was voiced against the motif axis being replaced,
    // so it goes with it, and the harmony returns to the vocal-first state
    // generateVocal() leaves for generateAccompanimentForVocal().
    song_.setMotifSeed(seed);
    song_.clearTrack(TrackRole::Motif);
    clearAccompanimentTracks();
    harmony_plan_seed_ = seed;
    registerPlannedHarmonyTimeline(song_.arrangement(), params_, getChordProgression(params_),
                                   *harmony_context_);
    generateMotif(seed);
  }

  VocalGenerator vocal_gen;

  // Build FullTrackContext
  std::mt19937 vocal_rng(rng_util::trackStreamSeed(seed, TrackRole::Vocal));
  FullTrackContext ctx = buildBaseContext(vocal_rng);
  ctx.drum_grid = getDrumGrid();

  // RhythmSync: pass Motif as coordinate axis for Vocal generation
  if (params_.paradigm == GenerationParadigm::RhythmSync && !song_.motif().empty()) {
    ctx.motif_track = &song_.motif();
  }

  vocal_gen.generateFullTrack(song_.vocal(), ctx);
  renderVocalBends(song_, params_);
  harmony_context_->registerTrack(song_.vocal(), TrackRole::Vocal);
}

void Generator::regenerateVocal(const VocalConfig& config) { regenerateVocalImpl(config, nullptr); }

void Generator::regenerateVocal(const VocalConfig& config, const SongConfig& updated) {
  regenerateVocalImpl(config, &updated);
}

void Generator::regenerateVocalImpl(const VocalConfig& config, const SongConfig* updated) {
  // Apply vocal configuration to generator params
  if (config.has(VocalConfig::VocalLow)) params_.vocal_low = config.vocal_low;
  if (config.has(VocalConfig::VocalHigh)) params_.vocal_high = config.vocal_high;
  if (config.has(VocalConfig::VocalAttitudeField)) params_.vocal_attitude = config.vocal_attitude;
  if (config.has(VocalConfig::CompositionStyleField))
    params_.composition_style = config.composition_style;

  // Apply vocal style if not Auto
  if (config.has(VocalConfig::VocalStyleField) && config.vocal_style != VocalStylePreset::Auto) {
    params_.vocal_style = config.vocal_style;
    params_.vocal_style_explicit = true;
  }

  // Apply melody template if not Auto
  if (config.has(VocalConfig::MelodyTemplateField) &&
      config.melody_template != MelodyTemplateId::Auto) {
    params_.melody_template = config.melody_template;
  }

  // Apply melodic complexity, hook intensity, and groove
  if (config.has(VocalConfig::MelodicComplexityField))
    params_.melodic_complexity = config.melodic_complexity;
  if (config.has(VocalConfig::HookIntensityField)) {
    params_.hook_intensity = config.hook_intensity;
    params_.hook_intensity_explicit = true;
  }
  if (config.has(VocalConfig::VocalGrooveField)) {
    params_.vocal_groove = config.vocal_groove;
    params_.vocal_groove_explicit = true;
  }

  // Style and complexity are derived from the song's original parameters (or its
  // SongConfig) plus every update so far, never from controls already derived. A
  // seed-only/partial update that never touched them preserves the current controls.
  mergeVocalUpdates(vocal_updates_, config);
  std::optional<GeneratorParams> rebuilt;
  if (updated != nullptr) {
    // An automatic style resolves from the seed the song was generated with, so a new
    // vocal take does not re-roll it.
    SongConfig source = *updated;
    source.seed = generation_seed_;
    rebuilt = ConfigConverter::convert(source);
  } else if (vocal_updates_.has(VocalConfig::VocalStyleField) ||
             vocal_updates_.has(VocalConfig::MelodicComplexityField)) {
    rebuilt = rebuildVocalParams(base_params_, vocal_updates_);
  }
  if (rebuilt) {
    params_.vocal_style = rebuilt->vocal_style;
    params_.vocal_style_explicit = rebuilt->vocal_style_explicit;
    params_.melody_params = rebuilt->melody_params;
    params_.melody_max_leap_override = rebuilt->melody_max_leap_override;
    params_.melody_long_note_ratio_override = rebuilt->melody_long_note_ratio_override;
    params_.melody_syncopation_override = rebuilt->melody_syncopation_override;
    params_.melody_hook_repetition_override = rebuilt->melody_hook_repetition_override;
    params_.melody_chorus_register_shift_override = rebuilt->melody_chorus_register_shift_override;
    params_.syllabic_sub_rate_override = rebuilt->syllabic_sub_rate_override;
    if (isRhythmSyncLeadSetting(params_, resolved_blueprint_id_)) {
      applyRhythmSyncLeadParams(params_);
    }
  }

  // RhythmSync: regenerate Motif unless keep_motif is set
  regenerateVocalTake(resolveSeed(config.seed),
                      params_.paradigm == GenerationParadigm::RhythmSync &&
                          !(config.has(VocalConfig::KeepMotif) && config.keep_motif));
}

/**
 * @brief Generate accompaniment tracks that adapt to existing vocal.
 *
 * Uses VocalAnalysis for bass contrary motion, chord register avoidance, and
 * aux call-and-response patterns. All tracks coordinate to support melody.
 */
void Generator::generateAccompanimentForVocal() {
  clearAccompanimentTracks();

  // clearAccompanimentTracks() resets harmony and re-registers vocal.
  // Delegate to Coordinator with skip_vocal=true.
  // Coordinator handles paradigm-aware ordering, precomputeCandidates,
  // drum_grid, SE/Call context, markTrackGenerated, etc.
  params_.skip_vocal = true;
  generateAllTracksViaCoordinator();

  applyPostProcessingEffects();
  params_.skip_vocal = false;

  // Vocal-first specific: refine a generated vocal against accompaniment
  int adjustments = song_.vocalSupplied() ? 0 : refineVocalForAccompaniment(2);
  if (adjustments > 0) {
    harmony_context_->clearNotesForTrack(TrackRole::Vocal);
    harmony_context_->registerTrack(song_.vocal(), TrackRole::Vocal);
  }
  renderVocalBends(song_, params_);

  // Completing an untouched vocal-first song gives what generate() gives.
  replayable_ = vocal_first_pending_;
  vocal_first_pending_ = false;
}

/**
 * @brief Generate all tracks with vocal-first priority.
 *
 * Implements "melody is king" principle: vocal first (unconstrained),
 * then accompaniment adapts with contrary motion and register avoidance.
 * Finally, refines vocal to resolve any remaining clashes.
 */
void Generator::generateWithVocal(const GeneratorParams& params) {
  // Step 1: Generate vocal freely (no collision avoidance)
  generateVocal(params);

  // Step 2: Generate accompaniment that adapts to vocal
  // Note: generateAccompanimentForVocal() already includes vocal refinement
  generateAccompanimentForVocal();
}

// ============================================================================
// Vocal-First Feedback Loop
// ============================================================================

std::vector<Generator::VocalClash> Generator::detectVocalAccompanimentClashes() const {
  std::vector<VocalClash> clashes;

  const auto& vocal_notes = song_.vocal().notes();
  if (vocal_notes.empty()) {
    return clashes;
  }

  // Tracks to check for clashes
  struct TrackCheck {
    const MidiTrack* track;
    TrackRole role;
  };
  std::vector<TrackCheck> tracks_to_check = {
      {&song_.chord(), TrackRole::Chord}, {&song_.bass(), TrackRole::Bass},
      {&song_.motif(), TrackRole::Motif}, {&song_.arpeggio(), TrackRole::Arpeggio},
      {&song_.aux(), TrackRole::Aux},     {&song_.guitar(), TrackRole::Guitar},
  };

  for (size_t i = 0; i < vocal_notes.size(); ++i) {
    const auto& vocal_note = vocal_notes[i];
    Tick v_start = vocal_note.start_tick;
    Tick v_end = v_start + vocal_note.duration;
    uint8_t v_pitch = vocal_note.note;

    // Get previous note pitch for melodic continuity
    uint8_t prev_pitch = (i > 0) ? vocal_notes[i - 1].note : v_pitch;

    bool found_clash = false;
    for (const auto& tc : tracks_to_check) {
      if (found_clash) break;  // One clash per vocal note is enough
      if (tc.track->notes().empty()) continue;

      for (const auto& acc_note : tc.track->notes()) {
        Tick a_start = acc_note.start_tick;
        Tick a_end = a_start + acc_note.duration;
        uint8_t a_pitch = acc_note.note;

        // Check for overlap in time
        if (v_start >= a_end || a_start >= v_end) {
          continue;  // No overlap
        }

        // The pair verdict the candidate search below answers with, so a pitch
        // is moved only for a clash the replacement is chosen to avoid.
        int actual_interval = std::abs(static_cast<int>(v_pitch) - static_cast<int>(a_pitch));
        Tick overlap_start = std::max(v_start, a_start);
        Tick overlap_duration = std::min(v_end, a_end) - overlap_start;
        // An onset the rhythm grid plays ahead of the vocal's release is the feel, not a pair.
        const bool grid_made_overlap =
            a_start > v_start && a_start >= drums::rhythmSectionTick(song_.arrangement().sections(),
                                                                     params_, song_.bpm(), v_end);
        bool is_dissonant =
            !grid_made_overlap &&
            !isToleratedMelodicTension(actual_interval, overlap_duration, v_pitch, a_pitch,
                                       overlap_start, TrackRole::Vocal, tc.role) &&
            isClashingPair(v_pitch, TrackRole::Vocal, a_pitch, tc.role, harmony_context_.get(),
                           overlap_start, overlap_start);

        if (is_dissonant) {
          // Find a safe pitch using getSafePitchCandidates
          auto candidates =
              getSafePitchCandidates(*harmony_context_, v_pitch, v_start, vocal_note.duration,
                                     TrackRole::Vocal, params_.vocal_low, params_.vocal_high);
          // A unison passes every interval rule, so it is the escape a resolver
          // reaches for; a vocal doubled by the accompaniment disappears into it.
          const auto sounding =
              harmony_context_->getSoundingPitches(v_start, v_end, TrackRole::Vocal);
          candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                          [&](const PitchCandidate& c) {
                                            return std::find(sounding.begin(), sounding.end(),
                                                             c.pitch) != sounding.end();
                                          }),
                           candidates.end());

          // Select best candidate with musical intent (prefer small intervals for melodic
          // continuity)
          uint8_t safe_pitch = v_pitch;
          if (!candidates.empty()) {
            PitchSelectionHints hints;
            hints.prev_pitch = static_cast<int8_t>(prev_pitch);
            hints.note_duration = vocal_note.duration;
            hints.tessitura_center = (params_.vocal_low + params_.vocal_high) / 2;
            safe_pitch = selectBestCandidate(candidates, v_pitch, hints);
          }

          VocalClash clash;
          clash.tick = v_start;
          clash.vocal_pitch = v_pitch;
          clash.clashing_pitch = a_pitch;
          clash.clashing_track = tc.role;
          clash.suggested_pitch = safe_pitch;
          clashes.push_back(clash);
          found_clash = true;
          break;
        }
      }
    }
  }

  return clashes;
}

bool Generator::adjustVocalPitchAt(Tick tick, uint8_t new_pitch) {
  auto& notes = song_.vocal().notes();
  for (auto& note : notes) {
    if (note.start_tick == tick) {
      if (note.note != new_pitch) {
        // Record transformation if provenance is enabled
#ifdef MIDISKETCH_NOTE_PROVENANCE
        note.addTransformStep(TransformStepType::CollisionAvoid, note.note, new_pitch, 0, 0);
        note.prov_original_pitch = note.note;
#endif
        note.note = new_pitch;
        return true;
      }
      return false;  // Already correct
    }
  }
  return false;  // Note not found
}

int Generator::refineVocalForAccompaniment(int max_iterations) {
  int total_adjustments = 0;

  for (int iter = 0; iter < max_iterations; ++iter) {
    auto clashes = detectVocalAccompanimentClashes();
    if (clashes.empty()) {
      break;  // No more clashes
    }

    int iter_adjustments = 0;
    for (const auto& clash : clashes) {
      // Only adjust if suggested pitch is different
      if (clash.suggested_pitch != clash.vocal_pitch) {
        if (adjustVocalPitchAt(clash.tick, clash.suggested_pitch)) {
          iter_adjustments++;
        }
      }
    }

    total_adjustments += iter_adjustments;

    if (iter_adjustments == 0) {
      break;  // No progress, stop iterating
    }

    // Warn if we're hitting iteration limit with remaining clashes
    if (iter == max_iterations - 1 && !clashes.empty()) {
      warnings_.push_back("Vocal refinement reached max iterations with " +
                          std::to_string(clashes.size()) + " remaining clashes");
    }
  }

  return total_adjustments;
}

void Generator::regenerateAccompaniment(uint32_t new_seed) {
  AccompanimentConfig config;
  config.seed = new_seed;
  // Use current params_ values as defaults
  config.drums_enabled = params_.drums_enabled;
  config.arpeggio_enabled = params_.arpeggio_enabled;
  config.guitar_enabled = params_.guitar_enabled;
  config.arpeggio_pattern = static_cast<uint8_t>(params_.arpeggio.pattern);
  config.arpeggio_speed = static_cast<uint8_t>(params_.arpeggio.speed);
  config.arpeggio_octave_range = params_.arpeggio.octave_range;
  config.arpeggio_gate =
      params_.arpeggio.gate < 0.0f ? 255 : static_cast<uint8_t>(params_.arpeggio.gate * 100);
  config.arpeggio_sync_chord = params_.arpeggio.sync_chord;
  config.chord_ext_sus = params_.chord_extension.enable_sus;
  config.chord_ext_7th = params_.chord_extension.enable_7th;
  config.chord_ext_9th = params_.chord_extension.enable_9th;
  config.chord_ext_tritone_sub = params_.chord_extension.tritone_sub;
  config.chord_ext_sus_prob = params_.chord_extension.sus_probability;
  config.chord_ext_7th_prob = params_.chord_extension.seventh_probability;
  config.chord_ext_9th_prob = params_.chord_extension.ninth_probability;
  config.chord_ext_tritone_sub_prob = params_.chord_extension.tritone_sub_probability;
  config.humanize = params_.humanize;
  config.humanize_timing = params_.humanize_timing;
  config.humanize_velocity = params_.humanize_velocity;
  config.se_enabled = params_.se_enabled;
  config.call_enabled = params_.call_enabled;
  config.call_density = static_cast<uint8_t>(params_.call_density);
  config.intro_chant = static_cast<uint8_t>(params_.intro_chant);
  config.mix_pattern = static_cast<uint8_t>(params_.mix_pattern);
  config.call_notes_enabled = params_.call_notes_enabled;

  regenerateAccompaniment(config);
}

void Generator::regenerateAccompaniment(const AccompanimentConfig& config) {
  applyAccompanimentConfig(config);

  // Resolve the auto seed once and propagate it to the shared generation
  // parameters, which seed the accompaniment tracks; the harmony stays planned
  // under harmony_plan_seed_.
  uint32_t seed = resolveSeed(config.seed);
  params_.seed = seed;
  vocal_first_pending_ = false;

  clearAccompanimentTracks();
  generateAccompanimentForVocal();
}

void Generator::generateAccompanimentForVocal(const AccompanimentConfig& config) {
  applyAccompanimentConfig(config);

  // Keep the same contract as regenerateAccompaniment(): seed 0 means a new
  // automatic seed.
  uint32_t seed = resolveSeed(config.seed);
  params_.seed = seed;
  vocal_first_pending_ = false;

  generateAccompanimentForVocal();
}

bool Generator::setMelody(const MelodyData& melody) {
  std::vector<NoteEvent> internal = melody.notes;
  if (!toInternalPitches(internal)) return false;
  replayable_ = false;
  vocal_first_pending_ = false;
  song_.setMelodySeed(melody.seed);
  harmony_context_->clearNotesForTrack(TrackRole::Vocal);
  harmony_context_->clearNotesForTrack(TrackRole::Aux);
  song_.clearTrack(TrackRole::Vocal);
  song_.clearTrack(TrackRole::Aux);
  invalidateVocalAnalysisCache();
  for (const auto& note : internal) {
    song_.vocal().addNote(note);
  }
  song_.markVocalSupplied();
  harmony_context_->registerTrack(song_.vocal(), TrackRole::Vocal);
  generateAux();  // Regenerate aux based on restored vocal
  return true;
}

void Generator::toSoundingPitches(std::vector<NoteEvent>& notes) const {
  for (auto& note : notes) {
    note.note = transposeAndModulate(note.note, params_.key, song_.modulationAt(note.start_tick));
  }
}

bool Generator::toInternalPitches(std::vector<NoteEvent>& notes) const {
  std::vector<NoteEvent> internal = notes;
  for (auto& note : internal) {
    if (!internalPitchOf(note.note, params_.key, song_.modulationAt(note.start_tick), note.note)) {
      return false;
    }
  }
  notes = std::move(internal);
  return true;
}

bool Generator::setVocalNotes(const GeneratorParams& params, const std::vector<NoteEvent>& notes) {
  acceptParams(params);
  initializeGenerationState();
  replayable_ = false;
  vocal_first_pending_ = false;

  // The modulation point is planned above, so this is the first moment the
  // supplied pitches can be read in the internal key.
  std::vector<NoteEvent> internal = notes;
  if (!toInternalPitches(internal)) return false;

  // The supplied vocal belongs to the plan generateVocal() would have written it
  // against, and the motif below is voiced against it as generateVocal()'s is.
  registerPlannedHarmonyTimeline(song_.arrangement(), params_, getChordProgression(params_),
                                 *harmony_context_);

  // RhythmSync: generate Motif first as coordinate axis
  // Motif must exist before vocal notes are set so accompaniment can reference it
  if (params_.paradigm == GenerationParadigm::RhythmSync) {
    generateMotif(params_.seed);
  }

  // Set custom vocal notes
  for (const auto& note : internal) {
    song_.vocal().addNote(note);
  }
  song_.markVocalSupplied();

  // Register vocal notes with harmony context for accompaniment coordination
  harmony_context_->registerTrack(song_.vocal(), TrackRole::Vocal);
  return true;
}

FullTrackContext Generator::buildBaseContext(std::mt19937& track_rng) {
  FullTrackContext ctx;
  ctx.song = &song_;
  ctx.params = &params_;
  ctx.rng = &track_rng;
  ctx.harmony = harmony_context_.get();
  ctx.chord_progression = &getChordProgression(params_);
  return ctx;
}

void Generator::resolveArpeggioChordClashes() {
  // Delegate to CollisionResolver
  CollisionResolver::resolveArpeggioChordClashes(song_.arpeggio(), song_.chord(),
                                                 *harmony_context_);
}

void Generator::generateAux() {
  // RAII guard ensures aux is registered when this scope ends
  TrackRegistrationGuard guard(*harmony_context_, song_.aux(), TrackRole::Aux);

  // Use AuxGenerator for track generation
  AuxGenerator aux_gen;

  // Build FullTrackContext
  std::mt19937 aux_rng(rng_util::trackStreamSeed(params_.seed, TrackRole::Aux));
  FullTrackContext ctx = buildBaseContext(aux_rng);

  aux_gen.generateFullTrack(song_.aux(), ctx);
}

void Generator::calculateModulation() {
  if (params_.modulation_timing == ModulationTiming::EachChorus) {
    warnings_.push_back(
        "EachChorus modulation currently falls back to a single final-chorus modulation.");
  }
  // Use ModulationCalculator for modulation calculation
  auto result = ModulationCalculator::plan(params_, song_.arrangement().sections());

  song_.setModulation(result.tick, result.amount);
}

void Generator::planTempoMap() {
  const auto& sections = song_.arrangement().sections();

  // Find the last Outro section with at least 2 bars
  const Section* outro = nullptr;
  for (auto it = sections.rbegin(); it != sections.rend(); ++it) {
    if (it->type == SectionType::Outro && it->bars >= 2) {
      outro = &(*it);
      break;
    }
  }
  if (!outro) return;

  // Skip ritardando for dramatic exit patterns (FinalHit, CutOff)
  if (outro->exit_pattern == ExitPattern::FinalHit || outro->exit_pattern == ExitPattern::CutOff) {
    return;
  }

  // Determine ritardando intensity from blueprint
  float amount = blueprint_ ? blueprint_->constraints.ritardando_amount : 0.3f;
  if (amount <= 0.0f) return;

  // Scale down for high BPM (above 120, the perceptual effect is already stronger)
  uint16_t bpm = params_.bpm;
  if (bpm > 120) {
    amount *= 120.0f / static_cast<float>(bpm);
  }

  // Generate half-bar tempo steps over the last 2-4 bars of the outro
  int rit_bars = std::min(static_cast<int>(outro->bars), 4);
  Tick rit_start = outro->endTick() - static_cast<Tick>(rit_bars) * TICKS_PER_BAR;
  int step_count = rit_bars * 2;  // half-bar steps

  std::vector<TempoEvent> tempo_map;
  tempo_map.reserve(static_cast<size_t>(step_count));

  for (int i = 0; i < step_count; ++i) {
    float progress = static_cast<float>(i + 1) / static_cast<float>(step_count);
    auto step_bpm = static_cast<uint16_t>(static_cast<float>(bpm) / (1.0f + progress * amount));
    Tick step_tick = rit_start + static_cast<Tick>(i) * (TICKS_PER_BAR / 2);
    tempo_map.push_back({step_tick, step_bpm});
  }

  song_.setTempoMap(tempo_map);
}

void Generator::generateMotif(uint32_t seed) {
  // Use MotifGenerator for track generation
  MotifGenerator motif_gen;

  // Build FullTrackContext
  std::mt19937 motif_rng(rng_util::trackStreamSeed(seed, TrackRole::Motif));
  FullTrackContext ctx = buildBaseContext(motif_rng);

  // Same precedence as Coordinator::buildFullTrackContext: RhythmSync takes the
  // config-based register context (the motif comes before the vocal there);
  // otherwise the motif answers whatever vocal already exists.
  MotifContext motif_ctx;
  if (params_.paradigm == GenerationParadigm::RhythmSync) {
    if (!params_.rhythm_sync_motif_ctx.has_value()) {
      params_.rhythm_sync_motif_ctx = buildRhythmSyncMotifContext(params_);
    }
    ctx.vocal_ctx = &params_.rhythm_sync_motif_ctx.value();
  } else if (!song_.vocal().notes().empty()) {
    if (const VocalAnalysis* va = getCachedVocalAnalysis()) {
      motif_ctx = buildVocalMotifContext(song_, *va);
      ctx.vocal_ctx = &motif_ctx;
    }
  }

  motif_gen.generateFullTrack(song_.motif(), ctx);

  // Register Motif immediately after generation so Vocal can avoid Motif notes
  // (Previously used RAII guard which only registered on scope exit)
  harmony_context_->registerTrack(song_.motif(), TrackRole::Motif);
}

void Generator::regenerateMotif(uint32_t new_seed) {
  uint32_t seed = resolveSeed(new_seed);
  song_.setMotifSeed(seed);
  song_.clearTrack(TrackRole::Motif);
  replayable_ = false;
  vocal_first_pending_ = false;
  generateMotif(seed);
  // Note: BackgroundMotif no longer generates Vocal (BGM-only mode)
}

MotifData Generator::getMotif() const { return {song_.motifSeed(), song_.motifPattern()}; }

void Generator::setMotif(const MotifData& motif) {
  replayable_ = false;
  vocal_first_pending_ = false;
  song_.setMotifSeed(motif.seed);
  song_.setMotifPattern(motif.pattern);
  rebuildMotifFromPattern();
}

void Generator::rebuildMotifFromPattern() {
  song_.clearTrack(TrackRole::Motif);

  const auto& pattern = song_.motifPattern();
  if (pattern.empty()) return;

  const MotifParams& motif_params = params_.motif;
  Tick motif_length = motif_detail::motifCycleLengthOf(pattern, motif_params.length);

  const auto& sections = song_.arrangement().sections();

  for (const auto& section : sections) {
    Tick section_end = section.endTick();
    bool is_chorus = (section.type == SectionType::Chorus);
    bool add_octave = is_chorus && motif_params.octave_layering_chorus;

    for (Tick pos = section.start_tick; pos < section_end; pos += motif_length) {
      for (const auto& note : pattern) {
        Tick absolute_tick = pos + note.start_tick;
        if (absolute_tick >= section_end) continue;

        // Check collision safety before placing motif note
        uint8_t safe_pitch = note.note;
        if (!harmony_context_->isConsonantWithOtherTracks(note.note, absolute_tick, note.duration,
                                                          TrackRole::Motif)) {
          auto candidates = getSafePitchCandidates(*harmony_context_, note.note, absolute_tick,
                                                   note.duration, TrackRole::Motif, 36, 96);
          if (!candidates.empty()) {
            safe_pitch = candidates[0].pitch;
          }
        }
        auto motif_note =
            createNoteWithoutHarmony(absolute_tick, note.duration, safe_pitch, note.velocity);
#ifdef MIDISKETCH_NOTE_PROVENANCE
        motif_note.prov_source = static_cast<uint8_t>(NoteSource::Motif);
        motif_note.prov_chord_degree = harmony_context_->getChordDegreeAt(absolute_tick);
        motif_note.prov_lookup_tick = absolute_tick;
        motif_note.prov_original_pitch = note.note;
        if (safe_pitch != note.note) {
          motif_note.addTransformStep(TransformStepType::CollisionAvoid, note.note, safe_pitch, 0,
                                      0);
        }
#endif
        song_.motif().addNote(motif_note);

        if (add_octave) {
          uint8_t octave_pitch = safe_pitch + 12;
          if (octave_pitch <= 108 &&
              harmony_context_->isConsonantWithOtherTracks(octave_pitch, absolute_tick,
                                                           note.duration, TrackRole::Motif)) {
            uint8_t octave_vel = static_cast<uint8_t>(note.velocity * 0.85);
            auto octave_note =
                createNoteWithoutHarmony(absolute_tick, note.duration, octave_pitch, octave_vel);
#ifdef MIDISKETCH_NOTE_PROVENANCE
            octave_note.prov_source = static_cast<uint8_t>(NoteSource::Motif);
            octave_note.prov_chord_degree = harmony_context_->getChordDegreeAt(absolute_tick);
            octave_note.prov_lookup_tick = absolute_tick;
            octave_note.prov_original_pitch = octave_pitch;
#endif
            song_.motif().addNote(octave_note);
          }
        }
      }
    }
  }
}

// ============================================================================
// Layer Schedule Methods
// ============================================================================

namespace {

/// @brief Check if a note should be removed based on layer schedule.
/// @param note Note to check
/// @param section Section the schedule belongs to
/// @param role Track the note belongs to
/// @param paradigm Generation paradigm
/// @return true if the note should be removed (track silenced at this bar)
bool shouldRemoveNoteForLayerSchedule(const NoteEvent& note, const Section& section, TrackRole role,
                                      GenerationParadigm paradigm) {
  // Only process notes within this section
  if (note.start_tick < section.start_tick || note.start_tick >= section.endTick()) {
    return false;
  }

  // Calculate which bar this note falls in (0-based)
  uint8_t bar_offset = static_cast<uint8_t>(tickToBar(note.start_tick - section.start_tick));
  return layerScheduleSilences(section, bar_offset, role, paradigm);
}

void deduplicatePitchOnsets(MidiTrack& track) {
  auto& notes = track.notes();
  if (notes.size() < 2) {
    return;
  }

  std::stable_sort(notes.begin(), notes.end(), [](const NoteEvent& a, const NoteEvent& b) {
    if (a.start_tick != b.start_tick) return a.start_tick < b.start_tick;
    if (a.note != b.note) return a.note < b.note;
    if (a.velocity != b.velocity) return a.velocity > b.velocity;
    return a.duration > b.duration;
  });

  notes.erase(std::unique(notes.begin(), notes.end(),
                          [](const NoteEvent& a, const NoteEvent& b) {
                            return a.start_tick == b.start_tick && a.note == b.note;
                          }),
              notes.end());
}

// Trim bass tails that bleed past a chord boundary into a dissonant
// relationship with the next chord. Notes are placed boundary-aligned at
// generation time (and ClipIfUnsafe handles large crossings), but timing
// humanization can shift an approach note so its tail crosses the barline by
// a fraction of an 8th — under createNote's passing-tone threshold yet still
// counted by the dissonance analyzer (observed: bass F ending 24 ticks into
// a C-chord section against the motif's E across many RhythmLock configs).
void trimBassBoundaryOverhangs(MidiTrack& bass, const IHarmonyContext& harmony) {
  constexpr Tick kMaxOverhang = TICK_EIGHTH;  // larger crossings were already
                                              // evaluated at creation time
  for (auto& note : bass.notes()) {
    ChordBoundaryInfo info =
        harmony.analyzeChordBoundary(note.note, note.start_tick, note.duration);
    if (info.boundary_tick == 0 || info.overlap_ticks == 0) continue;
    if (info.overlap_ticks > kMaxOverhang) continue;
    if (info.safety != CrossBoundarySafety::NonChordTone &&
        info.safety != CrossBoundarySafety::AvoidNote) {
      continue;
    }
    if (info.safe_duration == 0 || info.safe_duration >= note.duration) continue;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    note.addTransformStep(TransformStepType::ChordBoundaryClip, note.note, note.note, 0, 0);
#endif
    note.duration = info.safe_duration;
  }
}

}  // namespace

void Generator::applyLayerSchedule() {
  const auto& sections = song_.arrangement().sections();

  for (const auto& section : sections) {
    if (!section.hasLayerSchedule()) {
      continue;
    }

    // Which tracks the schedule removes is layerScheduleSilences' answer.
    for (uint8_t idx = 0; idx < kTrackCount; ++idx) {
      const auto role = static_cast<TrackRole>(idx);
      auto& notes = song_.track(role).notes();
      notes.erase(std::remove_if(notes.begin(), notes.end(),
                                 [&](const NoteEvent& note) {
                                   return shouldRemoveNoteForLayerSchedule(note, section, role,
                                                                           params_.paradigm);
                                 }),
                  notes.end());
    }
  }
}

// ============================================================================
// RhythmSync Methods
// ============================================================================

void Generator::computeDrumGrid() {
  // Pre-compute drum grid for RhythmSync paradigm
  // This sets up the 16th note quantization resolution
  // Does NOT generate any drum notes - just the grid for vocal to follow
  DrumGrid grid;
  grid.grid_resolution = TICK_SIXTEENTH;  // 120 ticks (16th note)
  drum_grid_ = grid;
}

}  // namespace midisketch
