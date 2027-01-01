// I check bounded lyric rendering and progress damage, cached backdrops, and frame summaries through a whole song.
// I run on Node without a browser.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const source = fs.readFileSync(new URL('../../data/web/page.js', import.meta.url), 'utf8');
const css = fs.readFileSync(new URL('../../data/web/page.css', import.meta.url), 'utf8');
for (const [, selector, body] of css.matchAll(/([^{}]+)\{([^{}]*)\}/g)) {
    if (/#lyr-|\.line\b|\.fill\b/.test(selector))
        assert(!/\b(transition(?:-\w+)?|animation(?:-\w+)?|will-change)\s*:/.test(body), selector);
    if (/#bg-|^\s*#app\s*$/.test(selector) || /position\s*:\s*fixed/.test(body))
        assert(!/\b(filter|backdrop-filter|mask(?:-image)?|mix-blend-mode)\s*:\s*(?!none)[^;]+/.test(body), selector);
    if (/#bg-/.test(selector))
        assert(!/gradient\(/.test(body), 'backdrops copy cached pixels');
}
assert.match(css, /#lyr-list\.window\s*\{[^}]*height:\s*100%/);
assert.match(css, /#lyr-list\.window\s*>\s*\.cut\s*\{\s*display:\s*none/);
assert.match(css, /\.fill\s*>\s*span\s*\{[^}]*overflow:\s*hidden/);
for (const [, selector, body] of css.matchAll(/([^{}]+)\{([^{}]*)\}/g))
    if (/\.pic\b/.test(selector))
        assert(!/\b(transition(?:-\w+)?|animation(?:-\w+)?)\s*:/.test(body), selector);
assert.match(css, /\.art\.shown\s*\{\s*background-image:\s*none\s*!important/);
assert.match(css, /\.moving\s+\.art\s+\.pic\s*\{\s*image-rendering:\s*optimizeSpeed/);

function functions(names, values) {
    const context = vm.createContext(values);
    for (const name of names) {
        const start = source.indexOf('    function ' + name + '(');
        assert(start >= 0, name);
        vm.runInContext(source.slice(start, source.indexOf('\n    }', start) + 6), context);
    }
    return context;
}

const writes = [], topWrites = [], changes = [];
const nodes = Array.from({ length: 2000 }, (_, i) => {
    let value = 'line', top = '';
    return { style: { get top() { return top; }, set top(v) { topWrites.push(i); top = v; } },
        get className() { return value; }, set className(v) { writes.push(i); value = v; } };
});
const list = { childNodes: nodes, style: { transform: 'none' } };
const body = { style: {} };
for (const node of [...nodes, list, body])
    for (const key of ['offsetTop', 'offsetHeight', 'clientHeight', 'getBoundingClientRect'])
        Object.defineProperty(node, key, { get() { throw Error('layout read: ' + key); } });
const lines = nodes.map((_, i) => ({ t: i * 2000 }));
const c = functions(['lyricClass', 'applyLyricScroll', 'showLyricLine'], {
    $: (id) => id === 'lyr-list' ? list : body,
    lyricLines: lines, lyricIdx: -2, lyricSync: 'line', lyricWindowFrom: 0, lyricCutFrom: Infinity,
    lyricMetrics: { full: 458, tops: nodes.map((_, i) => i * 80), heights: nodes.map(() => 80) },
    lyricLogged: 0, LYRIC_LOG_MAX: 0, LYRIC_LATE_LOG_MAX: 0, LYRIC_LATE_LOG_MS: 150,
    logLyricFrame: () => changes.push(c.lyricIdx)
});
c.showLyricLine(200, 400000);
writes.length = 0;
c.showLyricLine(201, 402000);
assert.deepEqual(writes.slice(0, 4), [199, 200, 201, 202]);
assert(writes.length <= 6, 'only the highlight neighbors and the entering/leaving lines change');
assert.equal(nodes.filter((n) => /\bactive\b/.test(n.className)).length, 1);
assert.equal(nodes[201].className, 'line active');
writes.length = 0;
c.showLyricLine(201, 402000);
assert.equal(writes.length, 0, 'a repeated line writes nothing');
assert.deepEqual(changes, [200, 201], 'frame timing runs after the lyric line log cap, once per change');

for (const idx of [0, 1, 200, 201, 999, 1000, 1998, 1999, 20, 21]) {
    c.showLyricLine(idx, idx * 2000);
    const visible = nodes.filter((n) => !/\bcut\b/.test(n.className));
    assert(visible.length <= 6, 'the render tree is bounded at line ' + idx);
    assert(visible.includes(nodes[idx]), 'the active line has a renderer');
    for (const node of visible) {
        const top = parseFloat(node.style.top);
        assert(top >= 0 && top + 80 <= 459, 'a rendered line fits in the viewport');
    }
    assert.equal(list.className, 'window');
    assert.equal(list.style.transform, 'none', 'the full list never translates');
    writes.length = 0;
    topWrites.length = 0;
    c.showLyricLine(idx, idx * 2000);
    assert.equal(writes.length, 0, 'idle lyrics write no classes');
    assert.equal(topWrites.length, 0, 'idle lyrics write no positions');
}
for (let idx = 0; idx < nodes.length; idx++) {
    c.showLyricLine(idx, idx * 2000);
    if (idx) assert(writes.length <= 6, 'class writes stay bounded through the song');
    assert(topWrites.length <= 6, 'only the visible lines get positions');
    writes.length = 0;
    topWrites.length = 0;
}

let layoutReads = 0;
const heights = [80, 120, 600, 80, 80, 80, 40], tops = [10];
for (let i = 0; i < heights.length - 1; i++) tops.push(tops[i] + heights[i]);
const mixed = heights.map((h, i) => ({ style: {}, className: i < heights.length - 1 ? 'line' : 'provider',
    get offsetTop() { assert.equal(mixedList.className, '', 'measurement restores flow'); layoutReads++; return tops[i]; },
    get offsetHeight() { assert.equal(mixedList.className, '', 'measurement restores flow'); layoutReads++; return h; }
}));
const mixedList = { childNodes: mixed, className: '' }, mixedBody = { style: {}, clientHeight: 300 };
const m = functions(['lyricClass', 'measureLyrics', 'applyLyricScroll'], {
    $: (id) => id === 'lyr-list' ? mixedList : mixedBody, lyricMetrics: null, lyricSync: 'line',
    lyricLines: mixed.slice(0, -1), lyricIdx: 2, lyricWindowFrom: 0, lyricCutFrom: Infinity
});
m.applyLyricScroll();
assert.equal(layoutReads, mixed.length * 2, 'the initial measurement reads each row once');
assert.deepEqual(mixed.map((n, i) => /\bcut\b/.test(n.className) ? -1 : i).filter((i) => i >= 0), [2], 'a line taller than the window stays visible');
m.lyricIdx = 5;
m.applyLyricScroll();
assert.equal(layoutReads, mixed.length * 2, 'a line change uses cached metrics');
assert.equal(mixed[6].className, 'provider', 'the provider appears when it fits');
mixedBody.clientHeight = 200;
m.applyLyricScroll(true);
assert.equal(layoutReads, mixed.length * 4, 'a resize measures flow again');
assert.equal(m.lyricMetrics.full, 200);
assert(!/\bcut\b/.test(mixed[5].className), 'the active line stays visible after resize');

const bars = Object.fromEntries(['fill', 'lyr-fill', 'vid-fill'].map((id) => {
    const writes = [], parts = [];
    return [id, { writes, childNodes: parts, set innerHTML(html) {
        assert.equal((html.match(/<span>/g) || []).length, 32);
        for (let i = 0; i < 32; i++) {
            let value = 'scaleX(0)';
            parts.push({ firstChild: { style: { get transform() { return value; }, set transform(v) { value = v; writes.push(i); } } } });
        }
    } }];
}));
const p = functions(['renderProgress', 'renderPosition', 'seekMove'], {
    $: (id) => bars[id], PROGRESS_BAR_PARTS: 32, seekDrag: false,
    setText() {}, clock: () => '', followLyrics() {}, lyricPosition: (ms) => ms,
    seekFromX: (x) => Math.round((x - 100) * 193000 / 1000), snapshot: { track: { durationMs: 193000 } }
});
for (let second = 0; second <= 193; second++) {
    p.renderPosition(second * 1000, 193000);
    for (const bar of Object.values(bars)) {
        assert(bar.writes.length <= 2, 'a one-second step touches at most two fixed-width pieces');
        bar.writes.length = 0;
    }
    p.renderPosition(second * 1000, 193000);
    for (const bar of Object.values(bars))
        assert.equal(bar.writes.length, 0, 'idle progress writes nothing');
}
for (const [id, bar] of Object.entries(bars)) {
    assert.equal(bar.progress, 32, id + ' reaches the end of the song');
    p.renderProgress(id, 0);
    assert(bar.childNodes.every((n) => n.firstChild.style.transform === 'scaleX(0)'), 'a backward seek clears the bar');
    p.renderProgress(id, 1);
    assert(bar.childNodes.every((n) => n.firstChild.style.transform === 'scaleX(1)'), 'a forward seek fills the bar');
    p.renderProgress(id, NaN);
    assert.equal(bar.progress, 0, 'NaN becomes zero');
    assert(bar.childNodes.every((n) => n.firstChild.style.transform === 'scaleX(0)'), 'NaN clears the old fill');
    p.renderProgress(id, 0.5);
    assert.equal(bar.progress, 16, 'a valid event after NaN advances the bar');
    assert(bar.childNodes.slice(0, 16).every((n) => n.firstChild.style.transform === 'scaleX(1)'), 'the bar recovers after NaN');
    assert.equal(bar.childNodes.length, 32, 'the progress DOM stays bounded');
}
p.renderProgress('fill', 0.25);
assert.equal(bars['lyr-fill'].progress, 16, 'the bars keep separate positions');
assert.equal(bars['vid-fill'].progress, 16);
p.seekDrag = true;
for (const fraction of [0.37, 0.73, 0.25]) {
    p.seekMove(100 + fraction * 1000);
    assert.equal(bars.fill.progress / 32, fraction, 'a pointer move updates the fill before returning');
    const filled = bars.fill.childNodes.reduce((sum, n) => sum + Number(n.firstChild.style.transform.slice(7, -1)), 0) / 32;
    assert(Math.abs(filled - fraction) < 1e-12, 'the pieces show the drag target in both directions');
    p.renderPosition(0, 193000);
    assert.equal(bars.fill.progress / 32, fraction, 'a position event keeps the live drag preview');
}

const draws = [], gradients = [], scales = [];
function canvas() {
    return { width: 300, height: 150, getContext: () => ({
        setTransform(...args) { assert.deepEqual(args, [1, 0, 0, 1, 0, 0]); },
        translate(x, y) { assert.equal(x, b.window.innerWidth / 2); assert.equal(y, 0); },
        scale(x, y) { scales.push([x, y]); },
        createRadialGradient(...args) {
            assert.deepEqual(args, [0, 0, 0, 0, 0, 1]);
            const stops = [];
            gradients.push(stops);
            return { addColorStop: (at, color) => stops.push([at, color]) };
        },
        fillRect: (...rect) => draws.push(rect)
    }) };
}
const backdrops = { 'bg-base': canvas(), 'bg-tint': canvas() };
let glow = '#36605f';
const b = functions(['paintBackdrop', 'paintBackdrops', 'applyTint'], {
    $: (id) => backdrops[id], window: { innerWidth: 1280, innerHeight: 720,
        getComputedStyle: (node) => {
            assert.equal(node, backdrops['bg-base']);
            return { getPropertyValue: (name) => { assert.equal(name, '--glow'); return ' ' + glow + ' '; } };
        }
    }, tintHue: null
});
b.paintBackdrops();
assert.equal(draws.length, 2);
assert.deepEqual(gradients[0], [[0, '#36605f'], [0.55, '#172822'], [1, '#161c10']]);
assert.deepEqual(scales[0], [1280 / Math.sqrt(2), 720 * Math.sqrt(2)], 'the ellipse has the CSS farthest-corner radii');
b.applyTint(150);
assert.equal(draws.length, 3, 'a new hue redraws only the tint');
assert.deepEqual(gradients[2], [[0, 'hsl(150,45%,34%)'], [0.6, 'hsl(150,42%,16%)'], [1, '#0d0f0e']]);
for (let i = 0; i < 193; i++) b.applyTint(150);
assert.equal(draws.length, 3, 'an unchanged size and hue never redraw a backdrop');
b.window.innerWidth = 854;
b.window.innerHeight = 480;
b.paintBackdrops();
assert.equal(draws.length, 5, 'a resize redraws each backdrop once');
glow = '#345678';
b.paintBackdrops();
assert.equal(draws.length, 6, 'a new --glow redraws only the base');
assert.deepEqual(gradients[5], [[0, glow], [0.55, '#172822'], [1, '#161c10']]);

const frames = new Map(), logs = [];
let serial = 0, now = 0;
const f = functions(['stopLyricFrameLog', 'logLyricFrame', 'stopLyricSteps', 'showLyrics', 'onLyrics'], {
    lyricFrame: 0, lyricFrameSummary: null, LYRIC_FRAME_SUMMARY_MS: 5000, nowMs: () => now,
    console: { log: (s) => logs.push(s) },
    window: { requestAnimationFrame: (fn) => { frames.set(++serial, fn); return serial; }, cancelAnimationFrame: (id) => frames.delete(id) },
    $: () => ({ style: {} }), esc: (s) => s, setText() {},
    snapshot: { track: { id: 'song1' } }, trackIdNow: () => f.snapshot.track.id, isEpisode: () => false,
    LYRIC_MAX_LINES: 1000, LYRIC_TEXT: { none: 'No lyrics for this song' },
    lyricCount: { steps: 0, jumps: 0, events: 0 },
    cancelLyricFrame() {}, followLyrics() {}, lyricPositionNow: () => 0, snapPlainLyrics() {}, lyricTick() {}
});
function frame(ms) {
    now += ms;
    const pending = [...frames.values()];
    frames.clear();
    pending.forEach((fn) => fn());
}
for (let i = 0; i < 6; i++) {
    f.logLyricFrame();
    f.logLyricFrame();
    assert.equal(frames.size, 1, 'overlapping changes share one sample');
    frame(i % 2 ? 300 : 100);
    frame(i % 2 ? 400 : 200);
}
assert.equal(logs.length, 0, 'no per-change lines or summary before five seconds');
now = 4700;
f.logLyricFrame();
frame(100);
frame(200);
assert.deepEqual(logs, ['page: lyric frame summary: 13 changes, 7 samples, class to rAF max 300 ms, mean 186 ms, following rAF interval max 400 ms, mean 286 ms']);
assert.equal(frames.size, 0);
frame(5000);
assert.equal(logs.length, 1, 'idle time leaves no callback or log');
f.logLyricFrame();
frame(230);
frame(560);
assert.equal(logs.length, 2);
assert.equal(logs[1], 'page: lyric frame summary: 1 changes, 1 samples, class to rAF max 230 ms, mean 230 ms, following rAF interval max 560 ms, mean 560 ms');
for (let i = 0; i < 17; i++) {
    f.logLyricFrame();
    frame(100);
    frame(200);
    assert.equal(logs.length, i < 16 ? 2 : 3, 'at most one summary in five seconds');
}
assert.equal(logs[2], 'page: lyric frame summary: 17 changes, 17 samples, class to rAF max 100 ms, mean 100 ms, following rAF interval max 200 ms, mean 200 ms');
now = 186000;
f.logLyricFrame();
frame(320);
frame(560);
assert.equal(logs.length, 4, 'frame timing still logs during the next-track preload window');
assert.equal(logs[3], 'page: lyric frame summary: 1 changes, 1 samples, class to rAF max 320 ms, mean 320 ms, following rAF interval max 560 ms, mean 560 ms');
f.logLyricFrame();
frame(320);
frame(560);
f.logLyricFrame();
f.stopLyricFrameLog();
assert.equal(frames.size, 0, 'a canceled lyric sequence leaves no callback');
assert.equal(f.lyricFrameSummary, null, 'canceling discards accumulated counts and timings');
f.logLyricFrame();
frame(700);
f.stopLyricFrameLog();
assert.equal(frames.size, 0, 'canceling the following frame leaves no callback');
assert.equal(f.lyricFrameSummary, null, 'canceling the following frame discards its window');
frame(6000);
assert.equal(logs.length, 4, 'canceled samples produce no timing or idle log');
const freshStart = now;
f.logLyricFrame();
frame(10);
frame(20);
assert.equal(logs.length, 4, 'the next change starts a fresh five-second window');
now = freshStart + 4970;
f.logLyricFrame();
frame(10);
frame(20);
assert.equal(logs[4], 'page: lyric frame summary: 2 changes, 2 samples, class to rAF max 10 ms, mean 10 ms, following rAF interval max 20 ms, mean 20 ms');

f.logLyricFrame();
frame(320);
frame(560);
f.logLyricFrame();
frame(700);
f.snapshot.track = { id: 'song2' };
f.onLyrics({ trackId: 'song2', lines: [{ t: 0, text: 'New song' }], synced: true });
assert.equal(frames.size, 0, 'replacing the song cancels the old following frame');
assert.equal(f.lyricFrameSummary, null, 'replacing the song discards the old counts and timings');
frame(6000);
assert.equal(logs.length, 5, 'replacing the song emits no partial summary');
const songStart = now;
f.logLyricFrame();
frame(30);
frame(40);
assert.equal(logs.length, 5, 'the new song starts its own five-second window');
now = songStart + 4930;
f.logLyricFrame();
frame(30);
frame(40);
assert.equal(logs[5], 'page: lyric frame summary: 2 changes, 2 samples, class to rAF max 30 ms, mean 30 ms, following rAF interval max 40 ms, mean 40 ms');
delete f.window.requestAnimationFrame;
f.logLyricFrame();
assert.equal(frames.size, 0, 'a page without rAF schedules nothing');

// A picture takes the placeholder's gradients away while it shows, and a scrolling box is moving
// until its hold runs out after the last step.
{
    const classes = (initial) => {
        const set = new Set(initial);
        return { set, add: (c) => set.add(c), remove: (c) => set.delete(c), contains: (c) => set.has(c) };
    };
    const timers = [];
    const a = functions(['clearArt', 'showArt', 'wantArt', 'markMoving'], {
        MOVING_HOLD_MS: 600,
        setTimeout: (fn, ms) => { timers.push({ fn, ms, live: true }); return timers.length; },
        clearTimeout: (id) => { if (timers[id - 1]) timers[id - 1].live = false; }
    });
    const art = { classList: classes(['art']) };
    const attrs = {};
    const img = { parentNode: art, className: 'pic', getAttribute: (k) => k in attrs ? attrs[k] : null,
        removeAttribute: (k) => { delete attrs[k]; }, set src(v) { attrs.src = v; } };
    a.showArt(img, 'https://i.example/a.jpg');
    assert.equal(img.className, 'pic on');
    assert(art.classList.contains('shown'), 'a shown picture marks its art box');
    img._want = 'https://i.example/a.jpg';
    art.classList.remove('shown');
    a.wantArt(img, 'https://i.example/a.jpg', false);
    assert(art.classList.contains('shown'), 'a redrawn row with the same picture is marked again');
    a.clearArt(img);
    img._want = 'https://i.example/a.jpg';
    a.wantArt(img, 'https://i.example/a.jpg', false);
    assert(!art.classList.contains('shown'), 'a picture still loading keeps the placeholder');
    a.clearArt(img);
    assert.equal(img.className, 'pic');
    assert(!art.classList.contains('shown'), 'a cleared picture gives the placeholder back');
    assert.equal(img.getAttribute('src'), null);

    const box = { classList: classes([]) };
    a.markMoving(box);
    a.markMoving(box);
    assert(box.classList.contains('moving'));
    assert.deepEqual(timers.map((t) => [t.ms, t.live]), [[600, false], [600, true]], 'each step pushes the hold back');
    timers[1].fn();
    assert(!box.classList.contains('moving'), 'the hold running out ends the move');
}
console.log('all frame cost checks passed');
