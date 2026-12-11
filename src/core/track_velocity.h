/**
 * @file track_velocity.h
 * @brief Fixed per-track note velocities.
 *
 * Every note of a track carries the same velocity; nothing shapes it per note.
 */

#ifndef MIDISKETCH_CORE_TRACK_VELOCITY_H
#define MIDISKETCH_CORE_TRACK_VELOCITY_H

#include <cstdint>

#include "core/basic_types.h"

namespace midisketch {

constexpr uint8_t kVocalVelocity = 83;     ///< Vocal and supplied-vocal notes
constexpr uint8_t kBassVelocity = 73;      ///< Bass notes
constexpr uint8_t kArpeggioVelocity = 68;  ///< Arpeggio notes
constexpr uint8_t kChordVelocity = 70;     ///< Chord notes
constexpr uint8_t kMotifVelocity = 71;     ///< Motif notes
constexpr uint8_t kGuitarVelocity = 57;    ///< Guitar notes
constexpr uint8_t kAuxVelocity = 47;       ///< Aux notes
constexpr uint8_t kSEVelocity = 97;        ///< SE notes

namespace detail {

/// One kit piece and its velocity.
struct DrumPieceVelocity {
  uint8_t gm_note;
  uint8_t velocity;
};

/// Velocity per kit piece; a balance change is an edit to this table only.
constexpr DrumPieceVelocity kDrumPieceVelocities[] = {
    {36, 88},   // kick
    {37, 56},   // sidestick
    {38, 95},   // snare
    {39, 96},   // handclap
    {42, 40},   // closed hi-hat
    {44, 57},   // pedal hi-hat
    {45, 75},   // low tom
    {46, 75},   // open hi-hat
    {47, 75},   // mid tom
    {49, 106},  // crash
    {50, 75},   // high tom
    {51, 75},   // ride
    {54, 91},   // tambourine
    {82, 53},   // shaker
};

/// Velocity of a GM note that has no entry in kDrumPieceVelocities.
constexpr uint8_t kDrumDefaultVelocity = 65;

}  // namespace detail

/// @brief Velocity of a drum note, keyed by its GM note number.
constexpr uint8_t drumVelocity(uint8_t gm_note) {
  for (const auto& piece : detail::kDrumPieceVelocities) {
    if (piece.gm_note == gm_note) return piece.velocity;
  }
  return detail::kDrumDefaultVelocity;
}

/// @brief Velocity of a track's notes; Drums are keyed by piece (drumVelocity()), so this
/// gives the kit default.
constexpr uint8_t trackVelocity(TrackRole role) {
  switch (role) {
    case TrackRole::Vocal:
      return kVocalVelocity;
    case TrackRole::Bass:
      return kBassVelocity;
    case TrackRole::Arpeggio:
      return kArpeggioVelocity;
    case TrackRole::Chord:
      return kChordVelocity;
    case TrackRole::Motif:
      return kMotifVelocity;
    case TrackRole::Guitar:
      return kGuitarVelocity;
    case TrackRole::Aux:
      return kAuxVelocity;
    case TrackRole::SE:
      return kSEVelocity;
    case TrackRole::Drums:
      return detail::kDrumDefaultVelocity;
  }
  return detail::kDrumDefaultVelocity;
}

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_TRACK_VELOCITY_H
