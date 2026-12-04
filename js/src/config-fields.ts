/**
 * Field mapping table for SongConfig JSON serialization.
 *
 * Single source of truth for JS camelCase <-> C++ snake_case mapping.
 * When adding a new field: add one entry here + update SongConfig type in types.ts.
 */

import type { AccompanimentConfig, SongConfig, VocalConfig } from './types';

interface ConfigField {
  js: keyof SongConfig;
  cpp: string;
  default: number | boolean;
  type: 'number' | 'boolean';
}

interface NestedField {
  cpp: string;
  fields: readonly ConfigField[];
}

// Top-level SongConfig fields
export const CONFIG_FIELDS: readonly ConfigField[] = [
  { js: 'stylePresetId', cpp: 'style_preset_id', default: 0, type: 'number' },
  { js: 'blueprintId', cpp: 'blueprint_id', default: 255, type: 'number' },
  { js: 'mood', cpp: 'mood', default: 0, type: 'number' },
  { js: 'moodExplicit', cpp: 'mood_explicit', default: false, type: 'boolean' },
  { js: 'key', cpp: 'key', default: 0, type: 'number' },
  { js: 'bpm', cpp: 'bpm', default: 0, type: 'number' },
  { js: 'seed', cpp: 'seed', default: 0, type: 'number' },
  { js: 'chordProgressionId', cpp: 'chord_progression_id', default: 255, type: 'number' },
  { js: 'formId', cpp: 'form', default: 0, type: 'number' },
  { js: 'formExplicit', cpp: 'form_explicit', default: false, type: 'boolean' },
  { js: 'introBars', cpp: 'intro_bars', default: 0, type: 'number' },
  { js: 'shortRefrainReturn', cpp: 'short_refrain_return', default: false, type: 'boolean' },
  { js: 'targetDurationSeconds', cpp: 'target_duration_seconds', default: 0, type: 'number' },
  { js: 'vocalAttitude', cpp: 'vocal_attitude', default: 0, type: 'number' },
  { js: 'vocalStyle', cpp: 'vocal_style', default: 0, type: 'number' },
  { js: 'driveFeel', cpp: 'drive_feel', default: 50, type: 'number' },
  { js: 'driveFeelExplicit', cpp: 'drive_feel_explicit', default: false, type: 'boolean' },
  { js: 'drumsEnabled', cpp: 'drums_enabled', default: true, type: 'boolean' },
  { js: 'drumsEnabledExplicit', cpp: 'drums_enabled_explicit', default: false, type: 'boolean' },
  { js: 'arpeggioEnabled', cpp: 'arpeggio_enabled', default: false, type: 'boolean' },
  { js: 'guitarEnabled', cpp: 'guitar_enabled', default: true, type: 'boolean' },
  { js: 'skipVocal', cpp: 'skip_vocal', default: false, type: 'boolean' },
  { js: 'vocalLow', cpp: 'vocal_low', default: 60, type: 'number' },
  { js: 'vocalHigh', cpp: 'vocal_high', default: 79, type: 'number' },
  { js: 'compositionStyle', cpp: 'composition_style', default: 0, type: 'number' },
  {
    js: 'compositionStyleExplicit',
    cpp: 'composition_style_explicit',
    default: false,
    type: 'boolean',
  },
  { js: 'motifRepeatScope', cpp: 'motif_repeat_scope', default: 0, type: 'number' },
  { js: 'arrangementGrowth', cpp: 'arrangement_growth', default: 0, type: 'number' },
  { js: 'humanize', cpp: 'humanize', default: false, type: 'boolean' },
  { js: 'humanizeTiming', cpp: 'humanize_timing', default: 0.4, type: 'number' },
  { js: 'humanizeVelocity', cpp: 'humanize_velocity', default: 0.3, type: 'number' },
  { js: 'modulationTiming', cpp: 'modulation_timing', default: 0, type: 'number' },
  { js: 'modulationSemitones', cpp: 'modulation_semitones', default: 2, type: 'number' },
  { js: 'seEnabled', cpp: 'se_enabled', default: true, type: 'boolean' },
  { js: 'callSetting', cpp: 'call_setting', default: 0, type: 'number' },
  { js: 'callNotesEnabled', cpp: 'call_notes_enabled', default: true, type: 'boolean' },
  { js: 'introChant', cpp: 'intro_chant', default: 0, type: 'number' },
  { js: 'mixPattern', cpp: 'mix_pattern', default: 0, type: 'number' },
  { js: 'callDensity', cpp: 'call_density', default: 2, type: 'number' },
  { js: 'melodyTemplate', cpp: 'melody_template', default: 0, type: 'number' },
  { js: 'melodicComplexity', cpp: 'melodic_complexity', default: 1, type: 'number' },
  { js: 'hookIntensity', cpp: 'hook_intensity', default: 2, type: 'number' },
  {
    js: 'hookIntensityExplicit',
    cpp: 'hook_intensity_explicit',
    default: false,
    type: 'boolean',
  },
  { js: 'vocalGroove', cpp: 'vocal_groove', default: 0, type: 'number' },
  { js: 'vocalGrooveExplicit', cpp: 'vocal_groove_explicit', default: false, type: 'boolean' },
  { js: 'enableSyncopation', cpp: 'enable_syncopation', default: false, type: 'boolean' },
  {
    js: 'enableSyncopationExplicit',
    cpp: 'enable_syncopation_explicit',
    default: false,
    type: 'boolean',
  },
  { js: 'energyCurve', cpp: 'energy_curve', default: 0, type: 'number' },
  { js: 'addictiveMode', cpp: 'addictive_mode', default: false, type: 'boolean' },
  { js: 'moraRhythmMode', cpp: 'mora_rhythm_mode', default: 2, type: 'number' },
  { js: 'syllabicSubRate', cpp: 'syllabic_sub_rate', default: 0, type: 'number' },
  // Melody overrides
  { js: 'melodyMaxLeap', cpp: 'melody_max_leap', default: 0, type: 'number' },
  { js: 'melodySyncopationProb', cpp: 'melody_syncopation_prob', default: 0xff, type: 'number' },
  { js: 'melodyPhraseLength', cpp: 'melody_phrase_length', default: 0, type: 'number' },
  { js: 'melodyLongNoteRatio', cpp: 'melody_long_note_ratio', default: 0xff, type: 'number' },
  {
    js: 'melodyChorusRegisterShift',
    cpp: 'melody_chorus_register_shift',
    default: -128,
    type: 'number',
  },
  { js: 'melodyHookRepetition', cpp: 'melody_hook_repetition', default: 0, type: 'number' },
  { js: 'melodyUseLeadingTone', cpp: 'melody_use_leading_tone', default: 0, type: 'number' },
  // Motif overrides
  { js: 'motifLength', cpp: 'motif_length', default: 0, type: 'number' },
  { js: 'motifNoteCount', cpp: 'motif_note_count', default: 0, type: 'number' },
  { js: 'motifMotion', cpp: 'motif_motion', default: 0xff, type: 'number' },
  { js: 'motifRegisterHigh', cpp: 'motif_register_high', default: 0, type: 'number' },
  { js: 'motifRhythmDensity', cpp: 'motif_rhythm_density', default: 0xff, type: 'number' },
  // Explicit override flags
  { js: 'chordExtProbExplicit', cpp: 'chord_ext_prob_explicit', default: false, type: 'boolean' },
] as const;

// Arpeggio nested struct fields.
// pattern/speed/gate default to the "style decides" sentinels that ArpeggioParams
// is default-constructed with in C++, not to a concrete pattern.
const ARPEGGIO_FIELDS: readonly ConfigField[] = [
  { js: 'arpeggioPattern', cpp: 'pattern', default: 255, type: 'number' },
  { js: 'arpeggioSpeed', cpp: 'speed', default: 255, type: 'number' },
  {
    js: 'arpeggioOctaveRange',
    cpp: 'octave_range',
    default: 2,
    type: 'number',
  },
  { js: 'arpeggioGate', cpp: 'gate', default: -1, type: 'number' },
  {
    js: 'arpeggioSyncChord',
    cpp: 'sync_chord',
    default: true,
    type: 'boolean',
  },
  {
    js: 'arpeggioBaseVelocity',
    cpp: 'base_velocity',
    default: 90,
    type: 'number',
  },
] as const;

// ChordExtension nested struct fields
const CHORD_EXT_FIELDS: readonly ConfigField[] = [
  { js: 'chordExtSus', cpp: 'enable_sus', default: false, type: 'boolean' },
  { js: 'chordExt7th', cpp: 'enable_7th', default: false, type: 'boolean' },
  { js: 'chordExt9th', cpp: 'enable_9th', default: false, type: 'boolean' },
  {
    js: 'chordExtTritoneSub',
    cpp: 'tritone_sub',
    default: false,
    type: 'boolean',
  },
  {
    js: 'chordExtSusProb',
    cpp: 'sus_probability',
    default: 0.2,
    type: 'number',
  },
  {
    js: 'chordExt7thProb',
    cpp: 'seventh_probability',
    default: 0.15,
    type: 'number',
  },
  {
    js: 'chordExt9thProb',
    cpp: 'ninth_probability',
    default: 0.25,
    type: 'number',
  },
  {
    js: 'chordExtTritoneSubProb',
    cpp: 'tritone_sub_probability',
    default: 0.5,
    type: 'number',
  },
] as const;

// MotifChord nested struct fields
const MOTIF_CHORD_FIELDS: readonly ConfigField[] = [
  {
    js: 'motifMaxChordCount',
    cpp: 'max_chord_count',
    default: 4,
    type: 'number',
  },
] as const;

/**
 * Nested SongConfig structs, by their C++ object key.
 *
 * Exported so a test can ask whether every key the core writes is one the
 * table knows about: a nested group is a key in the JSON without being a field
 * in CONFIG_FIELDS, so a check that only knows the flat list reads three of
 * them as unmapped.
 */
export const NESTED_STRUCTS: readonly NestedField[] = [
  { cpp: 'arpeggio', fields: ARPEGGIO_FIELDS },
  { cpp: 'chord_extension', fields: CHORD_EXT_FIELDS },
  { cpp: 'motif_chord', fields: MOTIF_CHORD_FIELDS },
] as const;

// ============================================================================
// VocalConfig fields
// ============================================================================

export const VOCAL_FIELDS: readonly {
  js: string;
  cpp: string;
  default: number | boolean;
  type: 'number' | 'boolean';
}[] = [
  { js: 'seed', cpp: 'seed', default: 0, type: 'number' },
  { js: 'vocalLow', cpp: 'vocal_low', default: 60, type: 'number' },
  { js: 'vocalHigh', cpp: 'vocal_high', default: 79, type: 'number' },
  { js: 'vocalAttitude', cpp: 'vocal_attitude', default: 0, type: 'number' },
  { js: 'vocalStyle', cpp: 'vocal_style', default: 0, type: 'number' },
  { js: 'melodyTemplate', cpp: 'melody_template', default: 0, type: 'number' },
  { js: 'melodicComplexity', cpp: 'melodic_complexity', default: 1, type: 'number' },
  { js: 'hookIntensity', cpp: 'hook_intensity', default: 2, type: 'number' },
  { js: 'vocalGroove', cpp: 'vocal_groove', default: 0, type: 'number' },
  { js: 'compositionStyle', cpp: 'composition_style', default: 0, type: 'number' },
  { js: 'keepMotif', cpp: 'keep_motif', default: false, type: 'boolean' },
] as const;

// ============================================================================
// AccompanimentConfig fields
// ============================================================================

export const ACCOMPANIMENT_FIELDS: readonly {
  js: string;
  cpp: string;
  default: number | boolean;
  type: 'number' | 'boolean';
}[] = [
  { js: 'seed', cpp: 'seed', default: 0, type: 'number' },
  { js: 'drumsEnabled', cpp: 'drums_enabled', default: true, type: 'boolean' },
  { js: 'arpeggioEnabled', cpp: 'arpeggio_enabled', default: false, type: 'boolean' },
  { js: 'guitarEnabled', cpp: 'guitar_enabled', default: true, type: 'boolean' },
  { js: 'arpeggioPattern', cpp: 'arpeggio_pattern', default: 0, type: 'number' },
  { js: 'arpeggioSpeed', cpp: 'arpeggio_speed', default: 1, type: 'number' },
  { js: 'arpeggioOctaveRange', cpp: 'arpeggio_octave_range', default: 2, type: 'number' },
  { js: 'arpeggioGate', cpp: 'arpeggio_gate', default: 80, type: 'number' },
  { js: 'arpeggioSyncChord', cpp: 'arpeggio_sync_chord', default: true, type: 'boolean' },
  { js: 'chordExtSus', cpp: 'chord_ext_sus', default: false, type: 'boolean' },
  { js: 'chordExt7th', cpp: 'chord_ext_7th', default: false, type: 'boolean' },
  { js: 'chordExt9th', cpp: 'chord_ext_9th', default: false, type: 'boolean' },
  { js: 'chordExtTritoneSub', cpp: 'chord_ext_tritone_sub', default: false, type: 'boolean' },
  { js: 'chordExtSusProb', cpp: 'chord_ext_sus_prob', default: 0.2, type: 'number' },
  { js: 'chordExt7thProb', cpp: 'chord_ext_7th_prob', default: 0.15, type: 'number' },
  { js: 'chordExt9thProb', cpp: 'chord_ext_9th_prob', default: 0.25, type: 'number' },
  { js: 'chordExtTritoneSubProb', cpp: 'chord_ext_tritone_sub_prob', default: 0.5, type: 'number' },
  { js: 'humanize', cpp: 'humanize', default: false, type: 'boolean' },
  { js: 'humanizeTiming', cpp: 'humanize_timing', default: 0.4, type: 'number' },
  { js: 'humanizeVelocity', cpp: 'humanize_velocity', default: 0.3, type: 'number' },
  { js: 'seEnabled', cpp: 'se_enabled', default: true, type: 'boolean' },
  { js: 'callEnabled', cpp: 'call_enabled', default: false, type: 'boolean' },
  { js: 'callDensity', cpp: 'call_density', default: 2, type: 'number' },
  { js: 'introChant', cpp: 'intro_chant', default: 0, type: 'number' },
  { js: 'mixPattern', cpp: 'mix_pattern', default: 0, type: 'number' },
  { js: 'callNotesEnabled', cpp: 'call_notes_enabled', default: true, type: 'boolean' },
] as const;

// ============================================================================
// Serialize VocalConfig / AccompanimentConfig
// ============================================================================

function serializeWithFields(
  config: Record<string, unknown>,
  fields: readonly { js: string; cpp: string }[],
): string {
  const obj: Record<string, unknown> = {};
  for (const { js, cpp } of fields) {
    const val = config[js];
    if (val !== undefined) {
      obj[cpp] = val;
    }
  }
  return JSON.stringify(obj);
}

/**
 * Serialize a JS VocalConfig to a C++ snake_case JSON string.
 */
export function serializeVocalConfig(config: VocalConfig): string {
  return serializeWithFields(config as unknown as Record<string, unknown>, VOCAL_FIELDS);
}

/**
 * Serialize a JS AccompanimentConfig to a C++ snake_case JSON string.
 */
export function serializeAccompanimentConfig(config: AccompanimentConfig): string {
  return serializeWithFields(config as unknown as Record<string, unknown>, ACCOMPANIMENT_FIELDS);
}

// ============================================================================
// Serialize / Deserialize SongConfig
// ============================================================================

/**
 * Serialize a JS SongConfig to a C++ snake_case JSON string.
 */
export function serializeConfig(config: SongConfig): string {
  const obj: Record<string, unknown> = {};
  const c = config as unknown as Record<string, unknown>;

  for (const { js, cpp } of CONFIG_FIELDS) {
    const val = c[js];
    if (val !== undefined) {
      obj[cpp] = val;
    }
  }

  if (c.callSetting === undefined && c.callEnabled !== undefined) {
    // Backward compatibility: explicit boolean callers can still force call on/off.
    obj.call_setting = c.callEnabled ? 1 : 2;
  }

  // Nested structs: flatten from JS top-level fields into C++ nested objects
  for (const { cpp: nestedKey, fields } of NESTED_STRUCTS) {
    const nested: Record<string, unknown> = {};
    for (const { js, cpp } of fields) {
      const val = c[js];
      if (val !== undefined) {
        nested[cpp] = val;
      }
    }
    if (Object.keys(nested).length > 0) {
      obj[nestedKey] = nested;
    }
  }

  return JSON.stringify(obj);
}

/**
 * Deserialize a C++ snake_case JSON string to a JS SongConfig.
 */
export function deserializeConfig(json: string): SongConfig {
  const obj = JSON.parse(json) as Record<string, unknown>;
  const config: Record<string, unknown> = {};

  for (const { js, cpp, default: def } of CONFIG_FIELDS) {
    config[js] = obj[cpp] ?? def;
  }
  // callSetting (0=Auto, 1=Enabled, 2=Disabled) is the source of truth.
  // Derive the legacy callEnabled boolean only when callSetting is unambiguous:
  // Enabled -> true, Disabled -> false, Auto -> leave undefined so callers can
  // distinguish "auto" from an explicit on/off decision.
  const callSetting = config.callSetting as number | undefined;
  if (callSetting === 1) {
    config.callEnabled = true;
  } else if (callSetting === 2) {
    config.callEnabled = false;
  } else {
    config.callEnabled = undefined;
  }

  // Nested structs: unflatten from C++ nested objects to JS top-level fields.
  // A missing nested object means "all of its fields defaulted", so every
  // SongConfig property stays defined regardless of how partial the JSON is.
  for (const { cpp: nestedKey, fields } of NESTED_STRUCTS) {
    const nested = obj[nestedKey] as Record<string, unknown> | undefined;
    for (const { js, cpp, default: def } of fields) {
      config[js] = nested?.[cpp] ?? def;
    }
  }

  return config as unknown as SongConfig;
}
