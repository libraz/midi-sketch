/**
 * @file blueprint_flow_invariant_test.cpp
 * @brief The rules every production blueprint's section flow keeps.
 */

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/section_types.h"
#include "core/structure.h"

namespace midisketch {
namespace {

/// What the rules read from one section, whether it is a flow slot or a planned section.
struct Part {
  SectionType type;
  TrackMask tracks;
  DrumRole drum_role;
  bool ochisabi;
  bool breakdown;  ///< The one stripped section directly before the final chorus
};

bool hasKit(const Part& part) {
  return hasTrack(part.tracks, TrackMask::Drums) && part.drum_role != DrumRole::FXOnly;
}

/// SE is an effect and the bass is the floor, so neither announces the song.
bool hasPitchedPart(TrackMask tracks) {
  constexpr TrackMask kPitched = TrackMask::Vocal | TrackMask::Chord | TrackMask::Motif |
                                 TrackMask::Arpeggio | TrackMask::Aux | TrackMask::Guitar;
  return (tracks & kPitched) != TrackMask::None;
}

bool hasBass(const Part& part) { return hasTrack(part.tracks, TrackMask::Bass); }

/// Whether @p present holds for some section up to and including the first of kind @p by.
bool entersBy(const std::vector<Part>& parts, SectionType by, bool (*present)(const Part&)) {
  for (const Part& part : parts) {
    if (present(part)) return true;
    if (part.type == by) return false;
  }
  return false;
}

void expectFlowRules(const std::vector<Part>& parts, const std::string& label) {
  int last_chorus = -1;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (parts[i].type == SectionType::Chorus) last_chorus = static_cast<int>(i);
  }

  bool bass_entered = false;
  bool kit_entered = false;
  int breakdowns = 0;
  for (size_t i = 0; i < parts.size(); ++i) {
    const Part& part = parts[i];
    const std::string where = label + " section " + std::to_string(i);

    if (part.breakdown) {
      ++breakdowns;
      EXPECT_EQ(static_cast<int>(i) + 1, last_chorus)
          << where << ": a breakdown sits directly before the final chorus";
    } else if (static_cast<int>(i) <= last_chorus) {
      EXPECT_TRUE(!bass_entered || hasTrack(part.tracks, TrackMask::Bass))
          << where << " drops the bass after it has entered";
      EXPECT_TRUE(!kit_entered || hasKit(part)) << where << " drops the kit after it has entered";
      if (part.type == SectionType::Chorus) {
        EXPECT_TRUE(hasTrack(part.tracks, TrackMask::Chord))
            << where << ": a chorus without harmony";
      }
    }
    EXPECT_TRUE(!part.ochisabi || part.breakdown) << where << ": an ochisabi outside the breakdown";
    if (part.type == SectionType::Intro || part.type == SectionType::Outro) {
      EXPECT_TRUE(hasPitchedPart(part.tracks)) << where << " has no pitched part above the bass";
    }

    bass_entered = bass_entered || hasTrack(part.tracks, TrackMask::Bass);
    kit_entered = kit_entered || hasKit(part);
  }
  EXPECT_LE(breakdowns, 1) << label;
}

TEST(BlueprintFlowInvariantTest, EveryFlowKeepsItsRhythmSectionItsChorusHarmonyAndAPitchedFrame) {
  int flows = 0;
  for (uint8_t id = 0; id < getProductionBlueprintCount(); ++id) {
    const auto& blueprint = getProductionBlueprint(id);
    if (blueprint.section_flow == nullptr) continue;
    ++flows;

    const int breakdown = findBreakdownSlot(blueprint);
    std::vector<Part> parts;
    for (uint8_t i = 0; i < blueprint.section_count; ++i) {
      const SectionSlot& slot = blueprint.section_flow[i];
      parts.push_back({slot.type, slot.enabled_tracks, slot.drum_role,
                       slot.modifier == SectionModifier::Ochisabi, i == breakdown});
    }
    expectFlowRules(parts, blueprint.name);

    EXPECT_TRUE(entersBy(parts, SectionType::Chorus, hasBass)) << blueprint.name << ": bass";
    EXPECT_TRUE(entersBy(parts, SectionType::Chorus, hasKit)) << blueprint.name << ": kit";
  }
  EXPECT_GT(flows, 0);
}

TEST(BlueprintFlowInvariantTest, EveryFlowDeclaresWhereItsRhythmSectionEnters) {
  // The first section kind by which each part is in. A ballad's bass arrives
  // with the verse; a flow that holds it for the chorus says so here.
  struct Entry {
    const char* name;
    bool has_flow;
    SectionType bass_by;
    SectionType kit_by;
  };
  const Entry kEntries[] = {
      {"Traditional", false, SectionType::Intro, SectionType::Intro},
      {"RhythmLock", true, SectionType::Intro, SectionType::Intro},
      {"StoryPop", true, SectionType::Intro, SectionType::Intro},
      {"Ballad", true, SectionType::A, SectionType::B},
      {"IdolStandard", true, SectionType::A, SectionType::Intro},
      {"IdolHyper", true, SectionType::Intro, SectionType::Intro},
      {"IdolKawaii", true, SectionType::Chorus, SectionType::Intro},
      {"IdolCoolPop", true, SectionType::Intro, SectionType::Intro},
      {"IdolEmo", true, SectionType::A, SectionType::B},
      {"BehavioralLoop", false, SectionType::Intro, SectionType::Intro},
  };
  ASSERT_EQ(sizeof(kEntries) / sizeof(kEntries[0]), size_t{getProductionBlueprintCount()});

  for (uint8_t id = 0; id < getProductionBlueprintCount(); ++id) {
    const auto& blueprint = getProductionBlueprint(id);
    const Entry& entry = kEntries[id];
    EXPECT_STREQ(blueprint.name, entry.name);
    ASSERT_EQ(blueprint.section_flow != nullptr, entry.has_flow) << entry.name;
    if (!entry.has_flow) continue;

    std::vector<Part> parts;
    for (uint8_t i = 0; i < blueprint.section_count; ++i) {
      const SectionSlot& slot = blueprint.section_flow[i];
      parts.push_back({slot.type, slot.enabled_tracks, slot.drum_role, false, false});
    }
    auto first_kind = [&parts](bool (*present)(const Part&)) {
      for (const Part& part : parts) {
        if (present(part)) return part.type;
      }
      return SectionType::Outro;
    };
    EXPECT_EQ(first_kind(hasBass), entry.bass_by) << entry.name << ": bass entry";
    EXPECT_EQ(first_kind(hasKit), entry.kit_by) << entry.name << ": kit entry";
  }
}

TEST(BlueprintFlowInvariantTest, AFormBuiltFromAnyStructureKeepsTheSameRules) {
  int forms = 0;
  for (uint8_t id = 0; id < getProductionBlueprintCount(); ++id) {
    const auto& blueprint = getProductionBlueprint(id);
    if (blueprint.section_flow == nullptr) continue;
    const int breakdown = findBreakdownSlot(blueprint);
    const SectionSlot* breakdown_slot =
        breakdown < 0 ? nullptr : &blueprint.section_flow[breakdown];

    for (uint8_t pattern = 0; pattern < STRUCTURE_COUNT; ++pattern) {
      for (uint16_t seconds : {0, 90, 150, 210}) {
        StructureRequest request;
        request.pattern = static_cast<StructurePattern>(pattern);
        request.form_explicit = true;
        request.target_duration_seconds = seconds;
        request.bpm = blueprint.tempo_default;
        request.blueprint = &blueprint;
        std::vector<std::string> warnings;
        const auto sections = planSongStructure(request, warnings);
        ASSERT_FALSE(sections.empty());
        ++forms;

        int last_chorus = -1;
        for (size_t i = 0; i < sections.size(); ++i) {
          if (sections[i].type == SectionType::Chorus) last_chorus = static_cast<int>(i);
        }
        std::vector<Part> parts;
        for (size_t i = 0; i < sections.size(); ++i) {
          const Section& section = sections[i];
          // The overlay hands the breakdown slot to one section; it is recognised by position
          // and by carrying that slot's tracks, not by being thin.
          const bool is_breakdown = breakdown_slot != nullptr &&
                                    static_cast<int>(i) + 1 == last_chorus &&
                                    section.type == breakdown_slot->type &&
                                    section.track_mask == breakdown_slot->enabled_tracks;
          parts.push_back({section.type, section.track_mask, section.drum_role,
                           section.modifier == SectionModifier::Ochisabi, is_breakdown});
        }
        expectFlowRules(parts, std::string(blueprint.name) + " pattern " + std::to_string(pattern) +
                                   " at " + std::to_string(seconds) + "s");
      }
    }
  }
  EXPECT_GT(forms, 0);
}

}  // namespace
}  // namespace midisketch
