/**
 * Pop-craft measurements: how the song is laid out in time, whether its chorus
 * lifts, whether it has a hook and how that hook is built, and which of the
 * well-worn pop progressions it leans on.
 *
 * Each metric is a plain number with no verdict attached; whether a value is
 * good is read against the reference baseline, not decided here.
 */

import { analyzeRhythm, melodicSimilarity } from '@libraz/libcantus';
import { BEATS_PER_BAR, majorTonicPc } from './analysis.mjs';
import { declaredDegree, secondsAt } from './song.mjs';

/**
 * Named four-chord pop progressions as roman numerals, written the way
 * `romanOf` spells a chord: the case carries minor against major quality, so a
 * progression matches only when root and quality both do.
 */
export const POP_PROGRESSIONS = {
  royalRoad: ['IV', 'V', 'iii', 'vi'],
  komuro: ['vi', 'IV', 'V', 'I'],
  axis: ['I', 'V', 'vi', 'IV'],
  axisMinor: ['vi', 'IV', 'I', 'V'],
  canonHead: ['I', 'V', 'vi', 'iii'],
  justTheTwo: ['IV', 'III', 'vi', 'I'], // the 丸サ shape: III is the major (7th) chord
  fifties: ['I', 'vi', 'IV', 'V'],
};

const mean = (xs) => (xs.length ? xs.reduce((a, b) => a + b, 0) / xs.length : null);
const within = (notes, start, end) =>
  notes.filter((n) => n.startBeat >= start && n.startBeat < end);
const inRuns = (beat, runs) => runs.some((r) => beat >= r.startBeat && beat < r.endBeat);

/** Where things happen, in seconds and bars. */
function layout(reading) {
  const { song, runs } = reading;
  const firstVocal = song.melody[0]?.startBeat ?? null;
  const chorusBeats = runs.reduce((s, r) => s + r.endBeat - r.startBeat, 0);
  return {
    bpm: song.bpm,
    durationSec: secondsAt(song, song.totalBeats),
    bars: song.totalBeats / BEATS_PER_BAR,
    introSec: firstVocal === null ? null : secondsAt(song, firstVocal),
    firstChorusSec: runs.length ? secondsAt(song, runs[0].startBeat) : null,
    // No run means the chorus was not found, which is unknown rather than absent.
    chorusCount: runs.length || null,
    chorusShare: runs.length && song.totalBeats ? chorusBeats / song.totalBeats : null,
    meanChorusBars: runs.length ? chorusBeats / runs.length / BEATS_PER_BAR : null,
  };
}

/** The chorus against the verse: register, density, loudness. */
function lift(reading) {
  const { song, runs } = reading;
  if (!runs.length || !song.melody.length) {
    return {};
  }
  const firstChorus = runs[0].startBeat;
  const sungChorus = song.melody.filter((n) => inRuns(n.startBeat, runs));
  let verse = song.melody.filter((n) => n.startBeat < firstChorus);
  if (!verse.length) {
    verse = song.melody.filter((n) => !inRuns(n.startBeat, runs));
  }
  const all = song.parts.flatMap((p) => p.notes);
  const beatsIn = (pred) => {
    let beats = 0;
    for (let b = 0; b < song.totalBeats; b += 1) {
      if (pred(b)) {
        beats += 1;
      }
    }
    return beats || 1;
  };
  const chorusBeats = beatsIn((b) => inRuns(b, runs));
  // The verse starts where the singing does; an instrumental intro is neither sung nor verse.
  const verseStart = song.melody[0].startBeat < firstChorus ? song.melody[0].startBeat : 0;
  const verseBeats = beatsIn(
    (b) => (b >= verseStart && b < firstChorus) || (!inRuns(b, runs) && firstChorus === 0),
  );
  const inVerse = (n) => n.startBeat >= verseStart && n.startBeat < firstChorus;
  const inChorus = (n) => inRuns(n.startBeat, runs);
  const verseNotes = all.filter(inVerse);
  const chorusNotes = all.filter(inChorus);
  const peak = Math.max(...song.melody.map((n) => n.pitch));
  const pitches = (ns) => ns.map((n) => n.pitch);
  const velocities = (ns) => ns.map((n) => n.velocity);
  const velocityLift = verseNotes.length
    ? mean(velocities(chorusNotes)) - mean(velocities(verseNotes))
    : null;
  // Each part's own chorus-minus-verse change, weighted by its share of the chorus notes.
  let withinPartLift = null;
  if (verseNotes.length && chorusNotes.length) {
    withinPartLift = 0;
    for (const part of song.parts) {
      const partVerse = part.notes.filter(inVerse);
      const partChorus = part.notes.filter(inChorus);
      if (partVerse.length && partChorus.length) {
        withinPartLift +=
          (partChorus.length / chorusNotes.length) *
          (mean(velocities(partChorus)) - mean(velocities(partVerse)));
      }
    }
  }
  return {
    chorusMeanPitchLift: verse.length ? mean(pitches(sungChorus)) - mean(pitches(verse)) : null,
    chorusPeakLift: verse.length
      ? Math.max(...pitches(sungChorus)) - Math.max(...pitches(verse))
      : null,
    songPeakInChorus: sungChorus.some((n) => n.pitch === peak) ? 1 : 0,
    chorusVocalDensityRatio:
      verse.length && sungChorus.length
        ? sungChorus.length / chorusBeats / (verse.length / verseBeats)
        : null,
    chorusArrangementDensityRatio: verseNotes.length
      ? chorusNotes.length / chorusBeats / (verseNotes.length / verseBeats)
      : null,
    chorusVelocityLift: velocityLift,
    chorusVelocityWithinPartLift: withinPartLift,
    // The rest of the pooled difference: which parts play in each span, and at what level.
    chorusVelocityMixLift: withinPartLift === null ? null : velocityLift - withinPartLift,
  };
}

/**
 * Rows reported beside the reference values but never flagged against them.
 * A row the references cannot speak to keeps its numbers and loses only its verdict.
 */
export const UNFLAGGED_METRICS = {
  chorusVelocityLift: {
    label: 'not comparable',
    why: 'it pools the within-part change, which the references do not write into velocity, with the mix term; read those two rows instead',
  },
  chorusVelocityWithinPartLift: {
    label: 'reference values, not a target',
    why: 'the references keep each part at its verse level through the chorus, so they carry no evidence for or against a part that changes level',
  },
  verseChorusHarmonyDiffers: {
    label: 'not comparable',
    why: 'it compares a declared first A against a whole pre-chorus stretch, so the two sides read different spans; read verseOpeningChorusHarmonyDiffers instead',
  },
};

/** The hook: how often it returns, where, and what it is made of. */
function hook(reading) {
  const { song, runs } = reading;
  const h = reading.hook;
  if (!h) {
    return { hookStatements: runs.length ? 0 : null };
  }
  const inChorus = h.statements.filter((s) => inRuns(s, runs)).length;
  const pitches = h.notes.map((n) => n.pitch);
  const intervals = pitches.slice(1).map((p, i) => Math.abs(p - pitches[i]));
  const offBeat = h.notes.filter((n) => Math.abs(n.startBeat % 1) > 1e-6).length;
  const chorusNotes = song.melody.filter((n) => inRuns(n.startBeat, runs));
  const chorusPeak = chorusNotes.length ? Math.max(...chorusNotes.map((n) => n.pitch)) : null;
  const opensChorus = runs.filter((r) =>
    h.statements.some((s) => s >= r.startBeat && s < r.startBeat + 2 * BEATS_PER_BAR),
  ).length;
  const verseNotes = song.melody.filter((n) => n.startBeat < (runs[0]?.startBeat ?? 0));
  return {
    hookStatements: h.statements.length,
    hookStatementsPerChorus: runs.length ? inChorus / runs.length : null,
    hookChorusExclusivity: h.statements.length ? inChorus / h.statements.length : null,
    hookOpensChorusRatio: runs.length ? opensChorus / runs.length : null,
    hookNoteCount: h.notes.length,
    hookRange: Math.max(...pitches) - Math.min(...pitches),
    hookMaxLeap: intervals.length ? Math.max(...intervals) : 0,
    hookRepeatedNoteRatio: intervals.length
      ? intervals.filter((i) => i === 0).length / intervals.length
      : null,
    hookOffBeatRatio: offBeat / h.notes.length,
    hookReachesChorusPeak: chorusPeak !== null && Math.max(...pitches) >= chorusPeak - 1 ? 1 : 0,
    hookVerseLikeness:
      verseNotes.length >= 3
        ? melodicSimilarity(h.notes, verseNotes.slice(0, h.notes.length))
        : null,
  };
}

/** Repetition across choruses: the same chorus, or a new tune each time? */
function chorusConsistency(reading) {
  const { song, runs } = reading;
  if (runs.length < 2) {
    return { chorusRestatementLikeness: null };
  }
  const span = Math.min(...runs.map((r) => r.endBeat - r.startBeat));
  const first = within(song.melody, runs[0].startBeat, runs[0].startBeat + span);
  const likeness = runs
    .slice(1)
    .map((r) => within(song.melody, r.startBeat, r.startBeat + span))
    .filter((notes) => notes.length >= 3 && first.length >= 3)
    .map((notes) => melodicSimilarity(first, notes));
  return { chorusRestatementLikeness: mean(likeness) };
}

const chordsWithin = (chords, span) =>
  chords.filter((c) => c.startBeat >= span.startBeat && c.startBeat < span.endBeat);

/** The first verse: the declared first A section, else the sung stretch before the first chorus. */
function verseSpan(song, firstChorus) {
  const declared = song.sections?.find((s) => s.type === 'A');
  if (declared) {
    return declared;
  }
  const vocalStart = song.melody[0]?.startBeat;
  return firstChorus && vocalStart !== undefined && vocalStart < firstChorus.startBeat
    ? { startBeat: vocalStart, endBeat: firstChorus.startBeat }
    : null;
}

/** Length of the verse opening compared with the first chorus. */
const VERSE_OPENING_BARS = 8;

/**
 * The verse opening: {@link VERSE_OPENING_BARS} bars from the bar line nearest
 * the first sung note, cut at the first chorus. A pickup in the second half of
 * a bar belongs to the phrase starting at the next downbeat. Located from the
 * melody and the chorus run alone, so a labelled and an unlabelled song read the same span.
 */
function verseOpening(song, firstChorus) {
  const vocalStart = song.melody[0]?.startBeat;
  if (!firstChorus || vocalStart === undefined || vocalStart >= firstChorus.startBeat) {
    return null;
  }
  const startBeat = Math.round(vocalStart / BEATS_PER_BAR) * BEATS_PER_BAR;
  const endBeat = Math.min(startBeat + VERSE_OPENING_BARS * BEATS_PER_BAR, firstChorus.startBeat);
  return { startBeat, endBeat };
}

/**
 * Chord degrees in order with immediate repeats collapsed. A generated song
 * reports its declared chords; a reference is read against one prevailing key,
 * because the per-segment key estimate drifts and would turn one loop into two.
 */
function degreeLoop(reading, chords) {
  const { song, harmony } = reading;
  const declared = song.declared?.chords.length ? song.declared : null;
  const tonicPc = majorTonicPc(harmony.analysis.prevailingKey);
  const degrees = [];
  for (const c of chords) {
    const degree = declared ? declaredDegree(declared, c) : (c.rootPc - tonicPc + 12) % 12;
    if (degrees[degrees.length - 1] !== degree) {
      degrees.push(degree);
    }
  }
  return degrees;
}

/** The shortest prefix that, repeated, reproduces the whole sequence. */
function loopUnit(degrees) {
  for (let period = 1; period < degrees.length; period += 1) {
    if (degrees.every((d, i) => d === degrees[i % period])) {
      return degrees.slice(0, period);
    }
  }
  return degrees;
}

/** Whether two degree sequences cycle through the same chords, however often each repeats. */
const sameLoop = (a, b) => {
  const [x, y] = [loopUnit(a), loopUnit(b)];
  return x.length === y.length && x.every((d, i) => d === y[i]);
};

/** Which named progressions occur, and how varied the harmony is. */
function harmonyIdioms(reading) {
  const { harmony, runs, song } = reading;
  const sequence = [];
  for (const c of harmony.chords) {
    if (sequence[sequence.length - 1]?.roman !== c.roman) {
      sequence.push(c);
    }
  }
  const found = {};
  for (const [name, pattern] of Object.entries(POP_PROGRESSIONS)) {
    let count = 0;
    for (let i = 0; i + 4 <= sequence.length; i += 1) {
      if (pattern.every((r, j) => sequence[i + j].roman === r)) {
        count += 1;
      }
    }
    if (count) {
      found[name] = count;
    }
  }
  const firstChorus = runs[0];
  const verse = verseSpan(song, firstChorus);
  const chordsOf = reading.song.declared?.chords.length
    ? reading.song.declared.chords
    : harmony.chords;
  const verseChords = verse ? chordsWithin(chordsOf, verse) : [];
  const chorusChords = firstChorus ? chordsWithin(chordsOf, firstChorus) : [];
  const opening = verseOpening(song, firstChorus);
  const openingChords = opening ? chordsWithin(chordsOf, opening) : [];
  const distinctRomans = new Set(harmony.chords.map((c) => c.roman)).size;
  const nonDiatonic = harmony.chords.filter((c) => ![0, 2, 4, 5, 7, 9, 11].includes(c.degree));
  const bars = song.totalBeats / BEATS_PER_BAR;
  return {
    progressions: found,
    chordChangesPerBar: bars ? sequence.length / bars : null,
    distinctChordCount: distinctRomans,
    nonDiatonicChordRatio: harmony.chords.length
      ? nonDiatonic.length / harmony.chords.length
      : null,
    verseChorusHarmonyDiffers:
      verseChords.length && chorusChords.length
        ? Number(!sameLoop(degreeLoop(reading, verseChords), degreeLoop(reading, chorusChords)))
        : null,
    verseOpeningChorusHarmonyDiffers:
      openingChords.length && chorusChords.length
        ? Number(!sameLoop(degreeLoop(reading, openingChords), degreeLoop(reading, chorusChords)))
        : null,
  };
}

/** The value below which a share `q` of the values fall. */
function percentile(values, q) {
  const sorted = [...values].sort((a, b) => a - b);
  return sorted[Math.min(sorted.length - 1, Math.floor(q * sorted.length))];
}

/**
 * The melody's rhythm and line, through libcantus's rhythm reading. The range
 * leaves out the outer 1% of notes so a stray marker or one outlying note does
 * not stand for the singer's compass.
 */
function melodyShape(reading) {
  const { song } = reading;
  if (song.melody.length < 2) {
    return {};
  }
  const rhythm = analyzeRhythm(song.melody, { totalBeats: song.totalBeats });
  const pitches = song.melody.map((n) => n.pitch);
  const steps = pitches.slice(1).map((p, i) => Math.abs(p - pitches[i]));
  return {
    vocalRange: percentile(pitches, 0.99) - percentile(pitches, 0.01),
    vocalOnsetsPerBar: rhythm.onsetDensity,
    vocalSyncopation: rhythm.syncopation,
    vocalStepRatio: steps.filter((s) => s > 0 && s <= 2).length / steps.length,
    vocalLeapRatio: steps.filter((s) => s >= 5).length / steps.length,
    vocalRepeatRatio: steps.filter((s) => s === 0).length / steps.length,
  };
}

/** Metrics the sung line decides on its own, with no accompaniment needed. */
export const MELODY_ONLY_METRICS = new Set([
  'vocalRange',
  'vocalOnsetsPerBar',
  'vocalSyncopation',
  'vocalStepRatio',
  'vocalLeapRatio',
  'vocalRepeatRatio',
  'vocalRapidShare',
  'vocalRapidRepeatRunsPerMin',
  'vocalLongestRapidRepeat',
]);

/** Onsets this close or closer are a rapid-fire syllable. */
const RAPID_SECONDS = 0.19;
/** A same-pitch rapid-fire run needs this many notes to count as the recitation figure. */
const RAPID_RUN_NOTES = 4;

/**
 * Vocal drive: how much of the line is rapid-fire, and how often it recites
 * one pitch in a rapid run — the figure fast vocaloid and idol lines open
 * phrases with. Read in seconds through the tempo map, since what makes a line
 * fast is the singer's syllable rate, not the notated value.
 */
function vocalDrive(reading) {
  const { song } = reading;
  const m = song.melody;
  if (m.length < 2) {
    return {};
  }
  const t = m.map((n) => secondsAt(song, n.startBeat));
  const gaps = t.slice(1).map((x, i) => x - t[i]);
  let runs = 0;
  let longest = 1;
  let length = 1;
  for (let i = 1; i <= m.length; i += 1) {
    const continues =
      i < m.length &&
      m[i].pitch === m[i - 1].pitch &&
      gaps[i - 1] > 0 &&
      gaps[i - 1] <= RAPID_SECONDS;
    if (continues) {
      length += 1;
      continue;
    }
    if (length >= RAPID_RUN_NOTES) {
      runs += 1;
    }
    longest = Math.max(longest, length);
    length = 1;
  }
  const minutes = (t[t.length - 1] - t[0]) / 60 || 1;
  return {
    vocalRapidShare: gaps.filter((g) => g > 0 && g <= RAPID_SECONDS).length / gaps.length,
    vocalRapidRepeatRunsPerMin: runs / minutes,
    vocalLongestRapidRepeat: longest,
  };
}

/** All pop-craft metrics for one read song. */
export function popOf(reading) {
  const agreement = reading.agreement;
  return {
    ...layout(reading),
    ...lift(reading),
    ...hook(reading),
    ...chorusConsistency(reading),
    ...harmonyIdioms(reading),
    ...melodyShape(reading),
    ...vocalDrive(reading),
    chorusRecognizedRecall: agreement?.recall ?? null,
  };
}
