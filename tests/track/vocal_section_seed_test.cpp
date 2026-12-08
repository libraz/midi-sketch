/**
 * @file vocal_section_seed_test.cpp
 * @brief A section of the vocal composes from its own seed.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <optional>
#include <random>
#include <vector>

#include "core/arrangement.h"
#include "core/generator.h"
#include "core/harmony_coordinator.h"
#include "core/i_track_base.h"
#include "core/song.h"
#include "track/generators/vocal.h"
#include "track/vocal/vocal_helpers.h"

namespace midisketch {
namespace {

/// What is different about one section in the second run.
enum class Changed { Density, RangeSpan, Unsung };

struct SeedCase {
  StructurePattern structure;
  uint8_t blueprint;
  VocalStylePreset style;
  size_t changed_section;  ///< Among the sung sections, in arrangement order
  Changed input;
};

// Pairwise over structure x blueprint x vocal style x section changed x what changed.
const SeedCase kCases[] = {
    {StructurePattern::AnthemStyle, 2, VocalStylePreset::Vocaloid, 2, Changed::Density},
    {StructurePattern::Ballad, 1, VocalStylePreset::Auto, 1, Changed::Unsung},
    {StructurePattern::StandardPop, 0, VocalStylePreset::Ballad, 1, Changed::RangeSpan},
    {StructurePattern::FullPop, 1, VocalStylePreset::Idol, 2, Changed::RangeSpan},
    {StructurePattern::AnthemStyle, 1, VocalStylePreset::Ballad, 0, Changed::Unsung},
    {StructurePattern::StandardPop, 9, VocalStylePreset::Idol, 0, Changed::Density},
    {StructurePattern::DriveUpbeat, 1, VocalStylePreset::Vocaloid, 1, Changed::Density},
    {StructurePattern::StandardPop, 4, VocalStylePreset::Vocaloid, 2, Changed::Unsung},
    {StructurePattern::FullPop, 0, VocalStylePreset::Auto, 2, Changed::Density},
    {StructurePattern::AnthemStyle, 9, VocalStylePreset::Auto, 1, Changed::RangeSpan},
    {StructurePattern::DriveUpbeat, 2, VocalStylePreset::Auto, 0, Changed::RangeSpan},
    {StructurePattern::FullPop, 2, VocalStylePreset::Idol, 1, Changed::Unsung},
    {StructurePattern::Ballad, 4, VocalStylePreset::Vocaloid, 0, Changed::RangeSpan},
    {StructurePattern::DriveUpbeat, 4, VocalStylePreset::Ballad, 2, Changed::Density},
    {StructurePattern::Ballad, 4, VocalStylePreset::Auto, 1, Changed::Density},
    {StructurePattern::DriveUpbeat, 0, VocalStylePreset::Idol, 0, Changed::Unsung},
    {StructurePattern::AnthemStyle, 4, VocalStylePreset::Idol, 1, Changed::Density},
    {StructurePattern::Ballad, 9, VocalStylePreset::Ballad, 2, Changed::Density},
    {StructurePattern::Ballad, 0, VocalStylePreset::Idol, 0, Changed::Unsung},
    {StructurePattern::FullPop, 9, VocalStylePreset::Vocaloid, 2, Changed::Density},
    {StructurePattern::StandardPop, 1, VocalStylePreset::Auto, 1, Changed::RangeSpan},
    {StructurePattern::AnthemStyle, 0, VocalStylePreset::Idol, 1, Changed::Unsung},
    {StructurePattern::FullPop, 4, VocalStylePreset::Ballad, 0, Changed::RangeSpan},
    {StructurePattern::DriveUpbeat, 2, VocalStylePreset::Ballad, 0, Changed::Density},
    {StructurePattern::Ballad, 2, VocalStylePreset::Ballad, 0, Changed::Density},
    {StructurePattern::StandardPop, 2, VocalStylePreset::Vocaloid, 2, Changed::Density},
    {StructurePattern::DriveUpbeat, 9, VocalStylePreset::Vocaloid, 0, Changed::Unsung},
    {StructurePattern::AnthemStyle, 0, VocalStylePreset::Vocaloid, 0, Changed::Density},
};

/// The vocal as generated over @p sections, everything else as the song has it.
std::vector<NoteEvent> vocalOver(const Song& source, const GeneratorParams& params,
                                 const std::vector<Section>& sections) {
  Song song = source;
  song.setArrangement(Arrangement(sections));
  HarmonyCoordinator harmony;
  std::mt19937 rng(params.seed);
  MidiTrack track;
  VocalGenerator generator;
  FullTrackContext ctx;
  ctx.song = &song;
  ctx.params = &params;
  ctx.rng = &rng;
  ctx.harmony = &harmony;
  generator.generateFullTrack(track, ctx);
  return track.notes();
}

bool isSung(const Section& section) {
  return sectionHasVocals(section.type) && hasTrack(section.track_mask, TrackMask::Vocal);
}

/// Onset, length and pitch of what the vocal sings inside @p section.
std::vector<std::array<uint32_t, 3>> sungIn(const std::vector<NoteEvent>& vocal,
                                            const Section& section) {
  std::vector<std::array<uint32_t, 3>> sung;
  for (const NoteEvent& note : vocal) {
    if (note.start_tick >= section.start_tick && note.start_tick < section.endTick()) {
      sung.push_back({note.start_tick, note.duration, note.note});
    }
  }
  return sung;
}

// What one section draws moves no other: each composes from a seed of its own,
// drawn whether or not the section is sung. The sections a change is meant to
// reach are left out by name:
//  - its own type, since a restatement follows the section it restates;
//  - what is first written after the first chorus, which echoes its motif;
//  - the type before a section that stops being sung, which kept room for its pickup;
//  - the type that becomes the first sung when the first stops being sung, since
//    the song's first section is written before any hook and under none;
//  - whatever borders one of those, since the line is joined across the seam;
//  - every chorus once one of them is among these, since a later chorus is
//    lifted over the first;
//  - everything when the chorus changes, since the line is held under its peak.
TEST(VocalSectionSeedTest, ChangingOneSectionLeavesTheSectionsApartFromItAsTheyWere) {
  int exposed = 0;
  int held_first_written = 0;
  int held_restated = 0;
  for (const SeedCase& test_case : kCases) {
    GeneratorParams request;
    request.structure = test_case.structure;
    request.blueprint_id = test_case.blueprint;
    request.vocal_style = test_case.style;
    request.seed = 4242;
    request.humanize = false;
    Generator generator;
    generator.generate(request);
    const GeneratorParams& params = generator.getParams();
    const std::vector<Section>& sections = generator.getSong().arrangement().sections();

    std::vector<size_t> sung;
    for (size_t idx = 0; idx < sections.size(); ++idx) {
      if (isSung(sections[idx])) sung.push_back(idx);
    }
    ASSERT_GT(sung.size(), test_case.changed_section);
    const size_t changed = sung[test_case.changed_section];
    const SectionType changed_type = sections[changed].type;
    auto firstOfItsType = [&](size_t idx) {
      for (size_t earlier : sung) {
        if (sections[earlier].type == sections[idx].type) return earlier == idx;
      }
      return false;
    };

    std::vector<Section> altered = sections;
    std::optional<SectionType> kept_room;
    std::optional<SectionType> newly_first;
    switch (test_case.input) {
      case Changed::Density:
        altered[changed].density_percent = altered[changed].density_percent > 70 ? 55 : 100;
        break;
      case Changed::RangeSpan:
        altered[changed].vocal_range_span = 7;
        break;
      case Changed::Unsung:
        altered[changed].track_mask = altered[changed].track_mask & ~TrackMask::Vocal;
        if (changed > 0) kept_room = sections[changed - 1].type;
        if (changed == sung.front() && sung.size() > 1) newly_first = sections[sung[1]].type;
        break;
    }
    const std::vector<NoteEvent> before = vocalOver(generator.getSong(), params, sections);
    const std::vector<NoteEvent> after = vocalOver(generator.getSong(), params, altered);
    if (sungIn(before, sections[changed]) != sungIn(after, sections[changed])) ++exposed;
    if (changed_type == SectionType::Chorus) continue;

    auto reached = [&](size_t idx) {
      return sections[idx].type == changed_type || sections[idx].type == kept_room;
    };
    auto joined = [&](size_t idx) {
      return reached(idx) || (idx > 0 && reached(idx - 1)) ||
             (idx + 1 < sections.size() && reached(idx + 1));
    };
    const bool chorus_joined = std::any_of(sung.begin(), sung.end(), [&](size_t idx) {
      return sections[idx].type == SectionType::Chorus && joined(idx);
    });
    for (size_t idx : sung) {
      if (joined(idx) || sections[idx].type == newly_first) continue;
      if (chorus_joined && sections[idx].type == SectionType::Chorus) continue;
      (firstOfItsType(idx) ? held_first_written : held_restated) += 1;
      EXPECT_EQ(sungIn(before, sections[idx]), sungIn(after, sections[idx]))
          << "structure " << static_cast<int>(test_case.structure) << " blueprint "
          << static_cast<int>(test_case.blueprint) << " style " << static_cast<int>(test_case.style)
          << ": changing the section at tick " << sections[changed].start_tick << " moved the "
          << (firstOfItsType(idx) ? "new" : "restated") << " one at tick "
          << sections[idx].start_tick;
    }
  }
  // A change that moves nothing shows nothing, and neither does a kind of section never asked.
  EXPECT_GT(exposed, 0);
  EXPECT_GT(held_first_written, 0);
  EXPECT_GT(held_restated, 0);
  RecordProperty("exposed_cases", exposed);
  RecordProperty("held_first_written", held_first_written);
  RecordProperty("held_restated", held_restated);
}

}  // namespace
}  // namespace midisketch
