// Minimal DevTools-protocol driver for an already installed Chrome. No downloads.
import { spawn } from 'node:child_process';
import { existsSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

export const chromePath = [process.env.CHROME_PATH, '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
  '/usr/bin/google-chrome', '/usr/bin/chromium', '/usr/bin/chromium-browser'].find((p) => p && existsSync(p));

export async function launch() {
  const dir = mkdtempSync(join(tmpdir(), 'sunset-chrome-'));
  const child = spawn(chromePath, ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${dir}`, '--no-first-run',
    '--no-default-browser-check', '--disable-background-networking', '--disable-component-update', '--disable-sync',
    '--disable-extensions', '--use-mock-keychain', 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'], detached: true });
  const exited = new Promise((r) => child.once('exit', r));
  const endpoint = await new Promise((resolve, reject) => {
    let out = '';
    const t = setTimeout(() => reject(new Error('Chrome did not start: ' + out)), 20000);
    child.stderr.on('data', (d) => { out += d; const m = out.match(/listening on (ws:\S+)/); if (m) { clearTimeout(t); resolve(m[1]); } });
  });
  const ws = new WebSocket(endpoint);
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  let next = 0;
  const waiting = new Map(), listeners = new Set();
  ws.onmessage = (e) => {
    const m = JSON.parse(e.data);
    if (m.id) { const w = waiting.get(m.id); waiting.delete(m.id); m.error ? w.reject(new Error(m.error.message)) : w.resolve(m.result); }
    else listeners.forEach((f) => f(m));
  };
  const send = (method, params = {}, sessionId) => new Promise((resolve, reject) => {
    waiting.set(++next, { resolve, reject });
    ws.send(JSON.stringify({ id: next, method, params, sessionId }));
  });

  async function page(url, { width = 390, height = 844, dark = false } = {}) {
    const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
    const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true });
    const s = (method, params) => send(method, params, sessionId);
    const errors = [], requests = [];
    listeners.add((m) => {
      if (m.sessionId !== sessionId) return;
      if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description ?? m.params.exceptionDetails.text);
      if (m.method === 'Page.javascriptDialogOpening') { errors.push('dialog: ' + m.params.message); s('Page.handleJavaScriptDialog', { accept: false }); }
      if (m.method === 'Network.requestWillBeSent') requests.push(m.params.request.url);
    });
    await s('Page.enable'); await s('Runtime.enable'); await s('Network.enable'); await s('DOM.enable');
    await s('Emulation.setFocusEmulationEnabled', { enabled: true });
    const view = (o) => s('Emulation.setDeviceMetricsOverride', { width: o.width, height: o.height, deviceScaleFactor: 1, mobile: o.width < 700 });
    await view({ width, height });
    await s('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: dark ? 'dark' : 'light' }] });
    await s('Page.navigate', { url });
    const evaluate = async (expression) => {
      const r = await s('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
      if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text);
      return r.result.value;
    };
    const until = async (expression, ms = 10000) => {
      const end = Date.now() + ms;
      for (;;) {
        const v = await evaluate(expression).catch(() => null);
        if (v) return v;
        if (Date.now() > end) throw new Error(`Timed out waiting for: ${expression}\nPage shows: ${await evaluate('document.querySelector("main")?.innerText').catch(() => '')}`);
        await new Promise((r) => setTimeout(r, 50));
      }
    };
    // Clicks the visible button with this text, inside an optional container.
    const click = (label, within = 'body') => until(`(()=>{const b=[...document.querySelector(${JSON.stringify(within)}).querySelectorAll('button,a,summary')].find(b=>b.textContent===${JSON.stringify(label)}&&b.offsetParent&&!b.disabled);if(!b)return false;b.focus();b.click();return true})()`);
    const mouse = (type, x, y) => s('Input.dispatchMouseEvent', { type, x, y, button: 'left', buttons: type === 'mouseReleased' ? 0 : 1, clickCount: 1 });
    const type = (t) => s('Input.insertText', { text: t });
    const shot = async (full = true) => Buffer.from((await s('Page.captureScreenshot', { format: 'png', captureBeyondViewport: full })).data, 'base64');
    return { s, evaluate, until, click, mouse, type, shot, view, errors, requests, close: () => send('Target.closeTarget', { targetId }) };
  }
  return {
    page,
    async close() {
      await Promise.race([send('Browser.close').catch(() => {}), new Promise((r) => setTimeout(r, 3000))]);
      const t = setTimeout(() => child.kill('SIGKILL'), 5000); await exited; clearTimeout(t); ws.close(); child.stderr.destroy();
      // Helpers can outlive the browser; they share the process group created for this launch.
      try { process.kill(-child.pid, 'SIGKILL'); } catch {}
      rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
    },
  };
}
