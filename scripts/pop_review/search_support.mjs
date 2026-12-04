/**
 * Existing generator progression presets corresponding to the named patterns
 * recognized by the pop review. Unsupported patterns intentionally have no
 * entry so they cannot be approximated with a different chord quality.
 */
const CHORD_PRESET_BY_PROGRESSION = {
  royalRoad: 'Oudou',
  komuro: 'Minor2',
  axis: 'FourChordPop',
  axisMinor: 'Axis',
  canonHead: 'Extended4',
  fifties: 'Pop1',
};

function hasAnyOption(args, options) {
  return args.some((arg) =>
    options.some((option) => arg === option || arg.startsWith(`${option}=`)),
  );
}

/** Return one repeated, unambiguous target progression the generator can make. */
export function inferChordPreset(progressions, hasAccompaniment) {
  if (!hasAccompaniment) {
    return null;
  }
  const ranked = Object.entries(CHORD_PRESET_BY_PROGRESSION)
    .map(([name, chordName]) => [name, chordName, progressions?.[name]])
    .filter(([, , count]) => Number.isInteger(count) && count >= 2)
    .sort((a, b) => b[2] - a[2]);
  const [winner, runnerUp] = [ranked[0], ranked[1]];
  if (!winner || (runnerUp && winner[2] === runnerUp[2])) {
    return null;
  }
  return { name: winner[0], chord: winner[1], count: winner[2] };
}

/** Use the target progression for one seed in each pair, or the only seed. */
export function candidateChord(inferred, seedIndex) {
  return inferred && seedIndex % 2 === 0 ? inferred.chord : null;
}

/** Infer a RhythmLock intro length in four-bar increments from its first labeled vocal attack. */
export function inferIntroBars(melody) {
  if (!Array.isArray(melody) || melody.length === 0) {
    return null;
  }
  const firstVocalBeat = melody.reduce(
    (first, note) => (Number.isFinite(note?.startBeat) ? Math.min(first, note.startBeat) : first),
    Number.POSITIVE_INFINITY,
  );
  // A one-beat pickup still counts as an entrance at the 16-bar boundary.
  const minimumIntroBeats = 16 * 4 - 1;
  if (!Number.isFinite(firstVocalBeat) || firstVocalBeat < minimumIntroBeats) {
    return null;
  }
  const firstVocalBar = firstVocalBeat / 4;
  const bars = Math.max(16, Math.min(24, Math.round(firstVocalBar / 4) * 4));
  return { bars, firstVocalBar };
}

/** Only apply inferred intro lengths to implicit, unoverridden RhythmLock candidates. */
export function candidateIntroBars(blueprint, inferred, hasExplicitOverride) {
  if (blueprint !== 1 || hasExplicitOverride) {
    return null;
  }
  return inferred?.bars ?? null;
}

/** Infer a compact, separated second chorus from three chorus runs in a reference. */
export function inferShortRefrainReturn(runs) {
  if (!Array.isArray(runs) || runs.length !== 3) {
    return false;
  }

  const bars = runs.map((run) => ({
    start: run.startBeat / 4,
    end: run.endBeat / 4,
  }));
  if (
    bars.some(({ start, end }) => !Number.isFinite(start) || !Number.isFinite(end) || end <= start)
  ) {
    return false;
  }

  const lengths = bars.map(({ start, end }) => end - start);
  const gaps = [bars[1].start - bars[0].end, bars[2].start - bars[1].end];
  const middleIsCompact = lengths[1] >= 3.75 && lengths[1] <= 8.25;
  const laterReturnIsLonger = lengths[0] >= lengths[1] && lengths[2] > lengths[1];
  const runsAreSeparated = gaps.every((gap) => gap >= 2);
  return middleIsCompact && laterReturnIsLonger && runsAreSeparated;
}

/** Only infer a refrain return for implicit BP1 candidates without CLI overrides. */
export function candidateShortRefrainReturn(
  blueprint,
  inferred,
  hasExplicitFormOrBlueprint,
  hasExplicitShortRefrain,
) {
  if (blueprint !== 1 || !inferred || hasExplicitFormOrBlueprint || hasExplicitShortRefrain) {
    return null;
  }
  return true;
}

/** Whether the appended CLI arguments select structure or intro length directly. */
export function hasExplicitIntroOrForm(args) {
  return hasAnyOption(args, ['--form', '--intro-bars']);
}

/** Whether the caller selected a form, independently of an intro-length hint. */
export function hasExplicitForm(args) {
  return hasAnyOption(args, ['--form']);
}

/** Whether the user supplied a short-refrain setting in either CLI syntax. */
export function hasShortRefrainOverride(args) {
  return hasAnyOption(args, ['--short-refrain-return']);
}

/** A trailing blueprint override changes which candidate the CLI actually generates. */
export function hasBlueprintOverride(args) {
  return hasAnyOption(args, ['--blueprint']);
}

/** Chord selected by the last native --chord option, after normalizing the arguments. */
export function chordOverride(args) {
  const index = args.lastIndexOf('--chord');
  return index < 0 ? null : (args[index + 1] ?? '');
}

/** Expand inline option syntax to the arguments accepted by the native CLI. */
export function normalizeCliArgs(args) {
  const normalized = [];
  for (const arg of args) {
    const prefix = [
      '--chord=',
      '--form=',
      '--intro-bars=',
      '--short-refrain-return=',
      '--blueprint=',
    ].find((option) => arg.startsWith(option));
    if (prefix) {
      normalized.push(prefix.slice(0, -1), arg.slice(prefix.length));
    } else {
      normalized.push(arg);
    }
  }
  return normalized;
}
