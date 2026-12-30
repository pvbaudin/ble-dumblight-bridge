// Drives the page as served by a real bridge: node tools/e2e_page.mjs http://HOST [screenshot.png]
// Needs a connected light. Uses the same Chrome driver as the mock tests.
import { writeFileSync } from 'node:fs';
import { launch } from '../webui/test/chrome.mjs';

const [url, shot] = process.argv.slice(2);
const chrome = await launch();
let code = 0;
try {
  const page = await chrome.page(url + '/', { width: 390, height: 844, dark: true });
  await page.until("document.querySelectorAll('.lamp').length > 0", 15000);
  console.log('ok   lights shown');
  const state = async () => (await (await fetch(url + '/api/lights')).json()).lights[0].state;
  const becomes = async (what, check) => {
    for (let i = 0; i < 40; i++) { if (check(await state())) return console.log('ok  ', what); await new Promise((r) => setTimeout(r, 150)); }
    throw new Error(`${what}: ${JSON.stringify(await state())}`);
  };
  await page.click('Rose', '.lamp'); await becomes('preset', (s) => s.mode === 'rgb' && s.rgb[0] === 255 && s.rgb[2] > 90);
  await page.click('Turn off', '.lamp'); await becomes('turn off', (s) => !s.on);
  await page.click('Turn on', '.lamp'); await becomes('turn on', (s) => s.on);
  await page.click('White', '.lamp'); await becomes('white', (s) => s.mode === 'white');
  await page.click('Sunset', '.lamp'); await becomes('sunset', (s) => s.mode === 'rgb');
  if (shot) writeFileSync(shot, await page.shot(false));
  if (page.errors.length) throw new Error(page.errors.join('\n'));
  console.log('ok   no script errors');
} catch (e) { console.log('FAIL', e.message); code = 1; }
await chrome.close();
process.exit(code);
