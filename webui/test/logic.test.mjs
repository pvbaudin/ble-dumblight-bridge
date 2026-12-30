import test from 'node:test';
import assert from 'node:assert/strict';
import vm from 'node:vm';
import { gzipSync } from 'node:zlib';
import { readFileSync } from 'node:fs';

const html = readFileSync(new URL('../index.html', import.meta.url), 'utf8');
const source = html.match(/<script id="logic">([\s\S]*?)<\/script>/)[1];
const names = [...source.matchAll(/^(?:const|function) ?(\w+)/gm)].map((m) => m[1]);
const L = vm.runInNewContext(`${source};({${names}})`, { TextEncoder, setTimeout, Date });
const plain = (v) => JSON.parse(JSON.stringify(v));

test('stays within the size budget', () => {
  const raw = Buffer.byteLength(html), gz = gzipSync(html, { level: 9 }).length;
  assert.ok(raw < 44 * 1024, `raw size is ${raw}`);
  assert.ok(gz < 16 * 1024, `gzipped size is ${gz}`);
});

test('references nothing outside the bridge', () => {
  assert.deepEqual(html.match(/(?:https?:|wss?:)?\/\/[a-z0-9][\w-]*\.[\w.-]+/gi), null);
  const refs = [...html.matchAll(/\b(?:src|href|action)\s*=\s*"([^"]*)"/gi)].map((m) => m[1]);
  assert.ok(refs.every((u) => u.startsWith('#') || u === 'data:,'), refs.join());
  assert.doesNotMatch(html, /@import|url\(/i);
});

test('never parses strings as HTML', () => {
  assert.doesNotMatch(html, /innerHTML|outerHTML|insertAdjacentHTML|document\.write|\beval\(|new Function|createContextualFragment/);
});

test('every id used by a script exists', () => {
  const ids = new Set([...html.matchAll(/\bid="([^"]+)"/g)].map((m) => m[1]));
  const used = [...html.matchAll(/\$\.(\w+)/g), ...html.matchAll(/\b(?:text|show)\('(\w+)'/g)].map((m) => m[1]);
  assert.deepEqual(used.filter((u) => !ids.has(u) && u !== 'wifi'), []);
});

test('colour conversion', () => {
  assert.deepEqual(plain(L.hsToRgb(0, 100)), [255, 0, 0]);
  assert.deepEqual(plain(L.hsToRgb(120, 100)), [0, 255, 0]);
  assert.deepEqual(plain(L.hsToRgb(240, 100)), [0, 0, 255]);
  assert.deepEqual(plain(L.hsToRgb(77, 0)), [255, 255, 255]);
  for (let h = 0; h < 360; h += 7) for (const s of [30, 65, 100]) {
    const rgb = L.hsToRgb(h, s);
    assert.equal(Math.max(...rgb), 255);
    assert.ok(L.near(L.hsToRgb(...L.rgbToHs(rgb)), rgb, 3), `${h} ${s}`);
  }
});

test('names: validation by bytes, and hidden characters made visible', () => {
  assert.equal(L.nameError('Desk'), '');
  assert.ok(L.nameError('  '));
  assert.equal(L.nameError('é'.repeat(16)), '');
  assert.ok(L.nameError('é'.repeat(17)));
  assert.equal(L.clean('a\u202eb\u0000c'), 'a\ufffdb\ufffdc');
  assert.equal(L.clean(null), '');
  assert.equal(L.freeName(['Sunset lamp', 'Sunset lamp 2']), 'Sunset lamp 3');
  assert.equal(L.freeName(['Light'], 'Light'), 'Light 2');
});

test('Wi-Fi password rules', () => {
  assert.ok(L.passwordError('', true));
  assert.equal(L.passwordError('', false), '');
  assert.ok(L.passwordError('short', true));
  assert.equal(L.passwordError('longenough', true), '');
  assert.ok(L.passwordError('x'.repeat(65), true));
});

test('Wi-Fi outcome ignores the previous network', () => {
  assert.equal(L.wifiOutcome({ connected: true, ssid: 'Old', last_error: '' }, 'New'), 'connecting');
  assert.equal(L.wifiOutcome({ connected: true, ssid: 'New', last_error: '' }, 'New'), 'connected');
  assert.equal(L.wifiOutcome({ connected: false, ssid: '', last_error: 'auth' }, 'New'), 'auth');
  const messages = ['auth', 'not_found', 'timeout', 'other'].map(L.wifiError);
  assert.equal(new Set(messages).size, 4);
});

test('merging requests keeps modes exclusive', () => {
  assert.deepEqual(plain(L.mergePatch({ rgb: [1, 2, 3], brightness: 9 }, { white: true })), { brightness: 9, white: true });
  assert.deepEqual(plain(L.mergePatch({ rgb: [1, 2, 3] }, { color_temp: 3000 })), { color_temp: 3000 });
  assert.deepEqual(plain(L.mergePatch({ on: false }, { brightness: 5 })), { brightness: 5 });
  assert.deepEqual(plain(L.mergePatch({ brightness: 5, transition: 3 }, { on: false })), { brightness: 5, on: false });
});

test('optimistic state', () => {
  const s = { on: false, mode: 'rgb', brightness: 10, rgb: [255, 0, 0], effect: null, effect_speed: 50 };
  assert.deepEqual(plain(L.applyPatch(s, { white: true })), { ...s, on: true, mode: 'white' });
  assert.deepEqual(plain(L.applyPatch({ ...s, color_temp: 3000 }, { white: true })), { ...s, on: true, mode: 'color_temp', color_temp: 3000 });
  assert.deepEqual(plain(L.applyPatch(s, { color_temp: 5000 })), { ...s, on: true, mode: 'color_temp', color_temp: 5000 });
  assert.deepEqual(plain(L.applyPatch(s, { effect: 40 })), { ...s, on: true, mode: 'effect', effect: 40 });
  assert.equal(L.applyPatch(s, { on: false }).on, false);
});

function fakeClock() {
  let t = 0; const jobs = [];
  return {
    now: () => t, later: (fn, ms) => jobs.push({ at: t + ms, fn }),
    async advance(ms) {
      for (const end = t + ms; t < end; t++) {
        for (const j of jobs.filter((j) => j.at <= t)) { jobs.splice(jobs.indexOf(j), 1); j.fn(); }
        await new Promise((r) => setImmediate(r));
      }
    },
  };
}

test('sender: about 8 requests a second, and the final value always goes out', async () => {
  const clock = fakeClock(), sent = [];
  const s = L.createSender((p) => { sent.push([clock.now(), p.brightness]); }, clock);
  for (let i = 1; i <= 100; i++) { s.push({ brightness: i }); await clock.advance(10); }
  await clock.advance(300);
  assert.ok(sent.length >= 7 && sent.length <= 10, `sent ${sent.length}`);
  for (let i = 1; i < sent.length; i++) assert.ok(sent[i][0] - sent[i - 1][0] >= 125);
  assert.equal(sent.at(-1)[1], 100);
  assert.equal(s.active(), false);
});

test('sender: one request in flight, and it survives failures', async () => {
  const clock = fakeClock(), sent = []; let release;
  const s = L.createSender((p) => { sent.push(p.brightness); return new Promise((_, no) => { release = no; }); }, clock);
  s.push({ brightness: 1 }); await clock.advance(5);
  s.push({ brightness: 2 }); s.push({ brightness: 3 }); await clock.advance(500);
  assert.deepEqual(sent, [1]);
  release(new Error('offline')); await clock.advance(5);
  assert.deepEqual(sent, [1, 3]);
});

test('hold: incoming state waits during a drag and shortly after', () => {
  let t = 0; const h = L.createHold({ ms: 100, now: () => t });
  assert.equal(h.held(), false);
  h.drag(true); t = 5000; assert.equal(h.held(), true);
  h.drag(false); assert.equal(h.held(), true);
  t = 5100; assert.equal(h.held(), false);
});

test('small helpers', () => {
  assert.deepEqual([-40, -65, -75, -95, 0].map((r) => L.signal(r).bars), [4, 3, 2, 1, 0]);
  assert.equal(L.duration(59), '59 s');
  assert.equal(L.duration(3700), '1 h 1 min');
  assert.equal(L.duration(90000), '1 d 1 h');
  assert.equal(L.backoff(0), 1000); assert.equal(L.backoff(9), 15000);
  assert.equal(L.key('08:B6:1F:0A:1B:2C'), '08b61f0a1b2c');
  assert.deepEqual(plain(L.sortDevices([{ rssi: -80 }, { rssi: -40 }])), [{ rssi: -40 }, { rssi: -80 }]);
});
