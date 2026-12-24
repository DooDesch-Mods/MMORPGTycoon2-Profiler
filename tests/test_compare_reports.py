from pathlib import Path
import json
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from compare_reports import compare, load


def report(fps, mods):
    return {'schema': 2, 'fps': fps, 'fps_low_1_percent': fps / 2, 'frame_ms': {'average': 1000 / fps}, 'mods_ms': sum(mods.values()),
            'mods': [{'id': name, 'ms_per_frame': cost, 'sections': [{'name': 'event:update main.lua:1', 'ms_per_frame': cost}]}
                     for name, cost in mods.items()]}


class CompareTests(unittest.TestCase):
    def test_change_and_missing_mod(self):
        text = compare(report(50, {'a.mod': 4.0, 'old.mod': 1.0}), report(60, {'a.mod': 1.5}))
        self.assertIn('| FPS | 50.00 | 60.00 | +10.00 |', text)
        self.assertIn('| a.mod | total | 4.000 | 1.500 | -2.500 |', text)
        self.assertIn('| old.mod | total | 1.000 | - | -1.000 |', text)

    def test_rejects_a_capture_of_the_old_format(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'old.json'
            path.write_text(json.dumps({'schema': 1}), encoding='utf-8')
            with self.assertRaises(ValueError):
                load(path)


if __name__ == '__main__':
    unittest.main()
