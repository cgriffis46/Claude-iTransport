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
Text may use printable ASCII and the degree sign (shown with the LCD's
own). Every item must fit on the display, and items on a screen must not
overlap.
"""

import argparse
import json
import os
import re
import sys

KEYS = ['up', 'down', 'enter', 'back', 'left', 'right']
DEGREE = '\x7f'                       # iDisplay's kDegreeChar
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


def normalize(doc, default_name):
    check_keys(doc, '', {'name', 'display', 'refreshMs', 'samples', 'screens'}, ('display', 'screens'))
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
            kinds = [k for k in ('text', 'value', 'state', 'time') if isinstance(it, dict) and k in it]
            if len(kinds) != 1:
                fail(iw, 'needs exactly one of "text", "value", "state" or "time"')
            kind = kinds[0]
            allowed = {'at', kind} | {'value': {'width', 'decimals', 'unit', 'align'},
                        'state': {'on', 'off'},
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
            else:
                item['tag'] = tag_index(it['time'], iw + '.time')
                fmt = it.get('format', 'hhmm')
                if fmt not in ('hhmm', 'hhmmss'):
                    fail(iw + '.format', 'must be "hhmm" or "hhmmss"')
                item['seconds'] = fmt == 'hhmmss'
            if kind == 'state':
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
        screens.append({'id': s['id'], 'keys': keys, 'items': items})

    samples = doc.get('samples', {})
    check_keys(samples, 'samples', set(tags))
    for k, v in samples.items():
        if not (isinstance(v, (bool, int, float)) or v is None):
            fail(f'samples.{k}', 'must be a number, true/false or null')

    return {'name': name, 'display': display, 'refreshMs': refresh, 'tags': tags,
            'samples': samples, 'screens': screens}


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
    kinds = {'text': 'Text', 'value': 'Value', 'state': 'State', 'time': 'Time'}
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
        lines.append(f'const xHmiItem kItems{i}[] = {{')
        for it in s['items']:
            k = it['kind']
            tag = it.get('tag')
            lines.append('    {xHmiKind::%s, %d, %d, %d, %d, xHmiAlign::%s, %s, %s, %s, %s, %s, %s},' % (
                kinds[k], it['col'], it['row'], it.get('width', 0), it.get('decimals', 0),
                'Left' if it.get('align') == 'left' else 'Right',
                'true' if it.get('seconds') else 'false',
                'kHmiNoTag' if tag is None else str(tag),
                c_str_or_null(it.get('text')), c_str_or_null(it.get('unit')),
                c_str_or_null(it.get('on')) if k == 'state' else 'nullptr',
                c_str_or_null(it.get('off')) if k == 'state' else 'nullptr'))
        if not s['items']:
            lines.append('    {xHmiKind::Text, 0, 0, 0, 0, xHmiAlign::Right, false, kHmiNoTag, "", nullptr, nullptr, nullptr},')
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
                 f'kScreens, {len(h["screens"])}}};')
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
