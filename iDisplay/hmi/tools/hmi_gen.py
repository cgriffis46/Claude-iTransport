#!/usr/bin/env python3
"""Turn an HMI described in JSON into iDisplay tables and a browser preview.

    python3 hmi_gen.py plant.json --out-dir build/hmi

writes, for "name": "plant":

    plant_hmi.h, plant_hmi.cpp   extern const idisplay::xHmiLayout plant_hmi
                                 (const tables, in flash); compile the .cpp
                                 into the application and give it to xHmi
    plant_preview.html           the HMI drawn in a browser, with the JSON in
                                 it: sample values, or live ones from the
                                 device's /api/tags (PLCTransport's
                                 PlcTagWebApi) when the page is served by it

--samples also writes plant_hmi_samples.h (the "samples" as a C table, for
tests).

The JSON (every key is checked; an unknown one is an error):

{
  "name": "plant",                          C identifier; default: the file's name
  "display": {"type": "hd44780", "cols": 20, "rows": 4},
             {"type": "ssd1306", "height": 64}      21 x 8 cells (32: 21 x 4)
  "refreshMs": 500,                         how often to redraw (xGuiTicker); default 500
  "samples": {"tank.level": 72.5, "pump.run": true},   for the preview and tests
  "screens": [                              the first is the home screen
    {"id": "home",
     "keys": {"down": "pumps"},             up down enter back left right -> screen id
     "items": [
       {"at": [0, 0], "text": "Level"},
       {"at": [7, 0], "value": "tank.level", "width": 5, "decimals": 1, "unit": "%"},
       {"at": [0, 1], "state": "pump.run", "on": "RUN", "off": "STOP"},
       {"at": [15, 0], "time": "sys.time", "format": "hhmm"}
     ]}
  ]
}

value: "width" (default 6, the number's cells; the unit comes after),
"decimals" (0-6, default 0), "align" ("right" or "left"). time: "format"
"hhmm" or "hhmmss"; the tag holds seconds (since midnight, or Unix time).
choice: "options": [{"label": "AUTO", "value": 0}, ...], the tag shown as
the label of the option with its value. Text may use printable ASCII and
the degree sign (shown with the LCD's own). Every item must fit on the
display, and items on a screen must not overlap.

Editable fields: a value, state or choice with an "edit":

    {"at": [8, 1], "value": "tank.setpoint", "width": 5, "decimals": 1, "unit": " %",
     "edit": {"label": "Level setpoint", "min": 0, "max": 100, "step": 0.5,
              "level": "operator"}}
    {"at": [6, 1], "state": "pump1.enable", "on": "ON", "off": "OFF",
     "edit": {"label": "Pump 1 enable"}}

A value's edit needs min, max and step: max - min a whole number of steps,
min and step exact at its decimals, and both ends fitting its width.
"level" ("operator" or "engineer") asks for that level's PIN first; the
PINs come from the application (xHmi::setPin), never from the JSON, except
"samplePins" for the preview and tests. A screen with fields can't use
"enter" in its keys (Enter starts editing there), its fields can't be on
the last row (the status line while editing), and the display needs two
rows or more. "editTimeoutMs" (default 30000) drops an edit left alone;
"unlockTimeoutMs" (default 120000) ends a PIN's unlock after the last key.
"""

import argparse
import math
import json
import os
import re
import sys

KEYS = ['up', 'down', 'enter', 'back', 'left', 'right']
DEGREE = '\x7f'                       # iDisplay's kDegreeChar
LEVELS = {'operator': 'Operator', 'engineer': 'Engineer'}
MAX_CHOICES = 32
MAX_FIELDS = 16                       # per screen
MAX_TAGS = 64                         # xHmi::kMaxTags
MAX_TAG_NAME = 63                     # PlcTagSnapshot::kMaxName
MAX_SCREENS = 254                     # kHmiNoScreen is 255
HERE = os.path.dirname(os.path.abspath(__file__))
FONT_CPP = os.path.join(HERE, '..', '..', 'src', 'Font5x7.cpp')


class HmiError(Exception):
    pass


def fail(where, msg):
    raise HmiError(f'{where}: {msg}' if where else msg)


def check_keys(obj, where, allowed, required=()):
    if not isinstance(obj, dict):
        fail(where, 'must be an object')
    for k in obj:
        if k not in allowed:
            fail(where, f'unknown key "{k}" (expected one of: {", ".join(sorted(allowed))})')
    for k in required:
        if k not in obj:
            fail(where, f'"{k}" is missing')


def int_in(v, lo, hi, where):
    if isinstance(v, bool) or not isinstance(v, int) or not lo <= v <= hi:
        fail(where, f'must be a whole number from {lo} to {hi}')
    return v


def lcd_text(s, where):
    if not isinstance(s, str):
        fail(where, 'must be a string')
    out = []
    for ch in s:
        if ch == '\u00b0':
            out.append(DEGREE)
        elif ' ' <= ch <= '~':
            out.append(ch)
        else:
            fail(where, f'character {ch!r} can\'t be shown (printable ASCII and \u00b0 only)')
    return ''.join(out)


def tag_name(s, where):
    if not isinstance(s, str) or not s:
        fail(where, 'must be a tag name')
    if len(s) > MAX_TAG_NAME:
        fail(where, f'tag name longer than {MAX_TAG_NAME} characters')
    if not all(' ' < ch <= '~' for ch in s):
        fail(where, 'tag name must be printable ASCII without spaces')
    return s


def format_number(v, decimals):
    """xHmi::formatNumber: the text, None for NaN/infinite, '' when too long."""
    if v != v or v in (float('inf'), float('-inf')):
        return None
    p = 1.0
    for _ in range(min(decimals, 6)):
        p *= 10
    a = abs(v) * p
    if a >= 1e15:
        return ''
    u = int(math.floor(a + 0.5))
    digits = str(u).rjust(decimals + 1, '0')
    text = digits[:len(digits) - decimals] + '.' + digits[len(digits) - decimals:] if decimals else digits
    return ('-' if v < 0 and u != 0 else '') + text


def whole(x, tol=1e-9):
    return abs(x - round(x)) <= tol * max(1.0, abs(x))


def number(v, where):
    if isinstance(v, bool) or not isinstance(v, (int, float)) or v != v or v in (float('inf'), float('-inf')):
        fail(where, 'must be a number')
    return float(v)


def normalize(doc, default_name):
    check_keys(doc, '', {'name', 'display', 'refreshMs', 'samples', 'samplePins', 'editTimeoutMs',
                         'unlockTimeoutMs', 'screens'}, ('display', 'screens'))
    name = doc.get('name', default_name)
    if not isinstance(name, str) or not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', name):
        fail('name', 'must be a C identifier')

    d = doc['display']
    check_keys(d, 'display', {'type', 'cols', 'rows', 'height'}, ('type',))
    if d['type'] == 'hd44780':
        check_keys(d, 'display', {'type', 'cols', 'rows'}, ('cols', 'rows'))
        cols = int_in(d['cols'], 8, 40, 'display.cols')
        rows = int_in(d['rows'], 1, 4, 'display.rows')
        if cols * rows > 80:
            fail('display', 'an HD44780 has at most 80 characters (40x2 or 20x4)')
        display = {'type': 'hd44780', 'cols': cols, 'rows': rows}
    elif d['type'] == 'ssd1306':
        check_keys(d, 'display', {'type', 'height'}, ('height',))
        if d['height'] not in (32, 64):
            fail('display.height', 'must be 32 or 64')
        display = {'type': 'ssd1306', 'cols': 21, 'rows': d['height'] // 8, 'height': d['height']}
    else:
        fail('display.type', 'must be "hd44780" or "ssd1306"')
    cols, rows = display['cols'], display['rows']

    refresh = int_in(doc.get('refreshMs', 500), 50, 60000, 'refreshMs')
    edit_timeout = int_in(doc.get('editTimeoutMs', 30000), 1000, 3600000, 'editTimeoutMs')
    unlock_timeout = int_in(doc.get('unlockTimeoutMs', 120000), 1000, 86400000, 'unlockTimeoutMs')
    pins = doc.get('samplePins', {})
    check_keys(pins, 'samplePins', set(LEVELS))
    for k, v in pins.items():
        if not (isinstance(v, str) and re.fullmatch(r'[0-9]{4}', v)):
            fail(f'samplePins.{k}', 'must be 4 digits, as a string')

    screens_in = doc['screens']
    if not isinstance(screens_in, list) or not screens_in:
        fail('screens', 'must be a list of at least one screen')
    if len(screens_in) > MAX_SCREENS:
        fail('screens', f'at most {MAX_SCREENS}')
    ids = {}
    for i, s in enumerate(screens_in):
        where = f'screens[{i}]'
        check_keys(s, where, {'id', 'items', 'keys'}, ('id', 'items'))
        if not isinstance(s['id'], str) or not s['id']:
            fail(where + '.id', 'must be a non-empty string')
        if s['id'] in ids:
            fail(where + '.id', f'"{s["id"]}" is already screens[{ids[s["id"]]}]')
        lcd_text(s['id'], where + '.id')
        ids[s['id']] = i

    tags = []
    def tag_index(name, where):
        tag_name(name, where)
        if name not in tags:
            if len(tags) >= MAX_TAGS:
                fail(where, f'more than {MAX_TAGS} different tags')
            tags.append(name)
        return tags.index(name)

    screens = []
    for i, s in enumerate(screens_in):
        where = f'screens[{i}]'
        keys = {}
        if 'keys' in s:
            check_keys(s['keys'], where + '.keys', set(KEYS))
            for k, target in s['keys'].items():
                if target not in ids:
                    fail(f'{where}.keys.{k}', f'no screen "{target}"')
                keys[k] = ids[target]
        if not isinstance(s['items'], list):
            fail(where + '.items', 'must be a list')
        items = []
        used = {}                                 # (col, row) -> item index
        for j, it in enumerate(s['items']):
            iw = f'{where}.items[{j}]'
            kinds = [k for k in ('text', 'value', 'state', 'choice', 'time') if isinstance(it, dict) and k in it]
            if len(kinds) != 1:
                fail(iw, 'needs exactly one of "text", "value", "state", "choice" or "time"')
            kind = kinds[0]
            allowed = {'at', kind} | {'value': {'width', 'decimals', 'unit', 'align', 'edit'},
                        'state': {'on', 'off', 'edit'},
                        'choice': {'options', 'edit'},
                        'time': {'format'},
                        'text': set()}[kind]
            check_keys(it, iw, allowed, ('at',))
            at = it['at']
            if not (isinstance(at, list) and len(at) == 2):
                fail(iw + '.at', 'must be [column, row]')
            col = int_in(at[0], 0, cols - 1, iw + '.at[0] (column)')
            row = int_in(at[1], 0, rows - 1, iw + '.at[1] (row)')
            item = {'kind': kind, 'col': col, 'row': row}
            if kind == 'text':
                item['text'] = lcd_text(it['text'], iw + '.text')
                width = len(item['text'])
                if width == 0:
                    fail(iw + '.text', 'is empty')
            elif kind == 'value':
                item['tag'] = tag_index(it['value'], iw + '.value')
                item['width'] = int_in(it.get('width', 6), 1, 20, iw + '.width')
                item['decimals'] = int_in(it.get('decimals', 0), 0, 6, iw + '.decimals')
                align = it.get('align', 'right')
                if align not in ('right', 'left'):
                    fail(iw + '.align', 'must be "right" or "left"')
                item['align'] = align
                item['unit'] = lcd_text(it.get('unit', ''), iw + '.unit')
                width = item['width'] + len(item['unit'])
            elif kind == 'state':
                item['tag'] = tag_index(it['state'], iw + '.state')
                check_keys(it, iw, allowed, ('at', 'on', 'off'))
                item['on'] = lcd_text(it['on'], iw + '.on')
                item['off'] = lcd_text(it['off'], iw + '.off')
                item['width'] = max(len(item['on']), len(item['off']), 2)   # room for "--"
            elif kind == 'choice':
                item['tag'] = tag_index(it['choice'], iw + '.choice')
                check_keys(it, iw, allowed, ('at', 'options'))
                opts = it['options']
                if not isinstance(opts, list) or not 1 <= len(opts) <= MAX_CHOICES:
                    fail(iw + '.options', f'must be a list of 1 to {MAX_CHOICES} options')
                item['choices'] = []
                for k, o in enumerate(opts):
                    ow = f'{iw}.options[{k}]'
                    check_keys(o, ow, {'label', 'value'}, ('label', 'value'))
                    label = lcd_text(o['label'], ow + '.label')
                    if not label:
                        fail(ow + '.label', 'is empty')
                    v = number(o['value'], ow + '.value')
                    if any(c['value'] == v for c in item['choices']):
                        fail(ow + '.value', f'{o["value"]} is already another option\'s')
                    item['choices'].append({'label': label, 'value': v})
                item['width'] = max([len(c['label']) for c in item['choices']] + [2])
            else:
                item['tag'] = tag_index(it['time'], iw + '.time')
                fmt = it.get('format', 'hhmm')
                if fmt not in ('hhmm', 'hhmmss'):
                    fail(iw + '.format', 'must be "hhmm" or "hhmmss"')
                item['seconds'] = fmt == 'hhmmss'
            if 'edit' in it:
                item['edit'] = edit_field(it['edit'], item, iw + '.edit', cols)
                if row == rows - 1:
                    fail(iw, 'is an editable field on the last row, which is the status line while editing')
            if kind in ('state', 'choice'):
                width = item['width']
            elif kind == 'time':
                width = 8 if item['seconds'] else 5
            if col + width > cols:
                fail(iw, f'is {width} wide at column {col}: past the {cols} columns of the display')
            for c in range(col, col + width):
                if (c, row) in used:
                    fail(iw, f'overlaps {where}.items[{used[(c, row)]}] at column {c}, row {row}')
                used[(c, row)] = j
            items.append(item)
        nfields = sum(1 for x in items if 'edit' in x)
        if nfields:
            if 'enter' in keys:
                fail(where + '.keys.enter', 'a screen with editable fields uses Enter to edit them')
            if rows < 2:
                fail(where, 'editable fields need a display of two rows or more')
            if nfields > MAX_FIELDS:
                fail(where, f'more than {MAX_FIELDS} editable fields')
        screens.append({'id': s['id'], 'keys': keys, 'items': items})

    samples = doc.get('samples', {})
    check_keys(samples, 'samples', set(tags))
    for k, v in samples.items():
        if not (isinstance(v, (bool, int, float)) or v is None):
            fail(f'samples.{k}', 'must be a number, true/false or null')

    return {'name': name, 'display': display, 'refreshMs': refresh, 'tags': tags,
            'samples': samples, 'samplePins': pins, 'editTimeoutMs': edit_timeout,
            'unlockTimeoutMs': unlock_timeout, 'screens': screens}


def edit_field(e, item, where, cols):
    kind = item['kind']
    allowed = {'label', 'level'} | ({'min', 'max', 'step'} if kind == 'value' else set())
    check_keys(e, where, allowed, ('label', 'min', 'max', 'step') if kind == 'value' else ('label',))
    label = lcd_text(e['label'], where + '.label')
    if not label:
        fail(where + '.label', 'is empty')
    if len(label) > cols:
        fail(where + '.label', f'is longer than the display\'s {cols} columns')
    level = e.get('level', 'none')
    if level != 'none' and level not in LEVELS:
        fail(where + '.level', 'must be "operator" or "engineer"')
    out = {'label': label, 'level': level}
    if kind == 'value':
        lo, hi, st = number(e['min'], where + '.min'), number(e['max'], where + '.max'), number(e['step'], where + '.step')
        if not lo < hi:
            fail(where, 'min must be below max')
        if not st > 0:
            fail(where + '.step', 'must be above 0')
        if not whole((hi - lo) / st):
            fail(where, f'max - min ({hi - lo:g}) is not a whole number of steps of {st:g}')
        p = 10 ** item['decimals']
        for name, v in (('min', lo), ('step', st)):
            if not whole(v * p, 1e-6):
                fail(f'{where}.{name}', f'{v:g} can\'t be shown with {item["decimals"]} decimals')
        for name, v in (('min', lo), ('max', hi)):
            t = format_number(v, item['decimals'])
            if not t or len(t) > item['width']:
                fail(f'{where}.{name}', f'"{t}" doesn\'t fit the field\'s width of {item["width"]}')
        out.update({'min': lo, 'max': hi, 'step': st})
    return out


def c_string(s):
    out = ['"']
    for ch in s:
        o = ord(ch)
        if ch in '"\\':
            out.append('\\' + ch)
        elif ch == '?':
            out.append('\\?')                       # no trigraphs
        elif 0x20 <= o <= 0x7e:
            out.append(ch)
        else:
            out.append('\\%03o' % o)                # octal stops at 3 digits
    out.append('"')
    return ''.join(out)


def c_double(v):
    r = repr(float(v))
    return r if ('.' in r or 'e' in r) else r + '.0'


def c_str_or_null(s):
    return c_string(s) if s else 'nullptr'


def gen_header(h):
    n = h['name']
    return f'''// Generated by iDisplay/hmi/tools/hmi_gen.py from {n}'s JSON. Don't edit:
// change the JSON and generate it again.
#pragma once
#include "xHmiLayout.h"

extern const idisplay::xHmiLayout {n}_hmi;
'''


def gen_source(h):
    n = h['name']
    kinds = {'text': 'Text', 'value': 'Value', 'state': 'State', 'choice': 'Choice', 'time': 'Time'}
    lines = [f'// Generated by iDisplay/hmi/tools/hmi_gen.py from {n}\'s JSON. Don\'t edit:',
             '// change the JSON and generate it again.',
             f'#include "{n}_hmi.h"', '', 'using namespace idisplay;', '', 'namespace {', '']
    lines.append('const char* const kTags[] = {')
    for t in h['tags']:
        lines.append(f'    {c_string(t)},')
    if not h['tags']:
        lines.append('    nullptr,')
    lines.append('};')
    lines.append('')
    for i, s in enumerate(h['screens']):
        lines.append(f'// {s["id"]}')
        for j, it in enumerate(s['items']):
            if it['kind'] == 'choice':
                lines.append(f'const xHmiChoice kChoices{i}_{j}[] = {{')
                for c in it['choices']:
                    lines.append(f'    {{{c_string(c["label"])}, {c_double(c["value"])}}},')
                lines.append('};')
            if 'edit' in it:
                e = it['edit']
                lines.append(f'const xHmiEdit kEdit{i}_{j} = {{{c_string(e["label"])}, {c_double(e.get("min", 0))}, '
                             f'{c_double(e.get("max", 0))}, {c_double(e.get("step", 0))}, '
                             f'xHmiLevel::{LEVELS.get(e["level"], "None")}}};')
        lines.append(f'const xHmiItem kItems{i}[] = {{')
        for it in s['items']:
            k = it['kind']
            tag = it.get('tag')
            j = s['items'].index(it)
            lines.append('    {xHmiKind::%s, %d, %d, %d, %d, xHmiAlign::%s, %s, %s, %s, %s, %s, %s, %s, %d, %s},' % (
                kinds[k], it['col'], it['row'], it.get('width', 0), it.get('decimals', 0),
                'Left' if it.get('align') == 'left' else 'Right',
                'true' if it.get('seconds') else 'false',
                'kHmiNoTag' if tag is None else str(tag),
                c_str_or_null(it.get('text')), c_str_or_null(it.get('unit')),
                c_str_or_null(it.get('on')) if k == 'state' else 'nullptr',
                c_str_or_null(it.get('off')) if k == 'state' else 'nullptr',
                f'kChoices{i}_{j}' if k == 'choice' else 'nullptr', len(it.get('choices', [])),
                f'&kEdit{i}_{j}' if 'edit' in it else 'nullptr'))
        if not s['items']:
            lines.append('    {xHmiKind::Text, 0, 0, 0, 0, xHmiAlign::Right, false, kHmiNoTag, "", nullptr, nullptr, nullptr, nullptr, 0, nullptr},')
        lines.append('};')
        lines.append('')
    lines.append('const xHmiScreen kScreens[] = {')
    for i, s in enumerate(h['screens']):
        keys = ', '.join(str(s['keys'][k]) if k in s['keys'] else 'kHmiNoScreen' for k in KEYS)
        lines.append(f'    {{{c_string(s["id"])}, kItems{i}, {len(s["items"])}, {{{keys}}}}},')
    lines.append('};')
    lines.append('')
    lines.append('} // namespace')
    lines.append('')
    d = h['display']
    lines.append(f'const xHmiLayout {n}_hmi = {{{d["cols"]}, {d["rows"]}, {h["refreshMs"]}, kTags, {len(h["tags"])}, '
                 f'kScreens, {len(h["screens"])}, {h["editTimeoutMs"]}u, {h["unlockTimeoutMs"]}u}};')
    return '\n'.join(lines) + '\n'


def gen_samples(h):
    n = h['name']
    lines = [f'// Generated by hmi_gen.py --samples: {n}\'s sample values, for tests.', '#pragma once',
             '#include <math.h>', '',
             f'struct {n}_hmi_sample {{ const char* tag; bool isBool; double value; }};', '',
             f'static const {n}_hmi_sample {n}_hmi_samples[] = {{']
    for k, v in h['samples'].items():
        if isinstance(v, bool):
            lines.append(f'    {{{c_string(k)}, true, {1 if v else 0}}},')
        elif v is None:
            lines.append(f'    {{{c_string(k)}, false, NAN}},')
        else:
            lines.append(f'    {{{c_string(k)}, false, {float(v)!r}}},')
    lines.append(f'    {{nullptr, false, 0}}')
    lines.append('};')
    lines.append('')
    for lvl in ('operator', 'engineer'):
        pin = h['samplePins'].get(lvl)
        lines.append(f'static const char* const {n}_hmi_pin_{lvl} = {c_string(pin) if pin else "nullptr"};')
    return '\n'.join(lines) + '\n'


def read_font():
    """The 5x7 font from iDisplay's Font5x7.cpp: 96 glyphs, ' ' to 0x7f."""
    with open(FONT_CPP) as f:
        text = f.read()
    glyphs = re.findall(r'\{\s*(0x[0-9A-Fa-f]{2})\s*,\s*(0x[0-9A-Fa-f]{2})\s*,\s*(0x[0-9A-Fa-f]{2})\s*,'
                        r'\s*(0x[0-9A-Fa-f]{2})\s*,\s*(0x[0-9A-Fa-f]{2})\s*\}', text)
    if len(glyphs) != 96:
        raise HmiError(f'{FONT_CPP}: expected 96 glyphs, found {len(glyphs)}')
    return [[int(b, 16) for b in g] for g in glyphs]


def script_json(obj):
    # Safe inside <script>: no "</" and no U+2028/9 surprises.
    return json.dumps(obj, separators=(',', ':')).replace('</', '<\\/').replace('\u2028', '\\u2028').replace('\u2029', '\\u2029')


def gen_preview(h):
    with open(os.path.join(HERE, 'preview_template.html')) as f:
        page = f.read()
    with open(os.path.join(HERE, 'hmi_render.js')) as f:
        render = f.read()
    for mark in ('/*HMI_RENDER*/', '/*HMI_LAYOUT*/', '/*HMI_FONT*/', '{{TITLE}}'):
        if mark not in page:
            raise HmiError(f'preview_template.html has no {mark}')
    return (page.replace('{{TITLE}}', h['name'])
                .replace('/*HMI_RENDER*/', render)
                .replace('/*HMI_LAYOUT*/', script_json(h))
                .replace('/*HMI_FONT*/', script_json(read_font())))


def main(argv=None):
    ap = argparse.ArgumentParser(description='Generate iDisplay HMI tables and a browser preview from JSON.')
    ap.add_argument('json')
    ap.add_argument('--out-dir', default='.')
    ap.add_argument('--samples', action='store_true', help='also write <name>_hmi_samples.h')
    ap.add_argument('--no-preview', action='store_true')
    ap.add_argument('--force', action='store_true', help='write every file, even when unchanged (for build systems)')
    args = ap.parse_args(argv)

    try:
        with open(args.json, encoding='utf-8') as f:
            doc = json.load(f)
    except (OSError, ValueError) as e:
        print(f'{args.json}: {e}', file=sys.stderr)
        return 1
    default_name = re.sub(r'\W', '_', os.path.splitext(os.path.basename(args.json))[0])
    try:
        h = normalize(doc, default_name)
        out = {f'{h["name"]}_hmi.h': gen_header(h), f'{h["name"]}_hmi.cpp': gen_source(h)}
        if args.samples:
            out[f'{h["name"]}_hmi_samples.h'] = gen_samples(h)
        if not args.no_preview:
            out[f'{h["name"]}_preview.html'] = gen_preview(h)
    except HmiError as e:
        print(f'{args.json}: {e}', file=sys.stderr)
        return 1
    os.makedirs(args.out_dir, exist_ok=True)
    for name, text in out.items():
        path = os.path.join(args.out_dir, name)
        # Only rewrite what changed, so a build doesn't recompile for nothing.
        if not args.force:
            try:
                with open(path, encoding='utf-8') as f:
                    if f.read() == text:
                        continue
            except OSError:
                pass
        with open(path, 'w', encoding='utf-8') as f:
            f.write(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
