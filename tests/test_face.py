"""Privacy and separation invariants for the optional camera filter."""
import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


class FaceBoundary(unittest.TestCase):
    def test_production_never_includes_the_fixture_or_saves_a_picture(self):
        for source in (ROOT / "face").iterdir():
            text = source.read_text()
            self.assertNotRegex(text, r'(#include.*(tests/|head.h)|fixture::|class Script|struct Script)')
            self.assertNotRegex(text, r'\b(fopen|fwrite|ofstream|CreateFile|sendto|connect|socket|obs_source_save)\b')
            self.assertNotIn('obs_data_save', text)

    def test_only_the_source_name_and_requested_edge_leave_the_filter(self):
        text = (ROOT / "face/filter.cpp").read_text()
        self.assertEqual(re.findall(r'obs_data_set_\w+\(event, "(\w+)"', text), ['source'])
        self.assertEqual(set(re.findall(r'obs_data_set_\w+\(out, "(\w+)"', text)),
                         {'state', 'preset', 'workerUs', 'rate'})
        self.assertIn('fire &= chosen.events', text)

    def test_existing_plugin_never_uses_tracking(self):
        for source in (ROOT / "src").glob('*.cpp'):
            self.assertNotRegex(source.read_text(), r'(#include.*face/|streamerz[-_]face|face::)')
