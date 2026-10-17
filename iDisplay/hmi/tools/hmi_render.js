// hmi_render.js: draws an HMI screen as rows of characters, exactly as
// iDisplay's xHmi does on the device (hmi/src/xHmi.cpp). hmi_gen.py puts
// this file into the preview page it writes; hmi_render_test.cjs runs
// it against xHmi's own output to keep the two the same.
//
// The layout is the normalized one hmi_gen.py embeds in the page: every
// default filled in, tags by index, the degree sign as "\x7f".
(function (root) {
  'use strict';

  const KEYS = ['up', 'down', 'enter', 'back', 'left', 'right'];

  // The number as a Value item shows it, before alignment: a string,
  // null for NaN or infinite ("--"), undefined when too long.
  function formatNumber(v, decimals) {
    if (typeof v !== 'number' || !Number.isFinite(v)) return null;
    if (decimals > 6) decimals = 6;
    let p = 1;
    for (let i = 0; i < decimals; ++i) p *= 10;
    const a = Math.abs(v) * p;
    if (a >= 1e15) return undefined;
    const u = Math.floor(a + 0.5);            // half away from zero, as the device
    let digits = String(u);
    while (digits.length < decimals + 1) digits = '0' + digits;
    let s = decimals ? digits.slice(0, digits.length - decimals) + '.' + digits.slice(digits.length - decimals) : digits;
    if (v < 0 && u !== 0) s = '-' + s;
    return s;
  }

  // A tag's value from the PLC web API ({"value": ...}) or a sample: the
  // device's xTagValue as {kind: 'bool'|'number'} or null (unknown).
  function tagValue(raw) {
    if (raw === true || raw === false) return { kind: 'bool', b: raw };
    if (raw === null) return { kind: 'number', number: NaN };      // the API's NaN/infinity
    if (typeof raw === 'number') return { kind: 'number', number: raw };
    return null;                                                   // a struct's hex, missing
  }

  // rows of the screen: an array of strings, cols long each.
  // read(tagIndex) returns tagValue()'s result.
  function renderScreen(layout, index, read) {
    const cols = layout.display.cols, rows = layout.display.rows;
    const cells = [];
    for (let r = 0; r < rows; ++r) cells.push(new Array(cols).fill(' '));
    const screen = layout.screens[index];
    if (!screen) return cells.map(r => r.join(''));
    for (const it of screen.items) {
      let col = it.col;
      const row = it.row;
      const put = (s) => {
        for (const ch of s) {
          if (col < cols && row < rows) cells[row][col] = ch;
          ++col;
        }
      };
      const pad = (s, width, align) => {
        const n = Math.max(0, width - s.length);
        return align === 'left' ? s + ' '.repeat(n) : ' '.repeat(n) + s;
      };
      const v = it.kind === 'text' ? null : read(it.tag);
      if (it.kind === 'text') {
        put(it.text);
      } else if (it.kind === 'value') {
        let s;
        if (!v) s = '--';
        else if (v.kind === 'bool') s = v.b ? '1' : '0';
        else {
          s = formatNumber(v.number, it.decimals);
          if (s === null) s = '--';
        }
        put(s === undefined || s.length > it.width ? '#'.repeat(it.width) : pad(s, it.width, it.align));
        if (it.unit) put(it.unit);
      } else if (it.kind === 'state') {
        let s = '--';
        if (v) {
          const on = v.kind === 'bool' ? v.b : (v.number !== 0 && !Number.isNaN(v.number));
          s = (on ? it.on : it.off) || '';
        }
        put(pad(s.slice(0, it.width), it.width, 'left'));
      } else if (it.kind === 'time') {
        let s = it.seconds ? '--:--:--' : '--:--';
        if (v && v.kind === 'number' && Number.isFinite(v.number) && v.number >= 0) {
          const t = Math.floor(v.number) % 86400;
          const two = (n) => String(n).padStart(2, '0');
          s = two(Math.floor(t / 3600)) + ':' + two(Math.floor(t / 60) % 60);
          if (it.seconds) s += ':' + two(t % 60);
        }
        put(s);
      }
    }
    return cells.map(r => r.join(''));
  }

  // The screen a key's press opens from screen index, or -1.
  function keyTarget(layout, index, key) {
    const s = layout.screens[index];
    if (!s || !s.keys || !(key in s.keys)) return -1;
    return s.keys[key];
  }

  const api = { KEYS, formatNumber, tagValue, renderScreen, keyTarget };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.HmiRender = api;
})(this);
