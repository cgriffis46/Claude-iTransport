// What the preview page makes of writeTagsJson()'s answer: runs
// `tag_json_test --dump`, parses it with JSON.parse as the page's poll()
// does, splits values from errors the same way, and turns each value into
// the page's own tagValue() (hmi/tools/hmi_render.js, the code inlined
// into every generated preview page).
//
//   node hmi/test/tag_json_page_test.cjs <path to tag_json_test>
'use strict';
const { execFileSync } = require('child_process');
const path = require('path');
const R = require(path.join(__dirname, '..', 'tools', 'hmi_render.js'));

let failures = 0;
function check(ok, what) {
  console.log(`  ${ok ? 'ok  ' : 'FAIL'}  ${what}`);
  if (!ok) failures++;
}

const exe = process.argv[2];
const text = execFileSync(exe, ['--dump'], { encoding: 'utf8' });
let body = null;
try { body = JSON.parse(text); } catch (e) { /* checked below */ }
check(body !== null && Array.isArray(body.tags), 'valid JSON with a tags array');

// The page's poll(): errors are "not on the device", the rest values.
const live = {}, missing = [];
for (const t of (body && body.tags) || []) {
  if (t.error) missing.push(t.name);
  else live[t.name] = t.value;
}
const v = (name) => R.tagValue(live[name]);

check(v('tank.level').kind === 'number' && Math.abs(v('tank.level').number - 123.457) < 1e-9, 'a number');
check(v('probe.ph').kind === 'number' && Number.isNaN(v('probe.ph').number), 'NaN arrives as null: a NaN number (shown --)');
check(v('probe.ec').number === 1.413, 'probe.ec');
check(v('pump.on').kind === 'bool' && v('pump.on').b === true, 'true');
check(v('float.low').kind === 'bool' && v('float.low').b === false, 'false');
check(v('count').number === -42, 'negative integer');
check(Number.isNaN(v('odd').number), 'infinity: null');
check(missing.length === 1 && missing[0] === 'nope', 'unknown tag listed as missing');
check(live['we"ird\\name'] !== undefined && live['a b/c'] === -42, 'escaped and decoded names come back as the page asked');

console.log(failures ? `\n${failures} FAILED` : '\nall passed');
process.exit(failures ? 1 : 0);
