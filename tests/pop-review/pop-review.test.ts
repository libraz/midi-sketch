/**
 * The pop review's readings on hand-written songs whose answers are known.
 *
 * Each case is a control: a song built so that the property under test is
 * unambiguous, which is what shows a reading on generated output is about the
 * music and not about the detector.
 */

import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { describe, expect, it } from 'vitest';
// @ts-expect-error -- plain ESM tooling module without type declarations
import { readSong } from '../../scripts/pop_review/analysis.mjs';
// @ts-expect-error -- plain ESM tooling module without type declarations
import { correctnessOf, vocalFollowsAccompaniment } from '../../scripts/pop_review/correctness.mjs';
// @ts-expect-error -- plain ESM tooling module without type declarations
import { popOf } from '../../scripts/pop_review/pop.mjs';
// @ts-expect-error -- plain ESM tooling module without type declarations
import { bandSide, bandsOf } from '../../scripts/pop_review/report.mjs';
// @ts-expect-error -- plain ESM tooling module without type declarations
import {
  candidateChord,
  candidateIntroBars,
  candidateShortRefrainReturn,
  chordOverride,
  hasBlueprintOverride,
  hasExplicitForm,
  hasExplicitIntroOrForm,
  hasShortRefrainOverride,
  inferChordPreset,
  inferIntroBars,
  inferShortRefrainReturn,
  normalizeCliArgs,
} from '../../scripts/pop_review/search_support.mjs';
// @ts-expect-error -- plain ESM tooling module without type declarations
import { readSmf } from '../../scripts/pop_review/smf.mjs';
// @ts-expect-error -- plain ESM tooling module without type declarations
import {
  durationEquivalentBpm,
  loadGenerated,
  loadReference,
  normalizeTempoMap,
  secondsAt,
} from '../../scripts/pop_review/song.mjs';

// @ts-expect-error -- plain ESM tooling module without type declarations
import { vocalPulseFit } from '../../scripts/pop_review/target.mjs';

interface Note {
  pitch: number;
  startBeat: number;
  durationBeat: number;
  velocity: number;
}

const note = (pitch: number, startBeat: number, durationBeat = 1, velocity = 80): Note => ({
  pitch,
  startBeat,
  durationBeat,
  velocity,
});

/** C major roots of I, V, vi, IV — one chord per bar. */
const AXIS = [0, 7, 9, 5];
const CHORD = [
  [60, 64, 67],
  [59, 62, 67],
  [57, 60, 64],
  [57, 60, 65],
];
/** Order the chord's tones are sung in, per bar: the verse arpeggiates, the chorus climbs. */
const VERSE_TUNE = [0, 1, 2, 1];
const CHORUS_TUNE = [2, 1, 2, 0];

/**
 * Verse (8 bars) then chorus (8 bars), twice, over the I-V-vi-IV loop, with a
 * root-position bass and the chorus sung an octave up, denser and louder.
 */
function buildSong() {
  const melody: Note[] = [];
  const bass: Note[] = [];
  const harmony: Note[] = [];
  const sections: { type: string; startBeat: number; endBeat: number }[] = [];
  const plan = [
    ['A', VERSE_TUNE, 70],
    ['Chorus', CHORUS_TUNE, 100],
    ['A', VERSE_TUNE, 70],
    ['Chorus', CHORUS_TUNE, 100],
  ] as const;
  plan.forEach(([type, tune, velocity], index) => {
    {
      const start = index * 32;
      sections.push({ type, startBeat: start, endBeat: start + 32 });
      for (let bar = 0; bar < 8; bar += 1) {
        const b = start + bar * 4;
        const chord = bar % 4;
        bass.push(note(36 + AXIS[chord], b, 4, velocity));
        for (const p of CHORD[chord]) {
          harmony.push(note(p - 12, b, 4, velocity));
        }
        const step = type === 'Chorus' ? 0.5 : 1;
        for (let i = 0; i < 4 / step; i += 1) {
          const octave = type === 'Chorus' ? 24 : 12;
          const pitch = CHORD[chord][tune[i % 4]] + octave;
          melody.push(note(pitch, b + i * step, step, velocity));
        }
      }
    }
  });
  const parts = [
    { name: 'Vocal', role: 'melody', notes: melody },
    { name: 'Bass', role: 'bass', notes: bass },
    { name: 'Chord', role: 'harmony', notes: harmony },
  ];
  return {
    source: 'generated',
    label: 'control',
    bpm: 120,
    tempos: [{ beat: 0, bpm: 120 }],
    totalBeats: 128,
    parts,
    melody,
    bass,
    harmony,
    drums: [],
    sections,
    blueprint: null,
    declared: {
      keyPc: 0,
      modulationBeat: null,
      modulationSemitones: 0,
      chords: Array.from({ length: 32 }, (_, bar) => ({
        startBeat: bar * 4,
        endBeat: bar * 4 + 4,
        rootPc: AXIS[bar % 4],
      })),
      vocalLow: 60,
      vocalHigh: 91,
    },
  };
}

describe('pop review on a hand-written control song', () => {
  const reading = readSong(buildSong());
  const correctness = correctnessOf(reading);
  const pop = popOf(reading);

  it('reads the declared choruses and finds the repeated hook in each', () => {
    expect(reading.runs).toEqual([
      { startBeat: 32, endBeat: 64 },
      { startBeat: 96, endBeat: 128 },
    ]);
    expect(pop.chorusCount).toBe(2);
    expect(pop.hookChorusExclusivity).toBe(1);
    expect(pop.hookOpensChorusRatio).toBe(1);
    expect(pop.chorusRestatementLikeness).toBeCloseTo(1, 5);
  });

  it('recovers the same choruses from self-similarity alone', () => {
    expect(reading.agreement.recall).toBe(1);
    expect(reading.agreement.precision).toBe(1);
  });

  it('measures the lift the chorus was written with', () => {
    expect(pop.chorusMeanPitchLift).toBeGreaterThan(10);
    expect(pop.chorusVocalDensityRatio).toBeCloseTo(2, 5);
    expect(pop.songPeakInChorus).toBe(1);
  });

  it('puts a lift every part plays louder into the within-part term', () => {
    expect(pop.chorusVelocityLift).toBeCloseTo(30, 9);
    expect(pop.chorusVelocityWithinPartLift).toBeCloseTo(30, 9);
    expect(pop.chorusVelocityMixLift).toBeCloseTo(0, 9);
  });

  it('names the I-V-vi-IV loop', () => {
    expect(pop.progressions.axis).toBeGreaterThan(0);
  });

  it('agrees with every declaration of a song written exactly as declared', () => {
    expect(correctness.declaredRootAgreement).toBe(1);
    expect(correctness.declaredKeyMatch).toBe(1);
    expect(correctness.bassRootOnDownbeatRatio).toBe(1);
    expect(correctness.vocalOutOfDeclaredRangeRatio).toBe(0);
    expect(correctness.chorusTonicClosureRatio).toBe(0);
  });

  it('reports no vertical clash between consonant parts', () => {
    expect(correctness.melodyClashesPer100Bars).toBe(0);
    expect(correctness.bassClashesPer100Bars).toBe(0);
  });
});

describe('inferred chorus', () => {
  /**
   * The chorus sits an octave higher but sings half as many notes, so register
   * and density cancel and only how loudly each section plays could separate them.
   */
  function songWithLoud(loud: 'A' | 'Chorus') {
    const song = buildSong();
    for (const n of song.melody) {
      const s = song.sections.find((x) => n.startBeat >= x.startBeat && n.startBeat < x.endBeat);
      if (s?.type === 'A') {
        n.pitch -= 12;
      }
    }
    song.melody.splice(0, song.melody.length, ...song.melody.filter((n) => n.startBeat % 1 === 0));
    for (const n of song.melody) {
      n.durationBeat = 1;
    }
    for (const s of song.sections.filter((x) => x.type === 'A')) {
      for (let beat = s.startBeat; beat < s.endBeat; beat += 1) {
        const tone = song.melody.find((n) => n.startBeat === beat);
        if (tone) {
          tone.durationBeat = 0.5;
          song.melody.push(note(tone.pitch, beat + 0.5, 0.5));
        }
      }
    }
    song.melody.sort((a, b) => a.startBeat - b.startBeat);
    song.parts[0].notes = song.melody;
    for (const part of song.parts) {
      for (const n of part.notes) {
        const s = song.sections.find((x) => n.startBeat >= x.startBeat && n.startBeat < x.endBeat);
        n.velocity = s?.type === loud ? 110 : 50;
      }
    }
    return song;
  }

  it('does not follow velocity', () => {
    const chorusLoud = readSong(songWithLoud('Chorus'));
    const verseLoud = readSong(songWithLoud('A'));
    expect(chorusLoud.families.count).toBeGreaterThan(1);
    expect(chorusLoud.inferredRuns.length).toBeGreaterThan(0);
    expect(verseLoud.inferredRuns).toEqual(chorusLoud.inferredRuns);
  });
});

describe('chorus velocity split', () => {
  /** Every part at one level throughout, plus a quieter part that plays only the choruses. */
  function songWithChorusOnlyPad() {
    const song = buildSong();
    for (const part of song.parts) {
      for (const n of part.notes) {
        n.velocity = 80;
      }
    }
    const pad = song.sections
      .filter((s) => s.type === 'Chorus')
      .flatMap((s) =>
        Array.from({ length: 8 }, (_, bar) => note(48, s.startBeat + bar * 4, 4, 40)),
      );
    song.parts.push({ name: 'Pad', role: 'other', notes: pad });
    return song;
  }

  it('puts a part entering at its own level into the mix term alone', () => {
    const pop = popOf(readSong(songWithChorusOnlyPad()));
    expect(pop.chorusVelocityLift).toBeLessThan(0);
    expect(pop.chorusVelocityWithinPartLift).toBeCloseTo(0, 9);
    expect(pop.chorusVelocityMixLift).toBeCloseTo(pop.chorusVelocityLift, 9);
  });

  it('adds up to the pooled lift when both terms are present', () => {
    const song = songWithChorusOnlyPad();
    for (const n of song.melody) {
      n.velocity = song.sections.some(
        (s) => s.type === 'Chorus' && n.startBeat >= s.startBeat && n.startBeat < s.endBeat,
      )
        ? 100
        : 70;
    }
    const pop = popOf(readSong(song));
    expect(pop.chorusVelocityWithinPartLift).toBeGreaterThan(0);
    expect(pop.chorusVelocityMixLift).toBeLessThan(0);
    expect(pop.chorusVelocityWithinPartLift + pop.chorusVelocityMixLift).toBeCloseTo(
      pop.chorusVelocityLift,
      9,
    );
  });

  it('judges the mix term against its band and never the other two', () => {
    const band = { n: 5, min: -10, median: 0, max: 4 };
    expect(bandSide('chorusVelocityMixLift', 20, band)).toBe('high');
    expect(bandSide('chorusVelocityMixLift', 0, band)).toBeNull();
    expect(bandSide('chorusVelocityLift', 20, band)).toBeNull();
    expect(bandSide('chorusVelocityWithinPartLift', 20, band)).toBeNull();
  });
});

/** A chord as a root pitch class, minor or major third, and an optional minor seventh. */
interface LoopChord {
  root: number;
  minor?: boolean;
  seventh?: boolean;
}

/**
 * A verse then a chorus, each cycling `loop` over its own length in bars, with
 * a root-position bass and the chord held in the harmony part.
 */
function buildLoopSong(
  verse: LoopChord[],
  verseBars: number,
  chorus: LoopChord[],
  chorusBars: number,
) {
  const melody: Note[] = [];
  const bass: Note[] = [];
  const harmony: Note[] = [];
  const sections: { type: string; startBeat: number; endBeat: number }[] = [];
  let beat = 0;
  for (const [type, loop, bars] of [
    ['A', verse, verseBars],
    ['Chorus', chorus, chorusBars],
  ] as const) {
    sections.push({ type, startBeat: beat, endBeat: beat + bars * 4 });
    for (let bar = 0; bar < bars; bar += 1) {
      const chord = loop[bar % loop.length];
      const tones = [0, chord.minor ? 3 : 4, 7, ...(chord.seventh ? [10] : [])];
      bass.push(note(36 + chord.root, beat, 4));
      for (const t of tones) {
        harmony.push(note(60 + chord.root + t, beat, 4));
      }
      melody.push(
        note(72 + chord.root + tones[1], beat, 2),
        note(72 + chord.root + 7, beat + 2, 2),
      );
      beat += 4;
    }
  }
  const parts = [
    { name: 'Vocal', role: 'melody', notes: melody },
    { name: 'Bass', role: 'bass', notes: bass },
    { name: 'Chord', role: 'harmony', notes: harmony },
  ];
  return {
    source: 'generated',
    label: 'loop',
    bpm: 120,
    tempos: [{ beat: 0, bpm: 120 }],
    totalBeats: beat,
    parts,
    melody,
    bass,
    harmony,
    drums: [],
    sections,
    blueprint: null,
    declared: null,
  };
}

const popOfLoops = (...args: Parameters<typeof buildLoopSong>) =>
  popOf(readSong(buildLoopSong(...args)));

describe('named progressions match on root and quality', () => {
  const IV = { root: 5 };
  const III7 = { root: 4, seventh: true };
  const iii = { root: 4, minor: true };
  const vi = { root: 9, minor: true };
  const I = { root: 0 };

  it('reports the 丸サ shape for IV-III7-vi-I', () => {
    expect(
      popOfLoops([IV, III7, vi, I], 8, [IV, III7, vi, I], 8).progressions.justTheTwo,
    ).toBeGreaterThan(0);
  });

  it('does not report it for IV-iii-vi-I', () => {
    expect(
      popOfLoops([IV, iii, vi, I], 8, [IV, iii, vi, I], 8).progressions.justTheTwo,
    ).toBeUndefined();
  });
});

describe('verse and chorus harmony comparison', () => {
  const axis = [{ root: 0 }, { root: 7 }, { root: 9, minor: true }, { root: 5 }];
  const royalRoad = [{ root: 5 }, { root: 7 }, { root: 4, minor: true }, { root: 9, minor: true }];

  it('is 0 when both sides loop the same chords over different lengths', () => {
    expect(popOfLoops(axis, 4, axis, 8).verseChorusHarmonyDiffers).toBe(0);
  });

  it('is 1 when the loops differ', () => {
    expect(popOfLoops(axis, 8, royalRoad, 8).verseChorusHarmonyDiffers).toBe(1);
    expect(popOfLoops(axis, 8, royalRoad, 8).verseOpeningChorusHarmonyDiffers).toBe(1);
  });

  /** Eight bars on the chorus loop, then eight on another before the chorus. */
  const openingThenPreChorus = () =>
    buildLoopSong([...axis, ...axis, ...royalRoad, ...royalRoad], 16, axis, 8);

  it('compares only the first eight sung bars with the chorus', () => {
    const pop = popOf(readSong(openingThenPreChorus()));
    expect(pop.verseChorusHarmonyDiffers).toBe(1);
    expect(pop.verseOpeningChorusHarmonyDiffers).toBe(0);
    const band = { n: 5, min: 1, median: 1, max: 1 };
    expect(bandSide('verseOpeningChorusHarmonyDiffers', 0, band)).toBe('low');
    expect(bandSide('verseChorusHarmonyDiffers', 0, band)).toBeNull();
  });

  it('reads the same opening whether or not the verse is labelled', () => {
    const song = openingThenPreChorus();
    song.sections[0].type = 'B';
    expect(popOf(readSong(song)).verseOpeningChorusHarmonyDiffers).toBe(0);
  });

  it('leaves a pickup bar’s chord out of the opening', () => {
    // A bar of IV, then the chorus loop; the only sung note in the first bar is a late pickup.
    const song = buildLoopSong([{ root: 5 }, ...axis, ...axis], 9, axis, 8);
    song.melody.splice(0, 2, note(77, 3.5, 0.5));
    expect(popOf(readSong(song)).verseOpeningChorusHarmonyDiffers).toBe(0);
  });

  it('has nothing to compare when the singing starts in the chorus', () => {
    expect(popOfLoops(axis, 0, axis, 8).verseOpeningChorusHarmonyDiffers).toBeNull();
  });
});

describe('a song whose chorus was not found', () => {
  const reading = { ...readSong(buildSong()), runs: [], hook: null };
  const pop = popOf(reading);

  it('reports the chorus rows as unknown, not as zero', () => {
    expect(pop.chorusCount).toBeNull();
    expect(pop.chorusShare).toBeNull();
    expect(pop.hookStatements).toBeNull();
    expect(pop.firstChorusSec).toBeNull();
  });

  it('keeps them out of the band', () => {
    const band = bandsOf([pop, popOf(readSong(buildSong()))]);
    expect(band.chorusShare.n).toBe(1);
    expect(band.chorusCount.min).toBe(2);
  });
});

describe('a bass moved off the root', () => {
  it('is read as such by the downbeat check', () => {
    const song = buildSong();
    for (const n of song.bass) {
      n.pitch += 7;
    }
    const reading = readSong(song);
    expect(correctnessOf(reading).bassRootOnDownbeatRatio).toBeLessThan(0.5);
  });
});

describe('declared root agreement', () => {
  /** I-vi-IV-V at two beats a chord: each change shares two tones with the chord before it. */
  const HALF_BAR_ROOTS = [0, 9, 5, 7];
  const HALF_BAR_CHORDS = [
    [48, 52, 55],
    [45, 48, 52],
    [45, 48, 53],
    [47, 50, 55],
  ];

  /** The loop with every change after the first pushed `push` beats early. */
  function halfBarSong(push = 0) {
    const song = buildSong();
    song.bass = [];
    song.harmony = [];
    song.declared.chords = [];
    for (let i = 0; i < 64; i += 1) {
      const start = i === 0 ? 0 : i * 2 - push;
      const end = Math.min(i * 2 + 2 - push, 128);
      song.bass.push(note(36 + HALF_BAR_ROOTS[i % 4], start, end - start));
      for (const p of HALF_BAR_CHORDS[i % 4]) {
        song.harmony.push(note(p, start, end - start));
      }
      song.declared.chords.push({ startBeat: start, endBeat: end, rootPc: HALF_BAR_ROOTS[i % 4] });
    }
    song.parts = [
      { name: 'Vocal', role: 'melody', notes: song.melody },
      { name: 'Bass', role: 'bass', notes: song.bass },
      { name: 'Chord', role: 'harmony', notes: song.harmony },
    ];
    return song;
  }

  it('credits a change the bass and chord both make half a beat early', () => {
    // The song's own segmentation cannot cut on a half beat and reads vi-IV as one IVmaj7 here.
    expect(correctnessOf(readSong(halfBarSong(0.5))).declaredRootAgreement).toBe(1);
  });

  it('ignores declared chords that nothing voices', () => {
    const song = halfBarSong();
    const cut = 96;
    song.bass = song.bass.filter((n: Note) => n.startBeat < cut);
    song.harmony = song.harmony.filter((n: Note) => n.startBeat < cut);
    song.parts[1].notes = song.bass;
    song.parts[2].notes = song.harmony;
    expect(correctnessOf(readSong(song)).declaredRootAgreement).toBe(1);
  });

  it('drops when the sounding chords are not the declared ones', () => {
    const song = halfBarSong();
    for (const c of song.declared.chords) {
      c.rootPc = 0;
    }
    expect(correctnessOf(readSong(song)).declaredRootAgreement).toBeCloseTo(0.25, 5);
  });
});

describe('vocal alignment with the accompaniment', () => {
  it('holds for a vocal sung on the chords under it', () => {
    expect(vocalFollowsAccompaniment(buildSong())).toBe(true);
  });

  it('fails for the same vocal moved off its accompaniment', () => {
    const song = buildSong();
    song.melody = song.melody.map((n: Note) => ({ ...n, startBeat: n.startBeat + 9 }));
    expect(vocalFollowsAccompaniment(song)).toBe(false);
  });

  it('has nothing to judge without a vocal', () => {
    const song = buildSong();
    song.melody = [];
    expect(vocalFollowsAccompaniment(song)).toBeNull();
  });
});

describe('a chorus that is not restated', () => {
  it('lowers the restatement likeness', () => {
    const song = buildSong();
    let i = 0;
    song.melody = song.melody.map((n) =>
      n.startBeat >= 96 ? { ...n, pitch: 72 + ((i++ * 5) % 12) } : n,
    );
    expect(popOf(readSong(song)).chorusRestatementLikeness).toBeLessThan(0.8);
  });
});

describe('loaders', () => {
  it('reads an SMF file into note spans by track and channel', () => {
    const dir = mkdtempSync(join(tmpdir(), 'pop-review-smf-'));
    try {
      const track = [
        0x00,
        0xff,
        0x51,
        0x03,
        0x07,
        0xa1,
        0x20, // 120 BPM
        0x00,
        0x90,
        60,
        100, // C4 on, channel 0
        0xbc,
        0x00,
        0x80,
        60,
        0, // off after 7680 ticks (4 bars)
        0x00,
        0x99,
        36,
        90, // kick on, channel 9
        0x60,
        36,
        0, // running status note-on velocity 0 = off after 96
        0x00,
        0xff,
        0x2f,
        0x00,
      ];
      const header = [0x4d, 0x54, 0x68, 0x64, 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xe0];
      const chunk = [0x4d, 0x54, 0x72, 0x6b, 0, 0, 0, track.length, ...track];
      const path = join(dir, 'x.mid');
      writeFileSync(path, Buffer.from([...header, ...chunk]));
      writeFileSync(
        join(dir, 'track_roles.json'),
        JSON.stringify({
          'x.mid': {
            trk0ch0: { role: 'vocal' },
            _sections: [
              { type: 'A', bar: 0 },
              { type: 'Chorus', bar: 1 },
            ],
          },
        }),
      );
      const song = loadReference(path);
      expect(song.melody.map((n: Note) => n.pitch)).toEqual([60]);
      expect(song.drums).toHaveLength(1);
      expect(song.sections).toEqual([
        { type: 'A', startBeat: 0, endBeat: 4 },
        { type: 'Chorus', startBeat: 4, endBeat: song.totalBeats },
      ]);
      const smf = readSmf(path);
      expect(smf.ppq).toBe(480);
      expect(smf.tempos).toEqual([{ tick: 0, usPerBeat: 500000 }]);
      const byChannel = Object.fromEntries(
        smf.parts.map((p: { channel: number; notes: unknown[] }) => [p.channel, p.notes]),
      );
      expect(byChannel[0]).toEqual([{ pitch: 60, start: 0, end: 7680, velocity: 100 }]);
      expect(byChannel[9]).toEqual([{ pitch: 36, start: 7680, end: 7776, velocity: 90 }]);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('maps borrowed chord degrees and a modulation onto sounding roots', () => {
    const dir = mkdtempSync(join(tmpdir(), 'pop-review-json-'));
    try {
      const path = join(dir, 'output.json');
      writeFileSync(
        path,
        JSON.stringify({
          bpm: 120,
          division: 480,
          duration_ticks: 3 * 1920,
          metadata: {
            blueprint: 0,
            seed: 1,
            key: 2,
            modulation_tick: 2 * 1920,
            modulation_semitones: 1,
          },
          tracks: [
            {
              name: 'Vocal',
              notes: [{ pitch: 62, start_ticks: 0, duration_ticks: 480, velocity: 90 }],
            },
          ],
          sections: [{ type: 'A', start_ticks: 0, end_ticks: 3 * 1920 }],
          chords: [
            { tick: 0, endTick: 1920, degree: 10 },
            { tick: 1920, endTick: 3840, degree: 4 },
            { tick: 3840, endTick: 5760, degree: 0 },
          ],
        }),
      );
      const song = loadGenerated(path);
      // bVII of D is C; V of D is A; I after the +1 modulation is Eb.
      expect(song.declared.chords.map((c: { rootPc: number }) => c.rootPc)).toEqual([0, 9, 3]);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('reads a modulation amount without a point after the start as no modulation', () => {
    const dir = mkdtempSync(join(tmpdir(), 'pop-review-json-'));
    try {
      const path = join(dir, 'output.json');
      const write = (modulation: Record<string, number>) => {
        writeFileSync(
          path,
          JSON.stringify({
            bpm: 120,
            division: 480,
            duration_ticks: 2 * 1920,
            metadata: {
              blueprint: 0,
              seed: 1,
              key: 2,
              vocal_low: 60,
              vocal_high: 79,
              ...modulation,
            },
            tracks: [],
            sections: [{ type: 'Chorus', start_ticks: 0, end_ticks: 2 * 1920 }],
            chords: [
              { tick: 0, endTick: 1920, degree: 0 },
              { tick: 1920, endTick: 3840, degree: 4 },
            ],
          }),
        );
        return loadGenerated(path).declared;
      };
      for (const modulation of [
        { modulation_tick: 0, modulation_semitones: 2 },
        { modulation_semitones: 2 },
      ]) {
        const declared = write(modulation);
        expect(declared.modulationBeat).toBeNull();
        expect(declared.modulationSemitones).toBe(0);
        // I and V of D, unshifted; the range is the singer's, in sounding pitch.
        expect(declared.chords.map((c: { rootPc: number }) => c.rootPc)).toEqual([2, 9]);
        expect([declared.vocalLow, declared.vocalHigh]).toEqual([60, 79]);
      }
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
});

describe('reference tempo maps', () => {
  it('uses the default before the first change and the last event at a shared tick', () => {
    const song = {
      bpm: 120,
      totalBeats: 4,
      tempos: normalizeTempoMap([
        { beat: 1, bpm: 60 },
        { beat: 1, bpm: 90 },
        { beat: 3, bpm: 120 },
        { beat: 4, bpm: 40 },
      ]),
    };
    expect(song.tempos).toEqual([
      { beat: 0, bpm: 120 },
      { beat: 1, bpm: 90 },
      { beat: 3, bpm: 120 },
      { beat: 4, bpm: 40 },
    ]);
    expect(secondsAt(song, 1)).toBeCloseTo(0.5, 10);
    expect(secondsAt(song, 4)).toBeCloseTo(2 + 1 / 3, 10);
    expect(durationEquivalentBpm(song)).toBeCloseTo(102.857142, 5);
    expect(durationEquivalentBpm({ bpm: 120, totalBeats: 0, tempos: [] })).toBe(120);
  });

  it('uses an empty reference’s opening tempo, or the MIDI default when absent', () => {
    const dir = mkdtempSync(join(tmpdir(), 'pop-review-empty-midi-'));
    try {
      const writeEmptyMidi = (filename: string, tempo: number | null) => {
        const track = [
          ...(tempo === null
            ? []
            : [0x00, 0xff, 0x51, 0x03, (tempo >> 16) & 0xff, (tempo >> 8) & 0xff, tempo & 0xff]),
          0x00,
          0xff,
          0x2f,
          0x00,
        ];
        const header = [0x4d, 0x54, 0x68, 0x64, 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xe0];
        const chunk = [0x4d, 0x54, 0x72, 0x6b, 0, 0, 0, track.length, ...track];
        const path = join(dir, filename);
        writeFileSync(path, Buffer.from([...header, ...chunk]));
        return path;
      };
      writeFileSync(
        join(dir, 'track_roles.json'),
        JSON.stringify({ 'slow.mid': {}, 'default.mid': {} }),
      );
      const slow = loadReference(writeEmptyMidi('slow.mid', 1_000_000));
      const defaultTempo = loadReference(writeEmptyMidi('default.mid', null));
      expect(slow.totalBeats).toBe(0);
      expect(slow.bpm).toBe(60);
      expect(defaultTempo.bpm).toBe(120);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
});

describe('reference-targeted chord presets', () => {
  it('uses the most repeated supported progression for a single seed', () => {
    const inferred = inferChordPreset({ axis: 24, axisMinor: 25, justTheTwo: 50 }, true);
    expect(inferred).toEqual({ name: 'axisMinor', chord: 'Axis', count: 25 });
    expect(candidateChord(inferred, 0)).toBe('Axis');
  });

  it('requires repeated and unambiguous evidence from a supported progression', () => {
    expect(inferChordPreset({ axis: 1 }, true)).toBeNull();
    expect(inferChordPreset({ justTheTwo: 20 }, true)).toBeNull();
    expect(inferChordPreset({ axis: 5, axisMinor: 5 }, true)).toBeNull();
    expect(inferChordPreset({ axis: 5 }, false)).toBeNull();
  });

  it('keeps default-chord candidates across multiple seeds and detects explicit overrides', () => {
    const inferred = inferChordPreset({ komuro: 4 }, true);
    expect(candidateChord(inferred, 0)).toBe('Minor2');
    expect(candidateChord(inferred, 1)).toBeNull();
    expect(chordOverride(['--chord', '0'])).toBe('0');
    expect(chordOverride(normalizeCliArgs(['--chord=0']))).toBe('0');
    expect(chordOverride(normalizeCliArgs(['--chord', '2', '--chord=0']))).toBe('0');
    expect(normalizeCliArgs(['--blueprint', '1', '--chord=0'])).toEqual([
      '--blueprint',
      '1',
      '--chord',
      '0',
    ]);
    expect(chordOverride(['--enable-9th'])).toBeNull();
  });
});

describe('reference-targeted RhythmLock intro', () => {
  it('rounds a late labeled vocal entrance to four bars, within 16–24 bars', () => {
    expect(inferIntroBars([note(72, 68)])).toEqual({ bars: 16, firstVocalBar: 17 });
    expect(inferIntroBars([note(72, 72)])).toEqual({ bars: 20, firstVocalBar: 18 });
    expect(inferIntroBars([note(72, 92), note(74, 72)])).toEqual({ bars: 20, firstVocalBar: 18 });
    expect(inferIntroBars([note(72, 92)])).toEqual({ bars: 24, firstVocalBar: 23 });
    expect(inferIntroBars([note(72, 112)])).toEqual({ bars: 24, firstVocalBar: 28 });
  });

  it('ignores missing or early vocal lines and limits the inferred value to BP1', () => {
    const inferred = inferIntroBars([note(72, 64)]);
    expect(inferIntroBars(undefined as unknown as Note[])).toBeNull();
    expect(inferIntroBars([])).toBeNull();
    expect(inferIntroBars([note(72, 63)])).toEqual({ bars: 16, firstVocalBar: 15.75 });
    expect(inferIntroBars([note(72, 62.99)])).toBeNull();
    expect(candidateIntroBars(1, inferred, false)).toBe(16);
    expect(candidateIntroBars(0, inferred, false)).toBeNull();
    expect(candidateIntroBars(2, inferred, false)).toBeNull();
    expect(candidateIntroBars(1, inferred, true)).toBeNull();
  });

  it('recognizes separated and inline structure overrides', () => {
    expect(hasExplicitIntroOrForm([])).toBe(false);
    expect(hasExplicitIntroOrForm(['--form', 'IABAC'])).toBe(true);
    expect(hasExplicitIntroOrForm(['--intro-bars', '8'])).toBe(true);
    expect(hasExplicitIntroOrForm(['--form=IABAC'])).toBe(true);
    expect(hasExplicitIntroOrForm(['--intro-bars=8'])).toBe(true);
    expect(hasExplicitForm(['--intro-bars', '8'])).toBe(false);
    expect(hasExplicitForm(['--form', 'IABAC'])).toBe(true);
    expect(hasExplicitForm(['--form=IABAC'])).toBe(true);
    expect(normalizeCliArgs(['--form=IABAC', '--intro-bars=8'])).toEqual([
      '--form',
      'IABAC',
      '--intro-bars',
      '8',
    ]);
  });
});

describe('reference-targeted RhythmLock refrain return', () => {
  const daybreakRuns = [
    { startBeat: 160, endBeat: 192 },
    { startBeat: 304, endBeat: 320 },
    { startBeat: 352, endBeat: 432 },
  ];

  it('recognizes a separated 4-bar refrain before a longer final return', () => {
    expect(inferShortRefrainReturn(daybreakRuns)).toBe(true);
  });

  it('accepts an 8-bar middle chorus matching the first when the final return is longer', () => {
    expect(
      inferShortRefrainReturn([
        { startBeat: 160, endBeat: 192 },
        { startBeat: 304, endBeat: 336 },
        { startBeat: 368, endBeat: 432 },
      ]),
    ).toBe(true);
  });

  it('requires three separated runs with a compact middle chorus and a longer final return', () => {
    expect(inferShortRefrainReturn(daybreakRuns.slice(0, 2))).toBe(false);
    expect(inferShortRefrainReturn([{ startBeat: 160 }, ...daybreakRuns.slice(1)])).toBe(false);
    expect(
      inferShortRefrainReturn([
        { startBeat: 160, endBeat: 192 },
        { startBeat: 193, endBeat: 225 },
        { startBeat: 240, endBeat: 320 },
      ]),
    ).toBe(false);
    expect(
      inferShortRefrainReturn([
        { startBeat: 160, endBeat: 192 },
        { startBeat: 304, endBeat: 344 },
        { startBeat: 376, endBeat: 400 },
      ]),
    ).toBe(false);
  });

  it('limits inference to implicit BP1 candidates and respects CLI overrides', () => {
    expect(candidateShortRefrainReturn(1, true, false, false)).toBe(true);
    expect(
      candidateShortRefrainReturn(1, true, hasExplicitForm(['--intro-bars', '24']), false),
    ).toBe(true);
    expect(candidateShortRefrainReturn(0, true, false, false)).toBeNull();
    expect(candidateShortRefrainReturn(2, true, false, false)).toBeNull();
    expect(candidateShortRefrainReturn(1, true, true, false)).toBeNull();
    expect(candidateShortRefrainReturn(1, true, false, true)).toBeNull();
    expect(hasBlueprintOverride(['--blueprint', '2'])).toBe(true);
    expect(hasBlueprintOverride(['--blueprint=2'])).toBe(true);
    expect(hasBlueprintOverride([])).toBe(false);
    expect(hasShortRefrainOverride(['--short-refrain-return', '0'])).toBe(true);
    expect(hasShortRefrainOverride(['--short-refrain-return=1'])).toBe(true);
    expect(hasShortRefrainOverride([])).toBe(false);
    expect(normalizeCliArgs(['--blueprint=2', '--short-refrain-return=1'])).toEqual([
      '--blueprint',
      '2',
      '--short-refrain-return',
      '1',
    ]);
  });
});

describe('declared vocal range', () => {
  it('bounds the sounding pitch on both sides of a modulation', () => {
    const song = buildSong();
    // The last chorus is declared as modulated +2; its top note 91 sounds above
    // the singer's 89 there exactly as it does in the first chorus.
    song.declared = {
      ...song.declared,
      modulationBeat: 96,
      modulationSemitones: 2,
      vocalLow: 60,
      vocalHigh: 89,
    };
    const above = song.melody.filter((n) => n.pitch > 89);
    expect(above.some((n) => n.startBeat >= 96)).toBe(true);
    expect(above.some((n) => n.startBeat < 96)).toBe(true);
    expect(correctnessOf(readSong(song)).vocalOutOfDeclaredRangeRatio).toBeCloseTo(
      above.length / song.melody.length,
      10,
    );
  });
});

describe('vocal drive', () => {
  it('counts a same-pitch rapid run and nothing in a plain line', () => {
    const song = buildSong();
    expect(popOf(readSong(song)).vocalRapidRepeatRunsPerMin).toBe(0);
    // Six sixteenths on one pitch at 120 BPM: 125 ms apart.
    const run = Array.from({ length: 6 }, (_, i) => note(76, 4 + i * 0.25, 0.25));
    song.melody = [...song.melody.filter((n) => n.startBeat < 4 || n.startBeat >= 6), ...run].sort(
      (a, b) => a.startBeat - b.startBeat,
    );
    const pop = popOf(readSong(song));
    expect(pop.vocalRapidRepeatRunsPerMin).toBeGreaterThan(0);
    expect(pop.vocalLongestRapidRepeat).toBe(6);
  });

  it('reads seconds through a tempo change', () => {
    const song = buildSong();
    song.tempos = [
      { beat: 0, bpm: 120 },
      { beat: 64, bpm: 60 },
    ];
    expect(popOf(readSong(song)).durationSec).toBeCloseTo(32 + 64, 6);
  });
});

describe('reference bands', () => {
  it('takes n, min, median and max over finite values only', () => {
    const bands = bandsOf([{ x: 1 }, { x: 3 }, { x: null }, { x: 2, y: 5 }]);
    expect(bands.x).toEqual({ n: 3, min: 1, median: 2, max: 3 });
    expect(bands.y).toEqual({ n: 1, min: 5, median: 5, max: 5 });
  });
});

/** The loop song with its chords declared as `chords` (root pitch class per bar) in C. */
function withDeclaredChords(song: ReturnType<typeof buildLoopSong>, roots: number[]) {
  return {
    ...song,
    declared: {
      keyPc: 0,
      modulationBeat: null,
      modulationSemitones: 0,
      chords: roots.map((rootPc, bar) => ({ startBeat: bar * 4, endBeat: bar * 4 + 4, rootPc })),
      vocalLow: 0,
      vocalHigh: 127,
    },
  };
}

describe('chorus closure', () => {
  const I = { root: 0 };
  const IV = { root: 5 };
  const closureOf = (song: ReturnType<typeof buildLoopSong>) =>
    correctnessOf(readSong(song)).chorusTonicClosureRatio;

  it('counts a chorus that ends on the tonic', () => {
    expect(closureOf(buildLoopSong([I, IV], 8, [IV, I], 8))).toBe(1);
  });

  it('does not count a chorus that ends on another chord', () => {
    expect(closureOf(buildLoopSong([I, IV], 8, [I, IV], 8))).toBe(0);
  });

  it('judges a generated song by its declared last chord, not the reading', () => {
    const song = buildLoopSong([I, IV], 8, [IV, I], 8);
    const declaredRoots = Array.from({ length: 16 }, (_, bar) => (bar === 15 ? 9 : 0));
    expect(closureOf(withDeclaredChords(song, declaredRoots))).toBe(0);
  });
});

describe('verse and chorus comparison on a generated song', () => {
  const axis = [{ root: 0 }, { root: 7 }, { root: 9, minor: true }, { root: 5 }];
  const royalRoad = [{ root: 5 }, { root: 7 }, { root: 4, minor: true }, { root: 9, minor: true }];
  const AXIS_ROOTS = [0, 7, 9, 5];

  it('reads the declared loops rather than the key-dependent reading', () => {
    const song = buildLoopSong(axis, 8, royalRoad, 8);
    const roots = Array.from({ length: 16 }, (_, bar) => AXIS_ROOTS[bar % 4]);
    const pop = popOf(readSong(withDeclaredChords(song, roots)));
    expect(pop.verseChorusHarmonyDiffers).toBe(0);
  });

  it('still reports declared loops that differ', () => {
    const song = buildLoopSong(axis, 8, axis, 8);
    const roots = Array.from(
      { length: 16 },
      (_, bar) => (bar < 8 ? AXIS_ROOTS : [5, 7, 4, 9])[bar % 4],
    );
    expect(popOf(readSong(withDeclaredChords(song, roots))).verseChorusHarmonyDiffers).toBe(1);
  });
});

describe('chorus vocal density', () => {
  it('measures the verse from the first sung note, not from the instrumental intro', () => {
    const axis = [{ root: 0 }, { root: 7 }, { root: 9, minor: true }, { root: 5 }];
    const song = buildLoopSong(axis, 8, axis, 8);
    const sungFrom = 16;
    song.melody = song.melody.filter((n: Note) => n.startBeat >= sungFrom);
    song.parts[0].notes = song.melody;
    const sungChorus = song.melody.filter((n: Note) => n.startBeat >= 32).length;
    const verseSung = song.melody.length - sungChorus;
    // Verse: sung notes over the 16 beats it is sung across; chorus: over its 32.
    const expected = sungChorus / 32 / (verseSung / 16);
    expect(popOf(readSong(song)).chorusVocalDensityRatio).toBeCloseTo(expected, 5);
  });
});

describe('vocal pulse fit', () => {
  const line = (gaps: number[], pitch = 60) => {
    let beat = 0;
    const notes = [note(pitch, 0)];
    for (const gap of gaps) {
      beat += gap;
      notes.push(note(pitch, beat));
    }
    return notes;
  };
  it('distinguishes rhythms with the same total duration and attack count', () => {
    const mixed = line([0.5, 1.5, 0.5, 1.5, 0.5, 1.5, 0.5, 1.5]);
    expect(vocalPulseFit(mixed, line(Array(8).fill(1)))).toBe(0);
    expect(vocalPulseFit(mixed, line([1.5, 0.5, 1.5, 0.5, 1.5, 0.5, 1.5, 0.5], 72))).toBe(1);
  });
  it('counts simultaneous attacks once and omits short samples', () => {
    const pulse = line(Array(8).fill(0.5));
    expect(
      vocalPulseFit(
        pulse.flatMap((n) => [n, n]),
        pulse,
      ),
    ).toBe(1);
    expect(vocalPulseFit(pulse, pulse.slice(1))).toBeNull();
    expect(vocalPulseFit([], pulse)).toBeNull();
  });
});

describe('baseline.mjs', () => {
  const script = join(__dirname, '../../scripts/pop_review/baseline.mjs');

  it('refuses to run without --out and writes nothing into the reference directory', () => {
    const dir = mkdtempSync(join(tmpdir(), 'pop-baseline-'));
    try {
      writeFileSync(join(dir, 'track_roles.json'), '{}');
      const run = spawnSync(process.execPath, [script, dir], { encoding: 'utf8' });
      expect(run.status).toBe(2);
      expect(run.stderr).toContain('--out');
      expect(readdirSync(dir)).toEqual(['track_roles.json']);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('writes only the --out path', () => {
    const dir = mkdtempSync(join(tmpdir(), 'pop-baseline-'));
    try {
      writeFileSync(join(dir, 'track_roles.json'), '{}');
      const out = join(dir, 'bands.json');
      const run = spawnSync(process.execPath, [script, dir, '--out', out], { encoding: 'utf8' });
      expect(run.status).toBe(0);
      expect(existsSync(out)).toBe(true);
      expect(readdirSync(dir).sort()).toEqual(['bands.json', 'track_roles.json']);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
});
