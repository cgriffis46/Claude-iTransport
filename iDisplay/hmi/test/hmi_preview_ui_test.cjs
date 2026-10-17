// hmi_preview_ui_test.cjs: the generated preview page in headless Chromium.
//
//   NODE_PATH=$(npm root -g) node hmi_preview_ui_test.cjs <plant_preview.html> [screenshot dir]
//
// Serves the page as the device would (from its file store) next to a
// stand-in for PLCTransport's GET /api/tags?names=..., then: the sample
// values drawn; keys and the keyboard moving between screens; a sample
// edited; Live mode reading the stand-in (one tag missing on it), and a
// device that can't be reached. Needs playwright (with Chromium).
'use strict';
const fs = require('fs');
const http = require('http');
const path = require('path');
const { chromium } = require('playwright');

const [page, shots] = process.argv.slice(2);
if (!page) { console.error('usage: node hmi_preview_ui_test.cjs <preview.html> [screenshot dir]'); process.exit(2); }
const html = fs.readFileSync(page);

let failures = 0;
function check(ok, what) { console.log(`  ${ok ? 'ok  ' : 'FAIL'}  ${what}`); if (!ok) ++failures; }

// The device: the page, and the tags as PlcTagWebApi writes them.
const tags = {
  'sys.time': 3600 * 7 + 5 * 60 + 9, 'tank.level': 12.04, 'tank.temp': null, 'line.pressure': 1.5,
  'pump1.run': false, 'pump1.speed': 0, 'pump1.amps': 0, 'pump2.run': true, 'pump2.speed': 1750,
  'pump2.amps': 7.25, 'alarm.count': 0,                       // alarm.high: not on the device
};
let requests = [];
const server = http.createServer((req, res) => {
  const url = new URL(req.url, 'http://x');
  if (url.pathname === '/plant_preview.html') { res.writeHead(200, { 'Content-Type': 'text/html' }); res.end(html); return; }
  if (url.pathname === '/api/tags') {
    requests.push(url.searchParams.get('names'));
    const list = url.searchParams.get('names').split(',').map(decodeURIComponent).map(n =>
      n in tags ? { name: n, type: typeof tags[n] === 'boolean' ? 'BOOL' : 'REAL', value: tags[n], writable: false }
                : { name: n, error: 'no such tag' });
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify({ tags: list }));
    return;
  }
  res.writeHead(404); res.end();
});

(async () => {
  await new Promise(r => server.listen(0, '127.0.0.1', r));
  const base = `http://127.0.0.1:${server.address().port}`;
  const browser = await chromium.launch();
  const p = await browser.newPage({ viewport: { width: 1100, height: 760 } });
  const errors = [];
  p.on('pageerror', e => errors.push(e.message));
  p.on('console', m => { if (m.type() === 'error') errors.push(m.text()); });
  await p.goto(`${base}/plant_preview.html`);
  const text = () => p.textContent('#text');

  let t = await text();
  check(t.split('\n')[0] === 'Tank           18:45' && t.includes('Temp     18.3°C'), 'samples drawn as on the LCD');
  check(await p.getAttribute('#lcd', 'aria-label') === 'Screen home: Tank           18:45 / Level    72.5 % / Temp     18.3°C / Press   -0.04 bar',
        'the canvas is described for screen readers');
  if (shots) await p.screenshot({ path: path.join(shots, 'preview_home.png'), fullPage: true });

  await p.click('button[data-key="down"]');
  t = await text();
  check(t.startsWith('Pump  State  rpm   A'), 'the Down key: pumps');
  check(await p.getAttribute('#screens .chip[data-i="1"]', 'aria-current') === 'true', 'the screen list follows');
  await p.keyboard.press('ArrowDown');
  check((await text()).startsWith('Alarms      18:45:30'), 'the keyboard: ArrowDown to alarms');
  await p.keyboard.press('Escape');
  check((await text()).startsWith('Tank'), 'Escape is Back: home');
  check(await p.$eval('button[data-key="up"]', b => b.classList.contains('dead')), 'a key with nowhere to go is dimmed');

  await p.fill('input[aria-label="tank.level"]', '99.96');
  check((await text()).split('\n')[1] === 'Level   100.0 %     ', 'an edited sample: 99.96 -> 100.0');
  await p.fill('input[aria-label="tank.level"]', '123456');
  check((await text()).split('\n')[1] === 'Level   ##### %     ', 'too long: #####');

  await p.click('#m-live');
  await p.waitForFunction(() => document.getElementById('status').textContent.startsWith('Live'));
  t = await text();
  check(t.split('\n')[0] === 'Tank           07:05' && t.split('\n')[1] === 'Level    12.0 %     ' && t.includes('Temp       --\u00b0C'),
        'Live: the device\'s values (null shows as --)');
  check((await p.textContent('#status')).includes('Not on the device: alarm.high'), 'Live: a tag the device lacks is named');
  check(requests[0] === 'sys.time,tank.level,tank.temp,line.pressure,pump1.run,pump1.speed,pump1.amps,pump2.run,pump2.speed,pump2.amps,alarm.count,alarm.high',
        'one request for every tag of the HMI');
  await p.click('#screens .chip[data-i="2"]');
  t = await text();
  check(t.split('\n')[2] === 'High level  --      ', 'the missing tag shows --');
  const before = requests.length;
  await p.waitForTimeout(1300);
  check(requests.length - before >= 2, 'polled every refresh period (500 ms)');
  tags['tank.level'] = 50;
  await p.click('#screens .chip[data-i="0"]');
  await p.waitForFunction(() => document.getElementById('text').textContent.split('\n')[1].includes('50.0'));
  check(true, 'a value changed on the device shows up');
  await p.selectOption('#theme', 'Blue');
  if (shots) await p.screenshot({ path: path.join(shots, 'preview_live_blue.png'), fullPage: true });

  // A device that isn't there (a port nothing listens on); the browser
  // logs the failed fetch, which is expected here.
  const quiet = errors.length;
  const gone = http.createServer();
  await new Promise(r => gone.listen(0, '127.0.0.1', r));
  const gonePort = gone.address().port;
  await new Promise(r => gone.close(r));
  await p.fill('#base', `http://127.0.0.1:${gonePort}`);
  await p.dispatchEvent('#base', 'change');
  await p.waitForFunction(() => document.getElementById('status').textContent.startsWith('Can\'t read'));
  check((await p.getAttribute('#status', 'class')).includes('bad'), 'a device that can\'t be reached: said so');

  await p.click('#m-samples');
  const n = requests.length;
  await p.waitForTimeout(800);
  check(requests.length === n, 'back to samples: polling stops');

  await p.setViewportSize({ width: 390, height: 800 });
  const overflow = await p.evaluate(() => document.documentElement.scrollWidth > window.innerWidth);
  check(!overflow, 'phone width: no sideways scrolling');
  if (shots) await p.screenshot({ path: path.join(shots, 'preview_phone.png'), fullPage: true });

  errors.splice(quiet, errors.length - quiet, ...errors.slice(quiet).filter(e => !e.startsWith('Failed to load resource')));
  check(errors.length === 0, 'no errors in the page' + (errors.length ? ': ' + errors.join('; ') : ''));
  await browser.close();
  server.close();
  console.log(failures ? `FAILED (${failures} failed)` : 'all passed (0 failed)');
  process.exit(failures ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
