import test, { before, after } from 'node:test';
import assert from 'node:assert/strict';
import { writeFileSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { startMock, HOSTILE } from '../mock_server.mjs';
import { chromePath, launch } from './chrome.mjs';

const skip = chromePath ? false : 'Chrome is not installed (set CHROME_PATH)';
let chrome;
before(async () => { if (!skip) chrome = await launch(); });
after(async () => { await chrome?.close(); });

const run = (name, options, fn) => test(name, { skip, timeout: 60000 }, async () => {
  const mock = await startMock({ speed: 4, ...options });
  const page = await chrome.page(mock.url + (options.path ?? '/'), options.view);
  const control = (b) => fetch(mock.url + '/__mock', { method: 'POST', body: JSON.stringify(b) });
  const sent = (method, path) => mock.log.filter((r) => r.method === method && r.path === path);
  try {
    await fn({ mock, page, control, sent });
    assert.deepEqual(page.errors, []);
    assert.ok(page.requests.every((u) => u.startsWith(mock.url) || u.startsWith('data:') || u.startsWith(mock.url.replace('http', 'ws'))), page.requests.join());
    for (const r of mock.log) if (r.method !== 'GET') assert.equal(r.type, r.path === '/ota' ? 'application/octet-stream' : 'application/json', r.path);
  } finally { await page.close(); await mock.close(); }
});
const text = (sel) => `document.querySelector(${JSON.stringify(sel)}).textContent`;
const DESK = '/lights/08b61f0a1b2c/state';
const ready = (page) => page.until("document.querySelectorAll('.lamp').length === 3");
const slider = (page) => page.evaluate(`(()=>{const i=document.querySelector('.lamp input[type=range]');i.scrollIntoView({block:'center'});const r=i.getBoundingClientRect();return{x:r.x,y:r.y+r.height/2,w:r.width}})()`);

run('lights: power, presets, white, effect, fade', {}, async ({ page, sent }) => {
  await ready(page);
  const last = () => sent('POST', DESK).at(-1)?.body;
  const expect = async (body) => { for (let i = 0; i < 60 && JSON.stringify(last()) !== JSON.stringify(body); i++) await new Promise((r) => setTimeout(r, 25)); assert.deepEqual(last(), body); };
  await page.click('Turn off', '.lamp'); await expect({ on: false });
  await page.click('Turn on', '.lamp'); await expect({ on: true });
  await page.click('Rose', '.lamp'); await expect({ rgb: [255, 25, 100] });
  await page.click('White', '.lamp'); await expect({ white: true });
  const select = (n, v) => page.evaluate(`(()=>{const s=document.querySelectorAll('.lamp select')[${n}];s.value='${v}';s.dispatchEvent(new Event('change'))})()`);
  await select(0, 40); await expect({ effect: 40, effect_speed: 50 });
  await page.until(`${text('.lamp .wall p')}.includes('Blue gradual change')`);
  await select(1, 10); await page.click('Golden', '.lamp'); await expect({ rgb: [255, 150, 0], transition: 10 });
});

run('lights: only the controls a model has', { models: true }, async ({ page, sent }) => {
  await page.until("document.querySelectorAll('.lamp').length === 2 && document.querySelectorAll('.lamp select option').length === 21");
  const labels = (n) => page.evaluate(`[...document.querySelectorAll('.lamp:nth-of-type(${n}) fieldset label')].map(l=>l.firstChild.textContent)`);
  assert.deepEqual(await labels(1), ['Brightness', 'Colour', 'Colour strength', 'White, warm to cool', 'Effect', 'Effect speed']);
  assert.deepEqual(await labels(2), ['Brightness']);
  assert.equal(await page.evaluate("document.querySelectorAll('.lamp:nth-of-type(2) .sw, .lamp:nth-of-type(2) details').length"), 0);
  await page.evaluate("(()=>{const i=document.querySelectorAll('.lamp input[type=range]')[3];i.value=5000;i.dispatchEvent(new Event('input'));i.dispatchEvent(new Event('change'))})()");
  for (let i = 0; i < 60 && !sent('POST', '/lights/08b61f0a1b35/state').length; i++) await new Promise((r) => setTimeout(r, 25));
  assert.deepEqual(sent('POST', '/lights/08b61f0a1b35/state').at(-1).body, { color_temp: 5000 });
  await page.until(`${text('.lamp .wall p')} === 'On, white'`);
});

run('sliders: throttled, final value sent, not moved by incoming updates', {}, async ({ page, control, sent }) => {
  await ready(page);
  const { x, y, w } = await slider(page), value = "document.querySelector('.lamp input[type=range]').value";
  const start = Date.now();
  await page.mouse('mousePressed', x + w * 0.9, y);
  for (let i = 0; i < 40; i++) {
    await page.mouse('mouseMoved', x + w * (0.9 - i * 0.015), y);
    if (i % 8 === 0) await control({ light: { id: '08b61f0a1b2c', state: { brightness: 3 } } });
    await new Promise((r) => setTimeout(r, 25));
  }
  // Hold still for longer than the grace period while the bridge reports something else.
  await control({ light: { id: '08b61f0a1b2c', rssi: -79, state: { brightness: 3 } } });
  await page.until(`${text('.lamp .wall')}.includes('Fair')`);
  await new Promise((r) => setTimeout(r, 1500));
  const held = Number(await page.evaluate(value));
  assert.ok(held > 60 && held < 110, `slider moved to ${held}`);
  await page.mouse('mouseReleased', x + w * 0.315, y);
  await new Promise((r) => setTimeout(r, 600));
  const requests = sent('POST', DESK), final = Number(await page.evaluate(value));
  assert.equal(requests.at(-1).body.brightness, final);
  const most = Math.ceil((requests.at(-1).at - start) / 125) + 1;
  assert.ok(requests.length > 3 && requests.length <= most, `${requests.length} requests, at most ${most}`);
  for (let i = 1; i < requests.length; i++) assert.ok(requests[i].at - requests[i - 1].at > 90);
  // Once released, the bridge is in charge again.
  await new Promise((r) => setTimeout(r, 1400));
  await control({ light: { id: '08b61f0a1b2c', state: { brightness: 200 } } });
  await page.until(`${value} === '200'`);
});

run('sliders: with a fade, only the final value is sent', {}, async ({ page, sent }) => {
  await ready(page);
  await page.evaluate("(()=>{const s=document.querySelectorAll('.lamp select')[1];s.value='30';s.dispatchEvent(new Event('change'))})()");
  const { x, y, w } = await slider(page);
  await page.mouse('mousePressed', x + w * 0.9, y);
  for (let i = 0; i < 20; i++) { await page.mouse('mouseMoved', x + w * (0.9 - i * 0.02), y); await new Promise((r) => setTimeout(r, 20)); }
  assert.equal(sent('POST', DESK).length, 0);
  await page.mouse('mouseReleased', x + w * 0.52, y);
  await new Promise((r) => setTimeout(r, 400));
  assert.equal(sent('POST', DESK).length, 1);
  assert.equal(sent('POST', DESK)[0].body.transition, 30);
});

run('lights: rename, remove with confirmation, error message', {}, async ({ page, control, sent }) => {
  await ready(page);
  await page.click('Rename', '.lamp'); await page.type('Reading corner'); await page.click('Save name', '.lamp');
  await page.until(`${text('.lamp h2')} === 'Reading corner'`);
  await page.click('Remove', '.lamp'); await page.click('Cancel', '.lamp');
  assert.equal(sent('DELETE', '/lights/08b61f0a1b2c').length, 0);
  await control({ fail: { path: '/state', http: 503, code: 'offline' } });
  await page.click('Coral', '.lamp');
  await page.until(`${text('.lamp .note')}.includes('out of reach')`);
  await control({ fail: null });
  await page.click('Remove', '.lamp'); await page.click('Remove light', '.lamp');
  await page.until("document.querySelectorAll('.lamp').length === 2");
  assert.equal(sent('DELETE', '/lights/08b61f0a1b2c').length, 1);
});

run('add: scan, sorting, unsupported, blink and add', { path: '/#add' }, async ({ page, sent }) => {
  await page.click('Search for lights');
  await page.until("document.querySelectorAll('#found li').length === 5 && !document.getElementById('scan').disabled");
  const rows = await page.evaluate("[...document.querySelectorAll('#found li')].map(l=>({t:l.innerText,b:[...l.querySelectorAll('button')].filter(b=>b.offsetParent).map(b=>b.textContent)}))");
  assert.deepEqual(rows.map((r) => r.b), [['Blink'], ['Blink', 'Add'], [], ['Blink', 'Add'], []]);
  assert.match(rows[2].t, /Not supported/);
  assert.match(rows[3].t, /Untested model/);
  assert.ok(rows.filter((r) => r.t.includes('Untested')).length === 1);
  await page.click('Blink', '#found li:nth-child(2)');
  for (const s of ['Connecting', 'Blinking now', 'Finished']) await page.until(`${text('#found li:nth-child(2) .note')}.includes('${s}')`);
  await page.click('Add', '#found li:nth-child(2)'); await page.type('Hallway'); await page.click('Add light');
  await page.until("document.querySelectorAll('.lamp').length === 4");
  assert.deepEqual(sent('POST', '/lights')[0].body, { address: '08:B6:1F:44:55:66', name: 'Hallway' });
});

run('setup: opens on Wi-Fi in ap mode, reports a wrong password, then connects', { mode: 'ap', empty: true }, async ({ page, sent }) => {
  await page.until("!document.getElementById('v-wifi').hidden && document.querySelectorAll('#nets li').length === 4");
  assert.equal(await page.evaluate(text('#wifiTitle')), 'Set up your bridge');
  await page.click('Use the lights without Wi-Fi');
  await page.until("!document.getElementById('v-lights').hidden");
  await page.click('Wi-Fi', 'nav');
  await page.until("(()=>{const b=document.querySelector('#nets button');if(!b.offsetParent)return false;b.click();return true})()");
  await page.type('wrongpass');
  await page.evaluate("document.getElementById('wfShow').click()");
  assert.equal(await page.evaluate("document.getElementById('wfPass').type"), 'text');
  await page.click('Connect');
  await page.until(`${text('#wfError')}.includes('refused that password')`);
  await page.evaluate("document.getElementById('wfPass').select()"); await page.type('correct horse');
  await page.click('Connect');
  await page.until("!document.getElementById('wifidone').hidden");
  const done = await page.evaluate("document.getElementById('wifidone').innerText");
  for (const s of ['Connected to Home', 'http://ble-dumblight-bridge-a1b2c3.local', 'http://192.168.1.50', 'Home Assistant']) assert.ok(done.includes(s), s);
  assert.deepEqual(sent('POST', '/wifi').at(-1).body, { ssid: 'Home', password: 'correct horse' });
  assert.equal(await page.evaluate("document.getElementById('wfPass').value"), '');
});

run('setup: hidden network, not found and timeout', { mode: 'ap', empty: true }, async ({ page }) => {
  await page.click('Enter a hidden network'); await page.type('Nowhere');
  await page.evaluate("document.getElementById('wfPass').focus()"); await page.type('whatever1');
  await page.click('Connect');
  await page.until(`${text('#wfError')}.includes('could not find')`);
  await page.click('Back to networks');
  await page.until("(()=>{const b=[...document.querySelectorAll('#nets button')].find(b=>b.textContent.includes('Slow'));if(!b)return false;b.click();return true})()");
  await page.type('whatever1'); await page.click('Connect');
  await page.until(`${text('#wfError')}.includes('did not answer')`);
});

run('hostile names stay text', { mode: 'ap', hostile: true }, async ({ page }) => {
  await page.until("document.querySelectorAll('#nets li').length === 4");
  const shown = HOSTILE.replace('\u202e', '\ufffd');
  assert.ok((await page.evaluate(text('#nets'))).includes(shown));
  await page.evaluate("[...document.querySelectorAll('#nets button')].find(b=>b.textContent.includes('onerror')).click()");
  assert.equal(await page.evaluate(text('#wfTitle')), shown);
  await page.type('whatever1'); await page.click('Connect');
  await page.until("!document.getElementById('wifidone').hidden", 15000);
  assert.ok((await page.evaluate(text('#wdJoin'))).includes(shown));
  await page.click('Lights', 'nav');
  assert.equal(await page.evaluate(text('.lamp h2')), shown);
  await page.click('Remove', '.lamp');
  assert.ok((await page.evaluate(text('.lamp .ask'))).includes(shown));
  await page.click('Add a light', 'nav'); await page.click('Search for lights');
  await page.until(`${text('#found')}.includes('onerror')`);
  assert.equal(await page.evaluate("document.querySelectorAll('img').length"), 0);
});

run('falls back to polling without a WebSocket, shows disconnected, recovers', { ws: false }, async ({ page, control }) => {
  await ready(page);
  await page.until(`${text('#linkText')}.includes('slower updates')`);
  await control({ light: { id: '08b61f0a1b2c', name: 'Renamed elsewhere' } });
  await page.until(`${text('.lamp h2')} === 'Renamed elsewhere'`);
  await control({ dead: true });
  await page.until("!document.getElementById('down').hidden && document.querySelector('.lamp fieldset').disabled");
  await control({ dead: false, ws: true });
  await page.until(`${text('#linkText')} === 'Live' && document.getElementById('down').hidden`, 25000);
});

run('device: Alexa switch', { path: '/#device' }, async ({ page, sent, control }) => {
  const on = "document.getElementById('hue').checked", click = "document.getElementById('hue').click()";
  await page.until("document.getElementById('name').value !== ''");
  assert.equal(await page.evaluate(on), false);
  await page.evaluate(click);
  await page.until(`${text('#toast')}.includes('can now find')`);
  assert.deepEqual(sent('PATCH', '/info')[0].body, { hue_emulation: true });
  assert.equal(await page.evaluate(on), true);
  await control({ fail: { path: '/info', http: 500, code: 'internal' } });
  await page.evaluate(click);
  await page.until(on + " && !document.getElementById('hue').disabled"); // a failed change is taken back
});

run('device: rename, restart, factory reset and firmware upload', { path: '/#device' }, async ({ page, sent, mock }) => {
  await page.until("document.getElementById('name').value === 'BLE Dumblight Bridge'");
  await page.evaluate("document.getElementById('name').select()"); await page.type('Attic'); await page.click('Save name');
  await page.until(`${text('#bridge')} === 'Attic'`);
  await page.click('Factory reset'); await page.click('Cancel', '#v-device');
  assert.equal(sent('POST', '/factory_reset').length, 0);

  const dir = mkdtempSync(join(tmpdir(), 'sunset-ota-'));
  try {
    const { root } = await page.s('DOM.getDocument'), { nodeId } = await page.s('DOM.querySelector', { nodeId: root.nodeId, selector: '#otaFile' });
    const upload = async (first) => {
      const file = join(dir, `fw-${first}.bin`); writeFileSync(file, Buffer.alloc(300000, first));
      await page.s('DOM.setFileInputFiles', { nodeId, files: [file] }); await page.click('Upload and restart');
    };
    await upload(0x20);
    await page.until(`${text('#otaText')}.includes('not ESP32 firmware')`);
    assert.equal(sent('POST', '/ota').length, 0);
    await new Promise((r) => setTimeout(r, 1100));
    await upload(0xe9);
    await page.until(`${text('#otaText')}.includes('Firmware installed')`);
    assert.equal(sent('POST', '/ota')[0].body, 300000);
    await page.until(`${text('#otaText')}.includes('is back')`, 25000);
  } finally { rmSync(dir, { recursive: true, force: true }); }

  await page.click('Restart bridge'); await page.click('Restart bridge', '.ask');
  await page.until(`${text('#devText')}.includes('Restarting')`);
  await page.until(`${text('#linkText')} === 'Disconnected'`);
  mock.cfg.dead = false;
});

for (const width of [320, 390, 1200]) {
  run(`no sideways scrolling at ${width}px`, { view: { width, height: 800 }, hostile: true }, async ({ page }) => {
    await ready(page);
    for (const v of ['Lights', 'Add a light', 'Wi-Fi', 'Device']) {
      await page.click(v, 'nav');
      assert.ok(await page.evaluate('document.documentElement.scrollWidth <= innerWidth'), v);
    }
  });
}
