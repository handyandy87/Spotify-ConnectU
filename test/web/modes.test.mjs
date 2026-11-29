// The Display Mode setting, the TV's header with the GamePad on its own page, the queue's covers, the
// lyrics and video heads' focus rings, every pill's size on the GamePad and the cost of a lyric line
// change, in a headless WebKit against the fake bridge.
//
//   PLAYWRIGHT_DIR=<dir with node_modules/playwright-core> node modes.test.mjs
//
// run.sh sets that up. Needs Node 22 and playwright-core with its WebKit build.
import { createRequire } from 'node:module';
import fs from 'node:fs';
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

async function open(layout, scenario, extra = '', before) {
    const page = await browser.newPage({ viewport: SIZES[layout] });
    page.on('pageerror', (e) => errors.push(e.message));
    if (before) await before(page);
    await page.goto('file://' + path.join(web, `dev.html?auto=0&panel=0&view=${layout}&scenario=${scenario}${extra}`));
    await page.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
    await sleep(120);
    await page.evaluate(() => { const c = wiiu.connect.mock.catalog; c.flush(); c.asked.length = 0; });
    return page;
}
const text = (page, sel) => page.$eval(sel, (e) => e.textContent.trim());

// Display Mode
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await page.evaluate(() => {
        window.__calls = [];
        const real = wiiu.connect.setSetting;
        wiiu.connect.setSetting = (name, value) => { window.__calls.push(name + '=' + value); return real(name, value); };
    });
    await page.click('.tab[data-tab=settings]');
    await sleep(100);
    const row = () => page.evaluate(() => {
        const r = [...document.querySelectorAll('.set-row')].find((e) => e.querySelector('.set-label') && e.querySelector('.set-label').textContent == 'Display Mode');
        if (!r) return null;
        return {
            choices: [...r.querySelectorAll('.set-ctl .wide')].map((b) => b.textContent.trim() + (b.classList.contains('on') ? '*' : '') + (b.disabled ? '!' : '')),
            hint: (r.querySelector('.set-hint') || {}).textContent || '',
            note: (r.querySelector('.set-note') || {}).textContent || ''
        };
    });
    let got = await row();
    check(layout + ' Display Mode starts on Mirrored', got && got.choices.join() === 'Mirrored*,GamePad Optimized', JSON.stringify(got));
    check(layout + ' Display Mode says when it takes effect', got && got.hint === 'Takes effect the next time you open the app', JSON.stringify(got));
    await page.click('[data-act=setdisplay][data-n="1"]');
    await sleep(100);
    got = await row();
    check(layout + ' GamePad Optimized asks the app for gamepad=1', (await page.evaluate(() => window.__calls.join())) === 'gamepad=1', await page.evaluate(() => window.__calls.join()));
    check(layout + ' and shows as chosen', got && got.choices.join() === 'Mirrored,GamePad Optimized*', JSON.stringify(got));
    await page.click('[data-act=setdisplay][data-n="0"]');
    await sleep(100);
    check(layout + ' Mirrored goes back', (await row()).choices.join() === 'Mirrored*,GamePad Optimized' && (await page.evaluate(() => window.__calls.join())) === 'gamepad=1,gamepad=0');
    await page.close();
    const locked = await open(layout, 'playing', '&locked=gamepad');
    await locked.click('.tab[data-tab=settings]');
    await sleep(100);
    const lockedRow = await locked.evaluate(() => {
        const r = [...document.querySelectorAll('.set-row')].find((e) => e.querySelector('.set-label').textContent == 'Display Mode');
        return { choices: [...r.querySelectorAll('.set-ctl .wide')].map((b) => b.disabled), note: (r.querySelector('.set-note') || {}).textContent };
    });
    check(layout + ' a Display Mode that env.txt sets is shown and left alone', lockedRow.choices.join() === 'true,true' && lockedRow.note === 'Set in env.txt', JSON.stringify(lockedRow));
    await locked.close();
}

// A focused tab that isn't open shows its name without moving the bar
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    const tabs = () => page.$$eval('.tab', (t) => t.map((e) => Math.round(e.getBoundingClientRect().left) + ':' + Math.round(e.getBoundingClientRect().width)).join());
    const before = await tabs();
    const shown = await page.evaluate(() => {
        const t = document.querySelector('.tab:not(.active):not([hidden])');
        t.focus();
        const l = t.querySelector('.label');
        return { display: getComputedStyle(l).display, text: l.textContent.trim(), size: parseFloat(getComputedStyle(l).fontSize) };
    });
    check(layout + ' a focused tab that is not open shows its name at the text floor', shown.display !== 'none' && shown.text.length > 0 && shown.size >= 16, JSON.stringify(shown));
    check(layout + ' and the tab bar does not move', (await tabs()) === before);
    await page.close();
}

// The TV's header with the GamePad on its own page
{
    const plain = await open('tv', 'playing');
    const pad = await open('tv', 'playing', '&pad=1');
    const rects = (page) => page.evaluate(() => {
        const r = (s) => { const b = document.querySelector(s).getBoundingClientRect(); return [b.left, b.top, b.width, b.height].map(Math.round).join(','); };
        return { art: r('#art-main'), meta: r('.meta'), now: r('#v-now'), brand: r('#head .brand') };
    });
    const display = (page, sel) => page.$eval(sel, (e) => getComputedStyle(e).display);
    check('tv mirrored: the tab bar shows and there is no header', (await display(plain, '#tabs')) === 'flex' && (await display(plain, '#pad-head')) === 'none');
    check('tv with the GamePad page: the tab bar is gone and the header shows', (await display(pad, '#tabs')) === 'none' && (await display(pad, '#pad-head')) === 'flex');
    const a = await rects(plain), b = await rects(pad);
    check('tv with the GamePad page: the now playing content has not moved', JSON.stringify(a) === JSON.stringify(b), JSON.stringify([a, b]));
    const tabIcon = await plain.$eval('.tab .ico', (e) => Math.round(e.getBoundingClientRect().width));
    const head = await pad.evaluate(() => {
        const h = document.getElementById('pad-head'), i = h.querySelector('.ico'), t = h.querySelector('span');
        const hs = h.getBoundingClientRect(), is = i.getBoundingClientRect(), st = getComputedStyle(t), stage = document.getElementById('stage').getBoundingClientRect();
        const brand = document.querySelector('#head .brand').getBoundingClientRect();
        return { icon: Math.round(is.width), words: t.textContent, upper: st.textTransform, spacing: st.letterSpacing, weight: st.fontWeight,
            left: Math.round(hs.left - stage.left), top: Math.round(hs.top), bottom: Math.round(hs.bottom), brandBottom: Math.round(brand.bottom), viewTop: Math.round(document.getElementById('v-now').getBoundingClientRect().top) };
    });
    check('the header says Now Playing in the tab label style', head.words === 'Now Playing' && head.upper === 'uppercase' && parseFloat(head.spacing) > 0 && head.weight === '600', JSON.stringify(head));
    check('its icon is twice the tab bar\'s', head.icon === 2 * tabIcon, JSON.stringify([head, tabIcon]));
    check('it sits at the content\'s left edge, under the logo', head.left === 0 && head.top >= head.brandBottom - 4, JSON.stringify(head));
    await plain.close();
    await pad.close();
    const gp = await open('gamepad', 'playing');
    check('the GamePad keeps its tabs', (await display(gp, '#tabs')) === 'flex' && (await display(gp, '#pad-head')) === 'none');
    await gp.close();
    const remote = await open('tv', 'playing', '&pad=1');
    await remote.keyboard.press('ArrowUp');
    await sleep(100);
    check('a controller on the TV page brings the tab bar back and the header goes', (await display(remote, '#tabs')) === 'flex' && (await display(remote, '#pad-head')) === 'none');
    await remote.close();
    const lyr = await open('tv', 'playing', '&pad=1');
    await lyr.click('#btn-lyrics');
    await sleep(300);
    check('lyrics on the TV have no header either', (await display(lyr, '#pad-head')) === 'none');
    await lyr.close();
}

// The queue's covers
{
    const counter = async (page) => page.addInitScript(() => {
        const Real = window.Image;
        window.__art = { inflight: 0, max: 0, loads: 0 };
        window.Image = function () {
            const img = new Real();
            const d = Object.getOwnPropertyDescriptor(HTMLImageElement.prototype, 'src');
            let counted = false;
            const done = () => { if (counted) { counted = false; window.__art.inflight--; } };
            img.addEventListener('load', done);
            img.addEventListener('error', done);
            Object.defineProperty(img, 'src', {
                get() { return d.get.call(img); },
                set(v) {
                    if (String(v).indexOf('width%3D%2264%22') >= 0) {
                        counted = true;
                        window.__art.loads++;
                        window.__art.inflight++;
                        window.__art.max = Math.max(window.__art.max, window.__art.inflight);
                    }
                    d.set.call(img, v);
                }
            });
            return img;
        };
    });
    const page = await open('gamepad', 'playing', '&covers=1', counter);
    await sleep(600);
    const rows = await page.evaluate(() => {
        const list = [...document.querySelectorAll('#side-list .row')];
        return { rows: list.length, withUrl: list.filter((r) => r.querySelector('img[data-qart]')).length,
            shown: list.filter((r) => r.querySelector('img.pic.on')).length,
            small: list.every((r) => { const i = r.querySelector('img[data-qart]'); return i && decodeURIComponent(i.getAttribute('data-qart')).indexOf('width="64"') > 0; }) };
    });
    check('the GamePad\'s queue rows have a cover url, the small one', rows.rows >= 6 && rows.withUrl === rows.rows && rows.small, JSON.stringify(rows));
    check('and every one shows its cover once loaded', rows.shown === rows.rows, JSON.stringify(rows));
    const art = await page.evaluate(() => window.__art);
    check('no more than 4 covers load at once', art.max >= 1 && art.max <= 4 && art.inflight === 0, JSON.stringify(art));
    const before = art.loads;
    await page.evaluate(() => wiiu.connect.next());
    await sleep(400);
    const again = await page.evaluate(() => ({ art: window.__art, shown: [...document.querySelectorAll('#side-list .row')].filter((r) => r.querySelector('img.pic.on')).length, rows: document.querySelectorAll('#side-list .row').length }));
    check('a redrawn list takes its covers from the cache', again.art.loads - before <= 1 && again.shown === again.rows, JSON.stringify([before, again]));
    await page.close();
    const none = await open('gamepad', 'playing');
    check('with no cover urls the rows keep the placeholder', await none.evaluate(() => document.querySelectorAll('#side-list img').length === 0 && document.querySelectorAll('#side-list .row').length > 0));
    await none.close();
    // Recently played rows draw the small picture the context was played from.
    const recent = await open('gamepad', 'playing', '', (p) => p.addInitScript(() => {
        localStorage.setItem('connectu.recentPlayed', JSON.stringify([{ uri: 'spotify:album:aaaaaaaaaaaaaaaaaaaaaa', type: 'album', title: 'A', art: 'https://x/300.jpg', thumb: 'https://x/64.jpg' },
            { uri: 'spotify:album:bbbbbbbbbbbbbbbbbbbbbb', type: 'album', title: 'B', art: 'https://x/b300.jpg' }]));
    }));
    await recent.click('.tab[data-tab=music]');
    await sleep(200);
    await recent.click('[data-sec=recent]');
    await sleep(200);
    const wants = await recent.evaluate(() => [...document.querySelectorAll('#v-lib .row .art img')].map((i) => i._want));
    check('Recently played asks for the small picture, else the one it has', wants.join() === 'https://x/64.jpg,https://x/b300.jpg', wants.join());
    await recent.close();
}

// The back and play buttons on the GamePad's lyrics and video heads: focus fills them, nothing is
// drawn outside them, and they sit inside the view centered on the title block.
for (const [name, extra, click, ids] of [['lyrics', '', '#btn-lyrics', ['btn-lyr-back', 'btn-lyr-play']], ['video', '&video=1&videoauto=0&videofs=0', '#btn-video', ['btn-vid-back', 'btn-vid-full']]]) {
    const page = await open('gamepad', 'playing', extra);
    await page.click(click);
    await sleep(500);
    for (const id of ids) {
        await page.focus('#' + id);
        const g = await page.evaluate((id) => {
            const b = document.getElementById(id), cs = getComputedStyle(b), r = b.getBoundingClientRect(), view = b.closest('.view').getBoundingClientRect();
            const head = b.parentNode.querySelector('.txt').getBoundingClientRect();
            return { clearAbove: Math.round(r.top - view.top), clearBelow: Math.round(view.bottom - r.bottom), outline: cs.outlineStyle == 'none' || parseFloat(cs.outlineWidth) === 0,
                shadow: cs.boxShadow, fill: cs.backgroundColor, centerGap: Math.abs((r.top + r.bottom) / 2 - (head.top + head.bottom) / 2) };
        }, id);
        check(name + ' ' + id + ': focus is a fill with no ring or shadow, inside the view', g.outline && g.shadow === 'none' && g.fill === 'rgb(132, 189, 0)' && g.clearAbove >= 6 && g.clearBelow >= 6,
            JSON.stringify(g));
        check(name + ' ' + id + ': centered on the title block', g.centerGap <= 1.5, JSON.stringify(g));
    }
    await page.close();
}

// The focus look on each kind of control, in both layouts: the control's own box fills (light on an
// unselected pill, dark green on one that is selected or white), its text and icons take the fill's
// ink, its box doesn't move, and no outline or outer shadow is drawn. Pills are 36 px on the TV and
// 32 px on the GamePad with a 44 px touch target.
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    const look = (sel) => page.evaluate((sel) => {
        const e = document.querySelector(sel);
        const box = () => { const r = e.getBoundingClientRect(); return [r.left, r.top, r.width, r.height].map(Math.round).join(); };
        e.blur();
        const before = box();
        e.focus();
        const cs = getComputedStyle(e), inks = [...e.querySelectorAll('*')].filter((c) => c.offsetWidth && c.textContent.trim() && c.children.length === 0).map((c) => getComputedStyle(c).color);
        const after = box();
        const pseudo = ['::before', '::after'].map((p) => { const ps = getComputedStyle(e, p); return ps.content !== 'none' && ps.content !== 'normal' ? ps.outlineStyle + '/' + ps.boxShadow + '/' + ps.borderStyle : ''; });
        return { focused: document.activeElement === e, fill: cs.backgroundColor, ink: cs.color, inks: [...new Set(inks)], same: before === after,
            outline: cs.outlineStyle == 'none' || parseFloat(cs.outlineWidth) === 0, shadow: cs.boxShadow, pseudo: pseudo.filter(Boolean) };
    }, sel);
    const GREEN = 'rgb(132, 189, 0)', DARK = 'rgb(53, 80, 0)', LIGHT = 'rgb(251, 255, 255)', INK = 'rgb(17, 17, 17)';
    const want = async (what, sel, fill, ink) => {
        const g = await look(sel);
        check(layout + ' focus ' + what + ': fills ' + fill + ' with ' + ink + ' ink, same box, no ring or shadow',
            g.focused && g.fill === fill && g.ink === ink && g.inks.every((c) => c === ink) && g.same && g.outline && g.shadow === 'none'
            && g.pseudo.every((p) => /^none\/none\/none$/.test(p)), JSON.stringify(g));
    };
    await want('the artist link', '#artist-b', GREEN, INK);
    await want('a tab', '.tab[data-tab="browse"]', GREEN, INK);
    await want('the highlighted tab', '.tab.active', GREEN, INK);
    await want('a control button', '#btn-next', GREEN, INK);
    if (layout === 'tv')
        await want('a chip', '#chip-device', LIGHT, INK);
    await page.click('.tab[data-tab="music"]');
    await sleep(300);
    await page.evaluate(() => wiiu.connect.mock.catalog.flush());
    await sleep(300);
    await want('an unselected pill', '.seg:not(.on)', LIGHT, INK);
    await want('the selected pill', '.seg.on', DARK, LIGHT);
    await want('a row', '.lib-body .row-main', GREEN, INK);
    const pills = await page.evaluate(() => [...document.querySelectorAll('.seg')].map((e) => {
        const cs = getComputedStyle(e), after = getComputedStyle(e, '::after');
        return { h: e.getBoundingClientRect().height, target: e.getBoundingClientRect().height - parseFloat(after.top) - parseFloat(after.bottom), border: cs.borderTopWidth,
            radius: parseFloat(cs.borderTopLeftRadius) * 2 >= e.getBoundingClientRect().height, fill: cs.backgroundColor, ink: cs.color, on: e.classList.contains('on') };
    }));
    await page.evaluate(() => document.activeElement.blur());
    const blurred = await page.evaluate(() => [...document.querySelectorAll('.seg')].map((e) => [getComputedStyle(e).backgroundColor, getComputedStyle(e).color, e.classList.contains('on')]));
    check(layout + ' pills: ' + (layout === 'tv' ? 36 : 32) + ' px, fully round, no border, 44 px to touch', pills.every((p) => p.h === (layout === 'tv' ? 36 : 32) && p.target === 44 && p.border === '0px' && p.radius),
        JSON.stringify(pills));
    check(layout + ' pills: unselected #222222 with #fbffff, selected #84bd00 with #111',
        blurred.every(([fill, ink, on]) => on ? fill === GREEN && ink === INK : fill === 'rgb(34, 34, 34)' && ink === LIGHT), JSON.stringify(blurred));
    await page.click('.tab[data-tab="settings"]');
    await sleep(300);
    await want('a selected setting', '#set-list .wide.on', DARK, LIGHT);
    await want('a setting', '#set-list .wide:not(.on)', GREEN, INK);
    await page.click('#btn-devices');
    await sleep(300);
    await want('a device', '#dev-list .dev.other', GREEN, INK);
    await page.click('.tab[data-tab="search"]');
    await sleep(300);
    const q = await look('#q');
    check(layout + ' focus the search field: dark green with light text, no ring', q.fill === DARK && q.ink === LIGHT && q.outline && q.shadow === 'none' && q.same, JSON.stringify(q));
    await page.close();
}

// Every pill on the GamePad is drawn 32 px high with a touch target of at least 44
{
    const sel = '.pill, .vid-pill, .here-pill, #btn-here, .seg, .wide';
    const measure = (page) => page.evaluate((sel) => {
        const out = [];
        for (const e of document.querySelectorAll(sel)) {
            if (e.closest('[hidden]') || !e.offsetWidth || !e.offsetHeight) continue;
            const r = e.getBoundingClientRect(), after = getComputedStyle(e, '::after');
            const reach = after.content !== 'none' && after.position === 'absolute' ? Math.round(r.height - parseFloat(after.top) - parseFloat(after.bottom)) : Math.round(r.height);
            out.push({ what: (e.id || e.className || e.tagName) + ':' + e.textContent.trim().slice(0, 18), h: Math.round(r.height * 10) / 10, reach, upper: getComputedStyle(e).textTransform });
        }
        return out;
    }, sel);
    const states = [
        ['now', 'playing', '&video=1&videoauto=0&videofs=0', null], ['play here', 'elsewhere', '', null], ['your music', 'playing', '', async (p) => { await p.click('.tab[data-tab=music]'); await sleep(250); }],
        ['queue', 'queue-edit', '', async (p) => { await p.click('.tab[data-tab=queue]'); await sleep(250); }],
        ['settings', 'playing', '', async (p) => { await p.click('.tab[data-tab=settings]'); await sleep(250); }],
        ['devices', 'playing', '', async (p) => { await p.click('.tab[data-tab=settings]'); await sleep(150); await p.click('#btn-devices'); await sleep(250); }],
        ['sleep menu', 'playing', '', async (p) => { await p.click('.tab[data-tab=settings]'); await sleep(150); await p.click('#btn-sleep-set'); await sleep(250); }],
        ['album', 'playing', '', async (p) => { await p.focus('#album-b'); await p.keyboard.press('Enter'); await sleep(120); await p.evaluate(() => wiiu.connect.mock.catalog.flush()); await sleep(250); }],
        ['video', 'playing', '&video=1&videoauto=0&videofs=0', async (p) => { await p.click('#btn-video'); await sleep(400); }],
        ['pairing', 'pairing', '', null], ['error', 'error', '', null]
    ];
    const seen = new Set();
    for (const [name, scenario, extra, go] of states) {
        const page = await open('gamepad', scenario, extra);
        if (go) await go(page);
        const list = await measure(page);
        for (const p of list) seen.add(p.what);
        const bad = list.filter((p) => Math.abs(p.h - 32) > 0.6 || p.reach < 44 || (p.upper !== 'none' && /(wide|seg)/.test(p.what)));
        check('GamePad ' + name + ': every pill is 32 px with a target of 44 or more (' + list.length + ' measured)', bad.length === 0, JSON.stringify(bad));
        await page.close();
    }
    check('the pill audit reaches the chips, the settings pills, Play here and Switch to video', ['seg', 'btn-here', 'btn-video', 'wide'].every((w) => [...seen].some((s) => s.indexOf(w) >= 0)), [...seen].join(' | '));
}

// A lyric line change
{
    const css = fs.readFileSync(path.join(web, 'page.css'), 'utf8');
    check('lyric changes have no intermediate paint frames', !/(#lyr-list|\.line)\s*\{[^}]*\b(transition|animation|will-change)\s*:/.test(css));
    check('the lyrics don\'t use smooth scrolling', !/scroll-behavior\s*:\s*smooth/.test(css));
    for (const layout of ['gamepad', 'tv']) {
        const page = await open(layout, 'playing');
        await page.click('#btn-lyrics');
        await sleep(500);
        const r = await page.evaluate(async () => {
            wiiu.connect.mock.holdPosition(true);
            const stats = { reads: 0, flushes: 0 };
            let dirty = false;
            for (const proto of [HTMLElement.prototype, Element.prototype])
                for (const n of ['offsetTop', 'offsetHeight', 'offsetWidth', 'clientHeight']) {
                    const d = Object.getOwnPropertyDescriptor(proto, n);
                    if (d && d.get) Object.defineProperty(proto, n, { configurable: true, get() { stats.reads++; if (dirty) { stats.flushes++; dirty = false; } return d.get.call(this); } });
                }
            const cn = Object.getOwnPropertyDescriptor(Element.prototype, 'className');
            Object.defineProperty(Element.prototype, 'className', { configurable: true, get: cn.get, set(v) { if (this.className !== v) dirty = true; cn.set.call(this, v); } });
            const states = [];
            for (let i = 0; i < 4; i++) {
                stats.reads = stats.flushes = 0;
                wiiu.connect.seek(10000 + 15000 * i + 50);
                await new Promise((r) => setTimeout(r, 250));
                const lines = [...document.querySelectorAll('#lyr-list .line')];
                states.push({ i, flushes: stats.flushes, reads: stats.reads, active: lines.map((l, k) => l.classList.contains('active') ? k : -1).filter((k) => k >= 0).join(), near: lines.filter((l) => l.classList.contains('near')).length });
            }
            return states;
        });
        check(layout + ' a line change reads no layout and forces none', r.every((s) => s.flushes === 0 && s.reads === 0), JSON.stringify(r));
        check(layout + ' and still has one active line, the right one, with its neighbors near', r.every((s) => s.active === String(s.i) && s.near === (s.i === 0 ? 1 : 2)), JSON.stringify(r));
        // Out of sight the lines are not touched, and they are right when the view comes back.
        await page.click('#btn-lyr-back');
        await sleep(200);
        const hidden = await page.evaluate(async () => {
            wiiu.connect.seek(10000 + 15000 * 4 + 50);
            await new Promise((r) => setTimeout(r, 200));
            return [...document.querySelectorAll('#lyr-list .line')].map((l) => l.className).join('|');
        });
        check(layout + ' with the view hidden the lines are left alone', hidden.split('|')[3] === 'line active' && hidden.indexOf('active') === hidden.lastIndexOf('active'), hidden);
        await page.click('#btn-lyrics');
        await sleep(300);
        const back = await page.evaluate(() => [...document.querySelectorAll('#lyr-list .line')].map((l, k) => l.classList.contains('active') ? k : -1).filter((k) => k >= 0).join());
        check(layout + ' back in view the active line is the current one', back === '4', back);
        await page.close();
    }
}

await browser.close();
for (const e of errors) { failures.push('page error: ' + e); console.log('FAIL page error: ' + e); }
if (failures.length) {
    console.log(failures.length + ' of ' + checks + ' checks failed');
    process.exit(1);
}
console.log('all ' + checks + ' checks passed');
