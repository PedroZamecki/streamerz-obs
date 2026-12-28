"""What the camera filter may never do, read from its source."""
import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CODE = [p for p in (ROOT/'face').iterdir() if p.suffix in ('.h', '.cpp')]


class Face(unittest.TestCase):
    def test_nothing_is_saved_or_sent(self):
        for source in CODE:
            text = source.read_text(encoding='utf-8')
            self.assertNotRegex(text, r'(#include.*(tests/|stage\.h)|struct Script)', source.name)
            self.assertNotRegex(text, r'(#include.*head\.h|fixture::)', source.name)
            # The mannequin is for previews only.
            if source.name not in ('dummy.h', 'preview.h'):
                self.assertNotRegex(text, r'(#include.*dummy\.h|drawn::)', source.name)
            if source.name == "gallery.h":
                text = text.replace("QObject::connect(", "QObject::qt_signal(")
            if source.name == 'assets.h':
                self.assertEqual(text.count('#include <fstream>'), 1)
                self.assertIn('std::ifstream in(file, std::ios::binary)', text)
                text = text.replace('#include <fstream>', '')
            self.assertNotRegex(text, r'\b(fopen|fwrite|fstream|ofstream|CreateFile\w*|WriteFile|send|sendto|connect|socket|'
                                      r'WinHttp\w*|curl\w*|obs_data_save\w*|obs_source_update|obs_source_save|os_quick_write\w*)\b', source.name)

    def test_only_the_camera_and_a_word_leave_the_filter(self):
        text = ''.join((ROOT/'face'/name).read_text(encoding='utf-8') for name in ('filter.cpp', 'requests.h'))
        self.assertEqual(re.findall(r'obs_data_set_\w+\(event, "(\w+)"', text), ['source'])
        self.assertEqual(set(re.findall(r'obs_data_set_\w+\((?:request->)?out, "(\w+)"', text)),
                         {'state', 'why', 'id', 'kind', 'layers', 'looks', 'workerUs', 'rate', 'quality', 'delayMs', 'ageMs', 'ageKnown', 'cameraFps', 'effects', 'standalone', 'maxFaces', 'cameraTiming', 'caughtMs', 'late', 'mic', 'obsFps', 'faces', 'pictures', 'exact', 'size', 'rgb'})
        # The one picture in an answer is of the mannequin: what makes it can't reach a source of OBS, and an
        # answer with it is given before any camera is looked for.
        shot = (ROOT/'face/preview.h').read_text(encoding='utf-8')
        self.assertNotRegex(shot, r'\b(obs_source\w*|obs_get_\w+|obs_filter\w*|capture|Capture|Filter|Worker)\b')
        ask = text[text.index('static void request('):]
        self.assertEqual(text.count('"rgb"'), 1)
        self.assertLess(ask.index('"rgb"'), ask.index('obs_get_source_by_name'))
        self.assertIn('base64(rgb)', ask)
        self.assertEqual(set(re.findall(r'obs_data_set_\w+\(item, "(\w+)"', text)), {'key', 'left', 'id', 'name', 'group', 'art', 'preview'})
        self.assertIn('fire &= events', text)

    def test_no_one_is_recognised(self):
        kept = (ROOT/'scripts/face_model.py').read_text(encoding='utf-8')
        self.assertEqual(set(re.findall(r"'(face_\w+?)(?:\.tflite)?'", kept)), {'face_detector', 'face_landmarks_detector', 'face_blendshapes'})
        for source in CODE:
            self.assertNotRegex(source.read_text(encoding='utf-8').lower(), r'\b(identity|identify|embedding|gender|ethnic\w*|years old)\b')

    def test_the_ordinary_plugin_knows_nothing_of_it(self):
        for source in (ROOT/'src').glob('*.cpp'):
            self.assertNotRegex(source.read_text(encoding='utf-8'), r'(#include.*face/|streamerz[-_]face|face::)')

    def test_windows_can_find_what_it_uses_of_obs(self):
        listed = {line.split()[0] for name in ('obs.def', 'obs-frontend-api.def')
                  for line in (ROOT/'src'/name).read_text(encoding='utf-8').splitlines() if line.strip()}
        # Made in the headers of OBS, by the module itself, or only there on Linux.
        inline = r'obs_module_\w+|obs_register_source|obs_websocket_\w+|gs_vbdata_create|vec[34]_set|vec4_zero|obs_set_nix_\w+'
        # The test programs that Windows builds link with the same list.
        tests = [p for p in (ROOT/'tests').iterdir() if p.suffix == '.h' or p.name in ('face-test.cpp', 'drawn-camera.cpp')]
        used = set().union(*(re.findall(r'\b((?:os|gs|obs|audio_output|vec\d|matrix4)_[a-z0-9_]+)\s*\(', p.read_text(encoding='utf-8')) for p in CODE + tests))
        self.assertEqual([name for name in sorted(used - listed) if not re.fullmatch(inline, name)], [])

    def test_gallery_has_previews_and_both_languages(self):
        import struct
        names = {p.stem for folder in ('looks', 'effects') for p in (ROOT/'face'/folder).glob('*.json')}
        image = (ROOT/'face/thumbnails.png').read_bytes()
        self.assertEqual(struct.unpack('>II', image[16:24]), (8*144, (len(names)+7)//8*144))
        used = set(re.findall(r'\b(?:label|obs_module_text)\("([A-Za-z]+)"', ''.join(
            (ROOT/'face'/name).read_text(encoding='utf-8') for name in ('gallery.h', 'standalone.h', 'filter.cpp'))))
        for locale in ('en-US', 'pt-BR'):
            ini = (ROOT/'face/locale'/f'{locale}.ini').read_text(encoding='utf-8')
            keys = set(re.findall(r'^(\w+)=".+?"$', ini, re.M))
            self.assertFalse((names | used) - keys)
            self.assertNotRegex(ini, r'[\u2013\u2014]')
        # Whatever can be wrong with a design is said in both.
        said = set(re.findall(r'^why_\w+="(.+)"$', (ROOT/'face/locale/en-US.ini').read_text(encoding='utf-8'), re.M))
        for source in ('library', 'thumbnail', 'assets', 'glb', 'json', 'look', 'design', 'shapes', 'animation', 'requests', 'standalone'):
            text = (ROOT/'face'/f'{source}.h').read_text(encoding='utf-8')
            reasons = {a + ('%1' if b else '') for a, b in re.findall(r'runtime_error\("([^"]+)"( \+)?', text)} - {'line %1'}
            reasons |= {w for pair in re.findall(r'why = (?:file\.empty\(\) \? )?"([^"]+)"(?: : "([^"]+)")?', text) for w in pair if w}
            if source == 'glb':
                reasons |= set(re.findall(r'need\([^;]*?"([^"]+)"\);', text))
            self.assertEqual(reasons - said, set(), source)

    def test_every_look_is_its_file(self):
        names = {p.stem for p in (ROOT/'face/looks').glob('*.json')}
        self.assertGreaterEqual(len(names), 12)
        for path in (ROOT/'face/looks').glob('*.json'):
            self.assertEqual(json.loads(path.read_text(encoding='utf-8'))['id'], path.stem)
        with tempfile.TemporaryDirectory() as folder:
            subprocess.run([sys.executable, '-P', ROOT/'scripts/face_looks.py', folder], check=True)
            made = (Path(folder)/'looks.h').read_text(encoding='utf-8')
            self.assertEqual(set(re.findall(r'^\{"(\w+)"', made, re.M)), names)
            art = (Path(folder)/'art.h').read_text(encoding='utf-8')
            for name in ('lynx.png', 'brass.glb'):
                self.assertIn(f'{{"{name}", ', art)
            # MSVC refuses longer texts.
            for text in re.findall(r'R"look\((.*?)\)look"', made+(Path(folder)/'effect.h').read_text(encoding='utf-8'), re.S):
                self.assertLess(len(text), 16000)
