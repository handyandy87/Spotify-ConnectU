// Seeking, the free buttons, the title, artist and album as links, and Shuffle Play: the page in a
// headless WebKit against the fake bridge, which keeps a list of its seek, shuffle and playContext
// calls (connect.mock.calls).
//
//   PLAYWRIGHT_DIR=<dir with node_modules/playwright-core> node controls.test.mjs
//
// RENDER_DIR=<dir> also saves a picture of each screen the test checks.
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
        failures.push(name + (detail === undefined ? '' : ': ' + detail));
        console.log('FAIL ' + name + (detail === undefined ? '' : ': ' + detail));
    }
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const SIZES = { tv: { width: 1280, height: 720 }, gamepad: { width: 854, height: 480 } };
const browser = await webkit.launch();
const errors = [];

// fixedTime stops the page's Date.now from the first script on. page.clock.setFixedTime on a loaded page installs the
// fake clock at 1970 and sets the time a round trip later, and a position event the page takes in between leaves its
// timestamp decades behind, so the page's position runs off to the end of the track.
async function open(layout, scenario, extra = '', fixedTime = false) {
    const page = await browser.newPage({ viewport: SIZES[layout] });
    if (fixedTime)
        await page.clock.setFixedTime(1700000000000);
    page.on('pageerror', (e) => errors.push(e.message));
    page.on('console', (m) => logs.push(m.text()));
    await page.goto('file://' + path.join(web, `dev.html?auto=0&panel=0&view=${layout}&scenario=${scenario}${extra}`));
    await page.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
    await sleep(120);
    return page;
}
const logs = [];
const text = (page, sel) => page.$eval(sel, (e) => e.textContent.trim());
const active = (page) => page.evaluate(() => { const a = document.activeElement; return a ? (a.id || a.getAttribute('data-act') || a.tagName) : ''; });
const calls = (page) => page.evaluate(() => wiiu.connect.mock.calls.slice());
// Blocks that check a seek target hold the fake position, so the target is the position the test set plus the step. The
// other blocks let the fake's clock run, so near() compares within 1.5 s, as "seek 5000" against "seek 5119".
const near = (got, want, tol = 1500) => got.length === want.length && got.every((g, i) => {
    const [gn, gv] = g.split(' '), [wn, wv] = want[i].split(' ');
    return gn === wn && Math.abs(Number(gv) - Number(wv)) <= tol;
});
// Polls a condition on the test's side for up to ms, so a slow runner only makes the wait longer.
const until = async (fn, ms) => { const end = Date.now() + ms; while (!fn() && Date.now() < end) await sleep(50); };
// Waits until the fake has logged n calls, or ms passes.
const untilCalls = async (page, n, ms = 4000) => { const end = Date.now() + ms; while ((await calls(page)).length < n && Date.now() < end) await sleep(50); };
// Waits until the page has logged one more landed seek than before, so the next press starts from a settled position.
const landedCount = () => logs.filter((l) => /^page: seek landed/.test(l)).length;
const untilLanded = (n, ms = 4000) => until(() => landedCount() > n, ms);
// Holds the page's own wait for a seek's answer (its 3 s timer), so how long the test's round trips take on a
// slow runner doesn't decide whether the seek is still pending. fireSeekTimer() runs what was held, as the timer
// would at 3 s.
const holdSeekTimer = (page) => page.evaluate(() => {
    const set = window.setTimeout, clear = window.clearTimeout, held = new Map();
    let id = 1e9;
    window.setTimeout = function (fn, ms) {
        if (ms !== 3000 || !/seekClear/.test(String(fn)))
            return set.apply(window, arguments);
        held.set(++id, fn);
        return id;
    };
    window.clearTimeout = function (t) { if (!held.delete(t)) clear.call(window, t); };
    window.__fireSeekTimer = () => { const fns = Array.from(held.values()); held.clear(); fns.forEach((f) => f()); return fns.length; };
});
const fireSeekTimer = (page) => page.evaluate(() => window.__fireSeekTimer());
// Waits for a log line newer than mark (logs.length taken before the step), since the page's console lines reach the
// test a little after the step that wrote them.
const untilLog = (re, mark, ms = 10000) => until(() => logs.slice(mark).some((l) => re.test(l)), ms);
const view = (page) => page.$eval('#app', (e) => e.getAttribute('data-view'));
const progress = (page, sel) => page.$eval(sel, (e) => {
    const width = e.getBoundingClientRect().width;
    const filled = [...e.querySelectorAll('i')].reduce((sum, n) => sum + n.getBoundingClientRect().width, 0);
    return width ? filled / width : 0;
});
// A key the console sends: the page listens on the document.
const press = (page, key, keyCode) => page.evaluate(([k, c]) => {
    const e = new KeyboardEvent('keydown', { key: k, bubbles: true, cancelable: true });
    Object.defineProperty(e, 'keyCode', { value: c });
    (document.activeElement || document.body).dispatchEvent(e);
}, [key, keyCode]);
async function flush(page) {
    for (let i = 0; i < 8; i++) {
        const n = await page.evaluate(() => wiiu.connect.mock.catalog.flush());
        await sleep(50);
        if (!n) break;
    }
}
async function shot(page, layout, name) {
    if (process.env.RENDER_DIR)
        await page.screenshot({ path: path.join(process.env.RENDER_DIR, `${layout}-${name}.png`) });
}
// The bar's rail in page pixels.
const rail = (page) => page.$eval('#bar', (e) => { const r = e.getBoundingClientRect(); return { x: r.left, y: r.top + r.height / 2, w: r.width }; });

for (const layout of ['tv', 'gamepad']) {
    const L = layout + ' ';
    // The bar: a control, focusable, between the heart and the buttons
    {
        const page = await open(layout, 'playing');
        check(L + 'the bar is a control on a playing track', await page.$eval('#bar', (e) => !e.disabled && e.offsetHeight >= 44));
        await page.focus('#btn-play');
        await page.keyboard.press('ArrowUp');
        check(L + 'Up from the buttons lands on the bar', (await active(page)) === 'bar', await active(page));
        await page.keyboard.press('ArrowUp');
        check(L + 'Up from the bar lands on the heart', (await active(page)) === 'btn-heart', await active(page));
        await page.keyboard.press('ArrowDown');
        check(L + 'Down from the heart lands on the bar', (await active(page)) === 'bar', await active(page));
        await page.keyboard.press('ArrowDown');
        check(L + 'Down from the bar goes back to the button it came from', (await active(page)) === 'btn-play', await active(page));

        // Left and Right on the bar: 5 seconds, clamped at both ends
        await page.focus('#bar');
        await page.evaluate(() => { wiiu.connect.mock.holdPosition(true); wiiu.connect.seek(0); wiiu.connect.mock.calls.length = 0; });
        let n = landedCount();
        await page.keyboard.press('ArrowRight');
        await untilLanded(n);
        check(L + 'Right on the bar seeks 5 s on', near(await calls(page), ['seek 5000']), (await calls(page)).join());
        check(L + 'the bar shows the new position', ['00:05', '00:06'].includes(await text(page, '#t-pos')), await text(page, '#t-pos'));
        check(L + 'focus stays on the bar', (await active(page)) === 'bar');
        n = landedCount();
        await page.keyboard.press('ArrowLeft');
        await untilLanded(n);
        n = landedCount();
        await page.keyboard.press('ArrowLeft');
        await untilCalls(page, 3, 600);
        await untilLanded(n, 600);
        check(L + 'Left clamps at the start', near(await calls(page), ['seek 5000', 'seek 0', 'seek 0']) || near(await calls(page), ['seek 5000', 'seek 0']), (await calls(page)).join());
        n = landedCount();
        await page.evaluate(() => wiiu.connect.seek(212000));
        await page.waitForFunction(() => document.getElementById('t-pos').textContent.trim() === '03:32', null, { timeout: 4000 }).catch(() => {});
        await untilLanded(n, 600);
        n = landedCount();
        await page.keyboard.press('ArrowRight');
        await untilCalls(page, 5);
        await untilLanded(n);
        const c = await calls(page);
        check(L + 'Right clamps a second short of the end', near([c[c.length - 1]], ['seek 213000'], 100), c.join());
        await page.keyboard.press('ArrowRight');
        await sleep(60);
        check(L + 'and asks for nothing once there', (await calls(page)).length === c.length, (await calls(page)).join());
        check(L + 'the log names the seek', logs.some((l) => /^page: seek 21\d{4} -> 213000 ms of 214000 \(key\)$/.test(l)), logs.filter((l) => /seek/.test(l)).join(' | '));
        await page.close();
    }

    // Three quick ZR presses while the first seek waits for its position: each moves the target 15 s on
    {
        const page = await open(layout, 'playing', '', true);
        await page.evaluate(() => {
            wiiu.connect.mock.holdPosition(true);
            wiiu.connect.seek(60000);
            wiiu.connect.seek = (ms) => { wiiu.connect.mock.calls.push('seek ' + ms); return true; };
        });
        await holdSeekTimer(page);
        await sleep(60);
        await press(page, 'MediaFastForward', 417);
        await press(page, 'MediaFastForward', 417);
        await press(page, 'MediaFastForward', 417);
        await sleep(60);
        check(L + 'three quick ZR presses fold into one target 45 s on', (await calls(page)).join() === 'seek 60000,seek 75000' && (await text(page, '#t-pos')) === '01:45', (await calls(page)).join());
        await page.close();
    }

    // ZL and ZR: 15 seconds, and a seek waiting for its answer takes the next press as a further step
    {
        // The page's own Date.now is fixed too: it moves the bar between position events. Its timers still run.
        const page = await open(layout, 'playing', '', true);
        await page.evaluate(() => {
            wiiu.connect.mock.holdPosition(true);
            wiiu.connect.seek(60000);
            wiiu.connect.seek = (ms) => { wiiu.connect.mock.calls.push('seek ' + ms); return true; };
        });
        await holdSeekTimer(page);
        await sleep(60);
        await press(page, 'MediaFastForward', 417);
        await sleep(60);
        await press(page, 'MediaRewind', 412);
        await sleep(60);
        await press(page, 'MediaRewind', 412);
        await sleep(60);
        check(L + 'ZR is 15 s on and ZL 15 s back', (await calls(page)).join() === 'seek 60000,seek 75000' && (await text(page, '#t-pos')) === '00:45', (await calls(page)).join());
        check(L + 'ZL and ZR work from any view', await (async () => {
            await page.click('.tab[data-tab=queue]');
            await sleep(60);
            await press(page, 'MediaFastForward', 417);
            await sleep(60);
            return (await text(page, '#t-pos')) === '01:00';
        })());

        // A player that doesn't answer: the first seek holds the bar, the next press moves its target on, then a stale
        // position is dropped and the answer ends it
        await page.click('.tab[data-tab=now]');
        await page.evaluate(() => {
            wiiu.connect.onevent('position', { positionMs: 75000, durationMs: 214000 });
            wiiu.connect.onevent('position', { positionMs: 60000, durationMs: 214000 });
            wiiu.connect.mock.calls.length = 0;
            wiiu.connect.mock.positionEvents(false);
            wiiu.connect.seek = (ms) => { wiiu.connect.mock.calls.push('seek ' + ms); return true; };
        });
        await press(page, 'MediaFastForward', 417);
        await sleep(40);
        await press(page, 'MediaFastForward', 417);
        await sleep(40);
        check(L + 'a seek waiting for its answer takes the next press as a further step', (await calls(page)).join() === 'seek 75000', (await calls(page)).join());
        const target = 90000, mmss = (ms) => { const s = Math.floor(ms / 1000); return String(Math.floor(s / 60)).padStart(2, '0') + ':' + String(s % 60).padStart(2, '0'); };
        check(L + 'and the bar shows its target', (await text(page, '#t-pos')) === mmss(target), await text(page, '#t-pos'));
        await page.evaluate(() => wiiu.connect.onevent('position', { positionMs: 60000, durationMs: 214000 }));
        check(L + 'a position from before the seek is dropped', (await text(page, '#t-pos')) === mmss(target), await text(page, '#t-pos'));
        let mark = logs.length;
        await page.evaluate(() => wiiu.connect.onevent('position', { positionMs: 75000, durationMs: 214000 }));
        await untilCalls(page, 2);
        check(L + 'the first answer sends the coalesced target', (await calls(page)).join() === 'seek 75000,seek 90000', (await calls(page)).join());
        await page.evaluate((t) => wiiu.connect.onevent('position', { positionMs: t + 300, durationMs: 214000 }), target);
        await untilLog(new RegExp(`^page: seek landed at ${target + 300} ms for ${target}$`), mark);
        check(L + 'the answer lands and shows', (await text(page, '#t-pos')) === mmss(target + 300) && logs.slice(mark).some((l) => l === `page: seek landed at ${target + 300} ms for ${target}`), logs.slice(mark).join(' | '));
        await press(page, 'MediaFastForward', 417);
        await untilCalls(page, 3);
        check(L + 'after the answer the next seek goes out', (await calls(page)).join() === 'seek 75000,seek 90000,seek 105300', (await calls(page)).join());
        // The page gives up waiting at its timer, which the test fires instead of waiting 3 s on a clock the runner may stretch
        mark = logs.length;
        const fired = await fireSeekTimer(page);
        check(L + 'the page is waiting on the seek that went out', fired === 1, fired);
        await untilLog(/^page: seek not confirmed: no position within 3000 ms$/, mark);
        check(L + 'with no answer the wait ends', logs.slice(mark).some((l) => /^page: seek not confirmed: no position within 3000 ms$/.test(l)), logs.slice(mark).join(' | '));
        await press(page, 'MediaRewind', 412);
        await untilCalls(page, 4);
        check(L + 'and a new seek goes out after it', (await calls(page)).length === 4, (await calls(page)).join());

        // A refused seek says so and puts the old position back
        await page.evaluate(() => { wiiu.connect.seek = () => false; });
        await fireSeekTimer(page);
        await press(page, 'MediaRewind', 412);
        await page.waitForFunction(() => /Couldn't seek/.test(document.getElementById('msg').textContent), null, { timeout: 10000 }).catch(() => {});
        check(L + 'a refused seek raises the banner', /Couldn't seek/.test(await text(page, '#msg')), await text(page, '#msg'));
        await page.close();
    }

    // Touch and pointer: a tap, a drag that shows its target, and the ends
    {
        const page = await open(layout, 'playing');
        let r = await rail(page);
        await page.mouse.click(r.x + r.w / 2, r.y);
        await sleep(80);
        const tap = (await calls(page)).pop() || '';
        check(L + 'a tap seeks to that point', /^seek 10[67]\d{3}$/.test(tap), tap);
        await page.evaluate(() => { wiiu.connect.mock.calls.length = 0; });
        await page.mouse.move(r.x + r.w * 0.5, r.y);
        await page.mouse.down();
        const fills = [];
        for (const fraction of [0.37, 0.73, 0.25]) {
            await page.mouse.move(r.x + r.w * fraction, r.y, { steps: 4 });
            fills.push([fraction, await progress(page, '#fill')]);
        }
        check(L + 'a drag shows its target and has not seeked', /^00:5[234]$/.test(await text(page, '#t-pos')) && (await calls(page)).length === 0 &&
            (await page.$eval('#bar', (e) => e.classList.contains('drag'))), await text(page, '#t-pos'));
        check(L + 'the fill follows the drag', fills.every(([want, got]) => Math.abs(got - want) < 0.02), JSON.stringify(fills));
        await shot(page, layout, 'seek-drag');
        await page.mouse.up();
        await sleep(80);
        const drag = (await calls(page)).join();
        check(L + 'letting go seeks once', /^seek 5[1-5]\d{3}$/.test(drag), drag);
        check(L + 'the drag is over', !(await page.$eval('#bar', (e) => e.classList.contains('drag'))));
        await page.evaluate(() => { wiiu.connect.mock.calls.length = 0; });
        await page.mouse.move(r.x + r.w * 0.5, r.y);
        await page.mouse.down();
        await page.mouse.move(r.x + r.w + 200, r.y, { steps: 3 });
        await page.mouse.up();
        await sleep(80);
        check(L + 'a drag past the end stops a second short of it', (await calls(page)).join() === 'seek 213000', (await calls(page)).join());
        await page.evaluate(() => { wiiu.connect.mock.calls.length = 0; });
        await page.mouse.move(r.x + r.w * 0.5, r.y);
        await page.mouse.down();
        await page.mouse.move(r.x - 200, r.y, { steps: 3 });
        await page.mouse.up();
        await sleep(80);
        check(L + 'and one past the start goes to 0', (await calls(page)).join() === 'seek 0', (await calls(page)).join());
        await page.close();
    }

    // Nothing to seek: no track, another device playing, an episode still seeks
    {
        const page = await open(layout, 'elsewhere');
        check(L + 'the bar is off while another device plays', await page.$eval('#bar', (e) => e.disabled));
        await press(page, 'MediaFastForward', 417);
        check(L + 'ZR asks for nothing then', (await calls(page)).length === 0);
        await page.close();
        const ep = await open(layout, 'episode');
        check(L + 'an episode has a bar that works', await ep.$eval('#bar', (e) => !e.disabled));
        await ep.focus('#bar');
        await ep.keyboard.press('ArrowRight');
        await sleep(60);
        check(L + 'and Right seeks it 5 s on', near(await calls(ep), ['seek 5000']), (await calls(ep)).join());
        const titleOff = await ep.$eval('#title-b', (e) => e.classList.contains('off') && !e.hasAttribute('tabindex'));
        check(L + 'an episode has no artist or album page to open', titleOff);
        await ep.close();
    }

    // X and Y, and the Wii Remote's D-pad
    {
        const page = await open(layout, 'playing');
        check(L + 'the heart starts off', (await page.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed'))) === 'false');
        await press(page, 'ColorF0Red', 403);
        await sleep(60);
        check(L + 'X likes the playing track', (await page.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed'))) === 'true');
        await press(page, 'ColorF0Red', 403);
        await sleep(60);
        check(L + 'and X again unlikes it', (await page.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed'))) === 'false');
        await press(page, 'ColorF1Green', 404);
        await sleep(60);
        check(L + 'Y opens Search', (await view(page)) === 'search', await view(page));
        await page.click('.tab[data-tab=now]');
        await sleep(60);
        // Nothing focused: Left and Right skip
        await page.evaluate(() => document.activeElement && document.activeElement.blur());
        const before = await text(page, '#title');
        await press(page, 'ArrowRight', 39);
        await sleep(80);
        const after = await text(page, '#title');
        check(L + 'Right with nothing focused skips to the next track', after !== before && (await active(page)) !== 'btn-play', before + ' -> ' + after);
        await press(page, 'ArrowLeft', 37);
        await sleep(80);
        check(L + 'and Left goes back', (await text(page, '#title')) === before, await text(page, '#title'));
        // With a control focused they move the focus
        await page.focus('#btn-play');
        await page.keyboard.press('ArrowRight');
        await sleep(60);
        check(L + 'Right on a focused control moves the focus', (await active(page)) === 'btn-next' && (await text(page, '#title')) === before, await active(page));
        await page.close();
    }

    // Title, artist and album open their pages
    {
        const page = await open(layout, 'playing', '&catalog=ok');
        const links = await page.$$eval('#title-b, #artist-b, #album-b', (l) => l.map((e) => e.getAttribute('tabindex') + ':' + e.classList.contains('off')));
        check(L + 'title, artist and album are focusable', links.join() === '0:false,0:false,0:false', links.join());
        await page.focus('#title-b');
        await shot(page, layout, 'title-focused');
        await page.keyboard.press('ArrowDown');
        check(L + 'Down from the title reaches the artist', (await active(page)) === 'artist-b', await active(page));
        await page.keyboard.press('ArrowDown');
        check(L + 'then the album', (await active(page)) === 'album-b', await active(page));
        await page.keyboard.press('ArrowDown');
        check(L + 'then Lyrics, at the start of the row over the bar', (await active(page)) === 'btn-lyrics', await active(page));
        await page.keyboard.press('ArrowDown');
        check(L + 'then the bar', (await active(page)) === 'bar', await active(page));
        await page.focus('#artist-b');
        await page.keyboard.press('Enter');
        await sleep(80);
        await flush(page);
        check(L + 'A on the artist opens the artist page', (await view(page)) === 'browse' && (await text(page, '.hdr .hk')) === 'Artist' &&
            (await text(page, '.hdr .ht')) === 'Marlow Vale', (await view(page)) + ' ' + (await text(page, '.hdr .ht')));
        await page.keyboard.press('Escape');
        await sleep(80);
        check(L + 'B goes back to now playing on the artist', (await view(page)) === 'now' && (await active(page)) === 'artist-b', (await view(page)) + ' ' + (await active(page)));
        await page.focus('#album-b');
        await page.keyboard.press('Enter');
        await sleep(80);
        await flush(page);
        check(L + 'A on the album opens the album page', (await view(page)) === 'browse' && (await text(page, '.hdr .ht')) === 'Glasshouse Weather', (await text(page, '.hdr .ht')));
        const labels = await page.$$eval('.hdr .wide', (b) => b.map((e) => e.textContent.trim()));
        check(L + 'the album header has Play and Shuffle play', labels.join() === 'Play,Shuffle play', labels.join());
        await shot(page, layout, 'album-header');
        await page.keyboard.press('Escape');
        await sleep(80);
        await page.focus('#title-b');
        await page.keyboard.press('Enter');
        await sleep(80);
        check(L + 'A on the title opens the album', (await text(page, '.hdr .ht')) === 'Glasshouse Weather', await text(page, '.hdr .ht'));
        await page.close();
    }

    // A podcast: Play and the episode rows start it from the show, and the header has no shuffle
    {
        const page = await open(layout, 'playing');
        await page.click('.tab[data-tab=music]');
        await sleep(60);
        await page.click('.seg[data-sec=shows]');
        await sleep(80);
        await flush(page);
        const rowOf = (t) => page.evaluate((title) => {
            const li = Array.from(document.querySelectorAll('#lib-body li.row:not([hidden])')).find((e) => e.querySelector('.t').textContent === title);
            li.querySelector('.row-main').click();
        }, t);
        await rowOf('Garden Static');
        await sleep(80);
        await flush(page);
        check(L + 'the show header has Play only', (await page.$$eval('.hdr .wide', (b) => b.map((e) => e.textContent.trim()))).join() === 'Play');
        await shot(page, layout, 'show-page');
        await page.evaluate(() => { wiiu.connect.mock.calls.length = 0; });
        await page.click('.hdr [data-act=hplay]');
        await sleep(100);
        const c = await calls(page);
        check(L + 'show Play: one playContext from the show', c.length === 1 && /^playContext spotify:show:\S+ spotify:episode:/.test(c[0]), c.join());
        check(L + 'and the episode is now playing', (await view(page)) === 'now' && (await page.evaluate(() => wiiu.connect.snapshot.track.kind)) === 'episode');
        await shot(page, layout, 'episode-playing');
        await page.close();
    }

    // Shuffle Play on an album, a playlist and an artist: shuffle, then the context
    {
        const page = await open(layout, 'playing');
        await page.click('.tab[data-tab=search]');
        await page.fill('#q', 'marlow vale');
        await sleep(450);
        await flush(page);
        const tile = async (title) => {
            await page.evaluate((t) => {
                const b = Array.from(document.querySelectorAll('#lib-body .ctile')).find((e) => e.querySelector('.tt1').textContent === t);
                b.click();
            }, title);
            await sleep(80);
            await flush(page);
        };
        await tile('Marlow Vale');
        check(L + 'the artist header has Shuffle play', (await page.$$eval('.hdr .wide', (b) => b.map((e) => e.textContent.trim()))).join() === 'Play,Shuffle play');
        await shot(page, layout, 'artist-header');
        await page.evaluate(() => { wiiu.connect.mock.calls.length = 0; });
        await page.click('.hdr [data-act=hshuffle]');
        await sleep(100);
        let c = await calls(page);
        check(L + 'artist: shuffle(true) then playContext', c.length === 2 && c[0] === 'shuffle true' && /^playContext spotify:artist:/.test(c[1]), c.join());
        check(L + 'and it lands on now playing with shuffle on', (await view(page)) === 'now' && (await page.evaluate(() => wiiu.connect.snapshot.shuffle)));
        await page.evaluate(() => { wiiu.connect.shuffle(false); wiiu.connect.mock.calls.length = 0; });
        await page.click('.tab[data-tab=search]');
        await sleep(80);
        const album = await page.$eval('#lib-body .shelf .ctile .tt1', (e) => e.textContent);
        await tile(album);
        await page.click('.hdr [data-act=hshuffle]');
        await sleep(100);
        c = await calls(page);
        check(L + 'album: shuffle(true) then playContext', c.length === 2 && c[0] === 'shuffle true' && /^playContext spotify:album:/.test(c[1]), c.join());

        // With nothing active the player refuses shuffle: it's asked again once the context plays
        await page.evaluate(() => {
            wiiu.connect.mock.calls.length = 0;
            const real = wiiu.connect.shuffle;
            let first = true;
            wiiu.connect.shuffle = function (on) { if (first) { first = false; wiiu.connect.mock.calls.push('shuffle ' + on); return false; } return real.call(wiiu.connect, on); };
        });
        await page.click('.tab[data-tab=search]');
        await sleep(80);
        await page.click('.hdr [data-act=hshuffle]');
        await sleep(100);
        c = await calls(page);
        check(L + 'a refused shuffle is asked again after the context starts', c.length === 3 && c[0] === 'shuffle true' && /^playContext/.test(c[1]) && c[2] === 'shuffle true', c.join());
        await page.close();
    }
}

check('the page raised no errors', errors.length === 0, errors.join('; '));
await browser.close();
if (failures.length) {
    console.log(failures.length + ' of ' + checks + ' checks failed');
    process.exit(1);
}
console.log('all ' + checks + ' checks passed');
