// hmi_render_test.cjs: the browser preview draws what the device draws.
//
//   node hmi_render_test.cjs <hmi_test binary> <plant_preview.html>
//
// Runs `hmi_test --dump` (xHmi drawing the example HMI with 300 sets of
// values: its samples, then random ones with missing tags, NaN, bools,
// halves, numbers too long for their fields, times) and draws the same
// with the renderer and layout embedded in the generated preview page,
// so what is tested is what the page runs.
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

const dump = JSON.parse(execFileSync(bin, ['--dump'], { maxBuffer: 64 << 20 }).toString());
let failures = 0, compared = 0;
for (const [n, c] of dump.cases.entries()) {
  layout.screens.forEach((_, s) => {
    const want = c.screens[s];
    const got = R.renderScreen(layout, s, (i) => R.tagValue(c.values[layout.tags[i]]));
    ++compared;
    if (JSON.stringify(got) !== JSON.stringify(want)) {
      if (++failures <= 5) {
        console.log(`  FAIL  case ${n}, screen ${layout.screens[s].id}: values ${JSON.stringify(c.values)}`);
        for (let r = 0; r < want.length; ++r)
          if (got[r] !== want[r]) console.log(`        device  "${want[r]}"\n        preview "${got[r]}"`);
      }
    }
  });
}
console.log(`  ${failures ? 'FAIL' : 'ok  '}  ${compared - failures} of ${compared} screens drawn alike (${dump.cases.length} sets of values)`);

// Keys: the page moves between screens as the device does.
const home = 0;
const t = R.keyTarget(layout, home, 'down');
const k = layout.screens[home].keys;
const keysOk = t === k.down && R.keyTarget(layout, home, 'up') === -1;
console.log(`  ${keysOk ? 'ok  ' : 'FAIL'}  keys follow the layout`);
if (!keysOk) ++failures;

console.log(failures ? `FAILED (${failures} failed)` : 'all passed (0 failed)');
process.exit(failures ? 1 : 0);
