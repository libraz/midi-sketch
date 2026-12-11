/**
 * @file midisketch.h
 * @brief High-level API for MIDI generation.
 */

#ifndef MIDISKETCH_H
#define MIDISKETCH_H

#include "core/generator.h"
#include "core/song.h"
#include "core/types.h"
#include "midi/midi_writer.h"

namespace midisketch {

/// @brief High-level API wrapping Generator and MidiWriter.
///
/// Notes read or supplied as music (setVocalNotes(), getMelody(), setMelody(),
/// getMidi(), getEventsJson()) are in sounding pitch, which the generator's internal
/// C-major pitch maps to as `sounding = internal + key + (modulation_tick > 0 &&
/// start_tick >= modulation_tick ? modulation_semitones : 0)`. Analysis surfaces (the
/// dissonance report, the piano roll) stay in the internal key and state that offset;
/// so do the vocal_low / vocal_high bounds.
class MidiSketch {
 public:
  MidiSketch();
  ~MidiSketch();

  /**
   * @brief Generate MIDI with the given parameters.
   * @param params Generation parameters
   */
  void generate(const GeneratorParams& params);

  /**
   * @brief Generate MIDI from a SongConfig.
   * @param config Song configuration
   */
  void generateFromConfig(const SongConfig& config);

  /// @name Vocal-First Generation (Trial-and-Error Workflow)
  /// @{

  /**
   * @brief Generate only the vocal track without accompaniment.
   * @param config Song configuration
   */
  void generateVocal(const SongConfig& config);

  /**
   * @brief Regenerate vocal track with a new seed.
   *
   * Keeps the same chord progression and structure. Under RhythmSync the motif
   * is regenerated with the vocal and the accompaniment is cleared (call
   * generateAccompanimentForVocal() to voice a new one); other paradigms keep it.
   * The saved metadata keeps the song seed and is marked non-replayable.
   * @param new_seed New random seed (0 = auto-generate)
   */
  void regenerateVocal(uint32_t new_seed = 0);

  /**
   * @brief Regenerate vocal track with new configuration.
   *
   * Updates vocal parameters and generates a new melody. The accompaniment is
   * cleared under RhythmSync unless keep_motif is set, as in the seed overload.
   * @param config Vocal configuration with all parameters
   */
  void regenerateVocal(const VocalConfig& config);

  /**
   * @brief Generate accompaniment tracks for existing vocal.
   *
   * Uses current parameters from generateVocal() call.
   * Must be called after generateVocal() or generateWithVocal().
   */
  void generateAccompanimentForVocal();

  /**
   * @brief Generate accompaniment tracks with configuration.
   *
   * @param config Accompaniment configuration
   * @pre Must have existing vocal (call generateVocal() first)
   */
  void generateAccompanimentForVocal(const AccompanimentConfig& config);

  /**
   * @brief Regenerate accompaniment tracks with a new seed.
   *
   * Keeps current vocal, regenerates all accompaniment tracks
   * (Aux, Bass, Chord, Drums, etc.) with the specified seed.
   *
   * @param new_seed New random seed for accompaniment (0 = auto-generate)
   */
  void regenerateAccompaniment(uint32_t new_seed = 0);

  /**
   * @brief Regenerate accompaniment tracks with configuration.
   *
   * Keeps current vocal, regenerates all accompaniment tracks
   * with the specified configuration.
   *
   * @param config Accompaniment configuration
   */
  void regenerateAccompaniment(const AccompanimentConfig& config);

  /**
   * @brief Generate all tracks with vocal-first priority.
   *
   * Vocal → Aux → Bass → Chord → Drums order.
   * @param config Song configuration
   */
  void generateWithVocal(const SongConfig& config);

  /// @}

  /**
   * @brief Get current melody data (seed + notes).
   * @return MelodyData for saving/comparing candidates, in sounding pitches
   */
  MelodyData getMelody() const;

  /**
   * @brief Set melody from saved MelodyData.
   *
   * Pitches are sounding pitches, as getMelody() returns them.
   * The saved metadata is marked non-replayable. Accompaniment generated
   * afterwards keeps each note's pitch, onset and length; every note carries
   * the vocal's fixed velocity.
   * @param melody MelodyData to apply to vocal track
   * @return false, with the song unchanged, when a pitch sounds below the key and
   *         the modulation at its onset
   */
  bool setMelody(const MelodyData& melody);

  /**
   * @brief Set custom vocal notes for accompaniment generation.
   *
   * Initializes the song structure and chord progression from config,
   * then replaces the vocal track with the provided notes.
   * Call generateAccompanimentForVocal() after this to generate
   * accompaniment tracks that fit the custom vocal melody.
   *
   * Pitches are sounding pitches, as getEventsJson() returns them; each is read
   * in the internal key at its onset, so it comes back out unchanged. The saved
   * metadata is marked non-replayable.
   *
   * The accompaniment keeps each supplied note's pitch, onset and length and is
   * voiced against them; every supplied note carries the vocal's fixed velocity.
   *
   * @param config Song configuration (for structure/chord setup)
   * @param notes Vector of NoteEvent representing the custom vocal
   * @return false when a pitch sounds below the key and the modulation at its
   *         onset, which has no internal pitch; on refusal the handle holds no song
   */
  bool setVocalNotes(const SongConfig& config, const std::vector<NoteEvent>& notes);

  /**
   * @brief Set MIDI output format.
   * @param format MidiFormat::SMF1 or MidiFormat::SMF2
   */
  void setMidiFormat(MidiFormat format);

  /**
   * @brief Get current MIDI format.
   * @return Current MidiFormat
   */
  MidiFormat getMidiFormat() const;

  /**
   * @brief Get MIDI data as byte vector.
   * @return MIDI binary data
   */
  std::vector<uint8_t> getMidi() const;

  /**
   * @brief Get vocal preview MIDI (vocal + root bass only).
   *
   * Returns a minimal MIDI file containing only the vocal melody and
   * a simple bass line using chord root notes. Useful for vocal practice
   * or melody review without full accompaniment.
   *
   * @return MIDI binary data
   */
  std::vector<uint8_t> getVocalPreviewMidi() const;

  /**
   * @brief Get event data as JSON string.
   * @return JSON string for playback/display
   */
  std::string getEventsJson() const;

  /**
   * @brief Get generated song.
   * @return Reference to Song
   */
  const Song& getSong() const;

  /**
   * @brief Get generation parameters.
   * @return Reference to GeneratorParams
   */
  const GeneratorParams& getParams() const;

  /** @brief Get non-fatal warnings from the latest generation operation. */
  const std::vector<std::string>& getWarnings() const { return generator_.getWarnings(); }

  /**
   * @brief Get harmony context for piano roll safety API.
   * @return Reference to IHarmonyContext
   */
  const IHarmonyContext& getHarmonyContext() const;

  /**
   * @brief Get library version string.
   * @return Version string (e.g., "0.1.0")
   */
  static const char* version();

  /**
   * @brief Get resolved blueprint ID after generation.
   * @return Blueprint ID (0-9), or 255 if not generated
   */
  uint8_t resolvedBlueprintId() const { return generator_.resolvedBlueprintId(); }

 private:
  /**
   * @brief Rebuild MIDI and record its metadata, preferring the accumulated SongConfig.
   *
   * The only metadata recorder. Once a handle has been given a SongConfig, every
   * later state change keeps emitting config-carrying metadata; only handles
   * driven purely through GeneratorParams fall back to the params-only form.
   * A song the recorded inputs cannot reproduce is marked non-replayable.
   */
  void rebuildMidi();

  Generator generator_;
  MidiWriter midi_writer_;
  MidiFormat midi_format_ = kDefaultMidiFormat;
  /// Accumulated configuration of this handle, valid while has_config_ is true.
  SongConfig config_;
  bool has_config_ = false;
};

}  // namespace midisketch

#endif  // MIDISKETCH_H
