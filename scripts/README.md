# `scripts/` — analysis and verification tooling

Python and Node helpers used to judge generation quality. They read the events JSON the
generator writes next to its MIDI — `output.json` by default, or `<file>.json` when the
CLI is given `-o <file>` — and, for the comparison tools, standard MIDI files. The JSON is
written on every generation; `--json` only switches the CLI's own report to
machine-readable form and does not produce it.

Run everything from the repository root unless stated otherwise.

## Music analyzer (`music_analyzer/`)

Covers melody, rhythm, arrangement and structure, which the C++ `--analyze` flag does
not. Its harmonic dissonance check classifies the same five interval classes as
`--analyze` (m2, M2, tritone, M7, m9) with the same severities, so on generated material
it re-verifies the generator's own collision contract rather than finding new clashes;
the checks that can find something the generator did not rule out are the ones asking a
different question, such as a pair that only turns dissonant once the chord changes
under it.

| Goal | Command |
|---|---|
| Quality score at a glance | `python3 scripts/music_analyzer.py output.json --quick` |
| One track in detail | `python3 scripts/music_analyzer.py output.json --track Chord` |
| One bar range | `python3 scripts/music_analyzer.py output.json --bar-range 15-20` |
| Harmony findings only | `python3 scripts/music_analyzer.py output.json --category harmonic` |
| Generate and analyze in one step | `python3 scripts/music_analyzer.py --generate --seed 42 --bp 1` |
| Batch sweep | `python3 scripts/music_analyzer.py --batch --seeds 20 -j 4` |

Output modes: `--quick` (one-line summary plus errors and warnings), `--json` (for
scripting), `--score-only`, `--track X`, or the default full report. `--track` takes any
track name — Vocal, Chord, Bass, Motif, Arpeggio, Aux, Guitar, Drums, SE — and matches it
as a case-insensitive substring, so a cross-track finding such as `Guitar/Bass` is
reachable from either name.

### What each category detects

These are the values `--category` accepts. Vocal findings are not a category of their
own: they are filed under `melodic` (and `structure` for section contrast).

| Category | Detects |
|---|---|
| melodic | Isolated notes, runs of 6 or more consecutive same pitches (8 or more is an error), range violations, unresolved leaps wider than 14 semitones, monotone contour, melodic arc, plus the vocal checks: breathability, tessitura, climax placement, interval distribution |
| harmonic | Dissonance (m2, M2, tritone, M7, m9), one- and two-voice chords, accompaniment above the vocal, consecutive identical voicings, bass monotony, harmonic function |
| rhythm | Excessive density, rhythmic monotony, beat-grid deviation, weak downbeats, backbeat, rhythmic diversity |
| arrangement | Register overlap, track separation, motif consistency/interference/density, rhythm sync |
| structure | Short and long phrases, track dominance, empty tracks, energy contrast, vocal section contrast |

### Melody discipline layers

Two melody checks are measured against a reference corpus rather than against fixed
rules: Layer 1 (corpus-universal prohibitions, applied to every blueprint) and Layer 2
(per-genre melody ranges, applied only when the blueprint identifies the genre). Both
read the target profile `build_reference_targets.py` writes next to the corpus. To read it
from elsewhere:

```bash
export MIDISKETCH_MELODY_TARGETS=/path/to/target_profiles.json
# or per run
python3 scripts/music_analyzer.py output.json --melody-targets /path/to/target_profiles.json
```

When the profile cannot be read the report says the layers did not run
(`melody_discipline_inactive`) instead of passing the song in silence. An unknown
blueprint still skips Layer 2 only; no genre-uniform default is ever substituted.

### Quality score

```
Overall = Melodic(25%) + Harmonic(25%) + Rhythm(25%) + Arrangement(15%) + Structure(10%)
Grade:    A(90+)  B(80-89)  C(70-79)  D(60-69)  F(<60)
```

The weights above are Blueprint 0's. Each blueprint has its own weighting, and the
analyzer reads the blueprint from the `metadata` block of `output.json`. Scoring a file
that has no blueprint metadata silently falls back to Blueprint 0 and produces a
different, misleading score — pass `--blueprint-single N` (or generate through
`--generate --bp N`) whenever the blueprint matters.

### Python tests

```bash
cd scripts && python3 -m unittest discover -s tests -v
```

## Reference-MIDI comparison

Compares generated output against real J-pop and vocaloid arrangements for rhythm
density, motif style and arrangement shape.

The reference corpus is commercial material that cannot be redistributed, so it is not
part of the repository and every tool below takes an explicit path to it. Supply your own
directory of reference MIDI files. A `track_roles.json` alongside them maps each
`(track, channel)` pair to a musical role and to the closest midi-sketch track role
(`ms_role`); prefer it over heuristic track selection.

| Tool | Purpose |
|---|---|
| `compare_midi_profile.py` | Profiles a MIDI file: tempo, note density, pitch range, rhythm grid, vertical sonority. Ships its own SMF parser (`parse_smf`), so it has no third-party dependencies |
| `reference_motif_report.py` | Motif and rhythm profile comparison: onset grid, pulse ratio, repeat-cell consistency, chord-tone focus, lead interference. Accepts both `.mid` and generated `.json`, auto-loads `track_roles.json` labels (the vocal is skyline-filtered as the lead), `--role riff,bass` filters by role, `--heuristic` forces legacy track selection |

```bash
python3 scripts/compare_midi_profile.py <corpus>/henceforth.mid
python3 scripts/reference_motif_report.py <corpus>/henceforth.mid output.json --role riff,arpeggio
```

The C++ CLI also analyzes external MIDI directly: `./build/bin/midisketch_cli --input <file>.mid`.

### Target profiles and gap analysis

`build_reference_targets.py` aggregates the labeled reference tracks into per-category
target ranges (min/median/max of density, cell consistency, grid ratios, lead
interference) and writes `target_profiles.json` next to the corpus. Categories map
blueprint IDs to rhythmsync/idol/ballad/pop and are defined under `_blueprint_categories`
in `track_roles.json`. Re-run it after adding or relabeling references.

`compare_generation_to_targets.py --targets <file>.json [--seeds N] [--category C] [--json]`
generates songs per category (every blueprint of the category across several seeds, pooled into one
median) and reports the per-role metrics that fall outside the reference range. It prints the median
across all pooled songs, so check per-seed values before declaring a gap closed.

Known measurement artifact: `eighth_grid_ratio` HIGH verdicts are not real findings. The
references are humanized performances while generation is quantized, so this metric is
structurally biased and should be ignored.

## Pop review (`pop_review/`)

Reads a song the way a pop arranger would, through `@libraz/libcantus`, which sees only the
notes and none of the generator's intent. It takes a generated `output.json` or a reference
`.mid` (read through its `track_roles.json` labels) and reports three layers:

| Layer | Asks |
|---|---|
| Soundness | Do parts clash vertically, does the vocal sit on the harmony, is one key in charge, does the bass carry the root, do choruses close, do phrases land on the 2/4/8-bar grid. For a generated song also: does the sounding harmony match the declared chords, key and vocal range |
| Pop craft | Intro length, time to the first chorus, chorus lift (register, density, loudness), the hook (how often it returns, whether it opens the chorus, its leap, rhythm and range), chorus restatement, named progressions (royal road, Komuro, axis, ...), harmonic rhythm, vocal rhythm and line |
| Target fit | With `--target`: libcantus's structural comparison (form, harmony, motif derivation, rhythm) plus the pop layout, and a copy check of the candidate's hook against every passage of the target |

```bash
# Once per reference corpus: per-metric bands of real songs (several corpora may be pooled;
# a melody-only file contributes only the metrics the melody decides alone)
node scripts/pop_review/baseline.mjs <corpus> [<melody-corpus>...] --out baseline.json

# One song, placed against the bands
node scripts/pop_review/review.mjs output.json --baseline <corpus>/pop_baseline.json

# Many generated songs: which metrics leave the band, and on how many songs
node scripts/pop_review/corpus.mjs --baseline <corpus>/pop_baseline.json songs/*/output.json

# Candidates aimed at a target song, ranked; the best are kept in --out
node scripts/pop_review/search.mjs --target <corpus>/song.mid --blueprints 0,2,4 --seeds 8 --out picks
```

Target search reads the reference tempo map and uses a duration-equivalent BPM for
generation, preserving the reference's approximate bar count when the generator's length
limits allow it. When it recognizes one supported four-chord progression at least twice,
it conditions one candidate in each pair of seeds on that chord preset. A single-seed
search uses the recognized preset. Extra CLI arguments after `--` take precedence, so an
explicit `--chord` remains in control. The ranking also compares how often vocal
attacks are a sixteenth, eighth, dotted eighth, quarter, dotted quarter or half note
(or longer) apart. It reports the overlap as “vocal pulse” when both songs have at
least eight intervals. Simultaneous notes count as one attack.

For BP1 (RhythmLock) candidates, search can also infer `--intro-bars` from the target's
first labeled vocal attack. It does so when the line enters within one beat of the 16-bar
mark or later, rounds the entrance to the nearest four bars, then clamps the hint to
16–24 bars. A target without a labeled vocal line or with an earlier entrance gets no
hint. An explicit `--form` or `--intro-bars` after `--` suppresses this inference and
remains in control; inline forms such as `--form=...` and `--intro-bars=...` work too.
The hint applies only to BP1. Its intro can grow only into the available opening A/B
sections, so it cannot add length beyond what those sections can give up or reshape the
later form. The native option extends the opening in whole four-bar phrases and keeps an
explicit opening chant in place.

When a reference has three separated chorus runs, search recognizes a compact middle
refrain of about four to eight bars when the last return is longer. It opts BP1 candidates
into `--short-refrain-return 1`, which places a short refrain between the middle verse and
the last chorus. The detector follows the reference's relative chorus pattern; a generated
chorus may use a full eight-bar phrase. An explicit `--form`, `--blueprint`, or
`--short-refrain-return` after `--` keeps the caller's choice, including inline `=` syntax.
An explicit `--intro-bars` setting only controls the intro and leaves refrain inference active.
The timed flow needs at least 80 bars from its first chorus to the end for this arrangement.
An active opening chant or MIX takes precedence.

A metric is flagged only when it falls outside the reference band, and the band's sample
count is printed beside it: a band drawn from one or two songs is a fingerprint, not a norm.

Things to know before reading a number:

- A generated song's choruses come from its declared sections. A reference's come from the
  `_sections` labels when present, otherwise from block self-similarity, which finds only
  the recurring part of a chorus — so chorus share and chorus-relative metrics on references
  are conservative. `chorusRecognizedRecall` reports how much of a generated song's declared
  chorus the self-similarity reading recovers, which is itself a measure of whether the
  chorus is heard as a returning chorus.
- Only libcantus's vertical-dissonance flag is counted as a clash; its interval model is not
  the generator's, and its parallel-motion flags fire on oblique motion.
- Velocity metrics are meaningless against references transcribed at one velocity.
- The copy check flags a hook at 0.9 likeness or above; unrelated reference songs reach 0.84
  at most.

## Standalone checks

| Script | Purpose |
|---|---|
| `check_dissonance.py` | Sweeps seeds and configs looking for dissonance |
| `check_pitch_crossing.py` | Detects Chord/Motif/Arpeggio/Aux crossing above the vocal |
| `check_rhythmlock.py` | RhythmLock-focused dissonance testing (Motif-axis clashes) |
| `check_readme_examples.py` | Compiles and type-checks the quick-start examples in both top-level READMEs |
| `profile_generation.py` | Generation performance profiling; `--sample` attaches the macOS sampler |
| `verify_wasm_cli.py` | Verifies that the WASM build and the native CLI produce identical output |
| `validate_melodic_rules.py` | Corpus violation table for the melodic rule set; re-run after adding references |

A measurement script that reads `output.json` after a *failed* CLI run silently measures
the previous case. Always check the return code before trusting a number.
