/**
 * @file velocity_helper_test.cpp
 * @brief Tests for rng_util wrappers.
 */

#include <gtest/gtest.h>

#include <random>
#include <vector>

#include "core/rng_util.h"

using namespace midisketch;

// ============================================================================
// rng_util::rollProbability() Tests
// ============================================================================

TEST(RngUtilTest, RollProbability_AlwaysTrue) {
  std::mt19937 rng(42);
  int count = 0;
  for (int i = 0; i < 100; ++i) {
    if (rng_util::rollProbability(rng, 1.0f)) ++count;
  }
  EXPECT_EQ(count, 100);
}

TEST(RngUtilTest, RollProbability_AlwaysFalse) {
  std::mt19937 rng(42);
  int count = 0;
  for (int i = 0; i < 100; ++i) {
    if (rng_util::rollProbability(rng, 0.0f)) ++count;
  }
  EXPECT_EQ(count, 0);
}

TEST(RngUtilTest, RollProbability_Approximately50Percent) {
  std::mt19937 rng(42);
  int count = 0;
  constexpr int N = 10000;
  for (int i = 0; i < N; ++i) {
    if (rng_util::rollProbability(rng, 0.5f)) ++count;
  }
  // Should be around 5000 with reasonable tolerance
  EXPECT_GT(count, 4500);
  EXPECT_LT(count, 5500);
}

// ============================================================================
// rng_util::rollRange() Tests
// ============================================================================

TEST(RngUtilTest, RollRange_WithinBounds) {
  std::mt19937 rng(42);
  for (int i = 0; i < 100; ++i) {
    int val = rng_util::rollRange(rng, 10, 20);
    EXPECT_GE(val, 10);
    EXPECT_LE(val, 20);
  }
}

TEST(RngUtilTest, RollRange_SingleValue) {
  std::mt19937 rng(42);
  EXPECT_EQ(rng_util::rollRange(rng, 5, 5), 5);
}

// ============================================================================
// rng_util::rollFloat() Tests
// ============================================================================

TEST(RngUtilTest, RollFloat_WithinBounds) {
  std::mt19937 rng(42);
  for (int i = 0; i < 100; ++i) {
    float val = rng_util::rollFloat(rng, 0.0f, 1.0f);
    EXPECT_GE(val, 0.0f);
    EXPECT_LE(val, 1.0f);
  }
}

// ============================================================================
// rng_util::selectRandom() Tests
// ============================================================================

TEST(RngUtilTest, SelectRandom_FromVector) {
  std::mt19937 rng(42);
  std::vector<int> items = {10, 20, 30, 40, 50};

  for (int i = 0; i < 50; ++i) {
    const auto& val = rng_util::selectRandom(rng, items);
    EXPECT_TRUE(val == 10 || val == 20 || val == 30 || val == 40 || val == 50);
  }
}

TEST(RngUtilTest, SelectRandom_MutableVector) {
  std::mt19937 rng(42);
  std::vector<int> items = {1, 2, 3};

  auto& val = rng_util::selectRandom(rng, items);
  val = 99;  // Should modify the original vector
  bool found = false;
  for (int v : items) {
    if (v == 99) found = true;
  }
  EXPECT_TRUE(found);
}

// ============================================================================
// rng_util::selectRandomIndex() Tests
// ============================================================================

TEST(RngUtilTest, SelectRandomIndex_WithinBounds) {
  std::mt19937 rng(42);
  std::vector<int> items = {10, 20, 30};

  for (int i = 0; i < 50; ++i) {
    size_t idx = rng_util::selectRandomIndex(rng, items);
    EXPECT_LT(idx, items.size());
  }
}
