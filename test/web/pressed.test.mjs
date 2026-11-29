// The GamePad's pressed state: a finger down on a button, tab, pill or row puts .pressed on it, a release,
// a finger that leaves, a scroll or a cancelled touch takes it off, and the TV layout never gets it. Synthetic
// touch and mouse events, in a headless WebKit.
//
//   PLAYWRIGHT_DIR=<dir with node_modules/playwright-core> node pressed.test.mjs
//
// RENDER_DIR=<dir> saves a resting and a pressed picture of each group.
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const web = path.resolve(here, '..', '..', 'data', 'web');
const require = createRequire((process.env.PLAYWRIGHT_DIR || process.cwd()) + '/');
const { webkit } = require('playwright-core');

const failures = [];
let checks = 0;
function check(name, ok, detail) {
    checks++;
    if (!ok) {
        failures.push(name);
        console.log('FAIL ' + name + (detail === undefined ? '' : ': ' + detail));
    }
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const browser = await webkit.launch();
const errors = [];

async function open(layout, query = '') {
    const size = layout === 'tv' ? { width: 1280, height: 720 } : { width: 854, height: 480 };
    const page = await browser.newPage({ viewport: size });
    page.on('pageerror', (e) => errors.push(e.message));
    await page.goto('file://' + path.join(web, `dev.html?auto=0&panel=0&view=${layout}&scenario=playing${query}`));
    await page.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
    await sleep(120);
    return page;
}
// A touch event with the one finger at the middle of the element, or at x and y.
function touch(page, type, sel, at) {
    return page.evaluate(([type, sel, at]) => {
        const el = sel ? document.querySelector(sel) : document.body;
        const r = el.getBoundingClientRect();
        const x = at ? at[0] : r.left + r.width / 2, y = at ? at[1] : r.top + r.height / 2;
        const e = new Event(type, { bubbles: true, cancelable: true });
        const list = type === 'touchend' || type === 'touchcancel' ? [] : [{ clientX: x, clientY: y, target: el }];
        e.touches = list;
        el.dispatchEvent(e);
    }, [type, sel, at]);
}
function mouse(page, type, sel, buttons) {
    return page.evaluate(([type, sel, buttons]) => {
        const el = document.querySelector(sel);
        const r = el.getBoundingClientRect();
        el.dispatchEvent(new MouseEvent(type, { bubbles: true, cancelable: true, button: 0, buttons, clientX: r.left + r.width / 2, clientY: r.top + r.height / 2 }));
    }, [type, sel, buttons]);
}
const cls = (page, sel) => page.evaluate((s) => document.querySelector(s).className, sel);
const has = async (page, sel, c) => (await cls(page, sel)).split(/\s+/).includes(c);
async function shot(page, name) {
    if (process.env.RENDER_DIR)
        await page.screenshot({ path: path.join(process.env.RENDER_DIR, name + '.png') });
}

// Button, pill, tab and a queue row on the GamePad.
const GROUPS = { button: '#btn-next', pill: '#btn-lyrics', tab: '.tab:not(.active)' };
const page = await open('gamepad');
for (const [group, sel] of Object.entries(GROUPS)) {
    await shot(page, `connect-${group}-resting`);
    await touch(page, 'touchstart', sel);
    check(`${group}: touchstart presses it`, await has(page, sel, 'pressed'));
    const dur = await page.evaluate((s) => getComputedStyle(document.querySelector(s)).transitionDuration, sel);
    await sleep(100);
    const look = await page.evaluate((s) => { const c = getComputedStyle(document.querySelector(s)); return [c.transform, +c.opacity]; }, sel);
    check(`${group}: scale 0.97 and darker, 60 ms in`, /0\.97/.test(look[0]) && look[1] < 0.8 && /^0\.06s/.test(dur), look.join(' ') + ' ' + dur);
    await shot(page, `connect-${group}-pressed`);
    await touch(page, 'touchend', sel);
    check(`${group}: touchend releases it`, !(await has(page, sel, 'pressed')) && await has(page, sel, 'press-out'));
    const out = await page.evaluate((s) => getComputedStyle(document.querySelector(s)).transitionDuration, sel);
    check(`${group}: 120 ms back`, /^0\.12s/.test(out), out);
    await sleep(200);
    check(`${group}: nothing left on it after`, (await cls(page, sel)).indexOf('press') < 0);
    await touch(page, 'touchstart', sel);
    await touch(page, 'touchcancel', sel);
    check(`${group}: touchcancel releases it`, !(await has(page, sel, 'pressed')));
    await sleep(200);
    await touch(page, 'touchstart', sel);
    await touch(page, 'touchmove', sel, [5, 5]);
    check(`${group}: a finger that leaves releases it`, !(await has(page, sel, 'pressed')));
    await sleep(700);
    await mouse(page, 'mousedown', sel, 1);
    check(`${group}: the engine's mousedown presses it`, await has(page, sel, 'pressed'));
    await mouse(page, 'mousemove', sel, 1);
    check(`${group}: a move on it keeps it`, await has(page, sel, 'pressed'));
    await page.evaluate(() => document.dispatchEvent(new WheelEvent('wheel', { bubbles: true, deltaY: 40 })));
    check(`${group}: a scroll releases it`, !(await has(page, sel, 'pressed')));
    await sleep(200);
    await mouse(page, 'mousedown', sel, 1);
    await mouse(page, 'mouseup', sel, 0);
    check(`${group}: mouseup releases it`, !(await has(page, sel, 'pressed')));
    await sleep(200);
}
// A tap still clicks: the class doesn't swallow the click.
await page.evaluate(() => { window.__clicks = 0; document.querySelector('#btn-next').addEventListener('click', () => window.__clicks++); });
await page.click('#btn-next');
check('a click still arrives', await page.evaluate(() => window.__clicks) === 1);
// The progress bar is not a button.
await touch(page, 'touchstart', '#bar');
check('the seek bar does not press', !(await has(page, '#bar', 'pressed')));
await touch(page, 'touchend', '#bar');
// A row on the queue tab.
await page.click('.tab[data-tab=queue]');
await sleep(200);
const row = '#queue-list .row';
const rowBtn = '#queue-list .row-main';
check('the queue has a row', await page.evaluate((s) => !!document.querySelector(s), row));
await shot(page, 'connect-row-resting');
await touch(page, 'touchstart', rowBtn);
check('row: touchstart presses it', await has(page, row, 'pressed'));
await sleep(100);
await shot(page, 'connect-row-pressed');
await touch(page, 'touchend', rowBtn);
check('row: touchend releases it', !(await has(page, row, 'pressed')));
await page.close();

// The TV never presses.
const tv = await open('tv');
await touch(tv, 'touchstart', '#btn-next');
await mouse(tv, 'mousedown', '#btn-next', 1);
check('TV layout: nothing presses', !(await has(tv, '#btn-next', 'pressed')));
await tv.close();

check('the page raised no errors', errors.length === 0, errors.join('; '));
await browser.close();
if (failures.length) {
    console.log(failures.length + ' of ' + checks + ' checks failed');
    process.exit(1);
}
console.log('all ' + checks + ' checks passed');
