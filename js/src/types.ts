/**
 * Types and interfaces for midi-sketch
 */

// ============================================================================
// Song Configuration Types
// ============================================================================

/**
 * Song configuration for style-based generation
 */
export interface SongConfig {
  // Basic settings
  /** Style preset ID */
  stylePresetId: number;
  /** Key (0-11) */
  key: number;
  /**
   * BPM. 0 = implicit: a blueprint set by blueprintId plays at its own tempo;
   * otherwise the explicit mood's tempo, else the style preset's, with a random
   * blueprint drawn from those whose range holds it.
   */
  bpm: number;
  /** Random seed (0 = random) */
  seed: number;
  /** Chord progression ID */
  chordProgressionId: number;
  /** Form/structure pattern ID */
  formId: number;
  /**
   * Target opening instrumental length in bars for an implicit timed RhythmLock flow (0-24).
   * Extends the default in whole four-bar phrases available from the first verse and pre-chorus.
   * 0 keeps the default. An opening chant takes precedence.
   */
  introBars?: number;
  /** Add a short refrain repeat before the final chorus in implicit timed RhythmLock. */
  shortRefrainReturn?: boolean;
  /**
   * Vocal attitude: 0=Clean (chord tones preferred), 1=Expressive (adds fallback tensions),
   * 2=Raw (all scale tones). It only changes notes where a pitch is chosen from a candidate
   * set (locked-rhythm and fallback paths); skeleton-path phrases give Clean and Expressive
   * the same notes.
   */
  vocalAttitude: number;
  /** Enable drums */
  drumsEnabled: boolean;
  /** True if drumsEnabled was explicitly set by user */
  drumsEnabledExplicit: boolean;
  /**
   * Blueprint ID: 0=Traditional, 1=RhythmLock, 2=StoryPop, 3=Ballad, 4=IdolStandard,
   * 5=IdolHyper, 6=IdolKawaii, 7=IdolCoolPop, 8=IdolEmo, 9=BehavioralLoop.
   * 255 (the default everywhere) draws a blueprint that holds the style tempo; a
   * named blueprint 0-9 plays at its own tempo.
   */
  blueprintId: number;

  // Arpeggio settings
  /** Enable arpeggio */
  arpeggioEnabled: boolean;
  /** Enable guitar track */
  guitarEnabled: boolean;
  /** Arpeggio pattern: 0=Up, 1=Down, 2=UpDown, 3=Random, 4=Pinwheel, 5=PedalRoot, 6=Alberti, 7=BrokenChord, 255=Auto (default) */
  arpeggioPattern: number;
  /** Arpeggio speed: 0=Eighth, 1=Sixteenth, 2=Triplet, 255=Auto (default) */
  arpeggioSpeed: number;
  /** Arpeggio octave range (1-3) */
  arpeggioOctaveRange: number;
  /** Arpeggio gate length (0.0-1.0), or -1 for the style default (default) */
  arpeggioGate: number;

  // Vocal settings
  /** Vocal range lower bound: internal C-major pitch (sounding = pitch + key) */
  vocalLow: number;
  /** Vocal range upper bound: internal C-major pitch (sounding = pitch + key) */
  vocalHigh: number;
  /** Skip vocal generation (for BGM-first workflow) */
  skipVocal: boolean;

  // Humanization
  // SongConfig and AccompanimentConfig both use float values in the 0.0-1.0 range.
  /** Accepted, has no effect: the generator applies no timing or velocity variation */
  humanize: boolean;
  /** Accepted (0.0-1.0), has no effect */
  humanizeTiming: number;
  /** Accepted (0.0-1.0), has no effect */
  humanizeVelocity: number;

  // Chord extensions
  // SongConfig and AccompanimentConfig both use float probabilities in the 0.0-1.0 range.
  /** Enable sus2/sus4 chords */
  chordExtSus: boolean;
  /** Enable 7th chords */
  chordExt7th: boolean;
  /** Enable 9th chords */
  chordExt9th: boolean;
  /** Enable tritone substitution (V7 -> bII7) */
  chordExtTritoneSub: boolean;
  /** Sus chord probability (0.0-1.0) */
  chordExtSusProb: number;
  /** 7th chord probability (0.0-1.0) */
  chordExt7thProb: number;
  /** 9th chord probability (0.0-1.0) */
  chordExt9thProb: number;
  /** Tritone substitution probability (0.0-1.0) */
  chordExtTritoneSubProb: number;

  // Composition style
  /** Composition style: 0=MelodyLead, 1=BackgroundMotif, 2=SynthDriven */
  compositionStyle: number;
  /** True when compositionStyle should override the style preset. */
  compositionStyleExplicit: boolean;

  // Duration
  /** Target duration in seconds (0 = use formId) */
  targetDurationSeconds: number;

  // Modulation settings
  /** Modulation timing: 0=None, 1=LastChorus, 2=AfterBridge, 3=EachChorus, 4=Random */
  modulationTiming: number;
  /** Modulation semitones (+1 to +4) */
  modulationSemitones: number;

  // SE/Call settings
  /** Enable SE track */
  seEnabled: boolean;
  /** Call setting: 0=Auto, 1=Enabled, 2=Disabled. Source of truth for call state. */
  callSetting?: number;
  /**
   * Enable call feature (legacy boolean view of callSetting).
   * Deprecated for config state; use callSetting for the Auto/Enabled/Disabled distinction.
   * Derived as: Enabled(1) -> true, Disabled(2) -> false, Auto(0) -> undefined.
   */
  callEnabled?: boolean;
  /** Output calls as notes */
  callNotesEnabled: boolean;
  /** Intro chant: 0=None, 1=Gachikoi, 2=Shouting */
  introChant: number;
  /** Mix pattern: 0=None, 1=Standard, 2=Tiger */
  mixPattern: number;
  /** Call density: 0=None, 1=Minimal, 2=Standard, 3=Intense */
  callDensity: number;

  // Vocal style settings
  /** Vocal style preset: 0=Auto, 1=Standard, 2=Vocaloid, etc. */
  vocalStyle: number;
  /**
   * Melody template: 0=Auto, 1=PlateauTalk, 2=RunUpTarget, etc. On rhythm-locked RhythmSync
   * blueprints (1, 5, 7, 9) it only sets how often a restated hook is varied; generation warns.
   */
  melodyTemplate: number;

  // Arrangement settings
  /** Arrangement growth: 0=LayerAdd, 1=RegisterAdd */
  arrangementGrowth: number;

  // Arpeggio sync settings
  /** Sync arpeggio with chord changes (default=true) */
  arpeggioSyncChord: boolean;
  /** Accepted, has no effect: every arpeggio note is written at the track's fixed velocity */
  arpeggioBaseVelocity: number;

  // Motif settings (for BackgroundMotif style)
  /** Motif repeat scope: 0=FullSong, 1=Section */
  motifRepeatScope: number;
  /** Max chord count (0=no limit, 2-8) */
  motifMaxChordCount: number;

  // Melodic complexity and hook control
  /** Melodic complexity: 0=Simple, 1=Standard, 2=Complex */
  melodicComplexity: number;
  /**
   * Hook intensity: 0=Off, 1=Light, 2=Normal, 3=Strong, 4=Maximum. Off writes no hook phrase,
   * chant or chorus head return. The other tiers place the hook in the same spots and only weight
   * its contour and chant more strongly, so neighbouring tiers (Normal and Strong most of all)
   * often write the same notes.
   */
  hookIntensity: number;
  /** True if hookIntensity was explicitly set by user (blueprint and mode defaults keep it) */
  hookIntensityExplicit: boolean;
  /**
   * Vocal rhythm feel: 0=Straight, 1=OffBeat, 2=Swing, 3=Syncopated, 4=Driving16th, 5=Bouncy8th.
   * Syncopated and Driving16th write longer anticipation rests before phrases. OffBeat, Swing and
   * Bouncy8th only weight syncopation, so they need enableSyncopation and a vocal that is not
   * mora-timed (moraRhythmMode 0, or 2=Auto with vocalStyle 3, 6, 7 or 12). Otherwise, and on
   * rhythm-locked RhythmSync blueprints (1, 5, 7, 9), they write the same notes as Straight.
   * Onsets stay on the grid for every value.
   */
  vocalGroove: number;
  /** True if vocalGroove was explicitly set by user (blueprint defaults keep it) */
  vocalGrooveExplicit: boolean;

  // Mood override
  /** Mood preset override (0-23, used when moodExplicit=true) */
  mood: number;
  /** 0=derive from style, 1=use mood field */
  moodExplicit: boolean;

  // Form control
  /** 0=may randomize, 1=use formId exactly */
  formExplicit: boolean;

  // Drive and addictive
  /** Drive feel: 0=laid-back, 50=neutral, 100=aggressive */
  driveFeel: number;
  /** True if driveFeel was explicitly set by user (the RhythmSync lead default keeps it) */
  driveFeelExplicit: boolean;
  /** Enable Behavioral Loop mode (fixed riff, maximum hook) */
  addictiveMode: boolean;

  /** Mora rhythm mode: 0=Standard, 1=MoraTimed, 2=Auto */
  moraRhythmMode: number;

  /** Syllabic subdivision rate: 0=style default, 1-100=override % */
  syllabicSubRate?: number;

  // Syncopation
  /**
   * Enable syncopation effects (default=false). A mora-timed vocal takes only its barline
   * crossing from it, and a rhythm-locked RhythmSync vocal none of it.
   */
  enableSyncopation: boolean;
  /** True if enableSyncopation was explicitly set by user (an explicit false keeps it off) */
  enableSyncopationExplicit: boolean;

  // Energy curve
  /** Energy curve: 0=GradualBuild, 1=FrontLoaded, 2=WavePattern, 3=SteadyState */
  energyCurve: number;

  // Melody overrides
  /**
   * Max leap interval: 0 = the blueprint's leap budget, 1-12 = caps that budget.
   * Style preset and complexity leap values are defaults and never narrow it.
   */
  melodyMaxLeap: number;
  /**
   * Syncopation probability: 0xFF=preset, 0-100=override. No effect on a mora-timed vocal
   * (moraRhythmMode 1, or 2=Auto on most vocal styles) or a rhythm-locked RhythmSync one;
   * generation warns.
   */
  melodySyncopationProb: number;
  /** Phrase length in bars: 0=preset, 1-8 */
  melodyPhraseLength: number;
  /**
   * Long note ratio: 0xFF=preset, 0-100=override. No effect on a mora-timed vocal
   * (moraRhythmMode 1, or 2=Auto on most vocal styles) or a rhythm-locked RhythmSync one;
   * generation warns.
   */
  melodyLongNoteRatio: number;
  /** Chorus register shift: -128=preset, -12 to +12 */
  melodyChorusRegisterShift: number;
  /** Hook repetition: 0=preset, 1=off, 2=on */
  melodyHookRepetition: number;
  /**
   * Section-boundary pickup notes: 0 or 2 = the pickups the section transition
   * calls for (B to Chorus, Intro to A, ...), 1 = none. 2 adds no pickup where
   * the transition has none.
   */
  melodyUseLeadingTone: number;

  // Motif overrides
  /** Motif length: 0=auto, 1/2/4 bars */
  motifLength: number;
  /** Motif note count: 0=auto, 3-8 */
  motifNoteCount: number;
  /** Motif motion: 0xFF=preset, 0-5=override (0=Stepwise..5=Ostinato) */
  motifMotion: number;
  /** Motif register: 0=auto, 1=low, 2=high */
  motifRegisterHigh: number;
  /** Motif rhythm density: 0xFF=preset, 0-2=override (0=Sparse..2=Driving) */
  motifRhythmDensity: number;

  // Explicit override flags
  /** True if chord extension probabilities were explicitly set by user */
  chordExtProbExplicit: boolean;
}

/**
 * Note input for custom vocal track
 */
export interface NoteInput {
  /** Note start time in ticks */
  startTick: number;
  /** Note duration in ticks */
  duration: number;
  /**
   * Sounding MIDI pitch (0-127), as getEvents() and getMelody() return it. The
   * generator's internal C-major pitch sounds at `internal + key + (modulation_tick > 0
   * && startTick >= modulation_tick ? modulation_semitones : 0)`; analysis surfaces
   * (getDissonanceReport(), the piano roll) are in that internal key.
   */
  pitch: number;
  /** Note velocity (0-127) */
  velocity: number;
}

/**
 * Serializable vocal melody returned by MidiSketch.getMelody().
 */
export interface MelodyData {
  /** Random seed used to generate the melody */
  seed: number;
  /** Vocal notes in playback order */
  notes: NoteInput[];
}

// ============================================================================
// Vocal and Accompaniment Configuration Types
// ============================================================================

/**
 * Vocal regeneration configuration
 */
export interface VocalConfig {
  /** Random seed (0 = new random) */
  seed?: number;
  /** Vocal range lower bound, 36-96: internal C-major pitch (sounding = pitch + key) */
  vocalLow?: number;
  /** Vocal range upper bound, 36-96: internal C-major pitch (sounding = pitch + key) */
  vocalHigh?: number;
  /** Vocal attitude: 0=Clean, 1=Expressive, 2=Raw (see SongConfig.vocalAttitude) */
  vocalAttitude?: number;
  /** Vocal style preset: 0=Auto, 1=Standard, 2=Vocaloid, etc. */
  vocalStyle?: number;
  /** Melody template: 0=Auto, 1=PlateauTalk, 2=RunUpTarget, etc. (see SongConfig.melodyTemplate) */
  melodyTemplate?: number;
  /** Melodic complexity: 0=Simple, 1=Standard, 2=Complex */
  melodicComplexity?: number;
  /** Hook intensity: 0=Off, 1=Light, 2=Normal, 3=Strong, 4=Maximum */
  hookIntensity?: number;
  /** Vocal rhythm feel: 0=Straight, 1=OffBeat, 2=Swing, etc. (see SongConfig.vocalGroove) */
  vocalGroove?: number;
  /** Composition style: 0=MelodyLead, 1=BackgroundMotif, 2=SynthDriven */
  compositionStyle?: number;
  /** RhythmSync: keep existing Motif as coordinate axis (default: regenerate both) */
  keepMotif?: boolean;
}

/**
 * Configuration for accompaniment generation/regeneration.
 */
export interface AccompanimentConfig {
  /** Random seed for BGM (0 = auto-generate) */
  seed?: number;

  // Drums
  /** Enable drums */
  drumsEnabled?: boolean;

  // Arpeggio
  /** Enable arpeggio */
  arpeggioEnabled?: boolean;
  /** Enable guitar track */
  guitarEnabled?: boolean;
  /** Arpeggio pattern: 0=Up, 1=Down, 2=UpDown, 3=Random, 4=Pinwheel, 5=PedalRoot, 6=Alberti, 7=BrokenChord */
  arpeggioPattern?: number;
  /** Arpeggio speed: 0=Eighth, 1=Sixteenth, 2=Triplet */
  arpeggioSpeed?: number;
  /** Arpeggio octave range: 1-3 */
  arpeggioOctaveRange?: number;
  /** Arpeggio gate length: 0-100 */
  arpeggioGate?: number;
  /** Sync arpeggio with chord changes */
  arpeggioSyncChord?: boolean;

  // Chord Extensions
  /** Enable sus chord extension */
  chordExtSus?: boolean;
  /** Enable 7th chord extension */
  chordExt7th?: boolean;
  /** Enable 9th chord extension */
  chordExt9th?: boolean;
  /** Enable tritone substitution (V7 -> bII7) */
  chordExtTritoneSub?: boolean;
  /** Sus probability: 0.0-1.0 */
  chordExtSusProb?: number;
  /** 7th probability: 0.0-1.0 */
  chordExt7thProb?: number;
  /** 9th probability: 0.0-1.0 */
  chordExt9thProb?: number;
  /** Tritone substitution probability: 0.0-1.0 */
  chordExtTritoneSubProb?: number;

  // Humanization
  /** Accepted, has no effect: the generator applies no timing or velocity variation */
  humanize?: boolean;
  /** Accepted (0.0-1.0), has no effect */
  humanizeTiming?: number;
  /** Accepted (0.0-1.0), has no effect */
  humanizeVelocity?: number;

  // SE
  /** Enable SE track */
  seEnabled?: boolean;

  // Call System
  /** Enable call system */
  callEnabled?: boolean;
  /** Call density: 0=None, 1=Minimal, 2=Standard, 3=Intense. None emits no calls. */
  callDensity?: number;
  /** Intro chant: 0=None, 1=Gachikoi, 2=Shouting */
  introChant?: number;
  /** Mix pattern: 0=None, 1=Standard, 2=Tiger */
  mixPattern?: number;
  /** Output call as MIDI notes */
  callNotesEnabled?: boolean;
}

// ============================================================================
// Piano Roll Safety Types
// ============================================================================

/**
 * Note safety level for piano roll visualization
 */
export const NoteSafety = {
  /** Green: chord tone, safe to use */
  Safe: 0,
  /** Yellow: tension, low register, or passing tone */
  Warning: 1,
  /** Red: dissonant or out of range */
  Dissonant: 2,
} as const;

export type NoteSafetyLevel = (typeof NoteSafety)[keyof typeof NoteSafety];

/**
 * Reason flags for note safety (bitfield, can be combined)
 */
export const NoteReason = {
  None: 0,
  // Positive reasons (green)
  ChordTone: 1, // Chord tone (root, 3rd, 5th, 7th)
  Tension: 2, // Tension (9th, 11th, 13th)
  ScaleTone: 4, // Scale tone (not chord but in scale)
  // Warning reasons (yellow)
  LowRegister: 8, // Low register (below C4), may sound muddy
  Tritone: 16, // Tritone interval (unstable except on V7)
  LargeLeap: 32, // Large leap (6+ semitones from prev note)
  // Dissonant reasons (red)
  Minor2nd: 64, // Minor 2nd (1 semitone) collision
  Major7th: 128, // Major 7th (11 semitones) collision
  NonScale: 256, // Non-scale tone (chromatic)
  PassingTone: 512, // Can be used as passing tone
  // Out of range reasons (red)
  OutOfRange: 1024, // Outside vocal range
  TooHigh: 2048, // Too high to sing
  TooLow: 4096, // Too low to sing
} as const;

export type NoteReasonFlags = number;

/**
 * Collision info for a note that collides with BGM
 */
export interface CollisionInfo {
  /** Track role of colliding track */
  trackRole: number;
  /** MIDI pitch of colliding note */
  collidingPitch: number;
  /** Collision interval in semitones (1, 6, or 11) */
  intervalSemitones: number;
}

/**
 * Piano roll safety info for a single tick.
 *
 * `safety`, `reason` and `recommended` are in the generator's internal C-major
 * pitch space; `currentKey` is the separate shift the output applies, so add it
 * to map an entry onto the pitch that sounds.
 */
export interface PianoRollInfo {
  /** Tick position */
  tick: number;
  /** Current chord degree (0=I, 1=ii, etc.) */
  chordDegree: number;
  /** Output key shift (0-11, considering modulation), not applied to the arrays below */
  currentKey: number;
  /** Safety level for each internal C-major MIDI pitch (index 0-127) */
  safety: NoteSafetyLevel[];
  /** Reason flags for each internal C-major MIDI pitch (index 0-127) */
  reason: NoteReasonFlags[];
  /** Collision details for each note */
  collision: CollisionInfo[];
  /** Recommended internal C-major pitches (priority order, max 8) */
  recommended: number[];
}

// ============================================================================
// Preset Types
// ============================================================================

/**
 * Preset information
 */
export interface PresetInfo {
  /** Preset name */
  name: string;
  /** Display string (for chords) */
  display?: string;
  /** Default BPM (for moods) */
  defaultBpm?: number;
}

/**
 * Style preset information
 */
export interface StylePresetInfo {
  /** Style preset ID */
  id: number;
  /** Internal name */
  name: string;
  /** Display name */
  displayName: string;
  /** Description */
  description: string;
  /** Default tempo */
  tempoDefault: number;
  /** Bit flags for allowed vocal attitudes */
  allowedAttitudes: number;
}

/**
 * Chord event from generation (includes secondary dominants)
 */
export interface ChordEvent {
  /** Start tick */
  tick: number;
  /** End tick */
  endTick: number;
  /** Scale degree (0-6) */
  degree: number;
  /** Whether this is a secondary dominant (V/x) */
  isSecondaryDominant: boolean;
}

/**
 * Event data from generation
 */
/**
 * Dissonance analysis result returned by MidiSketch.getDissonanceReport().
 *
 * Pitches are the ones the generator reasoned about, which is a key of C. The
 * summary states the offset to the key the song sounds in, applied as
 * NoteInput.pitch states (`modulation_amount` is the modulation in semitones).
 */
export interface DissonanceReport {
  summary: {
    total_issues: number;
    simultaneous_clashes: number;
    non_chord_tones: number;
    sustained_over_chord_change: number;
    non_diatonic_notes: number;
    high_severity: number;
    medium_severity: number;
    low_severity: number;
    /** Key the song sounds in, as a semitone offset from the reported pitches. */
    key: number;
    /** Name of that key, e.g. "E major". */
    key_name: string;
    modulation_tick: number;
    modulation_amount: number;
    pre_modulation_issues: number;
    post_modulation_issues: number;
  };
  issues: Array<{
    type: string;
    severity: 'low' | 'medium' | 'high';
    tick: number;
    bar: number;
    beat: number;
    [key: string]: unknown;
  }>;
}

export interface EventData {
  bpm: number;
  division: number;
  duration_ticks: number;
  duration_seconds: number;
  /** Resolved vocal style preset ID. */
  vocal_style: number;
  /** Generation inputs resolved by the core. */
  metadata: {
    blueprint: number;
    style: number;
    mood: number;
    seed: number;
    /** Key the song sounds in, in semitones above C. */
    key: number;
    /** Tick of the key change, 0 when the song does not modulate. */
    modulation_tick: number;
    /** Semitones the key change adds. */
    modulation_semitones: number;
    /** Resolved vocal range bounds, in the internal key. */
    vocal_low: number;
    vocal_high: number;
  };
  tracks: Array<{
    name: string;
    channel: number;
    program: number;
    notes: Array<{
      /** Sounding pitch, in the key and modulation the song is heard in. */
      pitch: number;
      velocity: number;
      start_ticks: number;
      duration_ticks: number;
      start_seconds: number;
      duration_seconds: number;
    }>;
    /** Text/chant events, emitted for the SE track. */
    textEvents?: Array<{
      tick: number;
      time_seconds: number;
      text: string;
    }>;
  }>;
  sections: Array<{
    name: string;
    type: string;
    startTick: number;
    endTick: number;
    start_bar: number;
    bars: number;
    start_seconds: number;
    end_seconds: number;
  }>;
  /** Chord timeline with secondary dominant info */
  chords?: ChordEvent[];
  /** Always empty: a song is written at one tempo, given by `bpm`. */
  tempo_map: Array<{
    tick: number;
    bpm: number;
    seconds: number;
  }>;
}
