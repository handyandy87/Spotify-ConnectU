// Synced lyrics against a fake clock and position events the way the console sends them: one a
// second, some of them 300 to 450 ms stale and some of those two in a row, a timer that comes 1.3 s late, and the player moving
// on two lines without a new serial. Every line shows in order for a readable time, lines start on
// time outside those moments, the page clock never swings back behind a stale event, and the
// lyrics box keeps one height.
//
//   PLAYWRIGHT_DIR=<dir with node_modules/playwright-core> node lyrics-sync.test.mjs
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
const SIZES = { tv: { width: 1280, height: 720 }, gamepad: { width: 854, height: 480 } };
const LEAD = 500;
// A catch-up shows a line for its own gap up to this long; the page's LYRIC_CATCHUP_MS.
const READABLE = 250;
const ON_TIME = 60;

const browser = await webkit.launch();
const errors = [];

for (const layout of ['tv', 'gamepad']) {
    const page = await browser.newPage({ viewport: SIZES[layout] });
    page.on('pageerror', (e) => errors.push(e.message));
    const logs = [];
    page.on('console', (m) => logs.push(m.text()));
    // Paused, the page's time moves only with runFor and fastForward, not with real time between steps.
    await page.clock.install({ time: 1700000000000 });
    await page.clock.pauseAt(1700000001000);
    await page.goto('file://' + path.join(web, `dev.html?auto=0&panel=0&view=${layout}&scenario=playing&songLyrics=1&leadEnv=${LEAD}`));
    await page.clock.runFor(300);
    await page.click('#btn-lyrics');
    await page.clock.runFor(100);
    const times = await page.evaluate(() => wiiu.connect.mock.lyrics['mock:1'].map((l) => l.t));
    check(layout + ' song: 48 lines', times.length === 48, times.length);
    await page.evaluate(() => {
        wiiu.connect.mock.positionEvents(false);
        const handler = wiiu.connect.onevent;
        window.__serial = 0;
        wiiu.connect.onevent = (type, detail) => {
            if (type == 'position' && typeof detail.serial == 'number') window.__serial = detail.serial;
            handler(type, detail);
        };
        wiiu.connect.onevent.inner = handler;
        const lines = () => [...document.querySelectorAll('#lyr-list .line')];
        const read = () => lines().findIndex((e) => e.classList.contains('active'));
        window.__shown = [];
        window.__frames = {};
        window.__heights = new Set();
        let last = read();
        new MutationObserver(() => {
            const i = read();
            if (i !== last) {
                window.__shown.push([i, Date.now()]);
                last = i;
                window.__heights.add(document.getElementById('lyr-body').clientHeight);
            }
        }).observe(document.getElementById('lyr-list'), { attributes: true, subtree: true, attributeFilter: ['class'] });
        const frame = () => {
            const i = read();
            window.__frames[i] = (window.__frames[i] || 0) + 1;
            requestAnimationFrame(frame);
        };
        requestAnimationFrame(frame);
    });
    await page.evaluate(() => wiiu.connect.seek(0));
    // Real time is start + ms; the player's position is that ms plus shift.
    const start = await page.evaluate(() => Date.now());
    let shift = 0;
    const now = () => page.evaluate(() => Date.now());
    const to = async (ms) => { const d = start + ms - (await now()); if (d > 0) await page.clock.runFor(d); };
    const report = (stale) => page.evaluate(([base, s]) => wiiu.connect.onevent.inner('position',
        { positionMs: Math.max(0, Date.now() - base - s), durationMs: 214000, serial: window.__serial }), [start - shift, stale]);
    // Boxes: the lines not marked cut lie wholly inside the lyrics box.
    const boxCheck = () => page.evaluate(() => {
        const body = document.getElementById('lyr-body'), list = document.getElementById('lyr-list');
        const m = /translateY\((-?[\d.]+)px\)/.exec(list.style.transform), shift = m ? -parseFloat(m[1]) : 0, bad = [];
        [...list.querySelectorAll('.line')].forEach((e, i) => {
            const top = e.offsetTop - shift, bottom = top + e.offsetHeight;
            if (bottom > 1 && top < body.clientHeight - 1 && !e.classList.contains('cut') && (top < -1 || bottom > body.clientHeight + 1)) bad.push(i + ' at ' + Math.round(top));
        });
        return bad;
    });
    const boxBad = new Set();
    // Windows (led clock, ms) where a line may start late: the late timer and the move of two lines.
    const lateWindows = [];
    for (let s = 1; s <= 70; s++) {
        if (s == 13) {
            // A timer that comes 1.3 s late, over lines 2 and 3 (due at 14200 and 14750 on the led clock).
            await to(13100);
            await page.clock.fastForward(1300);
            lateWindows.push([13100 + LEAD, 14400 + LEAD + 2 * READABLE + 400]);
            continue;
        }
        await to(s * 1000);
        await report(s % 4 == 2 ? 450 : s % 7 == 3 ? 300 : 0);
        if (s == 38) {
            // The player moves on 1.5 s, over lines 18 and 19, with the same serial.
            await to(38200);
            shift = 1500;
            lateWindows.push([38200 + LEAD, 39700 + LEAD + 3 * READABLE + 400]);
            await report(0);
        }
        if (s % 5 == 0)
            for (const i of await boxCheck()) boxBad.add(i);
    }
    const shown = await page.evaluate(() => window.__shown);
    const frames = await page.evaluate(() => window.__frames);
    const heights = await page.evaluate(() => [...window.__heights]);
    const order = shown.map(([i]) => i);
    // Line i is due when the position reaches its time less the lead; the move is at 38.2 s.
    const dueReal = (i) => start + times[i] - LEAD - (times[i] - LEAD >= 38200 ? 1500 : 0);
    const firstAt = new Map(shown.map(([i, at]) => [i, at]).reverse());
    const want = times.map((t, i) => i).filter((i) => dueReal(i) < start + 70000);
    check(layout + ' every line shows, in order', order.filter((i) => i >= 0).join() === want.join(), order.join());
    const short = [], late = [], few = [];
    for (let k = 1; k < shown.length - 1; k++) {
        const [i, at] = shown[k], held = shown[k + 1][1] - at, gap = times[i + 1] - times[i];
        // The observer timestamps after the class write, so its measured hold can be 1 ms shorter.
        if (held < Math.min(gap, READABLE) - 1) short.push(i + ':' + held + '/' + gap);
        if ((frames[i] || 0) < 2) few.push(i);
    }
    for (const i of want) {
        const led = times[i];
        if (lateWindows.some(([a, b]) => led >= a && led <= b) || !firstAt.has(i))
            continue;
        const d = firstAt.get(i) - dueReal(i);
        if (Math.abs(d) > ON_TIME) late.push(i + ':' + d);
    }
    check(layout + ' each line stays up for its gap or ' + READABLE + ' ms', short.length === 0, short.join(' '));
    check(layout + ' each line is up for at least two frames', few.length === 0, few.join(' '));
    check(layout + ' lines start within ' + ON_TIME + ' ms of due outside the late timer and the move', late.length === 0, late.join(' '));
    // The one event that finds it behind is the 1.5 s move.
    const swings = logs.filter((l) => /page clock was -\d+ ms off/.test(l));
    check(layout + ' no position event finds the page clock behind after a stale one', swings.length === 1 && / -1[45]\d\d ms off/.test(swings[0]), swings.join(' | '));
    check(layout + ' the lyrics box keeps one height', heights.length === 1, heights.join());
    check(layout + ' only whole lines show', boxBad.size === 0, [...boxBad].join());

    // The player moves on 6 s with the same serial: the lines whose time ended more than
    // LYRIC_BEHIND_MAX_MS ago are passed over, and the rest show in order.
    await page.evaluate(() => { window.__shown = []; });
    await to(71000);
    await report(0);
    await to(71100);
    shift += 6000;
    await report(0);
    await page.clock.runFor(4000);
    const after = await page.evaluate(() => window.__shown.map(([i]) => i));
    const rising = after.every((v, k) => !k || v > after[k - 1]);
    check(layout + ' a 6 s move passes over old lines and keeps order', rising && after.length > 0 && after[after.length - 1] >= 40, after.join());
    // The summary at the track change counts the lines shown, caught up and passed over.
    await page.evaluate(() => wiiu.connect.next());
    await page.clock.runFor(500);
    const summary = logs.filter((l) => /^page: lyrics summary/.test(l)).pop() || '';
    const n = (k) => { const m = new RegExp('(\\d+) ' + k).exec(summary); return m ? parseInt(m[1], 10) : -1; };
    check(layout + ' summary line at the track change', n('shown') >= 40 && n('caught up') >= 2 && n('passed over') >= 1 && /worst late \d+ ms/.test(summary) &&
        /worst clock error -?\d+ ms/.test(summary), summary);
    await page.close();
}

check('the page raised no errors', errors.length === 0, errors.join('; '));
await browser.close();
if (failures.length) {
    console.log(failures.length + ' of ' + checks + ' lyric sync checks failed');
    process.exit(1);
}
console.log('all ' + checks + ' lyric sync checks passed');
