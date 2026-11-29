// window.wiiu.connect for a browser on the Mac: the same members, snapshot and events as the app's,
// from a made-up track list and a timer, so the page can be built with no console. dev.html loads
// it ahead of page.js. It is not packed into the app.
//
// connect.mock holds scenario(), which puts the player in each state the page draws (playing,
// paused, buffering, unavailable, error, signedOut, quietReconnect, reconnectScreen, reconnected, reconnecting,
// retry, pairing, unpaired and the version 4 ones: queue-edit, elsewhere, episode, sleep, pair-code), plus
// the lyrics it answers from, mock.lyricsMode(), mock.pairingCode() and mock.commandFailed(). The snapshot's keys are the
// app's and nothing else.
//
// Version 4: the queue has uids and providers, devices have volumes, transfer() moves playback to a
// device and back, the sleep timer counts down and pauses, and pairWithCode() gives a code that
// runs out after CODE_MS.
//
// Lyrics come as the app sends them: lyricsState loading with each new track, then lyrics and
// lyricsState ready, or lyricsState none, error, failed or refused. mock:3's are sent unsynced.
//
// URL switches: ?auto=0 holds every timer (no pairing delay, no return from buffering, catalog
// answers wait for mock.catalog.flush()) so a test can step the states by hand; ?scenario=<name> runs
// a scenario at load, and ?installed=<name> runs one before page.js installs, as for a page that loads mid-state. For the catalog: ?liked=<n> liked songs (120 by default), ?empty=1 an empty
// library, ?catalog=error or unavailable answers that way, ?refuse=<kinds> refuses only those, and ?art=1 gives items i.scdn.co art urls
// that don't exist, for a test that serves them itself. ?lyrics=error answers every track's lyrics
// with an error, ?lyrics=failed and ?lyrics=refused with those states, and ?lyrics=hold keeps them
// until mock.flushLyrics(). ?app=0 leaves window.wiiu.app out. ?community=1 adds window.wiiu.community
// at version 4, with pending and the wiiucommunitypending event; ?community=1&revival= has no revival.
(function (global) {
    "use strict";
    var baseTracks = [
        { id: "mock:1", title: "Copper Hours", artist: "Marlow Vale", album: "Glasshouse Weather", artUrl: "", durationMs: 214000 },
        { id: "mock:2", title: "Paper Lanterns Down the Stairs", artist: "The Tin Orchard", album: "Small Kingdoms", artUrl: "", durationMs: 187000 },
        { id: "mock:3", title: "Static Bloom", artist: "Ines Okafor-Ray", album: "Night Shift Botany", artUrl: "", durationMs: 241000 },
        { id: "mock:4", title: "Seven Bridges Too Late", artist: "Harbor and Hale", album: "Low Tide Almanac", artUrl: "", durationMs: 198000 },
        { id: "mock:5", title: "Mint and Gasoline", artist: "Dru Valcourt", album: "Weekend Engines", artUrl: "", durationMs: 176000 },
        { id: "mock:6", title: "Slow Orbit", artist: "Marlow Vale", album: "Glasshouse Weather", artUrl: "", durationMs: 262000 },
        { id: "mock:7", title: "Kettle Song for Nobody", artist: "The Tin Orchard", album: "Small Kingdoms", artUrl: "", durationMs: 153000 }
    ];
    // ?emoji=1 puts emoji in the first track, its first lyric line, the first playlist and a device, as
    // Spotify sends them.
    var emojiText = /[?&]emoji=1\b/.test((global.location && global.location.search) || "");
    if (emojiText) {
        baseTracks[0].title = "Copper \uD83D\uDD25Hours \uD83D\uDC4D\uD83C\uDFFD";
        baseTracks[0].artist = "\uD83C\uDDFA\uD83C\uDDF8 Marlow Vale";
        baseTracks[0].album = "Glasshouse Weather \uD83D\uDC68\u200D\uD83D\uDC69\u200D\uD83D\uDC67\u200D\uD83D\uDC66 \u00a9 2026";
    }

    // The artist and album uris of the invented tracks, 22 characters like a real id.
    function mockUri(kind, name) {
        return "spotify:" + kind + ":" + (name.replace(/[^A-Za-z0-9]/g, "") + "0000000000000000000000").slice(0, 22);
    }
    baseTracks.forEach(function (t) {
        t.artistUri = mockUri("artist", t.artist);
        t.albumUri = mockUri("album", t.album);
    });

    // Invented lines, one per 15 s from 10 s. The last three tracks have none, for the empty state.
    function timed(lines) {
        return lines.map(function (text, i) { return { t: 10000 + 15000 * i, text: text }; });
    }
    // ?fastLyrics=1: mock:1 and mock:2 start with lines 120 ms apart, the last two at the same time,
    // then one every 15 s from 10 s.
    if (/[?&]fastLyrics=1\b/.test((global.location && global.location.search) || "")) {
        var timedSlow = timed;
        timed = function (lines) {
            var fast = [1000, 1120, 1240, 1360, 1480, 1480].map(function (t, i) { return { t: t, text: "Quick line " + (i + 1) }; });
            return fast.concat(timedSlow(lines));
        };
    }
    // ?songLyrics=1: mock:1 has 48 lines from 10 s, short ones and ones that wrap, with gaps from
    // 2.4 s down to 450 ms and two pairs under 600 ms in every eight.
    function songLines() {
        var gaps = [2400, 1800, 550, 900, 3000, 450, 1200, 2000];
        var words = ["Lips in the window", "Hips say watch me while I get them, under every light on the avenue tonight",
            "Oh", "Paper cups and ticket stubs", "Somebody calls my name across the parking lot and I keep walking",
            "Hey", "Neon on the wet street", "All the way down to the river where the last bus turns around"];
        var out = [], t = 10000;
        for (var i = 0; i < 48; i++) {
            out.push({ t: t, text: words[i % words.length] + " " + (i + 1) });
            t += gaps[i % gaps.length];
        }
        return out;
    }
    var lyrics = {
        "mock:1": /[?&]songLyrics=1\b/.test((global.location && global.location.search) || "") ? songLines() : timed([
            "Seven copper hours on the windowsill",
            "Each one ticking out of tune",
            "I traded my umbrella for a map of the moon",
            "The pigeons held a meeting on the roof",
            "Nobody took the minutes",
            "So I wrote them in the steam on the glass",
            "Then the bus came by with its lights on low",
            "Carrying a hundred sleeping coats",
            "Copper hours, copper hours",
            "Spend me slowly, spend me soon"
        ]),
        "mock:2": timed([
            "We folded the evening into paper boats",
            "Set them down the staircase one by one",
            "Third floor laughed and the second floor sighed",
            "The landlord counted the wind in the hall",
            "Little flames in a row",
            "Going down where the cold things go",
            "Someone left a spoon in the song",
            "We let it ring until the morning",
            "Paper lanterns, paper lanterns",
            "Light the way for everyone"
        ]),
        "mock:3": timed([
            "A radio grew in the garden bed",
            "Antennas opening like tulips",
            "It only played the hum of the fridge",
            "And a woman reading numbers slow",
            "I watered it with lemonade",
            "It bloomed in a shade of blue static",
            "The neighbors brought their folding chairs",
            "We listened to the weather of nowhere",
            "Static bloom, static bloom",
            "Keep your petals tuned to me"
        ]),
        "mock:4": timed([
            "There are seven bridges on the way to you",
            "I took the one with the broken lamp",
            "A fisherman sold me a cup of fog",
            "Said it keeps for a day and a half",
            "By the fourth bridge the river had my name",
            "By the fifth it forgot it again",
            "The sixth was only a rumor of boards",
            "The seventh was closed for the night",
            "Seven bridges, seven bridges",
            "Too late and still on my way"
        ])
    };
    if (emojiText)
        lyrics["mock:1"][0].text = "\uD83C\uDFB5 " + lyrics["mock:1"][0].text + " \u2764\uFE0F";

    var model = {
        state: "unpaired", pairingText: null, track: null, positionMs: 0, queue: [],
        shuffle: false, repeat: "off", error: null, devices: [], liked: {}, queueAt: -1, elsewhere: null,
        sleep: { mode: "off", endsInMs: 0, minutes: 0 }, pairingCode: null,
        deviceName: "Nintendo Wii U", retryInMs: 0,
        settings: { quality: 160, normalize: true, lyrics: true, gamepad: false, soundsForced: /[?&]soundsForced=1\b/.test((global.location && global.location.search) || ""), kept: false, locked: [] },
        account: "", loginSaveFailed: false, playback: "unpaired"
    };
    // ?loginFail=1: the card won't take the login, so every sign-in says it wasn't saved, as in the app.
    var loginFail = /[?&]loginFail=1\b/.test((global.location && global.location.search) || "");
    var lockedMatch = /[?&]locked=([a-z,]+)/.exec((global.location && global.location.search) || "");
    if (lockedMatch) model.settings.locked = lockedMatch[1].split(",");
    // ?leadEnv=<value> stands for LYRIC_LEAD_MS in env.txt; the app sends lyricLeadMs only when it is not 500.
    var leadEnv = /[?&]leadEnv=(-?\d{1,5})\b/.exec((global.location && global.location.search) || "");
    if (leadEnv) model.settings.lyricLeadMs = parseInt(leadEnv[1], 10);
    // ?kept=1&quality=320 starts as the app does when settings.txt already holds a quality.
    var keptMatch = /[?&]kept=1\b/.test((global.location && global.location.search) || ""), qualityMatch = /[?&]quality=(96|160|320)\b/.exec((global.location && global.location.search) || "");
    if (keptMatch) model.settings.kept = true;
    if (qualityMatch) model.settings.quality = +qualityMatch[1];
    var otherDevices = [
        { id: "d1", name: emojiText ? "Living Room Speaker \uD83D\uDD0A" : "Living Room Speaker", kind: "speaker", active: false, volume: 40 },
        { id: "d2", name: "Kitchen Display", kind: "screen", active: false, volume: null },
        { id: "d3", name: "Desktop Computer", kind: "computer", active: false, volume: 80 }
    ];
    var episode = { id: "mock:ep1", title: "Episode 41: The Kettle Question", artist: "Pell Mercer", album: "", artUrl: "", durationMs: 1800000,
        kind: "episode", show: "The Long Kettle Hour",
        description: "This week Pell asks whether a kettle ever boils for nobody, and three listeners write in with their theories.\n\n" +
            "Topics: the quiet minute before the whistle, a brief history of the tin lid, and what to do with a very old teapot.\n\nThanks to everyone who sent a postcard." };
    var queuedExtras = [
        { id: "mock:q1", title: "Porch Light Parade", artist: "Pell Mercer", album: "Loose Ends", artUrl: "", durationMs: 201000 },
        { id: "mock:q2", title: "Gravel Choir", artist: "Okra Moon Band", album: "Loose Ends", artUrl: "", durationMs: 188000 },
        { id: "mock:q3", title: "Lemon Ferry", artist: "Lantern Pact", album: "Loose Ends", artUrl: "", durationMs: 232000 }
    ];
    // The player's own list: each entry has a uid, "queue" or "context" as its provider, and a kind.
    var uidSeq = 0;
    function entry(t, prov) {
        return { id: t.id, title: t.title, artist: t.artist, album: t.album, artistUri: t.artistUri || "", albumUri: t.albumUri || "", artUrl: t.artUrl, thumbUrl: t.thumbUrl || "", durationMs: t.durationMs, uid: "u" + (++uidSeq),
            prov: prov || "context", kind: t.kind || "track", show: t.show || "", description: t.description || "" };
    }
    // ?covers=1 gives every track a cover and a thumb, as data: pictures that differ by id, the way the app's urls do.
    function coverFor(id, size) {
        var hue = 0, i;
        for (i = 0; i < id.length; i++) hue = (hue * 31 + id.charCodeAt(i)) % 360;
        return "data:image/svg+xml," + encodeURIComponent('<svg xmlns="http://www.w3.org/2000/svg" width="' + size + '" height="' + size + '"><rect width="100%" height="100%" fill="hsl(' + hue + ',70%,45%)"/></svg>');
    }
    if (/[?&]covers=1\b/.test((global.location && global.location.search) || "")) {
        baseTracks.concat(queuedExtras).forEach(function (t) { t.artUrl = coverFor(t.id, 300); t.thumbUrl = coverFor(t.id, 64); });
    }
    function fresh(list, prov) { return list.map(function (t) { return entry(t, prov); }); }
    // An entry as the snapshot has it: the playing one has no provider and the notes.
    function view(t, playing) {
        return { id: t.id, title: t.title, artist: t.artist, album: t.album, artistUri: t.artistUri || "", albumUri: t.albumUri || "", artUrl: t.artUrl, thumbUrl: t.thumbUrl, durationMs: t.durationMs, uid: t.uid,
            provider: playing ? "" : t.prov, kind: t.kind, show: t.show, description: playing ? t.description : "" };
    }
    var tracks = fresh(baseTracks);
    var index = 0;
    var connect = { version: 6, onevent: null };
    var query = (global.location && global.location.search) || "";
    // The host's position serial: up on every seek and every load, as the app counts it.
    var positionSerial = 0;
    var auto = !/[?&]auto=0\b/.test(query);
    var pending = [];

    function emit(type, detail) {
        if (typeof connect.onevent == "function")
            setTimeout(function () { connect.onevent(type, detail); }, 0);
    }
    function copy(value) { return JSON.parse(JSON.stringify(value)); }
    function later(fn, ms) {
        if (auto)
            pending.push(setTimeout(fn, ms));
    }
    var retryNowCalls = 0;
    function cancelLater() {
        while (pending.length)
            clearTimeout(pending.pop());
    }
    var signedInAs = "wiiu_listener";
    function setState(state) {
        if (state != "reconnecting")
            model.playback = state;
        if (model.state != state) {
            model.state = state;
            emit("state", { state: state });
        }
        if (model.pairingCode && state != "pairing" && state != "unpaired") {
            model.pairingCode = null;
            emit("pairingCode", { pairingCode: null });
        }
        // Signed in, the account's other devices and its liked songs show up.
        var signedIn = state != "unpaired" && state != "pairing" && state != "connecting";
        var who = signedIn ? signedInAs : "";
        if (model.account != who) {
            model.account = who;
            model.loginSaveFailed = !!who && loginFail;
            emit("account", { account: who, loginSaveFailed: model.loginSaveFailed });
        }
        if (signedIn != (model.devices.length > 0)) {
            model.devices = signedIn ? copy(otherDevices) : [];
            model.liked = signedIn ? { "mock:2": true, "mock:5": true } : {};
            emit("devices", { devices: copy(model.devices) });
            emit("liked", { liked: copy(model.liked) });
        }
    }
    function setError(text, retryInMs) {
        model.error = text;
        model.retryInMs = retryInMs || 0;
        emit("error", { error: text, retryInMs: model.retryInMs });
    }
    // The queue event: every entry, and where the playing one is.
    function syncQueue() {
        model.queue = tracks.map(function (t, i) { return view(t, i == index); });
        model.queueAt = tracks.length ? index : -1;
        emit("queue", { queue: copy(model.queue), at: model.queueAt });
    }
    function load(i) {
        index = i;
        model.track = view(tracks[i], true);
        model.positionMs = 0;
        positionSerial++;
        emit("track", { track: copy(model.track) });
        emit("position", { positionMs: 0, durationMs: model.track.durationMs, serial: positionSerial });
        syncQueue();
        if (model.track.kind != "episode")
            askLyrics(model.track.id);
        askVideo(model.track.id);
    }

    // Music videos, as the app sends them with CONNECT_VIDEO=1, which ?video=1 stands for. Without
    // it the app is silent about video and video() is refused. mock:1 and mock:4 have a video the
    // app has a stream for (videoState ready), mock:2 has one it can't play (marked), the rest none.
    // The stream comes when video(true) asks, from ?videosrc= or a name with no file behind it.
    var VIDEO_MS = 600;
    var VIDEO_READY = { "mock:1": true, "mock:4": true, "mock:long": true };
    var VIDEO_MARKED = { "mock:2": true };
    var videoOn = /[?&]video=1\b/.test(query);
    var videoSrc = (/[?&]videosrc=([^&]+)/.exec(query) || [])[1] || "invented-video.mp4";
    var videoCalls = [];
    // ?videofs=0 stands for CONNECT_VIDEO_FULLSCREEN=0. A track the page's own next, previous, playContext or playQueued
    // loads is not "auto"; the scenarios' loads and mock.phoneSkip() are, as a transfer or the phone would be.
    // ?videoauto=0 makes every load but phoneSkip()'s count as the page's own, so no video opens by itself.
    var videoFullscreen = !/[?&]videofs=0\b/.test(query), videoAutoOk = !/[?&]videoauto=0\b/.test(query), localLoad = false, phoneLoad = false;
    // ?renditions=1080p,720p,480p gives the stream a list to pick from; videoQuality(label) answers with the stream again.
    var videoRenditions = decodeURIComponent((/[?&]renditions=([^&]*)/.exec(query) || [])[1] || "").split(",").filter(Boolean);
    var videoQuality = "Auto", qualityCalls = [];
    function videoStream() {
        var d = { trackId: model.track.id, url: decodeURIComponent(videoSrc), mime: "video/mp4" };
        if (videoRenditions.length) { d.renditions = videoRenditions.slice(); d.quality = videoQuality; }
        emit("videoStream", d);
    }
    function askVideo(id) {
        if (!videoOn)
            return;
        var state = VIDEO_READY[id] ? "ready" : VIDEO_MARKED[id] ? "marked" : "none", own = localLoad || (!videoAutoOk && !phoneLoad);
        var detail = { trackId: id, state: state, fullscreen: videoFullscreen, auto: !own };
        if (auto)
            setTimeout(function () { emit("videoState", detail); }, VIDEO_MS);
        else
            emit("videoState", detail);
    }

    // Lyrics answers come LYRICS_MS after the track, at once with ?auto=0, or wait for
    // mock.flushLyrics() in "hold". Each is for the track it was asked for, even after a skip.
    var LYRICS_MS = 400;
    var UNSYNCED = { "mock:3": true };
    var lyricsMode = (/[?&]lyrics=(error|failed|refused|hold)\b/.exec(query) || [])[1] || "ok";
    var lyricsHeld = [];
    function askLyrics(id) {
        emit("lyricsState", { trackId: id, state: "loading" });
        if (lyricsMode == "hold")
            lyricsHeld.push(id);
        else if (auto)
            setTimeout(function () { answerLyrics(id); }, LYRICS_MS);
        else
            answerLyrics(id);
    }
    function answerLyrics(id) {
        if (lyricsMode == "error" || lyricsMode == "failed" || lyricsMode == "refused") {
            emit("lyricsState", { trackId: id, state: lyricsMode });
            return;
        }
        var lines = lyrics[id];
        if (!lines) {
            emit("lyricsState", { trackId: id, state: "none" });
            return;
        }
        var synced = !UNSYNCED[id];
        emit("lyrics", {
            trackId: id, sync: synced ? "line" : "unsynced", synced: synced, provider: "Invented Lyrics Ltd", language: "en", rtl: false,
            lines: lines.map(function (l) { return { t: synced ? l.t : 0, text: l.text }; })
        });
        emit("lyricsState", { trackId: id, state: "ready" });
    }
    function step(delta) {
        var next = index + delta;
        if (next < 0 || next >= tracks.length) {
            if (model.repeat == "off" && delta > 0) {
                load(0);
                setState("idle");
                return;
            }
            next = (next + tracks.length) % tracks.length;
        }
        load(next);
    }
    var connected = function () {
        return model.state == "idle" || model.state == "playing" || model.state == "paused" ||
            model.state == "buffering" || model.state == "unavailable" || model.state == "reconnecting";
    };

    var sleepEnds = 0;
    function sleepModel() {
        return { mode: model.sleep.mode, endsInMs: model.sleep.mode == "timer" ? Math.max(0, sleepEnds - Date.now()) : 0, minutes: model.sleep.minutes };
    }
    var CODE_MS = 90000;
    var codeEnds = 0, codeSeq = 0, codeTimer = 0;
    function codeModel() {
        var c = copy(model.pairingCode);
        if (c)
            c.expiresInMs = c.status == "waiting" ? Math.max(0, codeEnds - Date.now()) : 0;
        return c;
    }
    Object.defineProperty(connect, "snapshot", { get: function () {
        var s = copy(model);
        s.sleep = sleepModel();
        s.pairingCode = codeModel();
        return s;
    } });
    connect.play = function () {
        if (model.elsewhere) return false;
        if (model.state == "paused" || (model.state == "idle" && model.track)) {
            setState("playing");
            return true;
        }
        return false;
    };
    connect.pause = function () { if (model.elsewhere || model.state != "playing") return false; setState("paused"); return true; };
    connect.seek = function (ms) {
        if (!(ms >= 0 && ms <= 86400000) || !connected() || !model.track || model.elsewhere) return false;
        model.positionMs = Math.min(ms, model.track.durationMs);
        positionSerial++;
        emit("position", { positionMs: model.positionMs, durationMs: model.track.durationMs, serial: positionSerial });
        return true;
    };
    connect.next = function () { if (!connected() || model.elsewhere) return false; step(1); return true; };
    connect.previous = function () { if (!connected() || model.elsewhere) return false; step(-1); return true; };
    connect.shuffle = function (on) { model.shuffle = !!on; emit("mode", { shuffle: model.shuffle, repeat: model.repeat }); return true; };
    connect.repeat = function (mode) {
        if (mode != "off" && mode != "context" && mode != "track") return false;
        model.repeat = mode;
        emit("mode", { shuffle: model.shuffle, repeat: mode });
        return true;
    };
    connect.like = function (id, on) {
        if (typeof id != "string" || !id || !model.devices.length) return false;
        // Unliking also takes it out of the saved library.
        if (on) model.liked[id] = true;
        else { delete model.liked[id]; delete saved[id]; }
        emit("liked", { liked: copy(model.liked) });
        return true;
    };
    // Shows (true) or stops (false) the playing track's video; refused unless the app has video on.
    connect.video = function (on) {
        if (!videoOn)
            return false;
        videoCalls.push(!!on);
        if (on && model.track && VIDEO_READY[model.track.id])
            videoStream();
        return true;
    };
    connect.videoQuality = function (label) {
        if (!videoOn || !videoRenditions.length || (label != "Auto" && videoRenditions.indexOf(label) < 0))
            return false;
        qualityCalls.push(label);
        videoQuality = label;
        if (model.track && VIDEO_READY[model.track.id])
            videoStream();
        return true;
    };
    // Ends the wait on the error screen: the app tries to sign in at once.
    connect.retryNow = function () {
        retryNowCalls++;
        if (model.state != "error" || !model.retryInMs)
            return true;
        cancelLater();
        setError(null);
        setState("connecting");
        return true;
    };
    connect.forgetAccount = function () {
        cancelLater();
        clearTimeout(codeTimer);
        setState("unpaired");
        model.track = null;
        model.queue = [];
        model.queueAt = -1;
        model.positionMs = 0;
        model.pairingText = null;
        model.error = null;
        model.elsewhere = null;
        model.sleep = { mode: "off", endsInMs: 0, minutes: 0 };
        model.pairingCode = null;
        emit("queue", { queue: [], at: -1 });
        emit("elsewhere", { elsewhere: null });
        emit("sleep", { sleep: sleepModel() });
        emit("pairingCode", { pairingCode: null });
        emit("track", { track: null });
        emit("pairing", { text: null });
        emit("error", { error: null, retryInMs: 0 });
        return true;
    };

    // For the dev page: what the app does when it starts and when a phone pairs.
    connect.fakeStartPairing = function () {
        setState("pairing");
        model.pairingText = "Open Spotify on your phone and choose Nintendo Wii U";
        emit("pairing", { text: model.pairingText });
    };
    connect.fakePhonePaired = function () {
        setState("idle");
        model.pairingText = null;
        tracks = fresh(baseTracks);
        emit("pairing", { text: null });
        load(0);
    };

    // Version 4: queue editing, transfer, the sleep timer and the pairing code.
    function validUri(uri) { return typeof uri == "string" && uri.length > 8 && uri.length <= 256 && uri.indexOf("spotify:") == 0; }
    function validUid(uid) { return typeof uid == "string" && uid.length > 0 && uid.length <= 64; }
    function at(uid) {
        for (var i = 0; i < tracks.length; i++)
            if (tracks[i].uid == uid)
                return i;
        return -1;
    }
    function playing() { return !!model.track && (model.state == "playing" || model.state == "paused" || model.state == "buffering"); }
    // A new queued entry goes after the ones already queued.
    function queueIn(t, where) {
        var at = index + 1;
        if (!where)
            while (at < tracks.length && tracks[at].prov == "queue")
                at++;
        tracks.splice(at, 0, t);
        syncQueue();
    }
    function uriEntry(uri) {
        var t = cat.byUri[uri];
        if (uri.indexOf("spotify:episode:") == 0)
            return entry(t ? { id: uri, title: t.title, artist: "", album: "", artUrl: "", durationMs: t.durationMs, kind: "episode", show: "The Long Kettle Hour" } :
                { id: uri, title: "Queued episode", artist: "", album: "", artUrl: "", durationMs: 1800000, kind: "episode", show: "The Long Kettle Hour" }, "queue");
        return entry(t ? playerTrack(t) : { id: uri, title: "Queued track", artist: "", album: "", artUrl: "", durationMs: 180000 }, "queue");
    }
    connect.playNext = function (uri) {
        if (!validUri(uri) || !playing() || model.elsewhere) return false;
        queueIn(uriEntry(uri), "next");
        return true;
    };
    connect.removeFromQueue = function (uid) {
        var i = validUid(uid) ? at(uid) : -1;
        if (i < 0 || i == index) return false;
        tracks.splice(i, 1);
        if (i < index) index--;
        syncQueue();
        return true;
    };
    connect.moveInQueue = function (uid, places) {
        var i = validUid(uid) ? at(uid) : -1;
        if (i < 0 || i == index || typeof places != "number" || places % 1 || places == 0 || Math.abs(places) > 80) return false;
        var group = [];
        for (var k = index + 1; k < tracks.length; k++)
            if (tracks[k].prov == tracks[i].prov)
                group.push(k);
        var from = group.indexOf(i), to = Math.max(0, Math.min(group.length - 1, from + places));
        if (from < 0 || to == from) return false;
        tracks.splice(group[to], 0, tracks.splice(i, 1)[0]);
        syncQueue();
        return true;
    };
    connect.clearQueue = function () {
        for (var i = tracks.length - 1; i > index; i--)
            if (tracks[i].prov == "queue")
                tracks.splice(i, 1);
        syncQueue();
        return true;
    };
    // Plays an entry now: the queued ones it jumps over are used up.
    connect.playQueued = function (uid) {
        var i = validUid(uid) ? at(uid) : -1;
        if (i < 0 || i == index || !connected() || model.elsewhere) return false;
        for (var k = i - 1; k > index; k--)
            if (tracks[k].prov == "queue") {
                tracks.splice(k, 1);
                i--;
            }
        if (model.error)
            setError(null);
        load(i);
        setState("playing");
        return true;
    };
    function emitDevices() { emit("devices", { devices: copy(model.devices) }); }
    connect.transfer = function (deviceId) {
        if (deviceId === undefined || deviceId === null) deviceId = "";
        if (typeof deviceId != "string" || deviceId.length > 128 || !connected()) return false;
        var i;
        if (deviceId == "") {
            model.elsewhere = null;
            for (i = 0; i < model.devices.length; i++)
                model.devices[i].active = false;
            emitDevices();
            emit("elsewhere", { elsewhere: null });
            setState("playing");
            return true;
        }
        var device = null;
        for (i = 0; i < model.devices.length; i++) {
            model.devices[i].active = model.devices[i].id == deviceId;
            if (model.devices[i].active)
                device = model.devices[i];
        }
        if (!device) return false;
        model.elsewhere = { deviceId: device.id, deviceName: device.name, deviceKind: device.kind, track: model.track ? view(tracks[index], true) : null, paused: false };
        emitDevices();
        emit("elsewhere", { elsewhere: copy(model.elsewhere) });
        setState("idle");
        return true;
    };
    function sleepFire() {
        model.sleep = { mode: "off", endsInMs: 0, minutes: 0 };
        emit("sleep", { sleep: sleepModel() });
        if (model.state == "playing")
            setState("paused");
    }
    // The app's quality, loudness, lyrics and display mode. A name env.txt sets is refused, as in the app.
    connect.setSetting = function (name, value) {
        var shown = model.settings;
        if (typeof name != "string" || typeof value != "number" || shown.locked.indexOf(name) >= 0) return false;
        if (name == "quality" && (value == 96 || value == 160 || value == 320)) shown.quality = value;
        else if ((name == "normalize" || name == "lyrics" || name == "gamepad") && (value === 0 || value === 1)) shown[name] = value === 1;
        else return false;
        // ?settingsFail=1: settings.txt can't be written, so kept goes and the change fails as not
        // saved, as in the app.
        var fails = /[?&]settingsFail=1\b/.test((global.location && global.location.search) || "");
        shown.kept = !fails;
        emit("settings", { settings: copy(shown) });
        if (fails) emit("commandFailed", { command: "setSetting", reason: "not-saved" });
        return true;
    };
    connect.sleepTimer = function (minutes) {
        if (typeof minutes != "number" || minutes % 1 || !(minutes == -1 || (minutes >= 0 && minutes <= 180)) || !connected()) return false;
        if (minutes == 0) {
            model.sleep = { mode: "off", endsInMs: 0, minutes: 0 };
        } else if (minutes == -1) {
            model.sleep = { mode: "track", endsInMs: 0, minutes: 0 };
        } else {
            sleepEnds = Date.now() + minutes * 60000;
            model.sleep = { mode: "timer", endsInMs: minutes * 60000, minutes: minutes };
        }
        emit("sleep", { sleep: sleepModel() });
        return true;
    };
    // A code like ABCD-EFGH, a different one each time.
    function newCode() {
        var set = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789", a = "", b = "";
        for (var i = 0; i < 4; i++) {
            a += set.charAt((codeSeq * 7 + i * 5 + 3) % set.length);
            b += set.charAt((codeSeq * 11 + i * 9 + 1) % set.length);
        }
        return a + "-" + b;
    }
    function setCode(status) {
        if (status == "error") {
            model.pairingCode = { code: "", url: "", link: "", expiresInMs: 0, status: "error" };
        } else if (status == "expired" && model.pairingCode) {
            model.pairingCode.status = "expired";
        } else if (status == "waiting") {
            codeSeq++;
            var code = newCode();
            codeEnds = Date.now() + CODE_MS;
            model.pairingCode = { code: code, url: "spotify.com/pair", link: "https://spotify.com/pair?code=" + code.replace("-", ""), expiresInMs: CODE_MS, status: "waiting" };
            clearTimeout(codeTimer);
            codeTimer = setTimeout(function () { if (model.pairingCode && model.pairingCode.status == "waiting") setCode("expired"); }, CODE_MS);
            pending.push(codeTimer);
        }
        emit("pairingCode", { pairingCode: codeModel() });
    }
    connect.pairWithCode = function (on) {
        if (on === undefined) on = true;
        if (typeof on != "boolean" || connected() || model.state == "connecting") return false;
        clearTimeout(codeTimer);
        if (on) {
            setCode("waiting");
        } else {
            model.pairingCode = null;
            emit("pairingCode", { pairingCode: null });
        }
        return true;
    };

    function ensurePlaying() {
        if (!connected())
            connect.fakePhonePaired();
        if (model.error)
            setError(null);
        setState("playing");
    }
    var scenarios = {
        unpaired: function () { connect.forgetAccount(); },
        pairing: function () { connect.forgetAccount(); connect.fakeStartPairing(); },
        signedOut: function () {
            connect.forgetAccount();
            connect.fakeStartPairing();
            model.pairingText = "Signed out from your phone. Choose " + model.deviceName + " in Spotify on your phone.";
            emit("pairing", { text: model.pairingText });
        },
        playing: function () { ensurePlaying(); },
        paused: function () { ensurePlaying(); connect.pause(); },
        buffering: function () {
            ensurePlaying();
            setState("buffering");
            later(function () { setState("playing"); }, 3000);
        },
        long: function () {
            ensurePlaying();
            tracks = fresh([{ id: "mock:long", title: "The Extraordinarily Long and Winding Title of a Song That Keeps Going Past Any Reasonable Edge (Extended Anniversary Remaster 2013)", artist: "Marlow Vale, The Tin Orchard, Ines Okafor-Ray, Harbor and Hale and Dru Valcourt", album: "A Very Long Album Name That Also Refuses to Fit on One Line Anywhere", artUrl: "", durationMs: 214000 }].concat(baseTracks.slice(1)));
            load(0);
            setState("playing");
        },
        // The player skips a track it can't play, so the state returns on its own.
        unavailable: function () {
            ensurePlaying();
            setState("unavailable");
            setError("This track isn't available");
            later(function () { setError(null); step(1); setState("playing"); }, 2500);
        },
        // The service can't be reached: the app's driver says how long until it tries again.
        retry: function () {
            cancelLater();
            setState("error");
            setError("Can't reach the service.", 12000);
        },
        error: function () {
            cancelLater();
            setState("error");
            setError("The connection dropped. Check your network and try again.");
        },
        // The app's quiet reconnect: the track stays and the state reads reconnecting until it's back.
        quietReconnect: function () {
            ensurePlaying();
            setState("reconnecting");
            later(function () { setState("playing"); }, 3000);
        },
        // The reconnect screen with the track kept, as after the quiet reconnect's limit.
        reconnectScreen: function () {
            ensurePlaying();
            setState("connecting");
        },
        // Signed in again after either one, with the track it had.
        reconnected: function () {
            cancelLater();
            setState("playing");
        },
        "queue-edit": function () {
            ensurePlaying();
            tracks = fresh(baseTracks);
            queueIn(entry(queuedExtras[0], "queue"));
            queueIn(entry(queuedExtras[1], "queue"));
            queueIn(entry(queuedExtras[2], "queue"));
            load(0);
        },
        // A phone moved the music to another device: this console shows what it plays.
        elsewhere: function () {
            ensurePlaying();
            connect.transfer("d1");
        },
        episode: function () {
            ensurePlaying();
            tracks = fresh([episode].concat(baseTracks.slice(0, 3)));
            load(0);
            setState("playing");
        },
        sleep: function () {
            ensurePlaying();
            connect.sleepTimer(30);
        },
        "pair-code": function () {
            connect.forgetAccount();
            connect.fakeStartPairing();
            connect.pairWithCode(true);
        },
        // Another phone handed over its account: signing in again, as someone else.
        otherAccount: function () {
            ensurePlaying();
            setState("connecting");
            signedInAs = "other_listener";
            setState("idle");
        },
        reconnecting: function () {
            cancelLater();
            model.track = null;
            model.queue = [];
            model.queueAt = -1;
            setError(null);
            setState("connecting");
        },
        // Spotify refused this device's registration while it signs in again.
        refusedReconnect: function () {
            scenarios.reconnecting();
            setError("Spotify refused this device (status 403)");
        }
    };

    // Version 3: the catalog. Invented artists with albums, singles and tracks, liked songs, a
    // rootlist with folders, podcasts and radio. Everything is made from a seed, so the same ask gets
    // the same answer.
    var CDN = "https://i.scdn.co/image/";
    var B62 = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    var USER = "wiiufan";
    var WORDS_A = ["Copper", "Paper", "Slow", "Mint", "Kettle", "Static", "Gravel", "Lemon", "Velvet", "Rust", "Hollow", "Silver",
        "Tin", "Harbor", "Glass", "Pocket", "Lantern", "Salt"];
    var WORDS_B = ["Hours", "Lanterns", "Orbit", "Bloom", "Bridges", "Garden", "Signal", "Avenue", "Ferry", "Choir", "Fever", "Window",
        "Parade", "Weather", "Postcards", "Engines", "Almanac", "Kingdoms"];
    var ARTISTS = ["Marlow Vale", "The Tin Orchard", "Ines Okafor-Ray", "Harbor and Hale", "Dru Valcourt", "Pell Mercer", "Okra Moon Band",
        "Gully Thistlewood", "Lantern Pact", "Tamsin Oduya-Brook", "Nine Lamp Choir", "The Velvet Parsnips"];
    function seedHash(text) {
        var h = 2166136261;
        for (var i = 0; i < text.length; i++)
            h = Math.imul(h ^ text.charCodeAt(i), 16777619) >>> 0;
        return h;
    }
    function chars(seed, n, set) {
        var h = seedHash(seed), out = "";
        for (var i = 0; i < n; i++) {
            h = (Math.imul(h, 1103515245) + 12345) >>> 0;
            out += set.charAt((h >>> 8) % set.length);
        }
        return out;
    }
    function uriFor(kind, seed) { return "spotify:" + kind + ":" + chars(kind + ":" + seed, 22, B62); }
    function word(list, n) { return list[n % list.length]; }
    function pics(seed) {
        return withArt ? { art: CDN + chars("art:" + seed, 40, "0123456789abcdef"), thumb: CDN + chars("thumb:" + seed, 40, "0123456789abcdef") } : { art: "", thumb: "" };
    }
    var withArt = /[?&]art=1\b/.test(query);
    var empty = /[?&]empty=1\b/.test(query);
    var likedCount = /[?&]liked=(\d+)/.exec(query);
    likedCount = empty ? 0 : likedCount ? Math.min(5000, +likedCount[1]) : 120;

    var cat = { artists: [], albums: [], tracks: [], shows: [], rootlist: [], byUri: {}, likedOrder: [] };
    var saved = {};
    function addTo(map, thing) { map[thing.uri] = thing; return thing; }
    (function build() {
        var a, k, t;
        for (a = 0; a < ARTISTS.length; a++) {
            var artist = addTo(cat.byUri, { type: "artist", uri: uriFor("artist", a), title: ARTISTS[a], albums: [], singles: [], top: [], related: [] });
            for (k = 0; k < 5; k++) {
                var n = a * 5 + k, single = k >= 3;
                var album = addTo(cat.byUri, { type: "album", uri: uriFor("album", n), artist: artist.title, artistUri: artist.uri,
                    title: word(WORDS_A, n * 7 + 3) + " " + word(WORDS_B, n * 5 + 1), year: String(2009 + n % 9),
                    albumType: single ? "single" : k == 2 ? "ep" : n % 11 == 4 ? "compilation" : "album", tracks: [] });
                var count = single ? 1 + n % 2 : k == 2 ? 4 : 7 + n % 5;
                for (t = 0; t < count; t++) {
                    var m = n * 13 + t;
                    var track = addTo(cat.byUri, { type: "track", uri: uriFor("track", n + ":" + t), artist: artist.title, artistUri: artist.uri,
                        title: single && t == 0 ? album.title : word(WORDS_A, m * 3 + 1) + " " + word(WORDS_B, m * 7 + 2),
                        album: album.title, albumUri: album.uri, seed: n + ":" + t, durationMs: 140000 + (m * 7919) % 160000, playable: m % 17 != 5 });
                    album.tracks.push(track);
                    cat.tracks.push(track);
                }
                (single ? artist.singles : artist.albums).push(album);
                cat.albums.push(album);
            }
            cat.artists.push(artist);
        }
        for (a = 0; a < cat.artists.length; a++) {
            var ar = cat.artists[a], all = ar.albums.concat(ar.singles);
            for (t = 0; ar.top.length < 10 && t < 3; t++)
                for (k = 0; k < all.length && ar.top.length < 10; k++)
                    if (all[k].tracks[t])
                        ar.top.push(all[k].tracks[t]);
            for (k = 1; k <= 4; k++)
                ar.related.push(cat.artists[(a + k * 3) % cat.artists.length]);
        }
        // The rootlist, in order: [type, title, songs, depth]. A folder's items follow it one deeper.
        var root = [["playlist", "Road Tape", 26, 0], ["playlist", "Quiet Mornings", 41, 0], ["folder", "Weekend", 0, 0],
            ["playlist", "Saturday Chores", 18, 1], ["folder", "Late", 0, 1], ["playlist", "Night Bus", 22, 2], ["playlist", "Sunday Slow", 15, 1],
            ["playlist", "Everything Mix", 300, 0], ["playlist", "Workshop Radio", 64, 0], ["playlist", "Kitchen Floor Dancing", 33, 0]];
        for (var p = 0; p < root.length; p++) {
            var r = root[p];
            var entry = { type: r[0], uri: r[0] == "folder" ? "spotify:user:" + USER + ":folder:" + chars("folder:" + p, 16, "0123456789abcdef") : uriFor("playlist", p),
                title: r[1], depth: r[3], owner: USER, description: r[0] == "playlist" ? "Made on a rainy afternoon" : "", tracks: [] };
            for (t = 0; t < r[2]; t++)
                entry.tracks.push(cat.tracks[(p * 31 + t * 7) % cat.tracks.length]);
            if (emojiText && p == 0) {
                entry.title = "EDM 2026 \uD83C\uDF89";
                entry.description = "Home is where the main stage is \uD83D\uDC99\uD83D\uDC99 featuring Martin Garrix";
            }
            cat.rootlist.push(addTo(cat.byUri, entry));
        }
        for (p = 0; p < cat.rootlist.length; p++)
            if (cat.rootlist[p].type == "folder")
                for (t = p + 1, cat.rootlist[p].count = 0; t < cat.rootlist.length && cat.rootlist[t].depth > cat.rootlist[p].depth; t++)
                    cat.rootlist[p].count++;
        var shows = [["The Long Kettle Hour", "Pell Mercer"], ["Garden Static", "Okra Moon Band"], ["Ferry Notes", "Harbor and Hale"]];
        for (var s = 0; s < shows.length; s++) {
            var show = addTo(cat.byUri, { type: "show", uri: uriFor("show", s), title: shows[s][0], publisher: shows[s][1],
                description: "Talk, mostly about nothing in particular", episodes: [] });
            for (t = 0; t < 40; t++)
                show.episodes.push(addTo(cat.byUri, { type: "episode", uri: uriFor("episode", s + ":" + t), title: "Episode " + (40 - t) + ": " +
                    word(WORDS_A, s * 5 + t) + " " + word(WORDS_B, t * 3 + s), durationMs: 1200000 + t * 61000,
                    date: "2016-" + ("0" + (12 - t % 12)).slice(-2) + "-" + ("0" + (1 + t % 28)).slice(-2), seed: "ep" + s + ":" + t }));
            cat.shows.push(show);
        }
        // Liked songs: the catalog's tracks, then made-up extras past them for a long list.
        for (t = 0; t < likedCount; t++) {
            var lt = cat.tracks[t];
            if (t >= cat.tracks.length)
                lt = addTo(cat.byUri, { type: "track", uri: uriFor("track", "extra:" + t), artist: word(ARTISTS, t), artistUri: uriFor("artist", t % ARTISTS.length),
                    title: word(WORDS_A, t) + " " + word(WORDS_B, t * 5 + 2) + " No. " + (t + 1), album: "Loose Ends", albumUri: uriFor("album", "extra"),
                    seed: "extra:" + t, durationMs: 150000 + (t * 7919) % 120000, playable: true });
            cat.likedOrder.push(lt);
            saved[lt.uri] = true;
        }
        if (!empty) {
            for (k = 0; k < cat.albums.length; k += 4)
                saved[cat.albums[k].uri] = true;
            for (k = 0; k < 8; k++)
                saved[cat.artists[k].uri] = true;
            for (k = 0; k < cat.shows.length; k++)
                saved[cat.shows[k].uri] = true;
        }
    })();
    var radios = {};

    function isLiked(uri) { return !!model.liked[uri] || !!saved[uri]; }
    function trackItem(t) {
        var p = pics(t.albumUri);
        return { type: "track", uri: t.uri, title: t.title, artist: t.artist, artistUri: t.artistUri, album: t.album, albumUri: t.albumUri,
            art: p.art, thumb: p.thumb, durationMs: t.durationMs, liked: isLiked(t.uri), playable: t.playable };
    }
    function albumItem(a) {
        var p = pics(a.uri);
        return { type: "album", uri: a.uri, title: a.title, artist: a.artist, year: a.year, art: p.art, thumb: p.thumb, liked: isLiked(a.uri) };
    }
    function artistItem(a) {
        var p = pics(a.uri);
        return { type: "artist", uri: a.uri, title: a.title, art: p.art, thumb: p.thumb, liked: isLiked(a.uri) };
    }
    function showItem(s) {
        var p = pics(s.uri);
        return { type: "show", uri: s.uri, title: s.title, publisher: s.publisher, art: p.art, thumb: p.thumb, liked: isLiked(s.uri) };
    }
    function rootItem(e) {
        if (e.type == "folder")
            return { type: "folder", uri: e.uri, title: e.title, count: e.count, depth: e.depth };
        var p = pics(e.uri);
        return { type: "playlist", uri: e.uri, title: e.title, owner: e.owner, count: e.tracks.length, art: p.art, thumb: p.thumb, depth: e.depth };
    }
    function episodeItem(e) {
        var p = pics(e.seed);
        return { type: "episode", uri: e.uri, title: e.title, durationMs: e.durationMs, date: e.date, art: p.art, thumb: p.thumb, playable: true };
    }
    function pageOf(all, offset, size, map, contextUri) {
        var part = all.slice(offset, offset + size), items = [];
        for (var i = 0; i < part.length; i++)
            items.push(map(part[i]));
        return { items: items, offset: offset, total: all.length, next: offset + size < all.length ? offset + size : null, contextUri: contextUri };
    }
    function likedTracks() {
        var out = [];
        for (var uri in model.liked)
            if (model.liked[uri] && cat.byUri[uri] && cat.byUri[uri].type == "track" && !saved[uri])
                out.push(cat.byUri[uri]);
        for (var i = 0; i < cat.likedOrder.length; i++)
            if (saved[cat.likedOrder[i].uri])
                out.push(cat.likedOrder[i]);
        return out;
    }
    function savedOf(list) {
        var out = [];
        for (var i = 0; i < list.length; i++)
            if (isLiked(list[i].uri))
                out.push(list[i]);
        return out;
    }
    function playlistOf(uri) {
        var p = radios[uri] || cat.byUri[uri];
        return p && p.type == "playlist" ? p : null;
    }
    function searchTracks(q) {
        var low = q.toLowerCase(), out = [];
        for (var i = 0; i < cat.tracks.length; i++) {
            var t = cat.tracks[i];
            if ((t.title + "\n" + t.artist + "\n" + t.album).toLowerCase().indexOf(low) >= 0)
                out.push(t);
        }
        return out;
    }
    function filterTitle(list, q, also) {
        var low = q.toLowerCase(), out = [];
        for (var i = 0; i < list.length; i++)
            if ((list[i].title + "\n" + (also ? list[i][also] : "")).toLowerCase().indexOf(low) >= 0)
                out.push(list[i]);
        return out;
    }
    // A track uri for the playing track, made up when the track is one of the starting seven.
    function playingUri() {
        var id = model.track && model.track.id;
        return !id ? "" : id.indexOf("spotify:track:") == 0 ? id : uriFor("track", "player:" + id);
    }
    function radioFor(trackUri) {
        var uri = "spotify:playlist:" + chars("radio:" + trackUri, 22, B62);
        if (!radios[uri]) {
            var t = cat.byUri[trackUri], title = t ? t.title : playingUri() == trackUri ? model.track.title : "this song";
            var r = { type: "playlist", uri: uri, title: "Radio from " + title, owner: "Spotify", description: "Songs like this one", tracks: [] };
            var start = seedHash(trackUri) % cat.tracks.length;
            for (var i = 0; i < 50; i++)
                r.tracks.push(cat.tracks[(start + i * 11) % cat.tracks.length]);
            radios[uri] = r;
        }
        return radios[uri];
    }
    function dataFor(kind, args, offset, q) {
        var uri = args.uri, thing = uri ? cat.byUri[uri] : null, p, d;
        if (kind == "liked") return pageOf(likedTracks(), offset, 50, trackItem, "spotify:user:" + USER + ":collection");
        if (kind == "albums") return pageOf(savedOf(cat.albums), offset, 50, albumItem, "");
        if (kind == "artists") return pageOf(savedOf(cat.artists), offset, 50, artistItem, "");
        if (kind == "shows") return pageOf(savedOf(cat.shows), offset, 50, showItem, "");
        if (kind == "playlists") return pageOf(empty ? [] : cat.rootlist, offset, 100, rootItem, "");
        if (kind == "playlist") {
            var pl = playlistOf(uri);
            if (!pl) return null;
            p = pics(pl.uri);
            d = pageOf(pl.tracks, offset, 50, trackItem, pl.uri);
            d.header = { uri: pl.uri, title: pl.title, owner: pl.owner, description: pl.description, art: p.art, count: pl.tracks.length };
            return d;
        }
        if (kind == "album") {
            if (!thing || thing.type != "album") return null;
            p = pics(thing.uri);
            d = pageOf(thing.tracks, 0, thing.tracks.length, trackItem, thing.uri);
            d.header = { uri: thing.uri, title: thing.title, artist: thing.artist, artistUri: thing.artistUri, year: thing.year, albumType: thing.albumType,
                art: p.art, liked: isLiked(thing.uri), count: thing.tracks.length };
            return d;
        }
        if (kind == "artist") {
            if (!thing || thing.type != "artist") return null;
            return { header: { uri: thing.uri, title: thing.title, art: pics(thing.uri).art, liked: isLiked(thing.uri) },
                topTracks: thing.top.map(trackItem), albums: thing.albums.map(albumItem), singles: thing.singles.map(albumItem),
                related: thing.related.map(artistItem), contextUri: thing.uri };
        }
        if (kind == "show") {
            if (!thing || thing.type != "show") return null;
            d = pageOf(thing.episodes, offset, 50, episodeItem, "");
            d.header = { uri: thing.uri, title: thing.title, publisher: thing.publisher, description: thing.description, art: pics(thing.uri).art, liked: isLiked(thing.uri) };
            return d;
        }
        if (kind == "search") {
            p = pageOf(searchTracks(q), offset, 50, trackItem, "spotify:search:" + q.replace(/ /g, "+"));
            d = { query: q, tracks: p.items, albums: offset ? [] : filterTitle(cat.albums, q, "artist").slice(0, 20).map(albumItem),
                artists: offset ? [] : filterTitle(cat.artists, q).slice(0, 20).map(artistItem), playlists: [], shows: [],
                offset: offset, next: p.next, contextUri: p.contextUri };
            return marked(d, ["playlists", "shows"]);
        }
        if (kind == "browse") {
            var shelves = [], lists = [];
            for (var i = 0; i < cat.rootlist.length && !empty; i++)
                if (cat.rootlist[i].type == "playlist")
                    lists.push(rootItem(cat.rootlist[i]));
            if (model.track && !/[?&]nobrowse=1\b/.test(query)) {
                var art = pics(playingUri());
                shelves.push({ id: "radio", title: "Radio", items: [{ type: "playlist", uri: playingUri(), title: "Radio from " + model.track.title,
                    owner: "Spotify", count: 50, art: art.art, thumb: art.thumb, depth: 0 }] });
            }
            shelves.push({ id: "playlists", title: "Your Playlists", items: lists.slice(0, 12) });
            shelves.push({ id: "albums", title: "Your Albums", items: savedOf(cat.albums).slice(0, 12).map(albumItem) });
            shelves.push({ id: "artists", title: "Artists You Follow", items: savedOf(cat.artists).slice(0, 12).map(artistItem) });
            return marked({ shelves: shelves.filter(function (s) { return s.items.length > 0; }) }, ["newReleases", "genres", "home"]);
        }
        if (kind == "radio")
            return uri.indexOf("spotify:track:") == 0 ? { uri: radioFor(uri).uri } : null;
        return null;
    }

    // Answers come CATALOG_MS after the ask, or wait for mock.catalog.flush() with ?auto=0.
    var CATALOG_MS = 180;
    var KINDS = { liked: 0, albums: 0, artists: 0, shows: 0, playlists: 0, browse: 0, playlist: 1, album: 1, artist: 1, show: 1, radio: 1, search: 2 };
    var catalogSeq = 0, catalogWaiting = 0, held = [];
    var catalogMode = (/[?&]catalog=(error|unavailable)\b/.exec(query) || [0, "ok"])[1];
    var asked = [];
    // ?refuse=search,browse: those kinds answer 403 and the rest answer as usual.
    var refused = {};
    ((/[?&]refuse=([a-z,]+)/.exec(query) || [0, ""])[1].split(",")).forEach(function (k) { if (k) refused[k] = true; });
    // ?webapi=1 is CONNECT_WEBAPI=1: the answers carry the parts that need the public Web API.
    var webApi = /[?&]webapi=1\b/.test(query);
    function marked(d, names) {
        if (webApi) {
            d.webApi = true;
            d.unavailable = names;
        }
        return d;
    }
    connect.catalog = function (kind, args) {
        if (typeof kind != "string" || !Object.prototype.hasOwnProperty.call(KINDS, kind)) return 0;
        if (args === undefined || args === null) args = {};
        if (typeof args != "object") return 0;
        var offset = args.offset === undefined ? 0 : args.offset;
        if (typeof offset != "number" || offset < 0 || offset % 1) return 0;
        if (KINDS[kind] == 1 && !(typeof args.uri == "string" && args.uri.indexOf("spotify:") == 0 && args.uri.length <= 256)) return 0;
        var q = typeof args.query == "string" ? args.query.replace(/^\s+|\s+$/g, "") : "";
        if (KINDS[kind] == 2 && (q.length < 1 || q.length > 100)) return 0;
        if (!model.devices.length || catalogWaiting >= 8) return 0;
        var id = ++catalogSeq;
        asked.push({ id: id, kind: kind, offset: offset });
        var answer = { id: id, kind: kind, ok: false, status: 0, error: null, unavailable: false, data: null };
        if (catalogMode == "error") {
            answer.status = 503;
            answer.error = "Can't reach Spotify right now";
        } else if (catalogMode == "unavailable" || refused[kind]) {
            answer.status = 403;
            answer.unavailable = true;
        } else {
            var data = dataFor(kind, args, offset, q);
            answer.ok = !!data;
            answer.status = data ? 200 : 404;
            answer.error = data ? null : "That isn't there anymore";
            answer.data = data;
        }
        catalogWaiting++;
        var deliver = function () {
            catalogWaiting--;
            emit("catalog", answer);
        };
        if (auto)
            setTimeout(deliver, CATALOG_MS);
        else
            held.push({ id: id, deliver: deliver });
        return id;
    };
    function playerTrack(t) {
        var r = { id: t.uri, title: t.title, artist: t.artist || "", album: t.album || "", artistUri: t.artistUri || "", albumUri: t.albumUri || "", artUrl: "", durationMs: t.durationMs };
        if (t.type == "episode") {
            r.kind = "episode";
            r.show = t.show || "";
        }
        return r;
    }
    function contextTracks(contextUri, trackUri) {
        var thing = cat.byUri[contextUri];
        if (thing && thing.type == "album") return thing.tracks;
        if (thing && thing.type == "artist") return thing.top;
        if (thing && thing.type == "show")
            return thing.episodes.map(function (e) { return { type: "episode", uri: e.uri, title: e.title, show: thing.title, durationMs: e.durationMs }; });
        if (playlistOf(contextUri)) return playlistOf(contextUri).tracks;
        if (/^spotify:user:[^:]+:collection$/.test(contextUri)) return likedTracks();
        if (contextUri.indexOf("spotify:search:") == 0) return searchTracks(contextUri.slice(15).replace(/\+/g, " "));
        if (contextUri == trackUri && thing && thing.type == "track") return [thing];
        return null;
    }
    connect.playContext = function (contextUri, trackUri) {
        if (typeof contextUri != "string" || contextUri.indexOf("spotify:") != 0 || contextUri.length > 256 || !connected()) return false;
        if (trackUri !== undefined && trackUri !== null && typeof trackUri != "string") return false;
        var list = contextTracks(contextUri, trackUri);
        if (!list || !list.length) return false;
        var at = 0;
        for (var i = 0; trackUri && i < list.length; i++)
            if (list[i].uri == trackUri) {
                at = i;
                break;
            }
        // The queue holds up to a hundred from the start.
        var from = at >= 100 ? at : 0;
        tracks = fresh(list.slice(from, from + 100).map(playerTrack));
        if (model.error)
            setError(null);
        load(at - from);
        setState("playing");
        return true;
    };
    connect.addToQueue = function (uri) {
        if (typeof uri != "string" || uri.indexOf("spotify:track:") != 0) return false;
        if (!model.track || !(model.state == "playing" || model.state == "paused" || model.state == "buffering")) return false;
        if (model.elsewhere) return false;
        queueIn(uriEntry(uri));
        return true;
    };
    var catalogMock = {
        // Every ask so far as {id, kind, offset}, for tests.
        asked: asked,
        held: function () { return held.map(function (h) { return h.id; }); },
        // Answers everything held, in order; returns how many.
        flush: function () {
            var n = held.length;
            while (held.length)
                held.shift().deliver();
            return n;
        },
        answer: function (id) {
            for (var i = 0; i < held.length; i++)
                if (held[i].id == id) {
                    held.splice(i, 1)[0].deliver();
                    return true;
                }
            return false;
        },
        // The kinds that answer 403 while the mode is ok, as an array of kind names.
        refuse: function (kinds) {
            refused = {};
            (kinds || []).forEach(function (k) { refused[k] = true; });
            return true;
        },
        // "ok", "error" or "unavailable" for the asks that follow.
        mode: function (name) {
            if (name != "ok" && name != "error" && name != "unavailable") return false;
            catalogMode = name;
            return true;
        }
    };

    // Every seek, shuffle and playContext call in order, as "seek 5000", "shuffle true", "playContext <uri>".
    var calls = [];
    ["seek", "shuffle", "playContext"].forEach(function (name) {
        var real = connect[name];
        connect[name] = function () {
            calls.push(name + " " + Array.prototype.slice.call(arguments).join(" ").trim());
            return real.apply(connect, arguments);
        };
    });
    ["next", "previous", "playQueued", "playContext"].forEach(function (name) {
        var inner = connect[name];
        connect[name] = function () {
            localLoad = true;
            try { return inner.apply(connect, arguments); } finally { localLoad = false; }
        };
    });
    connect.mock = {
        // The phone skips to the next track: loads it without a command from the page.
        phoneSkip: function () { phoneLoad = true; try { step(1); } finally { phoneLoad = false; } },
        // holdPosition(true) stops the playing position advancing with the clock, so a test sets it with seek() and reads it back unchanged.
        holdPosition: function (on) { positionHeld = !!on; },
        // positionEvents(false) stops the once-a-second position event, like a player that has stopped reporting.
        positionEvents: function (on) { positionTicks = !!on; },
        // A position event off the player's position by offsetMs with the same serial, like a late or
        // corrected report.
        positionEvent: function (offsetMs) {
            if (model.track)
                emit("position", { positionMs: Math.max(0, model.positionMs + (offsetMs || 0)), durationMs: model.track.durationMs, serial: positionSerial });
        },
        calls: calls,
        lyrics: lyrics,
        // "ok", "error" or "hold" for the tracks that follow.
        lyricsMode: function (name) {
            if (name != "ok" && name != "error" && name != "hold") return false;
            lyricsMode = name;
            return true;
        },
        // Answers every held ask in order, and returns how many there were.
        // A command the app took and that failed later: reason is not-playable, no-device, offline or unknown.
        commandFailed: function (command, reason, uri) {
            emit("commandFailed", uri === undefined ? { command: command, reason: reason } : { command: command, reason: reason, uri: uri });
        },
        // The app's answer to a like that went through.
        likeDone: function (uri, on) { emit("likeDone", { uri: uri, liked: !!on }); },
        retryNowCalls: function () { return retryNowCalls; },
        // The video() calls so far, true for a show and false for a stop.
        videoCalls: function () { return videoCalls.slice(); },
        // The videoQuality() labels asked for so far.
        qualityCalls: function () { return qualityCalls.slice(); },
        flushLyrics: function () {
            var held = lyricsHeld;
            lyricsHeld = [];
            held.forEach(answerLyrics);
            return held.length;
        },
        catalog: catalogMock,
        // "waiting" gives a new code, "expired" runs the shown one out and "error" has no code.
        pairingCode: function (status) {
            if (status != "waiting" && status != "expired" && status != "error") return false;
            if (connected()) return false;
            setCode(status);
            return true;
        },
        scenario: function (name) {
            if (!scenarios[name])
                return false;
            cancelLater();
            scenarios[name]();
            return true;
        }
    };

    var last = Date.now();
    var positionHeld = false;
    var positionTicks = true;
    setInterval(function () {
        var now = Date.now(), elapsed = now - last;
        last = now;
        if (model.sleep.mode == "timer" && Date.now() >= sleepEnds)
            sleepFire();
        if (model.state != "playing" || !model.track) return;
        if (!positionHeld) model.positionMs += elapsed;
        if (model.positionMs >= model.track.durationMs) {
            if (model.sleep.mode == "track") {
                step(1);
                sleepFire();
            } else if (model.repeat == "track") load(index); else step(1);
            return;
        }
        if (positionTicks)
            emit("position", { positionMs: model.positionMs, durationMs: model.track.durationMs, serial: positionSerial });
    }, 1000);

    global.wiiu = global.wiiu || {};
    global.wiiu.connect = connect;

    // window.wiiu.idle as the app gives it, with each card the page sets kept in idle.mock.cards.
    // ?idle=0 leaves it out, like an app without a screensaver.
    if (!/[?&]idle=0\b/.test(query)) {
        var field = function (card, name) { return card[name] === undefined || card[name] === null ? "" : String(card[name]); };
        var idle = {
            version: 1,
            state: "active",
            keepAwake: function () {},
            setCard: function (card) {
                if (!card || typeof card !== "object") return;
                idle.mock.cards.push({ title: field(card, "title"), artist: field(card, "artist"), album: field(card, "album"), artUrl: field(card, "artUrl") });
            },
            onchange: null,
            mock: { cards: [] }
        };
        global.wiiu.idle = idle;
    }

    // window.wiiu.app as the engine gives it. app.mock.suspend() and app.mock.resume() stand in for
    // the HOME menu, and app.mock.exits counts exit() calls. ?app=0 leaves it out.
    if (!/[?&]app=0\b/.test(query)) {
        var suspended = false;
        var change = function (now) {
            if (now === suspended) return;
            suspended = now;
            var handler = now ? app.onsuspend : app.onresume;
            if (typeof handler === "function") handler.call(app);
            if (global.dispatchEvent && global.Event) global.dispatchEvent(new Event(now ? "wiiususpend" : "wiiuresume"));
        };
        var app = {
            version: 1,
            get state() { return suspended ? "suspended" : "running"; },
            address: "192.168.1.20",
            keys: Object.freeze({ MediaPlayPause: 415, MediaRewind: 412, MediaFastForward: 417, ColorF0Red: 403, ColorF1Green: 404,
                ColorF2Yellow: 405, ColorF3Blue: 406, Info: 457, ChannelUp: 427, ChannelDown: 428 }),
            onsuspend: null,
            onresume: null,
            exit: function () { app.mock.exits++; },
            mock: {
                exits: 0,
                suspend: function () { change(true); },
                resume: function () { change(false); }
            }
        };
        global.wiiu.app = app;
    }

    // window.wiiu.community as the engine gives it at version 4: post() turns pending on, holds it for
    // mock.setupMs as the library's setup would, then the post screen takes the foreground (pending off)
    // and the post answers mock.answer after mock.screenMs. open() answers at once.
    if (/[?&]community=1\b/.test(query)) {
        var noRevival = /[?&]revival=(&|$)/.test(query);
        var communityPending = false;
        var tellPending = function (on) {
            communityPending = on;
            if (global.dispatchEvent && global.CustomEvent)
                global.dispatchEvent(new CustomEvent("wiiucommunitypending", { detail: Object.freeze({ pending: on }) }));
        };
        var community = {
            version: 4,
            get revival() { return noRevival ? "" : "juxt"; },
            get name() { return noRevival ? "" : "ConnectU Juxt"; },
            get pending() { return communityPending; },
            post: function (o) {
                community.mock.posts.push(o);
                var answer = Object.assign({ ok: false, result: "posted", reason: "", retryMs: 0, field: "", passed: [], unsupported: [] }, community.mock.answer);
                answer.ok = answer.result === "posted";
                if (answer.result === "refused")
                    return Promise.resolve(Object.freeze(answer));
                communityPending = true;
                return new Promise(function (resolve) {
                    setTimeout(function () { tellPending(true); }, 0);
                    setTimeout(function () {
                        tellPending(false);
                        setTimeout(function () { resolve(Object.freeze(answer)); }, community.mock.screenMs);
                    }, community.mock.setupMs);
                });
            },
            open: function () { return Promise.resolve(Object.freeze({ ok: true, result: "opened", reason: "", retryMs: 0, field: "", passed: [], unsupported: [] })); },
            mock: { posts: [], answer: { result: "posted" }, setupMs: 800, screenMs: 400 }
        };
        global.wiiu.community = community;
    }

    // Runs after page.js has set its handler: the page loads this file first, so defer to the
    // next turn of the loop, then start the way the app does.
    var named = /[?&]scenario=([A-Za-z-]+)/.exec(query);
    var installed = /[?&]installed=([A-Za-z-]+)/.exec(query);
    if (installed)
        connect.mock.scenario(installed[1]);
    if (global.document && global.setTimeout) {
        setTimeout(function () {
            if (named) {
                connect.mock.scenario(named[1]);
            } else if (auto) {
                connect.fakeStartPairing();
                later(function () { connect.fakePhonePaired(); connect.play(); }, 3500);
            }
        }, 50);
    }
})(window);
