"""Tests for check_pitch_crossing: which tracks a vocal ceiling applies to."""

import unittest

import conftest  # noqa: F401  (ensures sys.path setup)
from check_pitch_crossing import analyze_output_json, tracks_under_the_vocal


def _song(blueprint):
    note = {"start_ticks": 0, "duration_ticks": 480}
    data = {"tracks": [
        {"name": "Vocal", "notes": [dict(note, pitch=65)]},
        {"name": "Motif", "notes": [dict(note, pitch=74)]},
        {"name": "Aux", "notes": [dict(note, pitch=72)]},
    ]}
    if blueprint is not None:
        data["metadata"] = {"blueprint": blueprint}
    return data


class TestTracksUnderTheVocal(unittest.TestCase):
    def test_rhythm_sync_blueprints_exempt_only_the_motif(self):
        for blueprint in (1, 5, 7, 9):
            self.assertEqual(
                tracks_under_the_vocal(["chord", "motif", "aux"], blueprint),
                ["chord", "aux"], f"blueprint {blueprint}")

    def test_other_blueprints_and_unknown_ones_keep_every_track(self):
        for blueprint in (0, 2, 3, 4, 6, 8, None, 99):
            self.assertEqual(
                tracks_under_the_vocal(["chord", "motif", "aux"], blueprint),
                ["chord", "motif", "aux"], f"blueprint {blueprint}")

    def test_crossings_follow_the_song_blueprint(self):
        tracks = ["motif", "aux"]
        axis, _, _, _ = analyze_output_json(_song(1), tracks)
        self.assertEqual([v.track for v in axis], ["aux"])
        accompanying, _, _, _ = analyze_output_json(_song(0), tracks)
        self.assertEqual(sorted(v.track for v in accompanying), ["aux", "motif"])
        unlabelled, _, _, _ = analyze_output_json(_song(None), tracks)
        self.assertEqual(sorted(v.track for v in unlabelled), ["aux", "motif"])


if __name__ == "__main__":
    unittest.main()
