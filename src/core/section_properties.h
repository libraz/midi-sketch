/**
 * @file section_properties.h
 * @brief Centralized SectionType property lookup table.
 *
 * This header provides a constexpr lookup table for SectionType properties,
 * eliminating duplicate switch statements across multiple source files.
 */

#ifndef MIDISKETCH_CORE_SECTION_PROPERTIES_H
#define MIDISKETCH_CORE_SECTION_PROPERTIES_H

#include <array>

#include "core/section_types.h"

namespace midisketch {

/// @brief Centralized properties for each SectionType.
///
/// This structure consolidates all section-type-dependent properties that were
/// previously scattered across multiple switch statements.
struct SectionProperties {
  // === Velocity / Dynamics (velocity.cpp) ===
  float velocity_multiplier;  ///< Velocity scaling (0.55-1.10)
  /// Energy and base velocity a section of this type is declared with when no
  /// blueprint slot states its own; read off what the blueprint flows declare.
  SectionEnergy energy;
  uint8_t base_velocity;

  // === Structure (structure.cpp) ===
  VocalDensity vocal_density;       ///< Vocal presence in section
  BackingDensity backing_density;   ///< Backing instrument density
  uint8_t default_density_percent;  ///< Default note density (assignDensityGradient)

  // === Chord (chord.cpp, chord_track.cpp) ===
  float slash_chord_threshold;  ///< Slash chord probability (0.0-0.55)
  /// @brief Tension the secondary dominant planner reads for this section.
  ///
  /// Not a probability. `checkSecondaryDominant` refuses outright at or below
  /// 0.5, so a section whose value sits there gets no secondary dominant at
  /// all, however the dice fall; above it the value scales the roll. Six of
  /// the ten sections below are on the refusing side, the verse among them.
  float secondary_tension;
  bool allows_anticipation;  ///< Allow chord anticipation

  // === Drums (drums.cpp) ===
  bool use_ride;  ///< Use ride cymbal instead of hi-hat
};

/// @brief Lookup table for SectionType properties.
///
/// Indexed by SectionType enum value:
/// Intro=0, A=1, B=2, Chorus=3, Bridge=4, Interlude=5, Outro=6, Chant=7, MixBreak=8, Drop=9
///
/// Values are derived from the original switch statements in:
/// - velocity.cpp: getSectionVelocityMultiplier()
/// - structure.cpp: the energy and base velocity of a section the form builds
/// - structure.cpp: getVocalDensityForType(), getBackingDensityForType()
/// - chord.cpp: tryApplySlashChord()
/// - chord_track.cpp: getSectionTensionForSecondary(), allowsAnticipation()
/// - drums.cpp: shouldUseRide()
// clang-format off
constexpr std::array<SectionProperties, 10> kSectionProperties = {{
  //        vel_mult  energy                 base vocal_dens          backing_dens          density  slash   sec_ten  antic   ride
  // Intro: quiet, no vocal, thin backing
  /* 0 */ { 0.70f,    SectionEnergy::Low,    60, VocalDensity::None,   BackingDensity::Thin,   70,     0.00f,  0.35f,   false,  false },
  // A: subdued verse, sparse vocal, normal backing
  /* 1 */ { 0.70f,    SectionEnergy::Medium, 75, VocalDensity::Sparse, BackingDensity::Normal, 80,     0.50f,  0.45f,   true,   false },
  // B: building pre-chorus, full vocal, normal backing
  /* 2 */ { 0.85f,    SectionEnergy::High,   84, VocalDensity::Full,   BackingDensity::Normal, 90,     0.55f,  0.65f,   true,   false },
  // Chorus: energetic, full vocal, thick backing
  /* 3 */ { 1.10f,    SectionEnergy::Peak,   92, VocalDensity::Full,   BackingDensity::Thick,  100,    0.30f,  0.75f,   true,   true  },
  // Bridge: reflective, sparse vocal, thin backing (energy: two flows disagree, type default)
  /* 4 */ { 0.70f,    SectionEnergy::Medium, 70, VocalDensity::Sparse, BackingDensity::Thin,   85,     0.45f,  0.60f,   true,   true  },
  // Interlude: quiet, no vocal, thin backing
  /* 5 */ { 0.70f,    SectionEnergy::Low,    60, VocalDensity::None,   BackingDensity::Thin,   60,     0.40f,  0.35f,   false,  true  },
  // Outro: fading, no vocal, normal backing
  /* 6 */ { 0.75f,    SectionEnergy::Low,    60, VocalDensity::None,   BackingDensity::Normal, 70,     0.00f,  0.25f,   false,  false },
  // Chant: very subdued, no vocal, thin backing (energy: type default, no flow declares one)
  /* 7 */ { 0.55f,    SectionEnergy::Low,    60, VocalDensity::None,   BackingDensity::Thin,   50,     0.00f,  0.25f,   false,  false },
  // MixBreak: high energy, no vocal, thick backing
  /* 8 */ { 1.10f,    SectionEnergy::High,   80, VocalDensity::None,   BackingDensity::Thick,  100,    0.00f,  0.55f,   true,   true  },
  // Drop: high energy, no vocal, thin backing (kick + sub-bass only initially)
  // (energy: type default, no flow declares one)
  /* 9 */ { 1.10f,    SectionEnergy::Peak,   92, VocalDensity::None,   BackingDensity::Thin,   100,    0.00f,  0.40f,   true,   true  },
}};
// clang-format on

/// @brief Get properties for a SectionType.
/// @param type Section type to look up
/// @return Reference to the SectionProperties for the given type
inline const SectionProperties& getSectionProperties(SectionType type) {
  return kSectionProperties[static_cast<size_t>(type)];
}

/// @brief Declare a section with its type's energy and base velocity.
/// @param section Section whose type is already set
inline void declareTypeEnergy(Section& section) {
  const SectionProperties& properties = getSectionProperties(section.type);
  section.energy = properties.energy;
  section.base_velocity = properties.base_velocity;
}

/// @brief Get the canonical name of a SectionType (the enumerator name, e.g. "MixBreak").
/// @param type Section type to name
/// @return Static name string; empty for an out-of-range value
inline const char* getSectionTypeName(SectionType type) {
  switch (type) {
    case SectionType::Intro:
      return "Intro";
    case SectionType::A:
      return "A";
    case SectionType::B:
      return "B";
    case SectionType::Chorus:
      return "Chorus";
    case SectionType::Bridge:
      return "Bridge";
    case SectionType::Interlude:
      return "Interlude";
    case SectionType::Outro:
      return "Outro";
    case SectionType::Chant:
      return "Chant";
    case SectionType::MixBreak:
      return "MixBreak";
    case SectionType::Drop:
      return "Drop";
  }
  return "";
}

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_SECTION_PROPERTIES_H
