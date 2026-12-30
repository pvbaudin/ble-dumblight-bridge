// Regenerates the web page pictures in docs/images from the mock bridge: node tools/screenshots.mjs
import { writeFileSync } from 'node:fs';
import { startMock } from '../webui/mock_server.mjs';
import { launch } from '../webui/test/chrome.mjs';

const out = new URL('../docs/images/', import.meta.url);
const chrome = await launch();
const pause = (ms) => new Promise((r) => setTimeout(r, ms));
let mock, page;
const open = async (options, height = 760) => {
  mock = await startMock(options);
  page = await chrome.page(mock.url + '/', { width: 390, height, dark: true });
  await page.s('Emulation.setDeviceMetricsOverride', { width: 390, height, deviceScaleFactor: 2, mobile: true });
};
const shot = async (name) => {
  await page.evaluate('document.activeElement?.blur(); scrollTo(0, 0)');
  await pause(500);
  writeFileSync(new URL(name + '.png', out), await page.shot(false));
  console.log(name);
};
const shown = (id) => page.until(`!document.getElementById('${id}').hidden`, 20000);
const close = async () => { if (page.errors.length) throw new Error(page.errors.join('\n')); await page.close(); await mock.close(); };

// First start: the page that opens on a phone that joined the bridge's own network.
await open({ mode: 'ap', empty: true });
await page.until("document.querySelectorAll('#nets li').length === 4", 20000);
await shot('setup-1-networks');
await page.evaluate("document.querySelector('#nets button').click()");
await page.type('correct horse');
await shot('setup-2-password');
await page.click('Connect');
await shown('wifidone');
await shot('setup-3-connected');
await close();

// Then, on the home network.
await open({ empty: true });
await page.click('Add a light', 'nav');
await page.click('Search for lights');
await page.until("document.querySelectorAll('#found li').length === 5", 20000);
await page.click('Blink', '#found li:nth-child(1)');
await page.until("document.querySelector('#found li:nth-child(1) .note').textContent.includes('Blinking now')");
await shot('setup-4-find-lamp');
await close();

await open({}, 844);
await page.until("document.querySelectorAll('.lamp').length === 3");
await shot('lights');
await page.click('Device', 'nav');
await shot('device');
await close();
await chrome.close();
process.exit(0);
