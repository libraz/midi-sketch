/**
 * @file generator.h
 * @brief Main MIDI generator class for complete song creation.
 */

#ifndef MIDISKETCH_CORE_GENERATOR_H
#define MIDISKETCH_CORE_GENERATOR_H

#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "core/coordinator.h"
#include "core/emotion_curve.h"
#include "core/i_harmony_context.h"
#include "core/motif.h"
#include "core/post_processing_pipeline.h"
#include "core/production_blueprint.h"
#include "core/section_types.h"
#include "core/song.h"
#include "core/types.h"
#include "track/vocal/vocal_analysis.h"

namespace midisketch {

/**
 * @brief Main generator class for MIDI content creation.
 *
 * Creates 8 tracks: Vocal, Chord, Bass, Drums, Motif, Arpeggio, Aux, SE.
 *
 * Workflows:
 * - generate(): Standard (Chord→Bass→Vocal)
 * - generateWithVocal(): Vocal-first (Vocal→Bass→Chord)
 * - generateVocal() + generateAccompanimentForVocal(): Trial-and-error
 */
class Generator {
 public:
  Generator();

  /**
   * @brief Construct with injected HarmonyCoordinator (for testing).
   * @param harmony_context Custom harmony coordinator implementation
   */
  explicit Generator(std::unique_ptr<IHarmonyCoordinator> harmony_context);

  /// @name Standard Generation
  /// @{

  /**
   * @brief Generate all tracks with the given parameters.
   * @param params Generation parameters (key, tempo, mood, etc.)
   */
  void generate(const GeneratorParams& params);

  /**
   * @brief Generate all tracks from a SongConfig.
   * @param config Song configuration with all settings
   */
  void generateFromConfig(const SongConfig& config);

  /// @}
  /// @name Vocal-First Generation (Trial-and-Error Workflow)
  /// @{

  /**
   * @brief Generate only the vocal track without accompaniment.
   * @param params Generation parameters
   */
  void generateVocal(const GeneratorParams& params);

  /**
   * @brief Generate accompaniment tracks for existing vocal.
   * @pre Must be called after generateVocal() or generateWithVocal()
   */
  void generateAccompanimentForVocal();

  /**
   * @brief Generate accompaniment tracks with configuration.
   *
   * Generates: Aux → Bass → Chord → Drums → Arpeggio → Motif → SE
   * Accompaniment adapts to existing vocal.
   *
   * @param config Accompaniment configuration
   * @pre Must have existing vocal (call generateVocal() first)
   */
  void generateAccompanimentForVocal(const AccompanimentConfig& config);

  /**
   * @brief Regenerate vocal track with a new seed.
   *
   * Under RhythmSync the motif is regenerated with the vocal, so the accompaniment
   * voiced against the old motif is cleared; call generateAccompanimentForVocal()
   * to voice a new one. Other paradigms keep the accompaniment.
   * @param new_seed New random seed (0 = auto-generate from clock)
   */
  void regenerateVocal(uint32_t new_seed = 0);

  /**
   * @brief Regenerate vocal track with new configuration.
   *
   * Clears the accompaniment when the RhythmSync motif is regenerated, as the
   * seed overload does; keep_motif keeps both.
   * @param config Vocal configuration with all parameters
   */
  void regenerateVocal(const VocalConfig& config);

  /**
   * @brief Regenerate vocal track with new configuration over the updated SongConfig.
   *
   * The melody controls, vocal style and their override flags come from converting
   * @p updated, the SongConfig that already carries @p config, instead of being
   * re-derived over the current ones. Repeated calls therefore end where one
   * conversion of the final SongConfig would.
   * @param config Vocal configuration with all parameters
   * @param updated The song's SongConfig with @p config folded in
   */
  void regenerateVocal(const VocalConfig& config, const SongConfig& updated);

  /**
   * @brief Generate all tracks with vocal-first priority.
   *
   * Vocal→Bass→Chord order. Accompaniment adapts to melody.
   *
   * @param params Generation parameters
   */
  void generateWithVocal(const GeneratorParams& params);

  /**
   * @brief Set melody from saved MelodyData.
   * @param melody Saved melody data to restore, in sounding pitches
   * @return false, with the song unchanged, when a note sounds below the key and
   *         the modulation at its onset and so has no internal pitch
   */
  bool setMelody(const MelodyData& melody);

  /**
   * @brief Set custom vocal notes for accompaniment generation.
   *
   * Initializes the song structure and chord progression from params,
   * then replaces the vocal track with the provided notes.
   * Call generateAccompanimentForVocal() after this.
   *
   * @param params Generation parameters (for structure/chord setup)
   * @param notes The custom vocal, in sounding pitches
   * @return false, with no song held, when a note sounds below the key and the
   *         modulation at its onset and so has no internal pitch
   */
  bool setVocalNotes(const GeneratorParams& params, const std::vector<NoteEvent>& notes);

  /// Rewrites internal pitches into the pitches the song sounds at.
  void toSoundingPitches(std::vector<NoteEvent>& notes) const;

  /// Rewrites sounding pitches into the internal key; false, with @p notes
  /// unchanged, when one of them has no internal pitch.
  bool toInternalPitches(std::vector<NoteEvent>& notes) const;

  /**
   * @brief Regenerate accompaniment tracks with a new seed.
   *
   * Keeps current vocal, clears and regenerates all accompaniment tracks
   * (Aux, Bass, Chord, Drums, Arpeggio, Motif, SE) with the specified seed.
   *
   * @param new_seed New random seed for accompaniment (0 = auto-generate)
   * @pre Must have existing vocal (call generateVocal() first)
   */
  void regenerateAccompaniment(uint32_t new_seed = 0);

  /**
   * @brief Regenerate accompaniment tracks with configuration.
   *
   * Keeps current vocal, clears and regenerates all accompaniment tracks
   * with the specified configuration.
   *
   * @param config Accompaniment configuration
   * @pre Must have existing vocal (call generateVocal() first)
   */
  void regenerateAccompaniment(const AccompanimentConfig& config);

  /// @}
  /// @name Motif Control
  /// @{

  /**
   * @brief Regenerate motif track with a new seed.
   * @param new_seed New random seed (0 = auto)
   */
  void regenerateMotif(uint32_t new_seed = 0);

  /** @brief Get current motif data for saving. */
  MotifData getMotif() const;

  /** @brief Set motif from saved MotifData. */
  void setMotif(const MotifData& motif);

  /// @}
  /// @name Accessors
  /// @{

  /** @brief Get the generated song (const). */
  const Song& getSong() const { return song_; }

  /** @brief Get the generated song (mutable, for Strategy pattern). */
  Song& getSong() { return song_; }

  /** @brief Get current generation parameters. */
  const GeneratorParams& getParams() const { return params_; }

  /** @brief Get harmony context (for external collision checking). */
  const IHarmonyContext& getHarmonyContext() const { return *harmony_context_; }

  /** @brief Get harmony context (mutable, for Strategy pattern). */
  IHarmonyContext& getHarmonyContext() { return *harmony_context_; }

  /** @brief Get emotion curve (for track generation guidance). */
  const EmotionCurve& getEmotionCurve() const { return emotion_curve_; }

  /**
   * @brief Set modulation timing for the next generation's key change.
   *
   * Applies once, to the next generate() whose params leave modulation at None.
   *
   * @param timing When to modulate (None, LastChorus, AfterBridge)
   * @param semitones Steps to modulate up (1-4, typically 2)
   */
  void setModulationTiming(ModulationTiming timing, int8_t semitones = 2) {
    params_.modulation_timing = timing;
    params_.modulation_semitones = semitones;
    pending_modulation_ = std::make_pair(timing, semitones);
  }

  /** @brief Get warnings generated during last generation.
   *  @return Vector of warning messages */
  const std::vector<std::string>& getWarnings() const { return warnings_; }

  /** @brief Check if there are any warnings. */
  bool hasWarnings() const { return !warnings_.empty(); }

  /** @brief Clear all warnings. */
  void clearWarnings() { warnings_.clear(); }

  /// @}
  /// @name Accessors
  /// @{

  /** @brief Get resolved blueprint ID after generation.
   *  @return Blueprint ID (0-9), or 0 if not generated */
  uint8_t resolvedBlueprintId() const { return resolved_blueprint_id_; }

  /** @brief Seed the song's structure and harmony were generated with.
   *
   *  Partial regenerations re-roll their own tracks without changing it. */
  uint32_t generationSeed() const { return generation_seed_; }

  /** @brief Whether generate() of the accepted parameters at generationSeed()
   *  reproduces the song as it stands.
   *
   *  False after any partial regeneration, a caller-supplied vocal, a seeded or
   *  configured accompaniment pass, or a vocal-only song. */
  bool isReplayable() const { return replayable_; }

  /** @brief Get pre-computed drum grid for RhythmSync paradigm.
   *  @return Pointer to DrumGrid, or nullptr if not RhythmSync */
  const DrumGrid* getDrumGrid() const {
    return drum_grid_.has_value() ? &drum_grid_.value() : nullptr;
  }

  /// @}
  /// @name Vocal-First Refinement
  /// @{

  /**
   * @brief Represents a clash between vocal and accompaniment tracks.
   *
   * Used by refineVocalForAccompaniment() to identify and resolve conflicts.
   */
  struct VocalClash {
    Tick tick;                 ///< Position of the clash
    uint8_t vocal_pitch;       ///< Current vocal pitch
    uint8_t clashing_pitch;    ///< Pitch from accompaniment track
    TrackRole clashing_track;  ///< Which track is clashing
    uint8_t suggested_pitch;   ///< Suggested safe pitch
  };

  /**
   * @brief Refine vocal track after accompaniment generation.
   *
   * Detects clashes between vocal and accompaniment under the collision
   * detector's pair verdict (isClashingPair, so a 7th or 9th the sounding chord
   * owns is kept), and moves each clashing vocal note at most once per iteration
   * to a candidate the same detector accepts.
   * Called automatically at the end of generateWithVocal().
   *
   * @param max_iterations Maximum refinement passes (default 2)
   * @return Number of notes adjusted
   */
  int refineVocalForAccompaniment(int max_iterations = 2);

  /// @}

 private:
  /// @name State
  /// @{
  GeneratorParams params_;  ///< Current generation parameters
  Song song_;               ///< Generated song data
  std::unique_ptr<IHarmonyCoordinator>
      harmony_context_;  ///< Harmony coordinator for collision avoidance

  /// Blueprint state
  uint8_t resolved_blueprint_id_ = 0;               ///< Resolved blueprint ID after selection
  const ProductionBlueprint* blueprint_ = nullptr;  ///< Pointer to selected blueprint
  bool blueprint_explicit_ = false;                 ///< The caller named the blueprint
  uint32_t generation_seed_ = 0;  ///< Seed the song was generated with; regenerations keep it
  GeneratorParams base_params_;   ///< Parameters the song was accepted with, before any derivation
  VocalConfig vocal_updates_;     ///< Vocal updates folded together since those parameters
  bool replayable_ = false;       ///< See isReplayable()
  /// Only generateVocal() has run since the parameters were accepted, so adding the
  /// accompaniment completes the song generate() would have produced.
  bool vocal_first_pending_ = false;
  /// Seed of the harmony plan the vocal was written against: the generation seed,
  /// or a RhythmSync take's seed, which re-plans. Every accompaniment pass plans
  /// under it, so the accompaniment seed changes the playing, never the harmony.
  uint32_t harmony_plan_seed_ = 0;

  /// Modulation set by setModulationTiming() and not yet consumed by a generation
  std::optional<std::pair<ModulationTiming, int8_t>> pending_modulation_;

  /// RhythmSync state
  std::optional<DrumGrid> drum_grid_;  ///< Drum grid for RhythmSync (pre-computed)

  /// Emotion curve for song-wide emotional planning
  EmotionCurve emotion_curve_;  ///< Planned emotional arc

  /// Cached vocal analysis (lazily computed, invalidated on new generation)
  std::optional<VocalAnalysis> vocal_analysis_cache_;

  /// Coordinator for track generation
  std::unique_ptr<Coordinator> coordinator_;

  /// Post-processing pipeline for section transitions/expression
  PostProcessingPipeline post_pipeline_;
  /// @}

  // Call/SE and Modulation settings are stored directly in params_.
  // See GeneratorParams::se_enabled, call_enabled, call_notes_enabled,
  // intro_chant, mix_pattern, call_density, modulation_timing, modulation_semitones.

  /// @name Warnings
  /// @{
  std::vector<std::string> warnings_;  ///< Accumulated warnings during generation
  /// @}

  /// @brief Get or compute cached vocal analysis.
  /// Returns nullptr if vocal track is empty.
  const VocalAnalysis* getCachedVocalAnalysis();

  /// @brief Invalidate cached vocal analysis (call when vocal track changes).
  void invalidateVocalAnalysisCache() { vocal_analysis_cache_.reset(); }

  /// @name Generation Phase Helpers
  /// @{

  /** @brief Accept incoming params while preserving pre-set state.
   *
   *  A modulation set via setModulationTiming() since the last generation fills
   *  incoming params that leave modulation at None, and is then consumed.
   *
   *  @param params Incoming generation parameters */
  void acceptParams(const GeneratorParams& params);

  /** @brief Initialize all generation state (seed, blueprint, BPM, structure).
   *  @return Resolved BPM value */
  uint16_t initializeGenerationState();

  /** @brief Generate all tracks via Coordinator.
   *  Prepares params and calls coordinator_->generateAllTracks(). */
  void generateAllTracksViaCoordinator();

  /** @brief Shared body of the VocalConfig overloads of regenerateVocal().
   *  @param updated Updated SongConfig, or nullptr to re-derive over the current parameters */
  void regenerateVocalImpl(const VocalConfig& config, const SongConfig* updated);

  /** @brief Replace the vocal take with one generated from @p seed.
   *  @param regenerate_motif Regenerate the RhythmSync motif axis too, which clears
   *  the accompaniment voiced against the old one */
  void regenerateVocalTake(uint32_t seed, bool regenerate_motif);

  /** @brief Apply all post-processing effects.
   *  Staggered entry, layer schedule, dynamics, expression, humanization. */
  void applyPostProcessingEffects();

  /// @}
  /// @name Initialization Helpers (reduce code duplication)
  /// @{

  /** @brief Initialize blueprint from seed.
   *  Selects blueprint, copies settings to params_, forces drums if required. */
  void initializeBlueprint(uint32_t seed);

  /** @brief Configure motif parameters for RhythmSync paradigm.
   *  Sets rhythm_density=Driving, note_count=8, length=1bar. */
  void configureRhythmSyncMotif();

  /** @brief Configure motif parameters for Behavioral Loop mode.
   *  Sets rhythm_density=Driving, note_count=8, length=1bar for tight loops. */
  void configureAddictiveMotif();

  /** @brief Warn about explicit melody controls the selected vocal rhythm path does not read. */
  void warnInactiveMelodyControls();

  /** @brief Validate and normalize vocal range parameters.
   *  Swaps low/high if inverted, clamps to valid MIDI range. */
  void validateVocalRange();

  /** @brief Resolve BPM through resolveTempo() and store it.
   *
   *  Stores the result in params_.bpm and song_.setBpm().
   *
   *  @return Resolved BPM value */
  uint16_t resolveAndClampBpm();

  /** @brief Apply AccompanimentConfig to params_ and internal state.
   *  @param config Accompaniment configuration to apply */
  void applyAccompanimentConfig(const AccompanimentConfig& config);

  /** @brief Clear all accompaniment tracks and re-register vocal.
   *  Clears: Aux, Bass, Chord, Drums, Arpeggio, Motif, SE */
  void clearAccompanimentTracks();

  /** @brief Build song structure from params and blueprint.
   *  An explicit form selects its pattern; a long implicit RhythmLock duration
   *  keeps its sized blueprint flow when the call-reserved bar budget holds it.
   *  @param bpm Resolved BPM value
   *  @return Vector of sections */
  std::vector<Section> buildSongStructure(uint16_t bpm);

  /// @}
  /// @name RhythmSync Methods
  /// @{

  /** @brief Pre-compute drum grid for RhythmSync paradigm.
   *  Called before vocal generation, does NOT generate drum notes. */
  void computeDrumGrid();

  /// @}

  /// @brief Build a FullTrackContext pre-filled with common fields.
  ///
  /// Sets song, params, rng, harmony to reduce boilerplate across the
  /// multiple context construction sites in track generation methods.
  /// Callers may then set track-specific fields before passing to generators.
  ///
  /// @param track_rng The stream of the track being generated; must outlive the context
  /// @return Pre-filled FullTrackContext
  FullTrackContext buildBaseContext(std::mt19937& track_rng);

  /// @name Track Generation Methods
  /// Each generates a single track and registers notes with HarmonyContext
  /// @{
  /// @brief Background motif track.
  /// @param seed Seed the motif's stream is derived from
  void generateMotif(uint32_t seed);
  void generateAux();  ///< Auxiliary melody track
  /// @}

  /// @name Post-Processing Methods
  /// @{

  /**
   * @brief Detect clashes between vocal and accompaniment tracks.
   * @return Vector of VocalClash describing each clash with suggested fixes
   */
  std::vector<VocalClash> detectVocalAccompanimentClashes() const;

  /**
   * @brief Adjust vocal pitch at a specific tick.
   * @param tick Position to adjust
   * @param new_pitch New pitch value
   * @return true if adjustment was made
   */
  bool adjustVocalPitchAt(Tick tick, uint8_t new_pitch);

  /** @brief Apply layer schedule to remove notes from inactive bars.
   *
   *  For sections with layer_events, removes notes from bars where the
   *  corresponding track is not yet active (or has been removed).
   *  Works as post-processing after all tracks are generated.
   */
  void applyLayerSchedule();

  /** @brief Resolve chord-arpeggio clashes for BGM-only mode. */
  void resolveArpeggioChordClashes();

  /** @brief Rebuild motif track from stored pattern data. */
  void rebuildMotifFromPattern();

  /** @brief Calculate modulation point and amount from structure/mood. */
  void calculateModulation();

  /// Plan tempo map for ritardando in outro sections.
  void planTempoMap();

  /**
   * @brief Resolve seed value (0 = generate from system clock).
   * @param seed Input seed (0 for auto)
   * @return Resolved seed value
   */
  uint32_t resolveSeed(uint32_t seed);

  /// @}
};

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_GENERATOR_H
