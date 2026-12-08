/**
 * @file rng_util_test.cpp
 * @brief Tests for the salted random streams derived from the song seed.
 */

#include "core/rng_util.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <vector>

#include "core/basic_types.h"

namespace midisketch {
namespace {

std::vector<uint32_t> everyStreamSalt() {
  namespace salt = rng_util::stream_salt;
  std::vector<uint32_t> salts = {
      salt::kTritoneSub,        salt::kChordExtension,  salt::kFinalCadence,
      salt::kSecondaryDominant, salt::kModulation,      salt::kBlueprint,
      salt::kRhythmTemplate,    salt::kIntroStagger,    salt::kVelocityHumanize,
      salt::kVocalChant,        salt::kVocalRecitation, salt::kPhraseEntry,
      salt::kRhythmCell};
  salts.insert(salts.end(), salt::kTrack.begin(), salt::kTrack.end());
  return salts;
}

// Two streams sharing a salt would draw the same sequence from the same song
// seed, so one decision would silently repeat the other.
TEST(StreamSaltTest, NoTwoStreamsShareASalt) {
  std::vector<uint32_t> salts = everyStreamSalt();
  ASSERT_EQ(salts.size(), 13 + kTrackCount);
  std::sort(salts.begin(), salts.end());
  EXPECT_EQ(std::adjacent_find(salts.begin(), salts.end()), salts.end());
}

// A zero seed means "pick one" everywhere else in the engine, so a stream is
// never seeded with it, not even by the one song seed that equals its salt.
TEST(StreamSaltTest, ASeedEqualToTheSaltStillSeedsTheStream) {
  for (uint32_t salt : everyStreamSalt()) {
    EXPECT_NE(rng_util::saltedSeed(salt, salt), 0u);
    EXPECT_EQ(rng_util::saltedSeed(salt ^ 1u, salt), 1u);
  }
}

TEST(StreamSaltTest, EveryTrackDrawsFromItsOwnStream) {
  constexpr uint32_t kSeed = 20240229;
  std::vector<uint32_t> first_draws;
  for (size_t role = 0; role < kTrackCount; ++role) {
    std::mt19937 rng(rng_util::trackStreamSeed(kSeed, static_cast<TrackRole>(role)));
    first_draws.push_back(rng());
  }
  first_draws.push_back(std::mt19937(kSeed)());
  std::sort(first_draws.begin(), first_draws.end());
  EXPECT_EQ(std::adjacent_find(first_draws.begin(), first_draws.end()), first_draws.end());
}

}  // namespace
}  // namespace midisketch
