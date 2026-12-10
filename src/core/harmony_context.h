/**
 * @file harmony_context.h
 * @brief Facade for inter-track harmonic coordination.
 *
 * HarmonyContext is a Facade that composes two specialized classes:
 * - ChordProgressionTracker: chord progression timing and lookup
 * - TrackCollisionDetector: note registration and collision detection
 */

#ifndef MIDISKETCH_CORE_HARMONY_CONTEXT_H
#define MIDISKETCH_CORE_HARMONY_CONTEXT_H

#include <vector>

#include "core/chord_progression_tracker.h"
#include "core/i_harmony_context.h"
#include "core/track_collision_detector.h"
#include "core/types.h"

namespace midisketch {

class Arrangement;
class MidiTrack;
struct ChordProgression;

/**
 * @brief Facade for inter-track harmonic coordination.
 *
 * Composes ChordProgressionTracker and TrackCollisionDetector
 * to provide a unified interface for track generation coordination.
 *
 * Responsibilities (delegated to composed classes):
 * - Chord progression tracking → ChordProgressionTracker
 * - Note registration and collision detection → TrackCollisionDetector
 */
class HarmonyContext : public IHarmonyContext {
 public:
  HarmonyContext() = default;
  ~HarmonyContext() override = default;

  // =========================================================================
  // IHarmonyContext interface implementation
  // =========================================================================

  void initialize(const Arrangement& arrangement, const ChordProgression& progression,
                  Mood mood) override;

  int8_t getChordDegreeAt(Tick tick) const override;

  ChordTones getChordTonesAt(Tick tick) const override;

  ChordExtension getChordExtensionAt(Tick tick) const override;

  bool hasChordExtensionAt(Tick tick) const override;

  float getVocalTensionUsage() const override { return vocal_tension_usage_; }

  void registerNote(Tick start, Tick duration, uint8_t pitch, TrackRole track) override;

  void registerTrack(const MidiTrack& track, TrackRole role) override;

  bool isConsonantWithOtherTracks(uint8_t pitch, Tick start, Tick duration, TrackRole exclude,
                                  bool allow_accented_nct = false) const override;

  CollisionInfo getCollisionInfo(uint8_t pitch, Tick start, Tick duration,
                                 TrackRole exclude) const override;

  Tick getNextChordChangeTick(Tick after) const override;

  Tick getNextChordEntryTick(Tick after) const override;

  ChordBoundaryInfo analyzeChordBoundary(uint8_t pitch, Tick start, Tick duration) const override;

  void clearNotes() override;

  void clearNotesForTrack(TrackRole track) override;

  std::vector<int> getPitchClassesFromTrackAt(Tick tick, TrackRole role) const override;

  std::vector<int> getPitchClassesFromTrackInRange(Tick start, Tick end,
                                                   TrackRole role) const override;

  void registerSecondaryDominant(Tick start, Tick end, int8_t degree) override;

  void registerChordExtension(Tick start, Tick end, ChordExtension extension) override;

  void registerVocalTensionUsage(float usage) override { vocal_tension_usage_ = usage; }

  void registerChordReplacement(Tick start, Tick end, int8_t degree, ChordExtension extension,
                                bool secondary_dominant) override;

  void restateChordSpan(Tick source, Tick target, Tick length) override;

  bool isSecondaryDominantAt(Tick tick) const override;

  SectionPlace getSectionPlaceAt(Tick tick) const override;

  std::string dumpNotesAt(Tick tick, Tick range_ticks = 1920) const override;

  CollisionSnapshot getCollisionSnapshot(Tick tick, Tick range_ticks = 1920) const override;

  Tick getMaxSafeEnd(Tick note_start, uint8_t pitch, TrackRole exclude,
                     Tick desired_end) const override;

  std::vector<int> getSoundingPitchClasses(Tick start, Tick end, TrackRole exclude) const override;

  std::vector<uint8_t> getSoundingPitches(Tick start, Tick end, TrackRole exclude) const override;

  std::vector<uint8_t> getOnsetPitches(Tick start, Tick end, TrackRole exclude) const override;

  uint8_t getHighestPitchForTrackInRange(Tick start, Tick end, TrackRole role) const override;
  uint8_t getLowestPitchForTrackInRange(Tick start, Tick end, TrackRole role) const override;

  void registerPhantomNote(Tick start, Tick duration, uint8_t pitch, TrackRole track) override;
  void clearPhantomNotes() override;

  // =========================================================================
  // Component accessors (for advanced usage)
  // =========================================================================

  /// Access the chord progression tracker directly.
  const ChordProgressionTracker& chordTracker() const { return chord_tracker_; }

  /// Access the collision detector directly.
  const TrackCollisionDetector& collisionDetector() const { return collision_detector_; }

 private:
  ChordProgressionTracker chord_tracker_;
  TrackCollisionDetector collision_detector_;
  float vocal_tension_usage_ = 0.0f;
};

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_HARMONY_CONTEXT_H
