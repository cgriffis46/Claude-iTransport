// hmi_render.js: the HMI as xHmi runs it on the device (hmi/src/xHmi.cpp),
// in JavaScript: the same drawing, the same keys, the same editing, PIN
// and timeout rules, cell for cell. hmi_gen.py puts this file into the
// preview page it writes; hmi_render_test.cjs runs it against xHmi's own
// output (hmi_test --dump) to keep the two the same. Change one, change
// the other.
//
// The layout is the normalized one hmi_gen.py embeds in the page: every
// default filled in, tags by index, the degree sign as "\x7f".
(function (root) {
  'use strict';

  const KEYS = ['up', 'down', 'enter', 'back', 'left', 'right'];
  const LEVEL = { none: 0, operator: 1, engineer: 2 };
  const PIN_DIGITS = 4, PIN_TRIES = 3, LOCKOUT_MS = 60000, MESSAGE_MS = 2000;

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

  const isOn = (v) => v.kind === 'bool' ? v.b : (v.number !== 0 && !Number.isNaN(v.number));
  const asNumber = (v) => v.kind === 'bool' ? (v.b ? 1 : 0) : v.number;

  // iTextSurface: cells, inverse, the cursor, the edit cursor.
  function Surface(cols, rows) {
    this.cols = cols; this.rows = rows;
    this.cells = []; this.inv = [];
    for (let r = 0; r < rows; ++r) { this.cells.push(new Array(cols).fill(' ')); this.inv.push(new Array(cols).fill(false)); }
    this.col = 0; this.row = 0; this.inverse = false; this.edit = null;
  }
  Surface.prototype.at = function (c, r) { this.col = c; this.row = r; };
  Surface.prototype.putChar = function (ch) {
    if (this.col < this.cols && this.row < this.rows) { this.cells[this.row][this.col] = ch; this.inv[this.row][this.col] = this.inverse; }
    if (this.col < 255) ++this.col;
  };
  Surface.prototype.print = function (s) { for (const ch of s) this.putChar(ch); };
  Surface.prototype.pad = function () { while (this.col < this.cols) this.putChar(' '); };
  Surface.prototype.result = function () {
    return { rows: this.cells.map(r => r.join('')), inv: this.inv.map(r => r.map(x => x ? '1' : '0').join('')), cursor: this.edit };
  };

  // The HMI. source.read(tagIndex) gives tagValue()'s result (null:
  // unknown); source.write(tagIndex, value) returns true if it took it.
  // pins: {operator: '1234', engineer: '9999'} (either may be missing).
  function Hmi(layout, source, pins) {
    this.layout = layout; this.source = source;
    this.pins = [null, (pins && pins.operator) || null, (pins && pins.engineer) || null];
    this.audit = null;
    this.pick = 0; this.pending = 0; this.original = 0; this.yes = false; this.repeats = 0; this.idle = 0;
    this.need = 0; this.digits = [0, 0, 0, 0]; this.digit = 0; this.wrong = 0; this.lockout = 0;
    this.enter();
  }
  const H = Hmi.prototype;

  // Home (xHmi::onEnter): the first screen, viewing, locked. A PIN
  // lockout and the wrong tries so far stay: Home doesn't clear them.
  H.enter = function () {
    this.screen = 0; this.mode = 'view'; this.unlocked = 0; this.message = null; this.messageLeft = 0;
  };
  H.showScreen = function (i) { if (i < 0 || i >= this.layout.screens.length) return false; this.screen = i; this.mode = 'view'; return true; };
  H.ticks = function (ms) {
    const r = this.layout.refreshMs || 1;
    const t = Math.floor(ms / r) + (ms % r ? 1 : 0);
    return t || 1;
  };
  H.fields = function () { return this.layout.screens[this.screen].items.filter(it => it.edit); };
  H.field = function (i) { return this.fields()[i] || null; };
  H.say = function (text) { this.message = text; this.messageLeft = this.ticks(MESSAGE_MS); };
  H.read = function (tag) { return this.source.read(tag); };
  const lastStep = (it) => Math.floor((it.edit.max - it.edit.min) / it.edit.step + 1e-9);

  H.pendingValue = function () {
    const it = this.field(this.pick);
    if (!it) return null;
    if (it.kind === 'state') return { kind: 'bool', b: this.pending !== 0 };
    if (it.kind === 'choice') return this.pending >= 0 && this.pending < it.choices.length ? { kind: 'number', number: it.choices[this.pending].value } : null;
    const e = it.edit;
    let v = e.min + this.pending * e.step;
    let p = 1;
    for (let i = 0; i < it.decimals && i < 6; ++i) p *= 10;
    const r = Math.floor(Math.abs(v) * p + 0.5) / p;
    v = v < 0 ? -r : r;
    if (v < e.min) v = e.min;
    if (v > e.max) v = e.max;
    return { kind: 'number', number: v };
  };

  H.startEdit = function () {
    const it = this.field(this.pick);
    if (!it) return;
    const need = LEVEL[it.edit.level];
    if (need !== 0 && this.unlocked < need) {
      let any = false;
      for (let l = need; l <= 2; ++l) any = any || !!this.pins[l];
      if (this.lockout > 0 || !any) { this.say('Locked'); return; }
      this.need = need; this.digits = [0, 0, 0, 0]; this.digit = 0; this.mode = 'pin';
      return;
    }
    const v = this.read(it.tag);
    if (!v || (v.kind === 'number' && !Number.isFinite(v.number) && it.kind !== 'state')) { this.say('No value'); return; }
    if (it.kind === 'state') this.original = isOn(v) ? 1 : 0;
    else if (it.kind === 'choice') this.original = it.choices.findIndex(c => c.value === asNumber(v));
    else {
      const e = it.edit;
      let c = asNumber(v);
      if (c < e.min) c = e.min;
      if (c > e.max) c = e.max;
      const k = Math.floor((c - e.min) / e.step + 0.5), last = lastStep(it);
      this.original = k < 0 ? 0 : k > last ? last : k;
    }
    this.pending = this.original < 0 ? 0 : this.original;
    this.mode = 'edit';
  };

  H.step = function (by) {
    const it = this.field(this.pick);
    if (!it) return;
    if (it.kind === 'state') { this.pending = this.pending ? 0 : 1; return; }
    const last = it.kind === 'choice' ? it.choices.length - 1 : lastStep(it);
    const n = this.pending + by;
    this.pending = n < 0 ? 0 : n > last ? last : n;
  };

  H.enterDigit = function () {
    if (++this.digit < PIN_DIGITS) return;
    const code = this.digits.join('');
    let matched = 0;
    for (let l = 2; l >= 1 && !matched; --l) if (this.pins[l] && this.pins[l] === code) matched = l;
    this.mode = 'pick';
    if (matched && matched >= this.need) { this.unlocked = matched; this.wrong = 0; this.startEdit(); return; }
    if (++this.wrong >= PIN_TRIES) { this.wrong = 0; this.lockout = this.ticks(LOCKOUT_MS); this.say('Locked'); }
    else this.say('Wrong PIN');
  };

  // key: 'up'... ; action: 'press', 'repeat', 'held' or 'release'.
  H.key = function (key, action) {
    this.idle = 0;
    if (action !== 'press' && action !== 'repeat') return;
    const press = action === 'press';
    this.repeats = press ? 0 : Math.min(255, this.repeats + 1);
    if (this.message) { if (press) { this.message = null; this.messageLeft = 0; } return; }
    if (KEYS.indexOf(key) < 0) return;
    switch (this.mode) {
      case 'view': {
        if (!press) return;
        if (key === 'enter' && this.fields().length > 0) { this.pick = 0; this.mode = 'pick'; return; }
        const keys = this.layout.screens[this.screen].keys || {};
        if (key in keys) this.showScreen(keys[key]);
        return;
      }
      case 'pick':
        if (!press) return;
        if (key === 'up' && this.pick > 0) --this.pick;
        else if (key === 'down' && this.pick + 1 < this.fields().length) ++this.pick;
        else if (key === 'back') this.mode = 'view';
        else if (key === 'enter') this.startEdit();
        return;
      case 'edit': {
        const it = this.field(this.pick);
        if (key === 'up' || key === 'down') {
          if (!it || (it.kind === 'state' && !press)) return;
          let by = it.kind === 'value' && this.repeats >= 10 ? 10 : 1;
          const up = key === 'up';
          if (it.kind === 'choice') by = up ? -1 : 1;
          else by = up ? by : -by;
          this.step(by);
        } else if (press && key === 'enter') {
          if (this.pending === this.original) this.mode = 'pick';
          else { this.yes = false; this.mode = 'confirm'; }
        } else if (press && key === 'back') this.mode = 'pick';
        return;
      }
      case 'confirm': {
        if (!press) return;
        if (key === 'up' || key === 'down') this.yes = !this.yes;
        else if (key === 'back') this.mode = 'edit';
        else if (key === 'enter') {
          if (!this.yes) { this.mode = 'edit'; return; }
          const it = this.field(this.pick);
          if (!it) { this.mode = 'pick'; return; }
          const before = this.read(it.tag);
          const after = this.pendingValue();
          const ok = !!this.source.write(it.tag, after);
          if (this.audit) this.audit(this.layout.tags[it.tag], before, after, ok, this.unlocked);
          this.mode = 'pick';
          this.say(ok ? 'Written' : 'Refused');
        }
        return;
      }
      case 'pin':
        if (key === 'up') this.digits[this.digit] = (this.digits[this.digit] + 1) % 10;
        else if (key === 'down') this.digits[this.digit] = (this.digits[this.digit] + 9) % 10;
        else if (press && key === 'enter') this.enterDigit();
        else if (press && key === 'back') { if (this.digit > 0) --this.digit; else this.mode = 'pick'; }
        return;
    }
  };

  H.refresh = function () {
    if (this.idle < 0xFFFFFFFF) ++this.idle;
    if (this.lockout > 0) --this.lockout;
    if (this.messageLeft > 0 && --this.messageLeft === 0) this.message = null;
    if (this.mode !== 'view' && this.idle >= this.ticks(this.layout.editTimeoutMs)) this.mode = 'view';
    if (this.unlocked && this.idle >= this.ticks(this.layout.unlockTimeoutMs)) this.unlocked = 0;
  };

  // The text a field shows for v (null: unknown), before alignment.
  function valueText(it, v) {
    let text = '--';
    if (!v) { /* "--" */ }
    else if (it.kind === 'value') {
      if (v.kind === 'bool') text = v.b ? '1' : '0';
      else { const t = formatNumber(v.number, it.decimals); text = t === null ? '--' : t; }
    } else if (it.kind === 'state') text = (isOn(v) ? it.on : it.off) || '';
    else if (it.kind === 'choice') { const c = it.choices.find(c => c.value === asNumber(v)); if (c) text = c.label; }
    if (it.kind === 'value') return text === undefined || text.length > it.width ? '#'.repeat(it.width) : text;
    return text.slice(0, it.width);
  }

  H.drawItem = function (s, it, picked) {
    s.at(it.col, it.row);
    if (it.kind === 'text') { s.print(it.text); return; }
    if (it.kind === 'time') {
      const v = this.read(it.tag);
      let t = it.seconds ? '--:--:--' : '--:--';
      if (v && v.kind === 'number' && Number.isFinite(v.number) && v.number >= 0) {
        const x = Math.floor(v.number) % 86400, two = (n) => String(n).padStart(2, '0');
        t = two(Math.floor(x / 3600)) + ':' + two(Math.floor(x / 60) % 60) + (it.seconds ? ':' + two(x % 60) : '');
      }
      s.print(t);
      return;
    }
    const v = picked && this.mode === 'edit' ? this.pendingValue() : this.read(it.tag);
    const text = valueText(it, v);
    const pad = ' '.repeat(Math.max(0, it.width - text.length));
    const right = it.kind === 'value' && it.align !== 'left';
    s.inverse = picked;
    s.print(right ? pad + text : text + pad);
    s.inverse = false;
    if (it.kind === 'value' && it.unit) s.print(it.unit);
  };

  H.drawStatus = function (s, a, b, inverse) {
    s.at(0, s.rows - 1); s.inverse = inverse; s.print(a); s.print(b); s.pad(); s.inverse = false;
  };

  H.render = function () {
    const d = this.layout.display;
    const s = new Surface(d.cols, d.rows);
    const it = this.mode === 'view' ? null : this.field(this.pick);
    if (this.mode === 'confirm' && it) {
      const unit = it.kind === 'value' && it.unit ? it.unit : '';
      let r = 0;
      if (s.rows >= 3) { s.at(0, 0); s.print(it.edit.label); r = 1; }
      s.at(0, r); s.print('Write ' + valueText(it, this.pendingValue()) + unit + '?');
      if (s.rows >= 4) { s.at(0, 2); s.print('was ' + valueText(it, this.read(it.tag)) + unit); }
      const last = s.rows - 1;
      s.at(0, last);
      s.putChar(this.yes ? ' ' : '>');
      s.inverse = !this.yes; s.print('No'); s.inverse = false; s.print(' ');
      s.putChar(this.yes ? '>' : ' ');
      s.inverse = this.yes; s.print('Yes'); s.inverse = false;
      s.edit = [this.yes ? 5 : 1, last];
    } else if (this.mode === 'pin') {
      s.at(0, 0); s.print('PIN, ' + (this.need === 2 ? 'engineer' : 'operator'));
      s.at(0, 1);
      for (let i = 0; i < PIN_DIGITS; ++i) {
        if (i < this.digit) s.putChar('*');
        else if (i === this.digit) { s.inverse = true; s.putChar(String(this.digits[i])); s.inverse = false; }
        else s.putChar('_');
      }
      s.edit = [this.digit, 1];
    } else if (this.mode !== 'confirm') {
      const picked = this.mode === 'pick' || this.mode === 'edit' ? it : null;
      for (const x of this.layout.screens[this.screen].items) this.drawItem(s, x, x === picked);
      if (picked) {
        this.drawStatus(s, this.mode === 'edit' ? 'Edit: ' : '', picked.edit.label, false);
        s.edit = [picked.col + (this.mode === 'edit' && picked.width ? picked.width - 1 : 0), picked.row];
      }
    }
    if (this.message) this.drawStatus(s, this.message, '', true);
    return s.result();
  };

  // The screen drawn with nothing picked: rows of characters only.
  function renderScreen(layout, index, read) {
    const h = new Hmi(layout, { read, write: () => false });
    h.screen = index;
    return h.render().rows;
  }

  // The screen a key's press opens from screen index, or -1.
  function keyTarget(layout, index, key) {
    const s = layout.screens[index];
    if (!s || !s.keys || !(key in s.keys)) return -1;
    return s.keys[key];
  }

  const api = { KEYS, formatNumber, tagValue, renderScreen, keyTarget, Hmi };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.HmiRender = api;
})(this);
