/**
 * @file rng_util.h
 * @brief Random number generation utility helpers.
 *
 * Provides concise wrappers for common RNG patterns. All helpers consume the
 * raw mt19937 output directly instead of going through
 * std::uniform_*_distribution: the standard distributions are
 * implementation-defined, so libstdc++ (Linux) and libc++ (macOS / WASM)
 * produce different values from the same seeded engine. Deterministic
 * cross-platform output is a core requirement (seed reproducibility, WASM/CLI
 * parity, CI on Linux), so the mapping from engine output to values must be
 * fully specified here.
 *
 * The tiny modulo bias of `rng() % span` (span << 2^32) is musically
 * irrelevant and is accepted in exchange for portability.
 */

#ifndef MIDISKETCH_CORE_RNG_UTIL_H
#define MIDISKETCH_CORE_RNG_UTIL_H

#include <array>
#include <cstdint>
#include <random>
#include <utility>
#include <vector>

#include "core/basic_types.h"

namespace midisketch {
namespace rng_util {

/// @brief Generate a random float in [0.0, 1.0) with 24-bit resolution.
/// @param rng Random engine
/// @return Random float in [0.0, 1.0)
inline float rollUnit(std::mt19937& rng) {
  // Top 24 bits -> exactly representable in a float mantissa.
  return static_cast<float>(static_cast<uint32_t>(rng()) >> 8) * (1.0f / 16777216.0f);
}

/// @brief Roll a probability check: returns true with probability `threshold`.
/// @param rng Random engine
/// @param threshold Probability [0.0, 1.0]
/// @return true if random value < threshold
inline bool rollProbability(std::mt19937& rng, float threshold) {
  return rollUnit(rng) < threshold;
}

/// @brief Generate a random integer in [min, max] (inclusive).
/// @param rng Random engine
/// @param min Minimum value (inclusive)
/// @param max Maximum value (inclusive)
/// @return Random integer in [min, max]
inline int rollRange(std::mt19937& rng, int min, int max) {
  uint32_t span = static_cast<uint32_t>(max - min) + 1u;
  return min + static_cast<int>(static_cast<uint32_t>(rng()) % span);
}

/// @brief Generate a random float in [min, max).
/// @param rng Random engine
/// @param min Minimum value
/// @param max Maximum value
/// @return Random float in [min, max)
inline float rollFloat(std::mt19937& rng, float min, float max) {
  return min + rollUnit(rng) * (max - min);
}

/// @brief Select a random index in [0, size - 1].
/// @param rng Random engine
/// @param size Container size (must be > 0)
/// @return Random index in [0, size - 1]
inline size_t rollIndex(std::mt19937& rng, size_t size) {
  return static_cast<size_t>(static_cast<uint32_t>(rng()) % static_cast<uint32_t>(size));
}

/// @brief Select a random element from a container.
/// @param rng Random engine
/// @param container Non-empty container with random access
/// @return Reference to a randomly selected element
template <typename Container>
inline auto& selectRandom(std::mt19937& rng, Container& container) {
  return container[rollIndex(rng, container.size())];
}

/// @brief Select a random element from a const container.
/// @param rng Random engine
/// @param container Non-empty container with random access
/// @return Const reference to a randomly selected element
template <typename Container>
inline const auto& selectRandom(std::mt19937& rng, const Container& container) {
  return container[rollIndex(rng, container.size())];
}

/// @brief Select a random index from a container.
/// @param rng Random engine
/// @param container Non-empty container
/// @return Random index in [0, container.size() - 1]
template <typename Container>
inline size_t selectRandomIndex(std::mt19937& rng, const Container& container) {
  return rollIndex(rng, container.size());
}

/// @brief Deterministic Fisher-Yates shuffle.
/// @param first Iterator to the first element
/// @param last Iterator past the last element
/// @param rng Random engine
///
/// std::shuffle's use of the engine is implementation-defined; this spells
/// out the classic Fisher-Yates walk so the permutation is identical on
/// every platform.
template <typename RandomIt>
inline void shuffle(RandomIt first, RandomIt last, std::mt19937& rng) {
  auto n = last - first;
  for (auto i = n - 1; i > 0; --i) {
    auto j = static_cast<decltype(i)>(rollIndex(rng, static_cast<size_t>(i) + 1));
    std::swap(first[i], first[j]);
  }
}

/// @brief Salts of the streams derived from the song seed.
///
/// Two streams on one salt are one stream, so every salt is listed here, where
/// a test can state that they are pairwise distinct.
namespace stream_salt {
inline constexpr uint32_t kTritoneSub = 0x7A170E5U;
inline constexpr uint32_t kChordExtension = 0xC07DE719U;
inline constexpr uint32_t kFinalCadence = 0xF17A1CADU;
inline constexpr uint32_t kSecondaryDominant = 0x5ECD0A17U;
inline constexpr uint32_t kModulation = 0x30D0A7E5U;
inline constexpr uint32_t kBlueprint = 0x424C5052U;         // "BLPR"
inline constexpr uint32_t kRhythmTemplate = 0x52544D50U;    // "RTMP"
inline constexpr uint32_t kIntroStagger = 0x53544752U;      // "STGR"
inline constexpr uint32_t kVelocityHumanize = 0x48554D56U;  // "HUMV"
inline constexpr uint32_t kVocalChant = 0x4348414EU;        // "CHAN"
inline constexpr uint32_t kVocalRecitation = 0x52454349U;   // "RECI"
inline constexpr uint32_t kPhraseEntry = 0x50494B55U;       // "PIKU"
inline constexpr uint32_t kRhythmCell = 0x43454C4CU;        // "CELL"
/// One per track, indexed by TrackRole.
inline constexpr std::array<uint32_t, kTrackCount> kTrack = {
    0x1B873593U,  // Vocal
    0xCC9E2D51U,  // Chord
    0x85EBCA6BU,  // Bass
    0xC2B2AE35U,  // Drums
    0x27D4EB2FU,  // SE
    0x165667B1U,  // Motif
    0x9E3779B1U,  // Arpeggio
    0x7FEB352DU,  // Aux
    0x846CA68BU,  // Guitar
};
}  // namespace stream_salt

/// @brief Seed of a stream derived from the song seed.
///
/// The seed is a function of the song seed and the salt alone, so a stream is
/// the same whichever entry point reaches its consumer and whatever any other
/// stream has drawn.
///
/// @param seed Song seed
/// @param salt Salt naming the stream
/// @return Non-zero seed for the stream's engine
inline uint32_t saltedSeed(uint32_t seed, uint32_t salt) {
  const uint32_t salted = seed ^ salt;
  return salted == 0 ? salt : salted;
}

/// @brief Seed of the stream one track generates from.
/// @param seed Song seed
/// @param role Track the stream belongs to
/// @return Seed for that track's engine
inline uint32_t trackStreamSeed(uint32_t seed, TrackRole role) {
  return saltedSeed(seed, stream_salt::kTrack[static_cast<size_t>(role)]);
}

/// @brief Draw one seed per section before any section is written.
///
/// A writer reseeds its engine with a section's seed where that section
/// begins, so what a section draws never depends on how much the sections
/// before it drew, or on whether they played at all.
/// @param rng Track stream, advanced by @p count draws
/// @param count Number of sections, playing or not
/// @return One seed per section, in section order
inline std::vector<uint32_t> drawSectionSeeds(std::mt19937& rng, size_t count) {
  std::vector<uint32_t> seeds(count);
  for (uint32_t& seed : seeds) {
    seed = static_cast<uint32_t>(rng());
  }
  return seeds;
}

}  // namespace rng_util
}  // namespace midisketch

#endif  // MIDISKETCH_CORE_RNG_UTIL_H
