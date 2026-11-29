// Edge's layer paint rectangles and style/layout counts for isolated lyric changes and wheel steps.
// PLAYWRIGHT_DIR holds playwright-core. Pass --executable PATH and optionally --output FILE,
// --css FILE and --js FILE to compare saved versions, and --screenshots DIR for stills.
// All page requests stay on the filesystem.
// Paint rectangles are layer-local recording bounds, not GPU raster time or displayed pixels.
import { createRequire } from 'node:module';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

function argument(name) {
    const i = process.argv.indexOf(name);
    return i < 0 ? '' : process.argv[i + 1];
}
const executablePath = argument('--executable');
if (!process.env.PLAYWRIGHT_DIR || !executablePath)
    throw Error('Set PLAYWRIGHT_DIR and pass --executable PATH');
const require = createRequire(process.env.PLAYWRIGHT_DIR + '/');
const { chromium } = require('playwright-core');
const web = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..', 'data', 'web');
const browser = await chromium.launch({ executablePath });
const results = [];
if (argument('--screenshots')) fs.mkdirSync(argument('--screenshots'), { recursive: true });
try {
    for (const [layout, width, height] of [['tv', 1280, 720], ['gamepad', 854, 480]]) {
        const page = await browser.newPage({ viewport: { width, height } });
        await page.route('**/*', (route) => {
            const url = new URL(route.request().url());
            if (url.protocol !== 'file:') return route.abort();
            for (const [name, option] of [['page.css', '--css'], ['page.js', '--js']])
                if (url.pathname.endsWith('/' + name) && argument(option))
                    return route.fulfill({ path: path.resolve(argument(option)), contentType: name.endsWith('.css') ? 'text/css' : 'text/javascript' });
            return route.continue();
        });
        const cdp = await page.context().newCDPSession(page);
        await cdp.send('DOM.enable');
        await cdp.send('LayerTree.enable');
        await cdp.send('Performance.enable');
        let layers = [], paints = [], seen = new Map(), peakLayers = 0;
        cdp.on('LayerTree.layerTreeDidChange', (p) => {
            if (!p.layers) return;
            layers = p.layers;
            peakLayers = Math.max(peakLayers, layers.length);
            for (const l of layers) seen.set(l.layerId, l);
        });
        cdp.on('LayerTree.layerPainted', (p) => paints.push(p));
        await page.goto('file://' + path.join(web, 'dev.html') + '?auto=0&panel=0&view=' + layout + '&scenario=playing&songLyrics=1');
        await page.waitForTimeout(600);
        // Pausing isolates each class change from the playback clock and progress animation.
        await page.evaluate(() => { wiiu.connect.pause(); wiiu.connect.mock.holdPosition(true); });

        async function inventory() {
            const out = [];
            for (const l of layers) {
                let node = '';
                if (l.backendNodeId) {
                    const n = await cdp.send('DOM.describeNode', { backendNodeId: l.backendNodeId });
                    node = n.node.nodeName + ' ' + JSON.stringify(n.node.attributes || []);
                }
                const reason = await cdp.send('LayerTree.compositingReasons', { layerId: l.layerId });
                out.push({ id: l.layerId, node, width: l.width, height: l.height, pixels: l.width * l.height,
                    drawsContent: l.drawsContent, reasons: reason.compositingReasons });
            }
            return out;
        }
        async function measure(name, action) {
            await page.waitForTimeout(450);
            const beforeLayers = await inventory();
            const initial = new Set(layers.map((l) => l.layerId));
            paints = [];
            seen = new Map(layers.map((l) => [l.layerId, l]));
            peakLayers = layers.length;
            const before = (await cdp.send('Performance.getMetrics')).metrics;
            const events = [];
            const collected = (p) => events.push(...p.value);
            cdp.on('Tracing.dataCollected', collected);
            await cdp.send('Tracing.start', { categories: 'devtools.timeline,disabled-by-default-devtools.timeline', options: 'record-as-much-as-possible' });
            await action();
            await page.waitForTimeout(400);
            const done = new Promise((resolve) => cdp.once('Tracing.tracingComplete', resolve));
            await cdp.send('Tracing.end');
            await done;
            cdp.off('Tracing.dataCollected', collected);
            const after = (await cdp.send('Performance.getMetrics')).metrics;
            const metrics = {};
            for (const name of ['LayoutCount', 'RecalcStyleCount', 'LayoutDuration', 'RecalcStyleDuration', 'ScriptDuration', 'TaskDuration'])
                metrics[name] = after.find((m) => m.name === name).value - before.find((m) => m.name === name).value;
            results.push({ layout, name, metrics, beforeLayers, afterLayers: await inventory(), peakLayers,
                createdLayers: [...seen.keys()].filter((id) => !initial.has(id)).length,
                paintEvents: events.filter((e) => e.name === 'Paint').length,
                paintPixels: paints.reduce((sum, p) => sum + p.clip.width * p.clip.height, 0),
                paintRects: paints.map((p) => ({ layer: p.layerId, ...p.clip })),
                boxes: await page.evaluate(() => Object.fromEntries(['bg-base', 'bg-tint', 'lyr-body', 'lyr-list', 'set-scroll', 'lib-body'].map((id) => {
                    const e = document.getElementById(id);
                    if (!e) return [id, null];
                    const r = e.getBoundingClientRect();
                    return [id, { width: r.width, height: r.height, scrollTop: e.scrollTop, scrollHeight: e.scrollHeight,
                        renderedChildren: [...e.children].filter((n) => n.getClientRects().length > 0).length }];
                }))) });
            if (argument('--screenshots')) {
                await page.waitForTimeout(1100);
                await page.screenshot({ path: path.join(argument('--screenshots'), layout + '-' + name.replace(/\W+/g, '-') + '.png') });
            }
        }
        await page.click('#btn-lyrics');
        await page.waitForTimeout(600);
        await page.evaluate(() => wiiu.connect.seek(12300));
        await measure('lyric 1 to 2', () => page.evaluate(() => wiiu.connect.seek(14150)));
        await measure('lyric 2 to 3', () => page.evaluate(() => wiiu.connect.seek(15050)));
        const times = await page.evaluate(() => wiiu.connect.mock.lyrics['mock:1'].map((l) => l.t));
        for (const [name, idx] of [['early', 4], ['middle', 24], ['late', 44]]) {
            await page.evaluate((ms) => wiiu.connect.seek(ms), times[idx] - 400);
            await measure('lyric ' + name, () => page.evaluate((ms) => wiiu.connect.seek(ms), times[idx + 1] - 400));
        }
        const duration = await page.evaluate(() => wiiu.connect.snapshot.track.durationMs);
        for (const [name, fraction] of [['early', 0.05], ['middle', 0.5], ['late', 0.95]]) {
            const at = Math.floor(duration * fraction);
            await page.evaluate((ms) => wiiu.connect.seek(ms), at);
            await page.waitForTimeout(1200);
            await measure('progress ' + name, () => page.evaluate((ms) => wiiu.connect.seek(ms), at + 100));
        }
        await measure('lyrics idle', () => Promise.resolve());
        await page.click('#btn-lyr-back');
        await page.click('.tab[data-tab=settings]');
        await page.locator('#set-scroll').hover();
        await measure('settings wheel 32', () => page.mouse.wheel(0, 32));
        await page.click('.tab[data-tab=music]');
        await page.waitForTimeout(200);
        await page.evaluate(() => wiiu.connect.mock.catalog.flush());
        await page.waitForTimeout(300);
        await page.locator('#lib-body').hover();
        await measure('music wheel 32', () => page.mouse.wheel(0, 32));
        await page.close();
    }
    const json = JSON.stringify(results, null, 2) + '\n';
    if (argument('--output')) fs.writeFileSync(argument('--output'), json);
    else process.stdout.write(json);
} finally {
    await browser.close();
}
