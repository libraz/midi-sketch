/**
 * @file drum_constants.h
 * @brief Common constants and utilities for drum generation.
 */

#ifndef MIDISKETCH_TRACK_DRUMS_DRUM_CONSTANTS_H
#define MIDISKETCH_TRACK_DRUMS_DRUM_CONSTANTS_H

#include "core/midi_track.h"
#include "core/note_source.h"
#include "core/section_types.h"
#include "core/timing_constants.h"
#include "core/track_velocity.h"
#include "core/types.h"

namespace midisketch {
namespace drums {

// ============================================================================
// GM Drum Map Constants
// ============================================================================

constexpr uint8_t BD = 36;          ///< Bass Drum
constexpr uint8_t SD = 38;          ///< Snare Drum
constexpr uint8_t SIDESTICK = 37;   ///< Side Stick
constexpr uint8_t HANDCLAP = 39;    ///< Hand Clap
constexpr uint8_t CHH = 42;         ///< Closed Hi-Hat
constexpr uint8_t FHH = 44;         ///< Foot Hi-Hat (pedal)
constexpr uint8_t OHH = 46;         ///< Open Hi-Hat
constexpr uint8_t CRASH = 49;       ///< Crash Cymbal
constexpr uint8_t RIDE = 51;        ///< Ride Cymbal
constexpr uint8_t TAMBOURINE = 54;  ///< Tambourine
constexpr uint8_t TOM_H = 50;       ///< High Tom
constexpr uint8_t TOM_M = 47;       ///< Mid Tom
constexpr uint8_t TOM_L = 45;       ///< Low Tom
constexpr uint8_t SHAKER = 82;      ///< Shaker (GM2)

// ============================================================================
// Timing Aliases
// ============================================================================

constexpr Tick EIGHTH = TICK_EIGHTH;
constexpr Tick SIXTEENTH = TICK_SIXTEENTH;

// ============================================================================
// Utility Functions
// ============================================================================

/// @brief Add a drum note to track with provenance tracking; it carries drumVelocity(note).
inline void addDrumNote(MidiTrack& track, Tick start, Tick duration, uint8_t note) {
  NoteEvent event;
  event.start_tick = start;
  event.duration = duration;
  event.note = note;
  event.velocity = drumVelocity(note);
#ifdef MIDISKETCH_NOTE_PROVENANCE
  event.prov_source = static_cast<uint8_t>(NoteSource::Drums);
  event.prov_lookup_tick = start;
  event.prov_chord_degree = -1;  // Drums don't have chord context
  event.prov_original_pitch = note;
#endif
  track.addNote(event);
}

// ============================================================================
// DrumRole Helper Functions
// ============================================================================

/// @brief Get kick probability based on DrumRole.
inline float getDrumRoleKickProbability(DrumRole role) {
  switch (role) {
    case DrumRole::Full:
    case DrumRole::Minimal:
      return 1.0f;
    case DrumRole::Ambient:
      return 0.25f;
    case DrumRole::FXOnly:
      return 0.0f;
  }
  return 1.0f;
}

/// @brief Get snare probability based on DrumRole.
inline float getDrumRoleSnareProbability(DrumRole role) {
  switch (role) {
    case DrumRole::Full:
      return 1.0f;
    case DrumRole::Ambient:
    case DrumRole::Minimal:
    case DrumRole::FXOnly:
      return 0.0f;
  }
  return 1.0f;
}

/// @brief Check if hi-hat should be played based on DrumRole.
inline bool shouldPlayHiHat(DrumRole role) { return role != DrumRole::FXOnly; }

/// @brief Get preferred hi-hat instrument for DrumRole.
inline uint8_t getDrumRoleHiHatInstrument(DrumRole role, bool use_ride) {
  if (role == DrumRole::Ambient) {
    return RIDE;  // Ride is more atmospheric
  }
  return use_ride ? RIDE : CHH;
}

}  // namespace drums
}  // namespace midisketch

#endif  // MIDISKETCH_TRACK_DRUMS_DRUM_CONSTANTS_H
