// Checks that the mock follows docs/API.md where the page depends on it.
import test from 'node:test';
import assert from 'node:assert/strict';
import { request } from 'node:http';
import { startMock } from '../mock_server.mjs';

async function withMock(options, fn) { const m = await startMock(options); try { await fn(m); } finally { await m.close(); } }
const call = async (m, method, path, body, type = 'application/json') => {
  const r = await fetch(`${m.url}/api${path}`, { method, body, headers: method === 'GET' ? {} : { 'Content-Type': type } });
  return [r.status, r.status === 204 ? null : await r.json()];
};
const upgrade = (m, origin) => new Promise((resolve) => {
  const r = request(`${m.url}/api/ws`, { headers: { Connection: 'Upgrade', Upgrade: 'websocket', 'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ==', 'Sec-WebSocket-Version': '13', Origin: origin } });
  r.on('upgrade', (res, s) => { s.destroy(); resolve(res); }); r.on('response', (res) => { res.resume(); resolve(res); }); r.end();
});

test('content type and validation errors', () => withMock({}, async (m) => {
  assert.equal((await call(m, 'POST', '/reboot', undefined, 'text/plain'))[0], 415);
  const state = '/lights/08b61f0a1b2c/state';
  assert.equal((await call(m, 'POST', state, '{"rgb":[1,2,3],"white":true}'))[0], 400);
  assert.equal((await call(m, 'POST', state, '{"brightness":0}'))[0], 400);
  assert.equal((await call(m, 'POST', state, 'nope'))[1].error, 'bad_request');
  assert.equal((await call(m, 'POST', '/lights/08b61f0a1b2e/state', '{"on":true}'))[1].error, 'offline');
  assert.equal((await call(m, 'GET', '/nothing'))[0], 404);
  const [code, l] = await call(m, 'POST', state, '{"white":true}');
  assert.equal(code, 202); assert.equal(l.state.mode, 'white');
}));

test('WebSocket handshake, origin check and first messages', () => withMock({}, async (m) => {
  const ok = await upgrade(m, m.url);
  assert.equal(ok.statusCode, 101);
  assert.equal(ok.headers['sec-websocket-accept'], 's3pPLMBiTxaQ9kYGzzhZRbK+xOo=');
  assert.equal((await upgrade(m, 'http://evil.test')).statusCode, 403);
  const ws = new WebSocket(m.url.replace('http', 'ws') + '/api/ws'), got = new Set();
  await new Promise((r) => { ws.onmessage = (e) => { got.add(JSON.parse(e.data).type); if (got.size === 2) r(); }; });
  assert.deepEqual([...got].sort(), ['info', 'lights']);
  ws.close();
}));

test('Hue emulation setting', () => withMock({}, async (m) => {
  assert.equal((await call(m, 'GET', '/info'))[1].hue_emulation, false);
  const [code, i] = await call(m, 'PATCH', '/info', '{"hue_emulation":true}');
  assert.equal(code, 200); assert.equal(i.hue_emulation, true); assert.equal(i.name, 'BLE Dumblight Bridge');
  assert.equal((await call(m, 'PATCH', '/info', '{"name":"A"}'))[1].hue_emulation, true);
  assert.equal((await call(m, 'PATCH', '/info', '{"hue_emulation":1}'))[0], 400);
  assert.equal((await call(m, 'PATCH', '/info', '{}'))[0], 400);
}));
