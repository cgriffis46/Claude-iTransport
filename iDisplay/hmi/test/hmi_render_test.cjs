// hmi_render_test.cjs: the browser preview behaves as the device does.
//
//   node hmi_render_test.cjs <hmi_test binary> <plant_preview.html>
//
// Runs `hmi_test --dump`: xHmi with 600 sets of values (the samples, then
// random ones with missing tags, NaN, bools, halves, numbers too long for
// their fields, times, choices that match none), each screen drawn, then
// a random key script (presses, auto-repeat, Held, refreshes, 30 s
// jumps, the right and wrong PINs) from a screen, mostly the settings one.
// The same is done with the HMI code and layout embedded in the generated
// preview page (what is tested is what the page runs): every screen and
// the end of every script must match cell for cell, inverse and cursor
// included, and so must the tag values the script wrote.
'use strict';
const fs = require('fs');
const vm = require('vm');
const { execFileSync } = require('child_process');

const [bin, page] = process.argv.slice(2);
if (!bin || !page) {
  console.error('usage: node hmi_render_test.cjs <hmi_test> <preview.html>');
  process.exit(2);
}
const html = fs.readFileSync(page, 'utf8');
const renderCode = html.match(/<script>([\s\S]*?)<\/script>/)[1];
const layoutJson = html.match(/<script type="application\/json" id="hmi-layout">([\s\S]*?)<\/script>/)[1];
const sandbox = {};
vm.runInNewContext(renderCode, sandbox);
const R = sandbox.HmiRender;
const layout = JSON.parse(layoutJson);

function source(values) {
  return {
    read: (i) => R.tagValue(values[layout.tags[i]]),
    write: (i, v) => {
      const t = layout.tags[i];
      if (!(t in values) || !v) return false;
      values[t] = v.kind === 'bool' ? v.b : v.number;
      return true;
    }
  };
}

function run(h, script) {
  const keys = { U: 'up', D: 'down', E: 'enter', B: 'back', L: 'left', R: 'right' };
  for (const c of script) {
    if (c in keys) h.key(keys[c], 'press');
    else if (c === 'u') h.key('up', 'repeat');
    else if (c === 'd') h.key('down', 'repeat');
    else if (c === 'H') h.key('enter', 'held');
    else if (c === 'r') h.refresh();
    else if (c === 'T') for (let i = 0; i < 60; ++i) h.refresh();
  }
}

const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
const dump = JSON.parse(execFileSync(bin, ['--dump'], { maxBuffer: 64 << 20 }).toString());
let failures = 0, screens = 0, scripts = 0, edited = 0;
function fail(what, want, got) {
  if (++failures > 6) return;
  console.log(`  FAIL  ${what}`);
  for (let r = 0; r < want.rows.length; ++r) {
    if (want.rows[r] !== got.rows[r] || want.inv[r] !== got.inv[r])
      console.log(`        device  "${want.rows[r]}" ${want.inv[r]}\n        preview "${got.rows[r]}" ${got.inv[r]}`);
  }
  if (!same(want.cursor, got.cursor)) console.log(`        cursor device ${JSON.stringify(want.cursor)} preview ${JSON.stringify(got.cursor)}`);
}
for (const [n, c] of dump.cases.entries()) {
  layout.screens.forEach((_, s) => {
    const h = new R.Hmi(layout, source(Object.assign({}, c.values)), layout.samplePins);
    h.showScreen(s);
    const got = h.render();
    ++screens;
    if (!same(got, c.screens[s])) fail(`case ${n}, screen ${layout.screens[s].id}`, c.screens[s], got);
  });
  const values = Object.assign({}, c.values);
  const h = new R.Hmi(layout, source(values), layout.samplePins);
  h.showScreen(c.start);
  run(h, c.script);
  const got = h.render();
  ++scripts;
  if (!same(got, c.after)) fail(`case ${n}, script "${c.script}" from ${layout.screens[c.start].id}`, c.after, got);
  else if (!same(values, c.valuesAfter)) {
    if (++failures <= 6) console.log(`  FAIL  case ${n}, script "${c.script}": values\n        device  ${JSON.stringify(c.valuesAfter)}\n        preview ${JSON.stringify(values)}`);
  }
  if (!same(c.values, c.valuesAfter)) ++edited;
}
console.log(`  ${failures ? 'FAIL' : 'ok  '}  ${screens} screens and ${scripts} key scripts alike (${edited} of the scripts wrote a value)`);

// Keys: the page moves between screens as the device does.
const k = layout.screens[0].keys;
const keysOk = R.keyTarget(layout, 0, 'down') === k.down && R.keyTarget(layout, 0, 'up') === -1;
console.log(`  ${keysOk ? 'ok  ' : 'FAIL'}  keys follow the layout`);
if (!keysOk) ++failures;

console.log(failures ? `FAILED (${failures} failed)` : 'all passed (0 failed)');
process.exit(failures ? 1 : 0);
