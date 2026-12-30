// Dependency-free mock of the bridge API in docs/API.md, for developing and testing index.html.
//   node mock_server.mjs [--port 8080] [--mode ap|sta] [--empty] [--hostile] [--no-ws] [--models]
// It listens on 127.0.0.1 only. See README.md for the failure switches.
import http from 'node:http';
import { createHash } from 'node:crypto';
import { readFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';

const PAGE = new URL('./index.html', import.meta.url);
const EFFECTS = ['Seven color cross fade', 'Red gradual change', 'Green gradual change', 'Blue gradual change',
  'Yellow gradual change', 'Cyan gradual change', 'Purple gradual change', 'White gradual change',
  'Red green cross fade', 'Red blue cross fade', 'Green blue cross fade', 'Seven color strobe flash',
  'Red strobe flash', 'Green strobe flash', 'Blue strobe flash', 'Yellow strobe flash', 'Cyan strobe flash',
  'Purple strobe flash', 'White strobe flash', 'Seven color jumping change'].map((name, i) => ({ id: 37 + i, name }));
export const HOSTILE = '<img src=x onerror=alert(1)>\u202e';
const idOf = (a) => a.replaceAll(':', '').toLowerCase();
const err = (http, code, message) => Object.assign(new Error(message), { http, code });
const isInt = (v, lo, hi) => Number.isInteger(v) && v >= lo && v <= hi;

function light(address, name, state, extra = {}) {
  return {
    id: idOf(address), address, name, model: 'Ctrl_Mini_RGBW', product_id: 39, firmware: '14.01', ble_version: 5,
    tested: true, modes: ['rgb', 'white', 'effect'], fades: true,
    connected: true, rssi: -48,
    state: { on: true, mode: 'rgb', brightness: 255, rgb: [255, 80, 0], effect: null, effect_speed: 50, ...state }, ...extra,
  };
}

export async function startMock({ port = 0, mode = 'sta', empty = false, hostile = false, ws = true, speed = 1, models = false } = {}) {
  const started = Date.now();
  // Switches that tests and developers can change through POST /__mock.
  const cfg = { ws, latency: 0, fail: null, dead: false };
  const log = [];
  const sockets = new Set();
  const timers = new Set();
  const later = (fn, ms) => { const t = setTimeout(() => { timers.delete(t); fn(); }, ms / speed); timers.add(t); };

  let name = 'BLE Dumblight Bridge', bootedAt = started, scanning = false, found = [], identifying = false, lastError = '', hue = false;
  let wifi = mode === 'ap' ? { mode: 'ap', connected: false, ssid: '', ip: '', rssi: 0 }
    : { mode: 'sta', connected: true, ssid: 'Home', ip: '192.168.1.50', rssi: -52 };
  let lights = empty ? [] : [
    light('08:B6:1F:0A:1B:2C', 'Desk sunset'),
    light('08:B6:1F:0A:1B:2D', 'Living room wall', { mode: 'white', brightness: 140 }, { rssi: -71 }),
    light('08:B6:1F:0A:1B:2E', 'Bedroom', { on: false, rgb: [255, 25, 100] }, { connected: false, rssi: 0 }),
  ];
  if (models) { // other kinds of light
    lights = [
      light('08:B6:1F:0A:1B:35', 'Bulb', { mode: 'color_temp', color_temp: 2700 }, { model: 'Ctrl_RGBCW_Both', product_id: 53, tested: false, modes: ['rgb', 'color_temp', 'effect'], fades: false }),
      light('08:B6:1F:0A:1B:41', 'Dimmer', { mode: 'brightness', rgb: [255, 0, 0] }, { model: 'Ctrl_Dim', product_id: 65, tested: false, modes: [], fades: false }),
    ];
  }
  if (hostile && lights.length) lights[0].name = HOSTILE;
  const nearby = [
    { address: '08:B6:1F:0A:1B:2C', name: 'LEDnetWF02002728ABCD', rssi: -48, product_id: 39 },
    { address: '08:B6:1F:44:55:66', name: 'LEDnetWF020027445566', rssi: -57, product_id: 39 },
    { address: '08:B6:1F:77:88:99', name: hostile ? HOSTILE : 'LEDnetWF020027778899', rssi: -74, product_id: 53, model: 'Ctrl_RGBCW_Both', tested: false },
    { address: 'E4:98:BB:01:02:03', name: 'LEDnetWF020097010203', rssi: -66, product_id: 151, model: '', supported: false },
    { address: 'C0:11:22:33:44:55', name: '', rssi: -88, product_id: null, model: '', ble_version: null, supported: false },
  ].map((d) => ({ model: 'Ctrl_Mini_RGBW', ble_version: 5, supported: true, tested: d.supported !== false, ...d, id: idOf(d.address) }));
  const networks = [
    { ssid: 'Home', rssi: -52, secure: true }, { ssid: 'Slow network', rssi: -80, secure: true },
    { ssid: 'Cafe guest', rssi: -67, secure: false },
    { ssid: hostile ? HOSTILE : 'Neighbour with a long name 2.4G', rssi: -73, secure: true },
  ];

  const info = () => ({
    id: 'a0a3b3a1b2c3', name, version: '0.2.0', api: 1, hostname: 'ble-dumblight-bridge-a1b2c3', max_lights: 4, hue_emulation: hue,
    uptime: Math.floor((Date.now() - bootedAt) / 1000), free_heap: 121344, min_free_heap: 90112, reset_reason: 'poweron', wifi,
  });
  const discovered = () => found.map((d) => ({ ...d, added: lights.some((l) => l.id === d.id) })).sort((a, b) => b.rssi - a.rssi);
  const scanState = () => ({ scanning, devices: discovered() });

  // WebSocket: server to client text frames, written by hand.
  function frame(text, opcode = 1) {
    const body = Buffer.from(text);
    let head;
    if (body.length < 126) head = Buffer.from([0x80 | opcode, body.length]);
    else if (body.length < 65536) { head = Buffer.alloc(4); head[0] = 0x80 | opcode; head[1] = 126; head.writeUInt16BE(body.length, 2); }
    else { head = Buffer.alloc(10); head[0] = 0x80 | opcode; head[1] = 127; head.writeBigUInt64BE(BigInt(body.length), 2); }
    return Buffer.concat([head, body]);
  }
  const emit = (type, payload) => { for (const s of sockets) s.write(frame(JSON.stringify({ type, ...payload }))); };
  let lightsQueued = false;
  const lightsChanged = () => {
    if (lightsQueued) return;
    lightsQueued = true;
    later(() => { lightsQueued = false; emit('lights', { lights }); }, 100);
  };
  const dropSockets = () => { for (const s of sockets) s.destroy(); sockets.clear(); };
  const heartbeat = setInterval(() => emit('info', { info: info() }), 30000);
  function reboot() {
    cfg.dead = true; later(dropSockets, 200);
    later(() => { cfg.dead = false; bootedAt = Date.now(); }, 4000);
  }

  function setState(l, b) {
    const known = ['on', 'brightness', 'rgb', 'white', 'effect', 'effect_speed', 'color_temp', 'transition'].filter((k) => k in b);
    if (!known.length) throw err(400, 'bad_request', 'No known field');
    const bad = (k) => { throw err(400, 'bad_request', `Invalid ${k}`); };
    if ('on' in b && typeof b.on !== 'boolean') bad('on');
    if ('brightness' in b && !isInt(b.brightness, 1, 255)) bad('brightness');
    if ('rgb' in b && !(Array.isArray(b.rgb) && b.rgb.length === 3 && b.rgb.every((v) => isInt(v, 0, 255)))) bad('rgb');
    if ('white' in b && b.white !== true) bad('white');
    if ('color_temp' in b && !isInt(b.color_temp, 2700, 6500)) bad('color_temp');
    if ('effect' in b && !isInt(b.effect, 37, 56)) bad('effect');
    if ('effect_speed' in b && !isInt(b.effect_speed, 0, 100)) bad('effect_speed');
    if ('transition' in b && !(typeof b.transition === 'number' && b.transition >= 0 && b.transition <= 600)) bad('transition');
    if (['rgb', 'white', 'color_temp', 'effect'].filter((k) => k in b).length > 1) throw err(400, 'bad_request', 'The modes exclude each other');
    for (const k of ['rgb', 'color_temp', 'effect']) if (k in b && !l.modes.includes(k)) throw err(400, 'bad_request', `This light has no ${k}`);
    if (b.white && !l.modes.includes('white') && !l.modes.includes('color_temp')) throw err(400, 'bad_request', 'This light has no white');
    if (!l.connected) throw err(503, 'offline', 'The light is not connected');
    const s = l.state;
    s.on = b.on !== false;
    if ('brightness' in b) s.brightness = b.brightness;
    if ('effect_speed' in b) s.effect_speed = b.effect_speed;
    if (b.rgb) { const m = Math.max(...b.rgb); Object.assign(s, { mode: 'rgb', effect: null, rgb: m ? b.rgb.map((v) => Math.round(v * 255 / m)) : s.rgb }); }
    if (b.white) Object.assign(s, { mode: l.modes.includes('color_temp') ? 'color_temp' : 'white', effect: null });
    if ('color_temp' in b) Object.assign(s, { mode: 'color_temp', effect: null, color_temp: b.color_temp });
    if ('effect' in b) Object.assign(s, { mode: 'effect', effect: b.effect });
    lightsChanged();
  }
  function validName(v) {
    if (typeof v !== 'string' || !v || Buffer.byteLength(v) > 32) throw err(400, 'bad_request', 'Invalid name');
    return v;
  }
  const findLight = (id) => lights.find((l) => l.id === id) ?? (() => { throw err(404, 'not_found', 'Unknown light'); })();

  async function api(method, path, b) {
    const route = `${method} ${path}`;
    const m = path.match(/^\/lights\/([0-9a-f]{12})(\/state|\/effects)?$/);
    if (m) {
      const l = findLight(m[1]);
      if (method === 'GET' && m[2] === '/effects') return [200, { effects: l.modes.includes('effect') ? EFFECTS : [] }];
      if (method === 'POST' && m[2] === '/state') { setState(l, b); return [202, l]; }
      if (m[2]) throw err(404, 'not_found', 'No such route');
      if (method === 'GET') return [200, l];
      if (method === 'PATCH') { l.name = validName(b.name); lightsChanged(); return [200, l]; }
      if (method === 'DELETE') { lights = lights.filter((x) => x !== l); lightsChanged(); return [204]; }
    }
    switch (route) {
      case 'GET /info': return [200, info()];
      case 'PATCH /info':
        if ('hue_emulation' in b && typeof b.hue_emulation !== 'boolean') throw err(400, 'bad_request', 'Invalid hue_emulation');
        if ('name' in b || !('hue_emulation' in b)) name = validName(b.name);
        hue = b.hue_emulation ?? hue; emit('info', { info: info() }); return [200, info()];
      case 'GET /effects': return [200, { effects: EFFECTS }];
      case 'GET /lights': return [200, { lights }];
      case 'POST /lights': {
        const d = nearby.find((x) => x.address === b.address);
        if (!d) throw err(404, 'not_found', 'Unknown device');
        if (!d.supported) throw err(422, 'unsupported', 'Not supported');
        if (lights.some((l) => l.id === d.id)) throw err(409, 'exists', 'Already added');
        if (lights.length >= 4) throw err(409, 'full', 'No free slot');
        const l = light(d.address, validName(b.name ?? d.name), {}, { connected: false, state: null, rssi: 0 });
        lights.push(l); lightsChanged();
        later(() => { Object.assign(l, light(d.address, l.name, {}, { rssi: d.rssi })); lightsChanged(); }, 1500);
        return [201, l];
      }
      case 'POST /scan': {
        const secs = b.duration ?? 10;
        if (!isInt(secs, 3, 30)) throw err(400, 'bad_request', 'Invalid duration');
        if (scanning) throw err(409, 'busy', 'Already scanning');
        scanning = true; found = [];
        const order = [2, 0, 4, 1, 3];
        order.forEach((n, i) => later(() => { if (scanning) { found.push(nearby[n]); emit('scan', scanState()); } }, 700 * (i + 1)));
        later(() => { scanning = false; emit('scan', scanState()); }, Math.min(secs, 6) * 1000);
        return [202, { scanning: true }];
      }
      case 'GET /scan': return [200, scanState()];
      case 'POST /identify': {
        const known = [...nearby, ...lights].find((x) => x.address === b.address);
        if (!known) throw err(404, 'not_found', 'Unknown device');
        if (known.supported === false) throw err(422, 'unsupported', 'Not supported');
        if (identifying) throw err(409, 'busy', 'Already blinking a light');
        identifying = true;
        const say = (status) => emit('identify', { address: b.address, status });
        say('connecting');
        const gone = lights.some((l) => l.address === b.address && !l.connected);
        later(() => { if (gone) { identifying = false; say('failed'); } else say('blinking'); }, 1200);
        if (!gone) later(() => { identifying = false; say('done'); }, 5200);
        return [202, { status: 'started' }];
      }
      case 'GET /wifi': return [200, { ...wifi, last_error: lastError }];
      case 'GET /wifi/scan': await new Promise((r) => later(r, 2000)); return [200, { networks }];
      case 'POST /wifi': {
        if (typeof b.ssid !== 'string' || !b.ssid || Buffer.byteLength(b.ssid) > 32) throw err(400, 'bad_request', 'Invalid ssid');
        lastError = '';
        const before = wifi;
        wifi = { mode: 'apsta', connected: false, ssid: '', ip: '', rssi: 0 };
        const net = networks.find((n) => n.ssid === b.ssid);
        const outcome = b.ssid === 'Slow network' ? 'timeout' : !net && b.ssid !== 'Hidden' ? 'not_found' : b.password === 'wrongpass' ? 'auth' : '';
        later(() => {
          if (outcome) { lastError = outcome; wifi = before; }
          else wifi = { mode: 'apsta', connected: true, ssid: b.ssid, ip: '192.168.1.50', rssi: net?.rssi ?? -60 };
          emit('info', { info: info() });
          if (!outcome) later(() => { wifi = { ...wifi, mode: 'sta' }; emit('info', { info: info() }); }, 60000);
        }, outcome === 'timeout' ? 6000 : 2500);
        return [202, { status: 'connecting' }];
      }
      case 'DELETE /wifi': wifi = { mode: 'ap', connected: false, ssid: '', ip: '', rssi: 0 }; emit('info', { info: info() }); return [202, {}];
      case 'POST /reboot': reboot(); return [202, { status: 'rebooting' }];
      case 'POST /factory_reset':
        if (b.confirm !== true) throw err(400, 'bad_request', 'confirm must be true');
        lights = []; hue = false; name = 'BLE Dumblight Bridge'; wifi = { mode: 'ap', connected: false, ssid: '', ip: '', rssi: 0 }; reboot();
        return [202, { status: 'rebooting' }];
    }
    throw err(404, 'not_found', 'No such route');
  }

  const server = http.createServer(async (req, res) => {
    const path = new URL(req.url, 'http://mock').pathname;
    const send = (status, body) => {
      res.writeHead(status, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' });
      res.end(body === undefined || status === 204 ? undefined : JSON.stringify(body));
    };
    try {
      const chunks = [];
      for await (const c of req) chunks.push(c);
      const raw = Buffer.concat(chunks);
      const type = (req.headers['content-type'] ?? '').split(';')[0];
      if (path === '/__mock') {
        if (req.method === 'GET') return send(200, { cfg, log });
        const { drop, light: patch, ...rest } = JSON.parse(raw);
        Object.assign(cfg, rest);
        if (drop) dropSockets();
        if (patch) { const l = findLight(patch.id), { state, ...top } = patch; Object.assign(l, top); if (state) Object.assign(l.state, state); lightsChanged(); }
        return send(200, cfg);
      }
      if (cfg.dead) return req.socket.destroy();
      if (!path.startsWith('/api/')) {
        // Like a captive portal: every other path gets the page.
        res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
        return res.end(await readFile(PAGE));
      }
      const route = path.slice(4), ota = route === '/ota';
      let body;
      try { body = ota ? undefined : raw.length ? JSON.parse(raw) : {}; } catch { throw err(400, 'bad_request', 'Malformed JSON'); }
      log.push({ at: Date.now(), method: req.method, path: route, type, body: ota ? raw.length : body });
      if (cfg.latency) await new Promise((r) => setTimeout(r, cfg.latency));
      if (req.method !== 'GET' && type !== (ota ? 'application/octet-stream' : 'application/json')) throw err(415, 'content_type', 'Wrong Content-Type');
      if (cfg.fail && route.includes(cfg.fail.path)) throw err(cfg.fail.http, cfg.fail.code, cfg.fail.message ?? 'Simulated failure');
      if (ota && req.method === 'POST') {
        if (raw[0] !== 0xe9) throw err(400, 'bad_request', 'Not a firmware image');
        reboot(); return send(200, { status: 'rebooting' });
      }
      send(...await api(req.method, route, body));
    } catch (e) {
      if (!e.http) console.error(e);
      send(e.http ?? 500, { error: e.code ?? 'internal', message: e.message });
    }
  });

  server.on('upgrade', (req, socket) => {
    socket.on('error', () => {});
    const refuse = (line) => socket.end(`HTTP/1.1 ${line}\r\nConnection: close\r\n\r\n`);
    if (cfg.dead) return socket.destroy();
    if (!cfg.ws || req.url !== '/api/ws') return refuse('404 Not Found');
    if (req.headers.origin && new URL(req.headers.origin).host !== req.headers.host) return refuse('403 Forbidden');
    const accept = createHash('sha1').update(req.headers['sec-websocket-key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
    socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
    sockets.add(socket);
    socket.on('close', () => sockets.delete(socket));
    // Client messages are ignored, except close.
    socket.on('data', (d) => { if ((d[0] & 0x0f) === 8) socket.end(frame('', 8)); });
    socket.write(frame(JSON.stringify({ type: 'info', info: info() })));
    socket.write(frame(JSON.stringify({ type: 'lights', lights })));
  });

  await new Promise((resolve, reject) => server.once('error', reject).listen(port, '127.0.0.1', resolve));
  return {
    url: `http://127.0.0.1:${server.address().port}`, cfg, log,
    close() {
      clearInterval(heartbeat); timers.forEach(clearTimeout); dropSockets(); server.closeAllConnections();
      return new Promise((r) => server.close(r));
    },
  };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const arg = (n, d) => { const i = process.argv.indexOf(`--${n}`); return i < 0 ? d : process.argv[i + 1]; };
  const has = (n) => process.argv.includes(`--${n}`);
  const mock = await startMock({ port: Number(arg('port', 8080)), mode: arg('mode', 'sta'), empty: has('empty'), hostile: has('hostile'), ws: !has('no-ws'), models: has('models') });
  console.log(`Mock bridge at ${mock.url}`);
}
