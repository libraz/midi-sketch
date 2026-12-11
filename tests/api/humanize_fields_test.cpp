/**
 * @file humanize_fields_test.cpp
 * @brief The published humanize fields are accepted and change no note.
 *
 * humanize, humanize_timing and humanize_velocity stay in the JSON config so existing
 * callers keep validating, but the generator applies no timing or velocity variation.
 * The songs are generated through the JSON entry point the WASM build uses, and every
 * track's events must match the same config without the fields.
 */

#include <gtest/gtest.h>

#include <string>

#include "core/production_blueprint.h"
#include "midisketch_c.h"

namespace {

std::string eventsFor(const std::string& config) {
  MidiSketchHandle handle = midisketch_create();
  EXPECT_EQ(midisketch_generate_from_json(handle, config.c_str(), config.size()), MIDISKETCH_OK)
      << config;
  MidiSketchEventData* data = midisketch_get_events(handle);
  std::string json = data ? std::string(data->json, data->length) : std::string();
  midisketch_free_events(data);
  midisketch_destroy(handle);
  return json;
}

TEST(HumanizeFieldsTest, HumanizeFieldsChangeNoNoteOnAnyTrack) {
  for (uint8_t blueprint = 0; blueprint < midisketch::getProductionBlueprintCount(); ++blueprint) {
    for (int seed : {1, 2}) {
      const std::string base = R"({"style_preset_id":0,"blueprint_id":)" +
                               std::to_string(blueprint) + R"(,"seed":)" + std::to_string(seed);
      const std::string plain = eventsFor(base + "}");
      const std::string humanized =
          eventsFor(base + R"(,"humanize":true,"humanize_timing":1.0,"humanize_velocity":1.0})");
      ASSERT_FALSE(plain.empty());
      EXPECT_EQ(plain, humanized) << "blueprint " << int(blueprint) << " seed " << seed;
    }
  }
}

}  // namespace
