// The fake bridge on its own, with no document: its snapshot has the shape the app's has, its
// commands refuse bad arguments, mock.scenario() puts the player in each state the page draws, and
// version 3's catalog, playContext and addToQueue answer the way the contract says.
// The page itself is checked in a browser by test/page.test.mjs.
// usage: node test/web/bridge.test.js   (from the app's folder)
"use strict";
const fs = require("fs");
const path = require("path");
const vm = require("vm");

let failures = 0;
function check(ok, what, detail) {
    console.log((ok ? "PASS " : "FAIL ") + what + (detail ? ": " + detail : ""));
    if (!ok) failures++;
}

const read = (name) => fs.readFileSync(path.join(__dirname, "..", "..", "data", "web", name), "utf8");

// The same JSON the C++ test checks for an empty snapshot, key for key.
const emptySnapshot = '{"state":"unpaired","pairingText":null,"track":null,"positionMs":0,"queue":[],"shuffle":false,"repeat":"off","error":null,"devices":[],"liked":{},"queueAt":-1,"elsewhere":null,"sleep":{"mode":"off","endsInMs":0,"minutes":0},"pairingCode":null,"deviceName":"Nintendo Wii U","retryInMs":0,"settings":{"quality":160,"normalize":true,"lyrics":true,"gamepad":false,"soundsForced":false,"kept":false,"locked":[]},"account":"","loginSaveFailed":false,"playback":"unpaired"}';

function main() {
    const timers = [];
    const window = {
        // Nothing is delivered or timed: the snapshot is what's checked.
        setTimeout: () => 0,
        clearTimeout: () => {},
        setInterval: (fn) => { timers.push(fn); return timers.length; },
    };
    window.window = window;
    const context = vm.createContext(Object.assign(window, { JSON, Math, Date, Object, Array, String }));
    vm.runInContext(read("fake-bridge.js"), context);
    const connect = window.wiiu.connect;
    check(connect.version === 6, "the fake has version 6");
    check(JSON.stringify(connect.snapshot) === emptySnapshot, "an empty snapshot has the app's shape", JSON.stringify(connect.snapshot));
    for (const name of ["play", "pause", "seek", "next", "previous", "shuffle", "repeat", "like", "forgetAccount", "catalog", "playContext", "addToQueue",
        "playNext", "removeFromQueue", "playQueued", "moveInQueue", "clearQueue", "transfer", "sleepTimer", "pairWithCode", "setSetting", "retryNow", "video"])
        check(typeof connect[name] === "function", "the fake has " + name);

    const mock = connect.mock;
    check(mock && mock.scenario("playing") === true, "the playing scenario runs");
    let s = connect.snapshot;
    check(s.state === "playing" && s.track && s.track.id === "mock:1" && s.queue.length === 7, "playing has a track and a queue", s.state);
    check(Object.keys(s).join() === Object.keys(JSON.parse(emptySnapshot)).join(), "the snapshot keeps the app's keys");
    check(mock.scenario("nothing") === false, "an unknown scenario is refused");

    connect.next();
    check(connect.snapshot.track.id === "mock:2", "next");
    check(connect.volume === undefined && connect.snapshot.volume === undefined, "there's no volume");
    check(connect.snapshot.devices.length === 3 && connect.snapshot.liked["mock:2"] === true, "signed in, devices and liked songs show up");
    check(connect.like("mock:1", true) === true && connect.snapshot.liked["mock:1"] === true, "like");
    check(connect.like("mock:1", false) === true && connect.snapshot.liked["mock:1"] === undefined, "unlike");
    check(connect.seek(-1) === false && connect.like("", true) === false && connect.repeat("all") === false, "bad arguments are refused");
    mock.scenario("retry");
    check(connect.snapshot.state === "error" && connect.snapshot.retryInMs > 0, "the retry scenario waits on the error screen");
    check(connect.retryNow() === true && connect.snapshot.state === "connecting" && connect.snapshot.error === null && mock.retryNowCalls() === 1,
        "retryNow ends the wait");
    mock.scenario("playing");
    check(connect.seek(90000) === true && connect.snapshot.positionMs === 90000, "seek moves the position");

    mock.scenario("paused");
    check(connect.snapshot.state === "paused", "paused");
    mock.scenario("buffering");
    check(connect.snapshot.state === "buffering", "buffering");
    mock.scenario("unavailable");
    s = connect.snapshot;
    check(s.state === "unavailable" && s.error === "This track isn't available", "unavailable carries its text", s.error);
    mock.scenario("error");
    s = connect.snapshot;
    check(s.state === "error" && s.error, "error carries a text");
    mock.scenario("reconnecting");
    check(connect.snapshot.state === "connecting" && connect.snapshot.track === null, "reconnecting");
    mock.scenario("pairing");
    check(connect.snapshot.state === "pairing" && /Nintendo Wii U/.test(connect.snapshot.pairingText), "pairing says what to do");

    mock.scenario("playing");
    connect.forgetAccount();
    check(connect.snapshot.state === "unpaired" && connect.snapshot.track === null && connect.snapshot.queue.length === 0, "forget clears the track and queue");
    check(connect.snapshot.devices.length === 0 && Object.keys(connect.snapshot.liked).length === 0, "and the devices and liked songs");

    // Lyrics: made-up, in time order, and the last three tracks have none.
    const lyrics = mock.lyrics;
    const ordered = Object.values(lyrics).every((lines) => lines.every((l, i) => i === 0 || l.t > lines[i - 1].t));
    check(ordered && Object.keys(lyrics).length === 4, "four tracks have timed lyrics");

    // window.wiiu.idle: the app's shape, and setCard() keeps four strings and ignores a non-object.
    const idle = window.wiiu.idle;
    check(idle && idle.version === 1 && idle.state === "active", "the fake has window.wiiu.idle");
    check(typeof idle.keepAwake === "function" && typeof idle.setCard === "function" && "onchange" in idle, "idle has keepAwake, setCard and onchange");
    idle.setCard({ title: "Copper Hours", artist: "Marlow Vale", artUrl: null });
    idle.setCard("Copper Hours");
    check(JSON.stringify(idle.mock.cards) === '[{"title":"Copper Hours","artist":"Marlow Vale","album":"","artUrl":""}]',
        "setCard keeps four strings and ignores a non-object", JSON.stringify(idle.mock.cards));

    loginSaveChecks();
    catalogChecks();
    qrChecks();
    v4Checks();
    console.log(failures ? failures + " failed" : "all passed");
    process.exit(failures ? 1 : 0);
}
// A bridge with ?auto=0 and its own timer queue, so held answers and events run when drained.
function heldBridge(search) {
    const queue = [];
    const window = { location: { search }, setTimeout: (fn) => { queue.push(fn); return queue.length; }, clearTimeout: () => {}, setInterval: () => 0 };
    window.window = window;
    const context = vm.createContext(Object.assign(window, { JSON, Math, Date, Object, Array, String }));
    vm.runInContext(read("fake-bridge.js"), context);
    const connect = window.wiiu.connect, events = [];
    connect.onevent = (type, detail) => events.push({ type, detail });
    const drain = () => { for (let n = 0; queue.length && n < 100000; n++) queue.shift()(); };
    const answers = () => { connect.mock.catalog.flush(); drain(); return events.filter((e) => e.type === "catalog").map((e) => e.detail); };
    // Asks one and returns its answer.
    const one = (kind, args) => {
        const id = connect.catalog(kind, args);
        events.length = 0;
        const got = answers().find((a) => a.id === id);
        return { id, answer: got };
    };
    return { connect, drain, answers, one, events };
}

const TRACK_KEYS = "type,uri,title,artist,artistUri,album,albumUri,art,thumb,durationMs,liked,playable";
const SPOTIFY = /^spotify:[a-z]+:[0-9A-Za-z]{22}$/;

function catalogChecks() {
    let b = heldBridge("?auto=0");
    let { connect } = b;
    check(connect.catalog("liked", {}) === 0, "catalog refuses while signed out");
    connect.mock.scenario("playing");
    b.drain();

    let r = b.one("liked", {});
    let a = r.answer;
    check(r.id > 0 && a && a.ok === true && a.status === 200 && a.error === null && a.unavailable === false, "liked answers", JSON.stringify(a && a.status));
    check(a.kind === "liked" && a.data.items.length === 50 && a.data.offset === 0 && a.data.next === 50 && a.data.total === 120, "liked comes 50 a page",
        a.data.items.length + " " + a.data.next + " " + a.data.total);
    check(/^spotify:user:[^:]+:collection$/.test(a.data.contextUri), "liked carries the collection context", a.data.contextUri);
    const t = a.data.items[0];
    check(Object.keys(t).join() === TRACK_KEYS && SPOTIFY.test(t.uri) && t.liked === true, "a track item has the contract's keys", Object.keys(t).join());
    check(a.data.items.every((i) => i.art === "" && i.thumb === ""), "no art urls without ?art=1");
    check(a.data.items.some((i) => i.playable === false), "some liked songs can't be played");
    a = b.one("liked", { offset: 100 }).answer;
    check(a.data.items.length === 20 && a.data.next === null && a.data.offset === 100, "the last page of liked ends with next null");

    check(connect.catalog("nope", {}) === 0 && connect.catalog("playlist", {}) === 0 && connect.catalog("liked", { offset: -1 }) === 0 &&
        connect.catalog("liked", { offset: 1.5 }) === 0 && connect.catalog("search", { query: "   " }) === 0 &&
        connect.catalog("search", { query: "x".repeat(101) }) === 0 && connect.catalog("album", { uri: "album:1" }) === 0, "bad kinds and args are refused");
    const ids = [];
    for (let i = 0; i < 9; i++) ids.push(connect.catalog("albums", {}));
    check(ids.slice(0, 8).every((id) => id > 0) && ids[8] === 0, "a ninth waiting request is refused", ids.join());
    b.answers();
    check(connect.catalog("albums", {}) > 0, "and taken again once they answer");
    b.answers();

    // Out of order: the page gets each answer by its own id.
    const i1 = connect.catalog("albums", {}), i2 = connect.catalog("artists", {});
    b.events.length = 0;
    connect.mock.catalog.answer(i2);
    connect.mock.catalog.answer(i1);
    b.drain();
    check(b.events.map((e) => e.detail.id).join() === i2 + "," + i1, "answers can come out of order");

    a = b.one("albums", {}).answer;
    check(a.data.items.length === 15 && a.data.items.every((i) => i.type === "album" && i.liked === true && /^\d{4}$/.test(i.year)), "saved albums", a.data.items.length);
    a = b.one("artists", {}).answer;
    check(a.data.items.length === 8 && a.data.items.every((i) => Object.keys(i).join() === "type,uri,title,art,thumb,liked"), "followed artists");
    a = b.one("shows", {}).answer;
    check(a.data.items.length === 3 && a.data.items.every((i) => i.type === "show" && i.publisher), "saved shows");

    a = b.one("playlists", {}).answer;
    const root = a.data.items;
    const folder = root.findIndex((i) => i.type === "folder");
    check(folder >= 0 && root[folder].depth === 0 && root[folder + 1].depth === 1 && root[folder].count === 4, "the rootlist has a folder with its items one deeper",
        JSON.stringify(root[folder]));
    check(root.some((i) => i.type === "folder" && i.depth === 1) && root.some((i) => i.depth === 2), "and a folder inside a folder");
    check(a.data.next === null && a.data.contextUri === "", "the rootlist fits one page of 100");
    const mix = root.find((i) => i.title === "Everything Mix");
    a = b.one("playlist", { uri: mix.uri }).answer;
    check(a.data.header.title === "Everything Mix" && a.data.header.count === 300 && a.data.items.length === 50 && a.data.next === 50 &&
        a.data.contextUri === mix.uri, "a playlist page has its header and pages");
    a = b.one("playlist", { uri: mix.uri, offset: 250 }).answer;
    check(a.data.items.length === 50 && a.data.next === null, "and its last page");
    a = b.one("playlist", { uri: "spotify:playlist:0000000000000000000000" }).answer;
    check(a.ok === false && a.status === 404 && a.error === "That isn't there anymore" && a.data === null, "an unknown uri answers an error");

    const albumUri = b.one("albums", {}).answer.data.items[0].uri;
    a = b.one("album", { uri: albumUri }).answer;
    const h = a.data.header;
    check(Object.keys(h).join() === "uri,title,artist,artistUri,year,albumType,art,liked,count" && a.data.items.length === h.count && a.data.next === null &&
        a.data.contextUri === albumUri, "an album has its header and every track", Object.keys(h).join());
    const artistUri = h.artistUri;
    a = b.one("artist", { uri: artistUri }).answer;
    check(a.data.header.uri === artistUri && a.data.topTracks.length === 10 && a.data.albums.length === 3 && a.data.singles.length === 2 &&
        a.data.related.length === 4 && a.data.contextUri === artistUri, "an artist has top tracks, albums, singles and related");
    const showUri = b.one("shows", {}).answer.data.items[0].uri;
    a = b.one("show", { uri: showUri }).answer;
    check(a.data.header.title && a.data.items.length === 40 && a.data.items.every((e) => e.type === "episode" && e.playable === true), "a show lists its episodes as playable");

    a = b.one("search", { query: " copper " }).answer;
    check(a.data.query === "copper" && a.data.tracks.length > 0 && a.data.tracks.every((x) => /copper/i.test(x.title + x.artist + x.album)), "search filters the catalog");
    check(a.data.playlists.length === 0 && a.data.shows.length === 0 && a.data.unavailable === undefined && a.data.webApi === undefined && a.data.contextUri === "spotify:search:copper",
        "search marks nothing with the Web API off");
    const on = heldBridge("?auto=0&webapi=1");
    on.connect.mock.scenario("playing");
    on.drain();
    a = on.one("search", { query: "copper" }).answer;
    check(a.data.webApi === true && a.data.unavailable.join() === "playlists,shows", "?webapi=1 marks playlists and shows in search");
    a = on.one("browse", {}).answer;
    check(a.data.webApi === true && a.data.unavailable.join() === "newReleases,genres,home", "?webapi=1 marks the browse parts");
    a = b.one("search", { query: "copper" }).answer;
    a = b.one("search", { query: "marlow vale" }).answer;
    check(a.data.contextUri === "spotify:search:marlow+vale" && a.data.artists.length === 1 && a.data.albums.length === 5, "search spaces become + in the context",
        a.data.contextUri);
    a = b.one("search", { query: "zzqx" }).answer;
    check(a.ok && a.data.tracks.length === 0 && a.data.albums.length === 0, "a search with no matches answers empty");

    a = b.one("browse", {}).answer;
    const shelfIds = a.data.shelves.map((s) => s.id).join();
    check(shelfIds === "radio,playlists,albums,artists" && a.data.unavailable === undefined, "browse has its shelves, radio while a track is on", shelfIds);
    const radio = a.data.shelves[0].items[0];
    check(radio.type === "playlist" && radio.title === "Radio from Copper Hours" && /^spotify:track:/.test(radio.uri), "the radio item names the track and carries a track uri");
    a = b.one("radio", { uri: radio.uri }).answer;
    check(/^spotify:playlist:/.test(a.data.uri), "radio answers a playlist uri");
    a = b.one("playlist", { uri: a.data.uri }).answer;
    check(a.data.header.title === "Radio from Copper Hours" && a.data.items.length === 50, "which opens as a playlist");

    connect.mock.catalog.mode("error");
    a = b.one("liked", {}).answer;
    check(a.ok === false && a.status === 503 && a.error === "Can't reach Spotify right now" && a.unavailable === false && a.data === null, "error mode");
    connect.mock.catalog.mode("unavailable");
    a = b.one("liked", {}).answer;
    check(a.ok === false && a.unavailable === true && a.data === null, "unavailable mode");
    check(connect.mock.catalog.mode("other") === false, "an unknown mode is refused");
    connect.mock.catalog.mode("ok");

    // playContext, addToQueue and like
    const album = b.one("album", { uri: albumUri }).answer.data;
    check(connect.playContext(albumUri, album.items[2].uri) === true, "playContext from a track");
    b.drain();
    let s = connect.snapshot;
    check(s.state === "playing" && s.track.id === album.items[2].uri && s.queue.length === album.items.length && s.track.title === album.items[2].title,
        "the player switches to that album and track", s.track && s.track.title);
    check(connect.playContext(artistUri, "") === true && connect.snapshot.track.id === b.one("artist", { uri: artistUri }).answer.data.topTracks[0].uri,
        "playContext with no track starts from the top");
    check(connect.playContext("spotify:user:wiiufan:collection", "") === true && connect.snapshot.queue.length === 100, "liked songs play, a hundred queued");
    check(connect.playContext(album.items[0].uri, album.items[0].uri) === true && connect.snapshot.queue.length === 1, "a track with no context plays alone");
    check(connect.playContext("spotify:search:copper", "") === true, "a search context plays");
    check(connect.playContext("nope", "") === false && connect.playContext("spotify:album:0000000000000000000000", "") === false, "bad contexts are refused");
    const before = connect.snapshot;
    check(connect.addToQueue(album.items[1].uri) === true, "addToQueue while playing");
    s = connect.snapshot;
    const at = s.queue.findIndex((q) => q.id === before.track.id);
    check(s.queue.length === before.queue.length + 1 && s.queue[at + 1].id === album.items[1].uri, "the track goes in after the current one");
    check(connect.addToQueue("spotify:album:x") === false, "addToQueue takes track uris only");
    check(connect.like(albumUri, true) === true && connect.like(artistUri, true) === true && connect.like(showUri, false) === true, "like takes albums, artists and shows");
    b.drain();
    const likedEvents = b.events.filter((e) => e.type === "liked");
    const last = likedEvents[likedEvents.length - 1].detail.liked;
    check(last[albumUri] === true && last[artistUri] === true, "the liked event carries them");
    check(b.one("shows", {}).answer.data.items.every((i) => i.uri !== showUri), "an unliked show leaves the saved list");
    connect.forgetAccount();
    b.drain();
    check(connect.addToQueue(album.items[1].uri) === false && connect.playContext(albumUri, "") === false, "nothing plays or queues while signed out");

    b = heldBridge("?auto=0&empty=1");
    b.connect.mock.scenario("playing");
    b.drain();
    check(["liked", "albums", "artists", "shows", "playlists"].every((k) => b.one(k, {}).answer.data.items.length === 0), "?empty=1 empties the library");
    b = heldBridge("?auto=0&liked=1500&art=1");
    b.connect.mock.scenario("playing");
    b.drain();
    a = b.one("liked", { offset: 1450 }).answer;
    check(a.data.total === 1500 && a.data.items.length === 50 && a.data.next === null, "?liked= sets the liked count");
    check(a.data.items.every((i) => /^https:\/\/i\.scdn\.co\/image\/[0-9a-f]{40}$/.test(i.art) && /^https:\/\/i\.scdn\.co\/image\/[0-9a-f]{40}$/.test(i.thumb)),
        "?art=1 gives art and thumb urls of the contract's shape");
    b = heldBridge("?auto=0&catalog=unavailable");
    b.connect.mock.scenario("playing");
    b.drain();
    check(b.one("browse", {}).answer.unavailable === true, "?catalog=unavailable");
}

// The QR encoder in qr.js. Independent sources: the error correction codewords of the ISO 18004
// Annex I example ("01234567", 1-M) and of the well-known "HELLO WORLD" examples (1-M and 1-Q),
// the standard's tables of format and version bits, and module matrices made by Apple's
// CIQRCodeGenerator at level M for the inputs below (their SHA-1s are kept here). A syndrome check
// and the fixed patterns cover every version the encoder makes.
function qrChecks() {
    const window = {};
    const context = vm.createContext({ window, document: { getElementById: () => null }, JSON, Math, Date, Object, Array, String });
    vm.runInContext(read("qr.js"), context);
    const Q = window.connectQr;
    check(!!Q && typeof Q.encode === "function", "qr.js gives window.connectQr");
    const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

    check(same(Q.rs([16, 32, 12, 86, 97, 128, 236, 17, 236, 17, 236, 17, 236, 17, 236, 17], 10), [0xA5, 0x24, 0xD4, 0xC1, 0xED, 0x36, 0xC7, 0x87, 0x2C, 0x55]),
        "Reed-Solomon: the ISO 18004 Annex I example, 01234567 at 1-M");
    check(same(Q.rs([32, 91, 11, 120, 209, 114, 220, 77, 67, 64, 236, 17, 236, 17, 236, 17], 10), [196, 35, 39, 119, 235, 215, 231, 226, 93, 23]),
        "Reed-Solomon: HELLO WORLD at 1-M");
    check(same(Q.rs([32, 91, 11, 120, 209, 114, 220, 77, 67, 64, 236, 17, 236], 13), [168, 72, 22, 82, 217, 54, 156, 0, 46, 15, 180, 122, 16]),
        "Reed-Solomon: HELLO WORLD at 1-Q");

    const bin = (n, width) => n.toString(2).padStart(width, "0");
    const FORMAT_M = ["101010000010010", "101000100100101", "101111001111100", "101101101001011", "100010111111001", "100000011001110", "100111110010111", "100101010100000"];
    check(FORMAT_M.every((f, mask) => bin(Q.formatBits(mask), 15) === f), "format bits for level M and each mask match the standard's table",
        FORMAT_M.map((f, m) => bin(Q.formatBits(m), 15)).join(" "));
    const VERSION = { 7: "000111110010010100", 8: "001000010110111100", 9: "001001101010011001", 10: "001010010011010011" };
    check(Object.keys(VERSION).every((v) => bin(Q.versionBits(+v), 18) === VERSION[v]), "version bits for 7 to 10 match the standard's table");

    // Capacity: 14 bytes fit version 1 at M, 213 fit version 10, 214 fit nothing here.
    check(Q.pickVersion(14) === 1 && Q.pickVersion(15) === 2 && Q.pickVersion(26) === 2 && Q.pickVersion(27) === 3 && Q.pickVersion(213) === 10 && Q.pickVersion(214) === 0,
        "byte capacities at level M follow the standard's table");
    check(Q.encode("x".repeat(214)) === null, "text past version 10 isn't encoded");

    // Syndromes: every block's data and error correction codewords are a multiple of the generator.
    const EXP = [], LOG = [];
    for (let i = 0, x = 1; i < 255; i++, x = (x << 1) ^ (x & 128 ? 0x11d : 0)) { EXP[i] = x; LOG[x] = i; }
    const mul = (a, b) => (a && b ? EXP[(LOG[a] + LOG[b]) % 255] : 0);
    let syndromes = true, total = 0;
    for (let v = 1; v <= 10; v++) {
        const need = v === 1 ? 14 : [0, 14, 26, 42, 62, 84, 106, 122, 152, 180, 213][v];
        const words = Q.codewords(Q.utf8("a".repeat(need)), v);
        total += words.all.length;
        for (const b of words.blocks) {
            const poly = b.data.concat(b.ec);
            for (let k = 0; k < b.ec.length; k++) {
                let acc = 0;
                for (const c of poly) acc = mul(acc, EXP[k]) ^ c;
                if (acc !== 0) syndromes = false;
            }
        }
    }
    check(syndromes && total === 26 + 44 + 70 + 100 + 134 + 172 + 196 + 242 + 292 + 346, "every block of versions 1 to 10 has zero syndromes and the codeword counts add up", total);

    // Fixed patterns and the format and version bits, read back from the matrix.
    let shapes = true, formats = true, versions = true;
    for (let v = 1; v <= 10; v++) {
        const m = Q.encode("a".repeat(v === 1 ? 14 : [0, 14, 26, 42, 62, 84, 106, 122, 152, 180, 213][v]));
        const n = m.size, d = m.modules;
        if (m.version !== v || n !== 17 + 4 * v) shapes = false;
        for (const [ox, oy] of [[0, 0], [n - 7, 0], [0, n - 7]])
            for (let y = 0; y < 7; y++)
                for (let x = 0; x < 7; x++) {
                    const edge = Math.max(Math.abs(x - 3), Math.abs(y - 3)), want = edge === 2 ? 0 : 1;
                    if (d[oy + y][ox + x] !== want) shapes = false;
                }
        for (let i = 8; i < n - 8; i++)
            if (d[6][i] !== (i % 2 === 0 ? 1 : 0) || d[i][6] !== (i % 2 === 0 ? 1 : 0)) shapes = false;
        if (d[n - 8][8] !== 1) shapes = false;
        const word = FORMAT_M[m.mask];
        const first = [], second = [];
        for (let i = 0; i <= 5; i++) first.push(d[i][8]);
        first.push(d[7][8], d[8][8], d[8][7]);
        for (let i = 9; i < 15; i++) first.push(d[8][14 - i]);
        for (let i = 0; i < 8; i++) second.push(d[8][n - 1 - i]);
        for (let i = 8; i < 15; i++) second.push(d[n - 15 + i][8]);
        const read = (bits) => bits.map((b, i) => b << i).reduce((a, b) => a + b, 0);
        if (bin(read(first), 15) !== word || bin(read(second), 15) !== word) formats = false;
        if (v >= 7) {
            const want = bin(Q.versionBits(v), 18);
            const a = [], b = [];
            for (let i = 0; i < 18; i++) { a.push(d[Math.floor(i / 3)][n - 11 + i % 3]); b.push(d[n - 11 + i % 3][Math.floor(i / 3)]); }
            if (bin(read(a), 18) !== want || bin(read(b), 18) !== want) versions = false;
        }
    }
    check(shapes, "finder patterns, separators, timing lines and the dark module are in place for versions 1 to 10");
    check(formats, "both copies of the format bits in each matrix are the table's word for its mask");
    check(versions, "both copies of the version bits are in place from version 7");

    // Matrices from CIQRCodeGenerator, level M, as SHA-1 of the rows joined by newlines.
    const sentence = "the quick brown fox jumps over a lazy dog while seven kettles sing softly near an old harbor and the tin orchard keeps its lamps lit for late ferries across the glass river until morning comes";
    const vectors = [
        ["hello", 1, "6e548e55859cd0121b4b7df64c45c4cdcab87e76"],
        [sentence.slice(0, 30), 3, "0b9c83fe5a4eee3db0cc0ba969b9c54be17c67c8"],
        [sentence.slice(0, 55), 4, "ddec7177e65d456101325c9bfd140c9da6699214"],
        ["https://spotify.com/pair?code=ABCD1234 and more text to reach a bigger version, up to about sixty bytes", 6, "6439c27b0d51786ce7c8a091d617de1ed4011964"],
        [sentence.slice(0, 110), 7, "b56331132a1c78fb3d5c50792c3702b97b582dcb"],
        [sentence.slice(0, 150), 8, "809e6301250ffb93025005172d3d6ae022457608"],
        [sentence.slice(0, 175), 9, "db94e447405378e35477734616a83d9ff53ef5df"],
        [sentence, 10, "6c07ee09d1f14c6964d205bd2eef808e9d10ef36"]
    ];
    const sha1 = (text) => require("crypto").createHash("sha1").update(text).digest("hex");
    for (const [text, v, want] of vectors) {
        const m = Q.encode(text);
        check(m.version === v && sha1(m.modules.map((r) => r.join("")).join("\n")) === want, "version " + v + " matrix matches CIQRCodeGenerator's", "version " + m.version + " mask " + m.mask);
    }
    const q = Q.encode("https://spotify.com/pair?code=ABCDEFGH");
    const svg = Q.svg(q, "QR code");
    check(q.version === 3 && /^<svg viewBox="-3 -3 35 35"/.test(svg) && /<path d="M0 0h7v1h-7z/.test(svg), "the svg is the matrix with a quiet zone", svg.slice(0, 60));
}

// Version 4 of the fake: the queue's uids and providers, editing, transfer, the sleep timer and
// the pairing code.
function v4Checks() {
    const b = heldBridge("?auto=0");
    const { connect } = b;
    connect.mock.scenario("queue-edit");
    b.drain();
    let s = connect.snapshot;
    const kinds = () => connect.snapshot.queue.map((t) => (t.provider || "playing")[0]).join("");
    check(s.queueAt === 0 && s.queue.length === 10 && kinds() === "pqqqccccccc".slice(0, 1).replace("p", "p") + "qqqcccccc", "queue-edit: playing, three queued, six from the context", kinds());
    check(s.queue[0].provider === "" && s.queue.every((t) => t.uid && t.kind === "track"), "every entry has a uid and the playing one has no provider");
    const [q1, q2, q3] = [s.queue[1].uid, s.queue[2].uid, s.queue[3].uid];
    check(connect.moveInQueue(q1, 1) === true && connect.snapshot.queue[1].uid === q2 && connect.snapshot.queue[2].uid === q1, "moveInQueue down");
    check(connect.moveInQueue(q1, 5) === true && connect.snapshot.queue[3].uid === q1 && connect.snapshot.queue[4].provider === "context", "moveInQueue stays inside its group");
    check(connect.moveInQueue(q1, 1) === false && connect.moveInQueue(q1, 0) === false && connect.moveInQueue(q1, 81) === false && connect.moveInQueue(q1, 1.5) === false &&
        connect.moveInQueue("nope", 1) === false, "moveInQueue refuses what the contract does");
    check(connect.removeFromQueue(q2) === true && connect.snapshot.queue.length === 9 && connect.removeFromQueue(q2) === false && connect.removeFromQueue(connect.snapshot.queue[0].uid) === false,
        "removeFromQueue takes one out, not twice and not the playing one");
    check(connect.clearQueue() === true && kinds() === "p" + "cccccc", "clearQueue leaves the context's", kinds());
    b.events.length = 0;
    b.drain();
    check(connect.playNext("spotify:track:0123456789012345678901") === true && connect.snapshot.queue[1].provider === "queue" && connect.playNext("nope") === false, "playNext puts one first");
    check(connect.playNext("spotify:episode:0123456789012345678901") === true && connect.snapshot.queue[1].kind === "episode", "playNext takes an episode uri");
    b.drain();
    const ev = b.events.filter((e) => e.type === "queue").pop();
    check(ev && ev.detail.at === 0 && ev.detail.queue.length === 9, "the queue event carries the queue and where the playing one is");
    const target = connect.snapshot.queue[5];
    check(connect.playQueued(target.uid) === true && connect.snapshot.track.id === target.id && connect.snapshot.queue[connect.snapshot.queueAt].uid === target.uid, "playQueued plays that entry", String(connect.snapshot.queueAt));
    check(connect.playQueued("nope") === false, "playQueued refuses an unknown uid");

    // transfer
    mockPlaying(connect, b);
    check(connect.transfer("nope") === false && connect.transfer("x".repeat(129)) === false, "transfer refuses an unknown device and a long id");
    check(connect.transfer("d1") === true, "transfer to a device");
    s = connect.snapshot;
    check(s.elsewhere && s.elsewhere.deviceId === "d1" && s.elsewhere.deviceName === "Living Room Speaker" && s.elsewhere.track.id === s.track.id && s.elsewhere.track.id.indexOf("mock:") === 0 && s.elsewhere.paused === false &&
        s.devices.filter((d) => d.active).length === 1, "elsewhere has the device and the track", JSON.stringify(s.elsewhere));
    check(connect.snapshot.devices.map((d) => d.volume).join() === "40,,80" || connect.snapshot.devices.map((d) => d.volume === null ? "n" : d.volume).join() === "40,n,80", "devices carry volume, null for one");
    check(connect.play() === false && connect.next() === false, "no transport while another device plays");
    check(connect.transfer() === true && connect.snapshot.elsewhere === null && connect.snapshot.devices.every((d) => !d.active) && connect.snapshot.state === "playing", "transfer() brings it back");

    // sleep
    check(connect.sleepTimer(30) === true && connect.snapshot.sleep.mode === "timer" && connect.snapshot.sleep.minutes === 30 && connect.snapshot.sleep.endsInMs > 1790000, "sleepTimer counts from its minutes");
    check(connect.sleepTimer(-1) === true && connect.snapshot.sleep.mode === "track" && connect.snapshot.sleep.endsInMs === 0, "end of track");
    check(connect.sleepTimer(0) === true && connect.snapshot.sleep.mode === "off", "off");
    check(connect.sleepTimer(181) === false && connect.sleepTimer(-2) === false && connect.sleepTimer(1.5) === false && connect.sleepTimer("5") === false, "sleepTimer refuses bad minutes");

    // pairing code
    connect.mock.scenario("pairing");
    b.drain();
    check(connect.snapshot.pairingCode === null, "no code until it's asked for");
    check(connect.pairWithCode(true) === true, "pairWithCode starts it");
    const code = connect.snapshot.pairingCode;
    check(/^[A-Z0-9]{4}-[A-Z0-9]{4}$/.test(code.code) && code.url === "spotify.com/pair" && code.link === "https://spotify.com/pair?code=" + code.code.replace("-", "") &&
        code.status === "waiting" && code.expiresInMs > 80000, "the code has its text, link and time", JSON.stringify(code));
    connect.mock.pairingCode("expired");
    check(connect.snapshot.pairingCode.status === "expired" && connect.snapshot.pairingCode.expiresInMs === 0, "it can run out");
    connect.mock.pairingCode("error");
    check(connect.snapshot.pairingCode.status === "error" && connect.snapshot.pairingCode.code === "", "or fail");
    check(connect.pairWithCode(false) === true && connect.snapshot.pairingCode === null, "pairWithCode(false) stops it");
    connect.pairWithCode(true);
    connect.fakePhonePaired();
    check(connect.snapshot.pairingCode === null, "a paired phone ends it");
    check(connect.pairWithCode(true) === false, "pairWithCode is refused once signed in");

    check(connect.snapshot.account === "wiiu_listener", "signed in, the snapshot names the account");
    check(connect.setSetting("quality", 320) === true && connect.snapshot.settings.quality === 320 && connect.setSetting("lyrics", 0) === true
        && connect.snapshot.settings.lyrics === false && connect.setSetting("normalize", 0) === true && connect.snapshot.settings.normalize === false,
        "setSetting changes the quality, lyrics and loudness");
    check(connect.setSetting("quality", 128) === false && connect.setSetting("lyrics", 2) === false && connect.setSetting("name", 1) === false,
        "setSetting refuses a value or a name it doesn't take");
    check(connect.snapshot.settings.kept === true, "a setting taken is kept, as the app writes settings.txt");
    connect.forgetAccount();
    check(connect.snapshot.account === "", "forgetting clears the account");

    const e = heldBridge("?auto=0");
    e.connect.mock.scenario("episode");
    e.drain();
    const t = e.connect.snapshot.track;
    check(t.kind === "episode" && t.show === "The Long Kettle Hour" && t.description.length > 100, "the episode scenario plays an episode with show notes");
    check(e.connect.snapshot.queue[1].description === "" && e.connect.snapshot.queue[1].kind === "track", "the notes are on the playing entry only");
}
// ?loginFail=1 stands for a card that won't take the login: signed in, the snapshot and the account
// event say it wasn't saved, and signing out clears it.
function loginSaveChecks() {
    const plain = heldBridge("?auto=0");
    plain.connect.mock.scenario("playing");
    plain.drain();
    check(plain.connect.snapshot.loginSaveFailed === false, "a login the card takes leaves loginSaveFailed false");
    const full = heldBridge("?auto=0&loginFail=1");
    full.connect.mock.scenario("playing");
    full.drain();
    const told = full.events.filter((x) => x.type === "account").pop();
    check(full.connect.snapshot.loginSaveFailed === true && told && told.detail.loginSaveFailed === true,
        "?loginFail=1 signs in with loginSaveFailed in the snapshot and the account event", JSON.stringify(told && told.detail));
    full.connect.forgetAccount();
    full.drain();
    check(full.connect.snapshot.loginSaveFailed === false, "forgetting the account clears loginSaveFailed");
}
function mockPlaying(connect, b) {
    connect.mock.scenario("playing");
    b.drain();
    videoChecks();
}

// Music videos: silent and refused unless the fake stands in for CONNECT_VIDEO=1.
function videoChecks() {
    const off = heldBridge("?auto=0");
    off.connect.mock.scenario("playing");
    off.drain();
    check(!off.events.some((e) => e.type === "videoState") && off.connect.video(true) === false && off.connect.mock.videoCalls().length === 0,
        "without ?video=1 there is no videoState and video() is refused");
    const on = heldBridge("?auto=0&video=1&videosrc=clip.mp4");
    on.connect.mock.scenario("playing");
    on.drain();
    const states = on.events.filter((e) => e.type === "videoState").map((e) => e.detail.trackId + ":" + e.detail.state);
    check(states.join() === "mock:1:ready", "?video=1 says ready for the playing track with a stream", states.join());
    on.events.length = 0;
    check(on.connect.video(true) === true && on.connect.mock.videoCalls().join() === "true", "video(true) is taken");
    on.drain();
    const stream = on.events.filter((e) => e.type === "videoStream").map((e) => e.detail);
    check(stream.length === 1 && stream[0].trackId === "mock:1" && stream[0].url === "clip.mp4" && stream[0].mime === "video/mp4", "and answers with the stream", JSON.stringify(stream));
    on.events.length = 0;
    check(on.connect.video(false) === true && on.connect.mock.videoCalls().join() === "true,false", "video(false) is taken");
    on.drain();
    check(!on.events.some((e) => e.type === "videoStream"), "and sends no stream");
    const kinds = [];
    for (let i = 0; i < 4; i++) {
        on.events.length = 0;
        on.connect.next();
        on.drain();
        kinds.push(on.events.filter((e) => e.type === "videoState").map((e) => e.detail.state).join());
    }
    check(kinds.join("|") === "marked|none|ready|none", "the next tracks are marked, none, ready, none", kinds.join("|"));

    // The state says whether the video opens full screen and whether it opens by itself.
    const flags = (query, act) => {
        const b = heldBridge(query);
        b.connect.mock.scenario("playing");
        b.drain();
        b.events.length = 0;
        act(b.connect);
        b.drain();
        const e = b.events.filter((x) => x.type === "videoState").pop();
        return e ? e.detail.fullscreen + "/" + e.detail.auto : "none";
    };
    const skips3 = (c) => { c.next(); c.next(); c.next(); };
    check(flags("?auto=0&video=1", skips3) === "true/false", "a track the page's own skips load says fullscreen true, auto false", flags("?auto=0&video=1", skips3));
    check(flags("?auto=0&video=1&videofs=0", skips3) === "false/false", "?videofs=0 says fullscreen false", flags("?auto=0&video=1&videofs=0", skips3));
    const phone3 = (c) => { c.mock.phoneSkip(); c.mock.phoneSkip(); c.mock.phoneSkip(); };
    check(flags("?auto=0&video=1", phone3) === "true/true", "a track the phone loads says auto true", flags("?auto=0&video=1", phone3));
    check(flags("?auto=0&video=1&videoauto=0", phone3) === "true/true", "?videoauto=0 leaves the phone's loads auto", flags("?auto=0&video=1&videoauto=0", phone3));
    const quiet = heldBridge("?auto=0&video=1&videoauto=0");
    quiet.connect.mock.scenario("playing");
    quiet.drain();
    const own = quiet.events.filter((x) => x.type === "videoState").pop();
    check(own && own.detail.auto === false, "?videoauto=0 makes the scenario's own load not auto", JSON.stringify(own && own.detail));
}

main();
