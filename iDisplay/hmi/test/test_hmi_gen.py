#!/usr/bin/env python3
"""Tests for hmi_gen.py: what it accepts, what it refuses and why, and
what it writes.

    python3 test_hmi_gen.py
"""

import copy
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True               # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(HERE, '..', 'tools'))
import hmi_gen  # noqa: E402

with open(os.path.join(HERE, '..', 'examples', 'plant.json')) as f:
    PLANT = json.load(f)


def small(**screen0):
    s = {'id': 'home', 'items': [{'at': [0, 0], 'text': 'Hi'}]}
    s.update(screen0)
    return {'display': {'type': 'hd44780', 'cols': 16, 'rows': 2}, 'screens': [s]}


class Accepts(unittest.TestCase):
    def test_example(self):
        h = hmi_gen.normalize(copy.deepcopy(PLANT), 'x')
        self.assertEqual(h['name'], 'plant')
        self.assertEqual((h['display']['cols'], h['display']['rows']), (20, 4))
        self.assertEqual(len(h['tags']), 12)
        self.assertEqual(h['screens'][0]['keys'], {'down': 1, 'enter': 1, 'right': 2})
        temp = h['screens'][0]['items'][5]
        self.assertEqual((temp['kind'], temp['unit'], temp['width']), ('value', '\x7fC', 5))

    def test_defaults(self):
        d = small(items=[{'at': [0, 0], 'value': 'a'}, {'at': [8, 0], 'time': 't'},
                         {'at': [0, 1], 'state': 's', 'on': 'ON', 'off': 'OFF'}])
        h = hmi_gen.normalize(d, 'file_name')
        v, t, s = h['screens'][0]['items']
        self.assertEqual(h['name'], 'file_name')
        self.assertEqual(h['refreshMs'], 500)
        self.assertEqual((v['width'], v['decimals'], v['align'], v['unit']), (6, 0, 'right', ''))
        self.assertFalse(t['seconds'])
        self.assertEqual(s['width'], 3)

    def test_ssd1306(self):
        d = small()
        d['display'] = {'type': 'ssd1306', 'height': 64}
        self.assertEqual(hmi_gen.normalize(d, 'x')['display'], {'type': 'ssd1306', 'cols': 21, 'rows': 8, 'height': 64})
        d['display'] = {'type': 'ssd1306', 'height': 32}
        self.assertEqual(hmi_gen.normalize(d, 'x')['display']['rows'], 4)

    def test_a_tag_used_twice_is_one_tag(self):
        d = small(items=[{'at': [0, 0], 'value': 'a', 'width': 3}, {'at': [0, 1], 'value': 'a', 'width': 3}])
        self.assertEqual(hmi_gen.normalize(d, 'x')['tags'], ['a'])

    def test_fits_exactly(self):
        d = small(items=[{'at': [11, 1], 'time': 't'}])          # 11 + 5 = 16
        hmi_gen.normalize(d, 'x')


class Refuses(unittest.TestCase):
    def refused(self, doc, *words):
        with self.assertRaises(hmi_gen.HmiError) as e:
            hmi_gen.normalize(doc, 'x')
        for w in words:
            self.assertIn(w, str(e.exception))
        return str(e.exception)

    def test_unknown_keys(self):
        d = small(items=[{'at': [0, 0], 'value': 'a', 'decimal': 1}])
        self.refused(d, 'screens[0].items[0]', 'unknown key "decimal"')
        d = small()
        d['dispaly'] = {}
        self.refused(d, 'unknown key "dispaly"')

    def test_off_the_display(self):
        self.refused(small(items=[{'at': [12, 1], 'time': 't'}]), 'past the 16 columns')
        self.refused(small(items=[{'at': [0, 2], 'text': 'x'}]), 'at[1] (row)')
        self.refused(small(items=[{'at': [10, 0], 'value': 'a', 'width': 4, 'unit': ' rpm'}]), '8 wide at column 10')

    def test_overlap(self):
        d = small(items=[{'at': [0, 0], 'text': 'Level'}, {'at': [4, 0], 'value': 'a', 'width': 3}])
        self.refused(d, 'items[1]', 'overlaps', 'items[0]', 'column 4')

    def test_items(self):
        self.refused(small(items=[{'at': [0, 0]}]), 'exactly one of')
        self.refused(small(items=[{'at': [0, 0], 'text': 'a', 'value': 'b'}]), 'exactly one of')
        self.refused(small(items=[{'at': [0, 0], 'state': 's', 'on': 'ON'}]), '"off" is missing')
        self.refused(small(items=[{'at': [0, 0], 'value': 'a', 'decimals': 7}]), 'decimals')
        self.refused(small(items=[{'at': [0, 0], 'value': 'a', 'align': 'center'}]), 'align')
        self.refused(small(items=[{'at': [0, 0], 'time': 't', 'format': 'hh'}]), 'format')
        self.refused(small(items=[{'at': [0, 0], 'text': ''}]), 'empty')
        self.refused(small(items=[{'at': [0, 0], 'value': 'has space'}]), 'printable ASCII without spaces')
        self.refused(small(items=[{'at': [0, 0], 'value': 'x' * 64}]), 'longer than 63')

    def test_text(self):
        self.refused(small(items=[{'at': [0, 0], 'text': 'café'}]), "'é'")
        h = hmi_gen.normalize(small(items=[{'at': [0, 0], 'text': '20°'}]), 'x')
        self.assertEqual(h['screens'][0]['items'][0]['text'], '20\x7f')

    def test_screens_and_keys(self):
        d = small(keys={'down': 'nowhere'})
        self.refused(d, 'keys.down', 'no screen "nowhere"')
        d = small(keys={'sideways': 'home'})
        self.refused(d, 'unknown key "sideways"')
        d = small()
        d['screens'].append(copy.deepcopy(d['screens'][0]))
        self.refused(d, 'screens[1].id', 'already screens[0]')
        d['screens'] = []
        self.refused(d, 'at least one screen')

    def test_display(self):
        d = small()
        d['display'] = {'type': 'hd44780', 'cols': 40, 'rows': 4}
        self.refused(d, '80 characters')
        d['display'] = {'type': 'ssd1306', 'height': 48}
        self.refused(d, '32 or 64')
        d['display'] = {'type': 'st7920'}
        self.refused(d, 'display.type')

    def test_tags_and_samples(self):
        items = [{'at': [0, r % 2], 'value': f't{r}', 'width': 1} for r in range(65)]
        for i, it in enumerate(items):
            it['at'] = [i % 16, 0]
        d = small(items=items[:16])
        d['screens'] += [{'id': f's{k}', 'items': [dict(it, at=[i % 16, 0]) for i, it in enumerate(items[16 * k:16 * k + 16])]}
                         for k in range(1, 5)]
        self.refused(d, 'more than 64 different tags')
        d = small()
        d['samples'] = {'nope': 1}
        self.refused(d, 'samples', 'unknown key "nope"')
        d = small(items=[{'at': [0, 0], 'value': 'a'}])
        d['samples'] = {'a': 'high'}
        self.refused(d, 'samples.a')
        d['name'] = '9lives'
        self.refused(d, 'C identifier')


class Writes(unittest.TestCase):
    def test_c_strings(self):
        self.assertEqual(hmi_gen.c_string('a"b\\c'), r'"a\"b\\c"')
        self.assertEqual(hmi_gen.c_string('??='), r'"\?\?="')
        self.assertEqual(hmi_gen.c_string('\x7f' + 'C'), r'"\177C"')      # octal: "\x7fC" would read as one escape

    def test_files(self):
        with tempfile.TemporaryDirectory() as out:
            src = os.path.join(out, 'plant.json')
            with open(src, 'w') as f:
                json.dump(PLANT, f)
            self.assertEqual(hmi_gen.main([src, '--out-dir', out, '--samples']), 0)
            names = sorted(os.listdir(out))
            self.assertEqual(names, ['plant.json', 'plant_hmi.cpp', 'plant_hmi.h', 'plant_hmi_samples.h', 'plant_preview.html'])
            with open(os.path.join(out, 'plant_preview.html')) as f:
                page = f.read()
            self.assertNotIn('/*HMI_', page)
            self.assertIn('"name":"plant"', page)
            stamp = os.stat(os.path.join(out, 'plant_hmi.cpp')).st_mtime_ns
            os.utime(os.path.join(out, 'plant_hmi.cpp'), ns=(stamp - 10**9, stamp - 10**9))
            self.assertEqual(hmi_gen.main([src, '--out-dir', out]), 0)
            self.assertEqual(os.stat(os.path.join(out, 'plant_hmi.cpp')).st_mtime_ns, stamp - 10**9,
                             'unchanged output is not rewritten')

    def test_bad_file(self):
        with tempfile.TemporaryDirectory() as out:
            src = os.path.join(out, 'bad.json')
            with open(src, 'w') as f:
                f.write('{"display": ')
            self.assertEqual(hmi_gen.main([src, '--out-dir', out]), 1)
            self.assertEqual(os.listdir(out), ['bad.json'])

    def test_script_json(self):
        self.assertNotIn('</', hmi_gen.script_json({'t': '</script>'}))

    def test_font(self):
        font = hmi_gen.read_font()
        self.assertEqual(len(font), 96)
        self.assertEqual(font[ord('A') - 0x20], [0x7E, 0x11, 0x11, 0x11, 0x7E])
        self.assertEqual(font[0x7f - 0x20], [0x00, 0x06, 0x09, 0x09, 0x06])     # the degree sign


if __name__ == '__main__':
    unittest.main(verbosity=1)
