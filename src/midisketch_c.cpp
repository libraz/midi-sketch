/**
 * @file midisketch_c.cpp
 * @brief Implementation of C API for WASM and FFI bindings.
 */

#include "midisketch_c.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>

#include "analysis/dissonance.h"
#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/json_helpers.h"
#include "core/piano_roll_safety.h"
#include "core/pitch_utils.h"
#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/structure.h"
#include "midisketch.h"
#include "track/generators/se.h"

namespace {
/// @brief Everything a handle owns.
///
/// The config-error slot lives here rather than in a process-global table, so two
/// independently created handles share no data structure and can be driven from
/// different threads without a race.
struct HandleState {
  midisketch::MidiSketch sketch;
  MidiSketchConfigError last_config_error = MIDISKETCH_CONFIG_OK;
};

HandleState* asState(MidiSketchHandle handle) { return static_cast<HandleState*>(handle); }

midisketch::MidiSketch* asSketch(MidiSketchHandle handle) { return &asState(handle)->sketch; }

/// @brief Whether anything has been generated on this handle yet.
///
/// Accompaniment, a vocal re-roll and a restored melody are all placed into an existing
/// song. Running them on a handle that has none still emits a structurally valid file
/// with every track empty, which a caller cannot tell apart from a deliberately quiet
/// arrangement, so those entry points refuse that state instead of reporting success.
///
/// The test is "some track carries notes" rather than "the vocal carries notes" so that
/// a vocal-less arrangement (skip_vocal) can still have its accompaniment rerolled.
bool hasGeneratedSong(MidiSketchHandle handle) {
  return asSketch(handle)->getSong().countNonEmptyTracks() > 0;
}

constexpr const char* kUnknownName = "unknown";

bool parseNoteEvents(const std::string& json, std::vector<midisketch::NoteEvent>& notes) {
  const size_t notes_pos = json.find("\"notes\"");
  if (notes_pos == std::string::npos) return true;

  const size_t array_start = json.find('[', notes_pos);
  if (array_start == std::string::npos) return false;

  size_t pos = array_start + 1;
  while (pos < json.size()) {
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\n' || json[pos] == '\r' ||
                                 json[pos] == '\t' || json[pos] == ',')) {
      ++pos;
    }
    if (pos >= json.size()) return false;
    if (json[pos] == ']') return true;
    if (json[pos] != '{') return false;

    const size_t object_start = pos;
    int depth = 1;
    ++pos;
    while (pos < json.size() && depth > 0) {
      if (json[pos] == '{')
        ++depth;
      else if (json[pos] == '}')
        --depth;
      ++pos;
    }
    if (depth != 0) return false;

    midisketch::json::Parser parser(json.substr(object_start, pos - object_start));
    if (!parser.isValid()) return false;

    const uint32_t start_tick = parser.getUint("start_tick", 0);
    const uint32_t duration = parser.getUint("duration", 0);
    const int pitch = parser.getInt("pitch", 60);
    const int velocity = parser.getInt("velocity", 100);
    if (!parser.isValid() || duration == 0 || pitch < 0 || pitch > 127 || velocity < 0 ||
        velocity > 127 || start_tick > UINT32_MAX - duration) {
      return false;
    }
    notes.push_back(midisketch::NoteEventBuilder::create(
        start_tick, duration, static_cast<uint8_t>(pitch), static_cast<uint8_t>(velocity)));
  }
  return false;
}
}  // namespace

extern "C" {

const char* midisketch_error_string(MidiSketchError error) {
  switch (error) {
    case MIDISKETCH_OK:
      return "No error";
    case MIDISKETCH_ERROR_INVALID_PARAM:
      return "Invalid parameter or invalid handle";
    case MIDISKETCH_ERROR_INVALID_STRUCTURE:
      return "Invalid structure";
    case MIDISKETCH_ERROR_INVALID_MOOD:
      return "Invalid mood";
    case MIDISKETCH_ERROR_INVALID_CHORD:
      return "Invalid chord progression";
    case MIDISKETCH_ERROR_GENERATION_FAILED:
      return "Generation failed";
    case MIDISKETCH_ERROR_OUT_OF_MEMORY:
      return "Out of memory";
    case MIDISKETCH_ERROR_UNSUPPORTED_FORMAT:
      return "MIDI format is not supported by this build";
    default:
      return "Unknown MidiSketch error";
  }
}

const char* midisketch_config_error_string(MidiSketchConfigError error) {
  switch (error) {
    case MIDISKETCH_CONFIG_OK:
      return "No error";
    case MIDISKETCH_CONFIG_INVALID_STYLE:
      return "Invalid style preset ID";
    case MIDISKETCH_CONFIG_INVALID_CHORD:
      return "Invalid chord progression ID for this style";
    case MIDISKETCH_CONFIG_INVALID_FORM:
      return "Invalid form/structure ID for this style";
    case MIDISKETCH_CONFIG_INVALID_ATTITUDE:
      return "Invalid vocal attitude for this style (the allowed attitudes depend on the style)";
    case MIDISKETCH_CONFIG_INVALID_VOCAL_RANGE:
      return "Invalid vocal range (low must be <= high, range 36-96)";
    case MIDISKETCH_CONFIG_INVALID_BPM:
      return "Invalid BPM (must be 40-240, or 0 for default)";
    case MIDISKETCH_CONFIG_DURATION_TOO_SHORT:
      return "Target duration is below the minimum length a song with calls (intro chant or MIX) "
             "needs";
    case MIDISKETCH_CONFIG_INVALID_MODULATION:
      return "Invalid modulation semitones (must be 1-4)";
    case MIDISKETCH_CONFIG_INVALID_KEY:
      return "Invalid key (must be 0-11)";
    case MIDISKETCH_CONFIG_INVALID_COMPOSITION_STYLE:
      return "Invalid composition style (must be 0-2)";
    case MIDISKETCH_CONFIG_INVALID_ARPEGGIO_PATTERN:
      return "Invalid arpeggio pattern (must be 0-7)";
    case MIDISKETCH_CONFIG_INVALID_ARPEGGIO_SPEED:
      return "Invalid arpeggio speed (must be 0-2)";
    case MIDISKETCH_CONFIG_INVALID_VOCAL_STYLE:
      return "Invalid vocal style (must be 0-13)";
    case MIDISKETCH_CONFIG_INVALID_MELODY_TEMPLATE:
      return "Invalid melody template (must be 0-7)";
    case MIDISKETCH_CONFIG_INVALID_MELODIC_COMPLEXITY:
      return "Invalid melodic complexity (must be 0-2)";
    case MIDISKETCH_CONFIG_INVALID_HOOK_INTENSITY:
      return "Invalid hook intensity (must be 0-4)";
    case MIDISKETCH_CONFIG_INVALID_VOCAL_GROOVE:
      return "Invalid vocal groove (must be 0-5)";
    case MIDISKETCH_CONFIG_INVALID_CALL_DENSITY:
      return "Invalid call density (must be 0-3)";
    case MIDISKETCH_CONFIG_INVALID_INTRO_CHANT:
      return "Invalid intro chant (must be 0-2)";
    case MIDISKETCH_CONFIG_INVALID_MIX_PATTERN:
      return "Invalid mix pattern (must be 0-2)";
    case MIDISKETCH_CONFIG_INVALID_MOTIF_REPEAT_SCOPE:
      return "Invalid motif repeat scope (must be 0-1)";
    case MIDISKETCH_CONFIG_INVALID_ARRANGEMENT_GROWTH:
      return "Invalid arrangement growth (must be 0-1)";
    case MIDISKETCH_CONFIG_INVALID_MODULATION_TIMING:
      return "Invalid modulation timing (must be 0-4)";
    case MIDISKETCH_CONFIG_INVALID_BLUEPRINT:
      return "Invalid blueprint ID (must be a valid blueprint ID, or 255 for random)";
    case MIDISKETCH_CONFIG_INVALID_CALL_SETTING:
      return "Invalid call setting (must be 0-2)";
    case MIDISKETCH_CONFIG_INVALID_ENERGY_CURVE:
      return "Invalid energy curve (must be 0-3)";
    case MIDISKETCH_CONFIG_INVALID_DRIVE_FEEL:
      return "Invalid drive feel (must be 0-100)";
    case MIDISKETCH_CONFIG_INVALID_MORA_RHYTHM_MODE:
      return "Invalid mora rhythm mode (must be 0-2)";
    case MIDISKETCH_CONFIG_INVALID_PROBABILITY:
      return "Invalid probability value (must be 0.0-1.0)";
    case MIDISKETCH_CONFIG_INVALID_ARPEGGIO_RANGE:
      return "Invalid arpeggio range/gate/velocity value";
    case MIDISKETCH_CONFIG_INVALID_MELODY_OVERRIDE:
      return "Invalid melody override value";
    case MIDISKETCH_CONFIG_INVALID_MOTIF_OVERRIDE:
      return "Invalid motif override value";
    case MIDISKETCH_CONFIG_INVALID_JSON:
      return "Invalid JSON config input";
    case MIDISKETCH_CONFIG_INVALID_MOOD:
      return "Invalid mood ID";
    case MIDISKETCH_CONFIG_INVALID_TARGET_DURATION:
      return "Target duration cannot be built at this tempo (too short or too long)";
    case MIDISKETCH_CONFIG_INVALID_INTRO_BARS:
      return "Target opening instrumental length must be 0-24 bars";
    default:
      return "Unknown config error";
  }
}

MidiSketchConfigError midisketch_get_last_config_error(MidiSketchHandle handle) {
  if (!handle) {
    return MIDISKETCH_CONFIG_OK;
  }
  return asState(handle)->last_config_error;
}

MidiSketchHandle midisketch_create(void) { return new HandleState(); }

void midisketch_destroy(MidiSketchHandle handle) { delete asState(handle); }

MidiSketchError midisketch_set_midi_format(MidiSketchHandle handle, MidiSketchMidiFormat format) {
  if (!handle) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  midisketch::MidiFormat native_format;
  switch (format) {
    case MIDISKETCH_MIDI_FORMAT_SMF1:
      native_format = midisketch::MidiFormat::SMF1;
      break;
    case MIDISKETCH_MIDI_FORMAT_SMF2:
#ifdef MIDISKETCH_WASM
      return MIDISKETCH_ERROR_UNSUPPORTED_FORMAT;
#else
      native_format = midisketch::MidiFormat::SMF2;
      break;
#endif
    default:
      return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  asSketch(handle)->setMidiFormat(native_format);
  return MIDISKETCH_OK;
}

MidiSketchMidiFormat midisketch_get_midi_format(MidiSketchHandle handle) {
  if (!handle) {
    return MIDISKETCH_MIDI_FORMAT_SMF1;
  }
  const auto format = asSketch(handle)->getMidiFormat();
  return format == midisketch::MidiFormat::SMF2 ? MIDISKETCH_MIDI_FORMAT_SMF2
                                                : MIDISKETCH_MIDI_FORMAT_SMF1;
}

// ============================================================================
// Vocal-First Generation API Implementation
// ============================================================================

MidiSketchError midisketch_generate_accompaniment(MidiSketchHandle handle) {
  if (!handle || !hasGeneratedSong(handle)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  auto* sketch = asSketch(handle);
  sketch->generateAccompanimentForVocal();
  return MIDISKETCH_OK;
}

MidiSketchError midisketch_regenerate_accompaniment(MidiSketchHandle handle, uint32_t new_seed) {
  if (!handle || !hasGeneratedSong(handle)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  auto* sketch = asSketch(handle);
  sketch->regenerateAccompaniment(new_seed);
  return MIDISKETCH_OK;
}

static MidiSketchMidiData* allocateMidiData(const std::vector<uint8_t>& bytes) {
  auto* result = static_cast<MidiSketchMidiData*>(malloc(sizeof(MidiSketchMidiData)));
  if (!result) return nullptr;

  result->size = bytes.size();
  result->data = static_cast<uint8_t*>(malloc(result->size));
  if (!result->data) {
    free(result);
    return nullptr;
  }

  memcpy(result->data, bytes.data(), result->size);
  return result;
}

MidiSketchMidiData* midisketch_get_midi(MidiSketchHandle handle) {
  if (!handle) return nullptr;
  auto* sketch = asSketch(handle);
  return allocateMidiData(sketch->getMidi());
}

MidiSketchMidiData* midisketch_get_vocal_preview_midi(MidiSketchHandle handle) {
  if (!handle) return nullptr;
  auto* sketch = asSketch(handle);
  return allocateMidiData(sketch->getVocalPreviewMidi());
}

void midisketch_free_midi(MidiSketchMidiData* data) {
  if (data) {
    free(data->data);
    free(data);
  }
}

MidiSketchEventData* midisketch_get_events(MidiSketchHandle handle) {
  if (!handle) return nullptr;

  auto* sketch = asSketch(handle);
  std::string json = sketch->getEventsJson();

  auto* result = static_cast<MidiSketchEventData*>(malloc(sizeof(MidiSketchEventData)));
  if (!result) return nullptr;

  result->length = json.size();
  result->json = static_cast<char*>(malloc(result->length + 1));
  if (!result->json) {
    free(result);
    return nullptr;
  }

  memcpy(result->json, json.c_str(), result->length + 1);
  return result;
}

void midisketch_free_events(MidiSketchEventData* data) {
  if (data) {
    free(data->json);
    free(data);
  }
}

MidiSketchDissonanceData* midisketch_get_dissonance(MidiSketchHandle handle) {
  if (!handle) return nullptr;

  auto* sketch = asSketch(handle);
  const auto report = midisketch::analyzeDissonance(sketch->getSong(), sketch->getParams(),
                                                    sketch->getHarmonyContext());
  const std::string json = midisketch::dissonanceReportToJson(report);

  auto* result = static_cast<MidiSketchDissonanceData*>(malloc(sizeof(MidiSketchDissonanceData)));
  if (!result) return nullptr;

  result->length = json.size();
  result->json = static_cast<char*>(malloc(result->length + 1));
  if (!result->json) {
    free(result);
    return nullptr;
  }
  memcpy(result->json, json.c_str(), result->length + 1);
  return result;
}

void midisketch_free_dissonance(MidiSketchDissonanceData* data) {
  if (data) {
    free(data->json);
    free(data);
  }
}

MidiSketchInfo midisketch_get_info(MidiSketchHandle handle) {
  MidiSketchInfo info{};
  if (!handle) return info;

  auto* sketch = asSketch(handle);
  const auto& song = sketch->getSong();

  info.total_bars = song.arrangement().totalBars();
  info.total_ticks = song.arrangement().totalTicks();
  info.bpm = song.bpm();
  info.track_count = static_cast<uint8_t>(midisketch::kTrackCount);

  return info;
}

uint8_t midisketch_structure_count(void) { return midisketch::STRUCTURE_COUNT; }

uint8_t midisketch_mood_count(void) { return midisketch::MOOD_COUNT; }

uint8_t midisketch_chord_count(void) { return midisketch::CHORD_COUNT; }

const char* midisketch_structure_name(uint8_t id) {
  if (id >= midisketch::STRUCTURE_COUNT) return kUnknownName;
  return midisketch::getStructureName(static_cast<midisketch::StructurePattern>(id));
}

const char* midisketch_mood_name(uint8_t id) {
  if (id >= midisketch::MOOD_COUNT) return kUnknownName;
  return midisketch::getMoodName(static_cast<midisketch::Mood>(id));
}

const char* midisketch_chord_name(uint8_t id) {
  if (id >= midisketch::CHORD_COUNT) return kUnknownName;
  return midisketch::getChordProgressionName(id);
}

const char* midisketch_chord_display(uint8_t id) {
  if (id >= midisketch::CHORD_COUNT) return kUnknownName;
  return midisketch::getChordProgressionDisplay(id);
}

uint16_t midisketch_mood_default_bpm(uint8_t id) {
  return midisketch::getMoodDefaultBpm(static_cast<midisketch::Mood>(id));
}

// ============================================================================
// Production Blueprint API Implementation
// ============================================================================

uint8_t midisketch_blueprint_count(void) { return midisketch::getProductionBlueprintCount(); }

const char* midisketch_blueprint_name(uint8_t id) {
  if (id >= midisketch::getProductionBlueprintCount()) return kUnknownName;
  return midisketch::getProductionBlueprintName(id);
}

// Both getters hand the engine's raw value straight to the caller, so every value
// the engine can hold must be a declared enumerator with the same number.
static_assert(static_cast<int>(midisketch::GenerationParadigm::Traditional) ==
                  MIDISKETCH_PARADIGM_TRADITIONAL,
              "Paradigm value mismatch: Traditional");
static_assert(static_cast<int>(midisketch::GenerationParadigm::RhythmSync) ==
                  MIDISKETCH_PARADIGM_RHYTHM_SYNC,
              "Paradigm value mismatch: RhythmSync");
static_assert(static_cast<int>(midisketch::GenerationParadigm::MelodyDriven) ==
                  MIDISKETCH_PARADIGM_MELODY_DRIVEN,
              "Paradigm value mismatch: MelodyDriven");
static_assert(static_cast<int>(midisketch::RiffPolicy::Free) == MIDISKETCH_RIFF_FREE,
              "Riff policy value mismatch: Free");
static_assert(static_cast<int>(midisketch::RiffPolicy::LockedContour) ==
                  MIDISKETCH_RIFF_LOCKED_CONTOUR,
              "Riff policy value mismatch: LockedContour");
static_assert(static_cast<int>(midisketch::RiffPolicy::LockedPitch) == MIDISKETCH_RIFF_LOCKED_PITCH,
              "Riff policy value mismatch: LockedPitch");
static_assert(static_cast<int>(midisketch::RiffPolicy::LockedAll) == MIDISKETCH_RIFF_LOCKED_ALL,
              "Riff policy value mismatch: LockedAll");
static_assert(static_cast<int>(midisketch::RiffPolicy::Evolving) == MIDISKETCH_RIFF_EVOLVING,
              "Riff policy value mismatch: Evolving");
static_assert(static_cast<int>(midisketch::RiffPolicy::Locked) == MIDISKETCH_RIFF_LOCKED,
              "Riff policy value mismatch: Locked alias");

MidiSketchParadigm midisketch_blueprint_paradigm(uint8_t id) {
  const auto& bp = midisketch::getProductionBlueprint(id);
  return static_cast<MidiSketchParadigm>(bp.paradigm);
}

MidiSketchRiffPolicy midisketch_blueprint_riff_policy(uint8_t id) {
  const auto& bp = midisketch::getProductionBlueprint(id);
  return static_cast<MidiSketchRiffPolicy>(bp.riff_policy);
}

uint8_t midisketch_blueprint_weight(uint8_t id) {
  const auto& bp = midisketch::getProductionBlueprint(id);
  return bp.weight;
}

uint8_t midisketch_blueprint_drums_required(uint8_t id) {
  const auto& bp = midisketch::getProductionBlueprint(id);
  return bp.drums_required ? 1 : 0;
}

uint8_t midisketch_vocal_style_call_enabled(uint8_t style) {
  return midisketch::isCallEnabled(static_cast<midisketch::VocalStylePreset>(style)) ? 1 : 0;
}

uint16_t midisketch_blueprint_tempo_min(uint8_t id) {
  if (id >= midisketch::getProductionBlueprintCount()) return 0;
  return midisketch::getProductionBlueprint(id).tempo_min;
}

uint16_t midisketch_blueprint_tempo_max(uint8_t id) {
  if (id >= midisketch::getProductionBlueprintCount()) return 0;
  return midisketch::getProductionBlueprint(id).tempo_max;
}

uint8_t midisketch_get_resolved_blueprint_id(MidiSketchHandle handle) {
  if (!handle) return 255;
  auto* sketch = asSketch(handle);
  return sketch->resolvedBlueprintId();
}

const char* midisketch_get_warnings_json(MidiSketchHandle handle) {
  static thread_local std::string warnings_json;
  warnings_json = "[]";
  if (!handle) return warnings_json.c_str();

  auto* sketch = asSketch(handle);
  std::ostringstream out;
  midisketch::json::Writer writer(out);
  writer.beginArray();
  for (const auto& warning : sketch->getWarnings()) {
    writer.value(warning);
  }
  writer.endArray();
  warnings_json = out.str();
  return warnings_json.c_str();
}

// ============================================================================
// StylePreset API Implementation
// ============================================================================

uint8_t midisketch_style_preset_count(void) { return midisketch::STYLE_PRESET_COUNT; }

// Individual getters for StylePreset fields (WASM-friendly)
const char* midisketch_style_preset_name(uint8_t id) {
  if (id >= midisketch::STYLE_PRESET_COUNT) return kUnknownName;
  const midisketch::StylePreset& preset = midisketch::getStylePreset(id);
  return preset.name;
}

const char* midisketch_style_preset_display_name(uint8_t id) {
  if (id >= midisketch::STYLE_PRESET_COUNT) return kUnknownName;
  const midisketch::StylePreset& preset = midisketch::getStylePreset(id);
  return preset.display_name;
}

const char* midisketch_style_preset_description(uint8_t id) {
  if (id >= midisketch::STYLE_PRESET_COUNT) return kUnknownName;
  const midisketch::StylePreset& preset = midisketch::getStylePreset(id);
  return preset.description;
}

uint16_t midisketch_style_preset_tempo_default(uint8_t id) {
  const midisketch::StylePreset& preset = midisketch::getStylePreset(id);
  return preset.tempo_default;
}

uint8_t midisketch_style_preset_allowed_attitudes(uint8_t id) {
  const midisketch::StylePreset& preset = midisketch::getStylePreset(id);
  return preset.allowed_vocal_attitudes;
}

// Legacy struct-returning function (for non-WASM use)
MidiSketchStylePresetSummary midisketch_get_style_preset(uint8_t id) {
  const midisketch::StylePreset& preset = midisketch::getStylePreset(id);
  MidiSketchStylePresetSummary summary{};
  summary.id = preset.id;
  summary.name = preset.name;
  summary.display_name = preset.display_name;
  summary.description = preset.description;
  summary.tempo_default = preset.tempo_default;
  summary.allowed_attitudes = preset.allowed_vocal_attitudes;
  return summary;
}

// Static buffers for WASM returns
// WARNING: These buffers are NOT thread-safe. This is acceptable because:
// 1. WASM runs in a single-threaded environment
// 2. The C API is designed for WASM/JavaScript interop
// If using this library in a multi-threaded native context, callers must
// ensure that these functions are not called concurrently.
static MidiSketchChordCandidates s_chord_candidates;
static MidiSketchFormCandidates s_form_candidates;

MidiSketchChordCandidates* midisketch_get_progressions_by_style_ptr(uint8_t style_id) {
  // Get recommended progressions from StylePreset
  const midisketch::StylePreset& preset = midisketch::getStylePreset(style_id);

  s_chord_candidates.count = 0;
  for (size_t i = 0; i < 8; ++i) {
    if (preset.recommended_progressions[i] >= 0) {
      s_chord_candidates.ids[s_chord_candidates.count] =
          static_cast<uint8_t>(preset.recommended_progressions[i]);
      s_chord_candidates.count++;
    } else {
      break;  // -1 marks end of list
    }
  }
  return &s_chord_candidates;
}

MidiSketchFormCandidates* midisketch_get_forms_by_style_ptr(uint8_t style_id) {
  auto forms = midisketch::getFormsByStyle(style_id);
  s_form_candidates.count = static_cast<uint8_t>(std::min(forms.size(), size_t(10)));
  for (size_t i = 0; i < s_form_candidates.count; ++i) {
    s_form_candidates.ids[i] = static_cast<uint8_t>(forms[i]);
  }
  return &s_form_candidates;
}

// Legacy struct-returning functions (for non-WASM use)
MidiSketchChordCandidates midisketch_get_progressions_by_style(uint8_t style_id) {
  midisketch_get_progressions_by_style_ptr(style_id);
  return s_chord_candidates;
}

MidiSketchFormCandidates midisketch_get_forms_by_style(uint8_t style_id) {
  midisketch_get_forms_by_style_ptr(style_id);
  return s_form_candidates;
}

// ============================================================================
// JSON Config API Implementation
// ============================================================================

namespace {

MidiSketchConfigError mapConfigError(midisketch::SongConfigError error) {
  // C++ SongConfigError and C MidiSketchConfigError have identical numeric values
  static_assert(static_cast<int>(midisketch::SongConfigError::OK) == MIDISKETCH_CONFIG_OK,
                "Enum value mismatch: OK");
  static_assert(
      static_cast<int>(midisketch::SongConfigError::InvalidMood) == MIDISKETCH_CONFIG_INVALID_MOOD,
      "Enum value mismatch: InvalidMood");
  static_assert(static_cast<int>(midisketch::SongConfigError::InvalidTargetDuration) ==
                    MIDISKETCH_CONFIG_INVALID_TARGET_DURATION,
                "Enum value mismatch: target duration");
  static_assert(static_cast<int>(midisketch::SongConfigError::InvalidIntroBars) ==
                    MIDISKETCH_CONFIG_INVALID_INTRO_BARS,
                "Enum value mismatch: last entry");
  return static_cast<MidiSketchConfigError>(error);
}

// Static buffer for JSON config output
std::string s_json_config_buffer;

/// Parse JSON config and validate. Returns nullptr on error (sets error codes).
midisketch::MidiSketch* parseAndValidateConfig(MidiSketchHandle handle, const char* config_json,
                                               size_t json_length, midisketch::SongConfig& out) {
  asState(handle)->last_config_error = MIDISKETCH_CONFIG_OK;

  if (json_length == 0) {
    asState(handle)->last_config_error = MIDISKETCH_CONFIG_INVALID_JSON;
    return nullptr;
  }
  midisketch::json::Parser p(std::string(config_json, json_length));
  if (!p.isValid()) {
    asState(handle)->last_config_error = MIDISKETCH_CONFIG_INVALID_JSON;
    return nullptr;
  }
  out.readFrom(p);
  if (!p.isValid()) {
    asState(handle)->last_config_error = MIDISKETCH_CONFIG_INVALID_JSON;
    return nullptr;
  }

  auto validation = midisketch::validateSongConfig(out);
  if (validation != midisketch::SongConfigError::OK) {
    asState(handle)->last_config_error = mapConfigError(validation);
    return nullptr;
  }

  return asSketch(handle);
}

/// @brief Validates a partial vocal update the same way a full SongConfig is validated.
///
/// Fields the JSON omitted keep the handle's current value, because that combination is
/// what generation will run with; projecting the result onto a SongConfig lets the single
/// shared validator decide the documented ranges and relationships.
MidiSketchConfigError validateVocalUpdate(const midisketch::GeneratorParams& current,
                                          const midisketch::VocalConfig& config) {
  using Field = midisketch::VocalConfig;
  midisketch::SongConfig probe;
  probe.style_preset_id = current.style_preset_id;
  probe.vocal_low = config.has(Field::VocalLow) ? config.vocal_low : current.vocal_low;
  probe.vocal_high = config.has(Field::VocalHigh) ? config.vocal_high : current.vocal_high;
  probe.vocal_attitude =
      config.has(Field::VocalAttitudeField) ? config.vocal_attitude : current.vocal_attitude;
  probe.vocal_style = config.has(Field::VocalStyleField) ? config.vocal_style : current.vocal_style;
  probe.melody_template =
      config.has(Field::MelodyTemplateField) ? config.melody_template : current.melody_template;
  probe.melodic_complexity = config.has(Field::MelodicComplexityField) ? config.melodic_complexity
                                                                       : current.melodic_complexity;
  probe.hook_intensity =
      config.has(Field::HookIntensityField) ? config.hook_intensity : current.hook_intensity;
  probe.vocal_groove =
      config.has(Field::VocalGrooveField) ? config.vocal_groove : current.vocal_groove;
  probe.composition_style = config.has(Field::CompositionStyleField) ? config.composition_style
                                                                     : current.composition_style;
  return mapConfigError(midisketch::validateSongConfig(probe));
}

/// @brief Validates a partial accompaniment update the same way a full SongConfig is validated.
///
/// The accompaniment fields are range-checked independently of one another, so fields the
/// JSON omitted are left at the config defaults; only the supplied ones are projected onto
/// the probe. Style and attitude come from the handle so the style-dependent attitude rule
/// is evaluated against the song being modified.
MidiSketchConfigError validateAccompanimentUpdate(const midisketch::GeneratorParams& current,
                                                  const midisketch::AccompanimentConfig& config) {
  using Field = midisketch::AccompanimentConfig;
  midisketch::SongConfig probe;
  probe.style_preset_id = current.style_preset_id;
  probe.vocal_attitude = current.vocal_attitude;
  if (config.has(Field::ArpeggioPatternField)) {
    probe.arpeggio.pattern = static_cast<midisketch::ArpeggioPattern>(config.arpeggio_pattern);
  }
  if (config.has(Field::ArpeggioSpeedField)) {
    probe.arpeggio.speed = static_cast<midisketch::ArpeggioSpeed>(config.arpeggio_speed);
  }
  if (config.has(Field::ArpeggioOctaveRange)) {
    probe.arpeggio.octave_range = config.arpeggio_octave_range;
  }
  if (config.has(Field::ArpeggioGate)) {
    probe.arpeggio.gate = config.arpeggio_gate == 255 ? -1.0f : config.arpeggio_gate / 100.0f;
  }
  if (config.has(Field::ChordExtSusProb)) {
    probe.chord_extension.sus_probability = config.chord_ext_sus_prob;
  }
  if (config.has(Field::ChordExt7thProb)) {
    probe.chord_extension.seventh_probability = config.chord_ext_7th_prob;
  }
  if (config.has(Field::ChordExt9thProb)) {
    probe.chord_extension.ninth_probability = config.chord_ext_9th_prob;
  }
  if (config.has(Field::ChordExtTritoneSubProb)) {
    probe.chord_extension.tritone_sub_probability = config.chord_ext_tritone_sub_prob;
  }
  if (config.has(Field::HumanizeTiming)) {
    probe.humanize_timing = config.humanize_timing;
  }
  if (config.has(Field::HumanizeVelocity)) {
    probe.humanize_velocity = config.humanize_velocity;
  }
  if (config.has(Field::CallDensity)) {
    probe.call_density = static_cast<midisketch::CallDensity>(config.call_density);
  }
  if (config.has(Field::IntroChant)) {
    probe.intro_chant = static_cast<midisketch::IntroChant>(config.intro_chant);
  }
  if (config.has(Field::MixPattern)) {
    probe.mix_pattern = static_cast<midisketch::MixPattern>(config.mix_pattern);
  }
  return mapConfigError(midisketch::validateSongConfig(probe));
}

}  // namespace

MidiSketchError midisketch_generate_from_json(MidiSketchHandle handle, const char* config_json,
                                              size_t json_length) {
  if (!handle) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  asState(handle)->last_config_error = MIDISKETCH_CONFIG_OK;
  if (!config_json) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  midisketch::SongConfig config;
  auto* sketch = parseAndValidateConfig(handle, config_json, json_length, config);
  if (!sketch) return MIDISKETCH_ERROR_INVALID_PARAM;

  sketch->generateFromConfig(config);
  return MIDISKETCH_OK;
}

const char* midisketch_create_default_config_json(uint8_t style_id) {
  midisketch::SongConfig config = midisketch::createDefaultSongConfig(style_id);

  std::ostringstream oss;
  midisketch::json::Writer w(oss);
  w.beginObject();
  config.writeTo(w);
  w.endObject();

  s_json_config_buffer = oss.str();
  return s_json_config_buffer.c_str();
}

MidiSketchConfigError midisketch_validate_config_json(const char* config_json, size_t json_length) {
  if (!config_json || json_length == 0) {
    return MIDISKETCH_CONFIG_INVALID_JSON;
  }

  midisketch::json::Parser p(std::string(config_json, json_length));
  if (!p.isValid()) {
    return MIDISKETCH_CONFIG_INVALID_JSON;
  }
  midisketch::SongConfig config;
  config.readFrom(p);
  if (!p.isValid()) {
    return MIDISKETCH_CONFIG_INVALID_JSON;
  }

  return mapConfigError(midisketch::validateSongConfig(config));
}

MidiSketchError midisketch_generate_vocal_from_json(MidiSketchHandle handle,
                                                    const char* config_json, size_t json_length) {
  if (!handle) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  asState(handle)->last_config_error = MIDISKETCH_CONFIG_OK;
  if (!config_json) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  midisketch::SongConfig config;
  auto* sketch = parseAndValidateConfig(handle, config_json, json_length, config);
  if (!sketch) return MIDISKETCH_ERROR_INVALID_PARAM;

  sketch->generateVocal(config);
  return MIDISKETCH_OK;
}

MidiSketchError midisketch_generate_with_vocal_from_json(MidiSketchHandle handle,
                                                         const char* config_json,
                                                         size_t json_length) {
  if (!handle) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  asState(handle)->last_config_error = MIDISKETCH_CONFIG_OK;
  if (!config_json) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  midisketch::SongConfig config;
  auto* sketch = parseAndValidateConfig(handle, config_json, json_length, config);
  if (!sketch) return MIDISKETCH_ERROR_INVALID_PARAM;

  sketch->generateWithVocal(config);
  return MIDISKETCH_OK;
}

namespace {

/// Parses and validates a partial vocal update. Returns false and records the reason
/// in the handle's error slot when the JSON, or its combination with the handle's
/// current parameters, is not acceptable.
bool parseAndValidateVocalConfig(MidiSketchHandle handle, const char* config_json,
                                 size_t json_length, midisketch::VocalConfig& out) {
  midisketch::json::Parser p(std::string(config_json, json_length));
  if (!p.isValid()) {
    asState(handle)->last_config_error = MIDISKETCH_CONFIG_INVALID_JSON;
    return false;
  }
  out.readFrom(p);
  if (!p.isValid()) {
    asState(handle)->last_config_error = MIDISKETCH_CONFIG_INVALID_JSON;
    return false;
  }
  const auto error = validateVocalUpdate(asSketch(handle)->getParams(), out);
  if (error != MIDISKETCH_CONFIG_OK) {
    asState(handle)->last_config_error = error;
    return false;
  }
  return true;
}

/// Parses and validates a partial accompaniment update. Returns false and records the
/// reason in the handle's error slot when the JSON is not acceptable.
bool parseAndValidateAccompanimentConfig(MidiSketchHandle handle, const char* config_json,
                                         size_t json_length, midisketch::AccompanimentConfig& out) {
  midisketch::json::Parser p(std::string(config_json, json_length));
  if (!p.isValid()) {
    asState(handle)->last_config_error = MIDISKETCH_CONFIG_INVALID_JSON;
    return false;
  }
  out.readFrom(p);
  if (!p.isValid()) {
    asState(handle)->last_config_error = MIDISKETCH_CONFIG_INVALID_JSON;
    return false;
  }
  const auto error = validateAccompanimentUpdate(asSketch(handle)->getParams(), out);
  if (error != MIDISKETCH_CONFIG_OK) {
    asState(handle)->last_config_error = error;
    return false;
  }
  return true;
}

}  // namespace

MidiSketchError midisketch_regenerate_vocal_from_json(MidiSketchHandle handle,
                                                      const char* config_json, size_t json_length) {
  if (!handle) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  asState(handle)->last_config_error = MIDISKETCH_CONFIG_OK;
  if (!hasGeneratedSong(handle)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  auto* sketch = asSketch(handle);

  if (!config_json || json_length == 0) {
    // NULL/empty config = regenerate with new seed only
    sketch->regenerateVocal(0);
  } else {
    midisketch::VocalConfig config;
    if (!parseAndValidateVocalConfig(handle, config_json, json_length, config)) {
      return MIDISKETCH_ERROR_INVALID_PARAM;
    }
    sketch->regenerateVocal(config);
  }
  return MIDISKETCH_OK;
}

MidiSketchError midisketch_generate_accompaniment_from_json(MidiSketchHandle handle,
                                                            const char* config_json,
                                                            size_t json_length) {
  if (!handle) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  asState(handle)->last_config_error = MIDISKETCH_CONFIG_OK;
  if (!config_json || !hasGeneratedSong(handle)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  midisketch::AccompanimentConfig config;
  if (!parseAndValidateAccompanimentConfig(handle, config_json, json_length, config)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  asSketch(handle)->generateAccompanimentForVocal(config);
  return MIDISKETCH_OK;
}

MidiSketchError midisketch_regenerate_accompaniment_from_json(MidiSketchHandle handle,
                                                              const char* config_json,
                                                              size_t json_length) {
  if (!handle) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  asState(handle)->last_config_error = MIDISKETCH_CONFIG_OK;
  if (!config_json || !hasGeneratedSong(handle)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  midisketch::AccompanimentConfig config;
  if (!parseAndValidateAccompanimentConfig(handle, config_json, json_length, config)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  asSketch(handle)->regenerateAccompaniment(config);
  return MIDISKETCH_OK;
}

MidiSketchError midisketch_set_vocal_notes_from_json(MidiSketchHandle handle, const char* json,
                                                     size_t json_length) {
  if (!handle) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  asState(handle)->last_config_error = MIDISKETCH_CONFIG_OK;
  if (!json) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  const std::string json_string(json, json_length);
  midisketch::json::Parser p(json_string);
  if (!p.isValid()) {
    asState(handle)->last_config_error = MIDISKETCH_CONFIG_INVALID_JSON;
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  // Parse SongConfig from "config" nested object
  midisketch::SongConfig config;
  if (p.has("config")) {
    midisketch::json::Parser config_parser = p.getObject("config");
    config.readFrom(config_parser);
    if (!config_parser.isValid()) {
      asState(handle)->last_config_error = MIDISKETCH_CONFIG_INVALID_JSON;
      return MIDISKETCH_ERROR_INVALID_PARAM;
    }
  }

  auto validation = midisketch::validateSongConfig(config);
  if (validation != midisketch::SongConfigError::OK) {
    asState(handle)->last_config_error = mapConfigError(validation);
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  std::vector<midisketch::NoteEvent> notes;
  if (!parseNoteEvents(json_string, notes)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  auto* sketch = asSketch(handle);
  return sketch->setVocalNotes(config, notes) ? MIDISKETCH_OK : MIDISKETCH_ERROR_INVALID_PARAM;
}

const char* midisketch_get_melody_json(MidiSketchHandle handle) {
  if (!handle) return nullptr;

  const auto* sketch = asSketch(handle);
  const midisketch::MelodyData melody = sketch->getMelody();
  std::ostringstream out;
  midisketch::json::Writer writer(out);
  writer.beginObject().write("seed", melody.seed).beginArray("notes");
  for (const auto& note : melody.notes) {
    writer.beginObject()
        .write("start_tick", note.start_tick)
        .write("duration", note.duration)
        .write("pitch", static_cast<unsigned>(note.note))
        .write("velocity", static_cast<unsigned>(note.velocity))
        .endObject();
  }
  writer.endArray().endObject();

  static thread_local std::string melody_json;
  melody_json = out.str();
  return melody_json.c_str();
}

MidiSketchError midisketch_set_melody_from_json(MidiSketchHandle handle, const char* json,
                                                size_t json_length) {
  if (!handle) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  asState(handle)->last_config_error = MIDISKETCH_CONFIG_OK;
  if (!json || !hasGeneratedSong(handle)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  const std::string json_string(json, json_length);
  midisketch::json::Parser parser(json_string);
  if (!parser.isValid()) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  midisketch::MelodyData melody;
  melody.seed = parser.getUint("seed", 0);
  if (!parser.isValid()) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }
  if (!parseNoteEvents(json_string, melody.notes)) {
    return MIDISKETCH_ERROR_INVALID_PARAM;
  }

  auto* sketch = asSketch(handle);
  return sketch->setMelody(melody) ? MIDISKETCH_OK : MIDISKETCH_ERROR_INVALID_PARAM;
}

const char* midisketch_version(void) { return midisketch::MidiSketch::version(); }

void* midisketch_malloc(size_t size) { return malloc(size); }

void midisketch_free(void* ptr) { free(ptr); }

// ============================================================================
// Piano Roll Safety API Implementation
// ============================================================================

namespace {

// Helper to check if a value is in a vector
bool containsPitchClass(const std::vector<int>& vec, int value) {
  return std::find(vec.begin(), vec.end(), value) != vec.end();
}

// Static buffer for single-tick queries
MidiSketchPianoRollInfo s_single_info;

// Track name lookup
const char* TRACK_NAMES[] = {"Vocal", "Chord",    "Bass", "Drums", "SE",
                             "Motif", "Arpeggio", "Aux",  "Guitar"};

// Fill piano roll info for a single tick.
// Notes are classified in the internal C major space the song's tracks, vocal
// range and timeline live in; current_key reports the output shift separately.
void fillPianoRollInfo(MidiSketchPianoRollInfo* info, const midisketch::Song& song,
                       const midisketch::IHarmonyContext& harmony,
                       const midisketch::GeneratorParams& params, uint32_t tick,
                       uint8_t prev_pitch = 255) {
  info->tick = tick;
  info->chord_degree = harmony.getChordDegreeAt(tick);

  // Get current key considering modulation
  uint8_t base_key = static_cast<uint8_t>(params.key);
  info->current_key = midisketch::getCurrentKey(song, tick, base_key);

  // The timeline's chord at the tick, registered extensions and secondary
  // dominants included.
  midisketch::ChordTones timeline_tones = harmony.getChordTonesAt(tick);
  std::vector<int> chord_tones(timeline_tones.begin(), timeline_tones.end());
  std::vector<int> tensions;
  if (harmony.isSecondaryDominantAt(tick)) {
    // Dom7 tensions: 9th and 13th
    int root_pc = midisketch::degreeToSemitone(info->chord_degree);
    tensions = {(root_pc + 2) % 12, (root_pc + 9) % 12};
  } else {
    tensions = midisketch::getAvailableTensionPitchClasses(info->chord_degree);
  }
  auto scale_tones = midisketch::getScalePitchClasses(0);

  // Clear recommended notes
  info->recommended_count = 0;
  uint8_t used_pitch_classes = 0;  // Bit mask for pitch classes already in recommended

  // Process each MIDI note
  for (int note = 0; note < 128; ++note) {
    int pc = note % 12;
    uint16_t reason = MIDISKETCH_REASON_NONE;
    info->collision[note] = {0, 0, 0};  // Clear collision info

    // 0. Vocal range check (highest priority)
    if (note < params.vocal_low) {
      info->safety[note] = MIDISKETCH_NOTE_DISSONANT;
      info->reason[note] = MIDISKETCH_REASON_OUT_OF_RANGE | MIDISKETCH_REASON_TOO_LOW;
      continue;
    }
    if (note > params.vocal_high) {
      info->safety[note] = MIDISKETCH_NOTE_DISSONANT;
      info->reason[note] = MIDISKETCH_REASON_OUT_OF_RANGE | MIDISKETCH_REASON_TOO_HIGH;
      continue;
    }

    // 1. BGM collision check
    midisketch::CollisionResult collision =
        midisketch::checkBgmCollisionDetailed(song, harmony, tick, static_cast<uint8_t>(note));

    if (collision.type == midisketch::CollisionType::Severe) {
      info->safety[note] = MIDISKETCH_NOTE_DISSONANT;
      info->collision[note] = {static_cast<uint8_t>(collision.track), collision.colliding_pitch,
                               collision.interval};
      if (collision.interval == 1) {
        reason = MIDISKETCH_REASON_MINOR_2ND;
      } else if (collision.interval == 11) {
        reason = MIDISKETCH_REASON_MAJOR_7TH;
      }
      info->reason[note] = reason;
      continue;
    }

    if (collision.type == midisketch::CollisionType::Mild) {
      reason |= MIDISKETCH_REASON_TRITONE;
      info->collision[note] = {static_cast<uint8_t>(collision.track), collision.colliding_pitch,
                               collision.interval};
    }

    // 2. Low register check (C4 = 60)
    bool is_low_register = (note < 60);
    if (is_low_register) {
      reason |= MIDISKETCH_REASON_LOW_REGISTER;
    }

    // 3. Large leap check (if prev_pitch provided)
    if (prev_pitch != 255 && prev_pitch < 128) {
      int leap = std::abs(note - static_cast<int>(prev_pitch));
      if (leap >= 9) {  // 6th or more (9+ semitones)
        reason |= MIDISKETCH_REASON_LARGE_LEAP;
      }
    }

    // 4. Harmonic classification
    bool is_chord_tone = containsPitchClass(chord_tones, pc);
    bool is_tension = containsPitchClass(tensions, pc);
    bool is_scale_tone = containsPitchClass(scale_tones, pc);

    if (is_chord_tone) {
      reason |= MIDISKETCH_REASON_CHORD_TONE;
      // Low register chord tones get warning
      info->safety[note] = is_low_register ? MIDISKETCH_NOTE_WARNING : MIDISKETCH_NOTE_SAFE;
    } else if (is_tension) {
      reason |= MIDISKETCH_REASON_TENSION;
      info->safety[note] = MIDISKETCH_NOTE_WARNING;
    } else if (is_scale_tone) {
      reason |= MIDISKETCH_REASON_SCALE_TONE | MIDISKETCH_REASON_PASSING_TONE;
      info->safety[note] = MIDISKETCH_NOTE_WARNING;
    } else {
      reason |= MIDISKETCH_REASON_NON_SCALE;
      info->safety[note] = MIDISKETCH_NOTE_DISSONANT;
    }

    // If tritone collision, downgrade to warning if not already dissonant
    if ((reason & MIDISKETCH_REASON_TRITONE) && info->safety[note] == MIDISKETCH_NOTE_SAFE) {
      info->safety[note] = MIDISKETCH_NOTE_WARNING;
    }

    // If large leap, add warning if clean
    if ((reason & MIDISKETCH_REASON_LARGE_LEAP) && info->safety[note] == MIDISKETCH_NOTE_SAFE) {
      info->safety[note] = MIDISKETCH_NOTE_WARNING;
    }

    info->reason[note] = reason;

    // Build recommended notes (chord tones in vocal range, no collision, unique pitch class)
    if (is_chord_tone && !is_low_register && collision.type == midisketch::CollisionType::None &&
        info->recommended_count < 8) {
      // Check if this pitch class is already recommended
      if (!(used_pitch_classes & (1 << pc))) {
        info->recommended[info->recommended_count] = static_cast<uint8_t>(note);
        info->recommended_count++;
        used_pitch_classes |= (1 << pc);
      }
    }
  }
}

}  // namespace

MidiSketchPianoRollData* midisketch_get_piano_roll_safety(MidiSketchHandle handle,
                                                          uint32_t start_tick, uint32_t end_tick,
                                                          uint32_t step) {
  if (!handle || step == 0 || start_tick > end_tick) {
    return nullptr;
  }

  auto* sketch = asSketch(handle);
  const auto& song = sketch->getSong();
  const auto& harmony = sketch->getHarmonyContext();
  const auto& params = sketch->getParams();

  const uint32_t total_ticks = song.arrangement().totalTicks();
  end_tick = std::min(end_tick, total_ticks);
  if (start_tick > end_tick) {
    return nullptr;
  }

  constexpr size_t kMaxPianoRollBatchCount = 100000;
  const size_t requested_count = (end_tick - start_tick) / step + 1;
  const bool truncated = requested_count > kMaxPianoRollBatchCount;
  const size_t count = std::min(requested_count, kMaxPianoRollBatchCount);
  if (count == 0 || count > std::numeric_limits<size_t>::max() / sizeof(MidiSketchPianoRollInfo)) {
    return nullptr;
  }

  // Allocate result
  auto* result = static_cast<MidiSketchPianoRollData*>(malloc(sizeof(MidiSketchPianoRollData)));
  if (!result) return nullptr;

  result->data =
      static_cast<MidiSketchPianoRollInfo*>(malloc(sizeof(MidiSketchPianoRollInfo) * count));
  if (!result->data) {
    free(result);
    return nullptr;
  }
  constexpr size_t kPianoRollTruncatedFlag = size_t{1} << (std::numeric_limits<size_t>::digits - 1);
  result->count = count | (truncated ? kPianoRollTruncatedFlag : 0);

  // Fill each tick
  for (size_t i = 0; i < count; ++i) {
    uint32_t tick = start_tick + static_cast<uint32_t>(i) * step;
    fillPianoRollInfo(&result->data[i], song, harmony, params, tick);
  }

  return result;
}

MidiSketchPianoRollInfo* midisketch_get_piano_roll_safety_at(MidiSketchHandle handle,
                                                             uint32_t tick) {
  if (!handle) return nullptr;

  auto* sketch = asSketch(handle);
  const auto& song = sketch->getSong();
  const auto& harmony = sketch->getHarmonyContext();
  const auto& params = sketch->getParams();

  fillPianoRollInfo(&s_single_info, song, harmony, params, tick);
  return &s_single_info;
}

MidiSketchPianoRollInfo* midisketch_get_piano_roll_safety_with_context(MidiSketchHandle handle,
                                                                       uint32_t tick,
                                                                       uint8_t prev_pitch) {
  if (!handle) return nullptr;

  auto* sketch = asSketch(handle);
  const auto& song = sketch->getSong();
  const auto& harmony = sketch->getHarmonyContext();
  const auto& params = sketch->getParams();

  fillPianoRollInfo(&s_single_info, song, harmony, params, tick, prev_pitch);
  return &s_single_info;
}

void midisketch_free_piano_roll_data(MidiSketchPianoRollData* data) {
  if (data) {
    free(data->data);
    free(data);
  }
}

size_t midisketch_piano_roll_data_count(const MidiSketchPianoRollData* data) {
  if (!data) return 0;
  constexpr size_t kPianoRollTruncatedFlag = size_t{1} << (std::numeric_limits<size_t>::digits - 1);
  return data->count & ~kPianoRollTruncatedFlag;
}

uint8_t midisketch_piano_roll_data_was_truncated(const MidiSketchPianoRollData* data) {
  if (!data) return 0;
  constexpr size_t kPianoRollTruncatedFlag = size_t{1} << (std::numeric_limits<size_t>::digits - 1);
  return (data->count & kPianoRollTruncatedFlag) != 0;
}

const char* midisketch_reason_to_string(uint16_t reason) {
  // Static buffer for result
  static char buffer[256];
  buffer[0] = '\0';

  if (reason == MIDISKETCH_REASON_NONE) {
    return "None";
  }

  bool first = true;
  auto append = [&](const char* str) {
    if (!first) strcat(buffer, ", ");
    strcat(buffer, str);
    first = false;
  };

  if (reason & MIDISKETCH_REASON_CHORD_TONE) append("Chord tone");
  if (reason & MIDISKETCH_REASON_TENSION) append("Tension");
  if (reason & MIDISKETCH_REASON_SCALE_TONE) append("Scale tone");
  if (reason & MIDISKETCH_REASON_LOW_REGISTER) append("Low register");
  if (reason & MIDISKETCH_REASON_TRITONE) append("Tritone");
  if (reason & MIDISKETCH_REASON_LARGE_LEAP) append("Large leap");
  if (reason & MIDISKETCH_REASON_MINOR_2ND) append("Minor 2nd collision");
  if (reason & MIDISKETCH_REASON_MAJOR_7TH) append("Major 7th collision");
  if (reason & MIDISKETCH_REASON_NON_SCALE) append("Non-scale tone");
  if (reason & MIDISKETCH_REASON_PASSING_TONE) append("Passing tone");
  if (reason & MIDISKETCH_REASON_OUT_OF_RANGE) append("Out of range");
  if (reason & MIDISKETCH_REASON_TOO_HIGH) append("Too high");
  if (reason & MIDISKETCH_REASON_TOO_LOW) append("Too low");

  return buffer;
}

const char* midisketch_collision_to_string(const MidiSketchCollisionInfo* collision) {
  if (!collision || collision->interval_semitones == 0) {
    return "";
  }

  // Static buffer for result
  static char buffer[64];

  const char* track_name = "Unknown";
  if (collision->track_role < 9) {
    track_name = TRACK_NAMES[collision->track_role];
  }

  int octave = collision->colliding_pitch / 12 - 1;
  const char* note_name =
      midisketch::NOTE_NAMES[midisketch::getPitchClass(collision->colliding_pitch)];

  const char* interval_name = (collision->interval_semitones == 1)    ? "minor 2nd"
                              : (collision->interval_semitones == 6)  ? "tritone"
                              : (collision->interval_semitones == 11) ? "major 7th"
                                                                      : "interval";

  snprintf(buffer, sizeof(buffer), "%s %s%d %s", track_name, note_name, octave, interval_name);
  return buffer;
}

}  // extern "C"
