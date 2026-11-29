// Emoji from Spotify never reach the page: the fake bridge's ?emoji=1 puts them in the first track, its
// first lyric line, the first playlist and a device, and the page shows and posts them stripped, with the
// © and the rest of the text kept. Headless WebKit.
//
//   PLAYWRIGHT_DIR=<dir with node_modules/playwright-core> node emoji.test.mjs
//
// RENDER_DIR=<dir> saves the playlist header with emoji.js and without it (before.png, after.png).
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const web = path.resolve(here, '..', '..', 'data', 'web');
const require = createRequire((process.env.PLAYWRIGHT_DIR || process.cwd()) + '/');
const { webkit } = require('playwright-core');
const renders = process.env.RENDER_DIR || '';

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
// Any pictograph but the text symbols emoji.js keeps, and any joiner, variation selector, keycap,
// regional indicator or tag left in the text.
const EMOJI = /(?![\u00A9\u00AE\u2122\u2196-\u2199\u2600-\u2603\u260E\u261D\u2640\u2642\u2660\u2663\u2665\u2666\u27A1\u3299])[\p{Extended_Pictographic}\u200D\uFE0E\uFE0F\u20E3\u{1F1E6}-\u{1F1FF}\u{E0020}-\u{E007F}]/u;
const browser = await webkit.launch();
const errors = [];

async function open(layout, strip) {
    const size = layout === 'tv' ? { width: 1280, height: 720 } : { width: 854, height: 480 };
    const page = await browser.newPage({ viewport: size });
    page.on('pageerror', (e) => errors.push(e.message));
    if (!strip) await page.route('**/emoji.js', (r) => r.fulfill({ body: '', contentType: 'text/javascript' }));
    await page.goto('file://' + path.join(web, `dev.html?auto=0&panel=0&view=${layout}&scenario=playing&emoji=1`));
    await page.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
    await sleep(120);
    return page;
}
async function flush(page) {
    for (let i = 0; i < 8; i++) {
        const n = await page.evaluate(() => wiiu.connect.mock.catalog.flush());
        await sleep(50);
        if (!n) break;
    }
}
async function playlistHeader(page) {
    await page.click('.tab[data-tab=playlists]');
    await sleep(60);
    await flush(page);
    await page.evaluate(() => {
        const li = Array.from(document.querySelectorAll('#lib-body li.row:not([hidden])')).find((e) => /^EDM 2026/.test(e.querySelector('.t').textContent));
        if (li) li.querySelector('.row-main').click();
    });
    await sleep(60);
    await flush(page);
    return page.evaluate(() => ({ title: (document.querySelector('.hdr .ht') || {}).textContent, desc: (document.querySelector('.hdr .hd') || {}).textContent }));
}

for (const layout of ['tv', 'gamepad']) {
    let page = await open(layout, true);
    const now = await page.evaluate(() => ({ title: document.getElementById('title-b').textContent, artist: document.getElementById('artist-b').textContent,
        album: document.getElementById('album-b').textContent, page: document.getElementById('app').textContent }));
    check(layout + ' now playing: the title has no emoji', now.title === 'Copper Hours', now.title);
    check(layout + ' now playing: the artist has no flag', now.artist === 'Marlow Vale', now.artist);
    check(layout + ' now playing: the album loses the family and keeps its ©', now.album === 'Glasshouse Weather \u00a9 2026', now.album);
    check(layout + ' now playing: nothing on the page is an emoji', !EMOJI.test(now.page), now.page.match(EMOJI));

    await page.evaluate(() => {
        window.__posts = [];
        wiiu.community = { version: 2, revival: 'juxt', name: '', open() { return Promise.resolve({ result: 'opened', reason: '' }); },
            post(o) { window.__posts.push(o); return Promise.resolve({ ok: true, result: 'posted', reason: '', retryMs: 0, field: '', passed: [], unsupported: [] }); } };
        wiiu.connect.onevent('state', { state: wiiu.connect.snapshot.state });
    });
    await sleep(80);
    await page.click('#btn-miiverse');
    await page.click('#btn-share-yes');
    await sleep(500);
    const sent = await page.evaluate(() => window.__posts.map((p) => p.text));
    check(layout + ' miiverse post: the text has no emoji', sent.length === 1 && sent[0] === "I'm listening to Marlow Vale - Copper Hours", JSON.stringify(sent));

    await page.click('#btn-lyrics');
    await sleep(80);
    await page.evaluate(() => wiiu.connect.mock.flushLyrics && wiiu.connect.mock.flushLyrics());
    await sleep(120);
    const lines = await page.$$eval('#lyr-list .line', (l) => l.map((e) => e.textContent));
    check(layout + ' lyrics: the first line lost its emoji', lines.length > 0 && !EMOJI.test(lines.join('|')) && lines[0] === lines[0].trim() && !/ {2}/.test(lines[0]), lines[0]);

    await page.close();
    page = await open(layout, true);
    await page.click('.tab[data-tab=settings]');
    await sleep(60);
    await page.click('#btn-devices');
    await sleep(120);
    const dev = await page.evaluate(() => document.getElementById('app').textContent);
    check(layout + ' devices: the speaker name lost its emoji', /Living Room Speaker/.test(dev) && !EMOJI.test(dev), dev.match(EMOJI));
    await page.close();

    const lib = await open(layout, true);
    const h = await playlistHeader(lib);
    check(layout + ' playlist header: title and description stripped, spaces collapsed', h.title === 'EDM 2026' &&
        h.desc === 'Home is where the main stage is featuring Martin Garrix', JSON.stringify(h));
    if (renders && layout === 'tv') await lib.locator('.hdr').screenshot({ path: path.join(renders, 'connect-playlist-after.png') });

    await lib.close();
}

// The same page without emoji.js shows them, so the checks above prove the strip and not the data.
{
    const page = await open('tv', false);
    const raw = await page.evaluate(() => document.getElementById('title-b').textContent);
    check('without emoji.js: the title still has its emoji', EMOJI.test(raw), raw);
    const h = await playlistHeader(page);
    check('without emoji.js: the description has the hearts', /\u{1F499}/u.test(h.desc || ''), JSON.stringify(h));
    if (renders) await page.locator('.hdr').screenshot({ path: path.join(renders, 'connect-playlist-before.png') });
    await page.close();
}
check('no page errors', errors.length === 0, errors.join('; '));

await browser.close();
console.log(checks + ' checks, ' + failures.length + ' failed');
process.exit(failures.length ? 1 : 0);
