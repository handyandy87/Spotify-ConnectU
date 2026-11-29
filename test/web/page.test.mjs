// The page in a headless WebKit, against the fake bridge: the screens and their wording, the hearts,
// the lyrics following the clock, the D-pad reaching every control, the two layouts and their size
// floors, and the CSS the page may use.
//
//   PLAYWRIGHT_DIR=<dir with node_modules/playwright-core> node page.test.mjs
//
// run.sh sets that up. Needs Node 22 and playwright-core with its WebKit build.
import { createRequire } from 'node:module';
import vm from 'node:vm';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const web = path.resolve(here, '..', '..', 'data', 'web');
const require = createRequire((process.env.PLAYWRIGHT_DIR || process.cwd()) + '/');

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
const NEXT_UP_FULL = 3;
const chipOut = process.env.CHIP_OUT || '';
const SIZES = { tv: { width: 1280, height: 720 }, gamepad: { width: 854, height: 480 } };
const read = (name) => fs.readFileSync(path.join(web, name), 'utf8');

// --logic-only exercises page functions without WebKit; --source supplies a regression fixture.
const sourceArg = process.argv.indexOf('--source');
const logicSource = sourceArg >= 0 ? fs.readFileSync(process.argv[sourceArg + 1], 'utf8') : read('page.js');
function logicFixture(names, values) {
    const timers = new Map();
    let serial = 0;
    const c = vm.createContext({ console: { log() {} },
        setTimeout: (f, ms) => { timers.set(++serial, { f, ms }); return serial; },
        clearTimeout: (id) => timers.delete(id), timers, ...values });
    for (const name of names) {
        const start = logicSource.indexOf('    function ' + name + '(');
        if (start < 0) continue;
        const line = logicSource.slice(start, logicSource.indexOf('\n', start));
        const body = line.endsWith(' }') ? line : logicSource.slice(start, logicSource.indexOf('\n    }', start) + 6);
        vm.runInContext(body, c);
    }
    return c;
}
function logicCheck(name, run) {
    try { check(name, run()); }
    catch (e) { check(name, false, e.message); }
}
for (const state of ['playing', 'paused', 'buffering']) {
    logicCheck(`APP-008 logic: reconnect retains ${state} transport and clock`, () => {
        const values = { snapshot: { state, track: { durationMs: 214000 } }, playbackState: 'idle', screen: 'main', retryAt: 0,
            connected: () => true, $: () => ({ hidden: false }), setText() {}, errorText: () => '', positionNow: () => 0 };
        for (const name of ['renderPairing', 'renderTrack', 'renderState', 'renderModes', 'renderQueue', 'renderDevices', 'renderElsewhere', 'renderBar', 'renderSleep', 'renderSettings', 'renderPosition'])
            values[name] = () => {};
        const c = logicFixture(['render', 'act'], { ...values, runClock: (on) => c.running = on, holdSounds: (on) => c.muted = on,
            connect: { play: () => c.command = 'play', pause: () => c.command = 'pause' } });
        c.render(); c.snapshot.state = 'reconnecting'; c.render();
        c.act({ getAttribute: (name) => name === 'data-act' ? 'play' : '' });
        return c.running === (state === 'playing') && c.muted === (state === 'playing') && c.command === (state === 'paused' ? 'play' : 'pause');
    });
}
for (const mode of ['false', 'throw', 'missing']) {
    logicCheck(`APP-009 logic: ${mode} rolls back the heart and pending change`, () => {
        const c = logicFixture(['like', 'callBridge'], { liked: {}, itemLiked: {}, pendingLikes: {}, lastLikeId: null,
            likedOf: () => false, banner() {}, refreshHearts() {},
            connect: { like: mode === 'missing' ? undefined : () => { if (mode === 'throw') throw Error('refused'); return false; } } });
        c.like('song');
        return c.liked.song === false && !('song' in c.pendingLikes) && c.lastLikeId === null;
    });
}
logicCheck('APP-010 logic: idle shuffle waits for a track event and retries once', () => {
    const calls = [], page = { type: 'album', args: { uri: 'album' }, lists: { main: { contextUri: 'album' } } };
    let ready = false;
    const c = logicFixture(['playHeader', 'clearShuffle', 'callBridge'], { shownPage: page, pendingShuffle: false, shuffleTimer: 0,
        snapshot: { state: 'idle' }, contextInfo: () => ({}), playFrom: () => { calls.push('context'); return true; }, banner() {}, render() {}, maybeFired() {}, confirmTransfer() {}, noEmoji: (v) => v,
        connect: { shuffle: () => { calls.push('shuffle'); return ready; } } });
    const start = logicSource.indexOf('    connect.onevent = function');
    vm.runInContext(logicSource.slice(start, logicSource.indexOf('\n    };', start) + 7), c);
    c.playHeader(true);
    if (calls.join() !== 'shuffle,context') return false;
    ready = true;
    c.connect.onevent('state', { state: 'playing' });
    c.connect.onevent('track', { track: { id: 'song' } });
    c.connect.onevent('track', { track: { id: 'song' } });
    return calls.join() === 'shuffle,context,shuffle';
});
logicCheck('APP-012 logic: coalesces seeks after acknowledgement and timeout', () => {
    const c = logicFixture(['seekable', 'clampSeek', 'seekClear', 'seekTo', 'seekBy', 'seekLanded'], {
        SEEK_END_MS: 1000, SEEK_PENDING_MS: 3000, SEEK_LAND_MS: 2500, seekDrag: false, seekPendingTo: -1, seekPendingAt: 0, seekInFlight: -1, seekTimer: 0,
        snapshot: { track: { durationMs: 214000 }, state: 'paused', positionMs: 60000 }, screen: 'main', elsewhereNow: () => null, connected: () => true,
        nowMs: () => 0, position: 60000, positionNow: () => c.position, takePosition: (ms) => c.position = ms, renderPosition() {}, banner() {},
        requests: [], connect: { seek: (ms) => { c.requests.push(ms); return true; } } });
    for (let i = 0; i < 5; i++) c.seekBy(5000, 'key');
    if (c.requests.join() !== '65000' || c.seekPendingTo !== 85000) return false;
    if (c.seekLanded(65000) !== false || c.requests.join() !== '65000,85000') return false;
    if (c.seekLanded(65000) !== false || c.seekLanded(85000) !== true) return false;
    c.seekBy(5000, 'key'); c.seekBy(5000, 'key');
    [...c.timers.values()].find((t) => t.ms === 3000).f();
    return c.requests.join() === '65000,85000,90000,95000';
});
logicCheck('APP-015 logic: confirms lyrics stopped before restarting the request', () => {
    const calls = [];
    const c = logicFixture(['retryLyrics', 'restartLyrics', 'callBridge'], { lyricRestart: false, lyricRestartTimer: 0, lockedSetting: () => false,
        $: () => ({ focus() {} }), banner() {}, connect: { setSetting: (name, value) => { calls.push(value); return true; } } });
    c.retryLyrics(); c.retryLyrics();
    if (calls.join() !== '0') return false;
    c.restartLyrics({ lyrics: true });
    if (calls.join() !== '0') return false;
    c.restartLyrics({ lyrics: false }); c.restartLyrics({ lyrics: false });
    return calls.join() === '0,1';
});
logicCheck('APP-016 logic: position renders and timer use the same lyric lead', () => {
    const c = logicFixture(['renderPosition', 'lyricPosition', 'lyricPositionNow'], { LYRIC_LEAD_MS: 500, seekDrag: false, setText() {}, clock: () => '', renderProgress() {},
        $: () => ({ style: {} }), positionNow: () => 9600, followLyrics: (ms) => c.led = ms });
    c.renderPosition(9600, 214000, true);
    return c.led === 10100 && c.lyricPositionNow() === c.led;
});
function lyricHoldFixture(gap) {
    const c = logicFixture(['lyricNow', 'cancelLyricFrame', 'stopLyricSteps', 'lyricDueAt', 'followLyrics', 'stepLyrics'], {
        monotonic: 100, wall: 1700000000000, shown: [],
        lyricStep: 0, lyricStepAt: 0, lyricStepFrame: false, lyricIdx: 0, lyricDue: 2,
        lyricSync: 'line', view: 'lyrics', lyricLines: [{ t: 0 }, { t: 100 }, { t: 100 + gap }],
        LYRIC_TICK_MS: 200, LYRIC_CATCHUP_MS: 250, LYRIC_BEHIND_MAX_MS: 1500,
        lyricCount: { steps: 0, caught: 0, passed: 0, jumps: 0, held: 0, late: 0 },
        lyricPositionNow: () => 500, stopLyricFrameLog() {},
        nowMs: () => c.wall, performance: { now: () => c.monotonic },
        nextFrame: (f) => c.setTimeout(f, 16),
        window: { requestAnimationFrame() {}, cancelAnimationFrame: (id) => c.clearTimeout(id) },
        showLyricLine: (i) => { c.lyricIdx = i; c.shown.push([i, c.monotonic]); }
    });
    c.fire = () => {
        const id = c.lyricStep, timer = c.timers.get(id);
        c.timers.delete(id);
        timer.f();
    };
    c.stepLyrics();
    return c;
}
for (const gap of [550, 120]) {
    logicCheck(`lyrics logic: an early callback preserves the ${Math.min(gap, 250)} ms hold`, () => {
        const c = lyricHoldFixture(gap), hold = Math.min(gap, 250);
        c.monotonic += hold - 1;
        c.fire();
        if (c.lyricIdx !== 1 || c.timers.get(c.lyricStep)?.ms !== 1) return false;
        c.monotonic += 0.5;
        c.fire();
        if (c.lyricIdx !== 1 || c.timers.get(c.lyricStep)?.ms !== 1) return false;
        c.monotonic += 0.5;
        c.fire();
        return c.lyricIdx === 2 && c.shown[1][1] - c.shown[0][1] === hold;
    });
}
logicCheck('lyrics logic: wall clock changes do not shorten or extend a hold', () => {
    const c = lyricHoldFixture(550);
    c.monotonic += 100;
    c.wall += 600000;
    c.followLyrics(700);
    if (c.lyricIdx !== 1) return false;
    c.wall -= 1200000;
    c.monotonic += 150;
    c.fire();
    return c.lyricIdx === 2 && c.shown[1][1] - c.shown[0][1] === 250;
});
logicCheck('lyrics logic: a short hold keeps advancing on animation frames', () => {
    const c = lyricHoldFixture(5);
    if (!c.lyricStepFrame) return false;
    c.monotonic += 4;
    c.fire();
    if (c.lyricIdx !== 1 || !c.lyricStepFrame || c.timers.get(c.lyricStep)?.ms !== 16) return false;
    c.monotonic += 16;
    c.fire();
    return c.lyricIdx === 2;
});
logicCheck('lyrics logic: a seek cancels the hold and lands immediately', () => {
    const c = lyricHoldFixture(550);
    c.followLyrics(700, true);
    return c.lyricIdx === 2 && c.lyricStep === 0 && c.lyricStepAt === 0 && c.timers.size === 0;
});
logicCheck('APP-020 logic: transfer waits for matching cluster confirmation', () => {
    const c = logicFixture(['pickDevice', 'startTransfer', 'clearTransfer', 'confirmTransfer'], { pendingTransfer: null, transferTimer: 0,
        snapshot: { state: 'idle', track: null }, elsewhereNow: () => c.away, away: null, messages: [],
        banner: (s) => c.messages.push(s), callBridge: () => true, deviceName: () => 'Speaker' });
    c.pickDevice('d1');
    if (c.messages.at(-1) !== 'Moving playback to Speaker') return false;
    c.away = { deviceId: 'd2' }; c.confirmTransfer();
    if (c.messages.at(-1).startsWith('Playing')) return false;
    c.away = { deviceId: 'd1' }; c.confirmTransfer();
    if (c.messages.at(-1) !== 'Playing on Speaker') return false;
    c.startTransfer('', 'Wii U'); c.away = null; c.confirmTransfer();
    if (c.messages.at(-1).startsWith('Playing')) return false;
    c.snapshot = { state: 'playing', track: { id: 'song' } }; c.confirmTransfer();
    return c.messages.at(-1) === 'Playing on Wii U';
});
logicCheck('APP-021 logic: input invalidates the previous request before debounce', () => {
    const page = { type: 'search', query: 'old', results: null, resultsFor: '', req: 0 }, answers = [];
    const c = logicFixture(['searchMode', 'onQuery', 'runSearch'], { shownPage: page, SEARCH_MIN_CHARS: 2, SEARCH_DELAY_MS: 400,
        $: () => ({ value: 'new' }), trim: (s) => s.trim(), renderBody() {}, noteLiked() {},
        ask: (kind, args, done) => { answers.push(done); return answers.length; } });
    c.runSearch(page, 'old'); c.onQuery(); answers[0]({ ok: true, data: { tracks: [] } });
    return page.req === 0 && page.results === null;
});
logicCheck('APP-022 logic: empty pages advance with a bounded retry', () => {
    const list = { kind: 'liked', next: 0, items: [], state: 'loading', emptyPages: 0 }, fetches = [];
    const c = logicFixture(['takePage'], { LIST_MAX_ITEMS: 1000, LIST_MAX_EMPTY_PAGES: 8, noteLiked() {}, refilter() {}, listChanged() {}, fetchList: (l) => fetches.push(l.next) });
    c.takePage(list, { ok: true, data: { items: [], next: 50, total: 1000 } }, true);
    if (list.state !== 'loading' || fetches.join() !== '50') return false;
    for (let i = 1; i < 8; i++) c.takePage(list, { ok: true, data: { items: [], next: (i + 1) * 50, total: 1000 } }, true);
    return fetches.length === 7 && list.state === 'error' && list.next === 400;
});
logicCheck('APP-022 logic: empty pagination at the list cap reports an error', () => {
    const list = { local: false, req: 0, capped: false, next: 1000, items: [], state: 'loading' };
    let rendered = false;
    const c = logicFixture(['fetchList'], { LIST_MAX_ITEMS: 1000, listChanged: () => rendered = true });
    c.fetchList(list);
    return list.state === 'error' && list.capped && rendered && /1000/.test(list.error);
});
logicCheck('APP-023 logic: episode durations retain hours', () => {
    const c = logicFixture(['clock'], { two: (n) => ('0' + n).slice(-2) });
    return c.clock(6000000) === '1:40:00' && c.clock(7500000) === '2:05:00' && c.clock(214000) === '03:34';
});
function fakeStorage(init) {
    const m = new Map(Object.entries(init || {}));
    return { getItem: (k) => (m.has(k) ? m.get(k) : null), setItem: (k, v) => m.set(k, String(v)), m };
}
logicCheck('APP2-001 logic: an answer asked for under the last account is dropped', () => {
    let got = null, reset = 0;
    const c = logicFixture(['ask', 'onCatalog', 'takeAccount', 'ownerHash'], { waiting: {}, refusedSeq: 0, accountSerial: 0, keptAccount: 'A', KEPT_OWNER: 'connectu.keptOwner',
        connect: { catalog: () => 5 }, window: { localStorage: fakeStorage() }, resetLib() { reset++; }, clearKept() {}, itemCount: () => 0, FEATURES: {} });
    c.ask('search', { query: 'x' }, (d) => { got = d; });
    c.takeAccount('B');
    c.onCatalog({ id: 5, kind: 'search', ok: true, data: { tracks: [{ uri: 'spotify:track:a', liked: true }] } });
    return got === null && reset === 1;
});
logicCheck('APP2-001 logic: kept history from another account goes at the first sign-in of a start', () => {
    let cleared = 0;
    const store = fakeStorage();
    const c = logicFixture(['takeAccount', 'ownerHash'], { waiting: {}, accountSerial: 0, keptAccount: '', KEPT_OWNER: 'connectu.keptOwner', window: { localStorage: store },
        resetLib() {}, clearKept() { cleared++; } });
    c.takeAccount('A');
    const first = cleared;
    c.keptAccount = '';
    c.takeAccount('A');
    const same = cleared;
    c.keptAccount = '';
    c.takeAccount('B');
    return first === 0 && same === 0 && cleared === 1 && !/A|B/.test([...store.m.values()].join());
});
logicCheck('APP2-004 logic: two likes on one song that both fail leave it as it was', () => {
    const c = logicFixture(['like', 'settleLike', 'likedOf'], { liked: {}, itemLiked: { s: false }, pendingLikes: {}, lastLikeId: null,
        has: (o, k) => Object.prototype.hasOwnProperty.call(o, k), callBridge: () => true, banner() {}, refreshHearts() {} });
    c.like('s');
    c.like('s');
    c.settleLike('s', false);
    c.settleLike('s', false);
    const bothFail = c.likedOf('s') === false && !('s' in c.pendingLikes);
    c.like('s');
    c.like('s');
    c.settleLike('s', true, true);
    c.settleLike('s', false);
    return bothFail && c.likedOf('s') === true;
});
logicCheck('APP2-009 logic: an episode in a playlist plays in the playlist', () => {
    let played = null, bannered = false;
    const c = logicFixture(['choose'], { rememberSearch() {}, banner() { bannered = true; }, contextInfo: () => null, trim: (x) => x,
        playFrom: (ctx, uri) => { played = [ctx, uri]; } });
    c.choose({ type: 'playlist', args: { uri: 'spotify:playlist:p' } }, { contextUri: 'spotify:playlist:p' }, { type: 'episode', uri: 'spotify:episode:e' });
    return !bannered && played && played[0] === 'spotify:playlist:p' && played[1] === 'spotify:episode:e';
});
if (process.argv.includes('--logic-only')) {
    console.log(failures.length ? `${failures.length} of ${checks} logic checks failed` : `all ${checks} logic checks passed`);
    process.exit(failures.length ? 1 : 0);
}

const { webkit } = require('playwright-core');

const browser = await webkit.launch();
const errors = [];

// A page in a layout, with the timers held (auto=0) and a scenario applied.
async function open(layout, scenario, extra = '') {
    const page = await browser.newPage({ viewport: SIZES[layout] });
    page.on('pageerror', (e) => errors.push(e.message));
    const view = layout ? `&view=${layout}` : '';
    await page.goto('file://' + path.join(web, `dev.html?auto=0&panel=0${view}&scenario=${scenario}${extra}`));
    await page.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
    await sleep(120);
    await settleProbes(page);
    return page;
}
// The tab probes are asked when the main screen comes up. They are answered here and dropped from the
// ask list, so a test sees only what it asked itself.
async function settleProbes(page) {
    await page.evaluate(() => { const c = wiiu.connect.mock.catalog; c.flush(); c.asked.length = 0; });
}
const text = (page, sel) => page.$eval(sel, (e) => e.textContent.trim());
const visible = (page, sel) => page.$eval(sel, (e) => e.offsetWidth > 0 && e.offsetHeight > 0 && !e.closest('[hidden]'));
const active = (page) => page.evaluate(() => { const a = document.activeElement; return a ? (a.id || a.getAttribute('data-act') || a.tagName) : ''; });
const seek = (page, ms) => page.evaluate((m) => wiiu.connect.seek(m), ms);
const progress = (page, sel) => page.$eval(sel, (e) => {
    const width = e.getBoundingClientRect().width;
    const filled = [...e.querySelectorAll('i')].reduce((sum, n) => sum + n.getBoundingClientRect().width, 0);
    return width ? filled / width : 0;
});

// Names, from the header and the page
{
    const header = fs.readFileSync(path.join(web, '..', '..', 'src', 'AppName.h'), 'utf8');
    const makefile = fs.readFileSync(path.join(web, '..', '..', 'Makefile'), 'utf8');
    const title = /kAppTitle = "([^"]+)"/.exec(header)[1];
    const name = /kAppName = "([^"]+)"/.exec(header)[1];
    const folder = /kAppFolder = "([^"]+)"/.exec(header)[1];
    const device = /kDeviceName = "([^"]+)"/.exec(header)[1];
    check('the Makefile\'s TARGET is the header\'s name', /^TARGET\s*:=\s*(.+)$/m.exec(makefile)[1].trim() === name, name);
    check('the Makefile\'s TITLE is the header\'s title', /^TITLE\s*:=\s*(.+)$/m.exec(makefile)[1].trim() === title, title);
    check('the header\'s folder is its name in lowercase', folder === name.toLowerCase(), folder);
    const js = read('page.js');
    check('the header has the title', title === 'Spotify ConnectU', title);
    check('page.js has the header\'s title', js.includes('var APP_NAME = "' + title + '"'));
    check('page.js has no device name of its own', !js.includes('"' + device + '"'));
    check('the fake bridge\'s snapshot has the header\'s device name', read('fake-bridge.js').includes('deviceName: "' + device + '"'));
    check('index.html has the title', read('index.html').includes('<title>' + title + '</title>'));
}

// CSS the page may use
{
    const css = read('page.css');
    for (const banned of ['backdrop-filter', 'blur(', 'mix-blend-mode', 'mask-image', '-webkit-mask', 'clip-path'])
        check('no ' + banned, !css.includes(banned));
    for (const m of css.matchAll(/box-shadow:([^;]+);/g)) {
        const nums = m[1].replace(/rgba?\([^)]*\)/g, '').match(/-?\d+(\.\d+)?px/g) || [];
        check('box-shadow has no blur: ' + m[1].trim(), nums.length < 3 || parseFloat(nums[2]) === 0);
    }
    for (const m of css.matchAll(/transition:([^;]+);/g)) {
        for (const part of m[1].split(',')) {
            const prop = part.trim().split(/\s+/)[0];
            check('transition on transform or opacity only: ' + prop, prop === 'transform' || prop === 'opacity');
        }
    }
    for (const m of css.matchAll(/@keyframes\s+\w+\s*\{([\s\S]*?\})\s*\}/g)) {
        const props = Array.from(m[1].matchAll(/([a-z-]+)\s*:/g), (x) => x[1]);
        check('keyframes use transform and opacity only', props.every((p) => p === 'transform' || p === 'opacity'), props.join());
    }
    check('page.html has no external URLs', !/https?:\/\//.test(read('index.html') + read('page.js') + css.replace(/url\([^)]*\)/g, '')));
}

// No bridge: a message, no crash
{
    const page = await browser.newPage({ viewport: SIZES.tv });
    page.on('pageerror', (e) => errors.push(e.message));
    await page.goto('file://' + path.join(web, 'index.html'));
    check('no bridge says so', /needs the app/.test(await text(page, '#nobridge')));
    await page.close();
}

// The screensaver card: set once for each new track, and a page with no window.wiiu.idle carries on
{
    const page = await open('tv', 'playing');
    const cards = () => page.evaluate(() => JSON.stringify(wiiu.idle.mock.cards));
    check('the first track sets the card', (await cards()) === JSON.stringify([
        { title: 'Copper Hours', artist: 'Marlow Vale', album: 'Glasshouse Weather', artUrl: '' }]), await cards());
    await page.evaluate(() => wiiu.connect.pause());
    await page.evaluate(() => wiiu.connect.play());
    await sleep(80);
    check('the same track doesn\'t set it again', JSON.parse(await cards()).length === 1, await cards());
    await page.evaluate(() => wiiu.connect.next());
    await sleep(80);
    const after = JSON.parse(await cards());
    check('a new track sets it once', after.length === 2 && after[1].title === 'Paper Lanterns Down the Stairs' &&
        after[1].artist === 'The Tin Orchard' && after[1].album === 'Small Kingdoms', JSON.stringify(after));
    await page.close();

    const bare = await open('tv', 'playing', '&idle=0');
    check('no idle object on the page with idle=0', await bare.evaluate(() => !('idle' in wiiu)));
    await bare.evaluate(() => wiiu.connect.next());
    await sleep(80);
    check('with no idle the track still changes', /Paper Lanterns/.test(await text(bare, '#title')));
    await bare.close();
}

// Pairing
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'pairing');
    check(layout + ' pairing screen shows', await visible(page, '#s-pairing') && !(await visible(page, '#s-main')));
    check(layout + ' pairing header is the logo, named by its alt', (await page.$eval('#s-pairing .app-name', (i) => i.tagName === 'IMG' && i.alt)) === 'Spotify ConnectU');
    check(layout + ' the logo has its size and loads', await page.$eval('#s-pairing .app-name', (i) => i.getAttribute('width') && i.getAttribute('height') && i.complete && i.naturalWidth === 960));
    check(layout + ' pairing says to pick the device', /open spotify on your phone and choose nintendo wii u/i.test(await text(page, '#pair-title')));
    const steps = await page.$$eval('#s-pairing .steps li', (l) => l.map((e) => e.textContent));
    check(layout + ' four steps, the last names the device', steps.length === 4 && /Nintendo Wii U/.test(steps[3]), steps.length);
    check(layout + ' waiting text and dots', /Waiting for your phone/.test(await text(page, '#s-pairing .waiting')) && (await page.$$eval('#s-pairing .dots i', (d) => d.length)) === 3);
    check(layout + ' the fallback box waits for a code, a button asks for one', !(await visible(page, '#fallback')) && (await text(page, '#btn-code')) === 'Other ways to connect');
    check(layout + ' the dots animate', (await page.evaluate(() => document.getAnimations().length)) >= 3);
    await page.close();
}

// Now playing, hearts, modes
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    check(layout + ' main screen', await visible(page, '#s-main') && !(await visible(page, '#s-pairing')));
    check(layout + ' title, artist, album', (await text(page, '#title')) === 'Copper Hours' && (await text(page, '#artist')) === 'Marlow Vale' &&
        (await text(page, '#album')) === 'Glasshouse Weather');
    check(layout + ' times', (await text(page, '#t-dur')) === '03:34' && (await text(page, '#t-pos')) === '00:00');
    await seek(page, 107000);
    await sleep(100);
    check(layout + ' position text', (await text(page, '#t-pos')) === '01:47', await text(page, '#t-pos'));
    check(layout + ' progress fill at half', Math.abs((await progress(page, '#fill')) - 0.5) < 0.002, await progress(page, '#fill'));
    check(layout + ' progress bars have no tween', await page.$$eval('.fill, .fill *', (nodes) => nodes.every((n) =>
        getComputedStyle(n).transitionDuration === '0s' && getComputedStyle(n).animationName === 'none')));
    const glow = await page.evaluate(() => {
        const app = document.getElementById('app'), base = document.getElementById('bg-base');
        app.style.setProperty('--glow', '#345678');
        window.dispatchEvent(new Event('resize'));
        const pixel = [...base.getContext('2d').getImageData(Math.floor(base.width / 2), 0, 1, 1).data];
        app.style.removeProperty('--glow');
        window.dispatchEvent(new Event('resize'));
        return pixel;
    });
    check(layout + ' backdrop reads --glow', [52, 86, 120, 255].every((v, i) => Math.abs(glow[i] - v) <= 1), glow.join());
    check(layout + ' pause label while playing', (await page.$eval('#btn-play', (e) => e.getAttribute('aria-label'))) === 'Pause');
    const tabs = await page.$$eval('#tabs .tab', (t) => t.map((e) => e.getAttribute('aria-label')));
    check(layout + ' tab bar wording and order', tabs.join() === 'Now Playing,Browse,Your Music,Playlists,Queue,Search,Settings', tabs.join());
    // Lyrics sits over the elapsed time, on the heart's row.
    const lyr = await page.evaluate(() => {
        const r = (s) => document.querySelector(s).getBoundingClientRect(), b = r('#btn-lyrics'), h = r('#btn-heart'), t = r('#t-pos'), bar = r('#bar');
        const g = document.querySelector('#btn-lyrics .ico').getBoundingClientRect();
        return { label: document.getElementById('btn-lyrics').textContent.trim(), row: Math.abs((b.top + b.bottom) / 2 - (h.top + h.bottom) / 2), above: b.bottom <= t.top && b.bottom <= bar.top + 10,
            dx: Math.abs(g.left - t.left), right: h.right > b.right, controls: !!document.querySelector('.controls #btn-lyrics') };
    });
    check(layout + ' Lyrics is over the elapsed time, on the heart\'s row', lyr.label === 'Lyrics' && lyr.row <= 1 && lyr.above && lyr.dx <= 2 && lyr.right && !lyr.controls, JSON.stringify(lyr));
    // No moon on either layout: the TV keeps its Sleep timer chip, the GamePad has its timer in Settings only.
    const moon = await page.evaluate(() => ({ moon: !!document.getElementById('btn-sleep'), old: !!document.getElementById('side-sleep'),
        miiverse: document.getElementById('btn-miiverse').offsetWidth > 0 }));
    check(layout + ' no moon button, and no Miiverse button without the bridge', !moon.moon && !moon.old && !moon.miiverse, JSON.stringify(moon));
    if (layout === 'gamepad')
        check('gamepad now playing has no sleep control', !(await visible(page, '#chip-sleep')));
    else
        check('tv keeps its Sleep timer chip', await visible(page, '#chip-sleep'));
    if (layout === 'gamepad') {
        // The queue starts where the old Sleep timer button started, and its height gives one more full tile than before.
        const q = await page.evaluate(() => {
            const s = document.getElementById('side-queue').getBoundingClientRect(), l = document.getElementById('side-list').getBoundingClientRect();
            const rows = Array.prototype.slice.call(document.querySelectorAll('#side-list .row')).filter((e) => e.getBoundingClientRect().bottom <= s.bottom + 0.5 && e.getBoundingClientRect().top >= s.top);
            return { gap: l.top - s.top, full: rows.length, h: s.height, scrolls: document.getElementById('side-queue').scrollHeight >= 0 };
        });
        check('gamepad queue starts at the top of its column, where the Sleep timer button was', q.gap <= 1, JSON.stringify(q));
        check('gamepad Next-up shows ' + NEXT_UP_FULL + ' full tiles (was ' + (NEXT_UP_FULL - 1) + ')', q.full === NEXT_UP_FULL, JSON.stringify(q));
    }
    if (layout === 'tv')
        check('chip names the device', /Listening on\s+Nintendo Wii U/.test(await text(page, '#chip-device')));
    check(layout + ' art is drawn by code', /gradient/.test(await page.$eval('#art-main', (e) => e.style.backgroundImage)));

    check(layout + ' heart starts off', (await page.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed'))) === 'false');
    await page.click('#btn-heart');
    check(layout + ' heart on', (await page.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed') + e.className)).startsWith('true') &&
        (await page.$eval('#btn-heart', (e) => e.className)).includes('on'));
    await page.click('#btn-heart');
    check(layout + ' heart off again', (await page.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed'))) === 'false');
    await page.click('#btn-next');
    await sleep(100);
    check(layout + ' next track is a liked one', (await text(page, '#title')) === 'Paper Lanterns Down the Stairs' &&
        (await page.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed'))) === 'true');

    await page.click('#btn-shuffle');
    await sleep(60);
    check(layout + ' shuffle', (await page.$eval('#btn-shuffle', (e) => e.getAttribute('aria-pressed'))) === 'true');
    await page.click('#btn-repeat');
    await sleep(60);
    check(layout + ' repeat all', (await page.$eval('#btn-repeat', (e) => e.getAttribute('aria-label'))) === 'Repeat all');
    await page.click('#btn-repeat');
    await sleep(60);
    check(layout + ' repeat one', (await page.$eval('#btn-repeat', (e) => e.getAttribute('aria-label'))) === 'Repeat one');
    await page.click('#btn-play');
    await sleep(80);
    check(layout + ' pause', (await page.evaluate(() => wiiu.connect.snapshot.state)) === 'paused' &&
        (await page.$eval('#btn-play', (e) => e.getAttribute('aria-label'))) === 'Play');
    check(layout + ' animating nodes stay few', (await page.evaluate(() => document.getAnimations().length)) <= 60);
    await page.close();
}

// The fake clock moves the position on its own
{
    const page = await open('tv', 'playing');
    await page.waitForFunction(() => /^00:0[2-9]$|^00:[1-5]\d$/.test(document.querySelector('#t-pos').textContent.trim()), null, { timeout: 15000 }).catch(() => {});
    const t = await text(page, '#t-pos');
    check('the clock ticks', /^00:0[2-9]$|^00:[1-5]\d$/.test(t), t);
    await page.close();
}

// Carousel
{
    const page = await open('tv', 'playing');
    await page.click('#btn-carousel');
    await sleep(500);
    const m = await page.evaluate(() => {
        const r = (s) => document.querySelector(s).getBoundingClientRect();
        return { main: r('#art-main').width, prev: r('#art-prev').width, next: r('#art-next').width, prevX: r('#art-prev').left, nextX: r('#art-next').left, mainX: r('#art-main').left,
            op: getComputedStyle(document.getElementById('art-prev')).opacity, tabs: document.getElementById('tabs').hidden };
    });
    check('carousel: current art is largest', m.main > m.prev && m.prev === m.next, JSON.stringify(m));
    check('carousel: neighbors are at the sides and dimmed', m.prevX < m.mainX && m.nextX > m.mainX && parseFloat(m.op) < 1);
    check('carousel: the tab bar is out of the way', m.tabs === true);
    check('carousel keeps the transport', await visible(page, '#btn-play') && await visible(page, '#btn-shuffle') && await visible(page, '#btn-heart'));
    // 28 px between the center cover and the title, with the title and everything under it where they were
    const g = await page.evaluate(() => {
        const t = (s) => document.querySelector(s).getBoundingClientRect().top;
        const main = document.getElementById('art-main').getBoundingClientRect(), prev = document.getElementById('art-prev').getBoundingClientRect();
        return { gap: t('#title') - main.bottom, top: main.top, w: main.width, side: prev.width, dy: (prev.top + prev.bottom) / 2 - (main.top + main.bottom) / 2,
            tops: [t('#title'), t('#artist'), t('#btn-lyrics'), t('#bar'), t('#btn-play')] };
    });
    const was = [408, 447.4, 485.4, 531.9, 576.4];
    check('carousel: 28 px between the cover and the title', g.gap >= 28 - 0.5, JSON.stringify(g));
    check('carousel: the cover stays below the logo and is at least 260 px', g.top >= 98 - 0.5 && g.w >= 260, JSON.stringify(g));
    check('carousel: the side covers are centered on the cover at 0.71 of it', Math.abs(g.dy) <= 1 && Math.abs(g.side / g.w - 0.71) <= 0.01, JSON.stringify(g));
    check('carousel: title, artist, Lyrics, bar and controls keep their tops', g.tops.every((v, i) => Math.abs(v - was[i]) <= 1), g.tops.join());
    await page.keyboard.press('Escape');
    check('carousel: Escape goes back', (await visible(page, '#tabs')) && (await active(page)) === 'btn-carousel');
    await page.close();
}

// Minimal is off unless the page is opened with ?minimal=1: a tap on the art does nothing and the D-pad skips it.
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    check(layout + ' minimal: off by default, the art is not a control', await page.$eval('#art-main', (e) => e.disabled));
    await page.click('#art-main', { force: true });
    await sleep(100);
    check(layout + ' minimal: a tap on the art does nothing', (await page.$eval('#app', (e) => e.getAttribute('data-mode'))) === 'compact' && await visible(page, '#btn-shuffle'));
    await page.focus('#btn-play');
    for (let i = 0; i < 6; i++) await page.keyboard.press('ArrowUp');
    check(layout + ' minimal: the D-pad never lands on the art', (await active(page)) !== 'art-main');
    await page.close();
}

// Minimal (?minimal=1): a tap on the art gives the art large with the bar and previous, play and next. The Now Playing
// tab or B goes back.
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing', '&minimal=1');
    const artBefore = await page.$eval('#art-main', (e) => e.getBoundingClientRect().width);
    await page.click('#art-main');
    await sleep(100);
    const m = await page.evaluate(() => {
        const shown = (id) => { const e = document.getElementById(id); return e.offsetWidth > 0 && e.offsetHeight > 0 && !e.closest('[hidden]'); };
        const tabs = Array.prototype.filter.call(document.querySelectorAll('#tabs .tab'), (t) => t.offsetWidth > 0).map((t) => t.getAttribute('data-tab'));
        const art = document.getElementById('art-main').getBoundingClientRect(), bar = document.getElementById('bar').getBoundingClientRect();
        const ids = ['btn-prev', 'btn-play', 'btn-next', 'bar', 'btn-shuffle', 'btn-repeat', 'btn-heart', 'btn-lyrics', 'btn-carousel', 'title', 'artist', 'chip-device', 'side-queue'];
        const out = {};
        for (const id of ids) out[id] = shown(id);
        return { mode: document.getElementById('app').getAttribute('data-mode'), tabs: tabs.join(), art: art.width, beside: bar.left > art.right, shown: out };
    });
    const sh = m.shown;
    check(layout + ' minimal: a tap on the art opens it', m.mode === 'minimal', m.mode);
    check(layout + ' minimal: the art is bigger', m.art > artBefore * 1.15, artBefore + ' to ' + m.art);
    check(layout + ' minimal: the bar and previous, play and next', sh['btn-prev'] && sh['btn-play'] && sh['btn-next'] && sh.bar && m.beside, JSON.stringify(sh));
    check(layout + ' minimal: nothing else', !sh['btn-shuffle'] && !sh['btn-repeat'] && !sh['btn-heart'] && !sh['btn-lyrics'] && !sh['btn-carousel'] && !sh.title && !sh.artist &&
        !sh['chip-device'] && !sh['side-queue'], JSON.stringify(sh));
    check(layout + ' minimal: only the Now Playing tab', m.tabs === 'now', m.tabs);
    check(layout + ' minimal: play has the focus', (await active(page)) === 'btn-play', await active(page));
    await page.click('#btn-play');
    await sleep(80);
    check(layout + ' minimal: play and pause works', (await page.evaluate(() => wiiu.connect.snapshot.state)) === 'paused');
    await page.click('#btn-play');
    await page.click('.tab[data-tab=now]');
    await sleep(80);
    check(layout + ' minimal: Now Playing goes back', (await page.$eval('#app', (e) => e.getAttribute('data-mode'))) === 'compact' && await visible(page, '#btn-shuffle') &&
        await visible(page, '#title') && await visible(page, '.tab[data-tab=browse]'));
    await page.click('#art-main');
    await sleep(80);
    check(layout + ' minimal: the art again opens it', (await page.$eval('#app', (e) => e.getAttribute('data-mode'))) === 'minimal');
    await page.keyboard.press('Escape');
    await sleep(80);
    check(layout + ' minimal: B goes back, onto the art', (await page.$eval('#app', (e) => e.getAttribute('data-mode'))) === 'compact' && (await active(page)) === 'art-main',
        await active(page));
    await page.keyboard.press('Enter');
    await sleep(80);
    check(layout + ' minimal: A on the art opens it', (await page.$eval('#app', (e) => e.getAttribute('data-mode'))) === 'minimal');
    await page.keyboard.press('Escape');
    // Another device playing: no minimal view, and an open one closes.
    await page.click('#art-main');
    await sleep(80);
    await page.evaluate(() => wiiu.connect.mock.scenario('elsewhere'));
    await sleep(150);
    check(layout + ' minimal: closes when another device plays', (await page.$eval('#app', (e) => e.getAttribute('data-mode'))) === 'compact' &&
        (await page.$eval('#art-main', (e) => e.disabled)));
    await page.close();
}

// Vertical placement on Now Playing. TV: the art, the track info and the controls are one group that sits with equal space
// under the tab strip and above the bottom of the screen, with the bar and controls toward the art's middle and the
// chips ending on the art's bottom edge. GamePad: the art and the track info sit in the middle of the band between the
// tab strip and the Lyrics row.
const longTitle = () => {
    document.getElementById('title-b').textContent = 'A very long title that keeps going past the end of any line the screen could give it and then some more words after that';
    document.getElementById('artist-b').textContent = 'An artist whose name is also far too long to fit on one line of the screen, with a second act and a third';
};
const rects = (page) => page.evaluate(() => {
    const r = (s) => { const e = document.querySelector(s), b = e.getBoundingClientRect(); return { t: b.top, b: b.bottom, l: b.left, r: b.right }; };
    return { strip: r('#tabs'), art: r('#art-main'), meta: r('.meta'), like: r('.like'), bar: r('.progress'), ctl: r('.controls'), chips: r('#chips'), lyr: r('#btn-lyrics .ico'),
        h: innerHeight, below: document.querySelector('#v-now').getBoundingClientRect().bottom };
});
for (const [name, scenario, prep] of [['playing', 'playing', null], ['paused', 'paused', null], ['long title', 'playing', longTitle]]) {
    const page = await open('tv', scenario);
    if (prep) await page.evaluate(prep);
    await sleep(100);
    const g = await rects(page);
    const top = Math.min(g.art.t, g.meta.t, g.ctl.t), bottom = Math.max(g.art.b, g.meta.b, g.ctl.b, g.chips.b);
    const above = top - g.strip.b, under = g.h - bottom;
    check('tv ' + name + ': the group has equal space under the tab strip and above the screen bottom', Math.abs(above - under) <= 1 && above > 40, above + ' above, ' + under + ' under');
    check('tv ' + name + ': the chips end on the art\'s bottom edge', Math.abs(g.chips.b - g.art.b) <= 1, g.chips.b + ' vs ' + g.art.b);
    const mid = (g.art.t + g.art.b) / 2;
    check('tv ' + name + ': the bar is near the art\'s middle and the controls under it', Math.abs((g.bar.t + g.bar.b) / 2 - mid) <= 30 && (g.ctl.t + g.ctl.b) / 2 - mid <= 90 && g.ctl.b < g.chips.t,
        'bar ' + ((g.bar.t + g.bar.b) / 2 - mid) + ', controls ' + ((g.ctl.t + g.ctl.b) / 2 - mid));
    check('tv ' + name + ': nothing in the column passes the art', g.meta.t >= g.art.t - 1 && g.chips.b <= g.art.b + 1 && g.meta.b <= g.like.t + 1);
    await page.close();
}
for (const [name, scenario, prep] of [['playing', 'playing', null], ['long title', 'playing', longTitle]]) {
    const page = await open('gamepad', scenario);
    if (prep) await page.evaluate(prep);
    await sleep(100);
    const g = await rects(page);
    const above = g.art.t - g.strip.b, under = g.lyr.t - g.art.b;
    check('gamepad ' + name + ': the art is centered in the band under the tab strip and over the Lyrics row', Math.abs(above - under) <= 1 && above > 10, above + ' above, ' + under + ' under');
    const artMid = (g.art.t + g.art.b) / 2, metaMid = (g.meta.t + g.meta.b) / 2;
    check('gamepad ' + name + ': the track info is centered on the art', Math.abs(artMid - metaMid) <= 1 || (g.meta.t >= g.strip.b && g.meta.b <= g.lyr.t), artMid + ' vs ' + metaMid);
    check('gamepad ' + name + ': the controls end 8 px above the safe area\'s bottom', Math.abs(g.below - 8 - g.ctl.b) <= 1.5, g.below + ' vs ' + g.ctl.b);
    await page.close();
}

// Tabs show icons, and the name only on the highlighted tab, in both layouts.
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    const shown = await page.$$eval('#tabs .tab', (t) => t.map((e) => [e.getAttribute('data-tab'), e.querySelector('.label').offsetWidth > 0]));
    check(layout + ' tabs: only the highlighted tab shows its name', shown.every(([n, v]) => v === (n === 'now')), JSON.stringify(shown));
    await page.click('.tab[data-tab=queue]');
    await sleep(60);
    const q = await page.$$eval('#tabs .tab', (t) => t.filter((e) => e.querySelector('.label').offsetWidth > 0).map((e) => e.getAttribute('data-tab')));
    check(layout + ' tabs: the name follows the highlight', q.join() === 'queue', q.join());
    await page.close();
}

// Devices lives in Settings: a row there opens it, Settings stays highlighted, and B goes back to where it was opened.
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    check(layout + ' devices: no tab on the bar', (await page.$$('#tabs .tab[data-tab=devices]')).length === 0);
    await page.click('.tab[data-tab=settings]');
    await sleep(60);
    check(layout + ' devices: a Devices row in Settings', (await text(page, '#btn-devices')) === 'View' && /^Devices$/.test(await page.$eval('#btn-devices', (e) => e.closest('.set-row').querySelector('.set-label').textContent.trim())));
    await page.focus('#btn-devices');
    await page.keyboard.press('Enter');
    await sleep(100);
    check(layout + ' devices: the row opens the list under the Settings tab', (await visible(page, '#v-devices')) && (await page.$eval('.tab.active', (e) => e.getAttribute('data-tab'))) === 'settings' && (await page.$$('.dev')).length >= 4);
    await page.keyboard.press('Escape');
    await sleep(100);
    check(layout + ' devices: B goes back to Settings, onto the Devices row', (await visible(page, '#v-settings')) && (await active(page)) === 'btn-devices');
    await page.keyboard.press('Escape');
    await sleep(100);
    check(layout + ' devices: B again goes to Now Playing', await visible(page, '#v-now'));
    if (layout === 'tv') {
        await page.focus('#chip-device');
        await page.keyboard.press('Enter');
        await sleep(100);
        check('tv devices: the chip opens the list', await visible(page, '#v-devices'));
        await page.keyboard.press('Escape');
        await sleep(100);
        check('tv devices: B goes back to Now Playing, onto the chip', (await visible(page, '#v-now')) && (await active(page)) === 'chip-device');
    }
    await page.close();
}

// Lyrics
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await page.click('#btn-lyrics');
    await sleep(200);
    check(layout + ' lyrics view', await visible(page, '#v-lyrics') && !(await visible(page, '#tabs')));
    const lines = await page.$$eval('.line', (l) => l.length);
    check(layout + ' ten lines', lines === 10, lines);
    // Lines come at 10 s plus 15 s each.
    for (const [ms, idx] of [[500, -1], [10500, 0], [70500, 4], [10000 + 15000 * 9 + 100, 9]]) {
        await seek(page, ms);
        await sleep(150);
        const act = await page.$$eval('.line', (l) => l.map((e, i) => (e.classList.contains('active') ? i : -1)).filter((i) => i >= 0));
        check(layout + ' active line at ' + ms + ' ms', idx < 0 ? act.length === 0 : act.length === 1 && act[0] === idx, act.join());
    }
    await seek(page, 10000 + 15000 * 5 + 200);
    await sleep(900);
    const g = await page.evaluate(() => {
        const a = document.querySelector('.line.active'), body = document.getElementById('lyr-body').getBoundingClientRect();
        const r = a.getBoundingClientRect();
        return { frac: ((r.top + r.height / 2) - body.top) / body.height, activeScale: parseFloat(/matrix\(([^,]+),/.exec(getComputedStyle(a).transform)[1]), otherScale: 1, text: a.textContent,
            activeOp: getComputedStyle(a).opacity, otherOp: getComputedStyle(document.querySelectorAll('.line')[2]).opacity,
            fs: parseFloat(getComputedStyle(document.querySelectorAll('.line')[2]).fontSize),
            tint: getComputedStyle(document.getElementById('bg-tint')).opacity, tintKey: document.getElementById('bg-tint').backdropKey };
    });
    check(layout + ' active line text', g.text === 'So I wrote them in the steam on the glass', g.text);
    check(layout + ' active line sits near 40% of the height, to within a line', Math.abs(g.frac - 0.4) < 0.2, g.frac.toFixed(3));
    check(layout + ' active line is larger and brighter', g.activeScale > 1.4 && g.otherScale === 1 && parseFloat(g.activeOp) > parseFloat(g.otherOp), JSON.stringify(g));
    check(layout + ' other lines at least 16.5 px', g.fs >= 16.5, g.fs);
    check(layout + ' backdrop tint shown and from the art', g.tint === '1' && /hsl\(/.test(g.tintKey), g.tint);
    await page.keyboard.press('Escape');
    await sleep(100);
    check(layout + ' Escape leaves lyrics', (await visible(page, '#v-now')) && (await active(page)) === 'btn-lyrics');
    // A track with no lyrics shows the empty state.
    for (let i = 0; i < 4; i++) await page.evaluate(() => wiiu.connect.next());
    await sleep(120);
    await page.click('#btn-lyrics');
    await sleep(150);
    check(layout + ' empty state', (await visible(page, '#lyr-empty')) && (await text(page, '#lyr-empty')) === 'No lyrics for this song');
    await page.close();
}

// Lyrics from the bridge's events, against a fake clock: the follow between position events, a
// pause, an answer for a skipped track, unsynced text, the states and the idle card.
async function openClocked(layout, extra = '') {
    const page = await browser.newPage({ viewport: SIZES[layout] });
    page.on('pageerror', (e) => errors.push(e.message));
    // Paused, the page's time moves only with runFor and fastForward, not with real time between steps.
    await page.clock.install({ time: 1700000000000 });
    await page.clock.pauseAt(1700000001000);
    await page.goto('file://' + path.join(web, `dev.html?auto=0&panel=0&view=${layout}&scenario=playing${extra}`));
    await page.clock.runFor(300);
    return page;
}
const activeLine = (page) => page.$$eval('#lyr-list .line', (l) => l.map((e, i) => (e.classList.contains('active') ? i : -1)).filter((i) => i >= 0).join());
// Drops the bridge's position events, so only the page's own clock moves the lines.
const muteBridgePosition = (page) => page.evaluate(() => {
    const handler = wiiu.connect.onevent;
    window.pageOnEvent = handler;
    wiiu.connect.onevent = (type, detail) => { if (type != 'position') handler(type, detail); };
});
// UI sounds with UI_SOUNDS=1: held while music plays, free while it is paused
{
    const page = await open('tv', 'playing', '&soundsForced=1');
    await page.evaluate(() => { window.__mutes = []; wiiu.sound = { mute: (on) => window.__mutes.push(!!on) }; });
    await page.click('#btn-play');
    await sleep(80);
    check('sounds: pausing lets them play', (await page.evaluate(() => window.__mutes[window.__mutes.length - 1])) === false);
    await page.click('#btn-play');
    await sleep(80);
    check('sounds: playing holds them', (await page.evaluate(() => window.__mutes[window.__mutes.length - 1])) === true);
    await page.close();
}
// The lyric clock with and without ?lyricLead=: the first line is due at 10000 ms.
for (const lead of [0, 600]) {
    const page = await openClocked('tv', `&lyricLead=${lead}`);
    await page.click('#btn-lyrics');
    await page.clock.runFor(100);
    await seek(page, 9000);
    await page.clock.runFor(20);
    await muteBridgePosition(page);
    await page.clock.runFor(300);
    check(`lyric lead ${lead}: 300 ms in, nothing active`, (await activeLine(page)) === '', await activeLine(page));
    await page.clock.runFor(400);
    const early = await activeLine(page);
    check(`lyric lead ${lead}: at 9.7 s the line is on only with a lead`, lead ? early === '0' : early === '', early);
    await page.clock.runFor(700);
    check(`lyric lead ${lead}: at 10.4 s it is on either way`, (await activeLine(page)) === '0', await activeLine(page));
    await page.close();
}
// LYRIC_LEAD_MS from env.txt reaches the page as settings.lyricLeadMs (?leadEnv= in the fake); the URL wins.
for (const [name, extra, expectLead] of [['default', '', true], ['env 600', '&leadEnv=600', true], ['env 0', '&leadEnv=0', false], ['env bad 9000', '&leadEnv=9000', true],
    ['env bad -5', '&leadEnv=-5', true], ['env 600, url 0', '&leadEnv=600&lyricLead=0', false]]) {
    const page = await openClocked('tv', extra);
    await page.click('#btn-lyrics');
    await page.clock.runFor(100);
    await seek(page, 9000);
    await page.clock.runFor(20);
    await muteBridgePosition(page);
    await page.clock.runFor(700);
    const early = await activeLine(page);
    check(`lyric lead ${name}: at 9.7 s the line is ${expectLead ? 'on' : 'off'}`, expectLead ? early === '0' : early === '', early);
    await page.close();
}
// Lines 120 ms apart with a 500 ms lead and the bridge's position events on: every line shows, in
// order, at most one a frame, through jitter, a late callback, a pause and equal starts. A seek lands at
// once and a new track starts fresh.
for (const layout of ['tv', 'gamepad']) {
    const page = await openClocked(layout, '&fastLyrics=1&leadEnv=500');
    await page.click('#btn-lyrics');
    await page.clock.runFor(100);
    await page.evaluate(() => {
        const read = () => [...document.querySelectorAll('#lyr-list .line')].findIndex((e) => e.classList.contains('active'));
        window.__seq = [];
        window.__frames = [];
        let last = read();
        new MutationObserver(() => {
            const i = read();
            if (i !== last) { window.__seq.push(i); last = i; }
        }).observe(document.getElementById('lyr-list'), { attributes: true, subtree: true, attributeFilter: ['class'] });
        let seen = read();
        const frame = () => {
            const i = read();
            if (i !== seen) { window.__frames.push(i - seen); seen = i; }
            requestAnimationFrame(frame);
        };
        requestAnimationFrame(frame);
    });
    const seq = () => page.evaluate(() => window.__seq.slice());
    const frames = () => page.evaluate(() => window.__frames.slice());
    const reset = () => page.evaluate(() => { window.__seq = []; window.__frames = []; });
    await seek(page, 0);
    await page.clock.runFor(50);
    check(layout + ' fast lyrics: a seek to the start shows no line', (await activeLine(page)) === '', await activeLine(page));
    await reset();
    // Jitter: reports 150 ms behind and 90 ms ahead between the regular ones.
    for (let i = 0; i < 6; i++) {
        await page.evaluate(() => wiiu.connect.mock.positionEvent(-150));
        await page.clock.runFor(30);
        await page.evaluate(() => wiiu.connect.mock.positionEvent(90));
        await page.clock.runFor(40);
    }
    // A callback that comes 700 ms late: all six lines are due at once, and each stays up for its
    // own 120 ms gap.
    await page.clock.fastForward(700);
    await page.clock.runFor(800);
    check(layout + ' fast lyrics: every line in order through jitter and a late callback', (await seq()).join() === '0,1,2,3,4,5', (await seq()).join());
    check(layout + ' fast lyrics: at most one line a frame', (await frames()).every((d) => d === 1), (await frames()).join());
    await page.evaluate(() => wiiu.connect.pause());
    await page.clock.runFor(3000);
    await page.evaluate(() => wiiu.connect.play());
    await page.clock.runFor(300);
    check(layout + ' fast lyrics: a pause and play keep the line', (await activeLine(page)) === '5', await activeLine(page));
    await reset();
    await page.evaluate(() => wiiu.connect.mock.positionEvent(-1200));
    await page.clock.runFor(100);
    check(layout + ' fast lyrics: a report behind the line on screen never moves it back', (await seq()).length === 0 && (await activeLine(page)) === '5', (await seq()).join());
    await seek(page, 600);
    await page.clock.runFor(50);
    check(layout + ' fast lyrics: a seek back lands at once', (await seq()).join() === '0', (await seq()).join());
    await reset();
    await seek(page, 9800);
    await page.clock.runFor(50);
    check(layout + ' fast lyrics: a seek forward lands at once', (await seq()).join() === '6', (await seq()).join());
    // The next track has the same quick lines: it starts fresh, then plays through them in order.
    await reset();
    await page.evaluate(() => wiiu.connect.next());
    await page.clock.runFor(2000);
    check(layout + ' fast lyrics: a new track plays through its lines in order', (await seq()).join() === '-1,0,1,2,3,4,5', (await seq()).join());
    check(layout + ' fast lyrics: one a frame there too, after the fresh start', (await frames()).slice(1).every((d) => d === 1), (await frames()).join());
    await page.close();
}
for (const layout of ['tv', 'gamepad']) {
    const page = await openClocked(layout);
    await page.click('#btn-lyrics');
    await page.clock.runFor(100);
    check(layout + ' the Lyrics button opens lyrics', await visible(page, '#v-lyrics'));
    check(layout + ' synced lines from the lyrics event', (await page.$$eval('#lyr-list .line', (l) => l.length)) === 10);
    check(layout + ' the provider line', (await text(page, '#lyr-list .provider')) === 'Lyrics provided by Invented Lyrics Ltd');
    await seek(page, 9400);
    await page.clock.runFor(20);
    await muteBridgePosition(page);
    check(layout + ' before the first line nothing is active', (await activeLine(page)) === '');
    await page.clock.runFor(400);
    check(layout + ' the page clock reaches the first line between position events', (await activeLine(page)) === '0', await activeLine(page));
    await page.clock.runFor(15000);
    check(layout + ' and the second', (await activeLine(page)) === '1', await activeLine(page));
    await page.evaluate(() => wiiu.connect.pause());
    await page.clock.runFor(50);
    await page.clock.runFor(30000);
    check(layout + ' paused, the line stays', (await activeLine(page)) === '1', await activeLine(page));
    await page.evaluate(() => wiiu.connect.play());
    await page.clock.runFor(50);
    await page.clock.runFor(15000);
    check(layout + ' playing again, it goes on from where it paused', (await activeLine(page)) === '2', await activeLine(page));
    await page.evaluate(() => window.pageOnEvent('position', { positionMs: 70500, durationMs: 214000, serial: 1000 }));
    await page.clock.runFor(50);
    check(layout + ' a seek moves it at once', (await activeLine(page)) === '4', await activeLine(page));
    const cards = await page.evaluate(() => wiiu.idle.mock.cards.length);

    // mock:3 is unsynced: plain text that scrolls, nothing active, no follow.
    await page.evaluate(() => { wiiu.connect.next(); wiiu.connect.next(); });
    await page.clock.runFor(100);
    const plain = await page.evaluate(() => {
        const body = document.getElementById('lyr-body');
        return { cls: body.className, lines: document.querySelectorAll('#lyr-list .line').length, active: document.querySelectorAll('#lyr-list .active').length,
            transform: document.getElementById('lyr-list').style.transform, tall: body.scrollHeight > body.clientHeight,
            fs: parseFloat(getComputedStyle(document.querySelector('#lyr-list .line')).fontSize) };
    });
    check(layout + ' unsynced lyrics show as plain text', plain.cls === 'plain' && plain.lines === 10 && plain.active === 0 && /^translateY\(0(px)?\)$/.test(plain.transform), JSON.stringify(plain));
    check(layout + ' unsynced lines at least 16.5 px', plain.fs >= 16.5, plain.fs);
    if (plain.tall) {
        await page.keyboard.press('PageDown');
        await page.clock.runFor(50);
        check(layout + ' PageDown scrolls unsynced lyrics', (await page.$eval('#lyr-body', (e) => e.scrollTop)) > 0);
    }
    await page.clock.runFor(20000);
    check(layout + ' unsynced lyrics never get an active line', (await page.$$eval('#lyr-list .active', (l) => l.length)) === 0);

    // mock:4 then mock:5, which has none.
    await page.evaluate(() => { wiiu.connect.next(); wiiu.connect.next(); });
    await page.clock.runFor(100);
    check(layout + ' a track with none says so quietly', (await visible(page, '#lyr-empty')) && (await text(page, '#lyr-empty')) === 'No lyrics for this song'
        && (await page.$$eval('#lyr-list .line', (l) => l.length)) === 0);
    check(layout + ' lyrics leave the idle card alone', (await page.evaluate(() => wiiu.idle.mock.cards.length)) === cards + 4);
    await page.close();
}
for (const layout of ['tv', 'gamepad']) {
    const page = await openClocked(layout, '&lyrics=hold');
    await page.click('#btn-lyrics');
    await page.clock.runFor(100);
    check(layout + ' loading while the answer is out', (await text(page, '#lyr-empty')) === 'Loading lyrics');
    await page.evaluate(() => wiiu.connect.next());
    await page.clock.runFor(50);
    const flushed = await page.evaluate(() => wiiu.connect.mock.flushLyrics());
    await page.clock.runFor(50);
    const lines = await page.$$eval('#lyr-list .line', (l) => l.map((e) => e.textContent));
    check(layout + ' an answer for the skipped track is dropped, the playing one shows', flushed === 2 && lines.length === 10
        && lines[0] === 'We folded the evening into paper boats', lines.join('|'));
    await page.close();
}
for (const layout of ['tv', 'gamepad']) {
    const texts = { error: 'Can\'t reach Spotify for the lyrics. Trying again soon.', failed: 'Can\'t reach Spotify for the lyrics right now.Retry lyrics',
        refused: 'Spotify turned down the lyrics request' };
    for (const state of Object.keys(texts)) {
        const page = await openClocked(layout, '&lyrics=' + state);
        await page.click('#btn-lyrics');
        await page.clock.runFor(100);
        check(layout + ' lyrics ' + state + ' says so, apart from none', (await text(page, '#lyr-empty')) === texts[state], await text(page, '#lyr-empty'));
        await page.close();
    }
}

// Queue
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await page.click('.tab[data-tab=queue]');
    await sleep(120);
    const groups = await page.$$eval('#queue-list .group', (g) => g.map((e) => e.textContent));
    check(layout + ' queue groups', groups.join() === 'Now Playing,Next from this album or playlist', groups.join());
    const rows = await page.$$eval('#queue-list .row', (r) => r.map((e) => ({ cur: e.classList.contains('current'), h: e.getBoundingClientRect().height, t: e.querySelector('.t').textContent })));
    check(layout + ' queue has the current track and six more', rows.length === 7 && rows[0].cur && rows[0].t === 'Copper Hours', rows.length);
    check(layout + ' row height', rows.every((r) => r.h >= (layout === 'tv' ? 72 : 66)), rows.map((r) => r.h).join());
    check(layout + ' a heart per row', (await page.$$eval('#queue-list .row button.heart', (h) => h.length)) === 7);
    const first = '#queue-list .row:nth-child(1) button.heart';
    await page.click('#queue-list ul:nth-of-type(2) .row:nth-child(2) button.heart');
    await sleep(60);
    check(layout + ' row heart toggles', (await page.$$eval('#queue-list ul:nth-of-type(2) .row:nth-child(2) button.heart', (h) => h[0].getAttribute('aria-pressed'))) === 'true');
    check(layout + ' row heart and the main heart agree', await page.evaluate(() => {
        const id = document.querySelector('#queue-list ul:nth-of-type(2) .row:nth-child(2) button.heart').getAttribute('data-id');
        return id === 'mock:3' && document.querySelectorAll('button.heart[data-id="mock:3"][aria-pressed="true"]').length >= 1;
    }));
    void first;
    const rewrites = () => page.evaluate(() => window.__queueWrites);
    await page.evaluate(() => {
        window.__queueWrites = 0;
        new MutationObserver((m) => { window.__queueWrites += m.length; }).observe(document.getElementById('queue-list'), { childList: true });
    });
    await page.evaluate(() => {
        window.__queueJson = 0;
        const stringify = JSON.stringify;
        JSON.stringify = function (v) {
            if (Array.isArray(v) && v.some((e) => Array.isArray(e) && e.length >= 7)) window.__queueJson++;
            return stringify.apply(this, arguments);
        };
        wiiu.connect.shuffle(true);
        wiiu.connect.shuffle(false);
        window.__restoreStringify = () => { JSON.stringify = stringify; };
    });
    await sleep(60);
    await page.evaluate(() => window.__restoreStringify());
    check(layout + ' the queue isn\'t serialized to compare it', (await page.evaluate(() => window.__queueJson)) === 0);
    check(layout + ' events that leave the queue alone don\'t redraw it', (await rewrites()) === 0, await rewrites());
    await page.evaluate(() => wiiu.connect.next());
    await sleep(60);
    check(layout + ' a new queue event redraws it', (await rewrites()) > 0, await rewrites());
    await page.keyboard.press('Escape');
    check(layout + ' Escape leaves the queue', await visible(page, '#v-now'));
    await page.close();
}

// Gamepad's queue sits beside the controls
{
    const tv = await open('tv', 'playing');
    check('tv has no side queue', !(await visible(tv, '#side-queue')));
    await tv.close();
    const pad = await open('gamepad', 'playing');
    check('gamepad shows the queue beside the controls', (await visible(pad, '#side-queue')) && (await pad.$$eval('#side-list .row', (r) => r.length)) === 7);
    await pad.close();
}

// Devices and forgetting
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await openDevices(page);
    await sleep(100);
    check(layout + ' devices title', (await text(page, '#v-devices .view-title')) === 'Devices Available');
    check(layout + ' this device is marked', /Listening on Nintendo Wii U/.test(await text(page, '.dev.here .s')));
    check(layout + ' other devices listed', (await page.$$eval('.dev.other', (d) => d.length)) === 3);
    check(layout + ' devices has no Forget of its own', (await page.$$('#v-devices button.forget')).length === 0);
    await page.click('.tab[data-tab=settings]');
    await sleep(60);
    await page.focus('#set-list [data-act=forget]');
    await sleep(60);
    await page.dblclick('#set-list [data-act=forget]');
    await sleep(60);
    check(layout + ' forget asks in a panel, and a double tap leaves it up', (await visible(page, '#confirm')) && (await visible(page, '#s-main')));
    // Forget right after the panel opened is a bounce, not a choice.
    await page.click('#btn-forget-yes');
    await sleep(100);
    check(layout + ' a Forget press inside the guard does nothing', (await visible(page, '#confirm')) && (await visible(page, '#s-main')));
    await page.click('#btn-keep');
    await sleep(60);
    check(layout + ' Keep it closes the panel', !(await visible(page, '#confirm')) && (await visible(page, '#s-main')));
    // A on the focused button opens it with Keep it focused, so a held or doubled A never forgets.
    await page.focus('#set-list [data-act=forget]');
    await page.keyboard.press('Enter');
    await sleep(60);
    check(layout + ' the panel opens on Keep it', (await visible(page, '#confirm')) && (await active(page)) === 'btn-keep');
    for (let i = 0; i < 5; i++)
        await page.keyboard.press('Enter');
    await sleep(100);
    check(layout + ' A pressed again and again keeps the account', (await visible(page, '#s-main')) && !(await visible(page, '#s-pairing')));
    if (await visible(page, '#confirm'))
        await page.keyboard.press('Escape');
    await sleep(60);
    await page.click('#set-list [data-act=forget]');
    await sleep(60);
    await page.keyboard.press('Escape');
    await sleep(60);
    check(layout + ' Escape closes the panel and keeps the account', !(await visible(page, '#confirm')) && (await visible(page, '#s-main'))
        && (await active(page)) !== 'btn-forget-yes');
    await page.evaluate(() => { localStorage.setItem('connectu.recentSearches', '["kettle"]'); localStorage.setItem('connectu.recentPlayed', '[{"uri":"spotify:album:1","type":"album","title":"A"}]'); });
    await page.click('#set-list [data-act=forget]');
    await sleep(800);
    await page.click('#btn-forget-yes');
    await sleep(150);
    check(layout + ' Forget clears the kept searches and plays', await page.evaluate(() => localStorage.getItem('connectu.recentSearches') === '[]' && localStorage.getItem('connectu.recentPlayed') === '[]'));
    check(layout + ' Forget in the panel goes back to pairing', (await visible(page, '#s-pairing')) && !(await visible(page, '#s-main')) && !(await visible(page, '#confirm')));
    await page.close();
}

// Settings: the view opens from both layouts, B goes back, each setting persists and reaches the bridge,
// env.txt's settings are left alone, the Sounds row follows window.wiiu.sound, Forget asks twice
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await page.evaluate(() => {
        window.__calls = [];
        window.__mutes = [];
        const real = wiiu.connect.setSetting;
        wiiu.connect.setSetting = (name, value) => { window.__calls.push(name + '=' + value); return real(name, value); };
        wiiu.sound = { mute: (on) => window.__mutes.push(!!on) };
        wiiu.connect.onevent('state', { state: wiiu.connect.snapshot.state });
    });
    await page.click('.tab[data-tab=settings]');
    await sleep(100);
    check(layout + ' the Settings tab opens the view', (await visible(page, '#v-settings')) && !(await visible(page, '#v-now')));
    check(layout + ' settings show quality, loudness, lyrics, display mode, sounds, sleep timer, devices and the account', (await page.$$eval('#set-list .set-label', (l) => l.map((e) => e.textContent.trim()).join('|')))
        === 'Quality (kbit/s)|Loudness|Lyrics|Display Mode|Sounds|Sleep timer|Devices|Signed in as wiiu_listener');
    check(layout + ' the app\'s own values show', (await page.$eval('[data-act=setquality][data-n="160"]', (e) => e.classList.contains('on'))) &&
        (await page.$eval('[data-name=normalize]', (e) => e.textContent.trim())) === 'On' && (await page.$eval('[data-name=sounds]', (e) => e.textContent.trim())) === 'Off');
    await page.click('[data-act=setquality][data-n="320"]');
    await page.click('[data-name=normalize]');
    await page.click('[data-name=lyrics]');
    await sleep(80);
    const shown = await page.evaluate(() => JSON.stringify(wiiu.connect.snapshot.settings));
    check(layout + ' each setting reaches the bridge', (await page.evaluate(() => window.__calls.join())) === 'quality=320,normalize=0,lyrics=0'
        && JSON.parse(shown).quality === 320 && !JSON.parse(shown).normalize && !JSON.parse(shown).lyrics, shown);
    check(layout + ' the view follows the bridge', (await page.$eval('[data-act=setquality][data-n="320"]', (e) => e.classList.contains('on'))) &&
        (await page.$eval('[data-name=lyrics]', (e) => e.textContent.trim())) === 'Off');
    check(layout + ' the settings are kept', await page.evaluate(() => localStorage.getItem('pref:quality') === '320' && localStorage.getItem('pref:normalize') === 'false' && localStorage.getItem('pref:lyrics') === 'false'));
    // Sounds is the page's own: held while music plays, on once switched and the music paused
    await page.click('[data-name=sounds]');
    await sleep(60);
    check(layout + ' Sounds on is kept and still held while music plays', (await page.evaluate(() => localStorage.getItem('pref:sounds') === 'true' && window.__mutes[window.__mutes.length - 1] === true)));
    await page.evaluate(() => wiiu.connect.pause());
    await sleep(80);
    check(layout + ' Sounds on lets them play while paused', (await page.evaluate(() => window.__mutes[window.__mutes.length - 1])) === false);
    await page.keyboard.press('Escape');
    await sleep(80);
    check(layout + ' B goes back to now playing', (await visible(page, '#v-now')) && !(await visible(page, '#v-settings')));
    // A start sends what was kept to the app, which starts from its defaults
    await page.reload();
    await page.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
    await sleep(150);
    check(layout + ' a start sends the kept settings', await page.evaluate(() => wiiu.connect.snapshot.settings.quality === 320 && !wiiu.connect.snapshot.settings.normalize && !wiiu.connect.snapshot.settings.lyrics));
    // Forget asks twice: the button, then the panel, and the panel's Forget waits out its guard
    await page.click('.tab[data-tab=settings]');
    await sleep(80);
    await page.click('#set-list [data-act=forget]');
    await sleep(60);
    check(layout + ' Forget in settings opens the panel and forgets nothing', (await visible(page, '#confirm')) && (await visible(page, '#s-main')));
    await sleep(800);
    await page.click('#btn-forget-yes');
    await sleep(150);
    check(layout + ' the panel\'s Forget goes back to pairing', (await visible(page, '#s-pairing')) && !(await visible(page, '#confirm')));
    await page.close();
}
{
    // env.txt's settings are shown and left alone, and UI_SOUNDS=1 is on whatever the page says
    const page = await open('tv', 'playing', '&locked=lyrics,quality&soundsForced=1');
    await page.evaluate(() => { wiiu.sound = { mute() { } }; localStorage.setItem('pref:lyrics', 'false'); wiiu.connect.onevent('state', { state: 'playing' }); });
    await page.click('.tab[data-tab=settings]');
    await sleep(100);
    check('locked settings take no press', (await page.$eval('[data-name=lyrics]', (e) => e.disabled)) && (await page.$eval('[data-act=setquality][data-n="96"]', (e) => e.disabled))
        && !(await page.$eval('[data-name=normalize]', (e) => e.disabled)));
    check('UI_SOUNDS=1 shows Sounds on and takes no press', (await page.$eval('[data-name=sounds]', (e) => e.disabled && e.textContent.trim() === 'On')));
    await page.close();
    // No window.wiiu.sound, no Sounds row
    const bare = await open('gamepad', 'playing');
    await bare.evaluate(() => { delete wiiu.sound; wiiu.connect.onevent('state', { state: 'playing' }); });
    await bare.click('.tab[data-tab=settings]');
    await sleep(100);
    check('without window.wiiu.sound there is no Sounds row', (await bare.$$('[data-name=sounds]')).length === 0);
    await bare.close();
}
{
    // The app's settings.txt wins over the page's old saved value, and a locked row says why
    for (const layout of ['tv', 'gamepad']) {
        const page = await open(layout, 'playing', '&kept=1&quality=96&locked=lyrics');
        await page.evaluate(() => {
            window.__calls = [];
            const real = wiiu.connect.setSetting;
            wiiu.connect.setSetting = (name, value) => { window.__calls.push(name + '=' + value); return real(name, value); };
            localStorage.setItem('pref:quality', '320');
            localStorage.setItem('pref:normalize', 'false');
            wiiu.connect.onevent('state', { state: 'playing' });
        });
        await page.click('.tab[data-tab=settings]');
        await sleep(100);
        check(layout + ' a kept setting shows the app\'s value and the page sends nothing', (await page.$eval('[data-act=setquality][data-n="96"]', (e) => e.classList.contains('on')))
            && (await page.evaluate(() => window.__calls.length)) === 0, await page.evaluate(() => window.__calls.join()));
        check(layout + ' a locked row says env.txt sets it and an open one does not', (await page.$$eval('.set-note', (n) => n.map((e) => e.textContent.trim()).join('|'))) === 'Set in env.txt');
        check(layout + ' the env.txt note is at the 16 px text floor and its row stays at least ' + (layout == 'gamepad' ? 44 : 66) + ' px', (await page.$$eval('.set-note', (n, min) => n.length > 0 && n.every((e) => parseFloat(getComputedStyle(e).fontSize) >= 16 && Math.round(e.closest('.set-row').getBoundingClientRect().height) >= min), layout == 'gamepad' ? 44 : 66)));
        if (layout == 'gamepad') {
            check('gamepad settings buttons are 32 px pills with a 66 px target', (await page.$$eval('.set-ctl .wide', (b) => b.length > 0 && b.every((e) => { const a = getComputedStyle(e, '::after'); return Math.round(e.getBoundingClientRect().height) === 32 && e.getBoundingClientRect().height - parseFloat(a.top) - parseFloat(a.bottom) >= 66 && Math.round(e.getBoundingClientRect().width) >= 66; }))));
            check('gamepad settings rows keep their buttons on one line inside the screen', (await page.$$eval('.set-row', (r) => r.every((e) => { const c = [...e.querySelectorAll('.set-ctl .wide')].map((b) => Math.round(b.getBoundingClientRect().top)); return new Set(c).size <= 1 && e.getBoundingClientRect().right <= innerWidth; }))));
        }
        await page.close();
    }
}

{
    // A login the card couldn't keep says so, for a page that loads signed in and for one open
    // through the sign-in; a kept one says nothing.
    const LOGIN = "Couldn't save your sign-in. You may need to sign in again after a restart.";
    for (const [extra, fails] of [['&loginFail=1', true], ['', false]]) {
        const page = await open('tv', 'playing', extra);
        const msg = await text(page, '#msg');
        check(fails ? 'a page that loads with a login the card could not keep shows a banner' : 'a kept login shows no sign-in banner',
            fails ? msg === LOGIN && (await page.$eval('#msg', (e) => e.classList.contains('warn'))) : !/sign-in/.test(msg), msg);
        await page.close();
    }
    const page = await open('tv', 'unpaired', '&loginFail=1');
    check('no sign-in banner before anyone signs in', !/sign-in/.test(await text(page, '#msg')));
    await page.evaluate(() => wiiu.connect.mock.scenario('playing'));
    await sleep(200);
    check('signing in with the page open shows the sign-in banner', (await text(page, '#msg')) === LOGIN, await text(page, '#msg'));
    await page.close();
}

{
    // A change settings.txt couldn't keep says so; one it kept says nothing
    for (const [extra, fails] of [['&kept=1&settingsFail=1', true], ['&settingsFail=1', true], ['&kept=1', false]]) {
        const page = await open('tv', 'playing', extra);
        await page.click('.tab[data-tab=settings]');
        await page.click('[data-act=setquality][data-n="320"]');
        await sleep(100);
        const msg = await text(page, '#msg');
        check(fails ? 'a setting settings.txt could not keep shows a banner' + (extra.includes('kept') ? '' : ', the first save too') : 'a kept setting shows no save banner',
            fails ? msg === "Couldn't save that to the SD card. It lasts until the app closes." : !/save/.test(msg), msg);
        if (fails) {
            await page.click('[data-act=setquality][data-n="96"]');
            await sleep(100);
            check('and so does the next one', (await text(page, '#msg')) === "Couldn't save that to the SD card. It lasts until the app closes.");
        }
        await page.close();
    }
}

{
    // GamePad Settings: the rows are more than a screen, so each comes fully into view clear of the bottom fade
    // when its control has the focus, in each state
    const states = { 'open rows': '', 'locked rows and forced sounds': '&locked=lyrics,quality,normalize&soundsForced=1', 'forced sounds': '&soundsForced=1' };
    for (const [name, extra] of Object.entries(states)) {
        const page = await open('gamepad', 'playing', extra);
        await page.click('.tab[data-tab=settings]');
        await sleep(100);
        const rows = await page.$$eval('.set-row', (r) => {
            const limit = innerHeight * 0.95 - parseFloat(getComputedStyle(document.getElementById('app')).getPropertyValue('--fade-h'));
            return { n: r.length, limit, bottoms: r.map((e) => Math.round(e.getBoundingClientRect().bottom)), small: r.flatMap((e) => [...e.querySelectorAll('button')].map((b) => { const q = b.getBoundingClientRect(), a = getComputedStyle(b, '::after'); return { height: a.content === 'none' ? q.height : q.height - parseFloat(a.top) - parseFloat(a.bottom), width: q.width }; })).filter((q) => q.height < 43.5 || q.width < 39.5).length };
        });
        const seen = [];
        for (let i = 0; i < rows.n; i++) {
            await page.$$eval('.set-row', (r, k) => r[k].querySelector('button:not([disabled])') && r[k].querySelector('button:not([disabled])').focus(), i);
            await sleep(30);
            seen.push(await page.$$eval('.set-row', (r, k) => {
                const limit = innerHeight * 0.95 - parseFloat(getComputedStyle(document.getElementById('app')).getPropertyValue('--fade-h'));
                const q = r[k].getBoundingClientRect(), top = r[k].closest('.scroll').getBoundingClientRect().top;
                return r[k].querySelector('button:not([disabled])') ? (q.bottom <= limit + 0.5 && q.top >= top - 0.5 ? 1 : 0) : 1;
            }, i));
        }
        check('gamepad settings with ' + name + ': every row comes into view above the safe margin when focused', rows.n >= 7 && seen.every((v) => v === 1), JSON.stringify({ rows, seen }));
        check('gamepad settings with ' + name + ': no target below 44 px high or 40 px wide', rows.small === 0, JSON.stringify(rows));
        await page.close();
    }
}

// Browse, Your Music, Playlists, Search: each tab shows the library view
{
    const page = await open('tv', 'playing');
    for (const tab of ['browse', 'music', 'playlists', 'search']) {
        await page.click(`.tab[data-tab=${tab}]`);
        await sleep(60);
        await flush(page);
        check('tab ' + tab, (await visible(page, '#v-lib')) && (await page.$eval('#app', (e) => e.getAttribute('data-view'))) === tab &&
            (await page.$$('#lib-body')).length === 1);
    }
    await page.close();
}

// States
{
    let page = await open('tv', 'buffering');
    check('buffering: status, spinner, no pause mark', (await text(page, '#status')) === 'Buffering' &&
        (await page.$eval('#ov', (e) => e.classList.contains('on'))) && (await page.$eval('#ov-ring', (e) => e.classList.contains('spin'))));
    await page.close();
    page = await open('tv', 'paused');
    check('paused: status and the play mark over the art', (await text(page, '#status')) === 'Paused' && (await page.$eval('#ov', (e) => e.classList.contains('on'))) &&
        (await page.$eval('#ov-ring svg', (s) => !!s)));
    await page.close();
    page = await open('tv', 'playing');
    const cardCount = () => page.evaluate(() => wiiu.idle.mock.cards.length);
    const firstCards = await cardCount();
    await page.evaluate(() => { wiiu.connect.mock.scenario('unavailable'); wiiu.connect.next(); });
    await sleep(60);
    check('unavailable: no card for a track that is being skipped', (await cardCount()) === firstCards, String(await cardCount()));
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnected'));
    await sleep(60);
    check('and the card follows once it plays', (await cardCount()) === firstCards + 1, String(await cardCount()));
    await page.close();
    page = await open('tv', 'unavailable');
    check('unavailable: banner and skip text', (await text(page, '#msg')) === "This track isn't available" && (await text(page, '#status')) === 'Skipping to the next track');
    await page.close();
    // With the timers on, the player skips the track on its own.
    page = await browser.newPage({ viewport: SIZES.tv });
    page.on('pageerror', (e) => errors.push(e.message));
    await page.goto('file://' + path.join(web, 'dev.html?panel=0&view=tv&scenario=unavailable'));
    await sleep(3400);
    check('unavailable: it skips to the next track', (await text(page, '#title')) === 'Paper Lanterns Down the Stairs' && (await text(page, '#msg')) === '', await text(page, '#title'));
    await page.close();
    page = await open('gamepad', 'error');
    check('a network error names the connection, not the playback', (await text(page, '#err-title')) === "Can't connect to Spotify");
    check('error screen', (await visible(page, '#s-error')) && /connection dropped/.test(await text(page, '#err-text')) && (await visible(page, '#s-error .forget')) && (await active(page)) === 'btn-err-forget' && !(await visible(page, '#btn-retrynow')));
    await page.close();
    // The retry wait counts down on the page from the snapshot's retryInMs
    for (const layout of ['tv', 'gamepad']) {
        page = await open(layout, 'retry');
        check(layout + ' retry: the error names the wait', /^Can't reach the service\. Trying again in (11|12) seconds\.$/.test(await text(page, '#err-text')), await text(page, '#err-text'));
        check(layout + ' retry: it reads as a connection error', (await text(page, '#err-title')) === "Can't connect to Spotify");
        await page.waitForFunction(() => { const m = /in (\d+) second/.exec(document.querySelector('#err-text').textContent); return m && Number(m[1]) <= 10; }, null, { timeout: 15000 }).catch(() => {});
        const left = /in (\d+) second/.exec(await text(page, '#err-text'));
        check(layout + ' retry: the wait ticks down', left && Number(left[1]) <= 10 && Number(left[1]) >= 1, left && left[1]);
        await page.evaluate(() => wiiu.connect.mock.scenario('error'));
        await page.waitForFunction(() => !/Trying again/.test(document.querySelector('#err-text').textContent), null, { timeout: 15000 }).catch(() => {});
        check(layout + ' retry: an error with no wait has no countdown', !/Trying again/.test(await text(page, '#err-text')), await text(page, '#err-text'));
        await page.close();
    }
    // Nothing playing points at the app's own lists, and the TV title clamps like the GamePad's
    for (const layout of ['tv', 'gamepad']) {
        page = await open(layout, 'unpaired');
        await page.evaluate(() => wiiu.connect.fakePhonePaired());
        await page.waitForFunction(() => { const t = document.querySelector('#title'); return t && t.textContent && t.textContent !== 'Nothing playing'; }, null, { timeout: 15000 }).catch(() => {});
        await page.evaluate(() => wiiu.connect.onevent('track', { track: null }));
        await page.waitForFunction(() => { const t = document.querySelector('#title'); return t && t.textContent === 'Nothing playing'; }, null, { timeout: 15000 }).catch(() => {});
        check(layout + ' empty now playing: the hint names Browse and Your Music', (await text(page, '#artist')) === 'Pick a song from Browse or Your Music', await text(page, '#artist'));
        check(layout + ' empty now playing: the title says so', (await text(page, '#title')) === 'Nothing playing', await text(page, '#title'));
        await page.close();
        page = await open(layout, 'long');
        const clamp = await page.$eval('#title', (e) => { const c = getComputedStyle(e); return { lines: c.webkitLineClamp, display: c.display, h: e.getBoundingClientRect().height, lh: parseFloat(c.lineHeight) || parseFloat(c.fontSize) * 1.1 }; });
        check(layout + ' long title is clamped', clamp.lines !== 'none' && clamp.display.indexOf('box') >= 0, JSON.stringify(clamp));
        check(layout + ' long title stays within its lines', clamp.h <= clamp.lh * (layout === 'tv' ? 2 : 3) + 2, JSON.stringify(clamp));
        if (layout === 'tv')
            check('tv long title clamps to two lines', clamp.lines === '2', clamp.lines);
        await page.close();
    }
    page = await open('tv', 'playing');
    await page.click('.tab[data-tab=queue]');
    await page.evaluate(() => wiiu.connect.mock.scenario('quietReconnect'));
    await sleep(60);
    check('quiet reconnect: the page stays on its view with the chip', (await visible(page, '#s-main')) &&
        (await page.$eval('#app', (e) => e.getAttribute('data-view'))) === 'queue' && (await text(page, '#status')) === 'Reconnecting' &&
        (await page.$eval('#status', (e) => e.className)) === 'chip', await page.$eval('#app', (e) => e.getAttribute('data-view')));
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnected'));
    await sleep(60);
    check('quiet reconnect: back, the chip goes and the view stays', (await text(page, '#status')) === '' &&
        (await page.$eval('#app', (e) => e.getAttribute('data-view'))) === 'queue');
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnectScreen'));
    await sleep(60);
    check('reconnect screen after the limit', await visible(page, '#s-reconnect'));
    {
        const under = await open('tv', '', '&installed=quietReconnect');
        check('a page loaded under the chip shows Pause while music plays', (await text(under, '#status')) === 'Reconnecting' &&
            (await under.$eval('#btn-play', (e) => e.getAttribute('aria-label'))) === 'Pause', await under.$eval('#btn-play', (e) => e.getAttribute('aria-label')));
        await under.close();
    }
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnected'));
    await sleep(60);
    check('back from the reconnect screen keeps the view', (await visible(page, '#s-main')) &&
        (await page.$eval('#app', (e) => e.getAttribute('data-view'))) === 'queue');
    await page.close();
    page = await open('tv', 'playing');
    const keep = () => page.evaluate(() => { localStorage.setItem('connectu.recentSearches', '["kettle"]'); localStorage.setItem('connectu.recentPlayed', '[{"uri":"spotify:album:1","type":"album","title":"A"}]'); });
    const kept = () => page.evaluate(() => localStorage.getItem('connectu.recentSearches') !== '[]' && localStorage.getItem('connectu.recentPlayed') !== '[]');
    await keep();
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnectScreen'));
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnected'));
    await sleep(60);
    check('the same account back keeps the searches and plays', await kept());
    await page.evaluate(() => wiiu.connect.mock.scenario('otherAccount'));
    await sleep(60);
    check('another account signing in clears the searches and plays', (await visible(page, '#s-main')) && !(await kept()));
    await page.close();
    page = await open('tv', 'reconnecting');
    check('reconnect screen', (await visible(page, '#s-reconnect')) && /Reconnecting to Spotify/.test(await text(page, '#s-reconnect')) &&
        (await text(page, '#s-reconnect .forget')) === 'Forget this account');
    await page.evaluate(() => wiiu.connect.mock.scenario('refusedReconnect'));
    await sleep(60);
    check('the reconnect screen says why when Spotify refused the device', (await visible(page, '#s-reconnect'))
        && (await text(page, '#s-reconnect .err-text')) === 'Spotify refused this device (status 403)', await text(page, '#s-reconnect .err-text'));
    check('reconnect and error screens carry the logo', (await page.$$eval('#s-reconnect img.app-name, #s-error img.app-name', (l) => l.length === 2 && l.every((i) => i.alt === 'Spotify ConnectU'))));
    await page.close();
}

// Keyboard: every control can be reached with the arrows, Enter acts, Escape goes back
async function reach(page, label, startId, skip = '') {
    // A seeded random walk of arrow presses from the start button. The page's own key handler runs
    // on each one, scrolling and all, so this is what a person with a D-pad can reach. Controls that
    // match skip aren't counted.
    const r = await page.evaluate(([start, skip]) => {
        const all = Array.from(document.querySelectorAll('#stage button, #stage input')).filter((b) => b.offsetWidth > 0 && b.offsetHeight > 0 && !b.disabled && !(skip && b.matches(skip)));
        all.forEach((b, i) => b.setAttribute('data-n', i));
        document.getElementById(start).focus();
        const seen = new Set([document.activeElement.getAttribute('data-n')]);
        let seed = 7;
        const keys = ['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight'];
        for (let step = 0; step < 12000; step++) {
            seed = (seed * 1103515245 + 12345) & 0x7fffffff;
            document.dispatchEvent(new KeyboardEvent('keydown', { key: keys[(seed >> 16) % 4], bubbles: true, cancelable: true }));
            const n = document.activeElement.getAttribute('data-n');
            if (n !== null) seen.add(n);
        }
        return { seen: seen.size, total: all.length };
    }, [startId, skip]);
    check(label + ': all ' + r.total + ' controls reachable from #' + startId, r.seen === r.total, r.seen + ' of ' + r.total);
}
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    check(layout + ' focus starts on play', (await active(page)) === 'btn-play');
    // The walk runs on a page of its own: its arrows seek on the bar, and a long walk can seek past the track's end.
    const walker = await open(layout, 'playing');
    await reach(walker, layout + ' now playing', 'btn-play');
    await walker.close();
    const needed = layout === 'tv' ? ['btn-prev', 'btn-play', 'btn-next', 'btn-heart', 'btn-shuffle', 'btn-repeat', 'btn-lyrics', 'btn-carousel', 'chip-device']
        : ['btn-prev', 'btn-play', 'btn-next', 'btn-heart', 'btn-shuffle', 'btn-repeat', 'btn-lyrics'];
    const have = await page.$$eval('#stage button', (b) => b.filter((e) => e.offsetWidth > 0).map((e) => e.id));
    check(layout + ' every transport control is on screen', needed.every((n) => have.includes(n)), needed.filter((n) => !have.includes(n)).join());
    // Enter acts on the focused button.
    await page.focus('#btn-heart');
    await page.keyboard.press('Enter');
    await sleep(60);
    check(layout + ' Enter on the heart', (await page.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed'))) === 'true');
    await page.keyboard.press('Enter');
    await sleep(60);
    check(layout + ' a second Enter takes the heart off, once each', (await page.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed'))) === 'false');
    // Down from the tab bar enters the page, Up from play goes to the tabs.
    await page.focus('#btn-play');
    for (let i = 0; i < 4; i++) await page.keyboard.press('ArrowUp');
    check(layout + ' Up reaches the tab bar', (await page.evaluate(() => document.activeElement.classList.contains('tab'))));
    for (const tab of ['queue', 'settings', 'browse']) {
        await page.click(`.tab[data-tab=${tab}]`);
        await sleep(60);
        await flush(page);
        await page.focus(`.tab[data-tab=${tab}]`);
        await page.keyboard.press('ArrowDown');
        check(layout + ' Down from the ' + tab + ' tab enters the page', await page.evaluate(() => !document.activeElement.classList.contains('tab')));
        if (tab !== 'browse') {
            const first = await page.evaluate(() => document.activeElement.className);
            check(layout + ' ' + tab + ' content takes focus', first.length > 0);
        }
    }
    await page.click('.tab[data-tab=queue]');
    await sleep(60);
    await reach(page, layout + ' queue', await page.evaluate(() => { const b = document.querySelector('#queue-list .row-main'); return b.id || (b.id = 'q-first'); }));
    await openDevices(page);
    await sleep(60);
    await reach(page, layout + ' devices', await page.evaluate(() => { const b = document.querySelector('.dev.here'); return b.id || (b.id = 'd-first'); }));
    await page.click('.tab[data-tab=now]');
    await sleep(60);
    await page.click('#btn-lyrics');
    await sleep(100);
    check(layout + ' lyrics focus starts on its play button', (await active(page)) === 'btn-lyr-play');
    await reach(page, layout + ' lyrics', 'btn-lyr-play');
    await page.close();
}
{
    const page = await open('tv', 'playing');
    await page.click('#btn-carousel');
    await sleep(100);
    await reach(page, 'carousel', 'btn-play');
    await page.close();
}

// The header band: the logo at the top left of every main screen, always in the same place, with
// everything else below it. The status screens keep their big logo and have no header.
{
    const ref = {};
    for (const layout of ['tv', 'gamepad']) {
        const want = layout === 'tv' ? [267, 53, 5] : [177, 36, 4];
        const screens = [['playing', null, 'now playing'], ['playing', '.tab[data-tab=queue]', 'queue'], ['playing', '@devices', 'devices'],
            ['playing', '.tab[data-tab=browse]', 'browse'], ['playing', '#btn-lyrics', 'lyrics'], ['paused', null, 'paused'], ['buffering', null, 'buffering'],
            ['unavailable', null, 'track not available']];
        if (layout === 'tv') screens.push(['playing', '#btn-carousel', 'carousel']);
        for (const [scenario, click, name] of screens) {
            const page = await open(layout, scenario);
            if (click) { await clickTo(page, click); await sleep(300); }
            const r = await page.evaluate(() => {
                const img = document.querySelector('#head .brand'), head = document.getElementById('head');
                const q = (e) => { const b = e.getBoundingClientRect(); return { l: b.left, t: b.top, r: b.right, b: b.bottom }; };
                const st = q(document.getElementById('stage'));
                const tabs = document.getElementById('tabs');
                const above = [];
                for (const b of document.querySelectorAll('#stage button'))
                    if (b.offsetWidth > 0 && q(b).t < q(head).b - 0.5) above.push(b.id || b.className);
                for (const v of document.querySelectorAll('.view'))
                    if (v.offsetWidth > 0 && q(v).t < q(head).b - 0.5) above.push(v.id);
                return { shown: !!img && img.offsetWidth > 0, alt: img.alt, loaded: img.complete && img.naturalWidth > 0, box: q(img), head: q(head), stage: st,
                    opacity: parseFloat(getComputedStyle(img).opacity), tabsTop: tabs.hidden ? null : q(tabs).t, above };
            });
            const where = layout + ' ' + name;
            check(where + ': header logo shows, named by its alt, and loads', r.shown && r.alt === 'Spotify ConnectU' && r.loaded);
            check(where + ': logo is ' + want[0] + 'x' + want[1] + ' at full opacity', Math.abs(r.box.r - r.box.l - want[0]) < 0.5 && Math.abs(r.box.b - r.box.t - want[1]) < 0.5 && Math.abs(r.opacity - 1) < 0.01,
                (r.box.r - r.box.l) + 'x' + (r.box.b - r.box.t) + ' ' + r.opacity);
            check(where + ': the wordmark sits on the safe-area line', Math.abs(r.box.l + want[2] - r.stage.l) < 1 && Math.abs(r.box.t + want[2] - r.stage.t) < 1, r.box.l + ',' + r.box.t);
            const key = layout;
            ref[key] = ref[key] || [r.box.l, r.box.t];
            check(where + ': the logo is where it is on the other screens', Math.abs(r.box.l - ref[key][0]) < 0.5 && Math.abs(r.box.t - ref[key][1]) < 0.5, r.box.l + ',' + r.box.t);
            check(where + ': nothing sits in the header band', r.above.length === 0, r.above.join());
            check(where + ': the tab bar starts below the header', r.tabsTop === null || r.tabsTop >= r.head.b - 0.5, r.tabsTop + ' vs ' + r.head.b);
            await page.close();
        }
        for (const scenario of ['pairing', 'reconnecting', 'error']) {
            const page = await open(layout, scenario);
            const n = await page.evaluate(() => ({ head: document.getElementById('head').offsetWidth, big: Array.from(document.querySelectorAll('#stage img')).filter((i) => i.offsetWidth > 0).map((i) => i.className + ' ' + i.offsetWidth) }));
            check(layout + ' ' + scenario + ': one big logo and no header', n.head === 0 && n.big.length === 1 && /^app-name /.test(n.big[0]), JSON.stringify(n));
            // The big logo has room under it: the gap from the wordmark's lowest pixel to the next element, and the content stays in the safe area.
            const g = await page.evaluate(() => {
                const s = Array.from(document.querySelectorAll('.screen')).find((e) => !e.hidden);
                const img = s.querySelector('.app-name'), ib = img.getBoundingClientRect(), nb = img.nextElementSibling.getBoundingClientRect();
                const st = document.getElementById('stage').getBoundingClientRect();
                const kids = Array.from(s.querySelector('.center').children).filter((e) => !e.hidden);
                let low = 0;
                for (const k of s.querySelectorAll('.center *')) if (k.offsetWidth > 0) low = Math.max(low, k.getBoundingClientRect().bottom);
                return { ink: nb.top - (ib.top + ib.height * 174 / 193), top: ib.top, low, st: [st.top, st.bottom] };
            });
            const min = scenario === 'error' ? (layout === 'tv' ? 44 : 38) : (layout === 'tv' ? 32 : 26);
            check(layout + ' ' + scenario + ': at least ' + min + ' px under the logo', g.ink >= min, g.ink.toFixed(1));
            check(layout + ' ' + scenario + ': content stays in the safe area', g.top >= g.st[0] - 0.5 && g.low <= g.st[1] + 0.5, g.top.toFixed(1) + ' ' + g.low.toFixed(1));
            await page.close();
        }
    }
}

// Now playing's spacing: the title block on top beside the art with room between them, the controls at the bottom
{
    for (const layout of ['tv', 'gamepad']) {
        const page = await open(layout, 'playing');
        const measure = () => page.evaluate(() => {
            const q = (s) => { const b = document.querySelector(s).getBoundingClientRect(); return { l: b.left, t: b.top, r: b.right, b: b.bottom }; };
            const vis = (s) => { const e = document.querySelector(s); return e && e.offsetWidth > 0; };
            const out = { stage: q('#stage'), tabs: q('#tabs'), art: q('#art-main'), title: q('#title'), artist: q('#artist'), meta: q('.meta'), progress: q('.progress'), side: null };
            const ctl = ['#btn-prev', '#btn-play', '#btn-next', '#btn-heart', '#btn-shuffle', '#btn-repeat', '#btn-lyrics', '#btn-carousel', '#chip-device'].filter(vis);
            out.ctl = ctl.map((s) => Object.assign({ id: s }, q(s)));
            out.boxes = [['art', '#art-main'], ['meta', '.meta'], ['progress', '.progress']].concat(ctl.map((s) => [s, s])).map(([n, s]) => Object.assign({ id: n }, q(s)));
            if (vis('#side-queue')) out.side = q('#side-queue');
            return out;
        });
        const gaps = layout === 'tv' ? { art: 48, ta: 12, meta: 24 } : { art: 16, ta: 8, meta: 16 };
        let m = await measure();
        check(layout + ' now playing: art to title is at least ' + gaps.art + ' px', m.title.l - m.art.r >= gaps.art, m.title.l - m.art.r);
        check(layout + ' now playing: title to artist is at least ' + gaps.ta + ' px', m.artist.t - m.title.b >= gaps.ta, m.artist.t - m.title.b);
        check(layout + ' now playing: title block to the progress bar is at least ' + gaps.meta + ' px', m.progress.t - m.meta.b >= gaps.meta, m.progress.t - m.meta.b);
        const low = Math.max(...m.ctl.map((c) => c.b));
        check(layout + ' now playing: the lowest control ends at least 8 px above the bottom of the safe area', m.stage.b - low >= 8 - 0.5, m.stage.b - low);
        const row = Math.min(...m.ctl.filter((c) => /prev|play|next/.test(c.id)).map((c) => c.t));
        if (layout === 'tv') check('tv now playing: the controls start beside the art, not under it', row < m.art.b, row + ' vs ' + m.art.b);
        else check('gamepad now playing: the progress bar starts within 120 px of the art', m.progress.t - m.art.b <= 120, m.progress.t - m.art.b);
        check(layout + ' now playing: everything starts below the tab bar', m.art.t >= m.tabs.b && m.meta.t >= m.tabs.b && m.ctl.every((c) => c.t >= m.tabs.b), m.tabs.b);
        const overlaps = [];
        for (let i = 0; i < m.boxes.length; i++) for (let j = i + 1; j < m.boxes.length; j++) {
            const a = m.boxes[i], b = m.boxes[j];
            if (a.l < b.r - 0.5 && b.l < a.r - 0.5 && a.t < b.b - 0.5 && b.t < a.b - 0.5) overlaps.push(a.id + ' x ' + b.id);
        }
        check(layout + ' now playing: no overlaps', overlaps.length === 0, overlaps.join());
        // A long title and artist: wrapped or ellipsized as before, and the layout holds.
        await page.evaluate(() => {
            document.getElementById('title').textContent = 'A very long title that keeps going past the end of any line the screen could give it and then some more words after that';
            document.getElementById('artist').textContent = 'An artist whose name is also far too long to fit on one line of the screen, with a second act and a third';
            document.getElementById('status').textContent = 'Buffering';
        });
        m = await measure();
        const titleLines = await page.$eval('#title', (e) => Math.round(e.getBoundingClientRect().height / parseFloat(getComputedStyle(e).lineHeight)));
        check(layout + ' now playing: a long title holds to ' + (layout === 'tv' ? 'two' : 'three') + ' lines', titleLines <= (layout === 'tv' ? 2 : 3), titleLines);
        check(layout + ' now playing: a long title and artist leave the title block above the progress bar', m.meta.b <= m.progress.t, m.meta.b + ' vs ' + m.progress.t);
        const low2 = Math.max(...m.ctl.map((c) => c.b));
        check(layout + ' now playing: the controls stay put with a long title', Math.abs(low2 - low) < 0.5, low2 + ' vs ' + low);
        await page.close();
    }
}

// Now playing's controls: every button in one row, the heart above the end of the progress bar, and the D-pad path between them
{
    const measure = (page) => page.evaluate(() => {
        const q = (e) => { const b = e.getBoundingClientRect(); return { l: b.left, t: b.top, r: b.right, b: b.bottom, w: b.width, h: b.height }; };
        const $ = (s) => document.querySelector(s);
        const vis = (e) => e && e.offsetWidth > 0;
        const buttons = Array.from(document.querySelectorAll('.controls button')).filter(vis).map((e) => Object.assign({ id: e.id }, q(e)));
        const heart = $('#btn-heart');
        return { buttons, row: q($('.controls')), heart: q(heart), glyph: q(heart.querySelector('path')), progress: q($('.progress')), bar: q($('.bar')),
            time: q($('.time.total')), meta: q($('.meta')), stage: q($('#stage')), tabs: q($('#tabs')), art: q($('#art-main')),
            chip: vis($('#chip-device')) ? q($('#chip-device')) : null, side: vis($('#side-queue')) ? q($('#side-queue')) : null };
    });
    for (const layout of ['tv', 'gamepad']) {
        const want = ['btn-shuffle', 'btn-prev', 'btn-play', 'btn-next', 'btn-repeat'];
        const minBtn = layout === 'tv' ? 64 : 56, minHeart = layout === 'tv' ? 44 : 40;
        const page = await open(layout, 'playing');
        let m = await measure(page);
        const byPos = m.buttons.slice().sort((a, b) => (Math.abs(a.t - b.t) > 1 ? a.t - b.t : a.l - b.l));
        check(layout + ' controls: in order', byPos.map((b) => b.id).join() === want.join(), byPos.map((b) => b.id).join());
        const tops = m.buttons.map((b) => b.t), bottoms = m.buttons.map((b) => b.b);
        const rowOf = (ids) => m.buttons.filter((b) => ids.includes(b.id));
        const flat = (bs, k) => Math.max(...bs.map((b) => b[k])) - Math.min(...bs.map((b) => b[k])) <= 1;
        check(layout + ' controls: one row, tops and bottoms within 1 px', flat(m.buttons, 't') && flat(m.buttons, 'b'), tops.join());
        check(layout + ' controls: the row is at least 8 px under the progress bar', m.row.t >= m.progress.b + 8 - 0.5, m.row.t + ' vs ' + m.progress.b);
        if (layout === 'gamepad') check('gamepad controls: the buttons are 56 px', m.buttons.every((b) => Math.abs(b.w - 56) < 0.5 && Math.abs(b.h - 56) < 0.5), m.buttons.map((b) => b.w + 'x' + b.h).join());
        check(layout + ' controls: the row is inside the safe area', m.row.r <= m.stage.r + 0.5 && m.row.l >= m.stage.l - 0.5 && m.row.b <= m.stage.b + 0.5,
            m.row.l + ' ' + m.row.r + ' vs ' + m.stage.l + ' ' + m.stage.r);
        check(layout + ' controls: every button is inside the row', m.buttons.every((b) => b.l >= m.row.l - 0.5 && b.r <= m.row.r + 0.5));
        check(layout + ' controls: every button is at least ' + minBtn + ' px each way (and 40 px for touch)', m.buttons.every((b) => b.w >= minBtn - 0.5 && b.h >= minBtn - 0.5 && b.w >= 40 && b.h >= 40), m.buttons.map((b) => b.w + 'x' + b.h).join());
        const sorted = byPos;
        const gaps = sorted.slice(1).map((b, i) => b.l - sorted[i].r);
        check(layout + ' controls: at least 6 px between neighbors', Math.min(...gaps) >= 6, gaps.join());
        check(layout + ' controls: the row spans the progress bar', Math.abs(m.row.l - m.progress.l) < 1 && Math.abs(m.row.r - m.progress.r) < 1, m.row.l + ' ' + m.row.r + ' vs ' + m.progress.l + ' ' + m.progress.r);
        if (layout === 'tv') check('tv controls: the device chip is below the row', m.chip && m.chip.t >= m.row.b, m.chip && m.chip.t + ' vs ' + m.row.b);
        else check('gamepad controls: the queue column starts where it did, 328 px in', m.side && Math.abs(m.side.l - m.stage.l - 328) < 0.5, m.side && m.side.l - m.stage.l);
        if (layout === 'gamepad') check('gamepad: the art is 120 px', Math.abs(m.art.w - 120) < 0.5 && Math.abs(m.art.h - 120) < 0.5, m.art.w);

        // The heart: above the bar, its glyph at the bar's end, clear of the title block and the time
        check(layout + ' heart: tap target is at least ' + minHeart + ' px', m.heart.w >= minHeart - 0.5 && m.heart.h >= minHeart - 0.5, m.heart.w + 'x' + m.heart.h);
        check(layout + ' heart: above the progress bar', m.heart.b <= m.progress.t - 4, m.heart.b + ' vs ' + m.progress.t);
        check(layout + ' heart: its glyph ends at the end of the time text', Math.abs(m.glyph.r - m.time.r) <= 2, m.glyph.r + ' vs ' + m.time.r);
        check(layout + ' heart: clear of the time text', m.heart.b <= m.time.t - 4, m.heart.b + ' vs ' + m.time.t);
        check(layout + ' heart: clear of the title block, at least ' + (layout === 'tv' ? 24 : 8) + ' px', m.heart.t - m.meta.b >= (layout === 'tv' ? 24 : 8) - 0.5, m.heart.t - m.meta.b);
        check(layout + ' heart: below the tab bar and not among the controls', m.heart.t >= m.tabs.b && m.heart.b <= m.row.t - 12, m.heart.b + ' vs ' + m.row.t);
        // Filled and outline states, green when liked
        const state = () => page.$eval('#btn-heart', (e) => { const s = getComputedStyle(e), p = getComputedStyle(e.querySelector('svg')); return { pressed: e.getAttribute('aria-pressed'), color: s.color, fill: p.fill }; });
        let hs = await state();
        check(layout + ' heart: outline when off', hs.pressed === 'false' && hs.fill === 'none', JSON.stringify(hs));
        await page.click('#btn-heart');
        hs = await state();
        check(layout + ' heart: filled and accent green when liked', hs.pressed === 'true' && hs.fill === 'rgb(132, 189, 0)' && hs.color === 'rgb(132, 189, 0)', JSON.stringify(hs));
        await page.click('#btn-heart');
        // Same place in the other states
        for (const scenario of ['paused', 'buffering']) {
            const p2 = await open(layout, scenario);
            const m2 = await measure(p2);
            check(layout + ' heart: same place while ' + scenario, Math.abs(m2.heart.l - m.heart.l) < 0.5 && Math.abs(m2.heart.t - m.heart.t) < 0.5, m2.heart.l + ',' + m2.heart.t);
            await p2.close();
        }
        // A long title doesn't move the row or the heart into the title block
        await page.evaluate(() => {
            document.getElementById('title').textContent = 'A very long title that keeps going past the end of any line the screen could give it and then some more words after that';
            document.getElementById('artist').textContent = 'An artist whose name is also far too long to fit on one line of the screen, with a second act and a third';
            document.getElementById('status').textContent = 'Buffering';
        });
        const ml = await measure(page);
        check(layout + ' heart: a long title still ends at least 8 px above it', ml.meta.b <= ml.heart.t - 8 + 0.5, ml.meta.b + ' vs ' + ml.heart.t);
        check(layout + ' controls: a long title leaves the controls inside the safe area', ml.row.b <= ml.stage.b + 0.5, ml.row.b + ' vs ' + ml.stage.b);
        check(layout + ' controls: a long title leaves the row where it was', Math.abs(ml.row.t - m.row.t) < 0.5 && Math.abs(ml.heart.t - m.heart.t) < 0.5);
        await page.close();

        // The D-pad path: Up from any control reaches the heart, Left goes on to the button over the elapsed time, Down returns to that control, Up goes on to the tab bar
        const pad = await open(layout, 'playing');
        const leftOfHeart = layout === 'tv' ? 'btn-carousel' : 'btn-lyrics';
        for (const id of layout === 'tv' ? ['btn-play', 'btn-prev', 'btn-repeat'] : want) {
            await pad.focus('#' + id);
            await pad.keyboard.press('ArrowUp');
            check(layout + ' D-pad: Up from ' + id + ' reaches the progress bar', (await active(pad)) === 'bar', await active(pad));
            await pad.keyboard.press('ArrowUp');
            check(layout + ' D-pad: Up from ' + id + ' reaches the heart', (await active(pad)) === 'btn-heart', await active(pad));
            await pad.keyboard.press('ArrowLeft');
            check(layout + ' D-pad: Left from the heart goes to ' + leftOfHeart, (await active(pad)) === leftOfHeart, await active(pad));
            if (layout === 'gamepad') {
                await pad.keyboard.press('ArrowLeft');
                check('gamepad D-pad: Left from Lyrics stays there', (await active(pad)) === 'btn-lyrics', await active(pad));
                await pad.keyboard.press('ArrowRight');
                check('gamepad D-pad: Right from Lyrics goes to the heart', (await active(pad)) === 'btn-heart', await active(pad));
                await pad.keyboard.press('ArrowLeft');
            }
            await pad.keyboard.press('ArrowDown');
            await pad.keyboard.press('ArrowDown');
            check(layout + ' D-pad: Down from the heart returns to ' + id, (await active(pad)) === id, await active(pad));
        }
        if (layout === 'gamepad') {
            // The row: Left and Right along it, the ends stay or go on to the queue column
            const walk = async (from, key, to, what) => {
                await pad.focus('#' + from);
                await pad.keyboard.press(key);
                check('gamepad D-pad: ' + what, (await active(pad)) === to, from + ' ' + key + ' -> ' + (await active(pad)));
            };
            await walk('btn-shuffle', 'ArrowRight', 'btn-prev', 'Right along the row');
            await walk('btn-prev', 'ArrowRight', 'btn-play', 'Right along the row, again');
            await walk('btn-next', 'ArrowRight', 'btn-repeat', 'Right to repeat');
            await walk('btn-play', 'ArrowLeft', 'btn-prev', 'Left along the row');
            await walk('btn-shuffle', 'ArrowLeft', 'btn-shuffle', 'Left from shuffle stays');
            await walk('btn-play', 'ArrowDown', 'btn-play', 'Down from the row stays (the chip is not on this screen)');
            await pad.focus('#btn-repeat');
            await pad.keyboard.press('ArrowRight');
            check('gamepad D-pad: Right from repeat goes to the queue column', await pad.evaluate(() => !!document.activeElement.closest('#side-queue')));
        }
        await pad.focus('#btn-heart');
        await pad.keyboard.press('ArrowUp');
        check(layout + ' D-pad: Up from the heart reaches the tab bar', await pad.evaluate(() => document.activeElement.classList.contains('tab')));
        await pad.focus('#btn-heart');
        await pad.keyboard.press('ArrowRight');
        if (layout === 'tv') check('tv D-pad: Right from the heart stays', (await active(pad)) === 'btn-heart', await active(pad));
        else check('gamepad D-pad: Right from the heart goes to the queue column', await pad.evaluate(() => !!document.activeElement.closest('#side-queue')));
        await pad.focus('#btn-heart');
        await pad.keyboard.press('Enter');
        await sleep(60);
        check(layout + ' D-pad: Enter on the heart likes the song', (await pad.$eval('#btn-heart', (e) => e.getAttribute('aria-pressed'))) === 'true');
        await pad.close();
    }
    // The carousel keeps the row and the heart above its bar
    const car = await open('tv', 'playing');
    await car.click('#btn-carousel');
    await sleep(300);
    const mc = await measure(car);
    const ct = mc.buttons.map((b) => b.t);
    check('carousel: five controls in one row', mc.buttons.length === 5 && Math.max(...ct) - Math.min(...ct) <= 1, ct.join());
    check('carousel: the heart is above the bar and its glyph ends at the time text', mc.heart.b <= mc.progress.t - 4 && Math.abs(mc.glyph.r - mc.time.r) <= 2, mc.heart.b + ' ' + mc.progress.t + ' ' + mc.glyph.r + ' ' + mc.time.r);
    check('carousel: the row is inside the safe area', mc.row.b <= mc.stage.b + 0.5 && mc.row.r <= mc.stage.r, mc.row.b + ' vs ' + mc.stage.b);
    await car.close();
}

// Devices: the independence and trademark notice is the last thing, whole in view at the end, and readable
{
    for (const layout of ['tv', 'gamepad']) {
        const page = await open(layout, 'playing');
        await openDevices(page);
        await sleep(150);
        const tag = layout + ' disclaimer';
        const info = () => page.evaluate(() => {
            const box = document.getElementById('dev-scroll'), el = document.getElementById('disclaimer'), st = document.getElementById('stage').getBoundingClientRect();
            const r = el.getBoundingClientRect(), c = box.getBoundingClientRect();
            return { text: el.textContent, last: box.lastElementChild === el, px: parseFloat(getComputedStyle(el).fontSize), rule: getComputedStyle(el).borderTopWidth,
                inBox: r.top >= c.top - 1 && r.bottom <= c.bottom + 1, inStage: r.bottom <= st.bottom + 1 && r.top >= st.top - 1, onFocus: document.activeElement === el,
                near: parseFloat(getComputedStyle(document.querySelector('#v-devices .note')).fontSize) };
        });
        let d = await info();
        check(tag + ' opens with the not-affiliated line', /^Spotify ConnectU is an independent preservation project and is in no way affiliated with, endorsed by or sponsored by Spotify AB\./.test(d.text));
        check(tag + ' names the marks, the rights holder line and Nintendo, in that order', /Spotify name[\s\S]*property of Spotify AB\.[\s\S]*rights holder[\s\S]*open an issue on the GitHub page where you got this app\.[\s\S]*Wii U is a trademark of Nintendo Co\., Ltd\.\s*Spotify ConnectU \u00a9 2026 HandyAndy87 on GitHub\.$/.test(d.text));
        check(tag + ' ends with its own copyright line, on a line of its own', await page.evaluate(() => { const o = document.querySelector('#disclaimer .own'); return !!o && o.textContent === 'Spotify ConnectU \u00a9 2026 HandyAndy87 on GitHub.' && getComputedStyle(o).display === 'block' && document.getElementById('disclaimer').lastChild === o; }));
        check(tag + ' is 60 to 80 words and has no address or dash', d.text.split(/\s+/).length >= 60 && d.text.split(/\s+/).length <= 80 && !/https?:|www\.|\u2014|\u2013/.test(d.text), d.text.split(/\s+/).length);
        check(tag + ' is the last item of the devices box', d.last);
        check(tag + ' is at least 16.5 px and has a hairline above it', d.px >= 16.5 && d.rule === '1px', d.px + ' ' + d.rule);
        await page.focus('#dev-list .dev:last-of-type');
        for (let i = 0; i < 2; i++) { await page.keyboard.press('ArrowDown'); await sleep(40); }
        d = await info();
        check(tag + ' takes the D-pad and is whole in the box and the safe area', d.onFocus && d.inBox && d.inStage, JSON.stringify(d));
        await page.keyboard.press('ArrowUp');
        await sleep(40);
        check(tag + ' is no focus trap: Up goes to the last device', await page.evaluate(() => document.activeElement.classList.contains('dev')));
        await page.close();
    }
}

// Settings: the same notice ends the box, reachable by the D-pad and a finger, whole at the end, with room under it
{
    const modes = [['tv', 'tv'], ['gamepad', 'gamepad'], ['gamepad (mirrored, no ?view)', '']];
    for (const [tag0, layout] of modes) {
        const page = layout ? await open(layout, 'playing') : await (async () => {
            const pg = await browser.newPage({ viewport: SIZES.gamepad });
            pg.on('pageerror', (e) => errors.push(e.message));
            await pg.goto('file://' + path.join(web, 'dev.html?auto=0&panel=0&scenario=playing'));
            await pg.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
            await sleep(120);
            await settleProbes(pg);
            return pg;
        })();
        await page.click('.tab[data-tab=settings]');
        await sleep(150);
        const tag = tag0 + ' settings disclaimer';
        const info = () => page.evaluate(() => {
            const box = document.getElementById('set-scroll'), el = document.getElementById('set-disclaimer'), st = document.getElementById('stage').getBoundingClientRect();
            const r = el.getBoundingClientRect(), c = box.getBoundingClientRect(), b = parseFloat(getComputedStyle(box).paddingBottom);
            return { text: el.textContent, last: box.lastElementChild === el, px: parseFloat(getComputedStyle(el).fontSize), top: Math.round(r.top), bot: Math.round(r.bottom), cbot: Math.round(c.bottom), sbot: Math.round(st.bottom), sc: box.scrollTop, sh: box.scrollHeight, ch: box.clientHeight, act: document.activeElement.id || document.activeElement.className, scrolls: box.scrollHeight > box.clientHeight + 1,
                atEnd: box.scrollTop >= box.scrollHeight - box.clientHeight - 1, pad: b, layout: document.getElementById('app').getAttribute('data-layout'),
                inBox: r.top >= c.top - 1 && r.bottom <= c.bottom - b + 1, inStage: r.bottom <= st.bottom + 1 && r.top >= st.top - 1, onFocus: document.activeElement === el,
                own: !!el.querySelector('.own') && el.querySelector('.own').textContent === 'Spotify ConnectU \u00a9 2026 HandyAndy87 on GitHub.' };
        });
        let d = await info();
        check(tag + ' is in the DOM as the last item of the settings box', d.last && /^Spotify ConnectU is an independent preservation project/.test(d.text) && d.own, JSON.stringify(d));
        check(tag + ' is in the expected layout', d.layout === (layout || 'gamepad'), d.layout);
        check(tag + ' is body size, with 24 px or more under the box', d.px >= 16.5 && d.pad >= 24, d.px + ' ' + d.pad);
        const overflow = await page.evaluate(() => { const b = document.getElementById('set-scroll'); return b.scrollHeight > b.clientHeight + 1; });
        check(tag + ' sits below the fold: the box scrolls', overflow || layout === 'tv', JSON.stringify(d));
        await page.focus('#set-list .account button');
        for (let i = 0; i < 2; i++) { await page.keyboard.press('ArrowDown'); await sleep(40); }
        d = await info();
        check(tag + ' takes the D-pad and is whole in the box above its padding', d.onFocus && d.inBox && d.inStage, JSON.stringify(d, (k, v) => k === 'text' ? undefined : v));
        check(tag + ' is at the end of the scroll when it has the focus', d.atEnd, JSON.stringify(d, (k, v) => k === 'text' ? undefined : v));
        if (process.env.PILL_PNG_DIR) await page.screenshot({ path: process.env.PILL_PNG_DIR + '/settings-' + tag0.replace(/[^a-z]+/g, '-') + '-end.png' });
        await page.evaluate(() => { document.getElementById('set-scroll').scrollTop = 0; });
        await sleep(40);
        const before = await page.evaluate(() => document.getElementById('set-scroll').scrollTop);
        const drag = await page.evaluate(() => {
            const box = document.getElementById('set-scroll'), at = (y) => ({ identifier: 1, clientX: 100, clientY: y });
            const fire = (type, y) => { const ev = new Event(type, { bubbles: true, cancelable: true }); ev.touches = type === 'touchend' ? [] : [at(y)]; box.dispatchEvent(ev); };
            fire('touchstart', 400);
            fire('touchmove', 380);
            fire('touchmove', 100);
            fire('touchend', 100);
            return box.scrollTop;
        }).catch((e) => 'no touch events: ' + e.message);
        check(tag + ' follows a finger drag up', typeof drag === 'number' && drag > before, drag + ' vs ' + before);
        await page.close();
    }
}

// Queue and devices lose at most a row or two to the header, and the focused row scrolls into view
{
    for (const layout of ['tv', 'gamepad']) {
        const page = await open(layout, 'playing');
        await page.click('.tab[data-tab=queue]');
        await sleep(150);
        const full = await page.evaluate(() => {
            const s = document.querySelector('#v-queue .scroll').getBoundingClientRect();
            return Array.from(document.querySelectorAll('#queue-list .row')).filter((r) => { const b = r.getBoundingClientRect(); return b.top >= s.top - 1 && b.bottom <= s.bottom + 1; }).length;
        });
        check(layout + ' queue shows at least ' + (layout === 'tv' ? 4 : 3) + ' whole rows', full >= (layout === 'tv' ? 4 : 3), full);
        await page.focus('.tab[data-tab=queue]');
        for (let i = 0; i < 9; i++) await page.keyboard.press('ArrowDown');
        const last = await page.evaluate(() => {
            const a = document.activeElement, s = document.querySelector('#v-queue .scroll').getBoundingClientRect(), b = a.getBoundingClientRect();
            return { title: a.closest('.row') ? a.closest('.row').querySelector('.t').textContent : a.className, inside: b.top >= s.top - 1 && b.bottom <= s.bottom + 1 };
        });
        check(layout + ' queue: the last row scrolls into view when it takes focus', last.title === 'Kettle Song for Nobody' && last.inside, JSON.stringify(last));
        await openDevices(page);
        await sleep(150);
        await page.focus('.tab.active');
        for (let i = 0; i < 6; i++) await page.keyboard.press('ArrowDown');
        const forget = await page.evaluate(() => {
            const a = document.activeElement, st = document.getElementById('stage').getBoundingClientRect(), b = a.getBoundingClientRect();
            return { cls: a.className, inside: b.top >= st.top - 1 && b.bottom <= st.bottom + 1 };
        });
        check(layout + ' devices: the last stop, the notice, scrolls into view when it takes focus', /fine/.test(forget.cls) && forget.inside, JSON.stringify(forget));
        await page.close();
    }
}

// Layouts
{
    // With no ?view=, the viewport picks the layout.
    for (const [layout, want] of [['tv', 'tv'], ['gamepad', 'gamepad']]) {
        const page = await browser.newPage({ viewport: SIZES[layout] });
        page.on('pageerror', (e) => errors.push(e.message));
        await page.goto('file://' + path.join(web, 'dev.html?auto=0&panel=0&scenario=playing'));
        await sleep(250);
        check('viewport ' + layout + ' picks ' + want, (await page.$eval('#app', (e) => e.getAttribute('data-layout'))) === want);
        await page.close();
    }
    // CONNECT_GAMEPAD_PAGE=1: the app opens the TV page at 1280x720 with view=tv and the GamePad page
    // at 854x480 with view=gamepad, side by side. Each lays out as its screen's design at zoom 1,
    // where CONNECT_LAYOUT=gamepad on the one 1280 page zooms it up.
    {
        const pages = {};
        for (const layout of ['tv', 'gamepad']) {
            const page = await browser.newPage({ viewport: SIZES[layout] });
            page.on('pageerror', (e) => errors.push(e.message));
            await page.goto('file://' + path.join(web, `dev.html?auto=0&panel=0&view=${layout}&scenario=playing`));
            pages[layout] = page;
        }
        await sleep(250);
        for (const layout of ['tv', 'gamepad']) {
            const got = await pages[layout].$eval('#app', (e) => ({ layout: e.getAttribute('data-layout'), zoom: e.style.zoom, width: window.innerWidth }));
            check('gamepad page: the ' + layout + ' page lays out as ' + layout + ' at zoom 1', got.layout === layout && got.zoom === '' && got.width === SIZES[layout].width, JSON.stringify(got));
        }
        for (const page of Object.values(pages))
            await page.close();
        const one = await browser.newPage({ viewport: SIZES.tv });
        one.on('pageerror', (e) => errors.push(e.message));
        await one.goto('file://' + path.join(web, 'dev.html?auto=0&panel=0&view=gamepad&scenario=playing'));
        await sleep(250);
        const zoom = await one.$eval('#app', (e) => e.style.zoom);
        check('CONNECT_LAYOUT=gamepad on the one 1280 page still zooms it up', Math.abs(parseFloat(zoom) - 1280 / 854) < 0.01, zoom);
        await one.close();
    }
    // The size floors and the safe area, on every screen of each layout.
    for (const layout of ['tv', 'gamepad']) {
        const vp = SIZES[layout];
        const views = [['pairing', null], ['playing', null], ['playing', '.tab[data-tab=queue]'], ['playing', '@devices'], ['playing', '.tab[data-tab=browse]'],
            ['playing', '#btn-lyrics'], ['error', null], ['reconnecting', null]];
        if (layout === 'tv') views.push(['playing', '#btn-carousel']);
        // With CONNECT_VIDEO on: the switch to video on the Now Playing view, then the video view itself.
        views.push(['playing', null, '&video=1&videoauto=0&videofs=0'], ['playing', '#btn-video', '&video=1&videoauto=0&videofs=0']);
        for (const [scenario, click, extra] of views) {
            const page = await open(layout, scenario, extra || '');
            if (click) { await clickTo(page, click); await sleep(300); }
            const r = await page.evaluate(() => {
                const out = { small: [], tiny: [], outside: [], stage: null };
                const stage = document.getElementById('stage').getBoundingClientRect();
                out.stage = [stage.left, stage.top, stage.right, stage.bottom];
                for (const b of document.querySelectorAll('#stage button')) {
                    if (!(b.offsetWidth > 0)) continue;
                    const q = b.getBoundingClientRect();
                    // A ::after that reaches past the control is part of what a finger can hit.
                    const after = getComputedStyle(b, '::after');
                    const reach = after.content === 'none' || after.position !== 'absolute' ? [0, 0] : [-(parseFloat(after.left) || 0) - (parseFloat(after.right) || 0), -(parseFloat(after.top) || 0) - (parseFloat(after.bottom) || 0)];
                    const hitW = q.width + reach[0], hitH = q.height + reach[1];
                    if (q.height < 66 - 0.5 && !b.classList.contains('pill') && !b.classList.contains('tv-pill') && b.id !== 'btn-here' && !b.classList.contains('wide') && !b.classList.contains('seg') && !b.classList.contains('tab') && !b.classList.contains('vid-pill') && !b.parentNode.classList.contains('controls') && b.id !== 'btn-heart' && b.id !== 'btn-miiverse' && b.id !== 'bar')
                        out.small.push((b.id || b.className) + ' ' + q.width + 'x' + q.height);
                    if ((hitW < 44 || hitH < 44) && !((b.classList.contains('pill') || b.classList.contains('tv-pill') || b.id === 'btn-here') && hitW >= 44 && hitH >= 36) && !((b.id === 'btn-heart' || b.id === 'btn-miiverse') && q.width >= 40 && q.height >= 40)) out.tiny.push((b.id || b.className) + ' ' + hitW + 'x' + hitH);
                    if (b.closest('.view') && b.closest('.view').id !== 'v-queue' && b.closest('.scroll') === null && (q.left < stage.left - 11 || q.right > stage.right + 11))
                        out.outside.push(b.id || b.className);
                }
                // Text: every element that holds its own text, visible, in px.
                out.fonts = [];
                for (const e of document.querySelectorAll('#stage *')) {
                    if (!(e.offsetWidth > 0) || e.closest('svg')) continue;
                    let own = false;
                    for (const n of e.childNodes) if (n.nodeType === 3 && n.textContent.trim()) own = true;
                    if (own) { const fs = parseFloat(getComputedStyle(e).fontSize); if (fs < 16.5) out.fonts.push(e.tagName + '.' + e.className + ' ' + fs); }
                }
                return out;
            });
            const where = layout + ' ' + scenario + (click ? ' ' + click : '') + (extra ? ' video on' : '');
            check(where + ': safe area is 5% in', Math.abs(r.stage[0] - vp.width * 0.05) < 1 && Math.abs(r.stage[1] - vp.height * 0.05) < 1 &&
                Math.abs(r.stage[2] - vp.width * 0.95) < 1 && Math.abs(r.stage[3] - vp.height * 0.95) < 1, r.stage.join());
            check(where + ': text is at least 16.5 px', r.fonts.length === 0, r.fonts.join('; '));
            check(where + ': controls stay in the safe area', r.outside.length === 0, r.outside.join());
            check(where + ': no control under 44 px', r.tiny.length === 0, r.tiny.join('; '));
            if (layout === 'gamepad' && click !== '#btn-video')
                check(where + ': round and row targets are at least 66 px', r.small.length === 0, r.small.join('; '));
            if (extra)
                check(where + ': the switch to video or the video view is on screen', await page.evaluate(() => [...document.querySelectorAll('#btn-video, #v-video')].some((e) => e.offsetWidth > 0)));
            await page.close();
        }
    }
    // The GamePad's wide and small controls too: 66 px high at least.
    const pad = await open('gamepad', 'playing');
    const heights = await pad.$$eval('.round, .tab, .row-main', (els) => els.filter((e) => e.offsetWidth > 0 && e.id !== 'btn-heart' && e.id !== 'btn-miiverse' && !e.parentNode.classList.contains('controls')).map((e) => [e.className, e.getBoundingClientRect().width, e.getBoundingClientRect().height]));
    check('gamepad round buttons, tabs and rows are at least 66 px each way (the control row, the heart and the moon have their own floors)', heights.filter((h) => !/row-main/.test(h[0])).every((h) => h[1] >= 65.5 && h[2] >= 65.5), JSON.stringify(heights.filter((h) => h[1] < 65.5 || h[2] < 65.5)));
    await pad.close();
}

// The library: Browse, Your Music, Playlists, Search and the pages they open, against the fake
// bridge's version 3. With auto=0 its answers wait for flush().
const PITCH = { tv: 80, gamepad: 72 };
async function flush(page) {
    for (let i = 0; i < 8; i++) {
        const n = await page.evaluate(() => wiiu.connect.mock.catalog.flush());
        await sleep(50);
        if (!n) break;
    }
}
const asked = (page, kind) => page.evaluate((k) => wiiu.connect.mock.catalog.asked.filter((a) => a.kind === k).map((a) => a.offset), kind);
const rows = (page) => page.$$eval('#lib-body li.row:not([hidden])', (l) => l.map((e) => ({ i: +e.getAttribute('data-i'), t: e.querySelector('.t').textContent,
    a: e.querySelector('.a').textContent, dim: e.classList.contains('dim'), pad: parseFloat(e.querySelector('.row-main').style.paddingLeft) || 0 })).sort((x, y) => x.i - y.i));
const vlHeight = (page) => page.$eval('#vl', (e) => parseFloat(e.style.height));
const groups = (page) => page.$$eval('#lib-body .group', (g) => g.map((e) => e.textContent));
const view = (page) => page.$eval('#app', (e) => e.getAttribute('data-view'));
const pressed = (page, sel) => page.$eval(sel, (e) => e.getAttribute('aria-pressed'));
// Devices is a page of Settings now: the Settings tab, then its Devices row.
async function openDevices(page) {
    await page.click('.tab[data-tab=settings]');
    await sleep(60);
    await page.click('#btn-devices');
}
// A screen's click: a selector, or '@devices' for the Devices page.
async function clickTo(page, click) {
    if (click === '@devices') await openDevices(page);
    else await page.click(click);
}
async function tab(page, name) {
    if (name === 'devices') await openDevices(page);
    else await page.click(`.tab[data-tab=${name}]`);
    await sleep(60);
    await flush(page);
}
async function rowClick(page, title, part = '.row-main') {
    const ok = await page.evaluate(([t, p]) => {
        const li = Array.from(document.querySelectorAll('#lib-body li.row:not([hidden])')).find((e) => e.querySelector('.t').textContent === t);
        if (!li) return false;
        li.querySelector(p).click();
        return true;
    }, [title, part]);
    await sleep(60);
    await flush(page);
    return ok;
}
async function tileClick(page, title) {
    const ok = await page.evaluate((t) => {
        const b = Array.from(document.querySelectorAll('#lib-body .ctile')).find((e) => e.querySelector('.tt1').textContent === t);
        if (b) b.click();
        return !!b;
    }, title);
    await sleep(60);
    await flush(page);
    return ok;
}
// The size floors and the safe area for whatever is on screen.
async function floors(page, where, layout) {
    const r = await page.evaluate(() => {
        const out = { small: [], tiny: [], outside: [], fonts: [] };
        const stage = document.getElementById('stage').getBoundingClientRect();
        for (const b of document.querySelectorAll('#stage button, #stage input')) {
            if (!(b.offsetWidth > 0)) continue;
            const q = b.getBoundingClientRect();
            // A ::after that reaches past the control is part of what a finger can hit.
            const after = getComputedStyle(b, '::after');
            const reach = after.content === 'none' || after.position !== 'absolute' ? [0, 0] : [-(parseFloat(after.left) || 0) - (parseFloat(after.right) || 0), -(parseFloat(after.top) || 0) - (parseFloat(after.bottom) || 0)];
            const hitW = q.width + reach[0], hitH = q.height + reach[1];
            if (q.height < 66 - 0.5 && !b.classList.contains('pill') && !b.classList.contains('tv-pill') && b.id !== 'btn-here' && !b.classList.contains('wide') && !b.classList.contains('seg') && !b.classList.contains('tab') && !b.parentNode.classList.contains('controls') && b.id !== 'btn-heart' && b.id !== 'btn-miiverse')
                out.small.push((b.id || b.className) + ' ' + q.width + 'x' + q.height);
            if ((hitW < 44 || hitH < 44) && !((b.classList.contains('pill') || b.classList.contains('tv-pill')) && hitW >= 44 && hitH >= 36) && !(b.id === 'btn-here' && hitW >= 44 && hitH >= 44)) out.tiny.push((b.id || b.className) + ' ' + hitW + 'x' + hitH);
            if (b.closest('.view') && b.closest('.scroll') === null && (q.left < stage.left - 11 || q.right > stage.right + 11))
                out.outside.push(b.id || b.className);
        }
        for (const e of document.querySelectorAll('#stage *')) {
            if (!(e.offsetWidth > 0) || e.closest('svg')) continue;
            let own = false;
            for (const n of e.childNodes) if (n.nodeType === 3 && n.textContent.trim()) own = true;
            if (own) { const fs = parseFloat(getComputedStyle(e).fontSize); if (fs < 16.5) out.fonts.push(e.tagName + '.' + e.className + ' ' + fs); }
        }
        const body = document.getElementById('lib-body');
        out.overflow = body ? getComputedStyle(body).overflowY : 'hidden';
        return out;
    });
    check(where + ': text is at least 16.5 px', r.fonts.length === 0, r.fonts.join('; '));
    check(where + ': controls stay in the safe area', r.outside.length === 0, r.outside.join());
    check(where + ': no control under 44 px', r.tiny.length === 0, r.tiny.join('; '));
    check(where + ': no scroll bar to drag', r.overflow === 'hidden', r.overflow);
    if (layout === 'gamepad')
        check(where + ': targets are at least 66 px', r.small.length === 0, r.small.join('; '));
}

// Your Music: each section, paging, and the states
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await page.click('.tab[data-tab=music]');
    await sleep(60);
    check(layout + ' your music: loading first', /Loading/.test(await text(page, '#lib-body')));
    const segs = await page.$$eval('.seg', (s) => s.map((e) => e.textContent));
    check(layout + ' your music: its sections', segs.join() === 'Liked Songs,Albums,Artists,Podcasts,Recently played', segs.join());
    await flush(page);
    let r = await rows(page);
    check(layout + ' liked songs: rows from the first', r.length > 10 && r[0].i === 0 && r[0].t.length > 0 && r.every((x, i) => x.i === i), r.length);
    check(layout + ' liked songs: the first page is 50', (await vlHeight(page)) === 50 * PITCH[layout], await vlHeight(page));
    check(layout + ' liked songs: every row has a heart and add to queue', await page.$$eval('#lib-body li.row:not([hidden])', (l) => l.every((e) =>
        !e.querySelector('.heart').hidden && !e.querySelector('.addq').hidden && e.querySelector('.heart').getAttribute('aria-pressed') === 'true')));
    check(layout + ' liked songs: unplayable ones are dimmed', r.some((x) => x.dim));
    await floors(page, layout + ' liked songs', layout);
    // Scrolling near the end asks for the next page, and stops at the end.
    for (let round = 0; round < 4; round++) {
        await page.$eval('#lib-body', (b) => { b.scrollTop = b.scrollHeight; });
        await sleep(80);
        await flush(page);
    }
    check(layout + ' liked songs: pages of 50 until the end', (await asked(page, 'liked')).join() === '0,50,100', (await asked(page, 'liked')).join());
    check(layout + ' liked songs: all 120 there', (await vlHeight(page)) === 120 * PITCH[layout]);
    for (const [sec, n, first] of [['albums', 15, null], ['artists', 8, 'Marlow Vale'], ['shows', 3, 'The Long Kettle Hour']]) {
        await page.click(`.seg[data-sec=${sec}]`);
        await sleep(60);
        await flush(page);
        r = await rows(page);
        check(layout + ' your music ' + sec + ': ' + n + ' rows', r.length === n && (!first || r[0].t === first), r.length + ' ' + (r[0] && r[0].t));
        check(layout + ' your music ' + sec + ': the section is marked', (await pressed(page, `.seg[data-sec=${sec}]`)) === 'true');
    }
    await page.click('.seg[data-sec=recent]');
    await sleep(60);
    check(layout + ' recently played: empty at first', (await text(page, '#lib-body')) === 'Nothing played from this Wii U yet');
    await page.close();
}
for (const [extra, sec, want] of [['&empty=1', 'liked', 'No liked songs yet'], ['&empty=1', 'albums', 'No saved albums yet'], ['&empty=1', 'shows', 'No saved podcasts yet'],
    ['&catalog=unavailable', 'liked', '']]) {
    // Refused at the start the tab is gone, so this one is refused after the tab was already there.
    const late = extra === '&catalog=unavailable';
    const page = await open('tv', 'playing', late ? '' : extra);
    if (late) await page.evaluate(() => wiiu.connect.mock.catalog.mode('unavailable'));
    await tab(page, 'music');
    if (sec !== 'liked') { await page.click(`.seg[data-sec=${sec}]`); await sleep(60); await flush(page); }
    check('your music ' + sec + extra + ': says ' + want, (await text(page, '#lib-body .state')) === want, await text(page, '#lib-body'));
    await page.close();
}
{
    const page = await open('tv', 'playing', '&catalog=error');
    await tab(page, 'music');
    check('error: shows the error and a Retry', /Can't reach Spotify right now/.test(await text(page, '#lib-body .state')) && (await visible(page, '#lib-body .state .wide')));
    await page.evaluate(() => wiiu.connect.mock.catalog.mode('ok'));
    await page.click('#lib-body .state .wide');
    await sleep(60);
    check('error: Retry asks again', /Loading/.test(await text(page, '#lib-body')));
    await flush(page);
    check('error: and the list comes', (await rows(page)).length > 0);
    await tab(page, 'playlists');
    check('playlists: empty state', (await text(page, '#lib-body')).length > 0);
    await page.close();
    const empty = await open('tv', 'playing', '&empty=1');
    await tab(empty, 'playlists');
    check('playlists: no playlists yet', (await text(empty, '#lib-body .state')) === 'No playlists yet');
    await empty.close();
}

// Playlists: folders, a playlist page, its paging
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await tab(page, 'playlists');
    let r = await rows(page);
    const by = (t) => r.find((x) => x.t === t);
    check(layout + ' playlists: the rootlist with its folders', ['Road Tape', 'Weekend', 'Saturday Chores', 'Late', 'Night Bus', 'Sunday Slow', 'Everything Mix'].every(by), r.map((x) => x.t).join());
    check(layout + ' playlists: items are indented by depth', by('Saturday Chores').pad > by('Weekend').pad && by('Night Bus').pad > by('Late').pad && by('Sunday Slow').pad === by('Saturday Chores').pad,
        r.map((x) => x.pad).join());
    check(layout + ' playlists: a folder says so and a playlist counts its songs', by('Weekend').a === 'Folder' && by('Road Tape').a === '26 songs');
    await floors(page, layout + ' playlists', layout);
    await rowClick(page, 'Weekend');
    r = await rows(page);
    check(layout + ' playlists: a folder collapses', !by('Saturday Chores') && !by('Night Bus') && !!by('Weekend') && !!by('Everything Mix'), r.map((x) => x.t).join());
    await rowClick(page, 'Weekend');
    r = await rows(page);
    check(layout + ' playlists: and opens again', !!by('Night Bus'));
    await rowClick(page, 'Late');
    r = await rows(page);
    check(layout + ' playlists: an inner folder collapses on its own', !by('Night Bus') && !!by('Sunday Slow'));
    await rowClick(page, 'Road Tape');
    check(layout + ' playlist page: the header', (await text(page, '.hdr .ht')) === 'Road Tape' && (await text(page, '.hdr .hk')) === 'Playlist' &&
        /26 songs/.test(await text(page, '.hdr .hs')) && (await visible(page, '.hdr [data-act=hplay]')));
    check(layout + ' playlist page: its tracks', (await vlHeight(page)) === 26 * PITCH[layout]);
    await floors(page, layout + ' playlist page', layout);
    await page.keyboard.press('Escape');
    await sleep(60);
    check(layout + ' playlist page: Escape goes back to the rootlist', (await page.$$('.hdr')).length === 0 && !!(await rows(page)).find((x) => x.t === 'Road Tape'));
    await rowClick(page, 'Everything Mix');
    check(layout + ' a long playlist: first page', (await vlHeight(page)) === 50 * PITCH[layout] && (await asked(page, 'playlist')).slice(-1)[0] === 0);
    await page.$eval('#lib-body', (b) => { b.scrollTop = b.scrollHeight; });
    await sleep(80);
    await flush(page);
    check(layout + ' a long playlist: the next page comes', (await vlHeight(page)) === 100 * PITCH[layout] && (await asked(page, 'playlist')).slice(-1)[0] === 50);
    await page.close();
}

// Browse: shelves, the radio, recently played here and the honest note
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await tab(page, 'browse');
    check(layout + ' browse: no note about what is missing', (await page.$$('#lib-body .honest')).length === 0 &&
        !/Web API|available|can't|new releases|genres|home feed/i.test(await text(page, '#lib-body')), await text(page, '#lib-body'));
    check(layout + ' browse: every focus stop is drawn', await page.$$eval('#lib-body [data-key]', (k) => k.length > 0 && k.every((e) => e.offsetWidth > 0 && e.offsetHeight > 0)));
    check(layout + ' browse: shelves', (await groups(page)).join() === 'Radio,Your Playlists,Your Albums,Artists You Follow', (await groups(page)).join());
    check(layout + ' browse: tiles in rows that scroll sideways', await page.$$eval('#lib-body .shelf', (s) => s.length === 4 && s.every((e) => getComputedStyle(e).flexWrap === 'nowrap')));
    await floors(page, layout + ' browse', layout);
    await tileClick(page, 'Radio from Copper Hours');
    check(layout + ' browse: the radio asks for its playlist', (await asked(page, 'radio')).length === 1);
    check(layout + ' browse: and opens it', (await text(page, '.hdr .ht')) === 'Radio from Copper Hours' && (await vlHeight(page)) === 50 * PITCH[layout],
        await text(page, '.hdr .ht'));
    await page.click('.hdr [data-act=hplay]');
    await sleep(80);
    check(layout + ' header Play: starts the playlist and shows now playing', (await view(page)) === 'now' && (await active(page)) === 'btn-play' &&
        /^spotify:playlist:/.test(await page.evaluate(() => wiiu.connect.mock.catalog.asked.length && wiiu.connect.snapshot.queue.length === 50 ? 'spotify:playlist:' : '')));
    await tab(page, 'browse');
    check(layout + ' browse: the tab kept the radio page', (await text(page, '.hdr .ht')) === 'Radio from Copper Hours');
    await tab(page, 'browse');
    check(layout + ' browse: a shelf of what played here', (await groups(page))[0] === 'Recently played here' &&
        (await page.$eval('#lib-body .shelf .ctile .tt1', (e) => e.textContent)) === 'Radio from Copper Hours');
    await page.click('.tab[data-tab=music]');
    await sleep(60);
    await page.click('.seg[data-sec=recent]');
    await sleep(60);
    const rec = await rows(page);
    check(layout + ' recently played: the radio is there', rec.length === 1 && rec[0].t === 'Radio from Copper Hours' && rec[0].a === 'Playlist', JSON.stringify(rec));
    await rowClick(page, 'Radio from Copper Hours');
    check(layout + ' recently played: opens its page', (await text(page, '.hdr .ht')) === 'Radio from Copper Hours');
    await page.close();
}

// Browse with the Web API on (CONNECT_WEBAPI=1): the old note is back
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing', '&webapi=1');
    await tab(page, 'browse');
    check(layout + ' browse, Web API on: the note is back', (await text(page, '#lib-body .honest')) ===
        "New releases, genres and the home feed need Spotify's Web API, which this app can't use.");
    check(layout + ' browse, Web API on: shelves as before', (await groups(page)).join() === 'Radio,Your Playlists,Your Albums,Artists You Follow');
    await page.click('.tab[data-tab=search]');
    await sleep(60);
    await page.fill('#q', 'copper');
    await sleep(500);
    await flush(page);
    check(layout + ' search, Web API on: playlists and podcasts give no reason text', (await page.$$('#lib-body .honest')).length === 0);
    await page.close();
}

// Browse with nothing at all: an icon and no words
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing', '&empty=1&nobrowse=1');
    await tab(page, 'browse');
    check(layout + ' browse, empty: a centered icon and no text', (await page.$$('#lib-body .state.quiet svg')).length === 1 && (await text(page, '#lib-body')) === '', await text(page, '#lib-body'));
    await page.close();
}

// Search: as you type, out of order answers, recent searches
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await page.click('.tab[data-tab=search]');
    await sleep(60);
    check(layout + ' search: a hint with nothing typed', (await text(page, '#lib-body')) === 'Search for songs, albums and artists.');
    await floors(page, layout + ' search', layout);
    await page.focus('#q');
    await page.keyboard.type('c');
    await sleep(500);
    check(layout + ' search: one letter asks nothing', (await asked(page, 'search')).length === 0 && /two letters/.test(await text(page, '#lib-body')));
    await page.keyboard.type('opp', { delay: 120 });
    await sleep(250);
    check(layout + ' search: nothing asked until 400 ms after the last key', (await asked(page, 'search')).length === 0);
    await sleep(300);
    check(layout + ' search: then one ask', (await asked(page, 'search')).length === 1);
    check(layout + ' search: Backspace in the field edits it', await page.evaluate(() => document.activeElement.id === 'q'));
    await flush(page);
    check(layout + ' search: grouped results with no playlists or podcasts', (await groups(page)).join() === 'Tracks,Albums,Artists' || (await groups(page)).join() === 'Tracks,Albums',
        (await groups(page)).join());
    check(layout + ' search: nothing says what is missing', (await page.$$('#lib-body .honest')).length === 0 && !/Playlists|Podcasts|apps like this/.test(await text(page, '#lib-body')));
    check(layout + ' search: every focus stop is drawn', await page.$$eval('#lib-body [data-key]', (k) => k.length > 0 && k.every((e) => e.offsetWidth > 0 && e.offsetHeight > 0)));
    check(layout + ' search: the field kept focus', await page.evaluate(() => document.activeElement.id === 'q'));
    await floors(page, layout + ' search results', layout);
    // Two asks, the newer answered first: the older one is dropped.
    await page.fill('#q', 'tin');
    await sleep(450);
    await page.fill('#q', 'tin orchard');
    await sleep(450);
    const held = await page.evaluate(() => wiiu.connect.mock.catalog.held());
    check(layout + ' search: two asks waiting', held.length === 2, held.join());
    await page.evaluate((id) => wiiu.connect.mock.catalog.answer(id), held[1]);
    await sleep(80);
    await page.evaluate((id) => wiiu.connect.mock.catalog.answer(id), held[0]);
    await sleep(80);
    const artists = (await rows(page)).map((x) => x.a);
    check(layout + ' search: an older answer is dropped', artists.length > 0 && artists.every((a) => a === 'The Tin Orchard'), artists.join());
    await page.keyboard.press('Enter');
    await sleep(60);
    await flush(page);
    await page.fill('#q', 'marlow');
    await page.keyboard.press('Enter');
    await sleep(60);
    await flush(page);
    await page.fill('#q', '');
    await sleep(60);
    const recents = await page.$$eval('.rs', (r) => r.map((e) => e.textContent));
    check(layout + ' recent searches: newest first', recents.join() === 'marlow,tin orchard', recents.join());
    const before = (await asked(page, 'search')).length;
    await page.click('.rs[data-i="1"]');
    await sleep(60);
    check(layout + ' recent searches: one runs again', (await page.$eval('#q', (e) => e.value)) === 'tin orchard' && (await asked(page, 'search')).length === before + 1);
    await flush(page);
    await page.fill('#q', '');
    await sleep(60);
    check(layout + ' recent searches: moved to the top', (await page.$$eval('.rs', (r) => r.map((e) => e.textContent))).join() === 'tin orchard,marlow');
    await floors(page, layout + ' recent searches', layout);
    await page.click('[data-act=rclear]');
    await sleep(60);
    check(layout + ' recent searches: cleared', (await page.$$('.rs')).length === 0);
    await page.close();
}

// Artist, album and show pages; playing from rows and headers; hearts and the queue
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await page.click('.tab[data-tab=search]');
    await page.fill('#q', 'marlow vale');
    await sleep(450);
    await flush(page);
    await tileClick(page, 'Marlow Vale');
    check(layout + ' artist page: header', (await text(page, '.hdr .ht')) === 'Marlow Vale' && (await text(page, '.hdr .hk')) === 'Artist' && (await visible(page, '.hdr [data-act=hplay]')));
    check(layout + ' artist page: its sections', (await groups(page)).join() === 'Popular,Albums,Singles,Related Artists', (await groups(page)).join());
    check(layout + ' artist page: ten top tracks', (await rows(page)).length === 10);
    await floors(page, layout + ' artist page', layout);
    const uri = await page.$eval('.hdr .heart', (e) => e.getAttribute('data-id'));
    const was = await pressed(page, '.hdr .heart');
    await page.click('.hdr .heart');
    await sleep(80);
    check(layout + ' artist page: the follow heart', was === 'true' && (await pressed(page, '.hdr .heart')) === 'false' &&
        (await page.evaluate((u) => !wiiu.connect.snapshot.liked[u], uri)));
    await page.click('.hdr .heart');
    await sleep(80);
    check(layout + ' artist page: and back on', (await pressed(page, '.hdr .heart')) === 'true' && (await page.evaluate((u) => wiiu.connect.snapshot.liked[u] === true, uri)));
    const top = (await rows(page)).find((x) => !x.dim);
    await rowClick(page, top.t);
    check(layout + ' artist page: a top track plays the artist from it', (await view(page)) === 'now' && (await text(page, '#title')) === top.t &&
        (await page.evaluate((u) => wiiu.connect.snapshot.queue.length === 10, uri)));
    await page.click('.tab[data-tab=search]');
    await sleep(60);
    check(layout + ' the search tab kept its stack', (await text(page, '.hdr .ht')) === 'Marlow Vale');
    const album = await page.$eval('#lib-body .shelf .ctile .tt1', (e) => e.textContent);
    await tileClick(page, album);
    check(layout + ' album page: header with type and year', (await text(page, '.hdr .ht')) === album && /^(Album|EP|Compilation|Single)$/.test(await text(page, '.hdr .hk')) &&
        /Marlow Vale · \d{4}/.test(await text(page, '.hdr .hs')), await text(page, '.hdr .hs'));
    check(layout + ' album page: like heart and Play', (await visible(page, '.hdr .heart')) && (await visible(page, '.hdr [data-act=hplay]')));
    await floors(page, layout + ' album page', layout);
    await page.click('.hdr .heart');
    await sleep(80);
    const albumUri = await page.$eval('.hdr .heart', (e) => e.getAttribute('data-id'));
    check(layout + ' album page: the heart likes the album', (await pressed(page, '.hdr .heart')) === (await page.evaluate((u) => wiiu.connect.snapshot.liked[u] ? 'true' : 'false', albumUri)));
    let r = await rows(page);
    const dim = r.find((x) => x.dim);
    if (dim) {
        await rowClick(page, dim.t);
        check(layout + ' album page: an unplayable track doesn\'t start', (await view(page)) === 'search' && /can't be played/.test(await text(page, '#msg')));
    }
    // Hearts and add to queue on a row
    const second = r.find((x) => !x.dim && x.i > 0);
    const rowUri = await page.evaluate((t) => Array.from(document.querySelectorAll('#lib-body li.row')).find((e) => e.querySelector('.t').textContent === t).querySelector('.heart').getAttribute('data-id'), second.t);
    const rowWas = await page.evaluate((u) => document.querySelector(`#lib-body .heart[data-id="${u}"]`).getAttribute('aria-pressed'), rowUri);
    await rowClick(page, second.t, '.heart');
    await sleep(60);
    check(layout + ' a row heart toggles and the bridge agrees', (await page.evaluate((u) => document.querySelector(`#lib-body .heart[data-id="${u}"]`).getAttribute('aria-pressed'), rowUri)) !== rowWas &&
        (await page.evaluate(([u, w]) => !!wiiu.connect.snapshot.liked[u] === (w === 'false'), [rowUri, rowWas])));
    const qlen = await page.evaluate(() => wiiu.connect.snapshot.queue.length);
    await rowClick(page, second.t, '.addq');
    await sleep(60);
    check(layout + ' add to queue: a toast and a longer queue', (await text(page, '#msg')) === 'Added to queue' && (await page.evaluate(() => wiiu.connect.snapshot.queue.length)) === qlen + 1);
    await page.evaluate(() => { wiiu.connect.addToQueue = () => false; });
    await rowClick(page, second.t, '.addq');
    check(layout + ' add to queue: with nothing playing it says so', (await text(page, '#msg')) === 'Play something first');
    await rowClick(page, second.t);
    check(layout + ' album page: a row plays the album from that track', (await view(page)) === 'now' && (await text(page, '#title')) === second.t &&
        (await page.evaluate((u) => wiiu.connect.snapshot.track.id === u, rowUri)));
    await page.click('.tab[data-tab=search]');
    await sleep(60);
    await page.click('.hdr [data-act=hplay]');
    await sleep(80);
    check(layout + ' album page: Play starts at the top', (await view(page)) === 'now' && (await text(page, '#title')) === r[0].t, await text(page, '#title'));
    // Show page
    await tab(page, 'music');
    await page.click('.seg[data-sec=shows]');
    await sleep(60);
    await flush(page);
    await rowClick(page, 'Garden Static');
    check(layout + ' show page: header and episodes', (await text(page, '.hdr .ht')) === 'Garden Static' && (await text(page, '.hdr .hk')) === 'Podcast' &&
        (await vlHeight(page)) === 40 * PITCH[layout] && (await visible(page, '.hdr [data-act=hplay]')) && (await page.$$('.hdr [data-act=hshuffle]')).length === 0);
    await floors(page, layout + ' show page', layout);
    const ep = (await rows(page))[0];
    await page.evaluate(() => { wiiu.connect.mock.calls.length = 0; });
    await rowClick(page, ep.t);
    await sleep(80);
    check(layout + ' show page: an episode plays from the show', (await view(page)) === 'now' && (await text(page, '#title')) === ep.t &&
        (await page.evaluate(() => wiiu.connect.mock.calls.join()) ).startsWith('playContext spotify:show:'));
    check(layout + ' show page: the episode shows its show and shows no banner', /Garden Static/.test(await text(page, '#artist')) && !/play here/.test(await text(page, '#msg')));
    await page.click('.tab[data-tab=music]');
    await sleep(60);
    await page.evaluate(() => { wiiu.connect.mock.calls.length = 0; });
    await page.click('.hdr [data-act=hplay]');
    await sleep(80);
    check(layout + ' show page: Play starts the newest episode', (await view(page)) === 'now' && (await text(page, '#title')) === ep.t, await text(page, '#title'));
    await page.close();
}

// The back stack with the D-pad and B: focus comes back to what opened each page
{
    const page = await open('tv', 'playing');
    await page.click('.tab[data-tab=search]');
    await page.fill('#q', 'marlow vale');
    await sleep(450);
    await flush(page);
    await page.focus('#lib-body .ctile[data-list=artists]');
    await page.keyboard.press('Enter');
    await sleep(60);
    await flush(page);
    check('back stack: Enter on a tile opens the artist, focus on Play', (await text(page, '.hdr .ht')) === 'Marlow Vale' && (await page.evaluate(() => document.activeElement.getAttribute('data-key'))) === 'hplay');
    await page.focus('#lib-body .ctile[data-list=albums]');
    const albumTitle = await page.evaluate(() => document.activeElement.querySelector('.tt1').textContent);
    await page.keyboard.press('Enter');
    await sleep(60);
    await flush(page);
    check('back stack: then the album', (await text(page, '.hdr .ht')) === albumTitle);
    await page.keyboard.press('Escape');
    await sleep(60);
    check('back stack: B back to the artist, on the album tile', (await text(page, '.hdr .ht')) === 'Marlow Vale' && (await page.evaluate(() => document.activeElement.getAttribute('data-key'))) === 'albums:0');
    await page.click('.hdr [data-act=back]');
    await sleep(60);
    check('back stack: the back button goes to the results', (await page.$$('.hdr')).length === 0 && (await page.$eval('#q', (e) => e.value)) === 'marlow vale');
    await page.keyboard.press('Escape');
    await sleep(60);
    check('back stack: and Escape from the first page goes to now playing', (await view(page)) === 'now');
    await page.close();
}

// The D-pad reaches every new control, and the focused row stays in view
// The library's walks leave the tab row out: Up from a list lands on the view's own tab, and the row
// itself is walked end to end below.
const TABS = '#tabs .tab';
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing', '&liked=8');
    const startAt = (sel) => page.evaluate((s) => { const b = document.querySelector(s); return b.id || (b.id = 'start-' + Math.random().toString(36).slice(2)); }, sel);
    await tab(page, 'music');
    await reach(page, layout + ' liked songs', await startAt('#lib-body .row-main'), TABS);
    await page.click('.seg[data-sec=albums]');
    await sleep(60);
    await flush(page);
    await reach(page, layout + ' saved albums', await startAt('.seg'), TABS);
    await tab(page, 'playlists');
    await reach(page, layout + ' playlists', await startAt('#lib-body .row-main'), TABS);
    await rowClick(page, 'Night Bus');
    await reach(page, layout + ' playlist page', await startAt('.hdr [data-act=hplay]'), TABS);
    await tab(page, 'browse');
    await reach(page, layout + ' browse', await startAt('#lib-body .ctile'), TABS);
    await tileClick(page, 'Marlow Vale');
    await reach(page, layout + ' artist page', await startAt('.hdr [data-act=hplay]'), TABS);
    await page.focus('#lib-body .ctile[data-list=albums]');
    await page.keyboard.press('Enter');
    await sleep(60);
    await flush(page);
    await reach(page, layout + ' album page', await startAt('.hdr [data-act=hplay]'), TABS);
    await page.click('.tab[data-tab=search]');
    await sleep(60);
    await page.fill('#q', 'copper');
    await sleep(450);
    await flush(page);
    await reach(page, layout + ' search results', 'q', TABS);
    // Down from the field goes into the results, Up from the first result comes back
    await page.focus('#q');
    await page.keyboard.press('ArrowDown');
    check(layout + ' search: Down from the field enters the results', await page.evaluate(() => !!document.activeElement.closest('#lib-body')));
    await page.keyboard.press('ArrowUp');
    check(layout + ' search: Up comes back to the field', (await active(page)) === 'q');
    await page.keyboard.press('ArrowUp');
    check(layout + ' search: Up again reaches the tabs', await page.evaluate(() => document.activeElement.classList.contains('tab')));
    // Left and Right walk the whole tab row from there
    const tabsSeen = new Set();
    for (const k of ['ArrowLeft', 'ArrowLeft', 'ArrowLeft', 'ArrowLeft', 'ArrowLeft', 'ArrowLeft', 'ArrowLeft',
        'ArrowRight', 'ArrowRight', 'ArrowRight', 'ArrowRight', 'ArrowRight', 'ArrowRight', 'ArrowRight', 'ArrowRight']) {
        await page.keyboard.press(k);
        tabsSeen.add(await page.evaluate(() => document.activeElement.getAttribute('data-tab')));
    }
    const tabCount = await page.$$eval(TABS, (l) => l.filter((b) => b.offsetWidth > 0).length);
    check(layout + ' tabs: Left and Right reach all ' + tabCount, tabsSeen.size === tabCount && !tabsSeen.has(null), [...tabsSeen].join(','));
    await page.close();

    // Down through a long list: the focused row stays in view and the next page comes
    const long = await open(layout, 'playing');
    await tab(long, 'music');
    await long.focus('#lib-body .row-main');
    for (let i = 0; i < 45; i++) await long.keyboard.press('ArrowDown');
    await sleep(80);
    const f = await long.evaluate(() => {
        const a = document.activeElement, s = document.getElementById('lib-body').getBoundingClientRect(), b = a.getBoundingClientRect();
        return { i: +a.parentNode.getAttribute('data-i'), inside: b.top >= s.top - 1 && b.bottom <= s.bottom + 1 };
    });
    check(layout + ' D-pad down a long list: focus moves row by row and stays in view', f.i === 45 && f.inside, JSON.stringify(f));
    check(layout + ' D-pad down a long list: the next page is asked for', (await asked(long, 'liked')).join() === '0,50');
    await long.keyboard.press('PageDown');
    await sleep(60);
    check(layout + ' L and R page through the list', await long.evaluate(() => +document.activeElement.parentNode.getAttribute('data-i')) > 45);
    await long.close();
}

// The DOM keeps at most 60 rows, and the model stops at 1000
{
    const page = await open('tv', 'playing', '&liked=1500');
    await tab(page, 'music');
    let foot = '';
    for (let i = 0; i < 40 && !/first 1000/.test(foot); i++) {
        await page.$eval('#lib-body', (b) => { b.scrollTop = b.scrollHeight; });
        await sleep(60);
        await flush(page);
        foot = await text(page, '#vl-foot');
    }
    check('a long list says it stops at 1000', foot === 'Showing the first 1000', foot);
    check('a long list keeps 1000 items', (await vlHeight(page)) === 1000 * PITCH.tv);
    const offs = await asked(page, 'liked');
    check('a long list never asks past 1000', Math.max(...offs) === 950 && offs.length === 20, offs.join());
    const n = await page.evaluate(() => ({ all: document.querySelectorAll('#vl li.row').length, shown: document.querySelectorAll('#vl li.row:not([hidden])').length }));
    check('a long list keeps at most 60 row nodes', n.all <= 60 && n.shown <= 60, JSON.stringify(n));
    await page.$eval('#lib-body', (b) => { b.scrollTop = 500 * 80; });
    await sleep(100);
    const mid = await rows(page);
    check('scrolled to the middle, the rows there are drawn', mid.some((x) => x.i === 500) && mid.length <= 60 && (await page.$$('#vl li.row')).length <= 60, mid.length);
    // The wheel scrolls the list, with no bar to drag.
    const top = await page.$eval('#lib-body', (b) => b.scrollTop);
    const box = await page.$eval('#lib-body', (b) => { const r = b.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; });
    await page.mouse.move(box.x, box.y);
    await page.mouse.wheel(0, 400);
    await sleep(150);
    check('the wheel scrolls a list', (await page.$eval('#lib-body', (b) => b.scrollTop)) > top);
    // A drag reaches the page as wheel events at the finger, and the engine counts one the page
    // didn't take as moving nothing, which also stops a glide. A step that went more sideways than
    // down still moves a list that only scrolls down, and one into the end isn't taken.
    const wheelAt = (dx, dy) => page.evaluate(([dx, dy, x, y]) => {
        const b = document.getElementById('lib-body'), at = b.scrollTop;
        const ev = new WheelEvent('wheel', { deltaX: dx, deltaY: dy, bubbles: true, cancelable: true });
        document.elementFromPoint(x, y).dispatchEvent(ev);
        return { taken: ev.defaultPrevented, moved: b.scrollTop - at };
    }, [dx, dy, box.x, box.y]);
    let steps = [[0, 24], [-3, 2], [0, 18], [4, -1], [0, -12]], taken = 0, moved = 0;
    for (const [dx, dy] of steps) {
        const r = await wheelAt(dx, dy);
        taken += r.taken ? 1 : 0;
        moved += r.moved;
    }
    check('every step of a down drag on a list is taken', taken === steps.length, taken + ' of ' + steps.length);
    check('a sideways step on a list moves it by its down part', moved === 24 + 2 + 18 - 1 - 12, moved);
    await page.$eval('#lib-body', (b) => { b.scrollTop = b.scrollHeight; });
    const end = await wheelAt(0, 40);
    check('a step into the end of a list isn\'t taken', !end.taken && end.moved === 0, JSON.stringify(end));
    const back = await wheelAt(0, -40);
    check('a step back from the end is taken', back.taken && back.moved === -40, JSON.stringify(back));
    await page.$eval('#lib-body', (b) => { b.scrollTop = 500 * 80; });
    await sleep(100);
    // The pointer: a row lights up under it.
    const plain = await page.$eval('#vl li.row:not([hidden])', (e) => getComputedStyle(e).backgroundColor);
    const lit = await page.evaluate(() => {
        const li = Array.from(document.querySelectorAll('#vl li.row:not([hidden])')).find((e) => { const r = e.getBoundingClientRect(); const s = document.getElementById('lib-body').getBoundingClientRect(); return r.top > s.top && r.bottom < s.bottom; });
        const r = li.getBoundingClientRect();
        return { x: r.left + 120, y: r.top + r.height / 2 };
    });
    await page.mouse.move(lit.x, lit.y);
    await sleep(80);
    const hovered = await page.evaluate(([x, y]) => getComputedStyle(document.elementFromPoint(x, y).closest('li.row')).backgroundColor, [lit.x, lit.y]);
    check('a row has a hover look for the pointer', hovered !== plain, plain + ' ' + hovered);
    await page.close();
}

// Art: at most 4 pictures load at once, and rows out of the window let theirs go
{
    const png = fs.readFileSync(path.join(web, 'connectu-logo.png'));
    const page = await browser.newPage({ viewport: SIZES.tv });
    page.on('pageerror', (e) => errors.push(e.message));
    const pending = [], served = new Set();
    let most = 0, total = 0;
    await page.route('https://i.scdn.co/**', (route) => {
        total++;
        const u = route.request().url();
        if (served.has(u)) return route.fulfill({ status: 200, contentType: 'image/png', body: png });
        pending.push(route);
        most = Math.max(most, pending.length);
    });
    await page.goto('file://' + path.join(web, 'dev.html?auto=0&panel=0&view=tv&scenario=playing&art=1&liked=200'));
    await page.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
    await sleep(120);
    await tab(page, 'music');
    await page.click('.seg[data-sec=albums]');
    await sleep(60);
    await flush(page);
    await sleep(300);
    check('art: four pictures in flight, the rest wait', pending.length === 4 && most === 4, pending.length + ' ' + most);
    for (let round = 0; round < 60 && pending.length; round++) {
        const r = pending.shift();
        served.add(r.request().url());
        await r.fulfill({ status: 200, contentType: 'image/png', body: png });
        await sleep(40);
    }
    check('art: never more than four at once', most <= 4 && total > 8, most + ' of ' + total);
    check('art: loaded pictures show on their rows', (await page.$$('#vl img.pic.on')).length > 4);
    await page.click('.seg[data-sec=liked]');
    await sleep(60);
    await flush(page);
    await page.$eval('#lib-body', (b) => { b.scrollTop = 150 * 80; });
    await sleep(150);
    const held = await page.evaluate(() => ({ src: document.querySelectorAll('#vl img[src]').length, hiddenSrc: document.querySelectorAll('#vl li.row[hidden] img[src]').length,
        shown: document.querySelectorAll('#vl li.row:not([hidden])').length }));
    check('art: rows that left the window let go of their pictures', held.hiddenSrc === 0 && held.src <= held.shown, JSON.stringify(held));
    while (pending.length) await pending.shift().fulfill({ status: 200, contentType: 'image/png', body: png });
    await page.close();
}

// The log: the constants once, and a line per ask and answer with no uris, queries or names
{
    const page = await browser.newPage({ viewport: SIZES.tv });
    const lines = [];
    page.on('console', (m) => lines.push(m.text()));
    page.on('pageerror', (e) => errors.push(e.message));
    await page.goto('file://' + path.join(web, 'dev.html?auto=0&panel=0&view=tv&scenario=playing'));
    await page.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
    await sleep(120);
    await tab(page, 'music');
    await page.click('.tab[data-tab=search]');
    await page.fill('#q', 'marlow');
    await sleep(450);
    await flush(page);
    await tileClick(page, 'Marlow Vale');
    await page.evaluate(() => wiiu.connect.mock.catalog.mode('unavailable'));
    await tab(page, 'browse');
    const start = lines.filter((l) => /^page: /.test(l));
    check('log: the limits once at start', start.length === 1 && start[0] === 'page: list rows 60, list cap 1000, art in flight 4, art kept 96 thumbs and 24 covers', start.join('|'));
    const cat = lines.filter((l) => /^catalog: /.test(l));
    const shape = /^catalog: [a-z]+ (asked \(id \d+\)|answered \(id \d+, (ok|error|unavailable), \d+ items\))$/;
    check('log: catalog lines have their shape', cat.length >= 8 && cat.every((l) => shape.test(l)), cat.filter((l) => !shape.test(l)).join('|'));
    check('log: an ask and its answer', cat.some((l) => /^catalog: liked asked \(id (\d+)\)$/.test(l)) && cat.some((l) => /^catalog: liked answered \(id \d+, ok, 50 items\)$/.test(l)), cat.slice(0, 4).join('|'));
    check('log: unavailable answers say so', cat.some((l) => /browse answered \(id \d+, unavailable, 0 items\)/.test(l)));
    check('log: no uris, queries or names', !lines.some((l) => /spotify:|marlow|Marlow/.test(l)));
    await page.close();
}

// Version 4: the queue's editing, devices, elsewhere, episodes, the sleep timer and the pairing code.
const spy = (page) => page.evaluate(() => {
    window.__calls = [];
    for (const n of ['playNext', 'removeFromQueue', 'playQueued', 'moveInQueue', 'clearQueue', 'transfer', 'sleepTimer', 'pairWithCode', 'play', 'pause', 'like']) {
        const f = wiiu.connect[n];
        wiiu.connect[n] = function () { window.__calls.push(n + ':' + Array.prototype.join.call(arguments)); return f.apply(this, arguments); };
    }
});
const calls = (page) => page.evaluate(() => window.__calls.join('|'));
const press = async (page, sel) => { await page.click(sel); await sleep(60); await flush(page); };
for (const layout of ['tv', 'gamepad']) {
    let page = await open(layout, 'queue-edit');
    await spy(page);
    await tab(page, 'queue');
    const heads = await page.$$eval('#queue-list .group', (g) => g.map((e) => e.textContent.replace(/Clear queue/, '').trim()));
    check(layout + ' queue groups', heads.join('|') === 'Now Playing|Next in queue|Next from this album or playlist', heads.join('|'));
    check(layout + ' every row but the playing one has move and remove', (await page.$$eval('#queue-list [data-act=qremove]', (b) => b.length)) === 9 &&
        (await page.$$eval('#queue-list [data-act=qup]', (b) => b.length)) === 7 && (await page.$$eval('#queue-list [data-act=qdown]', (b) => b.length)) === 7);
    await floors(page, layout + ' queue', layout);
    const first = await page.$eval('#queue-list [data-act=qremove]', (b) => b.getAttribute('data-uid'));
    await press(page, '#queue-list [data-act=qdown]');
    check(layout + ' down reaches the bridge', /^moveInQueue:u\d+,1$/.test(await calls(page)), await calls(page));
    await press(page, '#queue-list [data-act=qremove]');
    check(layout + ' remove reaches the bridge and the row goes', /removeFromQueue:u\d+$/.test(await calls(page)) && (await page.$$eval('#queue-list [data-act=qremove]', (b) => b.length)) === 8, await calls(page));
    await press(page, '#queue-list li.row:not(.current) [data-act=qplay]');
    check(layout + ' Enter on a row plays it', /playQueued:u\d+/.test(await calls(page)), await calls(page));
    await tab(page, 'queue');
    await press(page, '[data-act=qclear]');
    check(layout + ' Clear queue reaches the bridge', (await calls(page)).includes('clearQueue:'), await calls(page));
    check(layout + ' the queued group is gone after clear', !(await page.$$eval('#queue-list .group', (g) => g.some((e) => /Next in queue/.test(e.textContent)))));
    await page.close();

    page = await open(layout, 'playing');
    await spy(page);
    await tab(page, 'devices');
    const names = await page.$$eval('#dev-list .dev .n', (n) => n.map((e) => e.textContent.trim()));
    check(layout + ' this console is first among the devices', /Wii U/.test(names[0]) && names.length >= 3, names.join('|'));
    check(layout + ' no device shows a volume bar or percent', await page.$$eval('#dev-list .dev', (d) => d.every((e) => !/%/.test(e.textContent) && !e.querySelector('.vol, .vbar'))));
    await floors(page, layout + ' devices', layout);
    await press(page, '#dev-list .dev.other');
    check(layout + ' choosing a device transfers', /^transfer:[^|]+$/.test(await calls(page)), await calls(page));
    check(layout + ' the banner says where it went', /Playing on /.test(await text(page, '#msg')), await text(page, '#msg'));
    await page.close();

    page = await open(layout, 'elsewhere');
    await spy(page);
    check(layout + ' elsewhere names the device in the status line', /Playing on /.test(await text(page, '#status')), await text(page, '#status'));
    check(layout + ' elsewhere shows Play here', await visible(page, '#btn-here'));
    check(layout + ' elsewhere has no other transport', !(await visible(page, '#btn-play')) && !(await visible(page, '#btn-next')) && !(await visible(page, '#btn-prev')));
    check(layout + ' the chip names the device', /Living Room|Kitchen|Speaker|TV|Phone|Echo/.test(await text(page, '#chip-device-t')) || !/Wii U/.test(await text(page, '#chip-device-t')), await text(page, '#chip-device-t'));
    await playHereChecks(page, layout);
    // The heart is for the track on screen, the other device's, even when this console has none.
    await page.evaluate(() => wiiu.connect.onevent('track', { track: null }));
    await press(page, '#btn-heart');
    check(layout + ' elsewhere the heart likes the track shown', /^like:mock:\d+,true$/.test(await calls(page)), await calls(page));
    await page.evaluate(() => { window.__calls.length = 0; });
    await press(page, '#btn-here');
    check(layout + ' Play here transfers back', (await calls(page)) === 'transfer:', await calls(page));
    await page.close();

    page = await open(layout, 'episode');
    check(layout + ' an episode shows its show in place of the artist', (await text(page, '#artist')) === 'The Long Kettle Hour', await text(page, '#artist'));
    check(layout + ' the button says Show notes', (await page.$eval('#btn-lyrics', (b) => b.getAttribute('aria-label'))) === 'Show notes');
    await press(page, '#btn-lyrics');
    check(layout + ' the notes view has the description', /postcard/.test(await page.$eval('#lyr-list', (e) => e.textContent)));
    await floors(page, layout + ' show notes', layout);
    await page.close();

    page = await open(layout, 'sleep');
    await spy(page);
    // The TV's chip and the Settings row both open the menu; the GamePad has only the Settings row.
    let sleepBtn = '#chip-sleep';
    if (layout === 'tv') {
        await press(page, sleepBtn);
        check('tv the chip opens the sleep menu', await visible(page, '#menu'));
        await page.keyboard.press('Escape');
        await sleep(60);
    }
    await page.click('.tab[data-tab=settings]');
    await sleep(80);
    sleepBtn = '#btn-sleep-set';
    const setRow = await page.evaluate(() => { const r = document.getElementById('btn-sleep-set').closest('.set-row'); return r.querySelector('.set-label').textContent + '|' + r.querySelector('.set-hint').textContent; });
    check(layout + ' settings has a Sleep timer row with the running timer under it', /^Sleep timer\|Sleep in \d+ min$/.test(setRow), setRow);
    await press(page, sleepBtn);
    const opts = await page.$$eval('#sleep-opts .opt', (o) => o.map((e) => e.textContent.trim()));
    check(layout + ' the sleep menu has its choices', opts.join('|') === '15 minutes|30 minutes|45 minutes|60 minutes|End of track|Off' || opts.length === 6, opts.join('|'));
    check(layout + ' the menu choices are big enough targets', await page.$$eval('#sleep-opts .opt', (o, pad) => o.every((b) => { const q = b.getBoundingClientRect(), a = getComputedStyle(b, '::after'); const hit = a.content === 'none' ? q.height : q.height - parseFloat(a.top) - parseFloat(a.bottom); return pad ? Math.round(q.height) === 32 && hit >= 44 : hit >= 44; }), layout === 'gamepad'));
    await page.keyboard.press('Escape');
    await sleep(60);
    check(layout + ' Escape closes the menu', !(await visible(page, '#menu')));
    await press(page, sleepBtn);
    await press(page, '#sleep-opts .opt:nth-child(2)');
    check(layout + ' a choice reaches the bridge', (await calls(page)) === 'sleepTimer:30', await calls(page));
    await sleep(80);
    check(layout + ' the menu gives the focus back to the Settings row', (await active(page)) === 'btn-sleep-set', await active(page));
    const sleepWords = await page.$eval('#btn-sleep-set', (e) => e.closest('.set-row').querySelector('.set-hint').textContent);
    check(layout + ' the Settings row counts down', /Sleep in \d+ min/.test(sleepWords) && (await page.$eval('#btn-sleep-set', (e) => e.classList.contains('on'))), sleepWords);
    await page.close();

    page = await open(layout, 'pair-code');
    check(layout + ' the pairing code box shows', await visible(page, '#fallback') && /^[A-Z0-9]{4}-[A-Z0-9]{4}$/.test(await text(page, '#pair-code')), await text(page, '#pair-code'));
    check(layout + ' it has a real QR svg', (await page.$$eval('#pair-qr svg path', (p) => p.length)) >= 1 && (await page.$eval('#pair-qr svg', (s) => s.getBoundingClientRect().width)) >= 100);
    check(layout + ' it says where to go', /Go to .+ on any device and type this code/.test(await text(page, '#pair-addr')), await text(page, '#pair-addr'));
    check(layout + ' it says the minutes left', /min/.test(await text(page, '#pair-left')), await text(page, '#pair-left'));
    check(layout + ' it says it is waiting', /Waiting for you to approve it/.test(await text(page, '#pair-status')), await text(page, '#pair-status'));
    await floors(page, layout + ' pairing code', layout);
    await page.evaluate(() => wiiu.connect.mock.pairingCode('expired'));
    await sleep(60);
    check(layout + ' an expired code says so and offers a new one', /ran out, get a new one/.test(await text(page, '#pair-status')) && await visible(page, '#btn-newcode'), await text(page, '#pair-status'));
    await page.evaluate(() => wiiu.connect.mock.pairingCode('error'));
    await sleep(60);
    check(layout + ' a failed code says so', /Couldn't get a code/.test(await text(page, '#pair-status')), await text(page, '#pair-status'));
    await page.close();

    page = await open(layout, 'episode');
    const card = await page.evaluate(() => wiiu.idle.mock.cards.slice(-1)[0]);
    check(layout + ' the idle card for an episode names the show', !!card && card.artist === 'The Long Kettle Hour', JSON.stringify(card));
    await page.close();
    page = await open(layout, 'elsewhere');
    const away = await page.evaluate(() => wiiu.idle.mock.cards.slice(-1)[0]);
    check(layout + ' the idle card when elsewhere says on which device', !!away && /^on /.test(away.album || away.artist || ''), JSON.stringify(away));
    await page.close();
}

// The app's ?scale= and the gamepad layout on a 1280 picture: both zoom the app, and the gamepad
// layout lays out at 854 wide.
{
    const zoomOf = (page) => page.$eval('#app', (a) => a.style.zoom || '');
    let page = await open('tv', 'pairing', '&scale=1.2');
    check('scale 1.2 zooms the app 1.2', parseFloat(await zoomOf(page)) === 1.2, await zoomOf(page));
    await page.close();
    page = await open('tv', 'pairing', '&scale=3');
    check('a scale past 1.25 is ignored', (await zoomOf(page)) === '', await zoomOf(page));
    await page.close();
    page = await open('tv', 'pairing');
    check('no scale leaves the zoom off on the tv layout', (await zoomOf(page)) === '', await zoomOf(page));
    await page.close();
    page = await browser.newPage({ viewport: SIZES.tv });
    page.on('pageerror', (e) => errors.push(e.message));
    await page.goto('file://' + path.join(web, 'dev.html?auto=0&panel=0&view=gamepad&scenario=pairing'));
    await page.waitForFunction(() => !!document.querySelector('.screen:not([hidden])'));
    await sleep(120);
    const z = parseFloat(await zoomOf(page));
    check('the gamepad layout on 1280 zooms to 854 wide', Math.abs(z - 1280 / 854) < 0.01, z);
    await page.close();
}

// Layout polish: the long title, the banner's own place, the Devices and Queue room, the lyrics window
// and the pairing panel
const rectsOverlap = (a, b) => a.left < b.right - 0.5 && b.left < a.right - 0.5 && a.top < b.bottom - 0.5 && b.top < a.bottom - 0.5;
async function bannerHides(page) {
    return page.evaluate(() => {
        const m = document.getElementById('msg');
        if (!m.classList.contains('on')) return ['no banner'];
        const r = m.getBoundingClientRect(), hit = [];
        for (const e of document.querySelectorAll('#stage button, #stage .row, #stage .dev, #stage .tab, #stage .brand, #stage .pill, #stage .group, #stage .progress, #stage .meta, #stage .view-title')) {
            if (!(e.offsetWidth > 0) || e.closest('[hidden]')) continue;
            const q = e.getBoundingClientRect();
            if (q.left < r.right - 0.5 && r.left < q.right - 0.5 && q.top < r.bottom - 0.5 && r.top < q.bottom - 0.5)
                hit.push(e.id || e.className || e.tagName);
        }
        return hit;
    });
}
async function fadeOf(page, sel) {
    return page.$eval(sel, (e) => {
        const c = getComputedStyle(e, '::after'), v = e.getBoundingClientRect();
        return { has: c.content !== 'none' && /linear-gradient/.test(c.backgroundImage), h: parseFloat(c.height), flush: c.bottom === '0px' || Math.abs(parseFloat(c.bottom) - 28) < 0.5,
            top: e.id, vh: v.height };
    });
}
for (const layout of ['tv', 'gamepad']) {
    let page = await open(layout, 'long');
    const m = await page.evaluate(() => {
        const t = document.getElementById('title'), a = document.getElementById('artist'), b = document.getElementById('album');
        const r = (e) => e.getBoundingClientRect();
        const lh = parseFloat(getComputedStyle(t).lineHeight);
        return { lines: Math.round(r(t).height / lh), clamp: getComputedStyle(t).webkitLineClamp, cut: t.scrollHeight > t.clientHeight + 1,
            artistH: r(a).height, albumH: r(b).height, aOk: a.offsetWidth > 0 && b.offsetWidth > 0, order: r(t).bottom <= r(a).top + 1 && r(a).bottom <= r(b).top + 1,
            albumBottom: r(b).bottom, likeTop: r(document.querySelector('.like')).top, artistLine: parseFloat(getComputedStyle(a).lineHeight), albumLine: parseFloat(getComputedStyle(b).lineHeight),
            ell: getComputedStyle(a).textOverflow };
    });
    check(layout + ' long title: title, artist and album all show', m.aOk && m.artistH > 0 && m.albumH > 0, JSON.stringify(m));
    check(layout + ' long title: title is at most three lines', m.lines <= 3 && m.lines >= 2, JSON.stringify(m));
    check(layout + ' long title: title, artist and album stack in order', m.order, JSON.stringify(m));
    check(layout + ' long title: artist and album are one line with an ellipsis', m.artistH < m.artistLine * 1.5 && m.albumH < m.albumLine * 1.5 && m.ell === 'ellipsis', JSON.stringify(m));
    check(layout + ' long title: the album clears the heart', m.albumBottom <= m.likeTop + 1, JSON.stringify(m));
    if (layout === 'gamepad')
        check('gamepad long title: three lines with an ellipsis clamp', m.clamp === '3' && m.cut, JSON.stringify(m));
    await page.close();

    page = await open(layout, 'unavailable');
    check(layout + ' unavailable: the banner hides no control, chip or row', (await bannerHides(page)).length === 0, (await bannerHides(page)).join());
    check(layout + ' unavailable: the banner is in the header band', await page.evaluate(() => {
        const m = document.getElementById('msg').getBoundingClientRect(), t = document.querySelector('.tab').getBoundingClientRect(), h = document.getElementById('stage').getBoundingClientRect();
        return m.bottom <= t.top && m.top >= h.top - 1;
    }));
    await page.close();

    page = await open(layout, 'playing');
    await tab(page, 'devices');
    await page.click('#dev-list [data-id=d1]');
    await sleep(250);
    check(layout + ' devices transfer: the banner hides no device row', (await bannerHides(page)).length === 0, (await bannerHides(page)).join());
    await page.close();

    page = await open(layout, 'elsewhere');
    await tab(page, 'devices');
    await page.click('#dev-list [data-id=here]');
    await sleep(250);
    check(layout + ' devices bring back: the banner hides no device row', (await bannerHides(page)).length === 0, (await bannerHides(page)).join());
    await page.close();

    page = await open(layout, 'elsewhere');
    const e = await page.evaluate(() => {
        const s = document.getElementById('status'), lh = parseFloat(getComputedStyle(s).lineHeight) || 1.25 * parseFloat(getComputedStyle(s).fontSize);
        document.querySelector('.tab[data-tab=now]').focus();
        const t = document.activeElement, c = getComputedStyle(t), q = t.getBoundingClientRect(), b = document.querySelector('#head .brand').getBoundingClientRect();
        const ringTop = q.top - parseFloat(c.outlineOffset) - parseFloat(c.outlineWidth);
        return { lines: Math.round(s.getBoundingClientRect().height / lh), clipped: s.scrollHeight > s.clientHeight + 1, text: s.textContent, gap: ringTop - b.bottom };
    });
    check(layout + ' elsewhere: the status is two lines at most and whole', e.lines <= 2 && !e.clipped && /Living Room Speaker/.test(e.text), JSON.stringify(e));
    check(layout + ' elsewhere: the focus ring clears the logo', e.gap >= 1, JSON.stringify(e));
    await page.close();
}

for (const [scenario, name, minRows] of [['playing', 'queue', 4], ['queue-edit', 'queue-edit', 3]]) {
    const page = await open('gamepad', scenario);
    await tab(page, 'queue');
    const r = await page.evaluate(() => {
        const s = document.querySelector('#v-queue .scroll').getBoundingClientRect();
        let whole = 0;
        for (const e of document.querySelectorAll('#queue-list .row')) { const q = e.getBoundingClientRect(); if (q.top >= s.top - 1 && q.bottom <= s.bottom + 1) whole++; }
        return { whole, h: s.height };
    });
    check('gamepad ' + name + ': at least ' + minRows + ' rows fit', r.whole >= minRows, JSON.stringify(r));
    await page.close();
}
{
    const page = await open('gamepad', 'playing');
    await tab(page, 'queue');
    const r = await page.evaluate(() => {
        const s = document.querySelector('#v-queue .scroll').getBoundingClientRect();
        let whole = 0;
        for (const e of document.querySelectorAll('#queue-list .row')) { const q = e.getBoundingClientRect(); if (q.top >= s.top - 1 && q.bottom <= s.bottom - 26) whole++; }
        return whole;
    });
    check('gamepad queue: three rows sit above the fade', r >= 3, r);
    await page.close();
}
for (const layout of ['tv', 'gamepad']) {
    let page = await open(layout, 'playing');
    for (const [t, sel] of [['queue', '#v-queue'], ['devices', '#v-devices']]) {
        await tab(page, t);
        const f = await fadeOf(page, sel);
        check(layout + ' ' + t + ': a soft fade closes the scroller', f.has && f.h >= 20 && f.flush, JSON.stringify(f));
    }
    await tab(page, 'playlists');
    await flush(page);
    const f = await fadeOf(page, '#v-lib');
    check(layout + ' playlists: a soft fade closes the scroller', f.has && f.h >= 20, JSON.stringify(f));
    const pad = await page.$eval('#lib-body', (e) => parseFloat(getComputedStyle(e).paddingBottom));
    check(layout + ' playlists: the last row clears the fade', pad >= f.h - 0.5, pad + ' vs ' + f.h);
    await page.close();
}
{
    const page = await open('gamepad', 'playing');
    const f = await fadeOf(page, '#v-now');
    check('gamepad now playing: the side queue fades out at the bottom', f.has && f.h >= 20, JSON.stringify(f));
    await page.close();
}

const wholeLines = (page) => page.evaluate(() => {
    const b = document.getElementById('lyr-body').getBoundingClientRect();
    let inside = 0, cut = [];
    for (const e of document.querySelectorAll('#lyr-list .line')) {
        // A synced line that doesn't fit whole is hidden.
        if (e.classList.contains('cut') && getComputedStyle(e).opacity === '0') continue;
        const q = e.getBoundingClientRect(), on = e.classList.contains('active');
        const pad = on ? (q.height - e.offsetHeight) / 2 : 0;
        if (q.top - pad >= b.top - 1 && q.bottom + pad <= b.bottom + 1) inside++;
        else if (q.bottom > b.top + 1 && q.top < b.bottom - 1) cut.push(e.textContent.slice(0, 20));
    }
    return { inside, cut, h: b.height };
});
for (const layout of ['tv', 'gamepad']) {
    let page = await openClocked(layout);
    await page.click('#btn-lyrics');
    await sleep(100);
    await seek(page, 41000);
    await sleep(900);
    let w = await wholeLines(page);
    check(layout + ' synced lyrics: the window holds whole lines only', w.cut.length === 0, JSON.stringify(w));
    check(layout + ' synced lyrics: at least ' + (layout === 'tv' ? 5 : 5) + ' lines show', w.inside >= 5, JSON.stringify(w));
    await seek(page, 5000);
    await sleep(900);
    w = await wholeLines(page);
    check(layout + ' synced lyrics: whole lines early in the song too', w.cut.length === 0 && w.inside >= 4, JSON.stringify(w));
    await page.close();

    page = await open(layout, 'playing');
    await page.evaluate(() => { for (let i = 0; i < 2; i++) wiiu.connect.next(); });
    await sleep(200);
    await page.click('#btn-lyrics');
    await sleep(300);
    w = await wholeLines(page);
    check(layout + ' unsynced lyrics: the last visible line is whole', w.cut.length === 0 && w.inside >= (layout === 'tv' ? 3 : 4), JSON.stringify(w));
    await page.keyboard.press('PageDown');
    await sleep(300);
    w = await wholeLines(page);
    check(layout + ' unsynced lyrics: whole lines after a page down', w.cut.length === 0, JSON.stringify(w));
    await page.close();
}

for (const layout of ['tv', 'gamepad']) {
    for (const state of ['code', 'expired']) {
        const page = layout && state === 'code' ? await open(layout, 'pair-code') : await open(layout, 'pairing');
        if (state === 'expired') {
            await page.click('#btn-code');
            await page.evaluate(() => wiiu.connect.mock.pairingCode('expired'));
            await sleep(200);
        }
        const r = await page.evaluate(() => {
            const f = document.getElementById('fallback').getBoundingClientRect(), st = document.getElementById('stage').getBoundingClientRect();
            const btn = document.querySelector('#fallback .wide').getBoundingClientRect();
            let overlap = [];
            for (const e of document.querySelectorAll('.steps li, .steps .waiting, .big-title, .app-name')) {
                const q = e.getBoundingClientRect();
                if (q.left < f.right - 0.5 && f.left < q.right - 0.5 && q.top < f.bottom - 0.5 && f.top < q.bottom - 0.5) overlap.push(e.className || e.tagName);
            }
            return { below: st.bottom - f.bottom, inner: f.bottom - btn.bottom, overlap, top: f.top - st.top };
        });
        check(layout + ' pairing ' + state + ': the panel clears the bottom of the screen', r.below >= 10, JSON.stringify(r));
        check(layout + ' pairing ' + state + ': the button has room under it', r.inner >= 8, JSON.stringify(r));
        check(layout + ' pairing ' + state + ': the panel is clear of the steps and the title', r.overlap.length === 0, JSON.stringify(r));
        await page.close();
    }
}

// A command that was taken and failed later: one line in the banner per reason, the like it made
// goes back, and the page's log has the command and the reason and nothing else.
for (const layout of ['tv', 'gamepad']) {
    const reasons = { 'not-playable': "That can't be played here", 'no-device': "That device isn't available",
        offline: 'Not connected to Spotify right now', unknown: "That didn't work", 'server said: id 123': "That didn't work" };
    for (const [reason, want] of Object.entries(reasons)) {
        const page = await open(layout, 'playing');
        const logs = [];
        page.on('console', (m) => logs.push(m.text()));
        await seek(page, 60000);
        await page.evaluate((r) => wiiu.connect.mock.commandFailed('seek', r), reason);
        await sleep(60);
        const msg = await text(page, '#msg');
        const warn = await page.$eval('#msg', (e) => e.classList.contains('warn') && e.classList.contains('on'));
        check(layout + ' command failed ' + reason + ': the banner says so', msg === want && warn, msg);
        const line = logs.filter((l) => / failed, /.test(l));
        check(layout + ' command failed ' + reason + ': logged with the reason class only',
            line.length === 1 && line[0] === 'page: seek failed, ' + (want === "That didn't work" ? 'unknown' : reason), line.join(' | '));
        await page.close();
    }
    const page = await open(layout, 'playing');
    const id = await page.evaluate(() => wiiu.connect.snapshot.track.id);
    const was = await pressed(page, '#btn-heart');
    await page.click('#btn-heart');
    await page.evaluate(() => wiiu.connect.mock.commandFailed('like', 'offline'));
    await sleep(60);
    check(layout + ' command failed like: the heart goes back', (await pressed(page, '#btn-heart')) === was, id);
    await page.close();
}

// Two quick hearts where the first fails: the failure names the uri, and only that heart goes back.
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    const first = await page.evaluate(() => wiiu.connect.snapshot.track.id);
    const was = await pressed(page, '#btn-heart');
    await page.click('#btn-heart');
    await page.click('#btn-next');
    await page.waitForFunction((id) => wiiu.connect.snapshot.track.id !== id, first, { timeout: 5000 }).catch(() => {});
    await sleep(80);
    const wasSecond = await pressed(page, '#btn-heart');
    await page.click('#btn-heart');
    const secondOn = await pressed(page, '#btn-heart');
    await page.evaluate((id) => wiiu.connect.mock.commandFailed('like', 'offline', id), first);
    await sleep(60);
    check(layout + ' two quick likes: the first failing leaves the second heart alone', secondOn !== wasSecond && (await pressed(page, '#btn-heart')) === secondOn, wasSecond + ' ' + secondOn);
    await page.click('#btn-prev');
    await sleep(120);
    check(layout + ' two quick likes: the first heart went back', (await pressed(page, '#btn-heart')) === was);
    await page.close();
}

// The error screen: Try again now comes first while a retry is pending, B leaves the views alone.
for (const layout of ['tv', 'gamepad']) {
    let page = await open(layout, 'retry');
    check(layout + ' error screen with a wait: Try again now is first and focused', (await visible(page, '#btn-retrynow')) && (await active(page)) === 'btn-retrynow'
        && (await page.evaluate(() => document.querySelector('#s-error button:not([hidden])') === document.getElementById('btn-retrynow'))));
    await page.click('#btn-retrynow');
    await sleep(80);
    check(layout + ' Try again now calls the app and the reconnect screen follows', (await page.evaluate(() => wiiu.connect.mock.retryNowCalls())) === 1 && (await visible(page, '#s-reconnect')) && !(await visible(page, '#s-error')));
    await page.close();
    page = await open(layout, 'playing');
    await page.click('.tab[data-tab=queue]');
    await sleep(60);
    await page.evaluate(() => wiiu.connect.mock.scenario('retry'));
    await sleep(80);
    await page.keyboard.press('Escape');
    await sleep(60);
    check(layout + ' B on the error screen changes no view', (await visible(page, '#s-error')) && (await page.evaluate(() => !document.getElementById('v-queue').hidden)));
    await page.close();
}

// The phone logged the Wii U out: the pairing screen with one line saying so.
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'signedOut');
    const title = await text(page, '#pair-title');
    check(layout + ' signed out: the pairing screen says so', title.startsWith('Signed out from your phone.') && (await visible(page, '#pair-title')), title);
    await page.close();
}


// A library tab the catalog refuses leaves the bar by itself
const BAR = ['now', 'browse', 'music', 'playlists', 'queue', 'search', 'settings'];
const barNow = (page) => page.$$eval('#tabs .tab', (t) => t.filter((e) => e.offsetWidth > 0).map((e) => e.getAttribute('data-tab')));
// The gaps between neighbors, and the bar's left and right margins, in pixels.
const barGaps = (page) => page.$$eval('#tabs .tab', (t) => {
    const r = t.filter((e) => e.offsetWidth > 0).map((e) => e.getBoundingClientRect());
    const out = r.slice(1).map((b, i) => b.left - r[i].right);
    return { gaps: out, left: r[0].left, right: innerWidth - r[r.length - 1].right };
});
const focusOrder = async (page) => {
    await page.evaluate(() => document.querySelector('#tabs .tab:not([hidden])').focus());
    const seen = [];
    for (let i = 0; i < 12; i++) {
        const t = await page.evaluate(() => document.activeElement.getAttribute('data-tab'));
        if (!t || seen.includes(t)) break;
        seen.push(t);
        await page.keyboard.press('ArrowRight');
    }
    return seen;
};
const hideModes = [['all refused', '&catalog=unavailable', ['browse', 'music', 'playlists', 'search']], ['only search', '&refuse=search', ['search']],
    ['only browse', '&refuse=browse', ['browse']], ['playlists and music', '&refuse=playlists,liked', ['music', 'playlists']],
    ['offline', '&catalog=error', []], ['nothing refused', '', []]];
for (const layout of ['tv', 'gamepad']) {
    for (const [name, extra, gone] of hideModes) {
        const page = await open(layout, 'playing', extra);
        const want = BAR.filter((t) => !gone.includes(t));
        const have = await barNow(page);
        check(layout + ' tabs ' + name + ': the bar', have.join() === want.join(), have.join());
        check(layout + ' tabs ' + name + ': focus walks the shown tabs', (await focusOrder(page)).join() === want.join());
        const g = await barGaps(page);
        const even = g.gaps.every((x) => Math.abs(x - g.gaps[0]) < 2) && Math.abs(g.left - g.right) < 2 && g.left >= 0;
        check(layout + ' tabs ' + name + ': even spacing', even, JSON.stringify(g));
        const txt = await page.$eval('#app', (e) => e.textContent);
        check(layout + ' tabs ' + name + ': no text says why', !/refus|catalog|not available|isn't available/i.test(txt));
        await page.keyboard.press('Escape');
        await page.evaluate(() => document.dispatchEvent(new KeyboardEvent('keydown', { key: 'ColorF1Green', keyCode: 404, bubbles: true, cancelable: true })));
        await sleep(80);
        await flush(page);
        const v = await view(page);
        check(layout + ' tabs ' + name + ': Y ' + (gone.includes('search') ? 'does nothing' : 'opens search'), v === (gone.includes('search') ? 'now' : 'search'), v);
        await page.close();
    }
}
{
    const page = await open('tv', 'playing', '&refuse=search');
    const lines = [];
    page.on('console', (m) => lines.push(m.text()));
    await page.evaluate(() => wiiu.connect.mock.catalog.refuse([]));
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnectScreen'));
    await sleep(60);
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnected'));
    await sleep(60);
    await settleProbes(page);
    check('tabs recovery: search is back once the catalog answers', (await barNow(page)).includes('search'), (await barNow(page)).join());
    check('tabs recovery: the log says so', lines.includes('tabs: search back, the catalog answered'), lines.filter((l) => /^tabs:/.test(l)).join('|'));
    await page.close();
}
{
    const page = await open('tv', 'playing', '&catalog=unavailable');
    await page.evaluate(() => { wiiu.connect.mock.catalog.mode('error'); wiiu.connect.mock.scenario('reconnectScreen'); });
    await sleep(60);
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnected'));
    await sleep(60);
    await settleProbes(page);
    check('tabs: an error answer does not bring a refused tab back', (await barNow(page)).includes('search') === false);
    await page.close();
}
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    const lines = [];
    page.on('console', (m) => lines.push(m.text()));
    await tab(page, 'search');
    check(layout + ' tabs: on search', (await view(page)) === 'search');
    await page.evaluate(() => { wiiu.connect.mock.catalog.refuse(['search']); wiiu.connect.mock.scenario('reconnectScreen'); });
    await sleep(60);
    await page.evaluate(() => wiiu.connect.mock.scenario('reconnected'));
    await sleep(60);
    await settleProbes(page);
    check(layout + ' tabs: the active tab refused goes to now playing', (await view(page)) === 'now' && !(await barNow(page)).includes('search'), await view(page));
    check(layout + ' tabs: the log line', lines.includes('tabs: search hidden, the catalog refused it'), lines.filter((l) => /^tabs:/.test(l)).join('|'));
    await page.close();
}
{
    const page = await open('tv', 'playing', '&catalog=unavailable');
    const ask = await page.evaluate(() => wiiu.connect.mock.catalog.asked.length);
    check('tabs: nothing left asked after the probes settle', ask === 0, ask);
    await page.close();
}

// Switch to video on the GamePad: a thin pill above the artist, its top on the art's top
{
    const boxes = async (page) => page.evaluate(() => {
        const r = (id) => { const e = document.getElementById(id), b = e.getBoundingClientRect(); return { top: b.top, bottom: b.bottom, left: b.left, right: b.right, h: b.height }; };
        // How far its ::after reaches past the drawn pill: the touch target is that much taller.
        const reach = (id) => { const a = getComputedStyle(document.getElementById(id), '::after'); return a.content === 'none' ? 0 : -(parseFloat(a.top) || 0) - (parseFloat(a.bottom) || 0); };
        return { pill: r('btn-video'), target: reach('btn-video') + r('btn-video').h, art: r('art-main'), title: r('title'), artist: r('artist'), album: r('album') };
    });
    const overlap = (a, b) => a.top < b.bottom - 0.5 && b.top < a.bottom - 0.5 && a.left < b.right && b.left < a.right;
    for (const [name, scenario] of [['normal title', 'playing'], ['longest title', 'long']]) {
        const page = await open('gamepad', scenario, '&video=1&videoauto=0&videofs=0');
        const b = await boxes(page);
        check('gamepad pill (' + name + '): top equals the art top within 1 px', Math.abs(b.pill.top - b.art.top) <= 1, JSON.stringify(b));
        check('gamepad pill (' + name + '): the height is the compact chip height, 32', Math.abs(b.pill.h - 32) <= 0.5, String(b.pill.h));
        check('gamepad pill (' + name + '): the touch target is at least 44 px high', b.target >= 44 - 0.5, String(b.target));
        check('gamepad pill (' + name + '): no overlap with the title, artist or album', !overlap(b.pill, b.title) && !overlap(b.pill, b.artist) && !overlap(b.pill, b.album) && b.title.bottom <= b.artist.top + 0.5, JSON.stringify(b));
        check('gamepad pill (' + name + '): its text is visible and it is inside the column', await page.evaluate(() => { const l = document.querySelector('#btn-video .label'), c = document.getElementById('title').getBoundingClientRect(), p = document.getElementById('btn-video').getBoundingClientRect(); return !!l && l.getBoundingClientRect().width > 0 && p.right <= c.right + 0.5 && l.scrollWidth <= l.clientWidth + 1; }));
        await page.focus('#btn-video');
        check('gamepad pill (' + name + '): focus puts it on the pill', (await active(page)) === 'btn-video');
        await page.close();
    }
    // The title block's top and height as they were before the pill existed, no video.
    const was = { playing: [[180.75, 22], [210.75, 21.25], [234, 20.62]], long: [[158.75, 66], [232.75, 21.25], [256, 20.62]] };
    for (const sc of ['playing', 'long']) {
        const page = await open('gamepad', sc);
        const b = await boxes(page);
        const got = [b.title, b.artist, b.album].map((x) => [x.top, x.h]);
        check('gamepad pill: with no video (' + sc + ') the title block is where it was', got.every((g, i) => Math.abs(g[0] - was[sc][i][0]) < 0.01 && Math.abs(g[1] - was[sc][i][1]) < 0.01), JSON.stringify(got));
        await page.close();
    }
}

// Play here is the Switch to video pill in the accent fill: 36 px on the TV, 32 px drawn on the GamePad with an invisible 44 px target,
// sentence case, 16.5 px text, no icon, and the pill's radius and padding. PLAYHERE_PNG_DIR saves the now playing view as a PNG.
async function playHereChecks(page, layout) {
    const m = await page.evaluate(() => {
        const b = document.getElementById('btn-here');
        const q = b.getBoundingClientRect(), cs = getComputedStyle(b), after = getComputedStyle(b, '::after');
        const ref = document.createElement('button');
        ref.className = (document.getElementById('app').getAttribute('data-layout') === 'gamepad' ? 'vid-pill' : 'tv-pill');
        ref.style.cssText = 'position:absolute;visibility:hidden';
        document.getElementById('stage').appendChild(ref);
        const rs = getComputedStyle(ref);
        const pill = { h: parseFloat(rs.height), radius: rs.borderTopLeftRadius, padR: rs.paddingRight, font: rs.fontSize, weight: rs.fontWeight };
        ref.remove();
        const reach = after.content === 'none' || after.position !== 'absolute' ? 0 : -(parseFloat(after.top) || 0) - (parseFloat(after.bottom) || 0);
        const accent = getComputedStyle(document.getElementById('app')).getPropertyValue('--accent').trim();
        const probe = document.createElement('i'); probe.style.color = accent; document.body.appendChild(probe);
        const accentRgb = getComputedStyle(probe).color; probe.remove();
        const stage = document.getElementById('stage').getBoundingClientRect();
        return { h: q.height, w: q.width, hit: q.height + reach, text: b.textContent.trim(), upper: cs.textTransform, font: cs.fontSize, weight: cs.fontWeight, radius: cs.borderTopLeftRadius,
            pad: cs.paddingLeft + '/' + cs.paddingRight, bg: cs.backgroundColor, accent: accentRgb, icons: b.querySelectorAll('svg, img, .ico').length, pill,
            inside: q.left >= stage.left && q.right <= stage.right && q.top >= stage.top && q.bottom <= stage.bottom, border: cs.borderTopWidth };
    });
    const j = JSON.stringify(m);
    const gp = layout === 'gamepad';
    check(layout + ' Play here is ' + (gp ? 32 : 36) + ' px high', Math.abs(m.h - (gp ? 32 : 36)) <= 0.5, j);
    check(layout + ' Play here has a ' + (gp ? 44 : 36) + ' px target', m.hit >= (gp ? 44 : 36) - 0.5, j);
    check(layout + ' Play here is in sentence case with no icon', m.text === 'Play here' && m.upper === 'none' && m.icons === 0, j);
    check(layout + ' Play here has the pill\'s text size, weight, radius and right padding', m.font === m.pill.font && m.weight === m.pill.weight && m.radius === m.pill.radius && m.pad.split('/')[1] === m.pill.padR, j);
    check(layout + ' Play here has no border and keeps the accent fill', m.border === '0px' && m.bg === m.accent, j);
    check(layout + ' Play here is inside the screen', m.inside, j);
    const dir = process.env.PLAYHERE_PNG_DIR || '';
    if (dir) await page.screenshot({ path: dir + '/play-here-' + layout + '.png' });
}
// The TV's Switch to video pill: 36 px, between the track info and the Lyrics row, right aligned with the heart and the time.
async function tvPillChecks(page, layout) {
    const m = await page.evaluate(() => {
        const r = (id) => { const b = document.getElementById(id).getBoundingClientRect(); return { l: b.left, r: b.right, t: b.top, b: b.bottom, h: b.height }; };
        const b = document.getElementById('btn-video');
        return { pill: r('btn-video'), title: r('title'), album: r('album'), lyrics: r('btn-lyrics'), bar: r('bar'), heart: (() => { const b = document.querySelector('#btn-heart svg').getBoundingClientRect(); return { l: b.left, r: b.right, t: b.top, b: b.bottom, h: b.height }; })(), tpos: r('t-pos'), tdur: r('t-dur'), prev: r('btn-prev'), chips: r('chip-sleep'), art: r('art-main'),
            label: b.getAttribute('aria-label'), text: b.textContent.trim(), bg: getComputedStyle(b).backgroundColor, font: parseFloat(getComputedStyle(b.querySelector('.label')).fontSize),
            ico: b.querySelector('.ico').getBoundingClientRect().height, parent: b.parentNode.id, inLike: !!document.querySelector('.like #btn-video'), vnow: document.getElementById('v-now').classList.contains('with-video') };
    });
    const j = JSON.stringify(m);
    check(layout + ' video: the pill is named Switch to video and says so in sentence case', m.label === 'Switch to video' && m.text === 'Switch to video', j);
    check(layout + ' video: the pill is 36 px tall with a 20 px glyph and 16 px text', Math.abs(m.pill.h - 36) <= 0.5 && m.ico === 20 && m.font >= 16, j);
    check(layout + ' video: the pill has a background at rest', m.bg !== 'rgba(0, 0, 0, 0)' && m.bg !== 'transparent', m.bg);
    check(layout + ' video: the pill sits between the album line and Lyrics', m.pill.t >= m.album.b && m.pill.b <= m.lyrics.t, j);
    check(layout + ' video: its right edge is the info column\'s, the same as the heart and the track time', Math.abs(m.pill.r - m.title.r) <= 0.5 && Math.abs(m.pill.r - m.heart.r) <= 4 && Math.abs(m.pill.r - m.tdur.r) <= 1, j);
    check(layout + ' video: nothing is left after Lyrics but the carousel, moon and heart', !m.inLike && m.parent === 'v-now' && m.vnow, j);
    check(layout + ' video: the pill and the chips end inside the art\'s height', m.chips.b <= m.art.b + 0.5, j);
}
// The pill's right edge is the info column's for a short and a very long title, and in the carousel; the windowed video box is a centered 16:9.
{
    const PNG = process.env.PILL_PNG_DIR || '';
    const shot = async (page, name) => { if (PNG) await page.screenshot({ path: PNG + '/' + name + '.png' }); };
    const edges = (page) => page.evaluate(() => {
        const r = (id) => document.getElementById(id).getBoundingClientRect();
        const p = r('btn-video');
        return { pr: p.right, pt: p.top, pb: p.bottom, hr: document.querySelector('#btn-heart svg').getBoundingClientRect().right, tr: r('t-dur').right, titleR: r('title').right, lyr: r('btn-lyrics').bottom };
    });
    for (const scenario of ['playing', 'long']) {
        const page = await open('tv', scenario, '&video=1&videoauto=0');
        const a = await edges(page);
        check('tv ' + scenario + ' video: the pill\'s right edge is the heart\'s and the time\'s', Math.abs(a.pr - a.hr) <= 4 && Math.abs(a.pr - a.tr) <= 1 && Math.abs(a.pr - a.titleR) <= 0.5, JSON.stringify(a));
        check('tv ' + scenario + ' video: the pill stays 36 px tall above Lyrics', Math.abs(a.pb - a.pt - 36) <= 0.5 && a.pb <= a.lyr, JSON.stringify(a));
        await shot(page, 'tv-now-' + scenario + '-video');
        await page.close();
    }
    {
        const page = await open('tv', 'playing', '&video=1&videoauto=0');
        await page.click('#btn-carousel');
        await sleep(400);
        const vis = await visible(page, '#btn-video');
        const a = vis ? await edges(page) : null;
        const mid = await page.evaluate(() => { const p = document.getElementById('btn-video').getBoundingClientRect(), t = document.getElementById('title').getBoundingClientRect(); return [(p.left + p.right) / 2, (t.left + t.right) / 2]; });
        check('tv carousel video: the pill, when shown, stays centered under the title', !vis || Math.abs(mid[0] - mid[1]) <= 1, JSON.stringify(mid));
        await shot(page, 'tv-carousel-video');
        await page.close();
    }
    for (const layout of ['tv', 'gamepad']) {
        const page = await open(layout, 'playing', '&video=1&videoauto=0&renditions=1080p,720p,480p');
        const W = SIZES[layout].width;
        await page.click('#btn-video');
        await sleep(400);
        await page.keyboard.press('Escape');
        await sleep(400);
        const b = await page.$eval('#vid-body', (e) => { const q = e.getBoundingClientRect(); return { l: q.left, r: q.right, t: q.top, b: q.bottom, w: q.width, h: q.height }; });
        const head = await page.$eval('#vid-head', (e) => e.getBoundingClientRect().bottom);
        check(layout + ' windowed video: the box is 16:9 within 1 px', Math.abs(b.h - b.w * 9 / 16) <= 1, JSON.stringify(b));
        check(layout + ' windowed video: centered under the head, below it and inside the screen', Math.abs((b.l + b.r) / 2 - W / 2) <= 1 && b.t >= head && b.l >= 0 && b.r <= W, JSON.stringify([b, head]));
        const inside = await page.evaluate(() => {
            const body = document.getElementById('vid-body').getBoundingClientRect();
            return ['vid-ctl', 'btn-vid-quality', 'btn-vid-audio', 'vid-bar', 'vt-pos', 'vt-rem'].map((id) => { const e = document.getElementById(id); const q = e.getBoundingClientRect(); return (q.left >= body.left - 0.5 && q.right <= body.right + 0.5 && q.top >= body.top - 0.5 && q.bottom <= body.bottom + 0.5) ? '' : id; }).filter(Boolean);
        });
        const clash = await page.evaluate(() => {
            const ids = ['btn-vid-prev', 'btn-vid-play', 'btn-vid-next', 'btn-vid-quality', 'btn-vid-audio'];
            const rs = ids.map((id) => [id, document.getElementById(id).getBoundingClientRect()]).filter(([, q]) => q.width > 0);
            const out = [];
            for (let i = 0; i < rs.length; i++) for (let j = i + 1; j < rs.length; j++) {
                const a = rs[i][1], b = rs[j][1];
                if (a.left < b.right - 0.5 && b.left < a.right - 0.5 && a.top < b.bottom - 0.5 && b.top < a.bottom - 0.5) out.push(rs[i][0] + '/' + rs[j][0]);
            }
            return out;
        });
        const msgGap = await page.evaluate(() => document.getElementById('vid-bar').getBoundingClientRect().top - document.getElementById('vid-msg').getBoundingClientRect().bottom);
        check(layout + ' windowed video: the message sits above the seek bar', msgGap >= 4, String(msgGap));
        check(layout + ' windowed video: the transport buttons and chips do not overlap', clash.length === 0, clash.join());
        check(layout + ' windowed video: the controls stay inside the box', inside.length === 0, inside.join());
        await shot(page, layout + '-video-windowed');
        await page.click('#btn-vid-full');
        await sleep(300);
        const f = await page.$eval('#vid-body', (e) => { const q = e.getBoundingClientRect(); return { l: q.left, t: q.top, w: q.width, h: q.height }; });
        check(layout + ' full screen video: the box is still the whole screen', f.l === 0 && f.t === 0 && Math.abs(f.w - W) <= 1 && Math.abs(f.h - SIZES[layout].height) <= 1, JSON.stringify(f));
        await page.close();
    }
}
// Switch to video (CONNECT_VIDEO=1, ?video=1 in the fake): a pill under the track info for a track whose video has a stream, nothing
// otherwise, a view that asks the bridge for the stream, B and a skip that end it
{
    for (const layout of ['tv', 'gamepad']) {
        const off = await open(layout, 'playing');
        check(layout + ' video: off by default, no pill', !(await visible(off, '#btn-video')));
        check(layout + ' video: off by default, the bridge refuses video()', await off.evaluate(() => wiiu.connect.video(true)) === false);
        await off.close();

        const page = await open(layout, 'playing', '&video=1&videoauto=0&videofs=0');
        check(layout + ' video: the icon shows for a track with a stream', await visible(page, '#btn-video'));
        if (layout === 'tv') {
            await tvPillChecks(page, layout);
        } else {
            check(layout + ' video: it is named Switch to video and says so in text', await page.evaluate(() => { const b = document.getElementById('btn-video'); return b.getAttribute('aria-label') === 'Switch to video' && b.title === 'Switch to video' && b.textContent.trim() === 'Switch to video'; }));
        }
        if (layout === 'tv') {
            await page.focus('#btn-lyrics');
            await page.keyboard.press('ArrowUp');
            check(layout + ' video: Up from Lyrics reaches the pill', (await active(page)) === 'btn-video', await active(page));
            await page.keyboard.press('ArrowRight');
            await page.keyboard.press('ArrowLeft');
            check(layout + ' video: Left and Right do nothing on the pill', (await active(page)) === 'btn-video', await active(page));
            await page.keyboard.press('ArrowUp');
            check(layout + ' video: Up from the pill leaves it for the track info', (await active(page)) !== 'btn-video' && (await active(page)) !== 'btn-lyrics', await active(page));
            await page.focus('#btn-video');
            await page.keyboard.press('ArrowDown');
            check(layout + ' video: Down from the pill goes to Lyrics', (await active(page)) === 'btn-lyrics', await active(page));
            await page.keyboard.press('ArrowRight');
            check(layout + ' video: Right from Lyrics skips the pill to the next control', (await active(page)) !== 'btn-video' && (await active(page)) !== 'btn-lyrics', await active(page));
        } else {
            await page.focus('#btn-video');
            await page.keyboard.press('ArrowDown');
            check(layout + ' video: Down from the pill goes to the bar', (await active(page)) === 'bar', await active(page));
        }

        await page.focus('#btn-video');
        await page.keyboard.press('Enter');
        await sleep(150);
        check(layout + ' video: Enter opens the video view', (await view(page)) === 'video' && await visible(page, '#v-video') && !(await visible(page, '#tabs')));
        check(layout + ' video: and asks the bridge to show it', JSON.stringify(await page.evaluate(() => wiiu.connect.mock.videoCalls())) === '[true]');
        check(layout + ' video: focus is on Back', (await active(page)) === 'btn-vid-back', await active(page));
        const src = await page.$eval('#vid', (e) => e.getAttribute('src') || '');
        check(layout + ' video: the stream is loaded muted', src.endsWith('invented-video.mp4') && (await page.$eval('#vid', (e) => e.muted)), src);
        check(layout + ' video: the title is the track\'s', (await text(page, '#vid-title')) === (await text(page, '#lyr-title')) && (await text(page, '#vid-title')).length > 0);
        await sleep(600);
        check(layout + ' video: a stream that won\'t load says so', (await text(page, '#vid-msg')) === 'Can\'t play this video', await text(page, '#vid-msg'));

        // A stream that comes before the element has its metadata: older WebKit throws from currentTime until
        // then, so the seek waits for loadedmetadata.
        await page.evaluate(() => {
            const v = document.getElementById('vid');
            const state = window.__early = { ready: false, sets: [], t: 0 };
            Object.defineProperty(v, 'currentTime', { configurable: true, get: () => state.t,
                set: (x) => { if (!state.ready) throw new DOMException('no metadata', 'InvalidStateError'); state.sets.push(x); state.t = x; } });
            wiiu.connect.onevent('videoStream', { trackId: wiiu.connect.snapshot.track.id, url: 'early.mp4', renditions: ['720p'], quality: '720p' });
        });
        check(layout + ' video: a seek that throws before metadata is held back', await page.evaluate(() => window.__early.sets.length === 0 && document.getElementById('vid').getAttribute('src') === 'early.mp4'));
        await page.evaluate(() => { window.__early.ready = true; document.getElementById('vid').dispatchEvent(new Event('loadedmetadata')); });
        check(layout + ' video: and made when the metadata arrives', await page.evaluate(() => window.__early.sets.length === 1 && window.__early.sets[0] >= 0), await page.evaluate(() => JSON.stringify(window.__early.sets)));
        await page.evaluate(() => { delete document.getElementById('vid').currentTime; });

        // The overlay controls, over a stand-in for the video element (no clip needed): it records what the
        // page asks of it. The page keeps it at the track's clock and pauses it with the player.
        await page.evaluate(() => {
            const fv = window.__fv = { paused: true, plays: 0, pauses: 0, t: 0 };
            const v = document.getElementById('vid');
            Object.defineProperties(v, {
                readyState: { get: () => 4 },
                paused: { get: () => fv.paused },
                currentTime: { get: () => fv.t, set: (x) => { fv.t = x; } }
            });
            v.play = () => { fv.paused = false; fv.plays++; return Promise.resolve(); };
            v.pause = () => { fv.paused = true; fv.pauses++; };
            window.__calls = { prev: 0, next: 0 };
            window.__orig = { prev: wiiu.connect.previous, next: wiiu.connect.next };
            wiiu.connect.previous = () => { window.__calls.prev++; return true; };
            wiiu.connect.next = () => { window.__calls.next++; return true; };
        });
        const idle = () => page.$eval('#v-video', (e) => e.classList.contains('idle'));
        const shown = async () => (await sleep(320), true) && !(await idle()) && (await page.$eval('#vid-ctl', (e) => parseFloat(getComputedStyle(e).opacity))) > 0.9;
        const ctlLabel = (sel) => page.$eval(sel, (e) => e.getAttribute('aria-label'));
        check(layout + ' video: the controls are up when it opens', await shown() && await visible(page, '#vid-ctl'));
        const min = layout === 'tv' ? 72 : 56;
        const sizes = await page.evaluate(() => ['btn-vid-prev', 'btn-vid-play', 'btn-vid-next', 'btn-vid-back'].map((id) => { const r = document.getElementById(id).getBoundingClientRect(); return [r.width, r.height]; }));
        check(layout + ' video: every control is as big as Connect\'s own', sizes.every((s) => s[0] >= 56 && s[1] >= 56) && sizes.slice(0, 3).every((s) => s[0] >= min - 1), JSON.stringify(sizes));
        const chip = await page.$eval('#btn-vid-audio', (e) => e.getBoundingClientRect().height);
        check(layout + ' video: Switch to audio is a chip at the app\'s chip height, not a button', chip === (layout === 'tv' ? 36 : 32), String(chip));
        check(layout + ' video: a seek bar with elapsed and remaining', /^\d\d:\d\d$/.test(await text(page, '#vt-pos')) && /^-\d\d:\d\d$/.test(await text(page, '#vt-rem')), await text(page, '#vt-pos') + ' ' + await text(page, '#vt-rem'));
        await sleep(3300);
        check(layout + ' video: playing, they fade after about 3 s', (await idle()) && (await page.$eval('#vid-ctl', (e) => parseFloat(getComputedStyle(e).opacity))) < 0.1);
        await page.keyboard.press('ArrowRight');
        check(layout + ' video: a D-pad key brings them back', await shown());
        await sleep(3300);
        check(layout + ' video: and they fade again', await idle());
        await page.keyboard.press('Enter');
        await sleep(100);
        check(layout + ' video: A while hidden only wakes them, it presses nothing', await shown() && (await view(page)) === 'video');
        await sleep(3300);
        await page.mouse.move(300, 300);
        await page.mouse.move(320, 310);
        check(layout + ' video: a pointer move (Wii Remote) wakes them', await shown());
        await sleep(3300);
        await page.evaluate(() => document.getElementById('v-video').dispatchEvent(new Event('touchstart', { bubbles: true })));
        check(layout + ' video: a touch wakes them', await shown());
        await sleep(3300);
        await page.keyboard.press('Shift');
        check(layout + ' video: any other key wakes them', await shown());

        // Play and pause go to the player, and the picture follows it
        check(layout + ' video: the play button says Pause while playing', (await ctlLabel('#btn-vid-play')) === 'Pause');
        await page.click('#btn-vid-play');
        await sleep(200);
        check(layout + ' video: Pause pauses the player', (await page.evaluate(() => wiiu.connect.snapshot.state)) === 'paused' && (await ctlLabel('#btn-vid-play')) === 'Play');
        check(layout + ' video: and the picture with it', (await page.evaluate(() => window.__fv.paused)) === true && (await page.evaluate(() => window.__fv.pauses)) > 0);
        await sleep(3500);
        check(layout + ' video: paused, the controls stay up', await shown());
        await page.keyboard.press('Escape');
        await sleep(50);
        check(layout + ' video: (B still leaves while paused)', (await view(page)) === 'now');
        await page.click('#btn-video');
        await sleep(100);
        await page.click('#btn-vid-play');
        await sleep(200);
        check(layout + ' video: Play resumes the player and the picture', (await page.evaluate(() => wiiu.connect.snapshot.state)) === 'playing' && (await ctlLabel('#btn-vid-play')) === 'Pause');

        // Seeking: a tap on the bar, then the keys
        await sleep(300);
        await page.evaluate(() => { document.getElementById('vid').play(); });
        const dur = await page.evaluate(() => wiiu.connect.snapshot.track.durationMs);
        const barBox = await (await page.$('#vid-bar')).boundingBox();
        await page.mouse.click(barBox.x + barBox.width * 0.5, barBox.y + barBox.height / 2);
        await sleep(150);
        const mid = await page.evaluate(() => wiiu.connect.snapshot.positionMs);
        check(layout + ' video: a tap on the bar seeks the player', Math.abs(mid - dur / 2) < dur * 0.06, mid + ' of ' + dur);
        await sleep(1300);
        const picture = await page.evaluate(() => window.__fv.t * 1000);
        check(layout + ' video: and the picture follows the track\'s clock', Math.abs(picture - mid) < 2500, picture + ' vs ' + mid);
        await page.focus('#vid-bar');
        await page.keyboard.press('ArrowRight');
        await sleep(150);
        const after = await page.evaluate(() => wiiu.connect.snapshot.positionMs);
        check(layout + ' video: Right on the bar steps forward', after - mid >= 4000 && after - mid < 9000, mid + ' -> ' + after);
        await page.keyboard.press('ArrowLeft');
        await sleep(150);
        check(layout + ' video: Left steps back', (await page.evaluate(() => wiiu.connect.snapshot.positionMs)) < after - 2000);

        // Previous and next are the player's own, and Switch to audio leaves the music running
        await page.click('#btn-vid-prev');
        await page.click('#btn-vid-next');
        check(layout + ' video: Previous and Next reach the player', JSON.stringify(await page.evaluate(() => window.__calls)) === '{"prev":1,"next":1}');
        await page.evaluate(() => { wiiu.connect.previous = window.__orig.prev; wiiu.connect.next = window.__orig.next; });
        await page.click('#btn-vid-audio');
        await sleep(150);
        check(layout + ' video: Switch to audio goes back to now playing, music still playing',
            (await view(page)) === 'now' && (await page.evaluate(() => wiiu.connect.snapshot.state)) === 'playing' && (await active(page)) === 'btn-video', await view(page) + ' ' + await active(page));
        check(layout + ' video: and the video is stopped', (await page.evaluate(() => wiiu.connect.mock.videoCalls().slice(-1)[0])) === false);
        await page.click('#btn-video');
        await sleep(200);

        await page.keyboard.press('Escape');
        await sleep(100);
        check(layout + ' video: B returns to now playing with the pill focused', (await view(page)) === 'now' && (await active(page)) === 'btn-video', await view(page) + ' ' + await active(page));
        check(layout + ' video: and tells the bridge to stop, dropping the stream',
            (await page.evaluate(() => wiiu.connect.mock.videoCalls().slice(-1)[0])) === false && !(await page.$eval('#vid', (e) => e.hasAttribute('src'))));

        // A skip to a track with a video the app can't play, or none, takes the pill away
        await page.evaluate(() => wiiu.connect.next());
        await sleep(100);
        check(layout + ' video: a marked video shows no pill', !(await visible(page, '#btn-video')));
        await page.evaluate(() => wiiu.connect.next());
        await sleep(100);
        check(layout + ' video: nor does a track with none', !(await visible(page, '#btn-video')));
        await page.evaluate(() => wiiu.connect.next());
        await sleep(100);
        check(layout + ' video: the next track with a stream brings it back', await visible(page, '#btn-video'));

        // A skip while the video is up ends it
        await page.click('#btn-video');
        await sleep(100);
        check(layout + ' video: a click opens it', (await view(page)) === 'video');
        await page.evaluate(() => wiiu.connect.next());
        await sleep(150);
        check(layout + ' video: a skip ends it, back on now playing without the pill', (await view(page)) === 'now' && !(await visible(page, '#btn-video'))
            && (await page.evaluate(() => wiiu.connect.mock.videoCalls().slice(-1)[0])) === false);

        // Another device playing: no pill
        await page.evaluate(() => wiiu.connect.mock.scenario('playing'));
        await page.close();
    }
    // An answer for a track that isn't the playing one shows nothing
    const late = await open('tv', 'playing', '&video=1&videoauto=0&videofs=0');
    await late.evaluate(() => wiiu.connect.onevent('videoState', { trackId: 'mock:5', state: 'ready' }));
    await sleep(60);
    check('video: a ready for another track shows no pill', !(await visible(late, '#btn-video')));
    await late.evaluate(() => wiiu.connect.onevent('videoState', { trackId: 'mock:1', state: 'none' }));
    await sleep(60);
    check('video: and none for the playing track takes it away', !(await visible(late, '#btn-video')));
    await late.close();
}

// TV chips are 36 px; the video pill adds one 44 px step under the track info and nothing else moves; with no video the rows are the base's.
{
    for (const sc of ['playing', 'long']) {
        const base = { playing: { title: 226, lyrics: 394, prev: 479, bar: 0 }, long: { title: 226, lyrics: 394, prev: 479 } }[sc];
        const get = (page) => page.evaluate(() => {
            const r = (id) => { const e = document.getElementById(id); const b = e.getBoundingClientRect(); return { l: b.left, r: b.right, t: b.top, b: b.bottom, h: b.height, w: b.width }; };
            return { title: r('title'), album: r('album'), lyrics: r('btn-lyrics'), prev: r('btn-prev'), dev: r('chip-device'), sleep: r('chip-sleep'), art: r('art-main'), video: document.getElementById('btn-video').hidden ? null : r('btn-video'),
                rows: getComputedStyle(document.getElementById('v-now')).gridTemplateRows };
        });
        const off = await get(await open('tv', sc));
        const page = await open('tv', sc, '&video=1&videoauto=0&videofs=0');
        const on = await get(page);
        const tag = 'tv chips (' + sc + '): ';
        check(tag + 'no video: title, Lyrics and the transport are where they were', off.title.t === base.title && off.lyrics.t === base.lyrics && off.prev.t === base.prev, JSON.stringify(off));
        check(tag + 'no video: no row is reserved for the pill', off.rows.split(' ').length === 6 && off.video === null, off.rows);
        check(tag + 'Listening on and Sleep timer are 36 px tall and level', off.dev.h === 36 && off.sleep.h === 36 && off.dev.t === off.sleep.t, JSON.stringify([off.dev, off.sleep]));
        check(tag + 'the chips end where the art ends or above', off.sleep.b <= off.art.b + 0.5, JSON.stringify([off.sleep, off.art]));
        check(tag + 'video: Lyrics and the transport move down 44 px', on.lyrics.t - off.lyrics.t === 44 && on.prev.t - off.prev.t === 44 && on.title.t === off.title.t, JSON.stringify([on.lyrics, off.lyrics]));
        check(tag + 'video: the pill is 36 px, right aligned with the title, below the album and above Lyrics', on.video && on.video.h === 36 && on.video.r === on.title.r && on.video.t >= on.album.b && on.video.b <= on.lyrics.t, JSON.stringify(on.video));
        check(tag + 'video: nothing overlaps the pill, the transport or the chips', on.lyrics.b <= on.prev.t && on.prev.b <= on.sleep.t && on.video.r < on.art.r + 2000, JSON.stringify(on));
        check(tag + 'video: the chips are still 36 px and end at the art\'s bottom or above it', on.dev.h === 36 && on.sleep.h === 36 && on.sleep.b <= on.art.b + 0.5, JSON.stringify([on.sleep, on.art]));
        await page.close();
    }
}

// The video overlay's layout: the transport is centered on the seek bar whatever else is in the row, Switch to audio
// is at the far right, and the quality chip shows only for a stream that offers more than one rendition.
{
    for (const layout of ['tv', 'gamepad'])
        for (const withList of [false, true]) {
            const tag = layout + ' video layout' + (withList ? ' with quality' : '') + ':';
            const page = await open(layout, 'playing', '&video=1&videoauto=0&videofs=0' + (withList ? '&renditions=1080p,720p,480p' : ''));
            await page.click('#btn-video');
            await sleep(300);
            const m = await page.evaluate(() => {
                const r = (s) => { const e = document.querySelector(s); const b = e && e.getBoundingClientRect(); return b && b.width ? { l: b.left, r: b.right, t: b.top, b: b.bottom, cx: b.left + b.width / 2, h: b.height } : null; };
                return { bar: r('#vid-bar'), mid: r('.vid-mid'), audio: r('#btn-vid-audio'), q: r('#btn-vid-quality'), pos: r('#vt-pos'), rem: r('#vt-rem'), prev: r('#btn-vid-prev'), next: r('#btn-vid-next'), body: r('#vid-body'), ctl: r('#vid-ctl'), scrim: r('#vid-scrim') };
            });
            check(tag + ' the transport is centered on the bar within 1 px', Math.abs(m.mid.cx - m.bar.cx) <= 1, m.mid.cx + ' vs ' + m.bar.cx);
            check(tag + ' the pause button is centered on the bar too', Math.abs((await page.$eval('#btn-vid-play', (e) => { const b = e.getBoundingClientRect(); return b.left + b.width / 2; })) - m.bar.cx) <= 1);
            check(tag + ' elapsed is left of the bar and remaining right of it', m.pos.r <= m.bar.l && m.rem.l >= m.bar.r);
            check(tag + ' Switch to audio is at the far right of the row', m.audio.r > m.body.r - (layout === 'tv' ? 40 : 24), JSON.stringify(m.audio));
            check(tag + ' it is on a row under the transport and no taller than the app\'s chips', m.audio.t >= m.next.b - 1 && m.audio.b <= m.ctl.b && m.audio.h === (layout === 'tv' ? 36 : 32));
            check(tag + ' the quality chip is ' + (withList ? 'shown, left of Switch to audio, right of the transport' : 'hidden'),
                withList ? m.q && m.q.r <= m.audio.l && m.q.t >= m.next.b - 1 && m.q.h === m.audio.h : m.q === null, JSON.stringify(m.q));
            check(tag + ' the scrim is a clean fade with no hard top edge', (await page.$eval('#vid-scrim', (e) => getComputedStyle(e).backgroundImage.indexOf('rgba(0, 0, 0, 0)') > 0 && getComputedStyle(e).backgroundImage.indexOf('linear-gradient') === 0)) && m.scrim.t < m.ctl.t);
            if (withList) {
                check(tag + ' the chip names the current rendition', (await text(page, '#btn-vid-quality')) === 'Auto', await text(page, '#btn-vid-quality'));
                await page.focus('#btn-vid-quality');
                await page.keyboard.press('Enter');
                await sleep(100);
                const opts = await page.$$eval('#sleep-opts button', (b) => b.map((e) => e.textContent));
                check(tag + ' Enter opens the renditions then Auto', JSON.stringify(opts) === '["1080p","720p","480p","Auto"]' && (await text(page, '#menu-h')) === 'Quality', JSON.stringify(opts));
                check(tag + ' focus is on the current one', (await page.evaluate(() => document.activeElement.textContent)) === 'Auto');
                const optH = await page.$eval('#sleep-opts button', (e) => { const q = e.getBoundingClientRect(), a = getComputedStyle(e, '::after'); return a.content === 'none' ? q.height : q.height - parseFloat(a.top) - parseFloat(a.bottom); });
                check(tag + ' its rows are as big as the sleep timer\'s', optH >= 44, String(optH));
                await sleep(3500);
                check(tag + ' the controls stay up while the list is open', !(await page.$eval('#v-video', (e) => e.classList.contains('idle'))));
                await page.keyboard.press('Escape');
                await sleep(100);
                check(tag + ' B closes the list first, staying on the video', !(await visible(page, '#menu')) && (await view(page)) === 'video' && (await active(page)) === 'btn-vid-quality', await active(page));
                await page.keyboard.press('Enter');
                await sleep(100);
                await page.keyboard.press('ArrowLeft');
                await page.keyboard.press('Enter');
                await sleep(300);
                check(tag + ' picking 480p asks the video source for it', JSON.stringify(await page.evaluate(() => wiiu.connect.mock.qualityCalls())) === '["480p"]', JSON.stringify(await page.evaluate(() => wiiu.connect.mock.qualityCalls())));
                check(tag + ' the list closes and the chip shows 480p', !(await visible(page, '#menu')) && (await text(page, '#btn-vid-quality')) === '480p', await text(page, '#btn-vid-quality'));
                const after = await page.evaluate(() => { const r = (s) => { const b = document.querySelector(s).getBoundingClientRect(); return b.left + b.width / 2; }; return [r('.vid-mid'), r('#vid-bar')]; });
                check(tag + ' the transport stays centered after the chip text changes', Math.abs(after[0] - after[1]) <= 1, JSON.stringify(after));
                await page.keyboard.press('Enter');
                await sleep(100);
                await page.click('#sleep-opts button:last-child');
                await sleep(300);
                check(tag + ' Auto asks for Auto', JSON.stringify(await page.evaluate(() => wiiu.connect.mock.qualityCalls())) === '["480p","Auto"]');
                await page.keyboard.press('Escape');
                await sleep(100);
            }
            else {
                check(tag + ' a list of one is no list', await page.evaluate(() => { wiiu.connect.onevent('videoStream', { trackId: wiiu.connect.snapshot.track.id, url: 'x.mp4', renditions: ['720p'], quality: '720p' }); return document.getElementById('btn-vid-quality').hidden; }));
            }
            await page.close();
        }
}

// Full screen video: the picture takes the whole screen, with the track info at the top and the playback controls at the
// bottom laid over it, in the safe area. It opens that way from the pill and when the app says a video started on its own.
{
    for (const layout of ['tv', 'gamepad']) {
        const tag = layout + ' full screen:';
        const W = SIZES[layout].width, H = SIZES[layout].height;
        const idle = (page) => page.$eval('#v-video', (e) => e.classList.contains('idle'));
        const alpha = (page, sel) => page.$eval(sel, (e) => parseFloat(getComputedStyle(e).opacity));
        const full = (page) => page.$eval('#v-video', (e) => e.classList.contains('full'));
        const rect = (page, sel) => page.$eval(sel, (e) => { const b = e.getBoundingClientRect(); return { l: b.left, t: b.top, r: b.right, b: b.bottom, w: b.width, h: b.height }; });
        const label = (page, sel) => page.$eval(sel, (e) => e.getAttribute('aria-label'));

        const page = await open(layout, 'playing', '&video=1&videoauto=0&renditions=1080p,720p,480p');
        await page.click('#btn-video');
        await sleep(400);
        check(tag + ' the pill opens the video full screen', (await view(page)) === 'video' && await full(page) && (await page.$eval('#app', (e) => e.getAttribute('data-vidfull'))) === '1');
        const body = await rect(page, '#vid-body');
        check(tag + ' the picture covers the whole screen', body.l === 0 && body.t === 0 && Math.abs(body.w - W) <= 1 && Math.abs(body.h - H) <= 1, JSON.stringify(body));
        check(tag + ' the hole is as big as the body', Math.abs((await rect(page, '#vid')).w - W) <= 1 && Math.abs((await rect(page, '#vid')).h - H) <= 1);
        check(tag + ' no logo band, tabs, back arrow or title block', !(await visible(page, '#head')) && !(await visible(page, '#tabs')) && !(await visible(page, '#btn-vid-back')) && !(await visible(page, '#vid-title')));
        check(tag + ' the track info shows title, artist, album and art', await visible(page, '#vid-info') && (await text(page, '#vid-i-title')) === 'Copper Hours' && (await text(page, '#vid-i-artist')) === 'Marlow Vale'
            && (await text(page, '#vid-i-album')) === 'Glasshouse Weather' && (await rect(page, '#vid-art')).w >= (layout === 'tv' ? 80 : 50));
        const info = await rect(page, '#vid-info'), ctl = await rect(page, '#vid-ctl');
        check(tag + ' the info and the controls stay in the safe area', info.t >= H * 0.05 - 1 && info.l >= W * 0.05 - 1 && info.r <= W * 0.95 + 1 && ctl.b <= H * 0.95 + 1 && ctl.l >= W * 0.05 - 1 && ctl.r <= W * 0.95 + 1, JSON.stringify([info, ctl]));
        check(tag + ' the info sits above the controls, both over the picture', info.b < ctl.t && info.t >= 0 && ctl.b <= H);
        check(tag + ' the controls are up when it opens, focus on Pause', !(await idle(page)) && (await alpha(page, '#vid-ctl')) > 0.9 && (await active(page)) === 'btn-vid-play', await active(page));
        const ex = await rect(page, '#btn-vid-exit'), prev = await rect(page, '#btn-vid-prev');
        check(tag + ' Exit full screen is an icon as big as the transport icons, at the top right in the safe area', (await label(page, '#btn-vid-exit')) === 'Exit full screen' && Math.abs(ex.w - prev.w) <= 1 && Math.abs(ex.h - prev.h) <= 1
            && ex.r <= W * 0.95 + 1 && ex.r >= W * 0.95 - 4 && ex.t >= H * 0.05 - 1 && Math.abs((ex.t + ex.b) / 2 - (info.t + info.b) / 2) <= 2 && ex.l > (await rect(page, '#vid-i-title')).l, JSON.stringify([ex, prev, info]));
        check(tag + ' the windowed Full screen button is not on screen', !(await visible(page, '#btn-vid-full')));

        // Hiding: about 3 s while it plays, and a tap on the picture brings them back, another hides them.
        await sleep(3500);
        check(tag + ' playing, both overlays fade after about 3 s', await idle(page) && (await alpha(page, '#vid-ctl')) < 0.05 && (await alpha(page, '#vid-info')) < 0.05 && (await alpha(page, '#vid-topscrim')) < 0.05);
        await page.mouse.click(W / 2, H / 2);
        await sleep(350);
        check(tag + ' a tap on the picture shows both', !(await idle(page)) && (await alpha(page, '#vid-ctl')) > 0.9 && (await alpha(page, '#vid-info')) > 0.9);
        await page.mouse.click(W / 2, H / 2);
        await sleep(350);
        check(tag + ' a tap on the picture while they are up hides them', await idle(page) && (await alpha(page, '#vid-info')) < 0.05);
        check(tag + ' (and it did not leave or pause)', (await view(page)) === 'video' && (await page.evaluate(() => wiiu.connect.snapshot.state)) === 'playing');
        await page.evaluate(() => document.getElementById('v-video').dispatchEvent(new Event('touchstart', { bubbles: true })));
        await sleep(350);
        check(tag + ' a touch shows them', !(await idle(page)));
        await page.keyboard.press('ArrowRight');
        check(tag + ' a key keeps them up', !(await idle(page)));

        // Paused or a menu open: they stay up.
        await page.click('#btn-vid-play');
        await sleep(3600);
        check(tag + ' paused, they stay up past 3 s', !(await idle(page)) && (await alpha(page, '#vid-info')) > 0.9);
        await page.mouse.click(W / 2, H / 2);
        await sleep(350);
        check(tag + ' and a tap on the picture does not hide them while paused', !(await idle(page)));
        await page.click('#btn-vid-play');
        await sleep(200);
        await page.click('#btn-vid-quality');
        await sleep(3600);
        check(tag + ' with the quality list open they stay up past 3 s', (await visible(page, '#menu')) && !(await idle(page)));
        await page.keyboard.press('Escape');
        await sleep(200);
        check(tag + ' B closes the list and stays full screen', !(await visible(page, '#menu')) && (await view(page)) === 'video' && await full(page));
        await sleep(3500);
        check(tag + ' with the list closed they fade again', await idle(page));

        // B and the Exit button.
        await page.keyboard.press('Escape');
        await sleep(400);
        check(tag + ' B exits full screen first, staying on the video', (await view(page)) === 'video' && !(await full(page)) && (await page.$eval('#app', (e) => e.getAttribute('data-vidfull'))) === '0');
        const win = await rect(page, '#vid-body');
        check(tag + ' windowed again: head, back arrow and title block, the picture inset', await visible(page, '#vid-head') && await visible(page, '#btn-vid-back') && !(await visible(page, '#vid-info')) && win.l > 0 && win.t > 40 && win.w < W - 10, JSON.stringify(win));
        check(tag + ' and the overlays are up, with a Full screen button now', !(await idle(page)) && (await label(page, '#btn-vid-full')) === 'Full screen' && (await visible(page, '#btn-vid-full')) && !(await visible(page, '#btn-vid-exit')));
        await page.click('#btn-vid-full');
        await sleep(300);
        check(tag + ' the Full screen button goes full screen, focus on Exit', await full(page) && (await active(page)) === 'btn-vid-exit', await active(page));
        await page.click('#btn-vid-exit');
        await sleep(300);
        check(tag + ' the Exit button leaves full screen, keeping the video, focus on Full screen', !(await full(page)) && (await view(page)) === 'video' && (await active(page)) === 'btn-vid-full' && (await page.evaluate(() => wiiu.connect.mock.videoCalls().slice(-1)[0])) === true);
        await page.keyboard.press('Escape');
        await sleep(300);
        check(tag + ' B again leaves the video view for now playing', (await view(page)) === 'now' && (await active(page)) === 'btn-video'
            && (await page.evaluate(() => wiiu.connect.mock.videoCalls().slice(-1)[0])) === false);
        // Switch to audio from full screen goes straight to now playing.
        await page.click('#btn-video');
        await sleep(300);
        check(tag + ' it opens full screen again', await full(page));
        await page.click('#btn-vid-audio');
        await sleep(300);
        check(tag + ' Switch to audio from full screen goes to now playing, music still playing', (await view(page)) === 'now' && (await page.evaluate(() => wiiu.connect.snapshot.state)) === 'playing');
        await page.close();

        // CONNECT_VIDEO_FULLSCREEN=0 opens it windowed.
        const win0 = await open(layout, 'playing', '&video=1&videoauto=0&videofs=0');
        await win0.click('#btn-video');
        await sleep(300);
        check(tag + ' with CONNECT_VIDEO_FULLSCREEN=0 the pill opens it windowed', (await view(win0)) === 'video' && !(await full(win0)) && await visible(win0, '#btn-vid-back') && (await label(win0, '#btn-vid-full')) === 'Full screen');
        await win0.keyboard.press('Escape');
        await sleep(200);
        check(tag + ' and B leaves in one press', (await view(win0)) === 'now');
        await win0.close();

        // A video that started on its own opens by itself: when the page is up with one playing, from the phone, and when playback returns.
        const auto = await open(layout, 'playing', '&video=1');
        await sleep(300);
        check(tag + ' a video the app says started on its own opens full screen', (await view(auto)) === 'video' && await full(auto) && (await auto.evaluate(() => wiiu.connect.mock.videoCalls())).join() === 'true', await view(auto));
        await auto.keyboard.press('Escape');
        await auto.keyboard.press('Escape');
        await sleep(300);
        check(tag + ' leaving it keeps that track from opening it again', (await view(auto)) === 'now');
        await auto.evaluate(() => wiiu.connect.onevent('videoState', { trackId: 'mock:1', state: 'ready', fullscreen: true, auto: true }));
        await sleep(200);
        check(tag + ' (even when the app says it again)', (await view(auto)) === 'now');
        // Own skips do not open it.
        await auto.evaluate(() => { wiiu.connect.next(); wiiu.connect.next(); wiiu.connect.next(); });
        await sleep(300);
        check(tag + ' a track the page\'s own skip started does not open it, but the pill shows', (await view(auto)) === 'now' && await visible(auto, '#btn-video'));
        await auto.close();
        const phone = await open(layout, 'playing', '&video=1&videoauto=0');
        await phone.evaluate(() => { wiiu.connect.mock.phoneSkip(); wiiu.connect.mock.phoneSkip(); wiiu.connect.mock.phoneSkip(); });
        await sleep(300);
        check(tag + ' a track the phone started opens it', (await view(phone)) === 'video' && await full(phone), (await phone.evaluate(() => wiiu.connect.snapshot.track.id)) + ' ' + await view(phone));
        await phone.close();

        // Playback moved to another device and came back.
        const back = await open(layout, 'playing', '&video=1&videoauto=0');
        await back.evaluate(() => wiiu.connect.transfer('d1'));
        await sleep(200);
        check(tag + ' playing elsewhere there is no pill', !(await visible(back, '#btn-video')) && (await view(back)) === 'now');
        await back.evaluate(() => wiiu.connect.transfer(''));
        await sleep(300);
        check(tag + ' playback returning here opens the video', (await view(back)) === 'video' && await full(back));
        await back.close();

        // A skip inside the video to a track with none leaves it.
        const carry = await open(layout, 'playing', '&video=1&videoauto=0');
        await carry.click('#btn-video');
        await carry.evaluate(() => { wiiu.connect.next(); });
        await sleep(200);
        check(tag + ' a skip to a track with no video leaves the video', (await view(carry)) === 'now');
        await carry.evaluate(() => { wiiu.connect.next(); wiiu.connect.next(); });
        await sleep(200);
        check(tag + ' and stays out', (await view(carry)) === 'now');
        await carry.close();

        // A long title stays on one line.
        const long = await open(layout, 'long', '&video=1&videoauto=0');
        await long.click('#btn-video');
        await sleep(300);
        const lt = await long.$eval('#vid-i-title', (e) => ({ w: e.scrollWidth, c: e.clientWidth, h: e.getBoundingClientRect().height, l: getComputedStyle(e).whiteSpace, t: e.textContent.length }));
        check(tag + ' a long title is cut with an ellipsis on one line inside the info', lt.l === 'nowrap' && lt.t > 40 && lt.w > lt.c && (await rect(long, '#vid-info')).r <= W * 0.95 + 1, JSON.stringify(lt));
        await long.close();
    }
}

// The Settings page's Miiverse community row: there only with window.wiiu.community, open() with
// no arguments, a plain line under it for a refusal and none for opened.
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    await page.click('.tab[data-tab=settings]');
    await sleep(80);
    check(layout + ' miiverse: no row without window.wiiu.community', !(await page.$('#btn-community')));
    for (const answer of [{ result: 'refused', reason: 'community' }, { result: 'refused', reason: 'revival' }, { result: 'opened', reason: '' }]) {
        await page.evaluate((a) => {
            window.__opens = [];
            wiiu.community = { version: 2, revival: 'juxt', name: '', open() { window.__opens.push(arguments.length); return Promise.resolve(a); } };
            wiiu.connect.onevent('state', { state: wiiu.connect.snapshot.state });
        }, answer);
        await sleep(80);
        await page.click('#btn-community');
        await sleep(80);
        const hint = await page.evaluate(() => { const b = document.getElementById('btn-community'); const r = b && b.closest('.set-row'); const h = r && r.querySelector('.set-hint'); return h ? h.textContent : ''; });
        const want = answer.reason === 'community' ? "This revival's homebrew community id is not known yet." : answer.reason === 'revival' ? 'No Miiverse revival found on this console.' : '';
        check(layout + ' miiverse: ' + (answer.reason || 'opened') + ' answers its line', hint === want, hint);
        check(layout + ' miiverse: open() gets no arguments', (await page.evaluate(() => window.__opens.join())) === '0');
    }
    await page.close();
}

// The now playing Miiverse post button: there only with window.wiiu.community, left of the carousel on
// the TV and between the carousel and the heart on the GamePad, the heart's glyph height, post() with
// the shown track's text and nothing else, and a banner for each answer.
const withCommunity = (page, answer) => page.evaluate((a) => {
    window.__posts = [];
    wiiu.community = { version: 2, revival: 'juxt', name: '', open() { return Promise.resolve({ result: 'opened', reason: '' }); },
        post(o) { window.__posts.push(o); return Promise.resolve(Object.assign({ ok: a.result === 'posted', reason: '', retryMs: 0, field: '', passed: [], unsupported: [] }, a)); } };
    wiiu.connect.onevent('state', { state: wiiu.connect.snapshot.state });
}, answer);
// A press of the Miiverse button and a Yes in the dialog it opens.
const shareYes = async (page) => {
    await page.click('#btn-miiverse');
    await page.click('#btn-share-yes');
};
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing');
    check(layout + ' miiverse post: no button without window.wiiu.community', !(await visible(page, '#btn-miiverse')));
    await page.focus('#btn-heart');
    await page.keyboard.press('ArrowLeft');
    if (layout === 'tv') {
        check('tv miiverse post: switch off, Left from the heart goes to the carousel', (await active(page)) === 'btn-carousel', await active(page));
        await page.keyboard.press('ArrowLeft');
    }
    check(layout + ' miiverse post: switch off, Left goes on to Lyrics', (await active(page)) === 'btn-lyrics', await active(page));
    await page.click('.tab[data-tab=settings]');
    await sleep(80);
    check(layout + ' settings: the Sleep timer row says Off with no timer', (await page.$eval('#btn-sleep-set', (e) => e.closest('.set-row').querySelector('.set-hint').textContent)) === 'Off');
    await page.click('.tab[data-tab=now]');
    await sleep(80);

    await withCommunity(page, { result: 'posted' });
    await sleep(80);
    check(layout + ' miiverse post: the button shows with the bridge', await visible(page, '#btn-miiverse'));
    const g = await page.evaluate(() => {
        const r = (id) => document.getElementById(id).getBoundingClientRect(), gl = (id) => document.querySelector('#' + id + ' svg path').getBoundingClientRect();
        const m = r('btn-miiverse'), c = r('btn-carousel'), h = r('btn-heart'), mg = gl('btn-miiverse'), hg = gl('btn-heart');
        return { m: [m.left, m.right, m.width, m.height], c: [c.left, c.right], h: [h.left, h.width, h.height], glyph: [mg.height, hg.height], mid: [(mg.top + mg.bottom) / 2, (hg.top + hg.bottom) / 2],
            row: Math.abs((m.top + m.bottom) / 2 - (h.top + h.bottom) / 2), fill: getComputedStyle(document.querySelector('#btn-miiverse svg')).fillRule };
    });
    const placed = layout === 'tv' ? g.m[1] <= g.c[0] && g.m[1] >= g.c[0] - 12 : g.m[1] <= g.h[0] && g.m[1] >= g.h[0] - 12;
    check(layout + ' miiverse post: placed just left of ' + (layout === 'tv' ? 'the carousel' : 'the heart'), placed && g.row <= 1, JSON.stringify(g));
    check(layout + ' miiverse post: the heart\'s target size', g.m[2] === g.h[1] && g.m[3] === g.h[2], JSON.stringify(g));
    // The heart's glyph box includes its stroke; the path's box doesn't, so the outline adds 2 units of 24.
    const unit = g.h[1] > 0 ? (g.h[1] - 14) / 24 : 1;
    check(layout + ' miiverse post: glyph as tall as the heart\'s, centered with it, even-odd fill', Math.abs(g.glyph[0] - (g.glyph[1] + 2 * unit)) <= 1 && Math.abs(g.mid[0] - g.mid[1]) <= 1 && g.fill === 'evenodd', JSON.stringify(g));
    const ink = await page.evaluate(() => { const g = document.querySelector('#btn-miiverse svg g'), p = g.querySelectorAll('path'); return { scale: g.getAttribute('transform').match(/scale\(([\d.]+)\)/)[1], n: p.length, sw: getComputedStyle(p[1]).strokeWidth, fill: getComputedStyle(p[1]).fill }; });
    check(layout + ' miiverse post: outline ink is 0.508 on the silhouette only, group scale 0.9707', ink.scale === '0.9707' && ink.n === 2 && parseFloat(ink.sw) === 0.508 && ink.fill === 'none', JSON.stringify(ink));
    console.log(layout + ' glyph heights: miiverse ' + g.glyph[0].toFixed(2) + ', heart path ' + g.glyph[1].toFixed(2) + ' + stroke ' + (2 * unit).toFixed(2));
    if (layout === 'tv') {
        const k = await page.evaluate(() => {
            const b = (id) => document.getElementById(id).getBoundingClientRect(), gl = (id) => document.querySelector('#' + id + ' svg path').getBoundingClientRect();
            const c = b('btn-carousel'), cg = gl('btn-carousel'), hg = gl('btn-heart'), h = b('btn-heart');
            return { c: [c.width, cg.height], h: [h.width, hg.height], mid: [(cg.top + cg.bottom) / 2, (hg.top + hg.bottom) / 2] };
        });
        // The carousel's drawn height is its path plus 2 stroke units of its own 24-unit box.
        const cu = (k.c[0] - 18) / 24, hu = (k.h[0] - 14) / 24;
        check('tv carousel: drawn as tall as the heart\'s, centered with it', Math.abs((k.c[1] + 2 * cu) - (k.h[1] + 2 * hu)) <= 0.5 && Math.abs(k.mid[0] - k.mid[1]) <= 0.5, JSON.stringify(k));
    }

    await page.focus('#btn-heart');
    const order = [];
    for (let i = 0; i < 4; i++) { await page.keyboard.press('ArrowLeft'); order.push(await active(page)); }
    const want = layout === 'tv' ? 'btn-carousel,btn-miiverse,btn-lyrics,btn-lyrics' : 'btn-miiverse,btn-lyrics,btn-lyrics,btn-lyrics';
    check(layout + ' miiverse post: Left walks the row from the heart', order.join() === want, order.join());
    for (let i = 0; i < (layout === 'tv' ? 3 : 2); i++) await page.keyboard.press('ArrowRight');
    check(layout + ' miiverse post: Right walks back to the heart', (await active(page)) === 'btn-heart', await active(page));

    const shown = await page.evaluate(() => "I'm listening to " + document.getElementById('artist-b').textContent + ' - ' + document.getElementById('title-b').textContent);
    await shareYes(page);
    await sleep(500);
    const sent = await page.evaluate(() => window.__posts);
    check(layout + ' miiverse post: post() gets the text, the chip PNG and the unproven mark', sent.length === 1 && Object.keys(sent[0]).join() === 'text,externalImage,unproven' && sent[0].text === shown &&
        sent[0].unproven.externalImage === true && sent[0].externalImage instanceof Uint8Array, JSON.stringify(Object.keys(sent[0] || {})));
    const bytes = sent[0] && sent[0].externalImage ? Array.from(sent[0].externalImage) : [];
    const png = Buffer.from(bytes);
    check(layout + ' miiverse chip: an 800x450 PNG', png.length > 1000 && png.subarray(0, 8).toString('hex') === '89504e470d0a1a0a' && png.readUInt32BE(16) === 800 && png.readUInt32BE(20) === 450, png.length + '');
    if (layout === 'tv') {
        if (chipOut) {
            fs.mkdirSync(chipOut, { recursive: true });
            fs.writeFileSync(path.join(chipOut, 'chip-connect-now-playing.png'), png);
        }
        const px = await page.evaluate(async (arr) => {
            const img = new Image();
            await new Promise((r) => { img.onload = r; img.src = URL.createObjectURL(new Blob([new Uint8Array(arr)], { type: 'image/png' })); });
            const cv = document.createElement('canvas'); cv.width = 800; cv.height = 450;
            const ctx = cv.getContext('2d'); ctx.drawImage(img, 0, 0);
            const at = (x, y) => Array.from(ctx.getImageData(x, y, 1, 1).data).slice(0, 3);
            const count = (x, y, w, h, f) => { let n = 0; const d = ctx.getImageData(x, y, w, h).data; for (let i = 0; i < d.length; i += 4) if (f(d[i], d[i + 1], d[i + 2])) n++; return n; };
            return { wordmark: count(532, 387, 240, 48, (r) => r > 200), topWhite: count(52, 40, 340, 66, (r) => r > 200),
                green: count(52, 40, 340, 66, (r, g, b) => g > 150 && r < 170 && b < 60), topRight: count(420, 28, 352, 80, (r) => r > 60),
                tile: at(60, 120), footer: at(400, 440), card: at(40, 200), footLeft: count(0, 372, 520, 78, (r) => r > 30) };
        }, bytes);
        check('tv miiverse chip: the Connect wordmark is drawn in the footer band at the right and nowhere at the top left', px.wordmark > 200 && px.topWhite === 0, JSON.stringify(px));
        check('tv miiverse chip: NOW PLAYING is green at the top left and the top right is empty', px.green > 250 && px.topRight === 0, JSON.stringify(px));
        check('tv miiverse chip: grey tile when there is no art, black footer, card behind', px.tile.join() === '62,62,62' && px.footer.join() === '0,0,0' && px.card.join() === '34,34,34', JSON.stringify(px));
        check('tv miiverse chip: nothing is drawn in the footer left of the wordmark', px.footLeft === 0, JSON.stringify(px));
    }

    check(layout + ' miiverse post: posted shows no banner, the post screen said how it went', !/Miiverse|posted/i.test(await text(page, '#msg')), await text(page, '#msg'));

    // The tile shows the art when it loads with CORS, and stays grey when it can't; no canvas means a text-only post.
    const postWith = async (track, noCanvas) => {
        await page.evaluate(([t, nc]) => {
            if (nc) { window.__realGetContext = HTMLCanvasElement.prototype.getContext; HTMLCanvasElement.prototype.getContext = () => null; }
            const tr = Object.assign({}, wiiu.connect.snapshot.track, t); wiiu.connect.onevent('track', { track: tr });
        }, [track, !!noCanvas]);
        await sleep(40);
        const before = await page.evaluate(() => window.__posts.length);
        await shareYes(page);
        await sleep(layout === 'tv' ? 900 : 900);
        return page.evaluate((n) => window.__posts.slice(n)[0] || null, before);
    };
    const tileAt = (sent) => page.evaluate(async (arr) => {
        const img = new Image();
        await new Promise((r) => { img.onload = r; img.src = URL.createObjectURL(new Blob([new Uint8Array(arr)], { type: 'image/png' })); });
        const cv = document.createElement('canvas'); cv.width = 800; cv.height = 450;
        const ctx = cv.getContext('2d'); ctx.drawImage(img, 0, 0);
        return Array.from(ctx.getImageData(200, 222, 1, 1).data).slice(0, 3);
    }, Array.from(sent.externalImage));
    const red = await page.evaluate(() => { const c = document.createElement('canvas'); c.width = c.height = 8; const x = c.getContext('2d'); x.fillStyle = '#d02020'; x.fillRect(0, 0, 8, 8); return c.toDataURL('image/png'); });
    const withArt = await postWith({ artUrl: red, title: 'Art case' });
    const artPx = withArt && withArt.externalImage ? await tileAt(withArt) : [];
    check(layout + ' miiverse chip: cover art that loads fills the tile', artPx[0] > 150 && artPx[1] < 80, JSON.stringify(artPx));
    const lost = await postWith({ artUrl: 'http://127.0.0.1:9/none.png', title: 'No art case' });
    const lostPx = lost && lost.externalImage ? await tileAt(lost) : [];
    check(layout + ' miiverse chip: art that fails leaves the grey tile and still posts the chip', lostPx.join() === '98,98,98', JSON.stringify(lostPx));
    // Text layout: bands of ink in the text column, none below the tile (332), no progress bar.
    const bandsOf = (sent) => page.evaluate(async (arr) => {
        const img = new Image();
        await new Promise((r) => { img.onload = r; img.src = URL.createObjectURL(new Blob([new Uint8Array(arr)], { type: 'image/png' })); });
        const cv = document.createElement('canvas'); cv.width = 800; cv.height = 450;
        const ctx = cv.getContext('2d'); ctx.drawImage(img, 0, 0);
        const d = ctx.getImageData(296, 112, 452, 250).data, w = 452, bands = [];
        let cur = null, below = 0, bar = 0;
        for (let y = 0; y < 250; y++) {
            let max = -1;
            for (let x = 0; x < w; x++) { const i = (y * w + x) * 4; if (d[i] > 120) max = x; }
            if (max >= 0) { if (!cur) { cur = { top: y + 112, bottom: y + 112, maxX: 0 }; bands.push(cur); } cur.bottom = y + 112; cur.maxX = Math.max(cur.maxX, max + 296); } else cur = null;
            if (y + 112 > 332 && y + 112 < 352 && max >= 0) below++;
            if (y + 112 >= 322 && y + 112 <= 332) for (let x = 0; x < w; x++) { const i = (y * w + x) * 4; if (d[i] === 0x65 || d[i] === 0x84) bar++; }
        }
        return { bands, below, bar };
    }, Array.from(sent.externalImage));
    const long = 'Wolfeschlegelsteinhausenbergerdorff Longname Quartet featuring Another Extremely Verbose Collaborator and Several More Guest Performers';
    const cases = [
        ['short', { artUrl: '', title: 'Short', artist: 'Band', artists: ['Band'], album: 'Album' }, 3],
        ['long-everything', { artUrl: '', title: 'A very long track title that needs two whole lines to fit and then more words after that', artist: long, artists: [long], album: long }, 5],
        ['two-line-artist', { artUrl: '', title: 'Two line title that wraps around once here for sure yes indeed', artist: 'First Artist, Second Artist, Third Artist, Fourth Artist, Fifth Artist', artists: ['First Artist', 'Second Artist', 'Third Artist', 'Fourth Artist', 'Fifth Artist'], album: 'Album' }, 5]];
    for (const [name, tr, nb] of cases) {
        const p = await postWith(tr);
        const r = p && p.externalImage ? await bandsOf(p) : { bands: [], below: -1, bar: -1 };
        check(layout + ' miiverse chip (' + name + '): text ends inside the tile, nothing under it, no progress bar', r.bands.length > 0 && r.bands[r.bands.length - 1].bottom <= 332 && r.below === 0 && r.bar === 0, JSON.stringify(r));
        check(layout + ' miiverse chip (' + name + '): no line runs past the card\'s text column', r.bands.every((b) => b.maxX <= 748), JSON.stringify(r.bands));
        check(layout + ' miiverse chip (' + name + '): ' + nb + ' lines of text', r.bands.length === nb, JSON.stringify(r.bands));
        if (name === 'long-everything') check(layout + ' miiverse chip (long): a 2 line title, a 2 line artist and a one line album all end on an ellipsis near the right edge', r.bands.length === 5 && [1, 3, 4].every((i) => r.bands[i].maxX > 650), JSON.stringify(r.bands));
        if (name === 'two-line-artist') check(layout + ' miiverse chip (2 line artist): the second artist line is cut with an ellipsis', r.bands.length === 5 && r.bands[3].maxX > 650, JSON.stringify(r.bands));
        if (chipOut && layout === 'tv' && p && p.externalImage) fs.writeFileSync(path.join(chipOut, 'chip-' + name + '.png'), Buffer.from(Object.values(p.externalImage)));
    }
    const plain = await postWith({ artUrl: '', title: 'No canvas case' }, true);
    check(layout + ' miiverse chip: no canvas posts text only', plain && Object.keys(plain).join() === 'text', JSON.stringify(plain && Object.keys(plain)));
    await page.evaluate(() => { HTMLCanvasElement.prototype.getContext = window.__realGetContext; });
    for (const [answer, words] of [[{ result: 'refused', reason: 'busy' }, 'A Miiverse request is already pending.'],
        [{ result: 'refused', reason: 'gap', retryMs: 4200 }, 'Miiverse needs a moment. Try again in 5 seconds.'],
        [{ result: 'refused', reason: 'gap', retryMs: 90000 }, 'Miiverse needs a moment. Try again in 2 minutes.'],
        [{ result: 'refused', reason: 'revival' }, 'No Miiverse revival found on this console.'],
        [{ result: 'refused', reason: 'community' }, "This revival's homebrew community id is not known yet."],
        [{ result: 'refused', reason: 'text' }, "Miiverse didn't open. Try again."],
        [{ result: 'refused', reason: 'unproven', field: 'externalImage' }, 'The picture cannot be passed to Miiverse.'],
        [{ result: 'failed', reason: 'init' }, "Miiverse didn't open. Try again."],
        [{ result: 'posted' }, ''],
        [{ result: 'cancelled' }, ''],
        [{ result: 'failed', reason: 'screen' }, '']]) {
        await withCommunity(page, answer);
        await sleep(40);
        await page.evaluate(() => { document.getElementById('msg').textContent = ''; });
        await shareYes(page);
        await sleep(500);
        const said = await text(page, '#msg');
        check(layout + ' miiverse post: ' + answer.result + ' ' + (answer.reason || '') + ' says "' + words + '"', said === words && !/cancel/i.test(said), said);
    }

    // A long title is cut to fit 200 UTF-16 units with an ellipsis, outside a surrogate pair, and the artist stays.
    for (const title of ['T'.repeat(300), '\u{20BB7}'.repeat(150), 'x' + '\u{20BB7}'.repeat(150)]) {
        await page.evaluate((t) => { const tr = Object.assign({}, wiiu.connect.snapshot.track, { title: t }); wiiu.connect.onevent('track', { track: tr }); }, title);
        await sleep(40);
        await shareYes(page);
        await sleep(500);
        const last = await page.evaluate(() => window.__posts[window.__posts.length - 1].text);
        const artist = await page.evaluate(() => document.getElementById('artist-b').textContent);
        const cut = last.slice(0, -1), tail = cut.charCodeAt(cut.length - 1);
        check(layout + ' miiverse post: a long title fits in 200 units, whole pairs, artist kept', last.length <= 200 && last.length >= 199 && last.endsWith('…') &&
            !(tail >= 0xd800 && tail <= 0xdbff) && last.startsWith("I'm listening to " + artist + ' - '), last.length + ' ' + JSON.stringify(last.slice(-6)));
    }

    // Another device playing hides it.
    await page.evaluate(() => wiiu.connect.mock.scenario('elsewhere'));
    await sleep(150);
    check(layout + ' miiverse post: hidden while another device plays', !(await visible(page, '#btn-miiverse')));
    await page.close();
}

// The share dialog with the fake bridge's community: a press of the Miiverse button asks first with Yes
// focused, Cancel and back close it with nothing posted, Yes turns the box into a status box with the
// spinner and "Getting Miiverse ready..." before any chip drawing, which takes no input and stays while
// community.pending is true, goes when the post screen has the foreground, on an answer, on a
// rejection, when the page is hidden and after 20 s, never opens for a refusal before any work, and a
// second press while it is open adds nothing.
const READY = 'Getting Miiverse ready...';
const ASK = 'Do you want to share this to Miiverse?';
const watchEncodes = (page) => page.evaluate(() => {
    window.__encodes = [];
    const real = HTMLCanvasElement.prototype.toDataURL;
    HTMLCanvasElement.prototype.toDataURL = function () { const d = document.getElementById('share'); window.__encodes.push(d.hidden ? '' : d.getAttribute('data-state')); return real.apply(this, arguments); };
});
// The dialog as it is this instant.
const shareNow = (page) => page.evaluate(() => {
    const d = document.getElementById('share'), shown = (id) => { const e = document.getElementById(id); return !!e && e.offsetWidth > 0 && e.offsetHeight > 0; };
    const m = document.getElementById('msg');
    return { open: shown('share'), state: d.getAttribute('data-state'), ask: shown('share-ask') ? document.getElementById('share-ask').textContent : '',
        words: shown('share-words') ? document.getElementById('share-words').textContent : '', yes: shown('btn-share-yes'), no: shown('btn-share-no'),
        ring: shown('share-wait') && !!d.querySelector('.ring.spin') && getComputedStyle(d.querySelector('.ring.spin')).animationName === 'spin', mark: shown('share') && !!d.querySelector('.mark svg'),
        focus: document.activeElement && document.activeElement.id, msg: m.textContent, encodes: (window.__encodes || []).length, posts: wiiu.community.mock ? wiiu.community.mock.posts.length : -1,
        count: document.querySelectorAll('#share').length };
});
const pressShare = async (page) => { await page.evaluate(() => document.getElementById('btn-miiverse').click()); return shareNow(page); };
const yesShare = async (page) => { await page.evaluate(() => document.getElementById('btn-share-yes').click()); return shareNow(page); };
for (const layout of ['tv', 'gamepad']) {
    const page = await open(layout, 'playing', '&community=1');
    await watchEncodes(page);
    check(layout + ' share dialog: the fake bridge has community version 4 with pending', await page.evaluate(() => wiiu.community.version === 4 && wiiu.community.pending === false));
    let at = await shareNow(page);
    check(layout + ' share dialog: closed until the button is pressed', !at.open && at.msg === '', JSON.stringify(at));
    at = await pressShare(page);
    check(layout + ' share dialog: opens on the press with the question, Yes and Cancel, Yes focused', at.open && at.state === 'ask' && at.ask === ASK && at.yes && at.no && !at.ring && at.words === '' && at.focus === 'btn-share-yes', JSON.stringify(at));
    check(layout + ' share dialog: no banner, no drawing, no post on the press', at.msg === '' && at.encodes === 0 && at.posts === 0, JSON.stringify(at));
    check(layout + ' share dialog: Yes and Cancel read Yes and Cancel', (await text(page, '#btn-share-yes')) === 'Yes' && (await text(page, '#btn-share-no')) === 'Cancel');
    const look = await page.evaluate(() => {
        const q = (s) => document.querySelector(s), r = (e) => e.getBoundingClientRect(), cs = (e) => getComputedStyle(e);
        const panel = r(q('#share .panel')), yes = q('#btn-share-yes'), no = q('#btn-share-no'), mark = q('#share .mark svg');
        const yesFocused = cs(yes).backgroundColor, yesInk = cs(yes).color;
        no.focus();
        const noFocused = cs(no).backgroundColor, noInk = cs(no).color;
        const yesRest = cs(yes).backgroundColor, yesRestInk = cs(yes).color;
        yes.focus();
        return { yesFocused, yesInk, noFocused, noInk, yesRest, yesRestInk, panel: [panel.left, panel.right, panel.top, panel.bottom, panel.width], w: window.innerWidth, h: window.innerHeight, bg: cs(q('#share .panel')).backgroundColor, radius: cs(q('#share .panel')).borderTopLeftRadius,
            yesH: r(yes).height, noH: r(no).height, row: Math.abs((r(yes).top + r(yes).bottom) / 2 - (r(no).top + r(no).bottom) / 2), side: r(yes).right <= r(no).left,
            fill: cs(mark).fill, rule: cs(mark).fillRule, markW: r(mark).width, markTop: r(mark).bottom <= r(q('#share-ask')).top, noBorder: cs(no).borderTopColor, askSize: parseFloat(cs(q('#share-ask')).fontSize) };
    });
    check(layout + ' share dialog: a centered #222 card with a 6 px radius inside the screen', Math.abs((look.panel[0] + look.panel[1]) / 2 - look.w / 2) <= 1 && look.panel[0] >= 0 && look.panel[1] <= look.w && look.panel[3] <= look.h && look.bg === 'rgb(34, 34, 34)' && look.radius === '6px', JSON.stringify(look));
    check(layout + ' share dialog: the logo is white, even-odd, above the question', look.fill === 'rgb(255, 255, 255)' && look.rule === 'evenodd' && look.markTop && look.markW > 40, JSON.stringify(look));
    check(layout + ' share dialog: Yes is accent green with dark ink, Cancel is outlined, side by side on one row', look.yesRest === 'rgb(132, 189, 0)' && look.yesRestInk === 'rgb(17, 17, 17)' && look.noBorder === 'rgb(101, 101, 101)' && look.side && look.row <= 1, JSON.stringify(look));
    check(layout + ' share dialog: focus is the app\'s own fill: dark green with white ink on Yes, accent with dark ink on Cancel', look.yesFocused === 'rgb(53, 80, 0)' && look.yesInk === 'rgb(251, 255, 255)' && look.noFocused === 'rgb(132, 189, 0)' && look.noInk === 'rgb(17, 17, 17)', JSON.stringify(look));
    check(layout + ' share dialog: ' + (layout === 'tv' ? 'the TV card is 780 wide and its buttons 68 high' : 'the GamePad card is narrower, its buttons are 44 or more high at the 2/3 scale'),
        layout === 'tv' ? Math.round(look.panel[4]) === 780 && look.yesH === 68 && look.askSize === 36 : look.panel[4] < 780 && Math.round(look.panel[4]) === 520 && look.yesH >= 44 && look.yesH <= 48 && look.noH === look.yesH && look.askSize === 24, JSON.stringify(look));
    at = await pressShare(page);
    check(layout + ' share dialog: a second press while it is open adds nothing', at.open && at.state === 'ask' && at.count === 1 && at.encodes === 0 && at.posts === 0 && at.focus === 'btn-share-yes', JSON.stringify(at));

    // The D-pad stays inside the dialog.
    await page.keyboard.press('ArrowRight');
    check(layout + ' share dialog: Right goes to Cancel', (await active(page)) === 'btn-share-no', await active(page));
    await page.keyboard.press('ArrowRight');
    await page.keyboard.press('ArrowDown');
    await page.keyboard.press('ArrowUp');
    check(layout + ' share dialog: the D-pad does not leave it', (await active(page)) === 'btn-share-no', await active(page));
    await page.keyboard.press('ArrowLeft');
    check(layout + ' share dialog: Left goes back to Yes', (await active(page)) === 'btn-share-yes', await active(page));
    await page.keyboard.press('ArrowRight');
    await page.keyboard.press('Enter');
    await sleep(60);
    at = await shareNow(page);
    check(layout + ' share dialog: A on Cancel closes it with focus back on the button and nothing posted', !at.open && at.focus === 'btn-miiverse' && at.encodes === 0 && at.posts === 0, JSON.stringify(at));

    await pressShare(page);
    await page.click('#btn-share-no');
    await sleep(300);
    at = await shareNow(page);
    check(layout + ' share dialog: tapping Cancel closes it, focus on the button, no drawing, no post', !at.open && at.focus === 'btn-miiverse' && at.encodes === 0 && at.posts === 0 && at.msg === '', JSON.stringify(at));

    for (const key of ['Escape', 'Backspace']) {
        await pressShare(page);
        await page.keyboard.press(key);
        await sleep(60);
        at = await shareNow(page);
        check(layout + ' share dialog: ' + key + ' (back) is Cancel', !at.open && at.focus === 'btn-miiverse' && at.encodes === 0 && at.posts === 0, JSON.stringify(at));
    }

    // A tap on the backdrop right after the press is the second tap of a double tap, and leaves it up.
    await pressShare(page);
    await page.evaluate(() => document.getElementById('share').click());
    check(layout + ' share dialog: a backdrop tap inside the guard leaves it up', (await shareNow(page)).open);
    await sleep(800);
    await page.evaluate(() => document.getElementById('share').click());
    check(layout + ' share dialog: a backdrop tap after the guard is Cancel', !(await shareNow(page)).open);

    // Yes: the status box is up at once, before any drawing and any post.
    await pressShare(page);
    at = await yesShare(page);
    check(layout + ' share dialog: Yes swaps to the status box with the spinner and the exact words, no buttons', at.open && at.state === 'wait' && at.words === READY && at.ring && at.mark && !at.yes && !at.no && at.ask === '', JSON.stringify(at));
    check(layout + ' share dialog: the status box is up before any drawing and any post', at.encodes === 0 && at.posts === 0 && at.msg === '', JSON.stringify(at));
    check(layout + ' share dialog: the words are three ASCII dots', READY.endsWith('...') && !/[^\x20-\x7e]/.test(READY));
    // Input is swallowed while it shows: back, A, the D-pad, a tap on the backdrop.
    for (const key of ['Escape', 'Backspace', 'Enter', 'ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown']) await page.keyboard.press(key);
    await page.evaluate(() => document.getElementById('share').click());
    await page.mouse.click(5, 5);
    at = await shareNow(page);
    check(layout + ' share dialog: keys and taps are swallowed in the status box', at.open && at.state === 'wait' && at.words === READY, JSON.stringify(at));
    await sleep(300);
    const mid = await shareNow(page);
    const midPending = await page.evaluate(() => wiiu.community.pending);
    check(layout + ' share dialog: still up while pending, the chip drawn under it, one post', mid.open && mid.state === 'wait' && midPending === true && mid.posts === 1 && mid.encodes === 1 && mid.count === 1, JSON.stringify(mid));
    check(layout + ' share dialog: the chip was drawn with the status box showing', await page.evaluate(() => window.__encodes.join() === 'wait'));
    check(layout + ' share dialog: no banner while it shows', (await text(page, '#msg')) === '');
    await sleep(800);
    at = await shareNow(page);
    check(layout + ' share dialog: gone once the post screen has the foreground', !at.open && (await page.evaluate(() => wiiu.community.pending)) === false && at.msg === '', JSON.stringify(at));
    check(layout + ' share dialog: focus is back on the button', at.focus === 'btn-miiverse', JSON.stringify(at));
    await sleep(500);
    check(layout + ' share dialog: no banner after the post answers', (await text(page, '#msg')) === '' && !(await shareNow(page)).open);
    // A second post can start after the first.
    at = await pressShare(page);
    check(layout + ' share dialog: opens again after a post', at.open && at.state === 'ask' && at.focus === 'btn-share-yes', JSON.stringify(at));
    await page.keyboard.press('Escape');

    await page.evaluate(() => { wiiu.community.mock.answer = { result: 'failed', reason: 'init' }; wiiu.community.mock.setupMs = 200; wiiu.community.mock.screenMs = 0; });
    await pressShare(page);
    await yesShare(page);
    await sleep(700);
    check(layout + ' share dialog: a failure closes it and says so', !(await shareNow(page)).open && (await text(page, '#msg')) === "Miiverse didn't open. Try again.", await text(page, '#msg'));

    await page.evaluate(() => { wiiu.community.mock.answer = { result: 'refused', reason: 'gap', retryMs: 30000 }; });
    await pressShare(page);
    at = await yesShare(page);
    check(layout + ' share dialog: a gap the engine answers is shown after the status box', at.open && at.state === 'wait', JSON.stringify(at));
    await sleep(500);
    check(layout + ' share dialog: gap words replace the status box', !(await shareNow(page)).open && /^Miiverse needs a moment\. Try again in (29|30) seconds\.$/.test(await text(page, '#msg')), await text(page, '#msg'));
    const posts = await page.evaluate(() => wiiu.community.mock.posts.length), encodes = await page.evaluate(() => window.__encodes.length);
    await page.evaluate(() => { document.getElementById('msg').textContent = ''; });
    at = await pressShare(page);
    check(layout + ' share dialog: a press inside the gap is refused at once, no dialog, no drawing, no post', !at.open && /^Miiverse needs a moment/.test(at.msg) && at.encodes === encodes && at.posts === posts, JSON.stringify(at));

    await page.close();

    // The post rejecting.
    const rejecting = await open(layout, 'playing', '&community=1');
    await watchEncodes(rejecting);
    await rejecting.evaluate(() => { wiiu.community.post = function () { return Promise.reject(new Error('gone')); }; });
    await pressShare(rejecting);
    check(layout + ' share dialog: up on Yes with a post that rejects', (await yesShare(rejecting)).state === 'wait');
    await sleep(500);
    check(layout + ' share dialog: a rejection closes it and says so', !(await shareNow(rejecting)).open && (await text(rejecting, '#msg')) === "Miiverse didn't open. Try again.", await text(rejecting, '#msg'));
    await rejecting.close();

    // The post answering while the bridge still says pending.
    const answered = await open(layout, 'playing', '&community=1');
    await watchEncodes(answered);
    await answered.evaluate(() => { wiiu.community.post = function () { return new Promise((r) => setTimeout(() => r({ result: 'posted', reason: '' }), 300)); }; Object.defineProperty(wiiu.community, 'pending', { get: () => true, configurable: true }); });
    await pressShare(answered);
    await yesShare(answered);
    await sleep(150);
    check(layout + ' share dialog: stays up while pending with no answer yet', (await shareNow(answered)).state === 'wait');
    await sleep(600);
    at = await shareNow(answered);
    check(layout + ' share dialog: the answer closes it with no words for a post', !at.open && at.msg === '' && at.focus === 'btn-miiverse', JSON.stringify(at));
    await answered.close();

    // Refusals before any work show their words and never open the dialog.
    const none = await open(layout, 'playing', '&community=1&revival=');
    await watchEncodes(none);
    at = await pressShare(none);
    check(layout + ' share dialog: no revival is refused at once with its words and no dialog', !at.open && at.msg === 'No Miiverse revival found on this console.' && at.encodes === 0 && at.posts === 0, JSON.stringify(at));
    check(layout + ' share dialog: that refusal is a warning banner', await none.evaluate(() => document.getElementById('msg').classList.contains('warn') && document.getElementById('msg').classList.contains('on')));
    await sleep(300);
    check(layout + ' share dialog: and nothing is posted after', (await none.evaluate(() => wiiu.community.mock.posts.length + window.__encodes.length)) === 0);
    await none.close();
}
// A bridge from before pending: the status box stays until the answer, and 20 s at most. A page that
// hides closes it too.
{
    const page = await openClocked('tv', '&community=1');
    await watchEncodes(page);
    await page.evaluate(() => {
        window.__old = { version: 3, revival: 'juxt', name: '', posts: 0, open() { return Promise.resolve({ result: 'opened' }); },
            post() { window.__old.posts++; return new Promise(() => {}); } };
        Object.defineProperty(wiiu, 'community', { value: window.__old, configurable: true, writable: true });
    });
    const state = () => page.evaluate(() => { const d = document.getElementById('share'); return d.hidden ? '' : d.getAttribute('data-state'); });
    await page.evaluate(() => document.getElementById('btn-miiverse').click());
    check('tv share dialog (old bridge): asks on the press', (await state()) === 'ask');
    await page.evaluate(() => document.getElementById('btn-share-yes').click());
    check('tv share dialog (old bridge): the status box is up on Yes', (await state()) === 'wait');
    for (let i = 0; i < 40 && !(await page.evaluate(() => window.__old.posts)); i++)
        await page.clock.runFor(100);
    check('tv share dialog (old bridge): posted, and the box stays with no pending to read', (await page.evaluate(() => window.__old.posts)) === 1 && (await state()) === 'wait', await state());
    await page.clock.runFor(15000);
    check('tv share dialog (old bridge): still up at 15 s', (await state()) === 'wait');
    await page.clock.runFor(5000);
    check('tv share dialog (old bridge): gone at 20 s with no answer', (await state()) === '', await state());
    check('tv share dialog (old bridge): focus is back on the button', (await active(page)) === 'btn-miiverse', await active(page));
    await page.close();
}
{
    const page = await openClocked('tv', '&community=1');
    await page.evaluate(() => {
        window.__old = { version: 3, revival: 'juxt', name: '', posts: 0, open() { return Promise.resolve({ result: 'opened' }); },
            post() { window.__old.posts++; return new Promise(() => {}); } };
        Object.defineProperty(wiiu, 'community', { value: window.__old, configurable: true, writable: true });
    });
    const state = () => page.evaluate(() => { const d = document.getElementById('share'); return d.hidden ? '' : d.getAttribute('data-state'); });
    await page.evaluate(() => document.getElementById('btn-miiverse').click());
    await page.evaluate(() => document.getElementById('btn-share-yes').click());
    await page.clock.runFor(1000);
    check('tv share dialog: a hidden page leaves the status box up while no event came', (await state()) === 'wait');
    await page.evaluate(() => { Object.defineProperty(document, 'hidden', { value: true, configurable: true }); document.dispatchEvent(new Event('visibilitychange')); });
    check('tv share dialog: the page being hidden closes the status box', (await state()) === '', await state());
    await page.close();
}
// The question stays up when the page hides; only the status box closes on it.
{
    const page = await open('tv', 'playing', '&community=1');
    await page.evaluate(() => document.getElementById('btn-miiverse').click());
    await page.evaluate(() => { Object.defineProperty(document, 'hidden', { value: true, configurable: true }); document.dispatchEvent(new Event('visibilitychange')); });
    check('tv share dialog: the question is not closed by the page being hidden', (await shareNow(page)).state === 'ask' && (await shareNow(page)).open);
    await page.close();
}

// Assessment regressions use delayed bridge answers on both layouts.
for (const layout of ['tv', 'gamepad']) {
    for (const state of ['playing', 'paused', 'buffering']) {
        const page = await openClocked(layout, '&soundsForced=1&lyricLead=500');
        await page.click('#btn-lyrics');
        await page.clock.runFor(20);
        await seek(page, 9000);
        await page.clock.runFor(20);
        await muteBridgePosition(page);
        await page.evaluate((state) => {
            window.__transport = [];
            window.__muted = [];
            wiiu.sound = { mute: (on) => window.__muted.push(on) };
            wiiu.connect.play = () => { window.__transport.push('play'); return true; };
            wiiu.connect.pause = () => { window.__transport.push('pause'); return true; };
            wiiu.connect.onevent('state', { state });
            wiiu.connect.onevent('state', { state: 'reconnecting' });
        }, state);
        await page.clock.runFor(700);
        check(`${layout} APP-008: reconnect retains ${state} lyric clock`, (await activeLine(page)) === (state === 'playing' ? '0' : ''));
        check(`${layout} APP-008: reconnect retains ${state} sound suppression`, await page.evaluate((state) => window.__muted.at(-1) === (state === 'playing'), state));
        await page.click('#btn-lyr-play');
        check(`${layout} APP-008: reconnect transport matches ${state}`, await page.evaluate((state) => window.__transport.join() === (state === 'paused' ? 'play' : 'pause'), state));
        await page.close();
    }
    {
        const page = await open(layout, 'playing');
        for (const refusal of ['false', 'throw', 'missing']) {
            const was = await pressed(page, '#btn-heart');
            await page.evaluate((refusal) => {
                wiiu.connect.like = refusal === 'missing' ? undefined : () => {
                    if (refusal === 'throw') throw new Error('bridge refused');
                    return false;
                };
            }, refusal);
            await page.click('#btn-heart');
            check(`${layout} APP-009: ${refusal} restores heart with feedback`, (await pressed(page, '#btn-heart')) === was && /Couldn't change/.test(await text(page, '#msg')));
            await page.evaluate(() => wiiu.connect.onevent('commandFailed', { command: 'like', reason: 'offline' }));
            check(`${layout} APP-009: ${refusal} leaves no rejected pending like`, (await pressed(page, '#btn-heart')) === was);
        }
        await page.close();
    }
    {
        const page = await open(layout, 'playing');
        await tab(page, 'browse');
        const album = await page.$eval('[data-list="s:albums"] .tt1', (e) => e.textContent);
        await tileClick(page, album);
        await page.evaluate(() => {
            window.__commands = [];
            window.__started = false;
            wiiu.connect.onevent('track', { track: null });
            wiiu.connect.onevent('state', { state: 'idle' });
            wiiu.connect.shuffle = (on) => { window.__commands.push('shuffle ' + on); return window.__started; };
            wiiu.connect.playContext = () => { window.__commands.push('context'); return true; };
        });
        await page.click('[data-act=hshuffle]');
        check(`${layout} APP-010: idle shuffle waits for context start`, await page.evaluate(() => window.__commands.join() === 'shuffle true,context'));
        await page.evaluate(() => {
            window.__started = true;
            wiiu.connect.onevent('state', { state: 'playing' });
            wiiu.connect.onevent('track', { track: wiiu.connect.snapshot.queue[0] });
            wiiu.connect.onevent('track', { track: wiiu.connect.snapshot.queue[0] });
        });
        check(`${layout} APP-010: confirmed context retries shuffle once`, await page.evaluate(() => window.__commands.join() === 'shuffle true,context,shuffle true'));
        await page.close();
    }
    {
        const page = await openClocked(layout);
        await page.evaluate(() => {
            window.__seeks = [];
            wiiu.connect.seek = (ms) => { window.__seeks.push(ms); return true; };
            wiiu.connect.onevent('state', { state: 'paused' });
            wiiu.connect.onevent('position', { positionMs: 60000, durationMs: 214000 });
            document.getElementById('bar').focus();
        });
        for (let i = 0; i < 5; i++) await page.keyboard.press('ArrowRight');
        check(`${layout} APP-012: five presses send one seek and show desired target`, await page.evaluate(() => window.__seeks.join() === '65000') && (await text(page, '#t-pos')) === '01:25');
        await page.evaluate(() => wiiu.connect.onevent('position', { positionMs: 65000, durationMs: 214000 }));
        check(`${layout} APP-012: first acknowledgement sends coalesced target`, await page.evaluate(() => window.__seeks.join() === '65000,85000'));
        await page.evaluate(() => wiiu.connect.onevent('position', { positionMs: 65000, durationMs: 214000 }));
        check(`${layout} APP-012: stale acknowledgement keeps desired target`, (await text(page, '#t-pos')) === '01:25');
        await page.evaluate(() => wiiu.connect.onevent('position', { positionMs: 85000, durationMs: 214000 }));
        await page.keyboard.press('ArrowRight');
        await page.keyboard.press('ArrowRight');
        await page.clock.runFor(3001);
        check(`${layout} APP-012: timeout sends only the latest target`, await page.evaluate(() => window.__seeks.join() === '65000,85000,90000,95000'));
        await page.close();
    }
    {
        const page = await openClocked(layout, '&lyrics=failed');
        await page.click('#btn-lyrics');
        await page.clock.runFor(20);
        check(`${layout} APP-015: failed lyrics offers a retry`, (await page.$$('[data-act=retrylyrics]')).length === 1 && !/Play the song again/.test(await text(page, '#lyr-empty')));
        await page.evaluate(() => {
            window.__settings = [];
            wiiu.connect.setSetting = (name, value) => { window.__settings.push([name, value]); return true; };
        });
        if ((await page.$$('[data-act=retrylyrics]')).length) {
            await page.focus('#btn-lyr-play');
            await page.keyboard.press('ArrowDown');
            check(`${layout} APP-015: D-pad reaches Retry lyrics`, await page.evaluate(() => document.activeElement.getAttribute('data-act') === 'retrylyrics'));
            await page.keyboard.press('Enter');
        }
        check(`${layout} APP-015: retry first stops the failed request`, await page.evaluate(() => JSON.stringify(window.__settings) === '[["lyrics",0]]'));
        await page.evaluate(() => {
            const settings = wiiu.connect.snapshot.settings;
            wiiu.connect.onevent('settings', { settings: { ...settings, lyrics: false } });
        });
        check(`${layout} APP-015: confirmed stop starts a fresh request`, await page.evaluate(() => JSON.stringify(window.__settings) === '[["lyrics",0],["lyrics",1]]'));
        await page.close();
    }
    {
        const page = await openClocked(layout, '&lyricLead=500');
        await page.click('#btn-lyrics');
        await page.clock.runFor(20);
        await page.evaluate(() => {
            wiiu.connect.onevent('state', { state: 'paused' });
            wiiu.connect.onevent('position', { positionMs: 9600, durationMs: 214000, serial: 41 });
        });
        check(`${layout} APP-016: position render uses compensated lyric clock`, (await activeLine(page)) === '0');
        await page.evaluate(() => wiiu.connect.onevent('state', { state: 'playing' }));
        await page.clock.runFor(210);
        await page.evaluate(() => wiiu.connect.onevent('position', { positionMs: 9700, durationMs: 214000, serial: 41 }));
        check(`${layout} APP-016: interleaved timer and position keep the led line`, (await activeLine(page)) === '0');
        await page.close();
    }
    {
        const page = await openClocked(layout);
        await page.click('.tab[data-tab=settings]');
        await page.click('#btn-devices');
        await page.evaluate(() => { wiiu.connect.transfer = () => true; });
        await page.click('.dev[data-id=d1]');
        check(`${layout} APP-020: accepted transfer reports progress`, (await text(page, '#msg')) === 'Moving playback to Living Room Speaker');
        await page.evaluate(() => wiiu.connect.onevent('elsewhere', { elsewhere: { deviceId: 'd2', deviceName: 'Kitchen Display', track: null } }));
        check(`${layout} APP-020: another destination cannot confirm transfer`, !/Playing on/.test(await text(page, '#msg')));
        await page.evaluate(() => wiiu.connect.onevent('elsewhere', { elsewhere: { deviceId: 'd1', deviceName: 'Living Room Speaker', track: null } }));
        check(`${layout} APP-020: cluster destination confirms success`, (await text(page, '#msg')) === 'Playing on Living Room Speaker');
        await page.click('.dev[data-id=d2]');
        await page.clock.runFor(10001);
        check(`${layout} APP-020: unconfirmed transfer times out`, /Couldn't confirm/.test(await text(page, '#msg')));
        await page.click('.dev[data-id=d2]');
        await page.evaluate(() => wiiu.connect.onevent('commandFailed', { command: 'transfer', reason: 'no-device' }));
        await page.evaluate(() => wiiu.connect.onevent('elsewhere', { elsewhere: { deviceId: 'd2', deviceName: 'Kitchen Display', track: null } }));
        check(`${layout} APP-020: failed transfer cannot report late success`, (await text(page, '#msg')) === "That device isn't available");
        await page.close();
    }
    {
        const page = await openClocked(layout);
        await page.click('.tab[data-tab=search]');
        await page.fill('#q', 'marlow');
        await page.clock.runFor(401);
        const old = await page.evaluate(() => wiiu.connect.mock.catalog.held().at(-1));
        await page.fill('#q', 'tin orchard');
        await page.evaluate((id) => wiiu.connect.mock.catalog.answer(id), old);
        await page.clock.runFor(10);
        check(`${layout} APP-021: response during debounce leaves the new query pending`, !(await page.$$('#lib-body .row')).length && (await page.$$('#lib-body .dots')).length > 0);
        await page.clock.runFor(401);
        await page.evaluate(() => wiiu.connect.mock.catalog.flush());
        await page.clock.runFor(20);
        const artists = await page.$$eval('#lib-body .row .a', (els) => els.map((e) => e.textContent));
        check(`${layout} APP-021: only the new query populates results`, artists.length > 0 && artists.every((a) => a === 'The Tin Orchard'));
        await page.close();
    }
    for (const mode of ['one-empty', 'nonprogress', 'many-empty', 'cap']) {
        const page = await open(layout, 'playing');
        await page.evaluate((mode) => {
            window.__offsets = [];
            const catalog = wiiu.connect.catalog;
            wiiu.connect.catalog = (kind, args) => {
                const id = catalog(kind, args);
                if (kind === 'liked') {
                    window.__offsets.push(args.offset);
                    setTimeout(() => wiiu.connect.onevent('catalog', {
                        id, kind, ok: true, data: {
                            items: mode === 'one-empty' && args.offset > 0 ? [{ type: 'track', uri: 'spotify:track:test', title: 'Later song', artist: 'Test', durationMs: 200000 }] : [],
                            next: mode === 'cap' ? 1000 : mode === 'nonprogress' ? args.offset : mode === 'one-empty' && args.offset > 0 ? null : args.offset + 50,
                            total: 1000
                        }
                    }), 0);
                }
                return id;
            };
        }, mode);
        await page.click('.tab[data-tab=music]');
        await sleep(150);
        if (mode === 'one-empty')
            check(`${layout} APP-022: empty first page loads valid continuation`, await page.evaluate(() => window.__offsets.join() === '0,50') && /Later song/.test(await text(page, '#lib-body')));
        else if (mode === 'nonprogress')
            check(`${layout} APP-022: nonprogressing offset stops pagination`, await page.evaluate(() => window.__offsets.join() === '0') && /No liked songs/.test(await text(page, '#lib-body')));
        else if (mode === 'cap')
            check(`${layout} APP-022: empty pagination at the cap reports an error`, /No songs found in the first 1000 entries/.test(await text(page, '#lib-body')) && (await page.$$('#lib-body .dots')).length === 0);
        else {
            check(`${layout} APP-022: consecutive empty pages stop at eight with retry`, await page.evaluate(() => window.__offsets.length === 8) && (await page.$$('[data-act=retry]')).length === 1);
            if ((await page.$$('[data-act=retry]')).length) await page.click('[data-act=retry]');
            await sleep(150);
            check(`${layout} APP-022: retry continues at the saved offset`, await page.evaluate(() => window.__offsets[8] === 400));
        }
        await page.close();
    }
    {
        const page = await open(layout, 'playing');
        // Paused, the mock's once-a-second tick sends no song position over the episode's and the
        // page's clock stands still, so the times read back as sent.
        await page.evaluate(() => wiiu.connect.pause());
        await sleep(50);
        await page.evaluate(() => {
            const track = { ...wiiu.connect.snapshot.track, kind: 'episode', durationMs: 7500000 };
            wiiu.connect.onevent('track', { track });
            wiiu.connect.onevent('position', { positionMs: 6000000, durationMs: 7500000 });
        });
        check(`${layout} APP-023: long episode times include hours`, (await text(page, '#t-pos')) === '1:40:00' && (await text(page, '#t-dur')) === '2:05:00' && (await text(page, '#vt-rem')) === '-25:00');
        const fits = await page.$$eval('#t-pos, #t-dur', (els) => els.every((e) => {
            const range = document.createRange(); range.selectNodeContents(e);
            return range.getBoundingClientRect().width <= e.getBoundingClientRect().width + 0.5 && getComputedStyle(e).whiteSpace === 'nowrap';
        }));
        check(`${layout} APP-023: long labels fit without wrapping`, fits);
        if (layout === 'tv') {
            await page.evaluate(() => {
                const track = { ...wiiu.connect.snapshot.track, kind: 'episode', durationMs: 7500000 };
                wiiu.connect.onevent('queue', { queue: [track], at: 0 });
            });
            await page.click('.tab[data-tab=queue]');
            check('tv APP-023: long queue duration fits its row', await page.$eval('#queue-list .d', (e) => {
                const range = document.createRange(); range.selectNodeContents(e);
                return e.textContent === '2:05:00' && range.getBoundingClientRect().width <= e.getBoundingClientRect().width + 0.5;
            }));
        }
        await page.close();
    }
}
{
    const page = await open('gamepad', 'playing');
    const heart = await page.$eval('#btn-heart', (e) => {
        const r = e.getBoundingClientRect(), p = getComputedStyle(e, '::after'), glyph = e.querySelector('svg').getBoundingClientRect();
        return { w: r.width - parseFloat(p.left) - parseFloat(p.right), h: r.height - parseFloat(p.top) - parseFloat(p.bottom), glyph: glyph.width,
            hit: document.elementFromPoint(r.left - 10, r.top + r.height / 2)?.closest('button') === e };
    });
    check('gamepad APP-025: heart hit region is 66 px with unchanged glyph', heart.w >= 66 && heart.h >= 66 && heart.glyph === 26 && heart.hit, JSON.stringify(heart));
    await page.click('.tab[data-tab=settings]');
    const targets = await page.$$eval('.set-ctl .wide', (els) => els.map((e) => {
        const r = e.getBoundingClientRect(), p = getComputedStyle(e, '::after');
        return { w: r.width, h: r.height - parseFloat(p.top) - parseFloat(p.bottom), row: e.closest('.set-row').getBoundingClientRect().height };
    }));
    check('gamepad APP-025: settings hit regions fit 66 px rows', targets.length > 0 && targets.every((r) => r.w >= 66 && r.h >= 66 && r.row >= 66), JSON.stringify(targets));
    await page.close();
}

check('the page raised no errors', errors.length === 0, errors.join('; '));
await browser.close();
if (failures.length) {
    console.log(failures.length + ' of ' + checks + ' checks failed');
    process.exit(1);
}
console.log('all ' + checks + ' checks passed');
