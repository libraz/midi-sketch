/**
 * @file coordinator.cpp
 * @brief Implementation of Coordinator.
 */

#include "core/coordinator.h"

#include <chrono>
#include <optional>

#include "core/chord.h"
#include "core/chord_extension_planner.h"
#include "core/chord_utils.h"
#include "core/harmony_coordinator.h"
#include "core/harmony_timeline_planner.h"
#include "core/i_chord_lookup.h"
#include "core/midi_track.h"
#include "core/note_creator.h"
#include "core/note_source.h"
#include "core/pitch_utils.h"
#include "core/preset_data.h"
#include "core/rng_util.h"
#include "core/secondary_dominant_planner.h"
#include "core/section_utils.h"
#include "core/song.h"
#include "core/structure.h"
#include "core/timing_constants.h"
#include "track/accompaniment_ceiling.h"
#include "track/chord/voice_leading.h"
#include "track/drums.h"
#include "track/generators/arpeggio.h"
#include "track/generators/aux.h"
#include "track/generators/bass.h"
#include "track/generators/chord.h"
#include "track/generators/drums.h"
#include "track/generators/guitar.h"
#include "track/generators/motif.h"
#include "track/generators/se.h"
#include "track/generators/vocal.h"
#include "track/vocal/vocal_analysis.h"

namespace midisketch {

Coordinator::Coordinator() : harmony_(std::make_unique<HarmonyCoordinator>()) {}

Coordinator::~Coordinator() = default;

// ============================================================================
// Initialization
// ============================================================================

void Coordinator::initialize(const GeneratorParams& params) {
  params_ = params;
  warnings_.clear();

  // Resolve seed
  uint32_t seed = params.seed;
  if (seed == 0) {
    seed = static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count());
  }
  // Harmony planning and every track derive their streams from params_.seed.
  // Keep the resolved value here so direct Coordinator users do not collapse
  // every auto-seeded song onto the same salt-only sequence.
  params_.seed = seed;

  // Initialize blueprint
  initializeBlueprint();

  resolveBpm();

  // Initialize priorities based on paradigm
  initializePriorities();

  // Build arrangement
  buildArrangement();

  // Initialize harmony coordinator
  const auto& progression = midisketch::getChordProgression(params_);
  harmony_->initialize(arrangement_, progression, params.mood);

  registerPlannedHarmonyTimeline(arrangement_, params_, progression, *harmony_);

  // Set track priorities in harmony coordinator
  auto* harmony_coord = dynamic_cast<HarmonyCoordinator*>(harmony_.get());
  if (harmony_coord) {
    for (const auto& [role, priority] : priorities_) {
      harmony_coord->setTrackPriority(role, priority);
    }
  }

  // Register track generators
  registerTrackGenerators();

  // Initialize drum grid for RhythmSync paradigm
  if (paradigm_ == GenerationParadigm::RhythmSync) {
    drum_grid_.grid_resolution = TICK_SIXTEENTH;  // 16th note grid (120 ticks)
  } else {
    drum_grid_.grid_resolution = 0;  // No grid for other paradigms
  }
}

void Coordinator::initialize(const GeneratorParams& params, const Arrangement& arrangement,
                             IHarmonyCoordinator* harmony) {
  params_ = params;
  warnings_.clear();

  // Use blueprint already resolved by Generator (stored in params_.blueprint_ref).
  // This avoids re-selecting the blueprint, which Generator has already done
  // including drums_required enforcement and addictive_mode application.
  if (params.blueprint_ref != nullptr) {
    blueprint_ = params.blueprint_ref;
    // The reference itself names a table entry, so the running blueprint's id is
    // recoverable even when the caller left params.blueprint_id unresolved.
    // Reporting 0 here would make every consumer of getBlueprintId() see
    // Traditional regardless of what is actually being generated.
    blueprint_id_ = params.blueprint_id;
    for (uint8_t i = 0; i < getProductionBlueprintCount(); ++i) {
      if (&getProductionBlueprint(i) == blueprint_) {
        blueprint_id_ = i;
        break;
      }
    }
    paradigm_ = params.paradigm;
    riff_policy_ = params.riff_policy;
  } else {
    // Standalone mode: select blueprint from scratch
    initializeBlueprint();
  }

  // BPM from params is already resolved by Generator; resolving it again is a no-op.
  resolveBpm();

  // Initialize priorities based on paradigm
  initializePriorities();

  // Use external arrangement (already built by Generator with density progression, etc.)
  arrangement_ = arrangement;

  // Use external harmony coordinator (shared with Generator)
  external_harmony_ = harmony;

  // Pre-register the same harmony timeline as full generation.
  //
  // Contract: the supplied harmony coordinator's chord tracker must NOT already
  // contain secondary-dominant splits. registerSecondaryDominant() mutates the
  // chord list by splitting chords (see ChordProgressionTracker), so a second
  // pass on the same tracker corrupts the progression. Note that clearNotes()
  // resets only the collision detector, NOT the chord tracker; callers that
  // pre-register secondary dominants on the same harmony (e.g. the vocal-first
  // generateVocal path) must reset the chord tracker before this overload runs.
  // The standard full-generation path re-initializes the tracker in
  // initializeGenerationState(), so it is registered exactly once.
  const auto& progression = midisketch::getChordProgression(params_);
  registerPlannedHarmonyTimeline(arrangement_, params_, progression, *harmony);

  // Set track priorities in external harmony coordinator
  auto* harmony_coord = dynamic_cast<HarmonyCoordinator*>(harmony);
  if (harmony_coord) {
    for (const auto& [role, priority] : priorities_) {
      harmony_coord->setTrackPriority(role, priority);
    }
  }

  // Register track generators
  registerTrackGenerators();

  // Initialize drum grid for RhythmSync paradigm
  if (paradigm_ == GenerationParadigm::RhythmSync) {
    drum_grid_.grid_resolution = TICK_SIXTEENTH;  // 16th note grid (120 ticks)
  } else {
    drum_grid_.grid_resolution = 0;  // No grid for other paradigms
  }
}

ValidationResult Coordinator::validateParams() const {
  ValidationResult result;

  // Validate vocal range
  if (params_.vocal_low > params_.vocal_high) {
    result.addWarning("vocal_low > vocal_high, will be swapped");
  }
  if (params_.vocal_low < 36 || params_.vocal_high > 96) {
    result.addWarning("Vocal range extends beyond typical range (C2-C7)");
  }

  // Validate BPM against the resolved blueprint's declared tempo identity.
  if (blueprint_ && blueprint_->tempo_min > 0 && blueprint_->tempo_max > 0 &&
      (bpm_ < blueprint_->tempo_min || bpm_ > blueprint_->tempo_max)) {
    result.addWarning(std::string(blueprint_->name) + " works best at " +
                      std::to_string(blueprint_->tempo_min) + "-" +
                      std::to_string(blueprint_->tempo_max) + " BPM");
  }

  // Validate chord progression
  if (params_.chord_id >= CHORD_COUNT) {
    result.addError("Invalid chord progression ID (must be 0-" +
                    std::to_string(static_cast<int>(CHORD_COUNT - 1)) + ")");
  }

  // Validate blueprint
  const uint8_t blueprint_count = getProductionBlueprintCount();
  if (params_.blueprint_id != 255 && params_.blueprint_id >= blueprint_count) {
    result.addError("Invalid blueprint ID (must be 0-" +
                    std::to_string(static_cast<int>(blueprint_count - 1)) + " or 255 for random)");
  }

  return result;
}

// ============================================================================
// Song Structure Accessors
// ============================================================================

const ChordProgression& Coordinator::getChordProgression() const {
  return midisketch::getChordProgression(params_);
}

// ============================================================================
// Generation Control
// ============================================================================

std::vector<TrackRole> Coordinator::getGenerationOrder() const {
  std::vector<TrackRole> order;

  switch (paradigm_) {
    case GenerationParadigm::RhythmSync:
      // Motif first as coordinate axis
      order = {TrackRole::Motif,    TrackRole::Vocal, TrackRole::Aux,
               TrackRole::Bass,     TrackRole::Chord, TrackRole::Guitar,
               TrackRole::Arpeggio, TrackRole::Drums, TrackRole::SE};
      break;

    case GenerationParadigm::MelodyDriven:
      // Vocal first, Motif before Bass to enable Bass/Motif collision avoidance
      order = {TrackRole::Vocal,    TrackRole::Aux,   TrackRole::Motif,
               TrackRole::Bass,     TrackRole::Chord, TrackRole::Guitar,
               TrackRole::Arpeggio, TrackRole::Drums, TrackRole::SE};
      break;

    case GenerationParadigm::Traditional:
    default:
      // Vocal first, standard order
      order = {TrackRole::Vocal,    TrackRole::Aux,   TrackRole::Motif,
               TrackRole::Bass,     TrackRole::Chord, TrackRole::Guitar,
               TrackRole::Arpeggio, TrackRole::Drums, TrackRole::SE};
      break;
  }

  return order;
}

TrackPriority Coordinator::getTrackPriority(TrackRole role) const {
  auto it = priorities_.find(role);
  if (it != priorities_.end()) {
    return it->second;
  }
  return TrackPriority::Medium;
}

bool Coordinator::isRhythmLockActive() const {
  if (paradigm_ != GenerationParadigm::RhythmSync) {
    return false;
  }

  return isRiffLocked();
}

bool Coordinator::isRiffLocked() const { return isLockedRiffPolicy(riff_policy_); }

TrackMask Coordinator::generatedTracks(const Song& song) const {
  TrackMask generated = TrackMask::None;
  for (uint8_t index = 0; index < kTrackCount; ++index) {
    const auto role = static_cast<TrackRole>(index);
    if (!shouldSkipTrack(role, song) || !song.track(role).notes().empty()) {
      generated = generated | trackRoleToMask(role);
    }
  }
  return generated;
}

void Coordinator::deriveSectionDensities(const Song& song) {
  if (blueprint_ == nullptr || blueprint_->section_flow == nullptr) return;
  // Only sections of a type the flow has slots for took their densities from a slot mask.
  auto from_slot = [this](SectionType type) {
    for (uint8_t i = 0; i < blueprint_->section_count; ++i) {
      if (blueprint_->section_flow[i].type == type) return true;
    }
    return false;
  };
  const TrackMask generated = generatedTracks(song);
  std::vector<Section> sections = arrangement_.sections();
  for (auto& section : sections) {
    if (!from_slot(section.type)) continue;
    section.vocal_density = trackMaskToVocalDensity(section.track_mask & generated);
    section.backing_density = trackMaskToBackingDensity(section.track_mask & generated);
  }
  arrangement_ = Arrangement(sections);
}

FullTrackContext Coordinator::buildFullTrackContext(TrackRole role, Song& song, std::mt19937& rng,
                                                    IHarmonyCoordinator& harmony) {
  FullTrackContext ctx;
  ctx.song = &song;
  ctx.params = &params_;
  ctx.rng = &rng;
  ctx.harmony = &harmony;
  ctx.chord_progression = &midisketch::getChordProgression(params_);

  // Drum grid (RhythmSync quantization axis; Vocal/Bass align to it).
  if (drum_grid_.grid_resolution > 0) {
    ctx.drum_grid = &drum_grid_;
  }

  // Vocal analysis (Bass/Chord/Drums adapt their register to the vocal).
  // Cached in vocal_analysis_; computed lazily either from a pre-generated
  // vocal (skip_vocal workflow) or from the just-generated vocal track during
  // generateAllTracks(). For regenerateTrack() of a non-vocal track, the vocal
  // already exists in the song, so recompute if the cache is empty.
  if (!vocal_analysis_ && role != TrackRole::Vocal && !song.vocal().notes().empty()) {
    vocal_analysis_ = std::make_unique<VocalAnalysis>(analyzeVocal(song.vocal()));
  }
  if (vocal_analysis_) {
    ctx.vocal_analysis = vocal_analysis_.get();
  }

  // Kick pattern cache for Bass-Kick groove sync. Computed lazily on first
  // Bass request (matches Generator::generateBass() behavior).
  if (role == TrackRole::Bass) {
    ctx.generated_tracks = generatedTracks(song);
    if (!kick_cache_) {
      kick_cache_ = computeKickPattern(arrangement_.sections(), params_.mood);
    }
    ctx.kick_cache = &kick_cache_.value();
  }

  // SE/Call context.
  if (role == TrackRole::SE) {
    ctx.call_enabled = params_.call_enabled;
    ctx.call_notes_enabled = params_.call_notes_enabled;
    ctx.intro_chant = static_cast<uint8_t>(params_.intro_chant);
    ctx.mix_pattern = static_cast<uint8_t>(params_.mix_pattern);
    ctx.call_density = static_cast<uint8_t>(params_.call_density);
  }

  // RhythmSync: Vocal uses Motif's rhythm pattern as coordinate axis.
  if (role == TrackRole::Vocal && paradigm_ == GenerationParadigm::RhythmSync) {
    const MidiTrack& motif = song.motif();
    if (!motif.empty()) {
      ctx.motif_track = &motif;
    }
  }

  // RhythmSync motif context for register separation.
  if (role == TrackRole::Motif && params_.rhythm_sync_motif_ctx.has_value()) {
    ctx.vocal_ctx = &params_.rhythm_sync_motif_ctx.value();
  }

  // Otherwise the motif answers the vocal that already exists: the same context
  // Generator::generateMotif builds, so every entry point voices it alike.
  if (role == TrackRole::Motif && !ctx.vocal_ctx && vocal_analysis_ &&
      !song.vocal().notes().empty()) {
    motif_vocal_ctx_ = buildVocalMotifContext(song, *vocal_analysis_);
    ctx.vocal_ctx = &motif_vocal_ctx_.value();
  }

  return ctx;
}

void Coordinator::generateAllTracks(Song& song) {
  // Set up song arrangement and metadata
  deriveSectionDensities(song);
  song.setArrangement(arrangement_);
  song.setBpm(bpm_);

  // Get the active harmony coordinator (use external if set)
  IHarmonyCoordinator& harmony = getActiveHarmony();

  // Set up RhythmSync motif context for register separation
  if (paradigm_ == GenerationParadigm::RhythmSync && !params_.rhythm_sync_motif_ctx.has_value()) {
    params_.rhythm_sync_motif_ctx = buildRhythmSyncMotifContext(params_);
  }

  // Get generation order
  std::vector<TrackRole> order = getGenerationOrder();

  // Pre-compute candidates for each track before generation
  auto* harmony_coord = dynamic_cast<HarmonyCoordinator*>(&harmony);

  // Reset per-run caches (this Coordinator instance may be reused across runs).
  // vocal_analysis_ caches the vocal contour for Bass/Chord/Drums register
  // avoidance; kick_cache_ caches predicted kick positions for Bass-Kick sync.
  vocal_analysis_.reset();
  kick_cache_.reset();

  // If vocal is pre-generated (vocal-first workflow), register and cache analysis
  if (params_.skip_vocal && !song.vocal().notes().empty()) {
    harmony.registerTrack(song.vocal(), TrackRole::Vocal);
    vocal_analysis_ = std::make_unique<VocalAnalysis>(analyzeVocal(song.vocal()));
    if (harmony_coord) {
      harmony_coord->markTrackGenerated(TrackRole::Vocal);
    }
  }

  // RhythmSync vocal-first: preserve existing Motif (coordinate axis for Vocal sync)
  if (params_.skip_vocal && paradigm_ == GenerationParadigm::RhythmSync && !song.motif().empty()) {
    harmony.registerTrack(song.motif(), TrackRole::Motif);
    if (harmony_coord) {
      harmony_coord->markTrackGenerated(TrackRole::Motif);
    }
  }

  // Register guide chord phantom notes (Root + 3rd + 7th) before track generation.
  // These provide harmonic gravity for SafePitch collision detection.
  registerGuideChord(harmony);

  // Generate tracks in order
  for (TrackRole role : order) {
    // Consolidate all skip conditions in shouldSkipTrack()
    if (shouldSkipTrack(role, song)) continue;

    // Clear phantom guide chord notes before Chord track generates its own voicings.
    // Chord excludes TrackRole::Chord from collision checks, but phantom notes
    // registered under Chord role would remain invisible. Clear them to avoid
    // stale phantom notes after Chord generates real notes.
    if (role == TrackRole::Chord) {
      harmony.clearPhantomNotes();
    }

    // Get track generator (if registered)
    auto it = track_generators_.find(role);
    if (it != track_generators_.end()) {
      MidiTrack& track = song.getTrack(role);

      // Build the complete FullTrackContext (drum grid, kick cache, vocal
      // analysis, motif reference, motif/SE options) via the shared helper so
      // generateAllTracks() and regenerateTrack() stay in sync. The track
      // draws from its own stream, so nothing another track draws reaches it.
      std::mt19937 track_rng(rng_util::trackStreamSeed(params_.seed, role));
      FullTrackContext ctx = buildFullTrackContext(role, song, track_rng, harmony);

      // Use generateFullTrack() pattern (section-spanning logic supported)
      it->second->generateFullTrack(track, ctx);

      // Register track with harmony context
      harmony.registerTrack(track, role);

      // Compute vocal analysis after vocal track is generated so later tracks
      // (Bass, Chord, Drums) can adapt their register to the vocal contour.
      if (role == TrackRole::Vocal && !track.notes().empty()) {
        vocal_analysis_ = std::make_unique<VocalAnalysis>(analyzeVocal(track));
      }
    }

    // Mark track as generated
    if (harmony_coord) {
      harmony_coord->markTrackGenerated(role);
    }
  }

  // Apply max_moving_voices constraint
  applyVoiceLimit(song, arrangement_.sections());
}

void Coordinator::regenerateTrack(TrackRole role, Song& song) {
  // Get the active harmony coordinator (use external if set)
  IHarmonyCoordinator& harmony = getActiveHarmony();

  // Clear existing track
  song.clearTrack(role);

  // Clear from harmony context
  harmony.clearNotesForTrack(role);

  // Re-generate
  auto it = track_generators_.find(role);
  if (it != track_generators_.end()) {
    MidiTrack& track = song.getTrack(role);

    // Build the SAME complete context generateAllTracks() builds, so a
    // regenerated track keeps vocal-aware register separation, kick-aligned
    // bass, the RhythmSync motif reference, and motif/SE-specific options.
    // The helper recomputes vocal analysis from the existing vocal track and
    // the kick cache lazily, so a track regenerated in isolation (without a
    // preceding full generation pass) is still context-complete.
    //
    // Caveat: vocal analysis is derived from the vocal track as it currently
    // stands in the song. If the vocal itself is being regenerated, callers
    // should regenerate dependent tracks afterwards; the cache below is reset
    // for that role so it is recomputed on the next request.
    if (role == TrackRole::Vocal) {
      vocal_analysis_.reset();
    }

    std::mt19937 track_rng(rng_util::trackStreamSeed(params_.seed, role));
    FullTrackContext ctx = buildFullTrackContext(role, song, track_rng, harmony);

    it->second->generateFullTrack(track, ctx);

    // Re-register track
    harmony.registerTrack(track, role);

    // Refresh the vocal-analysis cache if the vocal was just regenerated.
    if (role == TrackRole::Vocal && !track.notes().empty()) {
      vocal_analysis_ = std::make_unique<VocalAnalysis>(analyzeVocal(track));
    }
  }
}

// ============================================================================
// Cross-Track Coordination
// ============================================================================

void Coordinator::applyMotifAcrossSections(const std::vector<NoteEvent>& pattern,
                                           MidiTrack& track) {
  auto* harmony_coord = dynamic_cast<HarmonyCoordinator*>(harmony_.get());
  if (harmony_coord) {
    harmony_coord->applyMotifToSections(pattern, arrangement_.sections(), track);
  }
}

void Coordinator::applyHookToSections(const std::vector<NoteEvent>& hook,
                                      const std::vector<SectionType>& targets, MidiTrack& track) {
  // Filter sections by type
  std::vector<Section> target_sections;
  for (const auto& section : arrangement_.sections()) {
    for (SectionType target : targets) {
      if (section.type == target) {
        target_sections.push_back(section);
        break;
      }
    }
  }

  auto* harmony_coord = dynamic_cast<HarmonyCoordinator*>(harmony_.get());
  if (harmony_coord) {
    harmony_coord->applyMotifToSections(hook, target_sections, track);
  }
}

// ============================================================================
// Private: Initialization Helpers
// ============================================================================

uint16_t implicitBpm(const GeneratorParams& params) {
  return params.auto_bpm_fallback > 0 ? params.auto_bpm_fallback : getMoodDefaultBpm(params.mood);
}

MotifContext buildRhythmSyncMotifContext(const GeneratorParams& params) {
  MotifContext ctx;
  ctx.vocal_low = params.vocal_low;
  ctx.vocal_high = params.vocal_high;
  return ctx;
}

MotifContext buildVocalMotifContext(const Song& song, const VocalAnalysis& analysis) {
  MotifContext ctx;
  ctx.phrase_boundaries = &song.phraseBoundaries();
  ctx.vocal_low = analysis.lowest_pitch;
  ctx.vocal_high = analysis.highest_pitch;
  ctx.direction_at_tick = &analysis.direction_at_tick;
  return ctx;
}

void Coordinator::initializeBlueprint() {
  // A drawn blueprint has to be one that plays at the implicit BPM.
  blueprint_explicit_ = params_.blueprint_id < getProductionBlueprintCount();
  const uint16_t implicit_bpm = params_.bpm == 0 ? implicitBpm(params_) : 0;
  blueprint_id_ = resolveProductionBlueprintId(params_.seed, params_.blueprint_id,
                                               static_cast<uint8_t>(params_.mood), implicit_bpm);
  blueprint_ = &getProductionBlueprint(blueprint_id_);

  // Copy blueprint settings
  paradigm_ = blueprint_->paradigm;
  riff_policy_ = blueprint_->riff_policy;

  // Validate mood compatibility
  uint8_t mood_idx = static_cast<uint8_t>(params_.mood);
  if (!isMoodCompatible(blueprint_id_, mood_idx)) {
    warnings_.push_back("Mood " + std::to_string(mood_idx) + " may not be optimal for blueprint " +
                        blueprint_->name);
  }
}

void Coordinator::initializePriorities() {
  priorities_.clear();

  switch (paradigm_) {
    case GenerationParadigm::RhythmSync:
      // Motif is coordinate axis
      priorities_[TrackRole::Motif] = TrackPriority::Highest;
      priorities_[TrackRole::Vocal] = TrackPriority::High;
      priorities_[TrackRole::Aux] = TrackPriority::Medium;
      priorities_[TrackRole::Bass] = TrackPriority::Low;
      priorities_[TrackRole::Chord] = TrackPriority::Lower;
      priorities_[TrackRole::Guitar] = TrackPriority::Lower;
      priorities_[TrackRole::Arpeggio] = TrackPriority::Lowest;
      break;

    case GenerationParadigm::MelodyDriven:
      // Vocal is highest, motif lower priority
      priorities_[TrackRole::Vocal] = TrackPriority::Highest;
      priorities_[TrackRole::Aux] = TrackPriority::High;
      priorities_[TrackRole::Bass] = TrackPriority::Medium;
      priorities_[TrackRole::Chord] = TrackPriority::Low;
      priorities_[TrackRole::Motif] = TrackPriority::Lower;
      priorities_[TrackRole::Guitar] = TrackPriority::Lower;
      priorities_[TrackRole::Arpeggio] = TrackPriority::Lowest;
      break;

    case GenerationParadigm::Traditional:
    default:
      // Vocal is highest priority
      priorities_[TrackRole::Vocal] = TrackPriority::Highest;
      priorities_[TrackRole::Aux] = TrackPriority::High;
      priorities_[TrackRole::Motif] = TrackPriority::Medium;
      priorities_[TrackRole::Bass] = TrackPriority::Low;
      priorities_[TrackRole::Chord] = TrackPriority::Lower;
      priorities_[TrackRole::Guitar] = TrackPriority::Lower;
      priorities_[TrackRole::Arpeggio] = TrackPriority::Lowest;
      break;
  }

  // Drums and SE don't participate in pitch collision
  priorities_[TrackRole::Drums] = TrackPriority::None;
  priorities_[TrackRole::SE] = TrackPriority::None;
}

void Coordinator::buildArrangement() {
  StructureRequest request;
  request.pattern = params_.structure;
  request.form_explicit = params_.form_explicit;
  request.target_duration_seconds = params_.target_duration_seconds;
  request.intro_bars = params_.intro_bars;
  request.short_refrain_return = params_.short_refrain_return;
  request.bpm = bpm_;
  request.call_enabled = params_.call_enabled;
  request.intro_chant = params_.intro_chant;
  request.mix_pattern = params_.mix_pattern;
  request.addictive_mode = params_.addictive_mode || (blueprint_ && blueprint_->addictive_mode);
  request.energy_curve = params_.energy_curve;
  request.blueprint = blueprint_;
  std::vector<Section> sections = planSongStructure(request, warnings_);
  applyDefaultSectionPlan(sections, paradigm_);
  arrangement_ = Arrangement(sections);
}

void Coordinator::resolveBpm() {
  auto [bpm, warn] = resolveTempo(params_.bpm, params_.bpm_explicit, blueprint_explicit_,
                                  implicitBpm(params_), *blueprint_);
  bpm_ = bpm;
  if (warn) warnings_.push_back(*warn);
}

void Coordinator::registerTrackGenerators() {
  // Register all 9 track generators
  track_generators_[TrackRole::Vocal] = std::make_unique<VocalGenerator>();
  track_generators_[TrackRole::Bass] = std::make_unique<BassGenerator>();
  track_generators_[TrackRole::Chord] = std::make_unique<ChordGenerator>();
  track_generators_[TrackRole::Motif] = std::make_unique<MotifGenerator>();
  track_generators_[TrackRole::Aux] = std::make_unique<AuxGenerator>();
  track_generators_[TrackRole::Arpeggio] = std::make_unique<ArpeggioGenerator>();
  track_generators_[TrackRole::Drums] = std::make_unique<DrumsGenerator>();
  track_generators_[TrackRole::SE] = std::make_unique<SEGenerator>();
  track_generators_[TrackRole::Guitar] = std::make_unique<GuitarGenerator>();
}

void Coordinator::registerGuideChord(IHarmonyCoordinator& harmony) {
  const auto& sections = arrangement_.sections();
  if (sections.empty()) return;

  // Guide base register: adapted to vocal range, separated from bass.
  // guide_base >= BASS_HIGH + 1 (Bass separation invariant)
  // guide_base <= vocal_low (below vocal register)
  // guide_base <= CHORD_HIGH - 12 (room for guide tones + octave)
  uint8_t vocal_low = params_.vocal_low;
  if (vocal_low == 0) vocal_low = 60;  // Default C4

  int guide_base_raw = std::max(static_cast<int>(BASS_HIGH) + 1, static_cast<int>(vocal_low) - 7);
  // Clamp to ensure guide tones + 1 octave fit within CHORD_HIGH
  int guide_base = std::min(guide_base_raw, static_cast<int>(CHORD_HIGH) - 12);

  constexpr Tick kGuideDuration = TICKS_PER_BAR / 2;  // Half-bar (beat 1-2)

  for (const auto& section : sections) {
    Tick section_start = section.start_tick;
    for (uint8_t bar = 0; bar < section.bars; ++bar) {
      Tick bar_start = section_start + bar * TICKS_PER_BAR;

      // Get effective chord degree (includes secondary dominants)
      int8_t degree = harmony.getChordDegreeAt(bar_start);

      // Root pitch class
      int root_pc = ((degreeToSemitone(degree) % 12) + 12) % 12;

      // Place root in guide register
      int root_pitch = guide_base + root_pc;
      if (root_pitch > CHORD_HIGH) root_pitch -= 12;
      if (root_pitch < BASS_HIGH + 1) root_pitch += 12;

      harmony.registerPhantomNote(bar_start, kGuideDuration, static_cast<uint8_t>(root_pitch),
                                  TrackRole::Chord);

      // Guide tones (3rd + 7th)
      auto guide_pcs = getGuideTonePitchClasses(degree);
      for (int gpc : guide_pcs) {
        int guide_pitch = guide_base + gpc;
        // Ensure within valid range
        if (guide_pitch > CHORD_HIGH) guide_pitch -= 12;
        if (guide_pitch < BASS_HIGH + 1) guide_pitch += 12;
        // Final clamp
        if (guide_pitch < 0 || guide_pitch > 127) continue;

        harmony.registerPhantomNote(bar_start, kGuideDuration, static_cast<uint8_t>(guide_pitch),
                                    TrackRole::Chord);
      }
    }
  }
}

bool Coordinator::shouldSkipTrack(TrackRole role, const Song& song) const {
  if (!isTrackRequested(role, params_)) return true;

  // Vocal: skip if vocal-first workflow or BGM-only composition style
  if (role == TrackRole::Vocal) {
    if (params_.skip_vocal) return true;
    if (params_.composition_style == CompositionStyle::BackgroundMotif ||
        params_.composition_style == CompositionStyle::SynthDriven) {
      return true;
    }
  }

  // Motif: skip if RhythmSync vocal-first with existing motif,
  // or MelodyLead unless paradigm/blueprint requires it
  if (role == TrackRole::Motif) {
    // RhythmSync vocal-first: Motif was preserved, skip regeneration
    // (only when Motif already exists; BGM-only mode needs fresh generation)
    if (params_.skip_vocal && paradigm_ == GenerationParadigm::RhythmSync &&
        !song.motif().empty()) {
      return true;
    }
    // MelodyLead: skip unless the riff is part of what is being asked for.
    if (params_.composition_style == CompositionStyle::MelodyLead) {
      // A locked riff is a riff that repeats, not a riff that is absent, so a
      // locking policy is itself a request for one.
      bool motif_needed =
          paradigm_ == GenerationParadigm::RhythmSync || params_.addictive_mode || isRiffLocked();
      // A section mask only declares a track when the blueprint authored it;
      // arrangements built from a StructurePattern leave every mask at
      // TrackMask::All, where Motif is a default rather than a request.
      if (!motif_needed && blueprint_ && blueprint_->section_flow) {
        for (const auto& sec : arrangement_.sections()) {
          if (hasTrack(sec.track_mask, TrackMask::Motif)) {
            motif_needed = true;
            break;
          }
        }
      }
      if (!motif_needed) return true;
    }
  }

  return false;
}

ITrackBase* Coordinator::getTrackGenerator(TrackRole role) {
  auto it = track_generators_.find(role);
  return (it != track_generators_.end()) ? it->second.get() : nullptr;
}

const ITrackBase* Coordinator::getTrackGenerator(TrackRole role) const {
  auto it = track_generators_.find(role);
  return (it != track_generators_.end()) ? it->second.get() : nullptr;
}

// ============================================================================
// Voice Limit Post-Process
// ============================================================================

namespace {

/// @brief Priority order for voice limiting (highest to lowest).
///
/// Freezing a bar means playing the previous one again, so the order asks which
/// part can repeat a bar without the repetition being heard as a fault. That is
/// not the same as which part matters least. A comping figure repeats bar after
/// bar by design and is barely marked by another copy; a strummed guitar and a
/// riff are the parts a listener follows for variation, and freezing them is
/// what makes an arrangement sound like a loop.
///
/// The reference corpus states the same order in numbers: across its songs the
/// backing parts repeat their bar most, and the rhythm guitar and the riff
/// repeat theirs least of everything that is not the vocal.
///
/// The bass is not in the list: it follows the chord, so its pitch class changes
/// at every chord change and it is never the moving voice the limit thins. A
/// frozen bass bar only replaced the writer's inversions and approach notes.
///
/// The vocal stays highest and is never frozen while anything else is moving.
/// Tracks not in this list (Bass, Drums, SE) are excluded from voice limiting.
constexpr TrackRole kVoiceLimitPriority[] = {
    TrackRole::Vocal, TrackRole::Guitar, TrackRole::Motif,
    TrackRole::Aux,   TrackRole::Chord,  TrackRole::Arpeggio,
};
constexpr size_t kVoiceLimitTrackCount =
    sizeof(kVoiceLimitPriority) / sizeof(kVoiceLimitPriority[0]);

/// @brief Collect all pitch classes of notes starting within a bar at a given beat.
///
/// Finds notes whose start_tick falls within [beat_tick, beat_tick + TICKS_PER_BEAT).
/// Returns sorted, deduplicated set of pitch classes.
///
/// @param notes Note list
/// @param bar_start Start tick of the bar
/// @param bar_end End tick of the bar
/// @param beat_tick Absolute tick of the beat
/// @return Sorted vector of unique pitch classes (0-11)
std::vector<int> getPitchClassesOnBeat(const std::vector<NoteEvent>& notes, Tick bar_start,
                                       Tick bar_end, Tick beat_tick) {
  std::vector<int> result;
  Tick beat_end = beat_tick + TICKS_PER_BEAT;
  // Clamp beat window to bar boundaries
  if (beat_end > bar_end) beat_end = bar_end;

  for (const auto& note : notes) {
    // Note must start within the bar
    if (note.start_tick < bar_start || note.start_tick >= bar_end) continue;
    // Note must start within the beat window
    if (note.start_tick >= beat_tick && note.start_tick < beat_end) {
      int pitch_class = getPitchClass(note.note);
      // Deduplicate
      bool found = false;
      for (int pc_val : result) {
        if (pc_val == pitch_class) {
          found = true;
          break;
        }
      }
      if (!found) {
        result.push_back(pitch_class);
      }
    }
  }
  std::sort(result.begin(), result.end());
  return result;
}

/// @brief Check if a track is "moving" between two bars.
///
/// A track is moving if the set of pitch classes starting on any strong beat
/// differs between the previous bar and the current bar, or if the onset
/// rhythm (any note start offset within the bar) differs. The rhythm check
/// catches weak-beat variation (subdivision, displacement, pickups) that the
/// strong-beat pitch-class comparison alone misses.
///
/// @param notes Track notes
/// @param prev_bar_start Start tick of the previous bar
/// @param curr_bar_start Start tick of the current bar
/// @return true if the track has different pitch classes on any strong beat
///         or a different onset rhythm
bool isTrackMoving(const std::vector<NoteEvent>& notes, Tick prev_bar_start, Tick curr_bar_start) {
  Tick prev_bar_end = prev_bar_start + TICKS_PER_BAR;
  Tick curr_bar_end = curr_bar_start + TICKS_PER_BAR;
  for (uint8_t beat = 0; beat < BEATS_PER_BAR; ++beat) {
    Tick prev_beat = prev_bar_start + beat * TICKS_PER_BEAT;
    Tick curr_beat = curr_bar_start + beat * TICKS_PER_BEAT;

    auto prev_pcs = getPitchClassesOnBeat(notes, prev_bar_start, prev_bar_end, prev_beat);
    auto curr_pcs = getPitchClassesOnBeat(notes, curr_bar_start, curr_bar_end, curr_beat);

    // Both empty means no notes on this beat - not moving
    if (prev_pcs.empty() && curr_pcs.empty()) continue;
    // One has notes and the other doesn't - moving
    if (prev_pcs.empty() != curr_pcs.empty()) return true;
    // Different pitch class sets - moving
    if (prev_pcs != curr_pcs) return true;
  }

  // Onset rhythm comparison: bar-level rhythm variation is movement even
  // when strong-beat pitch classes match.
  std::vector<Tick> prev_onsets;
  std::vector<Tick> curr_onsets;
  for (const auto& note : notes) {
    if (note.start_tick >= prev_bar_start && note.start_tick < prev_bar_end) {
      prev_onsets.push_back(note.start_tick - prev_bar_start);
    } else if (note.start_tick >= curr_bar_start && note.start_tick < curr_bar_end) {
      curr_onsets.push_back(note.start_tick - curr_bar_start);
    }
  }
  // A pitch struck twice at one tick is one onset, not a second rhythmic event.
  for (auto* onsets : {&prev_onsets, &curr_onsets}) {
    std::sort(onsets->begin(), onsets->end());
    onsets->erase(std::unique(onsets->begin(), onsets->end()), onsets->end());
  }
  return prev_onsets != curr_onsets;
}

/// @brief Remove all notes in a bar range from a track.
/// @param notes Mutable note list
/// @param bar_start Start tick of the bar
/// @param bar_end End tick of the bar
void removeNotesInBar(std::vector<NoteEvent>& notes, Tick bar_start, Tick bar_end) {
  notes.erase(std::remove_if(notes.begin(), notes.end(),
                             [bar_start, bar_end](const NoteEvent& note) {
                               return note.start_tick >= bar_start && note.start_tick < bar_end;
                             }),
              notes.end());
}

/// @brief Copy notes from one bar to another (shift by TICKS_PER_BAR).
/// @param notes Mutable note list (destination - notes will be appended)
/// @param all_notes All notes to scan for source bar
/// @param harmony Chord lookup for the destination position
/// @param src_bar_start Source bar start tick
/// @param src_bar_end Source bar end tick
/// @param offset Tick offset to apply (dst_start - src_start)
void copyNotesFromBar(std::vector<NoteEvent>& notes, const std::vector<NoteEvent>& all_notes,
                      const IChordLookup& harmony, Tick src_bar_start, Tick src_bar_end,
                      Tick offset) {
  for (const auto& note : all_notes) {
    if (note.start_tick >= src_bar_start && note.start_tick < src_bar_end) {
      NoteEvent copied = note;
      copied.start_tick += offset;
#ifdef MIDISKETCH_NOTE_PROVENANCE
      copied.prov_lookup_tick += offset;
      // The copy is a new note placed here, not a continuation of the one it
      // was taken from. Keeping the source's history would attribute this
      // pitch to decisions made a bar earlier, under a different chord, and
      // would leave the difference between the pitch that sounds and the pitch
      // the history ends on unexplained. Start the history at this note.
      //
      // The chord has to be read at the destination for the same reason. It is
      // the one field of the history that names a position, so carrying the
      // source bar's degree across states that the note was written against a
      // chord it never sounded over -- and since the difference between the
      // recorded degree and the timeline is what identifies a voice written
      // against harmony that changed underneath it, a copy that lies here is
      // indistinguishable from that defect.
      copied.prov_chord_degree = harmony.getChordDegreeAt(copied.start_tick);
      copied.prov_source = static_cast<uint8_t>(NoteSource::PostProcess);
      copied.prov_original_pitch = copied.note;
      copied.transform_count = 0;
#else
      (void)harmony;
#endif
      notes.push_back(copied);
    }
  }
}

/// @brief Carry a copied pitch to the same function in the destination chord.
///
/// Moves the pitch by the root motion between the chord it was written over
/// and the one it now sounds over, by the smaller of the two directions, and
/// folds it back into range by octaves. A root stays a root and a fifth a
/// fifth; the nearest chord tone to the old pitch keeps neither.
/// @param harmony Chord lookup for both positions
/// @param pitch The copied pitch
/// @param source_tick Where the pitch was written
/// @param dest_tick Where the copy sounds
/// @param range_low Lowest pitch the track plays
/// @param range_high Highest pitch the track plays
/// @return The transposed pitch
int transposeByRootMotion(const IChordLookup& harmony, uint8_t pitch, Tick source_tick,
                          Tick dest_tick, uint8_t range_low, uint8_t range_high) {
  const int source_root = degreeToRoot(harmony.getChordDegreeAt(source_tick), Key::C);
  const int dest_root = degreeToRoot(harmony.getChordDegreeAt(dest_tick), Key::C);
  int motion = ((dest_root - source_root) % 12 + 12) % 12;
  if (motion > 6) motion -= 12;
  int moved = static_cast<int>(pitch) + motion;
  while (moved > range_high && moved - 12 >= range_low) moved -= 12;
  while (moved < range_low && moved + 12 <= range_high) moved += 12;
  return moved;
}

/// @brief A slash bass in a copied bar that the destination does not ask for.
struct SlashReseat {
  int pitch_class = -1;  ///< The copied slash note's pitch class, -1 for none
  int above_root = 0;    ///< Semitones it stands above its chord's root
};

/// @brief Decide whether a copied bass bar's slash note has to give way to the root.
///
/// A slash bass is chosen to step into the chord after it (checkSlashChord), so
/// it is only still motivated where the destination moves between the same two
/// chords. Any other destination re-seats it on the root: a relation that merely
/// also allows an inversion chains them, and a chorus of I/3 and IV/3 never
/// states a root. The source counts as a slash bar when its downbeat sounds the
/// inversion its own chord pair names.
/// @param harmony Chord lookup for the source and destination bars
/// @param notes The track's notes
/// @param bar_note_indices The destination bar's copied notes, in time order
/// @param bar_start Destination bar start
/// @param source_offset Distance back to the bar the notes were written in
/// @param section_type Section both bars belong to
/// @return The slash to re-seat on the root, or an empty result
SlashReseat findSlashBassToReseat(const IChordLookup& harmony, const std::vector<NoteEvent>& notes,
                                  const std::vector<size_t>& bar_note_indices, Tick bar_start,
                                  Tick source_offset, SectionType section_type) {
  if (bar_note_indices.empty()) return {};
  const NoteEvent& downbeat = notes[bar_note_indices.front()];
  if (downbeat.start_tick >= bar_start + TICK_SIXTEENTH) return {};

  const Tick source_start = bar_start - source_offset;
  const int8_t degree = harmony.getChordDegreeAt(source_start);
  const int8_t next_degree = harmony.getChordDegreeAt(source_start + TICKS_PER_BAR);
  const SlashChordInfo source = checkSlashChord(degree, next_degree, section_type, 0.0f);
  if (!source.has_override || downbeat.note % 12 != source.bass_note_semitone) return {};
  if (harmony.getChordDegreeAt(bar_start) == degree &&
      harmony.getChordDegreeAt(bar_start + TICKS_PER_BAR) == next_degree) {
    return {};
  }
  return {source.bass_note_semitone,
          (source.bass_note_semitone - degreeToSemitone(degree) + 12) % 12};
}

/// @brief Find a consonant chord tone for a voice-limited note.
///
/// Tries all chord tones in nearby octaves, sorted by distance from the
/// original pitch, then scale tones as a passing-tone fallback. Returns -1
/// when no consonant pitch exists in range: the caller should drop the
/// copied note rather than place a known clash (frozen-bar copies are
/// textural, so omitting one beats a minor 9th against another track).
///
/// @param harmony Harmony context for chord tone lookup
/// @param song The Song containing all tracks
/// @param snapped Already-snapped chord tone (fallback)
/// @param original Original pitch before snapping
/// @param start Start tick of the note
/// @param duration Duration of the note
/// @param role Track role of this note
/// @param range_low Minimum allowed pitch (0 = no constraint)
/// @param range_high Maximum allowed pitch (127 = no constraint)
/// @return Consonant chord tone pitch within range
/// @brief Lowest vocal pitch sounding during [start, start+duration), or 128 if none.
///
/// Backing tracks re-quantized by the voice limiter should stay below the
/// concurrently sounding vocal; pitches at or above it compete with the
/// main melody.
int getVocalCeiling(const IHarmonyCoordinator& harmony, Tick start, Tick duration, TrackRole role) {
  if (role == TrackRole::Vocal) return 128;
  uint8_t lowest = harmony.getLowestPitchForTrackInRange(start, start + duration, TrackRole::Vocal);
  return lowest > 0 ? lowest : 128;
}

/// Pitch classes already sounding at this onset, when the note being resolved
/// belongs to a chord stack. Candidates that repeat one are deprioritized, not
/// forbidden: a duplicated pitch class is a worse chord than a distinct one,
/// but still better than a known clash or a dropped note.
bool pitchClassTaken(const std::vector<uint8_t>* taken_pcs, uint8_t pitch) {
  if (taken_pcs == nullptr) return false;
  return std::find(taken_pcs->begin(), taken_pcs->end(), static_cast<uint8_t>(pitch % 12)) !=
         taken_pcs->end();
}

int findConsonantChordTone(IHarmonyCoordinator& harmony, uint8_t snapped, uint8_t original,
                           Tick start, Tick duration, TrackRole role, uint8_t range_low = 0,
                           uint8_t range_high = 127,
                           const std::vector<uint8_t>* taken_pcs = nullptr,
                           std::optional<Tick> vocal_double_next_onset = std::nullopt) {
  // Bass only: asked when the caller names the bass onset that follows the note.
  auto shadowsVocal = [&](uint8_t pitch) {
    return vocal_double_next_onset &&
           doublesVocalPitchClass(harmony, pitch, start, duration, *vocal_double_next_onset);
  };
  auto chord_tones = harmony.getChordTonesAt(start);
  int orig_octave = original / 12;
  int vocal_ceiling = getVocalCeiling(harmony, start, duration, role);

  // Preserve which side of the vocal the original note was on: a note that
  // was below the vocal must not be pushed above it (it would compete with
  // the main melody), but a note already above (e.g., RhythmSync lead motif)
  // may stay above.
  bool orig_below_vocal = static_cast<int>(original) < vocal_ceiling;

  // Collect all candidate pitches (chord tones in nearby octaves)
  struct Candidate {
    bool duplicates_stack;
    bool crosses_above_vocal;
    /// Bass only: this pitch states the vocal's pitch class close enough below
    /// it to shadow the melody instead of supporting it.
    bool shadows_vocal;
    int distance;
    uint8_t pitch;
    /// Only the scale-tone fallback below can set this; a chord tone never does.
    bool rejected_by_chord = false;
  };
  std::vector<Candidate> candidates;
  for (int ct_pc : chord_tones) {
    for (int oct = orig_octave - 1; oct <= orig_octave + 1; ++oct) {
      int p = oct * 12 + ct_pc;
      if (p < range_low || p > range_high) continue;
      int dist = std::abs(p - static_cast<int>(original));
      bool crosses = orig_below_vocal && p >= vocal_ceiling;
      bool dup = pitchClassTaken(taken_pcs, static_cast<uint8_t>(p));
      candidates.push_back(
          {dup, crosses, shadowsVocal(static_cast<uint8_t>(p)), dist, static_cast<uint8_t>(p)});
    }
  }

  // Sort by distance from original pitch; candidates that would newly cross
  // above the vocal are deprioritized. stable_sort keeps the deterministic
  // insertion order for equidistant candidates (unstable sort tie-breaking is
  // implementation-defined and diverges across platforms).
  std::stable_sort(candidates.begin(), candidates.end(),
                   [](const Candidate& a, const Candidate& b) {
                     if (a.duplicates_stack != b.duplicates_stack) {
                       return !a.duplicates_stack;
                     }
                     if (a.crosses_above_vocal != b.crosses_above_vocal) {
                       return !a.crosses_above_vocal;
                     }
                     if (a.shadows_vocal != b.shadows_vocal) {
                       return !a.shadows_vocal;
                     }
                     return a.distance < b.distance;
                   });

  for (const auto& c : candidates) {
    if (harmony.isConsonantWithOtherTracks(c.pitch, start, duration, role)) {
      return c.pitch;
    }
  }

  // No consonant chord tone found. Before accepting a known clash, try scale
  // tones in range (a passing-tone pitch is far better than e.g. a minor 9th
  // against the bass). This matters when the vocal ceiling shrinks the range
  // so much that every chord tone clashes with another track.
  //
  // Being in the key is not the same as being usable over this chord: the
  // major 7th above a major triad is a scale tone everywhere and an avoid note
  // here. Rank on that, so the nearer of two scale tones does not win by two
  // semitones while stating a note the chord rejects. It stays a candidate --
  // the alternative at this point is a known clash or a dropped note -- but it
  // goes last.
  //
  // It outranks the duplicate-pitch-class check as well: a doubled voice makes
  // the chord thin, an avoid note makes it wrong, and thin is the lesser
  // failure. The vocal crossing stays above both, for the reason given where
  // that flag is set.
  const int8_t sounding_degree = harmony.getChordDegreeAt(start);
  const uint8_t chord_root = degreeToRoot(sounding_degree, Key::C);
  const Chord sounding_chord = getChordNotes(sounding_degree);
  auto chordRejects = [&](int pitch) {
    if (std::find(chord_tones.begin(), chord_tones.end(), pitch % 12) != chord_tones.end()) {
      return false;
    }
    return isAvoidNoteWithContext(static_cast<uint8_t>(pitch), chord_root,
                                  sounding_chord.intervals[1] == 3, sounding_degree);
  };
  std::vector<Candidate> scale_candidates;
  for (int pc : {0, 2, 4, 5, 7, 9, 11}) {
    for (int oct = orig_octave - 1; oct <= orig_octave + 1; ++oct) {
      int p = oct * 12 + pc;
      if (p < range_low || p > range_high) continue;
      int dist = std::abs(p - static_cast<int>(original));
      bool crosses = orig_below_vocal && p >= vocal_ceiling;
      bool dup = pitchClassTaken(taken_pcs, static_cast<uint8_t>(p));
      scale_candidates.push_back({dup, crosses, shadowsVocal(static_cast<uint8_t>(p)), dist,
                                  static_cast<uint8_t>(p), chordRejects(p)});
    }
  }
  std::stable_sort(scale_candidates.begin(), scale_candidates.end(),
                   [](const Candidate& a, const Candidate& b) {
                     if (a.crosses_above_vocal != b.crosses_above_vocal) {
                       return !a.crosses_above_vocal;
                     }
                     if (a.rejected_by_chord != b.rejected_by_chord) {
                       return !a.rejected_by_chord;
                     }
                     if (a.duplicates_stack != b.duplicates_stack) {
                       return !a.duplicates_stack;
                     }
                     if (a.shadows_vocal != b.shadows_vocal) {
                       return !a.shadows_vocal;
                     }
                     return a.distance < b.distance;
                   });
  for (const auto& c : scale_candidates) {
    if (harmony.isConsonantWithOtherTracks(c.pitch, start, duration, role)) {
      return c.pitch;
    }
  }

  // No consonant pitch exists in range: signal the caller to drop the note
  (void)snapped;
  return -1;
}

/// @brief Max consecutive identical pitches allowed when re-quantizing frozen bars.
///
/// Frozen bars copy the previous bar's notes, so the same source pitches
/// recur bar after bar. Snapping every copy to the nearest chord tone tends
/// to collapse the line onto a single pitch (e.g., long C4 runs flagged by
/// the melodic analyzer at 4+ repeats). Allow short repeats but force a
/// different chord tone once a run would exceed this length.
constexpr int kMaxFrozenSameRun = 3;

/// @brief Pick an alternative consonant chord tone that differs from prev_pitch.
///
/// Used to break same-pitch runs created by frozen-bar re-quantization.
/// Candidates are chord tones in nearby octaves sorted by distance from the
/// note's pre-snap pitch (contour preservation). Returns candidate unchanged
/// if no consonant alternative exists (clash avoidance wins over monotony).
///
/// `sounding` carries the voices of this same track already heard at `start`,
/// and a candidate that clusters with one of them is no candidate at all. The
/// caller has already cleared `candidate` of exactly those voices, so a step
/// that reopened the question would undo that answer rather than refine it --
/// and the pitch this search reaches for first is the note's own pre-snap
/// pitch, which on an extended chord is a chord tone and can be the very
/// semitone the clearing moved away from.
uint8_t diversifyRepeatedChordTone(IHarmonyCoordinator& harmony, uint8_t candidate,
                                   uint8_t prev_pitch, uint8_t original, Tick start, Tick duration,
                                   TrackRole role, uint8_t range_low, uint8_t range_high,
                                   const std::vector<uint8_t>& sounding) {
  auto chord_tones = harmony.getChordTonesAt(start);
  int orig_octave = original / 12;

  // Preserve the original note's register relative to the vocal: a note that
  // was below the vocal must not be diversified to a pitch above it.
  int vocal_ceiling = getVocalCeiling(harmony, start, duration, role);
  bool orig_below_vocal = static_cast<int>(original) < vocal_ceiling;

  struct Candidate {
    bool crosses_above_vocal;
    int distance;
    uint8_t pitch;
  };
  std::vector<Candidate> candidates;
  for (int ct_pc : chord_tones) {
    for (int oct = orig_octave - 1; oct <= orig_octave + 1; ++oct) {
      int p = oct * 12 + ct_pc;
      if (p < range_low || p > range_high) continue;
      if (p == prev_pitch) continue;  // The whole point: avoid extending the run
      bool clusters = false;
      for (uint8_t other : sounding) {
        if (isVoicingCluster(static_cast<uint8_t>(p), other, chord_tones)) {
          clusters = true;
          break;
        }
      }
      if (clusters) continue;
      int dist = std::abs(p - static_cast<int>(original));
      bool crosses = orig_below_vocal && p >= vocal_ceiling;
      candidates.push_back({crosses, dist, static_cast<uint8_t>(p)});
    }
  }

  // stable_sort: equidistant candidates keep insertion order so tie-breaking
  // is deterministic across platforms.
  std::stable_sort(candidates.begin(), candidates.end(),
                   [](const Candidate& a, const Candidate& b) {
                     if (a.crosses_above_vocal != b.crosses_above_vocal) {
                       return !a.crosses_above_vocal;
                     }
                     return a.distance < b.distance;
                   });

  for (const auto& c : candidates) {
    if (c.crosses_above_vocal) {
      // Lead clarity wins over monotony: a repeated pitch below the vocal is
      // better than a fresh pitch competing with the main melody.
      break;
    }
    if (harmony.isConsonantWithOtherTracks(c.pitch, start, duration, role)) {
      return c.pitch;
    }
  }

  return candidate;  // No consonant alternative; keep the run rather than clash
}

}  // namespace

void Coordinator::applyVoiceLimit(Song& song, const std::vector<Section>& sections) {
  // Track which (track, bar_start, bar_end) ranges were frozen so we can
  // re-quantize them in a second pass without disturbing the freeze logic.
  struct FrozenBar {
    TrackRole role;
    Tick bar_start;
    Tick bar_end;
    /// Distance back to the bar the copied notes were written in. A run of
    /// frozen bars copies the first one forward, so this grows along the run.
    Tick source_offset;
    SectionType section_type;
  };
  std::vector<FrozenBar> frozen_bars;

  // A Motif bar that a later section replays, or that replays an earlier one, is
  // left out of the limit the way the drums are: it repeats by design, and a copy
  // written over it here would make what is heard differ from what is replayed.
  const bool motif_riff_locked = isRiffLocked();

  // Pass 1: Determine freeze decisions and copy notes from previous bars.
  // Re-quantization is deferred so that isTrackMoving() comparisons in
  // subsequent bars see the original (un-quantized) copied pitches.
  for (size_t section_idx = 0; section_idx < sections.size(); ++section_idx) {
    const Section& section = sections[section_idx];
    if (section.max_moving_voices == 0) continue;
    if (section.bars <= 1) continue;

    Tick section_start = section.start_tick;
    uint8_t max_voices = section.max_moving_voices;
    // An Evolving final chorus replays the first chorus, so neither end may differ from it.
    const ChorusOccurrence motif_chorus =
        classifyChorusOccurrence(sections, section_idx, TrackMask::Motif);
    const bool motif_is_replayed =
        motif_riff_locked ||
        (riff_policy_ == RiffPolicy::Evolving &&
         (motif_chorus == ChorusOccurrence::First || motif_chorus == ChorusOccurrence::Final));

    // Process each bar after the first
    for (uint8_t bar_idx = 1; bar_idx < section.bars; ++bar_idx) {
      Tick prev_bar_start = section_start + (bar_idx - 1) * TICKS_PER_BAR;
      Tick curr_bar_start = section_start + bar_idx * TICKS_PER_BAR;

      // Count moving tracks and collect them in priority order (lowest first)
      std::vector<TrackRole> moving_tracks;
      for (size_t pri = 0; pri < kVoiceLimitTrackCount; ++pri) {
        TrackRole role = kVoiceLimitPriority[pri];
        if (role == TrackRole::Motif && motif_is_replayed) continue;
        // Notes the schedule removes are not voices, and its entries and exits are not motion.
        if (layerScheduleSilences(section, bar_idx - 1, role, paradigm_) ||
            layerScheduleSilences(section, bar_idx, role, paradigm_)) {
          continue;
        }
        const auto& notes = song.track(role).notes();
        if (isTrackMoving(notes, prev_bar_start, curr_bar_start)) {
          moving_tracks.push_back(role);
        }
      }

      // If within limit, nothing to do
      if (moving_tracks.size() <= max_voices) continue;

      // Need to freeze (moving_count - max_voices) tracks.
      // Freeze lowest-priority tracks first (they appear last in moving_tracks
      // since kVoiceLimitPriority is ordered highest-first).
      size_t freeze_count = moving_tracks.size() - max_voices;

      // A chord bar that states an anticipation in its last eighth is not frozen:
      // the copy of the previous bar has no onset there, and the timeline would
      // keep announcing a chord nothing sounds. The next track in priority order
      // is frozen in its place.
      auto statesAnticipation = [&](TrackRole role) {
        if (role != TrackRole::Chord) return false;
        const Tick last_eighth = curr_bar_start + TICKS_PER_BAR - TICK_EIGHTH;
        const Tick curr_end = curr_bar_start + TICKS_PER_BAR;
        const auto& chord_notes = song.track(role).notes();
        return std::any_of(chord_notes.begin(), chord_notes.end(), [&](const NoteEvent& note) {
          return note.start_tick >= last_eighth && note.start_tick < curr_end;
        });
      };
      std::vector<TrackRole> to_freeze;
      for (size_t idx = moving_tracks.size(); idx-- > 0 && to_freeze.size() < freeze_count;) {
        if (!statesAnticipation(moving_tracks[idx])) to_freeze.push_back(moving_tracks[idx]);
      }
      for (TrackRole role : to_freeze) {
        auto& notes = song.track(role).notes();

        // Save previous bar notes before removing current bar
        std::vector<NoteEvent> prev_bar_notes;
        Tick prev_bar_end = prev_bar_start + TICKS_PER_BAR;
        for (const auto& note : notes) {
          if (note.start_tick >= prev_bar_start && note.start_tick < prev_bar_end) {
            prev_bar_notes.push_back(note);
          }
        }

        // Remove current bar notes
        Tick curr_bar_end = curr_bar_start + TICKS_PER_BAR;
        removeNotesInBar(notes, curr_bar_start, curr_bar_end);

        // Copy previous bar's notes shifted by TICKS_PER_BAR
        copyNotesFromBar(notes, prev_bar_notes, getActiveHarmony(), prev_bar_start, prev_bar_end,
                         TICKS_PER_BAR);

        // The source bar and this one do not stand in the same place in the
        // phrase. Where this one is the phrase's last, the arrangement has
        // already taken notes out of it so the phrase is heard to end, and the
        // copy puts a full bar back over that silence -- the freeze undoing a
        // subtraction the section asked for. Ask the track where it stops:
        // whether a tail is observed at all, and how far into the bar, is the
        // track's own answer and not the section's.
        const ITrackBase* generator = getTrackGenerator(role);
        if (generator != nullptr) {
          Tick silence_offset = generator->getPhraseTailSilenceOffset(section.phrase_tail_rest,
                                                                      bar_idx, section.bars);
          if (silence_offset < TICKS_PER_BAR) {
            removeNotesInBar(notes, curr_bar_start + silence_offset, curr_bar_end);
          }
        }

        Tick source_offset = TICKS_PER_BAR;
        for (const auto& earlier : frozen_bars) {
          if (earlier.role == role && earlier.bar_start == prev_bar_start) {
            source_offset = earlier.source_offset + TICKS_PER_BAR;
          }
        }
        frozen_bars.push_back({role, curr_bar_start, curr_bar_end, source_offset, section.type});
      }
    }
  }

  // Pass 2: Re-quantize frozen notes to the current bar's chord tones.
  // Without this, frozen notes from a previous chord would cause dissonance
  // when the chord changes (e.g., I→V with stale C-E-G notes).
  // Additionally, check that the snapped pitch doesn't clash with other tracks'
  // notes. If it does, try alternative chord tones sorted by distance.
  // Use track-specific pitch ranges to avoid out-of-range notes.
  if (!frozen_bars.empty()) {
    IHarmonyCoordinator& harmony = getActiveHarmony();
    // Pass 1 copied and removed notes directly on Song tracks. Refresh the
    // collision registry once before candidate searches so every lookup below
    // uses its beat index instead of re-scanning every Song track for every
    // candidate pitch.
    for (TrackRole role : kVoiceLimitPriority) {
      harmony.clearNotesForTrack(role);
      harmony.registerTrack(song.track(role), role);
    }
    for (size_t fb_idx = 0; fb_idx < frozen_bars.size(); ++fb_idx) {
      const auto& fb = frozen_bars[fb_idx];
      // The roles frozen in this bar and resolved after this one still hold
      // the previous bar's pitches here, which the re-quantization is about to
      // replace. Answering to them would move this note off a pitch for the
      // sake of one that is not going to sound; they answer to this one when
      // their turn comes instead.
      std::vector<TrackRole> pending_roles;
      for (size_t later = fb_idx + 1;
           later < frozen_bars.size() && frozen_bars[later].bar_start == fb.bar_start; ++later) {
        const TrackRole pending = frozen_bars[later].role;
        pending_roles.push_back(pending);
        harmony.clearNotesForTrack(pending);
        for (const auto& note : song.track(pending).notes()) {
          if (note.start_tick >= fb.bar_start && note.start_tick < fb.bar_end) continue;
          harmony.registerNote(note.start_tick, note.duration, note.note, pending);
        }
      }

      // Re-quantization must share the generator's physical model.  Keeping
      // duplicate ranges here previously truncated valid high Arpeggio and
      // Guitar notes whenever a bar was frozen.
      const ITrackBase* track_generator = getTrackGenerator(fb.role);
      const PhysicalModel model =
          track_generator ? track_generator->getPhysicalModel() : PhysicalModel{};
      const uint8_t range_low = model.pitch_low;
      const uint8_t range_high = model.pitch_high;

      // Vocal ceiling: accompaniment tracks must not be re-quantized above the
      // concurrent vocal. The freeze copies a prior bar's notes into this bar
      // (a different chord/register), and snapToNearestChordToneInRange below is
      // bounded only by the track's static range (e.g. MOTIF_HIGH), so a copied
      // note can be snapped to a chord tone above the (lower) vocal in this bar,
      // burying the melody (see scripts/check_pitch_crossing.py). The ceiling is
      // applied per-note below (not per-bar) so it mirrors the per-overlap
      // crossing criterion exactly.
      // Guitar belongs here for the same reason as the other four: the crossing
      // criterion this ceiling mirrors counts guitar notes above the vocal, and
      // the guitar's own range reaches well into the vocal register.
      bool is_accompaniment = (fb.role == TrackRole::Motif || fb.role == TrackRole::Chord ||
                               fb.role == TrackRole::Arpeggio || fb.role == TrackRole::Aux ||
                               fb.role == TrackRole::Guitar);

      auto& notes = song.track(fb.role).notes();

      // Collect notes in the frozen bar and process them in chronological
      // order so same-pitch runs can be detected (copied notes are appended
      // out of order at the end of the track's note vector).
      std::vector<size_t> bar_note_indices;
      for (size_t idx = 0; idx < notes.size(); ++idx) {
        if (notes[idx].start_tick >= fb.bar_start && notes[idx].start_tick < fb.bar_end) {
          bar_note_indices.push_back(idx);
        }
      }
      std::sort(bar_note_indices.begin(), bar_note_indices.end(), [&notes](size_t a, size_t b) {
        if (notes[a].start_tick != notes[b].start_tick) {
          return notes[a].start_tick < notes[b].start_tick;
        }
        return notes[a].note < notes[b].note;
      });

      // Tail segments created by splitting cross-boundary notes (appended
      // after the loop: push_back during iteration would invalidate the
      // `note` reference held inside the loop).
      std::vector<NoteEvent> split_tails;

      // A slash bass is chosen for the chord that follows it, and the copy now
      // precedes a different one. Unless the destination asks for the same
      // inversion, the copied slash note goes back to the chord root first.
      const SlashReseat slash_reseat =
          (fb.role == TrackRole::Bass)
              ? findSlashBassToReseat(harmony, notes, bar_note_indices, fb.bar_start,
                                      fb.source_offset, fb.section_type)
              : SlashReseat{};

      // Carry in the same-pitch run from notes preceding the bar. Earlier
      // frozen bars are processed first (frozen_bars is in ascending bar
      // order per track), so their re-quantized pitches are already final.
      uint8_t prev_pitch = 0;
      int same_run = 0;
      bool has_prev = false;
      {
        std::vector<std::pair<Tick, uint8_t>> preceding;
        for (const auto& note : notes) {
          if (note.start_tick < fb.bar_start) {
            preceding.push_back({note.start_tick, note.note});
          }
        }
        std::sort(preceding.begin(), preceding.end());
        for (auto iter = preceding.rbegin(); iter != preceding.rend(); ++iter) {
          if (!has_prev) {
            prev_pitch = iter->second;
            same_run = 1;
            has_prev = true;
          } else if (iter->second == prev_pitch) {
            ++same_run;
          } else {
            break;
          }
        }
      }

      Tick prev_onset = static_cast<Tick>(-1);
      bool has_onset_group = false;
      size_t onset_note_count = 0;
      // The pitch each note carried into this pass, in the order of
      // `bar_note_indices`. The loop overwrites the note itself, and the strum
      // pass after it needs the shape the bar was copied with.
      std::vector<uint8_t> incoming_pitches;
      incoming_pitches.reserve(bar_note_indices.size());
      // Pitch classes already resolved at the current onset. A chord stack has
      // to stay a chord: its members are re-quantized one at a time, so without
      // this two voices land on the same pitch and the third disappears,
      // leaving a bare fifth that has no major or minor identity.
      std::vector<uint8_t> onset_taken_pcs;
      std::vector<uint8_t> onset_pitches;
      for (size_t idx : bar_note_indices) {
        auto& note = notes[idx];

        // Track chord stacks: multiple notes at the same onset (e.g., Chord
        // track voicings) are not a melodic run; skip run-based diversification
        // for them and reset the run tracking.
        //
        // A strum is one chord too, struck across a few ticks rather than at one
        // of them, and its voices have to be grouped here on the same terms: the
        // duplicate-pitch-class check below reads this group, so a strum split
        // into single-note groups is re-quantized voice by voice and two of them
        // land on one pitch. The one that would have carried the third is then
        // an exact duplicate of a note already sounding, which the passes after
        // this one remove -- the chord arrives a voice short, and nothing
        // downstream records that it ever had one.
        incoming_pitches.push_back(note.note);
        const bool same_group =
            has_onset_group &&
            (note.start_tick == prev_onset || note.start_tick == prev_onset + kStringRakeTicks);
        if (same_group) {
          ++onset_note_count;
        } else {
          onset_note_count = 1;
          onset_taken_pcs.clear();
          onset_pitches.clear();
        }
        prev_onset = note.start_tick;
        has_onset_group = true;

        // Per-note vocal ceiling for accompaniment tracks: never snap above the
        // vocal note(s) overlapping this note's time span. The crossing
        // criterion flags ANY overlapping vocal, so use the LOWEST overlapping
        // vocal pitch (a note spanning a descending vocal run must clear the
        // lowest vocal note it overlaps).
        uint8_t note_range_high = range_high;
        if (is_accompaniment) {
          uint8_t local_vocal_low = harmony.getLowestPitchForTrackInRange(
              note.start_tick, note.start_tick + note.duration, TrackRole::Vocal);
          if (local_vocal_low > 0) {
            note_range_high = std::min(range_high, std::max(local_vocal_low, range_low));
          }
        }

        // A bass note answers for the chord's function, which the nearest chord
        // tone does not keep: a root copied under a new chord becomes its third
        // or fifth, and the downbeat stops naming the chord. Carry it by the
        // root motion first; every check below then runs from that pitch.
        uint8_t wanted = note.note;
        if (fb.role == TrackRole::Bass) {
          int carried = note.note;
          if (slash_reseat.pitch_class >= 0 && note.note % 12 == slash_reseat.pitch_class) {
            carried -= slash_reseat.above_root;
          }
          wanted = static_cast<uint8_t>(
              std::clamp(transposeByRootMotion(harmony, static_cast<uint8_t>(carried),
                                               note.start_tick - fb.source_offset, note.start_tick,
                                               range_low, range_high),
                         0, 127));
        }
        int snapped = harmony.snapToNearestChordToneInRange(
            static_cast<int>(wanted), note.start_tick, range_low, note_range_high);
        uint8_t candidate = static_cast<uint8_t>(std::clamp(snapped, 0, 127));

        bool cleared_candidate_is_consonant =
            harmony.isConsonantWithOtherTracks(candidate, note.start_tick, note.duration, fb.role);
        if (!cleared_candidate_is_consonant) {
          int resolved = findConsonantChordTone(harmony, candidate, wanted, note.start_tick,
                                                note.duration, fb.role, range_low, note_range_high);
          if (resolved < 0 && note_range_high < range_high) {
            // No consonant pitch under the vocal ceiling (the ceiling can
            // pinch the range onto a single pitch that clashes with another
            // track). Retry with a lifted ceiling: a minor crossing above the
            // vocal is far less harmful than a known clash. The lift is capped
            // at vocal + 4 semitones so the crossing stays in the checker's
            // medium band (excess >= 5 is a high-severity gate failure).
            uint8_t lifted_high = static_cast<uint8_t>(
                std::min<int>(range_high, static_cast<int>(note_range_high) + 4));
            resolved = findConsonantChordTone(harmony, candidate, wanted, note.start_tick,
                                              note.duration, fb.role, range_low, lifted_high);
          }
          // A note crossing a mid-bar chord change may have no single pitch
          // consonant over BOTH harmonic contexts (every candidate clashes
          // somewhere in the span: e.g. a bar-long pad over Am→F with a
          // moving vocal). Split at the boundary and resolve each segment
          // against its own context; an unresolvable tail is dropped (a
          // shorter pad note beats a sustained M7 against the new bass root).
          if (resolved < 0) {
            Tick note_end = note.start_tick + note.duration;
            Tick boundary = harmony.getNextChordChangeTick(note.start_tick);
            if (boundary > note.start_tick && boundary < note_end) {
              Tick head_dur = boundary - note.start_tick;
              int head_res =
                  harmony.isConsonantWithOtherTracks(candidate, note.start_tick, head_dur, fb.role)
                      ? candidate
                      : findConsonantChordTone(harmony, candidate, wanted, note.start_tick,
                                               head_dur, fb.role, range_low, note_range_high);
              int tail_res =
                  findConsonantChordTone(harmony, candidate, wanted, boundary, note_end - boundary,
                                         fb.role, range_low, note_range_high);
              if (head_res >= 0 && head_res == tail_res) {
                // One pitch satisfies both contexts: keep the full duration.
                resolved = head_res;
              } else if (head_res >= 0) {
                resolved = head_res;
                note.duration = head_dur;
#ifdef MIDISKETCH_NOTE_PROVENANCE
                note.addTransformStep(TransformStepType::PostProcessDuration, 0, 0, -1, 0);
#endif
                if (tail_res >= 0) {
                  NoteEvent tail = note;
                  tail.start_tick = boundary;
                  tail.duration = note_end - boundary;
                  tail.note = static_cast<uint8_t>(tail_res);
#ifdef MIDISKETCH_NOTE_PROVENANCE
                  // The split exists because the two halves answer to different
                  // chords, and the tail's pitch was resolved against the one at
                  // the boundary. Copying the head's degree would have the tail
                  // name the chord it was split away from.
                  tail.prov_lookup_tick = boundary;
                  tail.prov_chord_degree = harmony.getChordDegreeAt(boundary);
                  if (tail.note != note.note) {
                    tail.addTransformStep(TransformStepType::ChordToneSnap, note.note, tail.note, 0,
                                          0);
                  }
#endif
                  split_tails.push_back(tail);
                }
              }
            }
          }

          if (resolved >= 0) {
            candidate = static_cast<uint8_t>(resolved);
            cleared_candidate_is_consonant = true;
          }
          // resolved < 0: keep snapped pitch (clash > dropped onset; the
          // frozen bar must keep the previous bar's rhythm)
        }
        // The pitch this step settled on, before the refinements below reshape
        // it. Kept so the last of them can hand it back rather than ship an
        // interval that was already known to be avoidable.
        const uint8_t cleared_candidate = candidate;

        // Keep a chord stack a chord. The snap above answers for one note in
        // isolation, so the second and later members of an onset can duplicate
        // a pitch class already sounding -- and the voice that would have
        // carried the third is exactly the one that gets absorbed. Re-resolve
        // against what this onset already sounds; a duplicate is kept only when
        // no consonant distinct chord tone exists, since a doubled voice still
        // beats a clash or a dropped note.
        if (onset_note_count > 1 && pitchClassTaken(&onset_taken_pcs, candidate)) {
          int distinct =
              findConsonantChordTone(harmony, candidate, wanted, note.start_tick, note.duration,
                                     fb.role, range_low, note_range_high, &onset_taken_pcs);
          if (distinct >= 0 && !pitchClassTaken(&onset_taken_pcs, static_cast<uint8_t>(distinct))) {
            candidate = static_cast<uint8_t>(distinct);
          }
        }
        // Keeping the onset's pitch classes distinct is not the same as keeping
        // them apart: two different chord tones can still land a step or a
        // half-step from each other once the snap has answered for each voice on
        // its own, and no detector downstream compares two notes of one track.
        //
        // What has to be clear of the candidate is every voice of this track
        // still sounding when it starts, not only the ones that start with it.
        // A strum is one chord struck across a few ticks and a sustain runs into
        // the note after it; both are voices heard together, and a stack keyed on
        // an exact onset sees neither. The bar's notes are resolved in time
        // order, so the ones before this index are already final.
        std::vector<uint8_t> sounding = onset_pitches;
        for (size_t prior : bar_note_indices) {
          if (prior == idx) break;
          const NoteEvent& earlier = notes[prior];
          if (earlier.start_tick >= note.start_tick) break;
          if (earlier.start_tick + earlier.duration <= note.start_tick) continue;
          sounding.push_back(earlier.note);
        }
        candidate = clearOfOnsetVoices(harmony, candidate, note.start_tick, sounding, range_low,
                                       note_range_high);
        onset_taken_pcs.push_back(static_cast<uint8_t>(candidate % 12));
        onset_pitches.push_back(candidate);

        // Break long same-pitch runs: re-quantization collapses copied
        // contours onto the nearest chord tone, producing monotone lines.
        // A bass repeating its chord's root is the pulse the bass writers play,
        // not a collapsed contour, and breaking it moves the downbeat off the root.
        bool is_stack = (onset_note_count > 1);
        const bool bass_states_root =
            fb.role == TrackRole::Bass &&
            candidate % 12 == degreeToRoot(harmony.getChordDegreeAt(note.start_tick), Key::C) % 12;
        if (!is_stack && !bass_states_root && has_prev && candidate == prev_pitch &&
            same_run >= kMaxFrozenSameRun) {
          candidate = diversifyRepeatedChordTone(harmony, candidate, prev_pitch, wanted,
                                                 note.start_tick, note.duration, fb.role, range_low,
                                                 note_range_high, sounding);
        }

        // A bass note that states the vocal's pitch class just below it stops
        // supporting the melody and starts shadowing it. The bass writer clears
        // this when it chooses a pitch, and the interval rules cannot re-ask it
        // here: an octave is consonant, so every step above is free to land on
        // the doubling and none of them objects.
        //
        // It is asked last because the steps above refine a pitch rather than
        // decide one -- separating the onset's voices, breaking a repeated run.
        // Asked before them, its answer is refined away: the clearing moves the
        // re-seated note back onto the pitch class the vocal is already
        // singing. The replacement is put through the same separation, so
        // nothing this pass established is given up to get it, and the snapped
        // pitch is kept when no chord tone answers both -- a doubled bass is a
        // weaker line, a wrong one is a wrong chord.
        //
        // The bass writer clears it an octave down (separateFromVocalDoubling),
        // which keeps the note's function; another chord tone is the fallback.
        Tick next_onset = fb.bar_start + TICKS_PER_BAR;
        for (size_t later : bar_note_indices) {
          if (notes[later].start_tick > note.start_tick) {
            next_onset = notes[later].start_tick;
            break;
          }
        }
        if (fb.role == TrackRole::Bass &&
            doublesVocalPitchClass(harmony, candidate, note.start_tick, note.duration,
                                   next_onset)) {
          const int lowered = static_cast<int>(candidate) - 12;
          int cleared = -1;
          if (lowered >= range_low &&
              !doublesVocalPitchClass(harmony, static_cast<uint8_t>(lowered), note.start_tick,
                                      note.duration, next_onset) &&
              harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(lowered), note.start_tick,
                                                 note.duration, fb.role)) {
            cleared = lowered;
          } else {
            cleared = findConsonantChordTone(harmony, candidate, wanted, note.start_tick,
                                             note.duration, fb.role, range_low, note_range_high,
                                             &onset_taken_pcs, next_onset);
          }
          if (cleared >= 0) {
            uint8_t settled =
                clearOfOnsetVoices(harmony, static_cast<uint8_t>(cleared), note.start_tick,
                                   sounding, range_low, note_range_high);
            if (!doublesVocalPitchClass(harmony, settled, note.start_tick, note.duration,
                                        next_onset)) {
              candidate = settled;
              // The onset's record was written before this step, so correct it
              // rather than leave the following voices avoiding a pitch that is
              // no longer here.
              onset_taken_pcs.back() = static_cast<uint8_t>(candidate % 12);
              onset_pitches.back() = candidate;
            }
          }
        }

        // Asked last, for the reason the doubling check above is asked last: the
        // steps in between refine a pitch rather than decide one, and each reads
        // a single question -- this onset's other voices, a repeated run, the
        // vocal's pitch class. None of them asks the other tracks again, so a
        // refinement can seat a voice on an interval no screen has looked at,
        // and the one pitch known to be clear of the other tracks is given up to
        // get it. A frozen bar keeps the previous bar's rhythm either way, so
        // what is decided here is only which pitch the note states.
        if (cleared_candidate_is_consonant && candidate != cleared_candidate &&
            !harmony.isConsonantWithOtherTracks(candidate, note.start_tick, note.duration,
                                                fb.role)) {
          candidate = cleared_candidate;
        }

#ifdef MIDISKETCH_NOTE_PROVENANCE
        if (note.note != candidate) {
          note.addTransformStep(TransformStepType::ChordToneSnap, note.note, candidate, 0, 0);
        }
#endif
        note.note = candidate;

        if (is_stack) {
          // Reset run tracking after a chord stack
          has_prev = false;
          same_run = 0;
        } else if (has_prev && candidate == prev_pitch) {
          ++same_run;
        } else {
          prev_pitch = candidate;
          same_run = 1;
          has_prev = true;
        }
      }

      // Give a strum back the order its pick travelled in. The loop above
      // decides one voice at a time and cannot see the voices it has not
      // reached, so a shape copied rising can come out with its second string
      // above its third: the right notes, played in an order no hand produces.
      //
      // What is corrected here is only which voice states which pitch. The
      // pitches themselves were each accepted against the chord, the vocal and
      // every other track, and a permutation of them sounds all of the same
      // ones -- so the order can be restored without asking any of those
      // questions again. Where the copied shape was not ordered to begin with
      // there is no order to restore, and the strum is left as it is.
      for (size_t start = 0; start < bar_note_indices.size();) {
        size_t end = start + 1;
        while (end < bar_note_indices.size() &&
               notes[bar_note_indices[end]].start_tick ==
                   notes[bar_note_indices[end - 1]].start_tick + kStringRakeTicks) {
          ++end;
        }
        const size_t voices = end - start;
        if (voices < 2) {
          start = end;
          continue;
        }
        bool rising = true;
        bool falling = true;
        for (size_t i = start + 1; i < end; ++i) {
          if (incoming_pitches[i] <= incoming_pitches[i - 1]) rising = false;
          if (incoming_pitches[i] >= incoming_pitches[i - 1]) falling = false;
        }
        if (rising || falling) {
          std::vector<uint8_t> resolved;
          resolved.reserve(voices);
          for (size_t i = start; i < end; ++i) {
            resolved.push_back(notes[bar_note_indices[i]].note);
          }
          std::sort(resolved.begin(), resolved.end());
          if (falling) {
            std::reverse(resolved.begin(), resolved.end());
          }
          for (size_t i = start; i < end; ++i) {
            NoteEvent& voice = notes[bar_note_indices[i]];
            const uint8_t ordered = resolved[i - start];
            if (voice.note == ordered) continue;
#ifdef MIDISKETCH_NOTE_PROVENANCE
            voice.addTransformStep(TransformStepType::ChordToneSnap, voice.note, ordered, 0, 0);
#endif
            voice.note = ordered;
          }
        }
        start = end;
      }

      // Append tail segments from cross-boundary splits (deferred to avoid
      // invalidating note references during the loop above). Like the
      // frozen-bar copies themselves, these are appended unsorted; downstream
      // consumers sort by start tick.
      for (const auto& tail : split_tails) {
        notes.push_back(tail);
      }

      // Refresh this role before moving to the next frozen bar. A song can
      // freeze several roles in the same bar, and every consonance query and
      // candidate search above reads the registry: without this, the roles
      // resolved later in the list answer against the pitches this bar held
      // before it was re-quantized, so a real clash passes or a good candidate
      // is rejected against a note that is no longer sounding.
      harmony.clearNotesForTrack(fb.role);
      harmony.registerTrack(song.track(fb.role), fb.role);
      for (TrackRole pending : pending_roles) {
        harmony.clearNotesForTrack(pending);
        harmony.registerTrack(song.track(pending), pending);
      }
    }

    // A frozen chord bar is a copy made without asking the destination bar's
    // vocal or the voices it already holds. A same-tick repeat is dropped; a voice that sounds the
    // vocal's pitch or sits above it moves by octaves, so the pitch class the freeze copied
    // survives; failing that, to the nearest clear chord tone. A voice with no place is dropped,
    // since a chord above the melody is the worse of the two.
    bool chord_frozen = false;
    for (const auto& fb : frozen_bars) {
      if (fb.role != TrackRole::Chord) continue;
      chord_frozen = true;
      auto& chord_notes = song.chord().notes();
      for (size_t idx = 0; idx < chord_notes.size(); ++idx) {
        NoteEvent& note = chord_notes[idx];
        if (note.duration == 0 || note.start_tick < fb.bar_start || note.start_tick >= fb.bar_end) {
          continue;
        }
        const Tick note_end = note.start_tick + note.duration;
        const uint8_t vocal_low =
            harmony.getLowestPitchForTrackInRange(note.start_tick, note_end, TrackRole::Vocal);
        auto isTakenAtOnset = [&](uint8_t pitch) {
          for (size_t other = 0; other < chord_notes.size(); ++other) {
            if (other != idx && chord_notes[other].duration != 0 &&
                chord_notes[other].start_tick == note.start_tick &&
                chord_notes[other].note == pitch) {
              return true;
            }
          }
          return false;
        };
        auto isClear = [&](uint8_t pitch) {
          return (vocal_low == 0 ||
                  (pitch <= vocal_low &&
                   !vocalSoundsPitch(harmony, pitch, note.start_tick, note_end))) &&
                 !isTakenAtOnset(pitch);
        };
        // The copy collapsed two voices onto one pitch: the first stands for both.
        bool repeats = false;
        for (size_t other = 0; other < idx && !repeats; ++other) {
          repeats = chord_notes[other].duration != 0 &&
                    chord_notes[other].start_tick == note.start_tick &&
                    chord_notes[other].note == note.note;
        }
        if (repeats) {
          note.duration = 0;
          continue;
        }
        const bool crosses_vocal =
            vocal_low != 0 && (note.note > vocal_low ||
                               vocalSoundsPitch(harmony, note.note, note.start_tick, note_end));
        if (!crosses_vocal) continue;
        // Nearest octave of the copied pitch that is clear and consonant.
        int best = -1;
        for (int octave = 1; octave <= 3 && best < 0; ++octave) {
          for (int sign : {-1, 1}) {
            const int moved = static_cast<int>(note.note) + sign * 12 * octave;
            if (moved < CHORD_LOW || moved > CHORD_HIGH) continue;
            const uint8_t candidate = static_cast<uint8_t>(moved);
            if (isClear(candidate) &&
                harmony.isConsonantWithOtherTracks(candidate, note.start_tick, note.duration,
                                                   TrackRole::Chord)) {
              best = moved;
              break;
            }
          }
        }
        // Failing that, the nearest tone of the sounding chord that is clear.
        if (best < 0) {
          int best_distance = 128;
          for (int pitch_class : harmony.getChordTonesAt(note.start_tick)) {
            if (pitch_class < 0) continue;
            for (int moved = pitch_class; moved <= CHORD_HIGH; moved += 12) {
              if (moved < CHORD_LOW) continue;
              const uint8_t candidate = static_cast<uint8_t>(moved);
              const int distance = std::abs(moved - static_cast<int>(note.note));
              if (distance < best_distance && isClear(candidate) &&
                  harmony.isConsonantWithOtherTracks(candidate, note.start_tick, note.duration,
                                                     TrackRole::Chord)) {
                best = moved;
                best_distance = distance;
              }
            }
          }
        }
        if (best < 0) {
          note.duration = 0;
          continue;
        }
#ifdef MIDISKETCH_NOTE_PROVENANCE
        note.addTransformStep(TransformStepType::VocalAvoid, note.note, static_cast<uint8_t>(best),
                              vocal_low, 0);
#endif
        note.note = static_cast<uint8_t>(best);
      }
    }
    if (chord_frozen) {
      auto& chord_notes = song.chord().notes();
      chord_notes.erase(std::remove_if(chord_notes.begin(), chord_notes.end(),
                                       [](const NoteEvent& note) { return note.duration == 0; }),
                        chord_notes.end());
      harmony.clearNotesForTrack(TrackRole::Chord);
      harmony.registerTrack(song.chord(), TrackRole::Chord);
    }

    // Pass 3: Fit the frozen bars to their neighbours.
    //
    // Freezing replaces a bar with a copy of the one before it, and every note
    // length around the seam was written for music that is no longer there. A
    // copied note keeps the length it had in the bar it came from: inside the
    // bar that is exactly right, since the copy reproduces the source's spacing
    // note for note, but a note running past the bar was fitted to whatever
    // followed the *source* bar. The note before the bar has the mirror
    // problem, having been fitted to the content the freeze just discarded. A
    // riff note written to end on an onset a bar and a half away then sounds
    // over one half a bar away, which is how a single-line motif ends up
    // playing over itself. Only lengths change here, so a frozen bar keeps the
    // rhythm it was copied for.
    //
    // Deferred to the end because a neighbouring bar can be frozen too, and its
    // own copy decides where the onsets around this one actually fall.
    for (const auto& fb : frozen_bars) {
      auto& notes = song.track(fb.role).notes();
      const ITrackBase* track_generator_for_fit = getTrackGenerator(fb.role);
      auto clipBefore = [&notes](Tick boundary, Tick region_start, Tick region_end) {
        Tick onset = 0;
        bool found = false;
        for (const auto& note : notes) {
          if (note.start_tick < boundary) continue;
          if (!found || note.start_tick < onset) {
            onset = note.start_tick;
            found = true;
          }
        }
        if (!found) return;
        for (auto& note : notes) {
          if (note.start_tick < region_start || note.start_tick >= region_end) continue;
          if (note.start_tick >= onset) continue;
          if (note.start_tick + note.duration <= onset) continue;
          note.duration = onset - note.start_tick;
        }
      };
      // Notes inside the frozen bar, against the first onset after it.
      clipBefore(fb.bar_end, fb.bar_start, fb.bar_end);
      // Notes before the frozen bar, against the first onset the copy placed.
      clipBefore(fb.bar_start, 0, fb.bar_start);

      // A copied length was fitted to the source bar's harmony, and the bar it
      // lands in does not have to change chord where the source bar did. Pass 2
      // re-asks the pitch question against this bar; the length question changed
      // with it, and a note whose source stopped cleanly at its own chord change
      // can sit straight across the one here. The copy bypasses createNote, so
      // nothing else asks.
      //
      // Ask it the way the note's own track asks: the generator states one
      // boundary policy and every note it writes is created under that policy,
      // so reading it back is the same question rather than a stricter one.
      // Chord and Guitar never leave a voice over the next chord; Bass and Motif
      // may when the pitch belongs there; Vocal is the axis and is left alone.
      const ChordBoundaryPolicy policy = track_generator_for_fit
                                             ? track_generator_for_fit->getChordBoundaryPolicy()
                                             : ChordBoundaryPolicy::None;
      if (policy != ChordBoundaryPolicy::None) {
        for (auto& note : notes) {
          if (note.start_tick < fb.bar_start || note.start_tick >= fb.bar_end) continue;
          const ChordBoundaryInfo info =
              harmony.analyzeChordBoundary(note.note, note.start_tick, note.duration);
          if (info.boundary_tick == 0 || info.overlap_ticks < kPassingToneOverlap) continue;
          if (policy != ChordBoundaryPolicy::ClipAtBoundary &&
              info.safety != CrossBoundarySafety::NonChordTone &&
              info.safety != CrossBoundarySafety::AvoidNote) {
            continue;
          }
          if (info.safe_duration == 0 || info.safe_duration >= note.duration) continue;
#ifdef MIDISKETCH_NOTE_PROVENANCE
          note.addTransformStep(TransformStepType::ChordBoundaryClip,
                                static_cast<uint8_t>(std::min<Tick>(note.duration, 255)),
                                static_cast<uint8_t>(std::min<Tick>(info.safe_duration, 255)),
                                info.next_degree, 0);
#endif
          note.duration = info.safe_duration;
        }
      }
    }

    // Leave the registry describing what the song now contains, so the next
    // consumer does not evaluate pitches and lengths that no longer exist.
    for (TrackRole role : kVoiceLimitPriority) {
      harmony.clearNotesForTrack(role);
      harmony.registerTrack(song.track(role), role);
    }
  }
}

}  // namespace midisketch
