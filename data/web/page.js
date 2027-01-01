// The app's page: pairing until a phone connects, then now playing, the art carousel, lyrics, the
// queue, the device list and the library (Browse, Your Music, Playlists, Search and the pages they
// open), for the TV (1280x720) and the GamePad (854x480). It reads
// window.wiiu.connect, and the Mac's fake-bridge.js stands in for it. Plain ES5 on purpose.
// Lyrics come as the bridge's lyrics and lyricsState events for the playing track. The pairing
// fallback is the bridge's pairingCode: a code to type and a QR code of its link, drawn by qr.js.

(function () {
    "use strict";
    // Match src/AppName.h, kAppTitle: the page test compares them. The device name comes from the
    // snapshot, which takes it from kDeviceName.
    var APP_NAME = "Spotify ConnectU";
    // The independence and trademark notice at the end of the Settings and Devices views.
    var DISCLAIMER = "Spotify ConnectU is an independent preservation project and is in no way affiliated with, endorsed by or sponsored by Spotify AB. " +
        "The Spotify name, the Spotify logo and Spotify's other word marks and artwork are the property of Spotify AB. " +
        "If you are a rights holder with a concern, please open an issue on the GitHub page where you got this app. " +
        "Wii U is a trademark of Nintendo Co., Ltd.";
    var COPYRIGHT = "Spotify ConnectU \u00a9 2026 HandyAndy87 on GitHub.";

    var connect = window.wiiu && window.wiiu.connect;
    // Every string the bridge hands over goes through emoji.js on the way in, so no view, chip or post
    // gets an emoji. Strings change in place inside the objects and arrays.
    var stripEmoji = window.Emoji ? window.Emoji.strip : function (t) { return t; };
    function noEmoji(v) {
        var k;
        if (typeof v == "string")
            return stripEmoji(v);
        if (v && typeof v == "object")
            for (k in v)
                if (Object.prototype.hasOwnProperty.call(v, k))
                    v[k] = noEmoji(v[k]);
        return v;
    }
    var app = document.getElementById("app");
    if (!app)
        return;
    var snapshot = null;
    // The page's clock when the service will be tried again, 0 when no try is waiting.
    var retryAt = 0;
    var retryTimer = 0;
    var liked = {};
    // Liked state from catalog answers, for uris the liked map doesn't carry.
    var itemLiked = {};
    var screen = "";
    var view = "now";
    var mode = "compact";
    var playbackState = "idle";
    // The minimal view (art large, bar and three buttons) is off unless the page is opened with ?minimal=1.
    var MINIMAL = /[?&]minimal=1\b/.test(window.location.search || "");
    // Where the Devices view was opened from, so B goes back there.
    var devicesFrom = "now";
    var lyricLines = [];
    var lyricIdx = -2;
    // The playing track's lyrics: loading, ready, none, refused, error or failed, and line or unsynced once ready.
    var lyricState = "none";
    var lyricSync = "none";
    var lyricProvider = "";
    var lyricTimer = 0;
    // The line the clock has reached, ahead of lyricIdx while the lines in between are shown one a
    // frame, and the frame that shows the next one.
    var lyricDue = -1;
    // The pending step: a frame or a timeout, and its monotonic deadline.
    var lyricStep = 0, lyricStepFrame = false, lyricStepAt = 0;
    // Counts for the summary at each track change: lines shown in order, of those shown in a
    // catch-up, lines passed over, landings on a seek, position events behind the line on screen,
    // the latest a line started on the led clock, and the page clock's largest error at a position
    // event and how many events there were.
    var lyricCount = { steps: 0, caught: 0, passed: 0, jumps: 0, held: 0, late: 0, drift: 0, events: 0 };
    // The serial the host's last position event carried; a new one is a seek or a playback load.
    var positionSerial = -1;
    // The player's position as last heard, and this page's clock then. Between position events the
    // lyrics follow this clock from there while the state is playing, plus posSlew spread over
    // posSlewMs. posBehind is the smallest error of the last posBehindRun events in a row that said
    // the clock was ahead.
    var posMs = 0;
    var posAt = 0;
    var posRunning = false;
    var posSlew = 0, posSlewMs = 0, posBehind = 0, posBehindRun = 0;
    var lastTrackId = null;
    var lastCard = "";
    // Forgetting the account asks first in its own panel. A press of Forget or the backdrop sooner
    // than CONFIRM_GUARD_MS after the panel opened is ignored, so a double tap or a held A can't forget.
    var confirmOpen = false, confirmAt = 0, confirmFrom = null;
    var CONFIRM_GUARD_MS = 700;
    var bannerTimer = 0;
    // The sleep timer as last heard: its mode, when it ends on this page's clock, and whether this
    // page's own Off just turned it off.
    var sleepMode = "off";
    var sleepEndsAt = 0;
    var sleepOffAt = 0;
    var sleepUserOffAt = 0;
    var pausedAt = 0;
    // The pairing code's end on this page's clock, and the link the drawn QR code is for.
    var codeEndsAt = 0;
    var codeLink = null;
    var ticker = 0;
    var menuOpen = false;
    var menuFrom = null;
    var lastLyricId = null;
    var lastNotes = "";
    var lastEpisode = null;

    var TABS = [
        ["now", "Now Playing", "bars"], ["browse", "Browse", "browse"], ["music", "Your Music", "music"],
        ["playlists", "Playlists", "playlists"], ["queue", "Queue", "queue"], ["search", "Search", "search"],
        ["settings", "Settings", "sliders"]
    ];

    // Our own icons, 24 by 24, drawn as paths. "solid" ones are filled shapes, "eo" ones fill even-odd.
    var ICONS = {
        play: ["solid", "M8 5v14l11-7z"],
        pause: ["solid", "M7 5h3.5v14H7zM13.5 5H17v14h-3.5z"],
        prev: ["solid", "M6 5h2.4v14H6zM19 5v14L9 12z"],
        next: ["solid", "M15.6 5H18v14h-2.4zM5 5v14l10-7z"],
        shuffle: ["", "M3 7h3c5 0 6 10 11 10h4M3 17h3c1.5 0 2.6-.8 3.5-2M13.5 9c1-1.3 2.1-2 3.5-2h4M18 4l3 3-3 3M18 14l3 3-3 3"],
        repeat: ["", "M4 11V9a3 3 0 0 1 3-3h12M16 3l3 3-3 3M20 13v2a3 3 0 0 1-3 3H5M8 21l-3-3 3-3"],
        repeat1: ["", "M4 11V9a3 3 0 0 1 3-3h12M16 3l3 3-3 3M20 13v2a3 3 0 0 1-3 3H5M8 21l-3-3 3-3M11 10.5l1.5-1v5"],
        heart: ["", "M12 20.5s-8-4.9-8-10.6A4.4 4.4 0 0 1 12 7.3a4.4 4.4 0 0 1 8 2.6c0 5.7-8 10.6-8 10.6z"],
        lyrics: ["", "M4 5h16M4 10h11M4 15h16M4 20h8"],
        video: ["", "M3 5h18v14H3zM10 9.2v5.6l4.8-2.8z"],
        fullscreen: ["", "M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5"],
        exitfs: ["", "M9 4v5H4M15 4v5h5M9 20v-5H4M15 20v-5h5"],
        sliders: ["", "M4 7h9M17 7h3M4 17h3M11 17h9M15 4v6M9 14v6"],
        carousel: ["", "M3 8v10.1M6 5.5v15.1M9 4.2h6v17.6H9zM18 5.5v15.1M21 8v10.1"],
        devices: ["", "M7 3h10a1 1 0 0 1 1 1v16a1 1 0 0 1-1 1H7a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1zM12 18.2a3 3 0 1 0 0-.01zM12 7.2a1 1 0 1 0 0-.01z"],
        screen: ["", "M3 5h18v11H3zM8 20h8M12 16v4"],
        computer: ["", "M4 5h16v10H4zM2 19h20"],
        queue: ["", "M4 6h12M4 12h12M4 18h8M18 14l4 3-4 3z"],
        search: ["", "M10.5 4a6.5 6.5 0 1 0 0 13 6.5 6.5 0 0 0 0-13zM15.5 15.5L21 21"],
        back: ["", "M15 5l-7 7 7 7"],
        browse: ["", "M4 4h7v7H4zM13 4h7v7h-7zM4 13h7v7H4zM13 13h7v7h-7z"],
        music: ["", "M9 18V6l10-2v12M9 18a3 3 0 1 1-3-3M19 16a3 3 0 1 1-3-3"],
        playlists: ["", "M4 6h14M4 11h14M4 16h6M16 15v6M13 18h6"],
        bars: ["", "M6 18v-7M12 18V5M18 18v-9"],
        warn: ["", "M12 3l10 18H2zM12 10v5M12 18v.5"],
        addq: ["", "M4 7h11M4 12h11M4 17h7M18 13v8M14 17h8"],
        open: ["", "M5 9l7 7 7-7"],
        up: ["", "M5 15l7-7 7 7"],
        remove: ["", "M6 6l12 12M18 6L6 18"],
        moon: ["", "M20 14.5A8.5 8.5 0 0 1 9.5 4a8.5 8.5 0 1 0 10.5 10.5z"],
        notes: ["", "M6 3h9l4 4v14H6zM9 11h7M9 15h7M9 7h3"],
        smartphone: ["", "M8 2h8a1 1 0 0 1 1 1v18a1 1 0 0 1-1 1H8a1 1 0 0 1-1-1V3a1 1 0 0 1 1-1zM11 19h2"],
        nextq: ["", "M4 7h9M4 12h7M4 17h5M16 8l5 4-5 4z"],
        shut: ["", "M9 5l7 7-7 7"],
        // The first subpath is the figures' silhouette; the third entry strokes it alone so the inner outlines, eyes and mouth stay at their drawn weight.
        miiverse: ["solid eo", "M10.39 21.44C9.99 21.38 9.46 21.23 9.35 21.15C9.3 21.11 9.17 21 9.06 20.9L8.86 20.72L7.39 20.69C5.94 20.67 5.4 20.61 5.07 20.45C4.99 20.4 4.88 20.37 4.83 20.37C4.79 20.37 4.62 20.23 4.45 20.07C4.22 19.83 4.13 19.7 4.05 19.42C3.95 19.08 3.95 19.06 4.04 18.65C4.17 18.12 4.14 18.02 3.83 17.97C3.51 17.91 3.23 17.76 2.95 17.48C2.22 16.77 2.26 15.8 3.05 15.03C3.21 14.88 3.4 14.64 3.47 14.5C3.55 14.35 3.66 14.15 3.72 14.04C4.06 13.46 4.13 13.28 4.1 13.13C4.08 13.04 4.05 12.97 4.03 12.97C3.99 12.97 3.82 12.62 3.66 12.21C3.61 12.08 3.53 11.73 3.47 11.43C3.38 10.91 3.38 10.86 3.47 10.3C3.57 9.73 3.63 9.56 3.86 9.1C4.02 8.78 4.39 8.3 4.63 8.12C5.17 7.69 6.02 7.38 6.62 7.38C6.95 7.38 7.72 7.56 7.85 7.66C7.98 7.78 8.15 7.67 8.18 7.44C8.22 7.23 8.25 7.14 8.49 6.61C8.64 6.3 9.11 5.67 9.36 5.46C9.45 5.38 9.56 5.29 9.59 5.26C9.87 5.01 10.52 4.69 10.99 4.57C11.16 4.53 11.39 4.47 11.5 4.44C12.21 4.32 13.01 4.51 13.66 4.8C14.12 5.02 14.7 5.47 15 5.86C15.39 6.36 15.65 6.88 15.84 7.52C15.86 7.66 15.9 7.79 15.94 7.8C15.97 7.82 16.2 7.76 16.45 7.69C17.93 7.22 19.57 7.92 20.29 9.33C20.41 9.57 20.51 9.81 20.51 9.86C20.51 9.91 20.55 10.05 20.59 10.17C20.82 10.8 20.58 12.08 20.1 12.78C19.91 13.07 19.91 13.11 20.08 13.43C20.15 13.56 20.35 13.93 20.51 14.25C20.67 14.57 20.92 14.95 21.06 15.09C21.45 15.51 21.59 15.83 21.59 16.36C21.59 16.72 21.56 16.85 21.44 17.08C21.31 17.35 20.93 17.77 20.83 17.77C20.8 17.77 20.73 17.8 20.68 17.84C20.63 17.88 20.47 17.95 20.31 17.99C19.89 18.09 19.88 18.13 20 18.59C20.12 19.02 20.11 19.28 19.94 19.66C19.77 20.06 19.17 20.48 18.67 20.56C18.54 20.58 18.31 20.62 18.16 20.65C18 20.68 17.3 20.7 16.6 20.7C15.9 20.7 15.28 20.7 15.22 20.71C15.17 20.71 15.08 20.76 15.03 20.83C14.79 21.11 14.25 21.34 13.54 21.44C13.14 21.5 10.77 21.5 10.39 21.44L10.39 21.44ZM11.56 20.23C11.7 20.15 11.72 20.11 11.72 19.93C11.72 19.81 11.69 19.66 11.64 19.6C11.57 19.52 11.56 19.27 11.56 18.35C11.56 17.73 11.58 17.2 11.6 17.18C11.63 17.17 11.81 17.15 12 17.14C12.26 17.13 12.37 17.15 12.41 17.21C12.44 17.25 12.46 17.76 12.46 18.34C12.46 19.15 12.44 19.42 12.38 19.54C12.24 19.8 12.26 20.12 12.43 20.23C12.64 20.37 13.48 20.33 13.65 20.18C13.84 20 13.8 19.8 13.5 19.49C13.21 19.18 13.22 19.33 13.39 18.08C13.44 17.74 13.5 17.23 13.53 16.95C13.57 16.67 13.62 16.2 13.66 15.91C13.72 15.41 13.7 14.79 13.62 14.05C13.57 13.67 13.66 13.55 13.79 13.82C13.89 14.04 14.1 14.43 14.38 14.91C14.56 15.23 14.57 15.26 14.53 15.66C14.49 16.02 14.5 16.09 14.61 16.27C14.91 16.75 15.62 16.8 15.98 16.37C16.31 15.96 16.24 15.58 15.74 15.16C15.5 14.96 15.4 14.81 15.01 14.02C14.46 12.9 14.4 12.79 13.85 11.98L13.41 11.33L13.81 10.91C14.03 10.68 14.3 10.33 14.41 10.13C14.62 9.75 14.84 8.97 14.84 8.58C14.84 8.17 14.67 7.47 14.46 7.09C13.58 5.4 11.36 5.05 10.05 6.38C8.85 7.61 8.89 9.61 10.15 10.87C10.62 11.34 10.64 11.22 9.97 12.23C9.72 12.62 9.28 13.4 9 13.97C8.67 14.63 8.43 15.04 8.33 15.11C7.98 15.38 7.92 15.44 7.87 15.64C7.78 15.94 7.85 16.2 8.07 16.42C8.7 17.02 9.73 16.41 9.46 15.59C9.39 15.39 9.4 15.36 9.74 14.68C10.18 13.8 10.35 13.54 10.4 13.67C10.42 13.72 10.42 13.86 10.4 13.97C10.3 14.58 10.26 15.12 10.28 15.4C10.34 15.99 10.48 17.24 10.56 17.8C10.61 18.11 10.66 18.51 10.68 18.7C10.7 18.88 10.73 19.06 10.74 19.1C10.76 19.14 10.65 19.3 10.51 19.46C10.19 19.82 10.15 20.09 10.41 20.22C10.62 20.34 11.34 20.34 11.56 20.23L11.56 20.23ZM6.29 19.42C6.41 19.32 6.41 19.29 6.35 19.08C6.26 18.78 6.26 17.31 6.35 17.22C6.44 17.13 6.88 17.13 6.95 17.22C7.05 17.34 7.07 18.74 6.98 18.95C6.88 19.21 6.89 19.33 7.03 19.43C7.2 19.55 7.66 19.55 7.88 19.43C8.08 19.33 8.06 19.19 7.81 18.93C7.62 18.73 7.61 18.63 7.72 18.04C7.89 17.2 7.9 17.28 7.62 17.03C7.23 16.67 7.07 16.33 7.07 15.83C7.07 15.52 7.1 15.35 7.18 15.19C7.32 14.92 7.72 14.54 8.03 14.39C8.15 14.32 8.27 14.24 8.28 14.2C8.29 14.16 8.17 13.91 8 13.64C7.84 13.37 7.7 13.12 7.7 13.09C7.7 13.05 7.83 12.88 7.99 12.71C8.33 12.33 8.52 11.93 8.63 11.33C8.71 10.93 8.71 10.83 8.63 10.43C8.51 9.81 8.36 9.5 7.99 9.13C7.61 8.74 7.18 8.55 6.65 8.55C5.46 8.54 4.59 9.52 4.58 10.87C4.58 11.63 4.79 12.19 5.26 12.71C5.46 12.93 5.53 13.05 5.51 13.12C5.49 13.18 5.3 13.51 5.09 13.87C4.89 14.23 4.59 14.75 4.44 15.03C4.27 15.35 4.06 15.63 3.88 15.8C3.63 16.03 3.6 16.08 3.6 16.29C3.6 16.83 4.26 17.08 4.67 16.69C4.83 16.55 4.86 16.4 4.79 16.14C4.75 15.99 4.78 15.89 4.93 15.58C5.13 15.16 5.35 14.89 5.39 15.01C5.41 15.05 5.41 15.25 5.39 15.45C5.36 15.9 5.47 17.47 5.58 18.04C5.69 18.63 5.68 18.69 5.46 18.96C5.35 19.09 5.26 19.23 5.26 19.27C5.26 19.51 6.03 19.62 6.29 19.42ZM17 19.42C17.12 19.32 17.13 19.3 17.06 19.09C17.02 18.97 16.97 18.56 16.95 18.17C16.92 17.37 16.94 17.32 17.36 17.32C17.78 17.32 17.8 17.36 17.77 18.2C17.76 18.6 17.73 19.03 17.7 19.15C17.65 19.44 17.76 19.52 18.17 19.52C18.75 19.52 18.91 19.3 18.58 18.95C18.38 18.73 18.37 18.54 18.49 17.95C18.59 17.48 18.72 16.43 18.72 16.02C18.72 15.85 18.7 15.52 18.68 15.29L18.63 14.86L18.78 15.03C18.86 15.12 19.01 15.38 19.13 15.6C19.29 15.93 19.32 16.03 19.27 16.12C19.15 16.33 19.2 16.52 19.41 16.72C19.56 16.88 19.65 16.92 19.82 16.92C20.19 16.92 20.45 16.68 20.45 16.34C20.45 16.15 20.42 16.08 20.2 15.88C20.02 15.72 19.85 15.43 19.55 14.86C19.33 14.43 19.01 13.82 18.84 13.52C18.66 13.21 18.53 12.94 18.54 12.92C18.55 12.89 18.69 12.73 18.85 12.55C19.01 12.38 19.22 12.07 19.32 11.86C19.49 11.5 19.51 11.43 19.51 10.88C19.51 10.33 19.49 10.26 19.33 9.91C19.11 9.46 18.71 9.07 18.25 8.86C17.98 8.73 17.85 8.71 17.39 8.71C16.89 8.71 16.83 8.72 16.47 8.9C15.1 9.58 14.84 11.42 15.96 12.57C16.12 12.74 16.26 12.91 16.26 12.96C16.26 13 16.12 13.27 15.95 13.56C15.78 13.85 15.64 14.12 15.64 14.15C15.64 14.18 15.76 14.27 15.92 14.35C16.59 14.69 16.94 15.2 16.94 15.84C16.94 16.3 16.81 16.59 16.43 16.95L16.14 17.23L16.18 17.63C16.2 17.85 16.25 18.14 16.29 18.28C16.4 18.62 16.39 18.71 16.26 18.84C16.08 19.03 15.96 19.23 16 19.33C16.08 19.54 16.77 19.6 17 19.42ZM12.82 8.31C12.6 8.13 12.54 7.9 12.66 7.66C12.77 7.45 12.9 7.38 13.17 7.38C13.63 7.38 13.83 7.94 13.49 8.28C13.28 8.49 13.06 8.5 12.82 8.31ZM10.67 8.42C10.28 8.26 10.19 7.83 10.47 7.54C10.7 7.31 10.99 7.31 11.22 7.54C11.5 7.82 11.42 8.23 11.04 8.42C10.85 8.52 10.89 8.52 10.67 8.42ZM11.32 10.4C11.17 10.32 11 10.18 10.93 10.09C10.81 9.92 10.81 9.91 10.9 9.78C11.03 9.57 11.25 9.54 11.51 9.68C11.78 9.84 12.19 9.84 12.48 9.69C12.75 9.54 12.98 9.56 13.06 9.74C13.19 9.99 13.05 10.2 12.62 10.43C12.31 10.59 11.67 10.58 11.32 10.4Z", "M10.39 21.44C9.99 21.38 9.46 21.23 9.35 21.15C9.3 21.11 9.17 21 9.06 20.9L8.86 20.72L7.39 20.69C5.94 20.67 5.4 20.61 5.07 20.45C4.99 20.4 4.88 20.37 4.83 20.37C4.79 20.37 4.62 20.23 4.45 20.07C4.22 19.83 4.13 19.7 4.05 19.42C3.95 19.08 3.95 19.06 4.04 18.65C4.17 18.12 4.14 18.02 3.83 17.97C3.51 17.91 3.23 17.76 2.95 17.48C2.22 16.77 2.26 15.8 3.05 15.03C3.21 14.88 3.4 14.64 3.47 14.5C3.55 14.35 3.66 14.15 3.72 14.04C4.06 13.46 4.13 13.28 4.1 13.13C4.08 13.04 4.05 12.97 4.03 12.97C3.99 12.97 3.82 12.62 3.66 12.21C3.61 12.08 3.53 11.73 3.47 11.43C3.38 10.91 3.38 10.86 3.47 10.3C3.57 9.73 3.63 9.56 3.86 9.1C4.02 8.78 4.39 8.3 4.63 8.12C5.17 7.69 6.02 7.38 6.62 7.38C6.95 7.38 7.72 7.56 7.85 7.66C7.98 7.78 8.15 7.67 8.18 7.44C8.22 7.23 8.25 7.14 8.49 6.61C8.64 6.3 9.11 5.67 9.36 5.46C9.45 5.38 9.56 5.29 9.59 5.26C9.87 5.01 10.52 4.69 10.99 4.57C11.16 4.53 11.39 4.47 11.5 4.44C12.21 4.32 13.01 4.51 13.66 4.8C14.12 5.02 14.7 5.47 15 5.86C15.39 6.36 15.65 6.88 15.84 7.52C15.86 7.66 15.9 7.79 15.94 7.8C15.97 7.82 16.2 7.76 16.45 7.69C17.93 7.22 19.57 7.92 20.29 9.33C20.41 9.57 20.51 9.81 20.51 9.86C20.51 9.91 20.55 10.05 20.59 10.17C20.82 10.8 20.58 12.08 20.1 12.78C19.91 13.07 19.91 13.11 20.08 13.43C20.15 13.56 20.35 13.93 20.51 14.25C20.67 14.57 20.92 14.95 21.06 15.09C21.45 15.51 21.59 15.83 21.59 16.36C21.59 16.72 21.56 16.85 21.44 17.08C21.31 17.35 20.93 17.77 20.83 17.77C20.8 17.77 20.73 17.8 20.68 17.84C20.63 17.88 20.47 17.95 20.31 17.99C19.89 18.09 19.88 18.13 20 18.59C20.12 19.02 20.11 19.28 19.94 19.66C19.77 20.06 19.17 20.48 18.67 20.56C18.54 20.58 18.31 20.62 18.16 20.65C18 20.68 17.3 20.7 16.6 20.7C15.9 20.7 15.28 20.7 15.22 20.71C15.17 20.71 15.08 20.76 15.03 20.83C14.79 21.11 14.25 21.34 13.54 21.44C13.14 21.5 10.77 21.5 10.39 21.44L10.39 21.44Z"]
    };
    function icon(name) {
        var i = ICONS[name];
        if (i[2])
            return '<svg class="ico ' + i[0] + '" viewBox="0 0 24 24" aria-hidden="true"><g transform="translate(12.009 12.944) scale(0.9707) translate(-12.009 -12.944)"><path d="' + i[1] +
                '"/><path d="' + i[2] + '" style="fill:none;stroke:currentColor;stroke-width:0.508;stroke-linejoin:round"/></g></svg>';
        return '<svg class="ico ' + i[0] + '" viewBox="0 0 24 24" aria-hidden="true"><path d="' + i[1] + '"/></svg>';
    }

    function $(id) { return document.getElementById(id); }
    function esc(text) {
        return String(text == null ? "" : text).replace(/[&<>"]/g, function (c) {
            return c == "&" ? "&amp;" : c == "<" ? "&lt;" : c == ">" ? "&gt;" : "&quot;";
        });
    }
    function setText(id, text) { $(id).textContent = text || ""; }
    function two(n) { return ("0" + n).slice(-2); }
    function clock(ms) {
        var s = Math.floor((ms || 0) / 1000);
        return (s >= 3600 ? Math.floor(s / 3600) + ":" + two(Math.floor(s / 60) % 60) : two(Math.floor(s / 60))) + ":" + two(s % 60);
    }
    function hash(text) {
        var h = 5381;
        for (var i = 0; i < text.length; i++)
            h = ((h * 33) ^ text.charCodeAt(i)) >>> 0;
        // Spread the last characters across all the bits, so ids that differ by a digit differ a lot.
        h = Math.imul(h ^ (h >>> 15), 0x2c1b3c6d);
        h = Math.imul(h ^ (h >>> 12), 0x297a2d39);
        return (h ^ (h >>> 15)) >>> 0;
    }
    function connected(state) {
        return state == "idle" || state == "playing" || state == "paused" || state == "buffering" || state == "unavailable" ||
            state == "reconnecting";
    }

    // Art made from the id: two gradients and a shape, so each track looks its own.
    function artFor(seed) {
        var h = hash(String(seed || "none"));
        var hue = h % 360, pattern = (h >> 9) % 4;
        var a = "hsl(" + hue + ",55%,38%)", b = "hsl(" + ((hue + 40) % 360) + ",60%,16%)", c = "hsl(" + ((hue + 180) % 360) + ",65%,62%)";
        var image;
        if (pattern == 0)
            image = "radial-gradient(circle at 68% 32%," + c + " 0," + c + " 20%,transparent 21%),linear-gradient(145deg," + a + "," + b + ")";
        else if (pattern == 1)
            image = "linear-gradient(90deg,transparent 0,transparent 55%,rgba(255,255,255,.14) 55%,rgba(255,255,255,.14) 62%,transparent 62%)," +
                "radial-gradient(circle at 30% 70%," + c + " 0," + c + " 28%,transparent 29%),linear-gradient(200deg," + a + "," + b + ")";
        else if (pattern == 2)
            image = "repeating-linear-gradient(45deg,rgba(255,255,255,.1) 0,rgba(255,255,255,.1) 10px,transparent 10px,transparent 24px),linear-gradient(160deg," + a + "," + b + ")";
        else
            image = "radial-gradient(circle at 50% 120%," + c + " 0," + c + " 45%,transparent 46%)," +
                "radial-gradient(circle at 20% 20%,rgba(255,255,255,.2) 0,rgba(255,255,255,.2) 14%,transparent 15%),linear-gradient(180deg," + a + "," + b + ")";
        return { image: image, hue: hue };
    }
    function setArt(el, track) {
        if (track && track.artUrl)
            el.style.backgroundImage = 'url("' + track.artUrl + '")';
        else
            el.style.backgroundImage = artFor(track ? track.id || track.title : "none").image;
    }

    // The backdrop tint comes from the art: its hue, or the average of a loaded image.
    function setTint(track) {
        var hue = artFor(track ? track.id || track.title : "none").hue;
        applyTint(hue);
        if (track && track.artUrl) {
            try {
                var img = new Image();
                img.onload = function () {
                    try {
                        var c = document.createElement("canvas");
                        c.width = c.height = 4;
                        var g = c.getContext("2d");
                        g.drawImage(img, 0, 0, 4, 4);
                        var d = g.getImageData(0, 0, 4, 4).data, r = 0, gr = 0, b = 0, n = 0;
                        for (var i = 0; i < d.length; i += 4) { r += d[i]; gr += d[i + 1]; b += d[i + 2]; n++; }
                        applyTint(rgbHue(r / n, gr / n, b / n));
                    } catch (e) { /* a tainted canvas: keep the id's hue */ }
                };
                img.src = track.artUrl;
            } catch (e) { /* keep the id's hue */ }
        }
    }
    function rgbHue(r, g, b) {
        var max = Math.max(r, g, b), min = Math.min(r, g, b), d = max - min, h = 0;
        if (d > 0) {
            if (max == r) h = ((g - b) / d) % 6;
            else if (max == g) h = (b - r) / d + 2;
            else h = (r - g) / d + 4;
        }
        return Math.round(h * 60 + 360) % 360;
    }
    var tintHue = null;
    // The flattened page copies these pixels for each damaged tile instead of drawing the gradients again.
    function paintBackdrop(id, colors, middle) {
        var c = $(id), w = window.innerWidth, h = window.innerHeight;
        var key = colors.join(",") + ":" + middle;
        if (c.width == w && c.height == h && c.backdropKey == key)
            return;
        if (c.width != w) c.width = w;
        if (c.height != h) c.height = h;
        var g = c.getContext("2d");
        g.setTransform(1, 0, 0, 1, 0, 0);
        // An ellipse at the top center reaches the farthest corners at radius one.
        g.translate(w / 2, 0);
        g.scale(w / Math.sqrt(2), h * Math.sqrt(2));
        var fill = g.createRadialGradient(0, 0, 0, 0, 0, 1);
        fill.addColorStop(0, colors[0]);
        fill.addColorStop(middle, colors[1]);
        fill.addColorStop(1, colors[2]);
        g.fillStyle = fill;
        g.fillRect(-1, 0, 2, 1);
        c.backdropKey = key;
    }
    function paintBackdrops() {
        var glow = window.getComputedStyle($("bg-base")).getPropertyValue("--glow").trim();
        paintBackdrop("bg-base", [glow, "#172822", "#161c10"], 0.55);
        paintBackdrop("bg-tint", tintHue === null ? ["#4a4a4a", "#222", "#0e1110"] :
            ["hsl(" + tintHue + ",45%,34%)", "hsl(" + tintHue + ",42%,16%)", "#0d0f0e"], 0.6);
    }
    function applyTint(hue) {
        tintHue = hue;
        paintBackdrops();
    }

    // The document
    // Shuffle and repeat on the outside, play in the middle.
    function controlButtons() {
        return '<button class="round" id="btn-shuffle" data-act="shuffle" aria-label="Shuffle" aria-pressed="false">' + icon("shuffle") + '</button>' +
            '<button class="round" id="btn-prev" data-act="prev" aria-label="Previous">' + icon("prev") + '</button>' +
            '<button class="round big" id="btn-play" data-act="play" aria-label="Play"></button>' +
            '<button class="round" id="btn-next" data-act="next" aria-label="Next">' + icon("next") + '</button>' +
            '<button class="round" id="btn-repeat" data-act="repeat" aria-label="Repeat" aria-pressed="false"></button>' +
            '<button class="here-pill" id="btn-here" data-act="here" hidden>Play here</button>';
    }
    // Over the bar: Lyrics and the video icon at its start, the Miiverse post button, the carousel and the
    // heart at its end. The GamePad has no carousel. Miiverse shows only with window.wiiu.community.
    function likeRow() {
        return '<div class="like"><button class="side-btn" id="btn-lyrics" data-act="lyrics" aria-label="Lyrics">' + lyricsLabel(false) + '</button>' +
            '<span class="gap"></span>' +
            '<button class="round" id="btn-miiverse" data-act="miiversepost" aria-label="Post to Miiverse" hidden>' + icon("miiverse") + '</button>' +
            '<button class="round" id="btn-carousel" data-act="carousel" aria-label="Show the art">' + icon("carousel") + '</button>' +
            '<button class="round heart" id="btn-heart" data-act="heart" aria-label="Like" aria-pressed="false">' + icon("heart") + '</button></div>';
    }
    function lyricsLabel(episode) {
        return icon(episode ? "notes" : "lyrics") + '<span class="label">' + (episode ? "Show Notes" : "Lyrics") + '</span>';
    }
    // The big logo on the pairing, reconnecting and error screens: the white wordmark for the
    // green backdrop. Fixed width and height so the layout holds while it decodes; alt is the title.
    var LOGO = '<img class="app-name" src="connectu-logo.png" width="480" height="96" alt="' + APP_NAME + '">';
    // The same file small, in the header band of the main screens.
    var BRAND = '<header id="head"><img class="brand" src="connectu-logo.png" width="267" height="53" alt="' + APP_NAME + '"></header>';
    function consoleName() {
        var s = snapshot || noEmoji(connect.snapshot);
        return esc((s && s.deviceName) || "this Wii U");
    }
    function build() {
        var steps = [
            'Connect your phone to the Wi-Fi this Wii U uses.',
            'Open Spotify on your phone and play a song.',
            'Tap Devices Available.',
            'Pick <b>' + consoleName() + '</b> from the list.'
        ];
        var stepsHtml = "";
        for (var i = 0; i < steps.length; i++)
            stepsHtml += '<li><span class="num">' + (i + 1) + '</span><span>' + steps[i] + '</span></li>';
        var tabs = "";
        for (var t = 0; t < TABS.length; t++)
            tabs += '<button class="tab" data-act="tab" data-tab="' + TABS[t][0] + '" aria-label="' + TABS[t][1] + '">' +
                icon(TABS[t][2]) + '<span class="label">' + TABS[t][1] + '</span></button>';
        app.innerHTML =
            '<canvas id="bg-base" aria-hidden="true"></canvas><canvas id="bg-tint" aria-hidden="true"></canvas><div id="stage">' +

            '<section class="screen" id="s-pairing" hidden><div class="center">' +
                LOGO +
                '<h1 class="big-title" id="pair-title"></h1>' +
                '<div class="pair-cols"><div class="steps"><ol>' + stepsHtml + '</ol>' +
                    '<div class="waiting"><span class="dots"><i></i><i></i><i></i></span><span>Waiting for your phone</span></div></div>' +
                    '<div class="alt"><button class="wide" id="btn-code" data-act="paircode">Other ways to connect</button>' +
                    '<div class="fallback" id="fallback" hidden><p class="h">Other ways to connect</p><div id="pair-qr"></div>' +
                    '<p class="code" id="pair-code"></p><p class="addr" id="pair-addr"></p><p class="left" id="pair-left"></p>' +
                    '<p class="pstatus" id="pair-status"></p><button class="wide" id="btn-newcode" data-act="paircode" hidden>Get a new code</button></div></div></div>' +
            '</div></section>' +

            '<section class="screen" id="s-reconnect" hidden><div class="center">' +
                LOGO +
                '<h1 class="big-title">You are signed in</h1>' +
                '<p class="err-text" id="rc-text">Reconnecting to Spotify.</p>' +
                '<div class="waiting"><span class="dots"><i></i><i></i><i></i></span><span>One moment</span></div>' +
                '<div class="forget-wrap"><button class="wide forget" data-act="forget" style="margin-top:28px">Forget this account</button></div>' +
            '</div></section>' +

            '<section class="screen" id="s-error" hidden><div class="center">' +
                LOGO +
                '<div class="err-ico">' + icon("warn") + '</div>' +
                '<h1 class="big-title" id="err-title">Playback stopped</h1>' +
                '<p class="err-text" id="err-text"></p>' +
                '<button class="wide" id="btn-retrynow" data-act="retrynow" hidden>Try again now</button>' +
                '<div class="forget-wrap"><button class="wide forget" id="btn-err-forget" data-act="forget">Forget this account</button></div>' +
            '</div></section>' +

            '<section class="screen" id="s-main" hidden>' +
                BRAND +
                '<nav id="tabs">' + tabs + '</nav>' +
                // With the GamePad on its own page (pad=1) the TV's Now Playing view has this where the tab bar was.
                '<div id="pad-head" aria-hidden="true">' + icon("bars") + '<span>Now Playing</span></div>' +

                '<div class="view" id="v-now">' +
                    '<div id="art-row"><div class="art side" id="art-prev"></div><div class="art side" id="art-next"></div>' +
                        '<button class="art" id="art-main" data-act="minimal" aria-label="' + (MINIMAL ? "Just the art and the controls" : "Album art") + '"><span class="overlay" id="ov"><span class="ring" id="ov-ring"></span></span></button></div>' +
                    '<div class="meta"><h1 id="title"><span class="lnk off" id="title-b" role="link" data-act="openalbum"></span></h1>' +
                        '<p id="artist"><span class="lnk off" id="artist-b" role="link" data-act="openartist"></span></p>' +
                        '<p id="album"><span class="lnk off" id="album-b" role="link" data-act="openalbum"></span></p><p id="status"></p></div>' +
                    '<button class="tv-pill" id="btn-video" data-act="video" aria-label="Switch to video" title="Switch to video" hidden>' + icon("video") + '<span class="label">Switch to video</span></button>' +
                    likeRow() +
                    '<div class="progress"><span class="time" id="t-pos">00:00</span><button class="bar" id="bar" data-act="seekbar" role="slider" aria-label="Position" disabled><span class="rail"><span class="fill" id="fill"></span></span></button><span class="time total" id="t-dur">00:00</span></div>' +
                    '<div class="controls">' + controlButtons() + '</div>' +
                    '<div id="chips"><button class="pill" id="chip-device" data-act="opendevices">' + icon("devices") + '<span id="chip-device-t"><b>Listening on</b> ' + consoleName() + '</span></button>' +
                        '<button class="pill" id="chip-sleep" data-act="sleep">' + icon("moon") + '<span id="chip-sleep-t">Sleep timer</span></button></div>' +
                    '<div id="side-queue">' +
                        '<div class="list" id="side-list"></div></div>' +
                '</div>' +

                '<div class="view" id="v-queue" hidden><h2 class="view-title">Play Queue</h2><div class="scroll"><div class="list" id="queue-list"></div></div></div>' +

                '<div class="view" id="v-devices" hidden><h2 class="view-title">Devices Available</h2><div class="scroll" id="dev-scroll"><div class="list" id="dev-list"></div>' +
                    '<p class="note">Pick a device to move the music there.</p>' +
                    '<p class="fine" id="disclaimer" tabindex="0">' + DISCLAIMER + '<span class="own">' + COPYRIGHT + '</span></p></div></div>' +

                '<div class="view" id="v-lib" hidden></div>' +

                '<div class="view" id="v-settings" hidden><h2 class="view-title">Settings</h2><div class="scroll" id="set-scroll"><div class="list" id="set-list"></div>' +
                    '<p class="fine" id="set-disclaimer" tabindex="0">' + DISCLAIMER + '<span class="own">' + COPYRIGHT + '</span></p></div></div>' +

                '<div class="view" id="v-lyrics" hidden>' +
                    '<div id="lyr-head"><button class="round" id="btn-lyr-back" data-act="back" aria-label="Back">' + icon("back") + '</button>' +
                        '<div class="art" id="lyr-art"></div><div class="txt"><p id="lyr-title"></p><p id="lyr-artist"></p></div>' +
                        '<button class="round" id="btn-lyr-play" data-act="play" aria-label="Play"></button></div>' +
                    '<div id="lyr-body"><ul id="lyr-list"></ul><p id="lyr-empty" hidden>No lyrics for this song</p></div>' +
                    '<div id="lyr-bar"><div class="fill" id="lyr-fill"></div></div>' +
                '</div>' +

                '<div class="view" id="v-video" hidden>' +
                    '<div id="vid-head"><button class="round" id="btn-vid-back" data-act="back" aria-label="Back">' + icon("back") + '</button>' +
                        '<div class="txt"><p id="vid-title"></p><p id="vid-artist"></p></div>' +
                        '<button class="round" id="btn-vid-full" data-act="vidfull" aria-label="Full screen" title="Full screen">' + icon("fullscreen") + '</button></div>' +
                    '<div id="vid-body"><video id="vid" muted playsinline></video><p id="vid-msg">Loading video</p>' +
                        '<div id="vid-topscrim"></div><div id="vid-info"><div class="art" id="vid-art"></div>' +
                            '<div class="txt"><p id="vid-i-title"></p><p id="vid-i-artist"></p><p id="vid-i-album"></p></div>' +
                            '<button class="round" id="btn-vid-exit" data-act="vidfull" aria-label="Exit full screen" title="Exit full screen">' + icon("exitfs") + '</button></div>' +
                        '<div id="vid-scrim"></div><div id="vid-ctl">' +
                            '<div class="progress"><span class="time" id="vt-pos">00:00</span><button class="bar" id="vid-bar" data-act="vidseek" role="slider" aria-label="Position" disabled><span class="rail"><span class="fill" id="vid-fill"></span></span></button><span class="time total" id="vt-rem">-00:00</span></div>' +
                            '<div class="vid-row">' +
                                '<div class="vid-side"></div>' +
                                '<div class="vid-mid">' +
                                    '<button class="round" id="btn-vid-prev" data-act="prev" aria-label="Previous">' + icon("prev") + '</button>' +
                                    '<button class="round big" id="btn-vid-play" data-act="play" aria-label="Play"></button>' +
                                    '<button class="round" id="btn-vid-next" data-act="next" aria-label="Next">' + icon("next") + '</button>' +
                                '</div>' +
                                '<div class="vid-side vid-end">' +
                                    '<button class="pill vid-chip" id="btn-vid-quality" data-act="quality" aria-label="Video quality" hidden><span id="vq-label"></span></button>' +
                                    '<button class="pill vid-chip" id="btn-vid-audio" data-act="vidaudio" aria-label="Switch to audio">' + icon("music") + '<span class="label">Switch to audio</span></button>' +
                                '</div>' +
                            '</div>' +
                        '</div></div>' +
                '</div>' +

                '<div id="menu" data-act="menuclose" hidden><div class="panel" data-act="none"><p class="h" id="menu-h">Sleep timer</p><div class="opts" id="sleep-opts"></div></div></div>' +
                '<div id="banner"><p class="msg" id="msg"></p></div>' +
            '</section>' +
            '<div id="confirm" data-act="confirmno" hidden><div class="panel" data-act="none"><p class="h">Forget this account?</p>' +
                '<p class="ctext">This Wii U signs out of Spotify. Connecting again takes your phone.</p>' +
                '<div class="opts"><button class="wide" id="btn-keep" data-act="confirmno">Keep it</button>' +
                '<button class="wide" id="btn-forget-yes" data-act="confirmyes">Forget</button></div></div></div>' +
            '<div id="share" data-act="shareno" data-state="ask" hidden><div class="panel" data-act="none">' +
                '<span class="mark">' + icon("miiverse") + '</span>' +
                '<p class="ask" id="share-ask">Do you want to share this to Miiverse?</p>' +
                '<div class="sopts" id="share-opts"><button class="sb yes" id="btn-share-yes" data-act="shareyes">Yes</button>' +
                '<button class="sb no" id="btn-share-no" data-act="shareno">Cancel</button></div>' +
                '<div class="swait" id="share-wait" hidden><span class="ring spin" aria-hidden="true"></span>' +
                '<p id="share-words">Getting Miiverse ready...</p></div></div></div>' +
            '</div>';
    }

    // Switch to video is a pill under the track info on the TV and, on the GamePad, a pill with its text above the artist.
    function placeVideoButton(l) {
        var b = $("btn-video"), meta = document.querySelector(".meta");
        if (!b || !meta)
            return;
        if (l == "gamepad") {
            b.className = "vid-pill";
            b.innerHTML = icon("video") + '<span class="label">Switch to video</span>';
            meta.insertBefore(b, meta.firstChild);
        } else {
            b.className = "tv-pill";
            b.innerHTML = icon("video") + '<span class="label">Switch to video</span>';
            meta.parentNode.insertBefore(b, meta.nextSibling);
        }
    }
    function layout() {
        paintBackdrops();
        var m = /[?&]view=(tv|gamepad)\b/.exec(window.location.search || "");
        var l = m ? m[1] : (window.innerWidth <= 900 ? "gamepad" : "tv");
        app.setAttribute("data-pad", /[?&]pad=1\b/.test(window.location.search || "") ? "1" : "0");
        if (app.getAttribute("data-layout") != l) {
            app.setAttribute("data-layout", l);
            placeVideoButton(l);
            if (shownPage) {
                var key = keyOfFocus();
                renderLib();
                var el = byKey(key);
                if (el)
                    el.focus();
            }
        }
        applyZoom(l);
        lyricMetrics = null;
        applyLyricScroll();
    }

    // A thin bar beside any box that scrolls, up while it scrolls and gone a second after. One bar
    // for each box, in the box's parent, which has to be the box's offset parent.
    function showScrollBar(box) {
        var parent = box.parentNode;
        if (!parent || box.offsetParent !== parent || box.scrollHeight <= box.clientHeight + 1)
            return;
        var bar = box._sbar;
        if (!bar || bar.parentNode !== parent) {
            bar = box._sbar = document.createElement("div");
            bar.className = "sbar";
            parent.appendChild(bar);
        }
        var h = box.clientHeight, minH = 28;
        var th = Math.max(minH, Math.round(h * h / box.scrollHeight));
        var room = h - th, span = box.scrollHeight - h;
        bar.style.height = th + "px";
        bar.style.top = Math.round(box.offsetTop + (span > 0 ? Math.min(1, Math.max(0, box.scrollTop / span)) * room : 0)) + "px";
        bar.style.left = (box.offsetLeft + box.offsetWidth - 9) + "px";
        bar.className = "sbar on";
        clearTimeout(box._sbarTimer);
        box._sbarTimer = setTimeout(function () { bar.className = "sbar"; }, 1000);
    }
    document.addEventListener("scroll", function (e) {
        var t = e.target;
        if (t && t.nodeType == 1 && t.id != "app")
            showScrollBar(t);
    }, true);

    // The page is a 1280 or an 854 wide design. The app's ?scale= (1 to 1.25) draws everything that
    // much bigger, and the gamepad layout on a 1280 picture lays out at 854 wide, the GamePad's
    // own size, so its targets and text come out as designed on the GamePad.
    var zoomKey = "";
    function applyZoom(l) {
        var m = /[?&]scale=([0-9.]+)/.exec(window.location.search || "");
        var s = m ? parseFloat(m[1]) : 1;
        if (!(s >= 1 && s <= 1.25)) s = 1;
        var z = s * (l == "gamepad" && window.innerWidth > 900 ? window.innerWidth / 854 : 1);
        var key = l + ":" + z.toFixed(3);
        if (key == zoomKey) return;
        zoomKey = key;
        app.style.zoom = z == 1 ? "" : String(z);
    }

    function render() {
        if (!snapshot)
            return;
        var state = snapshot.state;
        if (state != "reconnecting" && state != "connecting")
            playbackState = state;
        var next = connected(state) ? "main" : state == "connecting" ? "reconnect" : state == "error" ? "error" : "pairing";
        if (next == "pairing") {
            clearShuffle();
            clearTransfer();
        }
        if (next != screen) {
            var from = screen;
            screen = next;
            $("s-pairing").hidden = next != "pairing";
            $("s-reconnect").hidden = next != "reconnect";
            $("s-error").hidden = next != "error";
            $("s-main").hidden = next != "main";
            if (next != "main")
                closeMenu(false);
            if (next == "pairing")
                closeConfirm(false);
            // A new pairing starts the library over.
            if (next == "pairing") {
                resetLib();
                // The account was forgotten: its searches, plays and likes don't go to the next one.
                if (from)
                    clearKept();
                $("btn-code").focus();
            }
            // Back from the reconnect screen the view and the focus stay where they were.
            if (next == "main" && from != "reconnect") {
                mode = "compact";
                showView("now");
                focusFirst();
            }
            if (next == "main")
                probeTabs();
        }
        var retryBtn = $("btn-retrynow"), retryNew = retryBtn.hidden && !!retryAt;
        retryBtn.hidden = !retryAt;
        if (screen == "error" && !confirmOpen) {
            var held = document.activeElement;
            if (retryNew || !(held && visible(held) && $("s-error").contains(held)))
                (retryBtn.hidden ? $("btn-err-forget") : retryBtn).focus();
        }
        renderPairing();
        setText("err-text", errorText());
        // Why it is still signing in, when Spotify said, as when it refused this device.
        setText("rc-text", snapshot.error || "Reconnecting to Spotify.");
        // A network failure at sign-in isn't a stopped song.
        setText("err-title", /can't reach|connection dropped/i.test(snapshot.error || "") ? "Can't connect to Spotify" : "Playback stopped");
        renderTrack();
        renderState();
        renderModes();
        renderQueue();
        renderDevices();
        renderElsewhere();
        renderBar();
        renderSleep();
        renderSettings();
        runClock(playbackState == "playing");
        holdSounds(playbackState == "playing");
        renderPosition(positionNow(), snapshot.track ? snapshot.track.durationMs : 0);
    }

    // The UI sounds are off unless UI_SOUNDS=1 in env.txt; with them on, they stay quiet while music
    // plays. The page's mute ends with the page, so each state sets it again.
    function holdSounds(playing) {
        var s = window.wiiu && window.wiiu.sound;
        if (s && typeof s.mute === "function") s.mute(!!playing || !soundsOn());
    }

    // Settings. Quality, loudness and lyrics are kept by the app in settings.txt, which the snapshot
    // says with settings.kept. Until the app has a file the page sends its own pref: values once, as
    // the first-run seed, and the app writes the file from them. Sounds stay a pref: value. A setting env.txt
    // sets is the app's to keep, so its row shows the value and takes no press. UI_SOUNDS=1 turns the
    // sounds on whatever the page says. There is no Sounds row without window.wiiu.sound.
    var QUALITIES = [[96, "96"], [160, "160"], [320, "320"]];
    // Mirrored: the GamePad shows the TV page fitted. GamePad Optimized: it runs its own page. The
    // app builds its pages at start, so a change is the next start's.
    var DISPLAY_MODES = [[false, "Mirrored"], [true, "GamePad Optimized"]];
    var PREFS = { quality: "pref:quality", normalize: "pref:normalize", lyrics: "pref:lyrics", sounds: "pref:sounds" };
    function pref(name) {
        try { return window.localStorage.getItem(PREFS[name]); } catch (e) { return null; }
    }
    function setPref(name, value) {
        try { window.localStorage.setItem(PREFS[name], String(value)); } catch (e) { /* kept for this session only */ }
    }
    function settingsOf() { return (snapshot && snapshot.settings) || { quality: 160, normalize: true, lyrics: true, soundsForced: false, locked: [] }; }
    function lockedSetting(name) { return (settingsOf().locked || []).indexOf(name) >= 0; }
    function soundsApi() {
        var s = window.wiiu && window.wiiu.sound;
        return s && typeof s.mute === "function" ? s : null;
    }
    function soundsOn() { return settingsOf().soundsForced || pref("sounds") === "true"; }
    // What the page last asked the app for, so the same value isn't sent again at every snapshot.
    var sentSetting = {};
    function sendSettings() {
        var shown = settingsOf();
        if (shown.kept)
            return;
        var q = pref("quality"), n = pref("normalize"), l = pref("lyrics");
        if (q && !lockedSetting("quality") && +q != shown.quality && sentSetting.quality != q) { sentSetting.quality = q; callBridge("setSetting", "quality", +q); }
        if (n && !lockedSetting("normalize") && (n == "true") != shown.normalize && sentSetting.normalize != n) { sentSetting.normalize = n; callBridge("setSetting", "normalize", n == "true" ? 1 : 0); }
        if (l && !lockedSetting("lyrics") && (l == "true") != shown.lyrics && sentSetting.lyrics != l) { sentSetting.lyrics = l; callBridge("setSetting", "lyrics", l == "true" ? 1 : 0); }
    }
    function accountLine() {
        var who = (snapshot && snapshot.account) || "";
        // A name that is a long run of letters and digits is an id, which the page doesn't show.
        if (!who || (who.length >= 20 && /^[A-Za-z0-9]+$/.test(who) && /[0-9]/.test(who)))
            return "Signed in to Spotify";
        return "Signed in as " + who.slice(0, 30);
    }
    function settingRow(label, body, locked, hint) {
        return '<div class="set-row"><span class="set-text"><span class="set-label">' + label + '</span>' +
            (locked ? '<span class="set-note">Set in env.txt</span>' : hint ? '<span class="set-hint">' + hint + '</span>' : '') + '</span><span class="set-ctl">' + body + '</span></div>';
    }
    // The Miiverse homebrew community on the revival the console is on. The app's Config picks the
    // community, so open() gets no id and no revival. There is no row without window.wiiu.community.
    var communityLine = "";
    function communityApi() {
        var c = window.wiiu && window.wiiu.community;
        return c && typeof c.open == "function" ? c : null;
    }
    // The line under the row for an answer, "" for one that opened.
    function communityWords(a) {
        if (a && a.result == "opened")
            return "";
        if (a && a.reason == "community")
            return "This revival's homebrew community id is not known yet.";
        if (a && a.reason == "revival")
            return "No Miiverse revival found on this console.";
        if (a && a.reason == "busy")
            return "A Miiverse request is already pending.";
        return "Miiverse didn't open. Try again.";
    }
    function openCommunity() {
        var c = communityApi();
        if (!c)
            return;
        communityLine = "";
        c.open().then(function (a) {
            communityLine = communityWords(a);
            renderSettings();
        });
    }
    // The post button's words for a post() answer, "" for none. The post screen shows a post's
    // outcome itself, so posted, cancelled and a failure once it was asked to open get no words here.
    function postWords(a) {
        if (a && (a.result == "posted" || a.result == "cancelled" || (a.result == "failed" && a.reason == "screen")))
            return "";
        if (a && a.reason == "gap") {
            var s = Math.max(1, Math.ceil((+a.retryMs || 0) / 1000)), m = Math.ceil(s / 60);
            return "Miiverse needs a moment. Try again in " + (s < 60 ? s + (s == 1 ? " second." : " seconds.") : m + (m == 1 ? " minute." : " minutes."));
        }
        if (a && a.result == "refused" && (a.reason == "community" || a.reason == "revival" || a.reason == "busy"))
            return communityWords(a);
        if (a && a.result == "refused" && (a.field == "externalImage" || a.reason == "unproven" || a.reason == "unsupported"))
            return "The picture cannot be passed to Miiverse.";
        return "Miiverse didn't open. Try again.";
    }
    // "I'm listening to <artist> - <title>" within the post's 200 UTF-16 units. A long title is cut
    // with an ellipsis, never inside a surrogate pair; the artist is cut only when it alone is too long.
    var POST_MAX = 200;
    function cutText(text, room) {
        if (text.length <= room)
            return text;
        var at = Math.max(0, room - 1), c = text.charCodeAt(at - 1);
        if (at > 0 && c >= 0xd800 && c <= 0xdbff)
            at--;
        return text.slice(0, at) + "\u2026";
    }
    function postText(track) {
        var head = "I'm listening to " + cutText(subOf(track), POST_MAX - 24) + " - ";
        return stripEmoji(head + cutText(track.title || "", POST_MAX - head.length));
    }
    // The 800x450 now-playing card the post carries. The art loads with crossOrigin so the canvas stays
    // exportable; a host without CORS, a failed load or 4 s without an answer leaves the grey tile.
    // The Connect wordmark at 300x60, inline so a file: page can't taint the canvas with it.
    var CHIP_LOGO = "data:image/png;base64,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";
    var CHIP_ART_MS = 4000;
    function chipLoad(src, cors) {
        return new Promise(function (resolve) {
            var img = new Image(), done = false, timer;
            function end(ok) {
                if (done)
                    return;
                done = true;
                clearTimeout(timer);
                resolve(ok ? img : null);
            }
            img.onload = function () { end(img.naturalWidth > 0); };
            img.onerror = function () { end(false); };
            if (cors)
                img.crossOrigin = "anonymous";
            timer = setTimeout(function () { end(false); }, cors ? CHIP_ART_MS : 8000);
            img.src = src;
        });
    }
    function chipFit(ctx, text, maxw) {
        if (ctx.measureText(text).width <= maxw)
            return text;
        while (text.length > 1 && ctx.measureText(text + "…").width > maxw)
            text = text.slice(0, -1);
        return text.replace(/\s+$/, "") + "…";
    }
    function chipWrap(ctx, text, maxw, lines) {
        var words = text.split(/\s+/), out = [], line = "", i, next;
        for (i = 0; i < words.length; i++) {
            next = line ? line + " " + words[i] : words[i];
            if (line && ctx.measureText(next).width > maxw) {
                out.push(line);
                line = words[i];
                if (out.length == lines - 1)
                    return out.concat(chipFit(ctx, words.slice(i).join(" "), maxw));
            } else {
                line = next;
            }
            if (!line.includes(" ") && ctx.measureText(line).width > maxw)
                line = chipFit(ctx, line, maxw);
        }
        return out.concat(chipFit(ctx, line, maxw));
    }
    function chipRound(ctx, x, y, w, h, r) {
        ctx.beginPath();
        ctx.moveTo(x + r, y);
        ctx.arcTo(x + w, y, x + w, y + h, r);
        ctx.arcTo(x + w, y + h, x, y + h, r);
        ctx.arcTo(x, y + h, x, y, r);
        ctx.arcTo(x, y, x + w, y, r);
        ctx.closePath();
    }
    function chipDraw(ctx, track, logo, art, away) {
        var F = '"Figtree", sans-serif', x = 296, mw = 800 - 52 - x, y = 112, lines, i, g;
        g = ctx.createLinearGradient(0, 0, 0, 360);
        g.addColorStop(0, "#36605f");
        g.addColorStop(1, "#0e1110");
        ctx.fillStyle = g;
        ctx.fillRect(0, 0, 800, 450);
        ctx.fillStyle = "#222222";
        chipRound(ctx, 28, 28, 744, 324, 22);
        ctx.fill();
        ctx.textBaseline = "top";
        ctx.fillStyle = "#84bd00";
        ctx.font = "800 38px " + F;
        ctx.fillText("NOW PLAYING", 52, 52);
        ctx.save();
        chipRound(ctx, 52, 112, 220, 220, 14);
        ctx.clip();
        ctx.fillStyle = "#3e3e3e";
        ctx.fillRect(52, 112, 220, 220);
        if (art)
            ctx.drawImage(art, 52, 112, 220, 220);
        else {
            ctx.fillStyle = "#626262";
            ctx.beginPath();
            ctx.arc(162, 222, 50, 0, 6.2832);
            ctx.fill();
            ctx.fillStyle = "#3e3e3e";
            ctx.beginPath();
            ctx.arc(162, 222, 12, 0, 6.2832);
            ctx.fill();
        }
        ctx.restore();
        ctx.fillStyle = "#fbffff";
        ctx.font = "800 36px " + F;
        lines = chipWrap(ctx, track.title || "", mw, 2);
        for (i = 0; i < lines.length; i++, y += 44)
            ctx.fillText(lines[i], x, y);
        y += 8;
        ctx.fillStyle = "#c3c8c2";
        ctx.font = "600 30px " + F;
        lines = chipWrap(ctx, subOf(track), mw, 2);
        for (i = 0; i < lines.length; i++, y += 36)
            ctx.fillText(lines[i], x, y);
        y += 6;
        ctx.font = "500 26px " + F;
        ctx.fillText(chipFit(ctx, away ? "on " + away.deviceName : track.album || "", mw), x, y);
        ctx.fillStyle = "#000000";
        ctx.fillRect(0, 372, 800, 78);
        if (logo)
            ctx.drawImage(logo, 772 - Math.round(48 * logo.naturalWidth / logo.naturalHeight), 387, Math.round(48 * logo.naturalWidth / logo.naturalHeight), 48);
        else {
            ctx.fillStyle = "#fbffff";
            ctx.font = "800 30px " + F;
            ctx.textAlign = "right";
            ctx.fillText("Spotify ConnectU", 772, 392);
            ctx.textAlign = "left";
        }
    }
    // PNG bytes of the card, or null without a canvas or when the canvas won't export.
    function chipPng(track) {
        var cv = document.createElement("canvas"), ctx = cv.getContext && cv.getContext("2d");
        if (!ctx || !track)
            return Promise.resolve(null);
        cv.width = 800;
        cv.height = 450;
        var fonts = document.fonts && document.fonts.load ? document.fonts.load('800 36px "Figtree"').catch(function () {}) : Promise.resolve();
        return Promise.all([chipLoad(CHIP_LOGO, false), track.artUrl ? chipLoad(track.artUrl, true) : null, fonts]).then(function (r) {
            try {
                chipDraw(ctx, track, r[0], r[1], elsewhereNow());
                var bin = atob(cv.toDataURL("image/png").split(",")[1] || ""), bytes = new Uint8Array(bin.length), i;
                for (i = 0; i < bin.length; i++)
                    bytes[i] = bin.charCodeAt(i);
                return bytes.length > 8 ? bytes : null;
            } catch (e) {
                return null;
            }
        });
    }
    // The share dialog. A press of the Miiverse button asks first, with Yes focused. Yes turns the box into
    // a status box with a spinner until the post screen has the foreground (community.pending going
    // false), the answer, the page being hidden or READY_MS, whichever comes first, and it takes no input
    // until then. A bridge with no pending keeps it until the answer or READY_MS. A gap the bridge answered
    // is kept for that bridge, so a press inside it is refused before the dialog opens.
    var READY_MS = 20000;
    var posting = false, postSent = false, gapUntil = 0, gapFrom = null;
    var shareState = "", shareAt = 0, shareTimer = 0;
    function shareShow(state) {
        shareState = state;
        $("share").hidden = !state;
        $("share").setAttribute("data-state", state || "ask");
        $("share-ask").hidden = state != "ask";
        $("share-opts").hidden = state != "ask";
        $("share-wait").hidden = state != "wait";
    }
    function openShare() {
        if (menuOpen)
            closeMenu(false);
        shareAt = nowMs();
        shareShow("ask");
        $("btn-share-yes").focus();
    }
    function closeShare(refocus) {
        var from = $("btn-miiverse");
        if (!shareState)
            return;
        clearTimeout(shareTimer);
        shareShow("");
        if (refocus && visible(from))
            from.focus();
    }
    function readyOff() {
        postSent = false;
        closeShare(true);
    }
    window.addEventListener("wiiucommunitypending", function (e) {
        if (postSent && e.detail && e.detail.pending === false)
            readyOff();
    });
    document.addEventListener("visibilitychange", function () {
        if (document.hidden && shareState == "wait")
            readyOff();
    });
    function nextFrame(fn) {
        if (window.requestAnimationFrame)
            requestAnimationFrame(function () { setTimeout(fn, 0); });
        else
            setTimeout(fn, 0);
    }
    // The warning for a press the bridge would refuse before any work, "" for none.
    function shareRefusal(c) {
        var wait = gapFrom === c ? gapUntil - Date.now() : 0;
        if (c.revival === "")
            return communityWords({ reason: "revival" });
        if (wait > 0)
            return postWords({ result: "refused", reason: "gap", retryMs: wait });
        return "";
    }
    function postNowPlaying() {
        var c = communityApi(), track = snapshot && shownTrack(), words;
        if (!c || typeof c.post != "function" || !track || posting || shareState || confirmOpen)
            return;
        words = shareRefusal(c);
        if (words) {
            banner(words, true);
            return;
        }
        openShare();
    }
    // Yes: the box turns into the status box, and the chip is drawn a frame later.
    function sharePost() {
        var c = communityApi(), track = snapshot && shownTrack(), words;
        if (shareState != "ask" || posting)
            return;
        words = c && typeof c.post == "function" && track ? shareRefusal(c) : "";
        if (!c || typeof c.post != "function" || !track || words) {
            closeShare(true);
            if (words)
                banner(words, true);
            return;
        }
        posting = true;
        shareShow("wait");
        shareTimer = setTimeout(readyOff, READY_MS);
        nextFrame(function () {
            chipPng(track).then(function (png) {
                var body = { text: postText(track) };
                if (png) {
                    body.externalImage = png;
                    body.unproven = { externalImage: true };
                }
                var answer = c.post(body);
                postSent = true;
                if ("pending" in c && !c.pending)
                    readyOff();
                return answer;
            }).then(function (a) {
                posting = false;
                readyOff();
                if (a && a.reason == "gap") {
                    gapFrom = c;
                    gapUntil = Date.now() + (+a.retryMs || 0);
                }
                var words = postWords(a);
                if (words)
                    banner(words, true);
            }, function () {
                posting = false;
                readyOff();
                banner(postWords(null), true);
            });
        });
    }
    function toggleBtn(name, on, locked) {
        return '<button class="wide pick' + (on ? ' on' : '') + '" data-act="settoggle" data-name="' + name + '" aria-pressed="' + (on ? "true" : "false") + '"' + (locked ? ' disabled' : '') + '>' + (on ? "On" : "Off") + '</button>';
    }
    function renderSettings() {
        var list = $("set-list");
        if (!list || !snapshot)
            return;
        var shown = settingsOf(), html = "", i;
        var q = "";
        for (i = 0; i < QUALITIES.length; i++)
            q += '<button class="wide pick' + (shown.quality == QUALITIES[i][0] ? ' on' : '') + '" data-act="setquality" data-n="' + QUALITIES[i][0] + '" aria-pressed="' + (shown.quality == QUALITIES[i][0]) + '"' +
                (lockedSetting("quality") ? ' disabled' : '') + '>' + QUALITIES[i][1] + '</button>';
        html += settingRow("Quality (kbit/s)", q, lockedSetting("quality"));
        html += settingRow("Loudness", toggleBtn("normalize", shown.normalize, lockedSetting("normalize")), lockedSetting("normalize"));
        html += settingRow("Lyrics", toggleBtn("lyrics", shown.lyrics, lockedSetting("lyrics")), lockedSetting("lyrics"));
        var d = "";
        for (i = 0; i < DISPLAY_MODES.length; i++)
            d += '<button class="wide pick' + (!!shown.gamepad == DISPLAY_MODES[i][0] ? ' on' : '') + '" data-act="setdisplay" data-n="' + (DISPLAY_MODES[i][0] ? 1 : 0) + '" aria-pressed="' + (!!shown.gamepad == DISPLAY_MODES[i][0]) + '"' +
                (lockedSetting("gamepad") ? ' disabled' : '') + '>' + DISPLAY_MODES[i][1] + '</button>';
        html += settingRow("Display Mode", d, lockedSetting("gamepad"), "Takes effect the next time you open the app");
        if (soundsApi())
            html += settingRow("Sounds", toggleBtn("sounds", soundsOn(), shown.soundsForced), shown.soundsForced);
        html += settingRow("Sleep timer", '<button class="wide' + (sleepMode != "off" ? ' on' : '') + '" id="btn-sleep-set" data-act="sleep">Set</button>', false, esc(sleepMode != "off" ? sleepLabel() : "Off"));
        html += settingRow("Devices", '<button class="wide" id="btn-devices" data-act="opendevices">View</button>');
        if (communityApi())
            html += settingRow("Miiverse community", '<button class="wide" id="btn-community" data-act="community">Open</button>', false, esc(communityLine));
        html += '<div class="set-row account"><span class="set-label" id="set-account">' + esc(accountLine()) + '</span><span class="set-ctl"><button class="wide forget" data-act="forget">Forget</button></span></div>';
        if (list.getAttribute("data-html") == html)
            return;
        // The pressed control keeps the focus when its row is drawn again.
        var at = document.activeElement, held = at && list.contains(at) ? [at.getAttribute("data-act"), at.getAttribute("data-name"), at.getAttribute("data-n")] : null;
        list.innerHTML = html;
        list.setAttribute("data-html", html);
        if (held) {
            var all = list.querySelectorAll("button");
            for (i = 0; i < all.length; i++)
                if (all[i].getAttribute("data-act") == held[0] && all[i].getAttribute("data-name") == held[1] && all[i].getAttribute("data-n") == held[2]) {
                    all[i].focus();
                    break;
                }
        }
    }
    function setQuality(n) {
        if (lockedSetting("quality"))
            return;
        setPref("quality", n);
        sentSetting.quality = String(n);
        if (!callBridge("setSetting", "quality", n))
            banner("Couldn't change that. Try again.", true);
    }
    function setDisplayMode(on) {
        if (lockedSetting("gamepad"))
            return;
        if (!callBridge("setSetting", "gamepad", on ? 1 : 0))
            banner("Couldn't change that. Try again.", true);
    }
    function toggleSetting(name) {
        if (name == "sounds") {
            if (settingsOf().soundsForced)
                return;
            setPref("sounds", !soundsOn());
            holdSounds(playbackState == "playing");
            renderSettings();
            return;
        }
        if (lockedSetting(name))
            return;
        var on = !settingsOf()[name];
        setPref(name, on);
        sentSetting[name] = String(on);
        if (!callBridge("setSetting", name, on ? 1 : 0))
            banner("Couldn't change that. Try again.", true);
    }

    // What the snapshot says about another device playing, the sleep timer and the pairing code,
    // with the defaults an older bridge's snapshot leaves out.
    function elsewhereNow() { return snapshot && snapshot.elsewhere ? snapshot.elsewhere : null; }
    function isEpisode(track) { return !!track && track.kind == "episode"; }
    // The line under a title: an episode's show, else the artist.
    function subOf(track) {
        var artist = Array.isArray(track.artist) ? track.artist.join(", ") : track.artist;
        return isEpisode(track) ? track.show || artist || "" : artist || "";
    }
    // What now playing shows: the other device's track while it plays there.
    function shownTrack() {
        var away = elsewhereNow();
        return away ? away.track || null : snapshot.track;
    }
    // Where the playing track is in the queue: queueAt, or by its id when that's -1 or missing.
    function playingAt() {
        var q = snapshot.queue || [], track = snapshot.track, at = snapshot.queueAt;
        if (typeof at == "number" && at >= 0 && at < q.length)
            return at;
        for (var i = 0; track && i < q.length; i++)
            if (q[i].id == track.id)
                return i;
        return -1;
    }

    // The error, with the wait before the next try counted down while one is pending.
    function errorText() {
        var text = snapshot.error || "";
        if (!text || !retryAt)
            return text;
        var s = Math.max(0, Math.ceil((retryAt - nowMs()) / 1000));
        return text + " Trying again in " + s + (s == 1 ? " second." : " seconds.");
    }
    function takeRetry(ms) {
        retryAt = ms > 0 ? nowMs() + ms : 0;
        clearInterval(retryTimer);
        retryTimer = retryAt ? setInterval(function () {
            setText("err-text", errorText());
            if (nowMs() >= retryAt) {
                clearInterval(retryTimer);
                retryTimer = 0;
            }
        }, 1000) : 0;
    }

    var CODE_STATUS = { waiting: "Waiting for you to approve it", expired: "The code ran out, get a new one", error: "Couldn't get a code" };
    function renderPairing() {
        setText("pair-title", snapshot.pairingText || "Connect from your phone");
        var p = screen == "pairing" ? snapshot.pairingCode : null;
        $("fallback").hidden = !p;
        $("btn-code").hidden = !!p;
        if (!p) {
            codeEndsAt = 0;
            codeLink = null;
            ensureTicker();
            return;
        }
        var has = !!p.code;
        $("pair-qr").hidden = $("pair-code").hidden = $("pair-addr").hidden = !has;
        setText("pair-code", p.code);
        setText("pair-addr", has ? "Go to " + p.url + " on any device and type this code" : "");
        if (has && p.link != codeLink) {
            codeLink = p.link;
            var q = window.connectQr && window.connectQr.encode(p.link || "");
            $("pair-qr").innerHTML = q ? window.connectQr.svg(q, "QR code of the link") : "";
        }
        codeEndsAt = p.status == "waiting" && p.expiresInMs > 0 ? nowMs() + p.expiresInMs : 0;
        setText("pair-status", CODE_STATUS[p.status] || "");
        $("btn-newcode").hidden = p.status != "expired" && p.status != "error";
        renderCodeLeft();
        ensureTicker();
    }
    function renderCodeLeft() {
        var left = codeEndsAt ? Math.max(1, Math.ceil((codeEndsAt - nowMs()) / 60000)) : 0;
        setText("pair-left", left ? left + " min left" : "");
    }

    function renderTrack() {
        var track = shownTrack(), local = snapshot.track;
        var id = track ? track.id : null;
        var episode = isEpisode(track);
        var artistUri = track && !episode ? track.artistUri || "" : "", albumUri = track && !episode ? track.albumUri || "" : "";
        setText("title-b", track ? track.title : "Nothing playing");
        setText("artist-b", track ? subOf(track) : "Pick a song from Browse or Your Music");
        $("artist").classList.toggle("hint", !track);
        setText("album-b", track && !episode ? track.album : "");
        setLink($("title-b"), albumUri);
        setLink($("artist-b"), artistUri);
        setLink($("album-b"), albumUri);
        if (id != lastTrackId)
            seekClear("track changed");
        setArt($("art-main"), track);
        var q = snapshot.queue || [], at = elsewhereNow() ? -1 : playingAt();
        var prev = at > 0 ? q[at - 1] : q.length > 1 && at == 0 ? q[q.length - 1] : null;
        var nxt = at >= 0 && at < q.length - 1 ? q[at + 1] : q.length > 1 && at >= 0 ? q[0] : null;
        setArt($("art-prev"), prev);
        setArt($("art-next"), nxt);
        setArt($("lyr-art"), local);
        setText("lyr-title", local ? local.title : "");
        setText("lyr-artist", local ? subOf(local) : "");
        setHeart($("btn-heart"), track && likedOf(id));
        if (id != lastTrackId) {
            slide(id, at);
            lastTrackId = id;
            setTint(track);
        }
        var lid = local ? local.id : null, notes = isEpisode(local) ? local.description || "" : "";
        if (lid != lastLyricId || notes != lastNotes) {
            lastLyricId = lid;
            lastNotes = notes;
            buildLyrics();
        }
        setLyricsLabels(isEpisode(local));
        setText("vid-title", local ? local.title : "");
        setText("vid-artist", local ? subOf(local) : "");
        setArt($("vid-art"), local);
        setText("vid-i-title", local ? local.title : "");
        setText("vid-i-artist", local ? subOf(local) : "");
        setText("vid-i-album", local && !isEpisode(local) ? local.album : "");
        updateVideoPill();
        setCard();
    }
    // An episode's lyrics button says Show notes.
    function setLyricsLabels(episode) {
        if (episode === lastEpisode)
            return;
        lastEpisode = episode;
        $("btn-lyrics").setAttribute("aria-label", episode ? "Show notes" : "Lyrics");
        $("btn-lyrics").innerHTML = lyricsLabel(episode);
    }
    // The app's screensaver card follows the track, sent once for each new one, and not for a track
    // that's being skipped. An episode's artist is its show, and a track playing on another device
    // names the device where the album goes.
    function setCard() {
        var idle = window.wiiu && window.wiiu.idle, away = elsewhereNow();
        var track = away ? away.track : snapshot.track;
        if (!track || !idle || typeof idle.setCard !== "function" || snapshot.state == "unavailable")
            return;
        var card = { title: track.title || "", artist: subOf(track), album: away ? "on " + away.deviceName : track.album || "", artUrl: track.artUrl || "" };
        var key = JSON.stringify(card);
        if (key == lastCard)
            return;
        lastCard = key;
        idle.setCard(card);
    }
    var lastAt = -1;
    function slide(id, at) {
        var el = $("art-main");
        var dir = at > lastAt ? "slide-left" : "slide-right";
        lastAt = at;
        if (!id || lastTrackId === null || mode != "carousel")
            return;
        el.style.transition = "none";
        el.className += " " + dir;
        void el.offsetWidth;
        el.style.transition = "";
        el.className = el.className.replace(" " + dir, "");
    }

    function renderState() {
        var state = snapshot.state, away = elsewhereNow();
        // Playback state is retained while the connection recovers.
        var playing = playbackState == "playing" || playbackState == "buffering";
        renderState.playing = playing;
        if (renderState.drawn !== playing) {
            renderState.drawn = playing;
            var playIcon = icon(playing ? "pause" : "play");
            $("btn-play").innerHTML = '<span class="play-icon">' + playIcon + '</span>';
            $("btn-lyr-play").innerHTML = playIcon;
            $("btn-play").setAttribute("aria-label", playing ? "Pause" : "Play");
            $("btn-lyr-play").setAttribute("aria-label", playing ? "Pause" : "Play");
            $("btn-vid-play").innerHTML = '<span class="play-icon">' + playIcon + '</span>';
            $("btn-vid-play").setAttribute("aria-label", playing ? "Pause" : "Play");
            vidWake();
        }
        // Another device's track has no transport here, and a skip ends the video anyway.
        $("btn-vid-prev").disabled = $("btn-vid-next").disabled = !!away;
        var ov = $("ov"), ring = $("ov-ring");
        ov.className = "overlay" + (!away && (state == "paused" || state == "buffering") ? " on" : "");
        ring.className = "ring" + (!away && state == "buffering" ? " spin" : "");
        ring.innerHTML = !away && state == "paused" ? icon("play") : "";
        var status = away ? (away.paused ? "Paused on " : "Playing on ") + away.deviceName :
            state == "buffering" ? "Buffering" : state == "paused" ? "Paused" :
            state == "unavailable" ? "Skipping to the next track" : state == "reconnecting" ? "Reconnecting" : "";
        var st = $("status");
        st.textContent = status;
        st.className = !away && state == "unavailable" ? "warn" : !away && state == "reconnecting" ? "chip" : "";
        setCard();
        if (state == "unavailable")
            banner(snapshot.error || "This track isn't available", true, 0);
        else if (state == "paused" && snapshot.error && !away)
            banner(snapshot.error, true, 0);
        else if (banner.stateBanner)
            banner(null);
    }
    function banner(text, warn, ms) {
        var el = $("msg");
        clearTimeout(bannerTimer);
        banner.stateBanner = !!text && ms === 0;
        el.textContent = text || "";
        el.className = "msg" + (text ? " on" : "") + (warn ? " warn" : "");
        if (text && ms !== 0)
            bannerTimer = setTimeout(function () { banner(null); }, ms || 2600);
    }

    function renderModes() {
        var sh = $("btn-shuffle"), rp = $("btn-repeat");
        sh.className = "round" + (snapshot.shuffle ? " on" : "");
        sh.setAttribute("aria-pressed", snapshot.shuffle ? "true" : "false");
        rp.className = "round" + (snapshot.repeat != "off" ? " on" : "");
        rp.setAttribute("aria-pressed", snapshot.repeat != "off" ? "true" : "false");
        rp.setAttribute("aria-label", snapshot.repeat == "track" ? "Repeat one" : snapshot.repeat == "context" ? "Repeat all" : "Repeat");
        rp.innerHTML = icon(snapshot.repeat == "track" ? "repeat1" : "repeat");
    }
    // jump is an accepted seek or a playback load, which the lyrics land on at once.
    function renderPosition(positionMs, durationMs, jump) {
        if (seekDrag)
            positionMs = seekDragMs;
        var frac = durationMs ? Math.min(1, positionMs / durationMs) : 0;
        setText("t-pos", clock(positionMs));
        setText("t-dur", clock(durationMs));
        renderProgress("fill", frac);
        renderProgress("lyr-fill", frac);
        renderProgress("vid-fill", frac);
        setText("vt-pos", clock(positionMs));
        setText("vt-rem", "-" + clock(Math.max(0, (durationMs || 0) - positionMs)));
        // A drag shows where it would go; the lyrics wait for the seek.
        if (!seekDrag)
            followLyrics(lyricPosition(positionMs), jump);
    }

    var PROGRESS_BAR_PARTS = 32;
    // Each piece clips its fill, so a position update damages only the pieces at the moving edge.
    function renderProgress(id, frac) {
        var bar = $(id), parts = bar.childNodes, html = "", i;
        if (!parts.length) {
            for (i = 0; i < PROGRESS_BAR_PARTS; i++)
                html += "<span><i></i></span>";
            bar.innerHTML = html;
        }
        var value = Math.max(0, Math.min(1, frac)) * PROGRESS_BAR_PARTS;
        if (!(value >= 0)) value = 0;
        if (value == bar.progress)
            return;
        var previous = bar.progress >= 0 ? bar.progress : -1;
        for (i = Math.max(0, Math.floor(Math.min(value, previous))); i <= Math.min(parts.length - 1, Math.floor(Math.max(value, previous))); i++) {
            var transform = "scaleX(" + Math.max(0, Math.min(1, value - i)) + ")";
            if (parts[i].firstChild.style.transform != transform)
                parts[i].firstChild.style.transform = transform;
        }
        bar.progress = value;
    }

    // A title, artist or album is a control while the track has the uri of its page.
    function setLink(el, uri) {
        el.classList.toggle("off", !uri);
        if (uri)
            el.setAttribute("tabindex", "0");
        else
            el.removeAttribute("tabindex");
    }

    function setHeart(btn, on) {
        btn.className = btn.className.replace(" on", "") + (on ? " on" : "");
        btn.setAttribute("aria-pressed", on ? "true" : "false");
        btn.setAttribute("aria-label", on ? "Remove from Your Music" : "Like");
    }

    // Queue
    // A row's picture: the placeholder, with the smallest cover over it once it has loaded.
    function rowArtHtml(track) {
        var url = track.thumbUrl || track.artUrl || "";
        return '<div class="art" style="background-image:' + esc(artFor(track.id || track.title).image) + '">' +
            (url ? '<img class="pic" alt="" data-qart="' + esc(url) + '">' : '') + '</div>';
    }
    // The covers of a drawn queue list go through the page's loader: at most ART_MAX_INFLIGHT at once,
    // a loaded one held in the thumbnail cache.
    function queueArt(list) {
        var imgs = list.querySelectorAll("img[data-qart]");
        for (var i = 0; i < imgs.length; i++)
            wantArt(imgs[i], imgs[i].getAttribute("data-qart"), false);
    }
    function rowHtml(track, o) {
        var uid = track.uid || "", liked = likedOf(track.id);
        var html = '<li class="row' + (o.current ? " current" : "") + '"><button class="row-main" data-act="qplay" data-uid="' + esc(uid) + '" data-id="' + esc(track.id) + '">' +
            rowArtHtml(track) + '<span class="txt"><p class="t">' + esc(track.title) + '</p><p class="a">' + esc(subOf(track)) + '</p></span>' +
            '<span class="d">' + clock(track.durationMs) + '</span></button>' +
            '<button class="round heart' + (liked ? " on" : "") + '" data-act="rowheart" data-id="' + esc(track.id) + '" aria-pressed="' + (liked ? "true" : "false") +
            '" aria-label="Like ' + esc(track.title) + '">' + icon("heart") + '</button>';
        if (o.edit && uid && !o.current) {
            var name = esc(track.title);
            html += o.first ? '<span class="gap"></span>' : '<button class="round qbtn" data-act="qup" data-uid="' + esc(uid) + '" aria-label="Move ' + name + ' up">' + icon("up") + '</button>';
            html += o.last ? '<span class="gap"></span>' : '<button class="round qbtn" data-act="qdown" data-uid="' + esc(uid) + '" aria-label="Move ' + name + ' down">' + icon("open") + '</button>';
            html += '<button class="round qbtn" data-act="qremove" data-uid="' + esc(uid) + '" aria-label="Remove ' + name + ' from the queue">' + icon("remove") + '</button>';
        }
        return html + '</li>';
    }
    function groupRows(list, edit) {
        var html = "";
        for (var i = 0; i < list.length; i++)
            html += rowHtml(list[i], { edit: edit, first: i == 0, last: i == list.length - 1 });
        return html;
    }
    // Now Playing, then what was added to the queue, then what the album or playlist goes on with.
    // Only the Queue tab's rows have the buttons that change the queue.
    function queueHtml(edit) {
        var q = snapshot.queue || [], at = playingAt(), html = "";
        if (!q.length)
            return '<p class="empty">Nothing is queued</p>';
        if (at >= 0)
            html += '<p class="group">Now Playing</p><ul>' + rowHtml(q[at], { current: true }) + '</ul>';
        var queued = [], context = [];
        for (var j = at + 1; j < q.length; j++)
            (q[j].provider == "queue" ? queued : context).push(q[j]);
        if (queued.length)
            html += '<div class="ghead"><p class="group">Next in queue</p>' +
                (edit ? '<button class="wide" data-act="qclear">Clear queue</button>' : '') + '</div><ul>' + groupRows(queued, edit) + '</ul>';
        if (context.length)
            html += '<p class="group">Next from this album or playlist</p><ul>' + groupRows(context, edit) + '</ul>';
        return html;
    }
    // Counts the queue events, so the list is compared by a number and not by its JSON.
    var queueKey = "", queueRev = 0;
    // The row to focus again once the lists are drawn over: the same button of the same entry, else
    // another of its buttons, else the row at the same place.
    function queueFocus() {
        var a = document.activeElement, list = a && a.closest ? a.closest("#queue-list") : null;
        if (!list)
            return null;
        var li = a.closest("li"), rows = list.querySelectorAll("li");
        return { act: a.getAttribute("data-act"), uid: a.getAttribute("data-uid") || "", at: Array.prototype.indexOf.call(rows, li) };
    }
    function restoreFocus(was) {
        var list = $("queue-list"), pick = null, acts = [was.act, "qplay", "qup", "qdown"], i;
        for (i = 0; i < acts.length && !pick && was.uid; i++)
            pick = list.querySelector('[data-act="' + acts[i] + '"][data-uid="' + was.uid + '"]');
        if (!pick) {
            var rows = list.querySelectorAll("li");
            var row = rows[Math.min(was.at, rows.length - 1)];
            pick = row ? row.querySelector(".row-main") : list.querySelector("button");
        }
        if (pick)
            pick.focus();
    }
    function renderQueue() {
        var key = queueRev + ":" + playingAt() + ":" + (snapshot.track ? snapshot.track.id : "");
        if (key == queueKey)
            return;
        queueKey = key;
        var was = queueFocus();
        $("queue-list").innerHTML = queueHtml(true);
        $("side-list").innerHTML = queueHtml(false);
        // The list on the screen asks for its covers first.
        var shown = view == "queue" ? ["queue-list", "side-list"] : ["side-list", "queue-list"];
        queueArt($(shown[0]));
        queueArt($(shown[1]));
        if (was)
            restoreFocus(was);
    }

    // Devices: this console first, then the account's others.
    function deviceIcon(kind) {
        var k = String(kind || "").toLowerCase();
        return k == "computer" ? "computer" : k == "tv" || k == "screen" || k == "castvideo" || k == "stb" ? "screen" :
            k == "smartphone" || k == "tablet" ? "smartphone" : "devices";
    }
    var devKey = "";
    function renderDevices() {
        var away = elsewhereNow();
        var d = '<button class="dev here' + (away ? "" : " active") + '" data-act="dev" data-id="here">' + icon("devices") + '<span class="n">' + consoleName() + '</span>' +
            (away ? '' : '<span class="s">Listening on ' + consoleName() + '</span>') + '</button>';
        var others = snapshot.devices || [];
        for (var i = 0; i < others.length; i++) {
            var o = others[i], on = !!o.active || (!!away && away.deviceId == o.id);
            d += '<button class="dev other' + (on ? " active" : "") + '" data-act="dev" data-id="' + esc(o.id) + '">' + icon(deviceIcon(o.kind)) +
                '<span class="n">' + esc(o.name) + '</span>' + (on ? '<span class="s">Playing</span>' : '') + '</button>';
        }
        if (d != devKey) {
            var focusId = document.activeElement && document.activeElement.closest && document.activeElement.closest("#dev-list") ? document.activeElement.getAttribute("data-id") : null;
            devKey = d;
            $("dev-list").innerHTML = d;
            if (focusId) {
                var again = $("dev-list").querySelector('[data-id="' + focusId + '"]');
                if (again)
                    again.focus();
            }
        }
    }
    function callBridge(name) {
        var args = Array.prototype.slice.call(arguments, 1);
        try {
            return typeof connect[name] == "function" && connect[name].apply(connect, args) === true;
        } catch (e) {
            return false;
        }
    }
    function deviceName(id) {
        var list = snapshot.devices || [];
        for (var i = 0; i < list.length; i++)
            if (list[i].id == id)
                return list[i].name;
        return "that device";
    }
    var pendingTransfer = null, transferTimer = 0;
    function clearTransfer() {
        pendingTransfer = null;
        clearTimeout(transferTimer);
    }
    function startTransfer(id, name) {
        clearTransfer();
        pendingTransfer = { id: id, name: name };
        banner("Moving playback to " + name, false, 10000);
        transferTimer = setTimeout(function () {
            if (pendingTransfer) {
                clearTransfer();
                banner("Couldn't confirm playback moved. Try again.", true);
            }
        }, 10000);
        if (!callBridge("transfer", id)) {
            clearTransfer();
            banner("That didn't work. Try again.", true);
        }
    }
    function confirmTransfer() {
        var away = elsewhereNow(), pending = pendingTransfer;
        var local = !away && snapshot.track && (snapshot.state == "playing" || snapshot.state == "paused" || snapshot.state == "buffering");
        if (pending && (pending.id ? away && away.deviceId == pending.id : local)) {
            clearTransfer();
            banner("Playing on " + pending.name);
        }
    }
    function bringBack() {
        startTransfer("", snapshot.deviceName || "this Wii U");
    }
    function pickDevice(id) {
        var away = elsewhereNow();
        if (id == "here") {
            if (away)
                bringBack();
            else
                banner("This is the device you are listening on.");
            return;
        }
        var name = deviceName(id);
        if (away && away.deviceId == id)
            banner("Playing on " + name);
        else
            startTransfer(id, name);
    }
    // Another device playing: its track on now playing, no transport here, and a way back.
    function renderElsewhere() {
        var away = elsewhereNow(), ids = ["btn-prev", "btn-play", "btn-next", "btn-shuffle", "btn-repeat", "btn-lyrics", "btn-carousel"];
        app.setAttribute("data-elsewhere", away ? "1" : "0");
        for (var i = 0; i < ids.length; i++)
            $(ids[i]).hidden = !!away;
        $("btn-here").hidden = !away;
        updateVideoPill();
        $("chip-sleep").hidden = !!away;
        $("btn-miiverse").hidden = !!away || !communityApi() || typeof communityApi().post != "function";
        // The minimal view has nothing to show for another device's track.
        if (away && mode == "minimal") {
            mode = "compact";
            showView("now");
        }
        $("art-main").disabled = !MINIMAL || !!away || mode == "minimal";
        var chip = '<b>Listening on</b> ' + (away ? esc(away.deviceName) : consoleName());
        if ($("chip-device-t").innerHTML != chip)
            $("chip-device-t").innerHTML = chip;
        var a = document.activeElement;
        if (a && a != document.body && $("stage").contains(a) && !visible(a) && screen == "main" && view == "now")
            focusFirst();
    }

    // Sleep timer: the button's words follow the bridge's sleep and this page's own clock.
    function takeSleep(s) {
        var was = sleepMode;
        sleepMode = s && (s.mode == "timer" || s.mode == "track") ? s.mode : "off";
        sleepEndsAt = sleepMode == "timer" ? nowMs() + Math.max(0, +s.endsInMs || 0) : 0;
        if (was != "off" && sleepMode == "off")
            sleepOffAt = nowMs() - sleepUserOffAt < 3000 ? 0 : nowMs();
        ensureTicker();
    }
    // The timer ran out and the player paused: both within a few seconds of each other.
    function maybeFired() {
        if (sleepOffAt && pausedAt && Math.abs(sleepOffAt - pausedAt) < 4000) {
            sleepOffAt = pausedAt = 0;
            banner("Sleep timer paused the music", false, 6000);
        }
    }
    function sleepLabel() {
        if (sleepMode == "timer")
            return "Sleep in " + Math.max(1, Math.ceil((sleepEndsAt - nowMs()) / 60000)) + " min";
        return sleepMode == "track" ? "End of track" : "Sleep timer";
    }
    function renderSleep() {
        var label = sleepLabel(), on = sleepMode != "off";
        setText("chip-sleep-t", label);
        $("chip-sleep").className = "pill" + (on ? " on" : "");
        $("chip-sleep").setAttribute("aria-label", on ? label : "Sleep timer");
        renderSettings();
    }
    function ensureTicker() {
        var want = sleepMode == "timer" || codeEndsAt > 0;
        if (want && !ticker)
            ticker = setInterval(function () {
                if (snapshot) {
                    renderSleep();
                    renderCodeLeft();
                }
            }, 1000);
        else if (!want && ticker) {
            clearInterval(ticker);
            ticker = 0;
        }
    }
    var SLEEP_CHOICES = [[15, "15 minutes"], [30, "30 minutes"], [45, "45 minutes"], [60, "60 minutes"], [-1, "End of track"], [0, "Off"]];
    function openMenu(from) {
        var html = "", now = sleepMode == "timer" ? (snapshot.sleep && snapshot.sleep.minutes) : sleepMode == "track" ? -1 : 0;
        for (var i = 0; i < SLEEP_CHOICES.length; i++) {
            var on = SLEEP_CHOICES[i][0] == now;
            html += '<button class="wide opt' + (on ? " on" : "") + '" data-act="sleepset" data-n="' + SLEEP_CHOICES[i][0] + '" aria-pressed="' + on + '">' + SLEEP_CHOICES[i][1] + '</button>';
        }
        $("sleep-opts").innerHTML = html;
        setText("menu-h", "Sleep timer");
        menuOpen = true;
        menuFrom = from;
        $("menu").hidden = false;
        var pick = $("sleep-opts").querySelector(".on") || $("sleep-opts").firstChild;
        pick.focus();
    }
    function closeMenu(refocus) {
        if (!menuOpen)
            return;
        menuOpen = false;
        $("menu").hidden = true;
        // Settings draws its row again while the menu is open, so its button may be a new one.
        if (refocus !== false && menuFrom && !document.body.contains(menuFrom) && menuFrom.id && $(menuFrom.id))
            menuFrom = $(menuFrom.id);
        if (refocus !== false && menuFrom && visible(menuFrom))
            menuFrom.focus();
        if (view == "video")
            vidWake();
    }
    function setSleep(n) {
        closeMenu(true);
        if (n == 0)
            sleepUserOffAt = nowMs();
        if (!callBridge("sleepTimer", n)) {
            banner("Couldn't set the timer. Try again.", true);
            return;
        }
        banner(n == 0 ? "Sleep timer off" : n < 0 ? "Sleep at the end of the track" : "Sleep in " + n + " min");
    }

    // Queue commands: each takes the entry's uid.
    function queueDo(name, uid, places) {
        var ok = places === undefined ? callBridge(name, uid) : callBridge(name, uid, places);
        if (!ok)
            banner("That didn't work. Try again.", true);
    }
    function has(map, key) { return Object.prototype.hasOwnProperty.call(map, key); }
    function likedOf(uri) { return has(liked, uri) ? !!liked[uri] : !!itemLiked[uri]; }
    // The snapshot's liked songs, when the bridge carries them, replace what the page knew. A uri that
    // was liked there and is gone now was unliked.
    function takeLiked(from) {
        if (!from || typeof from != "object")
            return;
        for (var old in liked)
            if (liked[old] && !from[old])
                itemLiked[old] = false;
        liked = {};
        for (var k in from)
            liked[k] = !!from[k];
    }
    function refreshHearts() {
        var all = app.querySelectorAll("button.heart");
        for (var i = 0; i < all.length; i++) {
            var id = all[i].getAttribute("data-id");
            if (id)
                setHeart(all[i], likedOf(id));
        }
        var shown = shownTrack();
        setHeart($("btn-heart"), shown && likedOf(shown.id));
    }

    // Seeking. The bar takes a tap or a drag, Left and Right on it move 5 seconds, and ZL and ZR (as
    // MediaRewind and MediaFastForward) move 15. A seek goes to the player and the bar shows its
    // target until a position event within SEEK_LAND_MS of it lands, or SEEK_PENDING_MS passes. A
    // press of the buttons or keys in between adds its step to that target, a tap on the bar is ignored.
    var SEEK_STEP_MS = 5000, SEEK_JUMP_MS = 15000, SEEK_END_MS = 1000, SEEK_PENDING_MS = 3000, SEEK_LAND_MS = 2500;
    var seekDrag = false, seekDragMs = 0, seekPendingTo = -1, seekPendingAt = 0, seekTimer = 0, seekPointerAt = 0, seekInFlight = -1;
    function seekable() {
        var t = snapshot && screen == "main" ? snapshot.track : null;
        return !!t && !elsewhereNow() && t.durationMs > 0 && connected(snapshot.state) && snapshot.state != "idle";
    }
    // A position inside the track: never before the start, and a second short of the end so a seek
    // doesn't skip it.
    function clampSeek(ms, durationMs) {
        return Math.max(0, Math.min(ms, Math.max(0, durationMs - SEEK_END_MS)));
    }
    function renderBar() {
        var bar = $("bar"), on = seekable();
        bar.disabled = $("vid-bar").disabled = !on;
        bar.setAttribute("aria-valuemin", "0");
        bar.setAttribute("aria-valuemax", String(on ? Math.floor(snapshot.track.durationMs / 1000) : 0));
        if (!on && seekDrag)
            seekEnd(false);
    }
    function seekClear(why) {
        if (seekPendingTo < 0)
            return;
        if (why)
            console.log("page: seek not confirmed: " + why);
        seekPendingTo = seekInFlight = -1;
        clearTimeout(seekTimer);
    }
    function seekTo(ms, source) {
        var dur = snapshot.track.durationMs, from = positionNow(), ok = false;
        if (seekInFlight >= 0) {
            seekPendingTo = ms;
            takePosition(ms);
            renderPosition(ms, dur);
            return true;
        }
        seekInFlight = seekPendingTo = ms;
        seekPendingAt = nowMs();
        try {
            ok = connect.seek(ms) === true;
        } catch (e) {
            ok = false;
        }
        console.log("page: seek " + Math.round(from) + " -> " + Math.round(ms) + " ms of " + dur + " (" + source + ")" + (ok ? "" : ", refused"));
        if (!ok) {
            seekClear();
            banner("Couldn't seek. Try again.", true);
            renderPosition(from, dur);
            return false;
        }
        takePosition(ms);
        clearTimeout(seekTimer);
        seekTimer = setTimeout(function () {
            if (seekPendingTo >= 0) {
                var desired = seekPendingTo, sent = seekInFlight;
                seekClear("no position within " + SEEK_PENDING_MS + " ms");
                if (desired != sent && seekable()) {
                    seekTo(desired, "coalesced");
                    return;
                }
                takePosition(snapshot.positionMs);
                if (snapshot && snapshot.track)
                    renderPosition(positionNow(), snapshot.track.durationMs);
            }
        }, SEEK_PENDING_MS);
        renderPosition(ms, dur, true);
        return true;
    }
    function seekBy(delta, source) {
        if (!seekable() || seekDrag)
            return false;
        // A press while a seek waits for its answer moves the pending target on.
        var now = seekPendingTo >= 0 ? seekPendingTo : positionNow(), to = clampSeek(now + delta, snapshot.track.durationMs);
        // Already at or past where it goes (the end, or the start): nothing to ask the player for.
        return (delta > 0 ? to <= now : to >= now) ? false : seekTo(to, source);
    }
    // True when a position event is the answer to the pending seek. An older one is dropped.
    function seekLanded(positionMs) {
        if (seekPendingTo < 0)
            return true;
        if (Math.abs(positionMs - seekInFlight) > SEEK_LAND_MS + (nowMs() - seekPendingAt))
            return false;
        console.log("page: seek landed at " + Math.round(positionMs) + " ms for " + Math.round(seekInFlight));
        var desired = seekPendingTo, sent = seekInFlight;
        seekClear();
        if (desired != sent && seekable()) {
            snapshot.positionMs = positionMs;
            takePosition(positionMs);
            return !seekTo(desired, "coalesced");
        }
        return true;
    }
    function seekFromX(x, barEl) {
        var r = (barEl || $("bar")).getBoundingClientRect(), dur = snapshot.track.durationMs;
        // The page is zoomed on the GamePad and by ?scale=, so the rect and the pointer are in the same units.
        var frac = r.width > 0 ? Math.max(0, Math.min(1, (x - r.left) / r.width)) : 0;
        return clampSeek(Math.round(frac * dur), dur);
    }
    function seekStart(x) {
        if (!seekable() || seekPendingTo >= 0)
            return false;
        seekDrag = true;
        seekDragMs = seekFromX(x);
        $("bar").classList.add("drag");
        renderPosition(seekDragMs, snapshot.track.durationMs);
        return true;
    }
    function seekMove(x) {
        if (!seekDrag)
            return;
        seekDragMs = seekFromX(x);
        renderPosition(seekDragMs, snapshot.track.durationMs);
    }
    function seekEnd(commit) {
        if (!seekDrag)
            return;
        var ms = seekDragMs;
        seekDrag = false;
        $("bar").classList.remove("drag");
        if (commit && snapshot && snapshot.track)
            seekTo(ms, "bar");
        else if (snapshot && snapshot.track)
            renderPosition(positionNow(), snapshot.track.durationMs);
    }
    function listenBar() {
        var bar = $("bar"), up = function (commit) {
            return function (e) {
                seekPointerAt = nowMs();
                seekEnd(commit);
                document.removeEventListener(window.PointerEvent ? "pointermove" : "mousemove", moved);
                document.removeEventListener(window.PointerEvent ? "pointerup" : "mouseup", done);
                document.removeEventListener("pointercancel", cancel);
            };
        };
        var moved = function (e) { seekMove(e.clientX); };
        var done = up(true), cancel = up(false);
        bar.addEventListener(window.PointerEvent ? "pointerdown" : "mousedown", function (e) {
            if (e.button > 0 || !seekStart(e.clientX))
                return;
            seekPointerAt = nowMs();
            document.addEventListener(window.PointerEvent ? "pointermove" : "mousemove", moved);
            document.addEventListener(window.PointerEvent ? "pointerup" : "mouseup", done);
            document.addEventListener("pointercancel", cancel);
        });
    }

    // Lyrics
    var LYRIC_MAX_LINES = 1000;
    var LYRIC_TICK_MS = 200;
    // The lyric clock runs this far ahead of the track position, for output delay after the AX voice
    // offset the position is read from. 500 ms from a console run; ?lyricLead= overrides it.
    var LYRIC_LEAD_DEFAULT = 500;
    var LYRIC_LEAD_URL = (function () {
        var m = /[?&]lyricLead=(\d{1,4})\b/.exec(window.location.search || "");
        return m ? Math.min(5000, parseInt(m[1], 10)) : -1;
    })();
    // The URL wins, then LYRIC_LEAD_MS from env.txt, which the bridge's settings carry as lyricLeadMs.
    var LYRIC_LEAD_MS = LYRIC_LEAD_URL >= 0 ? LYRIC_LEAD_URL : LYRIC_LEAD_DEFAULT;
    function takeLyricLead(settings) {
        var v = settings && settings.lyricLeadMs;
        LYRIC_LEAD_MS = LYRIC_LEAD_URL >= 0 ? LYRIC_LEAD_URL : (typeof v == "number" && v >= 0 && v <= 5000 ? Math.round(v) : LYRIC_LEAD_DEFAULT);
    }
    // The first LYRIC_LOG_MAX lines of a song are logged, and up to LYRIC_LATE_LOG_MAX more that
    // start LYRIC_LATE_LOG_MS late or later.
    var LYRIC_LOG_MAX = 12, LYRIC_LATE_LOG_MAX = 36, LYRIC_LATE_LOG_MS = 150, lyricLogged = 0;
    // I sample one change at a time; rAF runs before paint, not after display.
    var LYRIC_FRAME_SUMMARY_MS = 5000, lyricFrame = 0, lyricFrameSummary = null;
    function stopLyricFrameLog() {
        if (lyricFrame)
            window.cancelAnimationFrame(lyricFrame);
        lyricFrame = 0;
        lyricFrameSummary = null;
    }
    function logLyricFrame() {
        if (!window.requestAnimationFrame || !window.cancelAnimationFrame)
            return;
        var began = nowMs();
        if (!lyricFrameSummary)
            lyricFrameSummary = { began: began, changes: 0, samples: 0, classMax: 0, classTotal: 0, intervalMax: 0, intervalTotal: 0 };
        lyricFrameSummary.changes++;
        if (lyricFrame)
            return;
        lyricFrame = window.requestAnimationFrame(function () {
            var first = nowMs();
            lyricFrame = window.requestAnimationFrame(function () {
                lyricFrame = 0;
                var ended = nowMs(), summary = lyricFrameSummary;
                summary.samples++;
                summary.classMax = Math.max(summary.classMax, first - began);
                summary.classTotal += first - began;
                summary.intervalMax = Math.max(summary.intervalMax, ended - first);
                summary.intervalTotal += ended - first;
                if (ended - summary.began >= LYRIC_FRAME_SUMMARY_MS) {
                    console.log("page: lyric frame summary: " + summary.changes + " changes, " + summary.samples + " samples, class to rAF max " + Math.round(summary.classMax) +
                        " ms, mean " + Math.round(summary.classTotal / summary.samples) + " ms, following rAF interval max " + Math.round(summary.intervalMax) +
                        " ms, mean " + Math.round(summary.intervalTotal / summary.samples) + " ms");
                    lyricFrameSummary = { began: ended, changes: 0, samples: 0, classMax: 0, classTotal: 0, intervalMax: 0, intervalTotal: 0 };
                }
            });
        });
    }
    // A line shown to catch up stays up for its own gap, at most LYRIC_CATCHUP_MS. A line whose
    // time ended more than LYRIC_BEHIND_MAX_MS ago is passed over.
    var LYRIC_CATCHUP_MS = 250, LYRIC_BEHIND_MAX_MS = 1500;
    // Position events reach the page late by a varying amount: one queued behind a line change can
    // be 500 ms stale, and two in a row can be. One ahead of the page clock moves it forward. The
    // clock goes back only when CLOCK_BACK_EVENTS events in a row put it more than CLOCK_BACK_MS
    // ahead, by the smallest of them. A correction is spread over CLOCK_SLEW_MS, a step back over
    // twice its size if that is longer so the clock never runs below half speed. A step forward of
    // more than CLOCK_STEP_MS, or back of more than CLOCK_SNAP_MS, is set at once, and lines it
    // passes are caught up like a late timer's.
    var CLOCK_SLEW_MS = 500, CLOCK_STEP_MS = 250, CLOCK_SNAP_MS = 1500, CLOCK_BACK_MS = 40, CLOCK_BACK_EVENTS = 3;
    // error is asked again by the app, failed means its retries ran out, refused is a 400: Spotify
    // turned the request down, so asking again won't help.
    var LYRIC_TEXT = { loading: "Loading lyrics", none: "No lyrics for this song", error: "Can't reach Spotify for the lyrics. Trying again soon.",
        failed: "Can't reach Spotify for the lyrics right now.", refused: "Spotify turned down the lyrics request" };
    var lyricRestart = false, lyricRestartTimer = 0;
    function retryLyrics() {
        if (lyricRestart || lockedSetting("lyrics"))
            return;
        lyricRestart = true;
        lyricRestartTimer = setTimeout(function () {
            if (lyricRestart) {
                lyricRestart = false;
                callBridge("setSetting", "lyrics", 1);
                banner("Couldn't restart lyrics. Check Lyrics in Settings.", true);
            }
        }, 5000);
        if (!callBridge("setSetting", "lyrics", 0)) {
            lyricRestart = false;
            clearTimeout(lyricRestartTimer);
            banner("Couldn't restart lyrics. Try again.", true);
            return;
        }
        $("btn-lyr-play").focus();
    }
    // Lyrics is turned back on after the app confirms it stopped the failed request.
    function restartLyrics(settings) {
        if (!lyricRestart || !settings || settings.lyrics !== false)
            return;
        lyricRestart = false;
        clearTimeout(lyricRestartTimer);
        if (!callBridge("setSetting", "lyrics", 1))
            banner("Couldn't restart lyrics. Turn Lyrics on in Settings.", true);
    }
    function nowMs() { return Date.now(); }
    function takePosition(ms) {
        posMs = ms;
        posAt = nowMs();
        posSlew = 0;
        posBehind = 0;
        posBehindRun = 0;
    }
    // A position event with the same serial while the clock runs. Returns how far the page clock
    // was from it, positive when ahead.
    function correctPosition(ms) {
        var cur = positionNow(), err = ms - cur, fix = 0;
        if (err > CLOCK_STEP_MS) {
            takePosition(ms);
            return -err;
        }
        if (err >= -CLOCK_BACK_MS) {
            fix = Math.max(0, err);
            posBehindRun = 0;
        } else {
            posBehind = posBehindRun ? Math.max(posBehind, err) : err;
            if (++posBehindRun >= CLOCK_BACK_EVENTS) {
                fix = posBehind;
                posBehindRun = 0;
            }
        }
        if (fix < -CLOCK_SNAP_MS) {
            takePosition(ms);
            return -err;
        }
        if (fix) {
            posMs = cur;
            posAt = nowMs();
            posSlew = fix;
            posSlewMs = Math.max(CLOCK_SLEW_MS, -2 * fix);
        }
        return -err;
    }
    function lyricPosition(ms) { return ms + LYRIC_LEAD_MS; }
    function lyricPositionNow() { return lyricPosition(positionNow()); }
    function positionNow() {
        if (!posRunning)
            return posMs;
        var run = Math.max(0, nowMs() - posAt);
        var ms = posMs + run + (posSlew ? posSlew * Math.min(1, run / posSlewMs) : 0);
        var dur = snapshot && snapshot.track ? snapshot.track.durationMs : 0;
        return dur ? Math.min(ms, dur) : ms;
    }
    // A change between playing and not keeps the position where it got to.
    function runClock(on) {
        if (on == posRunning)
            return;
        posMs = positionNow();
        posAt = nowMs();
        posSlew = 0;
        posBehindRun = 0;
        posRunning = on;
        syncVideo();
        lyricTick();
    }
    // The follow timer runs only while synced lyrics are on screen and playing. It fires when the
    // next line is due on the led clock, or after LYRIC_TICK_MS if that is sooner.
    function lyricTick() {
        var want = posRunning && view == "lyrics" && lyricSync == "line" && lyricLines.length > 0;
        if (want && !lyricTimer)
            lyricTimer = setTimeout(lyricTimerFired, lyricWait());
        else if (!want && lyricTimer) {
            clearTimeout(lyricTimer);
            lyricTimer = 0;
        }
    }
    function lyricTimerFired() {
        lyricTimer = 0;
        followLyrics(lyricPositionNow());
        lyricTick();
    }
    function lyricWait() {
        var next = Math.max(lyricIdx, lyricDue) + 1;
        if (next >= lyricLines.length)
            return LYRIC_TICK_MS;
        return Math.max(5, Math.min(LYRIC_TICK_MS, Math.ceil(lyricLines[next].t - lyricPositionNow())));
    }
    function trackIdNow() { return snapshot && snapshot.track ? snapshot.track.id : null; }
    // An episode has show notes where a track has lyrics: its description as plain text, a
    // paragraph to a line.
    function buildLyrics() {
        var track = snapshot && snapshot.track;
        lyricLines = [];
        lyricSync = "none";
        lyricProvider = "";
        lyricState = "none";
        if (isEpisode(track)) {
            var paras = String(track.description || "").split(/\n+/);
            for (var i = 0; i < paras.length && lyricLines.length < LYRIC_MAX_LINES; i++)
                if (trim(paras[i]))
                    lyricLines.push({ t: 0, text: trim(paras[i]) });
            if (lyricLines.length) {
                lyricSync = "unsynced";
                lyricState = "ready";
            }
        }
        showLyrics();
    }
    // The playing track's music video. The app says ready only for a track whose video it has a
    // stream for, and that is the only time the pill shows. The stream comes when the page asks, and
    // plays muted and kept at the track's position, since the audio stays the player's.
    var videoReadyId = null, videoWanted = false, videoTimer = 0;
    var VIDEO_DRIFT_MS = 800, VIDEO_TICK_MS = 1000;
    // The video opens full screen unless the app says otherwise (CONNECT_VIDEO_FULLSCREEN=0). It opens by itself
    // for a track the app says started some way other than a command from this page (a transfer, the phone, the
    // queue running on), and when playback comes back here from another device. A track the user left the video
    // for (Switch to audio, or B from the windowed view) stays audio, and a skip made inside the video carries
    // on into the next track that has one.
    var vidFull = false, vidFullDefault = true, videoDismissedId = null, videoCarry = null, wasAway = false;
    function updateVideoPill() {
        var id = trackIdNow(), away = !!elsewhereNow();
        $("btn-video").hidden = !(videoReadyId && videoReadyId == id && !away);
        document.querySelector(".meta").classList.toggle("with-video", !$("btn-video").hidden);
        $("v-now").classList.toggle("with-video", !$("btn-video").hidden);
        if (videoWanted && (!videoReadyId || videoReadyId != id || away)) {
            videoCarry = view == "video" && !away ? (vidFull ? "full" : "window") : null;
            stopVideo();
        }
        if (wasAway && !away && videoReadyId && videoReadyId == id)
            autoOpenVideo(null);
        wasAway = away;
    }
    function onVideoState(detail) {
        if (!detail || typeof detail.trackId != "string")
            return;
        vidFullDefault = detail.fullscreen !== false;
        if (detail.state == "ready")
            videoReadyId = detail.trackId;
        else if (detail.trackId == videoReadyId)
            videoReadyId = null;
        if (detail.trackId == trackIdNow() && detail.state != "ready")
            videoCarry = null;
        updateVideoPill();
        if (detail.state == "ready" && detail.trackId == trackIdNow()) {
            if (videoCarry)
                autoOpenVideo(videoCarry == "full");
            else if (detail.auto === true)
                autoOpenVideo(null);
        }
    }
    // Opens the video for the playing track unless the user is in the middle of something else.
    function autoOpenVideo(full) {
        var typing = document.activeElement && document.activeElement.tagName == "INPUT";
        videoCarry = null;
        if (screen != "main" || confirmOpen || menuOpen || shareState || typing || view == "video" || videoDismissedId == trackIdNow())
            return;
        openVideo(full);
    }
    function openVideo(full) {
        if (!videoReadyId || videoReadyId != trackIdNow() || elsewhereNow() || !callBridge("video", true))
            return;
        videoWanted = true;
        videoCarry = null;
        videoDismissedId = null;
        setText("vid-msg", "Loading video");
        $("vid-msg").hidden = false;
        setVidFull(typeof full == "boolean" ? full : vidFullDefault);
        showView("video");
        vidWake();
        focusFirst();
    }
    // Full screen: the picture takes the whole view and the head, controls and track info lay over it.
    function setVidFull(on) {
        vidFull = !!on;
        $("v-video").classList.toggle("full", vidFull);
        app.setAttribute("data-vidfull", vidFull ? "1" : "0");
        vidWake();
    }
    // Back to now playing for good: the user chose audio for this track.
    function leaveVideo() {
        videoDismissedId = trackIdNow();
        showView("now");
        if (visible($("btn-video")))
            $("btn-video").focus();
        else
            focusFirst();
    }
    // The renditions a stream offers come as detail.renditions, a list of labels such as "1080p", and the one
    // playing as detail.quality ("Auto" when the source picks). The chip shows only for more than one. A choice
    // is asked of the bridge as videoQuality(label), and the source answers with a videoStream for it.
    var vidRenditions = [], vidQuality = "Auto";
    function setRenditions(detail) {
        var list = [], src = detail && detail.renditions;
        for (var i = 0; src && i < src.length; i++)
            if (typeof src[i] == "string" && src[i] && src[i] != "Auto" && list.indexOf(src[i]) < 0)
                list.push(src[i]);
        vidRenditions = list.length > 1 ? list : [];
        vidQuality = typeof detail.quality == "string" && (detail.quality == "Auto" || list.indexOf(detail.quality) >= 0) ? detail.quality : "Auto";
        $("btn-vid-quality").hidden = !vidRenditions.length;
        setText("vq-label", vidQuality);
        if (!vidRenditions.length && menuOpen && menuFrom == $("btn-vid-quality"))
            closeMenu(false);
    }
    function openQualityMenu(from) {
        if (!vidRenditions.length)
            return;
        var html = "", all = vidRenditions.concat(["Auto"]);
        for (var i = 0; i < all.length; i++) {
            var on = all[i] == vidQuality;
            html += '<button class="wide opt q' + (on ? " on" : "") + '" data-act="qualityset" data-q="' + all[i] + '" aria-pressed="' + on + '">' + all[i] + '</button>';
        }
        $("sleep-opts").innerHTML = html;
        setText("menu-h", "Quality");
        menuOpen = true;
        menuFrom = from;
        $("menu").hidden = false;
        ($("sleep-opts").querySelector(".on") || $("sleep-opts").firstChild).focus();
    }
    function pickVideoQuality(label) {
        closeMenu(true);
        if (label == vidQuality)
            return;
        if (!callBridge("videoQuality", label))
            banner("Couldn't change the quality. Try again.", true);
    }
    function onVideoStream(detail) {
        var v = $("vid");
        if (!videoWanted || !detail || detail.trackId != trackIdNow() || typeof detail.url != "string" || !detail.url)
            return;
        v.onplaying = function () { $("vid-msg").hidden = true; };
        v.onerror = function () {
            setText("vid-msg", "Can't play this video");
            $("vid-msg").hidden = false;
        };
        setRenditions(detail);
        v.muted = true;
        v.src = detail.url;
        seekVideo(v);
        playVideo(v);
        if (!videoTimer)
            videoTimer = setInterval(syncVideo, VIDEO_TICK_MS);
    }
    // Older WebKit throws from currentTime until the element has its metadata, so a seek that throws is
    // made when loadedmetadata comes.
    function seekVideo(v) {
        v.onloadedmetadata = null;
        try {
            v.currentTime = positionNow() / 1000;
        } catch (e) {
            v.onloadedmetadata = function () {
                v.onloadedmetadata = null;
                try { v.currentTime = positionNow() / 1000; } catch (e2) { }
            };
        }
    }
    // play() answers with a promise that rejects for a source the engine can't play; onerror says so.
    function playVideo(v) {
        try {
            var promise = v.play();
            if (promise && promise.catch)
                promise.catch(function () { });
        } catch (e) { }
    }
    function syncVideo() {
        var v = $("vid");
        if (!videoWanted || v.readyState < 2)
            return;
        var want = positionNow();
        if (Math.abs(v.currentTime * 1000 - want) > VIDEO_DRIFT_MS)
            seekVideo(v);
        try {
            if (posRunning && v.paused) playVideo(v);
            else if (!posRunning && !v.paused) v.pause();
        } catch (e) { }
    }
    // The controls sit over the picture while there is input and for VID_IDLE_MS after it, and stay up
    // while paused. Idle, the first press of A only brings them back so it can't hit a hidden button.
    var VID_IDLE_MS = 3000, vidIdle = false, vidIdleTimer = 0;
    function vidWake() {
        clearTimeout(vidIdleTimer);
        vidIdleTimer = 0;
        vidIdle = false;
        $("v-video").classList.remove("idle");
        if (view == "video" && renderState.playing)
            vidIdleTimer = setTimeout(vidSleep, VID_IDLE_MS);
    }
    function vidSleep() {
        vidIdleTimer = 0;
        if (view != "video" || !renderState.playing || confirmOpen || menuOpen)
            return;
        vidIdle = true;
        vidMovedFromIdle = false;
        $("v-video").classList.add("idle");
    }
    // Ends the video, and goes back to now playing unless the caller is changing the view itself.
    function stopVideo(keepView) {
        var v = $("vid");
        videoWanted = false;
        callBridge("video", false);
        if (videoTimer) {
            clearInterval(videoTimer);
            videoTimer = 0;
        }
        v.onplaying = v.onerror = null;
        vidRenditions = [];
        $("btn-vid-quality").hidden = true;
        try { v.pause(); } catch (e) { }
        v.removeAttribute("src");
        try { v.load(); } catch (e) { }
        if (view == "video" && !keepView)
            showView("now");
    }
    // An answer for a track that isn't the playing one any more is dropped.
    function onLyricsState(detail) {
        if (!detail || detail.trackId != trackIdNow() || isEpisode(snapshot.track))
            return;
        var state = (LYRIC_TEXT[detail.state] || detail.state == "ready") ? detail.state : "error";
        if (state == "ready" && !lyricLines.length)
            state = "none";
        if (state != "ready") {
            lyricLines = [];
            lyricSync = "none";
            lyricProvider = "";
        }
        lyricState = state;
        showLyrics();
    }
    function onLyrics(detail) {
        if (!detail || detail.trackId != trackIdNow() || !Array.isArray(detail.lines) || isEpisode(snapshot.track))
            return;
        var lines = [];
        for (var i = 0; i < detail.lines.length && lines.length < LYRIC_MAX_LINES; i++) {
            var l = detail.lines[i];
            if (l && typeof l.text == "string")
                lines.push({ t: typeof l.t == "number" ? l.t : 0, text: l.text });
        }
        lyricLogged = 0;
        lyricLines = lines;
        lyricSync = lines.length ? (detail.synced ? "line" : "unsynced") : "none";
        lyricState = lines.length ? "ready" : "none";
        lyricProvider = typeof detail.provider == "string" ? detail.provider : "";
        showLyrics();
    }
    function showLyrics() {
        var html = "";
        for (var i = 0; i < lyricLines.length; i++)
            html += '<li class="line' + (isEpisode(snapshot.track) ? " notes" : "") + '">' + (lyricLines[i].text ? esc(lyricLines[i].text) : "\u266a") + '</li>';
        if (lyricLines.length && lyricProvider)
            html += '<li class="provider">Lyrics provided by ' + esc(lyricProvider) + '</li>';
        var body = $("lyr-body");
        body.className = lyricSync == "unsynced" ? "plain" : "";
        body.scrollTop = 0;
        $("lyr-list").innerHTML = html;
        $("lyr-empty").hidden = lyricLines.length > 0;
        setText("lyr-empty", isEpisode(snapshot.track) ? "No show notes for this episode" : LYRIC_TEXT[lyricState] || LYRIC_TEXT.none);
        if (lyricState == "failed" && !isEpisode(snapshot.track)) {
            if (lockedSetting("lyrics"))
                $("lyr-empty").innerHTML += " Change songs to retry.";
            else
                $("lyr-empty").innerHTML += '<button class="wide" data-act="retrylyrics">Retry lyrics</button>';
        }
        $("lyr-list").style.transform = lyricSync == "line" ? "none" : "translateY(0)";
        $("lyr-list").className = "";
        var n = lyricCount;
        if (n.steps || n.jumps || n.events)
            console.log("page: lyrics summary: " + n.steps + " shown in order, " + n.caught + " caught up, " + n.passed + " passed over, " + n.jumps +
                " seeks landed, " + n.held + " held, worst late " + Math.round(n.late) + " ms, worst clock error " + n.drift + " ms over " + n.events + " position events");
        lyricCount = { steps: 0, caught: 0, passed: 0, jumps: 0, held: 0, late: 0, drift: 0, events: 0 };
        stopLyricSteps();
        lyricIdx = -2;
        lyricMetrics = null;
        lyricWindowFrom = 0;
        lyricCutFrom = Infinity;
        $("lyr-body").style.height = "";
        if (lyricSync == "line")
            followLyrics(lyricPositionNow());
        else
            snapPlainLyrics();
        lyricTick();
    }
    // The class a line has when line idx is the active one.
    function lyricClass(j, idx) {
        return "line" + (j == idx ? " active" : (j == idx - 1 || j == idx + 1) ? " near" : "") + (j < lyricWindowFrom || j >= lyricCutFrom ? " cut" : "");
    }
    // The last line whose start is at or before positionMs, -1 before the first.
    function lyricDueAt(positionMs) {
        var idx = -1;
        for (var i = 0; i < lyricLines.length; i++)
            if (lyricLines[i].t <= positionMs)
                idx = i;
        return idx;
    }
    function nextFrame(fn) {
        return window.requestAnimationFrame ? window.requestAnimationFrame(fn) : setTimeout(fn, 16);
    }
    function lyricNow() { return typeof performance != "undefined" && performance.now ? performance.now() : nowMs(); }
    function cancelLyricFrame() {
        if (lyricStep) {
            if (lyricStepFrame && window.requestAnimationFrame && window.cancelAnimationFrame)
                window.cancelAnimationFrame(lyricStep);
            else
                clearTimeout(lyricStep);
        }
        lyricStep = 0;
        lyricStepAt = 0;
    }
    function stopLyricSteps() {
        cancelLyricFrame();
        lyricDue = -1;
        stopLyricFrameLog();
    }
    // Every path that moves the lines comes here with the led clock. While playing on, the lines go
    // forward one at a time and never back. A line that comes due while one is still to show waits
    // its turn, which keeps it up for its gap or LYRIC_CATCHUP_MS, whichever is less, and at least a
    // frame. A jump (an accepted seek, a load) or a fresh start (new lyrics, the view coming back)
    // lands on the due line at once.
    function followLyrics(positionMs, jump) {
        if (lyricSync != "line" || !lyricLines.length)
            return;
        // The view is out of sight: showView brings the lines up to date when it comes back.
        if (view != "lyrics") {
            stopLyricSteps();
            lyricIdx = -2;
            return;
        }
        var due = lyricDueAt(positionMs);
        if (jump || lyricIdx == -2) {
            stopLyricSteps();
            if (jump && due != lyricIdx)
                lyricCount.jumps++;
            showLyricLine(due, positionMs);
            return;
        }
        if (due < lyricIdx)
            lyricCount.held++;
        if (due > lyricDue)
            lyricDue = due;
        if (lyricDue <= lyricIdx)
            return;
        // A step that never came (nothing painted for a while) doesn't hold the lines back.
        if (lyricStep && lyricNow() - lyricStepAt > 2 * LYRIC_TICK_MS)
            cancelLyricFrame();
        if (!lyricStep)
            stepLyrics();
    }
    function stepLyrics() {
        lyricStep = 0;
        if (lyricDue <= lyricIdx || view != "lyrics") {
            stopLyricSteps();
            return;
        }
        // Timers can fire before their deadline; keep the current line up for its full hold.
        var left = lyricStepAt - lyricNow();
        if (left > 0) {
            lyricStep = lyricStepFrame ? nextFrame(stepLyrics) : setTimeout(stepLyrics, Math.ceil(left));
            return;
        }
        lyricStepAt = 0;
        var at = lyricPositionNow(), next = lyricIdx + 1;
        while (next < lyricDue && at - lyricLines[next + 1].t > LYRIC_BEHIND_MAX_MS) {
            next++;
            lyricCount.passed++;
        }
        // Lines still to show after this one: it stays up for its hold.
        var behind = lyricDue > next;
        var hold = behind ? Math.max(0, Math.min(LYRIC_CATCHUP_MS, lyricLines[next + 1].t - lyricLines[next].t)) : 0;
        lyricCount.steps++;
        if (behind || next > lyricIdx + 1)
            lyricCount.caught++;
        lyricCount.late = Math.max(lyricCount.late, at - lyricLines[next].t);
        showLyricLine(next, at);
        if (lyricDue > lyricIdx) {
            lyricStepAt = lyricNow() + hold;
            lyricStepFrame = hold < 17;
            lyricStep = lyricStepFrame ? nextFrame(stepLyrics) : setTimeout(stepLyrics, hold);
        } else
            lyricDue = -1;
    }
    function showLyricLine(idx, positionMs) {
        if (idx == lyricIdx)
            return;
        var began = typeof performance != "undefined" && performance.now ? performance.now() : 0;
        var nodes = $("lyr-list").childNodes, j, from = lyricIdx;
        if (from == -2) {
            for (j = 0; j < lyricLines.length; j++)
                nodes[j].className = lyricClass(j, idx);
        } else {
            // Only the old line, the new one and their neighbors change class.
            for (j = Math.max(0, Math.min(from, idx) - 1); j <= Math.min(lyricLines.length - 1, Math.max(from, idx) + 1); j++)
                if (Math.abs(j - from) <= 1 || Math.abs(j - idx) <= 1)
                    nodes[j].className = lyricClass(j, idx);
        }
        var late = idx >= 0 ? positionMs - lyricLines[idx].t : 0;
        var logIt = idx >= 0 && lyricIdx != -2 && (lyricLogged < LYRIC_LOG_MAX || (late >= LYRIC_LATE_LOG_MS && lyricLogged < LYRIC_LOG_MAX + LYRIC_LATE_LOG_MAX));
        lyricIdx = idx;
        applyLyricScroll();
        if (idx >= 0)
            logLyricFrame();
        if (logIt) {
            lyricLogged++;
            console.log("page: lyric line " + idx + " due at " + lyricLines[idx].t + " ms, clock " + Math.round(positionMs) + " ms, lead " + LYRIC_LEAD_MS +
                (began ? ", change took " + (performance.now() - began).toFixed(1) + " ms" : ""));
        }
    }
    // The lyrics box shows whole lines. Its top sits on a line's top. Synced lyrics keep the box's
    // height for the view and hide the lines that don't fit whole under the last one that does, and
    // put the active line's middle near 40% of the box. Unsynced ones end the box at the bottom of the
    // last line that fits and scroll a line at a time.
    function lyricWindowHeight(nodes, start, full) {
        var last = -1;
        for (var i = 0; i < nodes.length; i++)
            if (nodes[i].offsetTop >= start - 1 && nodes[i].offsetTop + nodes[i].offsetHeight <= start + full + 1)
                last = i;
        return last < 0 ? full : nodes[last].offsetTop + nodes[last].offsetHeight - start;
    }
    // The lines' places and the box's height, measured once the lyrics are on screen and kept until
    // the lyrics or the layout change, so a line change reads no layout.
    var lyricMetrics = null;
    function measureLyrics(nodes, body) {
        $("lyr-list").className = "";
        body.style.height = "";
        var full = body.clientHeight, tops = [], heights = [];
        if (!full)
            return null;
        for (var i = 0; i < nodes.length; i++) {
            tops.push(nodes[i].offsetTop);
            heights.push(nodes[i].offsetHeight);
        }
        return { full: full, tops: tops, heights: heights };
    }
    // Only the whole lines in [lyricWindowFrom, lyricCutFrom) have renderers while synced.
    var lyricWindowFrom = 0, lyricCutFrom = Infinity;
    function applyLyricScroll(remeasure) {
        var nodes = $("lyr-list").childNodes;
        var body = $("lyr-body");
        if (lyricSync != "line" || !nodes.length) {
            lyricMetrics = null;
            body.style.height = "";
            snapPlainLyrics();
            return;
        }
        if (remeasure || !lyricMetrics || lyricMetrics.tops.length != nodes.length)
            lyricMetrics = measureLyrics(nodes, body);
        var m = lyricMetrics;
        if (!m)
            return;
        var idx = Math.max(0, Math.min(lyricIdx, lyricLines.length - 1));
        var want = m.tops[idx] + m.heights[idx] / 2 - m.full * 0.4, k = 0, start;
        while (k < idx && m.tops[k + 1] <= want + 1)
            k++;
        for (;;) {
            start = k ? m.tops[k] : 0;
            if (k >= idx || m.tops[idx] + m.heights[idx] <= start + m.full + 1)
                break;
            k++;
        }
        // The active line is never hidden, even one taller than the box.
        var cut = m.tops.length;
        for (var i = idx + 1; i < m.tops.length; i++)
            if (m.tops[i] + m.heights[i] > start + m.full + 1) {
                cut = i;
                break;
            }
        if (k != lyricWindowFrom || cut != lyricCutFrom) {
            var from = Math.min(k, lyricWindowFrom), to = Math.min(nodes.length, Math.max(cut, lyricCutFrom));
            lyricWindowFrom = k;
            lyricCutFrom = cut;
            for (var j = from; j < to; j++) {
                var cls = j < lyricLines.length ? lyricClass(j, lyricIdx) : "provider" + (j < k || j >= cut ? " cut" : "");
                if (nodes[j].className != cls)
                    nodes[j].className = cls;
            }
        }
        for (var n = k; n < cut; n++) {
            var top = m.tops[n] - start + "px";
            if (nodes[n].style.top != top)
                nodes[n].style.top = top;
        }
        if ($("lyr-list").className != "window")
            $("lyr-list").className = "window";
    }
    function snapPlainLyrics() {
        var body = $("lyr-body"), nodes = $("lyr-list").childNodes;
        if (lyricSync == "line" || !nodes.length)
            return;
        body.style.height = "";
        var full = body.clientHeight, at = body.scrollTop, k = 0;
        if (!full)
            return;
        while (k + 1 < nodes.length && nodes[k + 1].offsetTop <= at + nodes[k + 1].offsetHeight / 2)
            k++;
        var start = k ? nodes[k].offsetTop : 0;
        body.style.height = lyricWindowHeight(nodes, start, full) + "px";
        if (Math.abs(body.scrollTop - start) > 0.5)
            body.scrollTop = start;
    }

    // Art for library rows, tiles and headers. Pictures load through here, at most ART_MAX_INFLIGHT at
    // once with the rest queued. A loaded one stays referenced in an LRU so it comes back from memory:
    // rows use thumb (about 64 px), tiles and headers use art (about 300 px).
    var ART_MAX_INFLIGHT = 4;
    var ART_LRU_THUMBS = 96;
    var ART_LRU_COVERS = 24;
    function Lru(max) { this.max = max; this.keys = []; this.held = {}; }
    Lru.prototype.has = function (url) { return has(this.held, url); };
    Lru.prototype.use = function (url) {
        var at = this.keys.indexOf(url);
        if (at >= 0)
            this.keys.splice(at, 1);
        this.keys.push(url);
    };
    Lru.prototype.put = function (url, pic) {
        this.held[url] = pic;
        this.use(url);
        while (this.keys.length > this.max)
            delete this.held[this.keys.shift()];
    };
    var thumbArt = new Lru(ART_LRU_THUMBS), coverArt = new Lru(ART_LRU_COVERS);
    var artJobs = [], artWaiters = {}, artInFlight = 0, artTimer = 0;

    function clearArt(img) {
        img._want = "";
        if (img.getAttribute("src") !== null)
            img.removeAttribute("src");
        img.className = "pic";
        if (img.parentNode && img.parentNode.classList)
            img.parentNode.classList.remove("shown");
    }
    function showArt(img, url) {
        img.src = url;
        img.className = "pic on";
        if (img.parentNode && img.parentNode.classList)
            img.parentNode.classList.add("shown");
    }
    // A box is moving from its first scroll step until MOVING_HOLD_MS after its last. The hold is
    // longer than a loop pass, so a drag's steps don't flip the art's quality between them.
    var MOVING_HOLD_MS = 600;
    function markMoving(box) {
        if (!box.classList)
            return;
        box.classList.add("moving");
        clearTimeout(box._movingTimer);
        box._movingTimer = setTimeout(function () { box.classList.remove("moving"); }, MOVING_HOLD_MS);
    }
    function liveJob(job) { return job.img._want === job.url && app.contains(job.img); }
    function wantArt(img, url, cover) {
        if (url && img._want === url) {
            // A redrawn row writes its art box's class over, so a picture that's up marks it again.
            if (img.className == "pic on" && img.parentNode && img.parentNode.classList)
                img.parentNode.classList.add("shown");
            return;
        }
        clearArt(img);
        if (!url)
            return;
        img._want = url;
        var lru = cover ? coverArt : thumbArt;
        if (lru.has(url)) {
            lru.use(url);
            showArt(img, url);
            return;
        }
        if (artJobs.length > 100)
            artJobs = artJobs.filter(liveJob);
        artJobs.push({ img: img, url: url, lru: lru });
        pumpArt();
    }
    function pumpArt() {
        while (artInFlight < ART_MAX_INFLIGHT && artJobs.length) {
            var job = artJobs.shift();
            if (!liveJob(job))
                continue;
            if (job.lru.has(job.url)) {
                job.lru.use(job.url);
                showArt(job.img, job.url);
            } else if (artWaiters[job.url]) {
                artWaiters[job.url].push(job);
            } else {
                artWaiters[job.url] = [job];
                artInFlight++;
                fetchArt(job.url);
            }
        }
    }
    function fetchArt(url) {
        var pic = new Image();
        pic.onload = pic.onerror = function (e) {
            pic.onload = pic.onerror = null;
            artInFlight--;
            var jobs = artWaiters[url] || [], ok = !!e && e.type == "load";
            delete artWaiters[url];
            for (var i = 0; i < jobs.length; i++) {
                if (ok)
                    jobs[i].lru.put(url, pic);
                if (ok && jobs[i].img._want === url)
                    showArt(jobs[i].img, url);
            }
            pumpArt();
        };
        pic.src = url;
    }
    // Tiles and headers carry their url in data-art: the ones within a screen of the view load, the
    // rest let go.
    function artPass() {
        artTimer = 0;
        var host = $("v-lib");
        if (!host || host.hidden)
            return;
        var imgs = host.querySelectorAll("img[data-art]"), box = host.getBoundingClientRect();
        for (var i = 0; i < imgs.length; i++) {
            var r = imgs[i].parentNode.getBoundingClientRect();
            var near = r.width > 0 && r.right > box.left - box.width && r.left < box.right + box.width &&
                r.bottom > box.top - box.height && r.top < box.bottom + box.height;
            if (near)
                wantArt(imgs[i], imgs[i].getAttribute("data-art"), true);
            else
                clearArt(imgs[i]);
        }
    }
    function artSoon() {
        if (!artTimer)
            artTimer = setTimeout(artPass, 60);
    }

    // A list that keeps at most VLIST_MAX_ROWS row nodes: the rows in view and VLIST_MARGIN_ROWS past
    // each edge, reused as it scrolls. A list's model keeps at most LIST_MAX_ITEMS items, and the next
    // page is asked for when the window comes within LIST_PAGE_AHEAD rows of the end.
    var VLIST_MAX_ROWS = 60;
    var VLIST_MARGIN_ROWS = 12;
    var LIST_MAX_ITEMS = 1000, LIST_MAX_EMPTY_PAGES = 8;
    var LIST_PAGE_AHEAD = 15;
    // Row height plus the gap under it, per layout.
    var ROW_PITCH = { tv: 80, gamepad: 72 };
    function VList(scroller, space, list) {
        this.scroller = scroller;
        this.space = space;
        this.list = list;
        this.at = {};
        this.spare = [];
        this.made = 0;
        this.pitch = ROW_PITCH[app.getAttribute("data-layout")] || ROW_PITCH.tv;
    }
    VList.prototype.redraw = function () {
        for (var k in this.at)
            this.at[k]._i = -1;
        this.update();
    };
    VList.prototype.update = function () {
        var list = this.list, n = list.view.length, pitch = this.pitch;
        this.space.style.height = n * pitch + "px";
        var top = this.scroller.scrollTop - this.space.offsetTop, h = this.scroller.clientHeight || 600;
        var vFirst = Math.max(0, Math.floor(top / pitch)), vLast = Math.min(n - 1, Math.floor((top + h) / pitch));
        var first = Math.max(0, vFirst - VLIST_MARGIN_ROWS), last = Math.min(n - 1, vLast + VLIST_MARGIN_ROWS);
        // One node stays free for a focused row outside the window.
        while (last - first + 1 > VLIST_MAX_ROWS - 1) {
            if (last > vLast) last--;
            else if (first < vFirst) first++;
            else last--;
        }
        var focused = document.activeElement, i, k, node;
        for (k in this.at) {
            i = +k;
            node = this.at[k];
            if (i >= first && i <= last && i < n)
                continue;
            if (i < n && focused && node.contains(focused))
                continue;
            delete this.at[k];
            node.hidden = true;
            node._i = -1;
            clearArt(node.getElementsByTagName("img")[0]);
            this.spare.push(node);
        }
        // The rows in view first, so their art is asked for first.
        var order = [];
        for (i = vFirst; i <= vLast; i++) order.push(i);
        for (i = first; i < vFirst; i++) order.push(i);
        for (i = vLast + 1; i <= last; i++) order.push(i);
        for (var j = 0; j < order.length; j++) {
            i = order[j];
            node = this.at[i];
            if (!node) {
                node = this.spare.pop();
                if (!node) {
                    if (this.made >= VLIST_MAX_ROWS)
                        break;
                    node = makeRow();
                    this.made++;
                    this.space.appendChild(node);
                }
                this.at[i] = node;
                node._i = -1;
                node.hidden = false;
            }
            if (node._i !== i) {
                node.style.top = i * pitch + "px";
                drawRow(node, list, list.view[i], i);
                node._i = i;
            }
        }
        if (n && last >= n - 1 - LIST_PAGE_AHEAD)
            nearEnd(list);
    };

    // Library: Browse, Your Music, Playlists and Search, and the pages they open. Each of those tabs
    // keeps its own stack of pages, and Escape pops it.
    var LIB_TABS = { browse: true, music: true, playlists: true, search: true };
    var STACK_MAX = 8;
    var SHELF_MAX = 50;
    var SEARCH_DELAY_MS = 400;
    var SEARCH_MIN_CHARS = 2;
    var SEARCH_TRACKS_MAX = 50;
    var RECENT_PLAYED_MAX = 30;
    var RECENT_SEARCHES_MAX = 10;
    // The parts that need Spotify's public Web API stay in the code and are off. The app turns them on
    // with CONNECT_WEBAPI=1 by marking its answers with webApi:true.
    var FEATURES = { webApi: false };
    var WEB_API_TEXT = "New releases, genres and the home feed need Spotify's Web API, which this app can't use.";
    var ALBUM_TYPES = { album: "Album", single: "Single", compilation: "Compilation", ep: "EP" };
    var CONTEXT_NAMES = { album: "Album", playlist: "Playlist", artist: "Artist", collection: "Liked Songs", search: "Search", show: "Podcast" };
    var SECTIONS = [["liked", "Liked Songs"], ["albums", "Albums"], ["artists", "Artists"], ["shows", "Podcasts"], ["recent", "Recently played"]];
    var stacks = {}, shownPage = null;

    // Kept on this Wii U only. Storage can be missing or refuse, and the page carries on without it.
    function loadKept(key, max) {
        try {
            var v = JSON.parse(window.localStorage.getItem(key) || "[]");
            return Array.isArray(v) ? v.slice(0, max) : [];
        } catch (e) {
            return [];
        }
    }
    function saveKept(key, list) {
        try {
            window.localStorage.setItem(key, JSON.stringify(list));
        } catch (e) { /* kept for this session only */ }
    }
    function clearKept() {
        recentPlayed = [];
        recentSearches = [];
        saveKept("connectu.recentPlayed", recentPlayed);
        saveKept("connectu.recentSearches", recentSearches);
        liked = {};
        itemLiked = {};
    }
    // Another account signing in without a pairing in between, as when a phone hands over its own:
    // the library and what was kept start over, and answers to what the last one asked are dropped.
    // What was kept carries a hash of its account's name, so a start that signs in as someone else
    // starts over too.
    var keptAccount = "", KEPT_OWNER = "connectu.keptOwner";
    function ownerHash(who) {
        var h = 5381;
        for (var i = 0; i < who.length; i++)
            h = ((h * 33) ^ who.charCodeAt(i)) >>> 0;
        return "h" + h.toString(16);
    }
    // A login the app couldn't store says so once, when the page loads with it or when it turns true.
    var loginSaveShown = false;
    function takeLoginSave(failed) {
        if (failed && !loginSaveShown)
            banner("Couldn't save your sign-in. You may need to sign in again after a restart.", true, 4000);
        loginSaveShown = !!failed;
    }
    function takeAccount(who) {
        if (!who)
            return;
        var owner = "";
        try { owner = window.localStorage.getItem(KEPT_OWNER) || ""; } catch (e) { owner = ""; }
        if ((keptAccount && who != keptAccount) || (!keptAccount && owner && owner != ownerHash(who))) {
            console.log("page: another account signed in, the library starts over");
            accountSerial++;
            waiting = {};
            resetLib();
            clearKept();
        }
        keptAccount = who;
        try { window.localStorage.setItem(KEPT_OWNER, ownerHash(who)); } catch (e) { /* kept for this session only */ }
    }
    var recentPlayed = loadKept("connectu.recentPlayed", RECENT_PLAYED_MAX);
    var recentSearches = loadKept("connectu.recentSearches", RECENT_SEARCHES_MAX);
    function rememberPlayed(c) {
        for (var i = recentPlayed.length - 1; i >= 0; i--)
            if (!recentPlayed[i] || recentPlayed[i].uri == c.uri)
                recentPlayed.splice(i, 1);
        recentPlayed.unshift(c);
        recentPlayed.length = Math.min(recentPlayed.length, RECENT_PLAYED_MAX);
        saveKept("connectu.recentPlayed", recentPlayed);
    }
    function rememberSearch(q) {
        if (!q)
            return;
        for (var i = recentSearches.length - 1; i >= 0; i--)
            if (String(recentSearches[i]).toLowerCase() == q.toLowerCase())
                recentSearches.splice(i, 1);
        recentSearches.unshift(q);
        recentSearches.length = Math.min(recentSearches.length, RECENT_SEARCHES_MAX);
        saveKept("connectu.recentSearches", recentSearches);
    }
    function recentItems() {
        var out = [];
        for (var i = 0; i < recentPlayed.length; i++) {
            var c = recentPlayed[i];
            if (c && c.uri)
                out.push({ type: "context", ctype: c.type, uri: c.uri, title: c.title || "", art: c.art || "", thumb: c.thumb || c.art || "" });
        }
        return out;
    }

    // Catalog requests. The log names the kind, the id and the size, never a uri, query or name.
    var waiting = {}, refusedSeq = 0, accountSerial = 0;
    function itemCount(kind, d) {
        if (!d) return 0;
        if (d.items) return d.items.length;
        var n = 0, i;
        if (kind == "artist") return len(d.topTracks) + len(d.albums) + len(d.singles) + len(d.related);
        if (kind == "search") return len(d.tracks) + len(d.albums) + len(d.artists);
        if (kind == "browse") {
            for (i = 0; d.shelves && i < d.shelves.length; i++)
                n += len(d.shelves[i].items);
            return n;
        }
        return kind == "radio" && d.uri ? 1 : 0;
    }
    function len(a) { return a && a.length ? a.length : 0; }
    function failText(d) {
        return d.error || "Can't reach Spotify right now";
    }
    function ask(kind, args, done) {
        var id = 0;
        try {
            id = connect.catalog(kind, args) || 0;
        } catch (e) {
            id = 0;
        }
        // An answer that comes after the account changed is dropped.
        var serial = accountSerial;
        if (!(id > 0)) {
            console.log("catalog: " + kind + " refused");
            var mine = --refusedSeq;
            setTimeout(function () {
                if (serial === accountSerial)
                    done({ id: mine, kind: kind, ok: false, status: 0, error: "Can't ask Spotify right now. Try again in a moment.", unavailable: false, data: null });
            }, 0);
            return mine;
        }
        console.log("catalog: " + kind + " asked (id " + id + ")");
        waiting[id] = function (d) {
            if (serial === accountSerial)
                done(d);
        };
        return id;
    }
    function onCatalog(d) {
        if (!d)
            return;
        var kind = /^[a-z]{1,16}$/.test(String(d.kind)) ? d.kind : "unknown";
        if (d.data && d.data.webApi === true)
            FEATURES.webApi = true;
        console.log("catalog: " + kind + " answered (id " + (d.id | 0) + ", " + (d.ok ? "ok" : d.unavailable ? "unavailable" : "error") + ", " +
            (d.ok ? itemCount(kind, d.data) : 0) + " items)");
        var done = waiting[d.id];
        delete waiting[d.id];
        if (done)
            done(d);
    }
    function catalogOk() { return typeof connect.catalog == "function"; }
    function noteLiked(items) {
        for (var i = 0; items && i < items.length; i++) {
            var it = items[i];
            if (it && it.uri && typeof it.liked == "boolean") {
                itemLiked[it.uri] = it.liked;
                if (has(liked, it.uri))
                    liked[it.uri] = it.liked;
            }
        }
    }

    // Lists: a page at a time, at most LIST_MAX_ITEMS kept.
    function newList(page, name, kind, args, empty) {
        return { page: page, name: name, kind: kind, args: args || {}, items: [], view: [], next: 0, total: -1, contextUri: "", header: null,
            state: "idle", error: "", req: 0, emptyPages: 0, pageError: "", capped: false, empty: empty, scroll: 0, local: false };
    }
    function resetList(list) {
        list.items = [];
        list.view = [];
        list.next = 0;
        list.total = -1;
        list.state = "idle";
        list.error = list.pageError = "";
        list.capped = false;
        list.req = 0;
        list.emptyPages = 0;
        list.scroll = 0;
    }
    function fetchList(list) {
        if (list.local || list.req || list.next === null || list.capped)
            return;
        if (list.next >= LIST_MAX_ITEMS) {
            list.capped = true;
            list.next = null;
            if (!list.items.length) {
                list.state = "error";
                list.error = "No songs found in the first " + LIST_MAX_ITEMS + " entries.";
                listChanged(list, true);
            }
            return;
        }
        var first = list.state != "ok", args = {};
        for (var k in list.args)
            args[k] = list.args[k];
        if (list.kind != "album")
            args.offset = list.next;
        if (first)
            list.state = "loading";
        list.pageError = "";
        var id = list.req = ask(list.kind, args, function (d) {
            if (list.req !== id)
                return;
            list.req = 0;
            takePage(list, d, first);
        });
    }
    function takePage(list, d, first) {
        if (!d.ok || !d.data) {
            if (first) {
                list.state = d.unavailable ? "unavailable" : "error";
                list.error = failText(d);
            } else {
                list.pageError = failText(d);
            }
            listChanged(list, first);
            return;
        }
        var data = d.data, items = data.items || [], at = list.next || 0;
        if (first) {
            list.items = [];
            list.header = data.header || list.header;
            list.contextUri = data.contextUri || "";
            if (data.header)
                noteLiked([data.header]);
        }
        noteLiked(items);
        for (var i = 0; i < items.length && list.items.length < LIST_MAX_ITEMS; i++)
            list.items.push(items[i]);
        list.total = typeof data.total == "number" ? data.total : -1;
        list.next = typeof data.next == "number" && data.next > at ? data.next : null;
        if (list.items.length >= LIST_MAX_ITEMS && (list.next !== null || list.total > LIST_MAX_ITEMS)) {
            list.capped = true;
            list.next = null;
        }
        list.emptyPages = items.length ? 0 : list.emptyPages + 1;
        list.state = list.items.length ? "ok" : list.next !== null ? "loading" : "empty";
        if (!items.length && list.next !== null && list.emptyPages >= LIST_MAX_EMPTY_PAGES) {
            list.emptyPages = 0;
            if (list.items.length)
                list.pageError = "No songs found on these pages. Try the next page.";
            else {
                list.state = "error";
                list.error = "No songs found on these pages. Try the next page.";
            }
        }
        refilter(list);
        listChanged(list, first);
        if (!items.length && list.next !== null && !list.pageError && list.state != "error")
            fetchList(list);
    }
    // The rootlist hides what is inside a collapsed folder.
    function refilter(list) {
        if (list.kind != "playlists") {
            list.view = list.items;
            return;
        }
        var out = [], below = -1, shut = list.page.collapsed;
        for (var i = 0; i < list.items.length; i++) {
            var it = list.items[i], depth = it.depth | 0;
            if (below >= 0) {
                if (depth > below)
                    continue;
                below = -1;
            }
            out.push(it);
            if (it.type == "folder" && shut[it.uri])
                below = depth;
        }
        list.view = out;
    }
    function listChanged(list, first) {
        var page = list.page;
        if (page !== shownPage || mainList(page) !== list)
            return;
        if (first) {
            renderBody(page);
            return;
        }
        var body = $("lib-body");
        if (body && body._vl && body._vl.list === list)
            body._vl.update();
        footer(list);
    }
    function nearEnd(list) {
        if (list.local || list.state != "ok" || list.next === null || list.req || list.pageError || list.capped)
            return;
        fetchList(list);
        footer(list);
    }
    function footer(list) {
        var f = $("vl-foot");
        if (!f || !shownPage || mainList(shownPage) !== list)
            return;
        var html = "";
        if (list.pageError)
            html = '<p>' + esc(list.pageError) + '</p><button class="wide" data-act="more" data-key="more">Retry</button>';
        else if (list.req)
            html = '<p>Loading more</p>';
        else if (list.capped)
            html = '<p>Showing the first ' + LIST_MAX_ITEMS + '</p>';
        if (f._html !== html) {
            f._html = html;
            f.innerHTML = html;
        }
    }

    // Rows: one node shape for every item type, filled in by drawRow.
    function makeRow() {
        var li = document.createElement("li");
        li.className = "row";
        li.innerHTML = '<button class="row-main" data-act="item"><div class="art"><img class="pic" alt=""><span class="glyph"></span></div>' +
            '<span class="txt"><p class="t"></p><p class="a"></p></span><span class="d"></span></button>' +
            '<button class="round heart" data-act="rowheart" aria-pressed="false" aria-label="Like">' + icon("heart") + '</button>' +
            '<button class="round addq" data-act="addq" aria-label="Add to queue">' + icon("addq") + '</button>' +
            '<button class="round nextq" data-act="addnext" aria-label="Play next">' + icon("nextq") + '</button>';
        return li;
    }
    function countText(n, word) { return typeof n == "number" && n >= 0 ? n + " " + word + (n == 1 ? "" : "s") : ""; }
    function joinDot(a, b) { return a && b ? a + " · " + b : a || b || ""; }
    function subtitle(item) {
        var t = item.type;
        if (t == "track") return item.artist;
        if (t == "album") return joinDot(item.artist, item.year);
        if (t == "artist") return "Artist";
        if (t == "playlist") return countText(item.count, "song") || item.owner;
        if (t == "folder") return "Folder";
        if (t == "show") return item.publisher;
        if (t == "episode") return item.date;
        if (t == "context") return CONTEXT_NAMES[item.ctype] || "";
        return "";
    }
    function drawRow(node, list, item, i) {
        var t = item.type, key = list.name + ":" + i;
        node.setAttribute("data-list", list.name);
        node.setAttribute("data-i", i);
        node.className = "row" + (t == "track" && item.playable === false ? " dim" : "");
        var main = node.firstChild, heart = main.nextSibling, addq = heart.nextSibling, nextq = addq.nextSibling;
        var art = main.firstChild, img = art.firstChild, glyph = img.nextSibling, txt = art.nextSibling, d = txt.nextSibling;
        main.setAttribute("data-key", key);
        main.setAttribute("aria-label", item.title || "");
        heart.setAttribute("data-key", key + ":heart");
        addq.setAttribute("data-key", key + ":queue");
        nextq.setAttribute("data-key", key + ":next");
        if (t == "folder") {
            var shut = !!list.page.collapsed[item.uri];
            main.setAttribute("aria-expanded", shut ? "false" : "true");
            art.className = "art folder";
            art.style.backgroundImage = "none";
            glyph.innerHTML = icon(shut ? "shut" : "open");
        } else {
            main.removeAttribute("aria-expanded");
            art.className = "art" + (t == "artist" ? " round-art" : "");
            art.style.backgroundImage = artFor(item.uri || item.title).image;
            glyph.innerHTML = "";
        }
        main.style.paddingLeft = list.kind == "playlists" ? 14 + Math.min(6, item.depth | 0) * 28 + "px" : "";
        txt.firstChild.textContent = item.title || "";
        txt.lastChild.textContent = subtitle(item) || "";
        d.textContent = t == "track" || t == "episode" ? clock(item.durationMs) : "";
        var hearted = t == "track" || t == "album" || t == "artist" || t == "show";
        heart.hidden = !hearted;
        if (hearted) {
            heart.setAttribute("data-id", item.uri);
            setHeart(heart, likedOf(item.uri));
        } else {
            heart.removeAttribute("data-id");
        }
        addq.hidden = t != "track";
        addq.setAttribute("data-id", t == "track" ? item.uri : "");
        nextq.hidden = t != "track" && t != "episode";
        nextq.setAttribute("data-id", t == "track" || t == "episode" ? item.uri : "");
        wantArt(img, t == "folder" ? "" : item.thumb || "", false);
    }
    function fillRows(page) {
        var uls = $("lib-body").querySelectorAll("ul[data-rows]");
        for (var u = 0; u < uls.length; u++) {
            var list = page.lists[uls[u].getAttribute("data-rows")];
            for (var i = 0; list && i < list.view.length; i++) {
                var node = makeRow();
                uls[u].appendChild(node);
                drawRow(node, list, list.view[i], i);
            }
        }
    }
    function tileHtml(name, item, i) {
        return '<button class="ctile' + (item.type == "artist" ? " artist" : "") + '" data-act="tile" data-list="' + esc(name) + '" data-i="' + i +
            '" data-key="' + esc(name + ":" + i) + '" aria-label="' + esc(item.title) + '">' +
            '<div class="art' + (item.type == "artist" ? " round-art" : "") + '" style="background-image:' + esc(artFor(item.uri || item.title).image) + '">' +
            '<img class="pic" alt="" data-art="' + esc(item.art || "") + '"></div>' +
            '<p class="tt1">' + esc(item.title) + '</p><p class="tt2">' + esc(subtitle(item)) + '</p></button>';
    }
    function shelfHtml(page, name, title, items) {
        if (!items || !items.length)
            return "";
        items = items.slice(0, SHELF_MAX);
        page.shelves[name] = items;
        var html = '<p class="group">' + esc(title) + '</p><div class="shelf">';
        for (var i = 0; i < items.length; i++)
            html += tileHtml(name, items[i], i);
        return html + '</div>';
    }
    function stateHtml(kind, text) {
        if (kind == "loading")
            return '<div class="state loading"><span class="dots"><i></i><i></i><i></i></span><p class="state-t">Loading</p></div>';
        return '<div class="state ' + kind + '"><p class="state-t">' + esc(text) + '</p>' +
            (kind == "error" ? '<button class="wide" data-act="retry" data-key="retry">Retry</button>' : '') + '</div>';
    }
    function stateFor(state, error, empty) {
        if (state == "error") return stateHtml("error", error);
        if (state == "unavailable") return '<div class="state quiet"></div>';
        if (state == "empty") return stateHtml("empty", empty);
        return stateHtml("loading");
    }

    // Pages
    function makePage(type, args) {
        var page = { type: type, args: args || {}, lists: {}, shelves: {}, collapsed: {}, section: "liked", focusKey: "", bodyScroll: 0,
            state: "idle", data: null, error: "", req: 0, radioReq: 0, query: "", results: null, resultsFor: "", timer: 0 };
        var uri = page.args.uri;
        if (type == "music") {
            page.lists.liked = newList(page, "liked", "liked", {}, "No liked songs yet");
            page.lists.albums = newList(page, "albums", "albums", {}, "No saved albums yet");
            page.lists.artists = newList(page, "artists", "artists", {}, "You don't follow any artists yet");
            page.lists.shows = newList(page, "shows", "shows", {}, "No saved podcasts yet");
            page.lists.recent = newList(page, "recent", "", {}, "Nothing played from this Wii U yet");
            page.lists.recent.local = true;
        } else if (type == "playlists") {
            page.lists.main = newList(page, "main", "playlists", {}, "No playlists yet");
        } else if (type == "playlist") {
            page.lists.main = newList(page, "main", "playlist", { uri: uri }, "This playlist is empty");
        } else if (type == "album") {
            page.lists.main = newList(page, "main", "album", { uri: uri }, "This album has no tracks");
        } else if (type == "show") {
            page.lists.main = newList(page, "main", "show", { uri: uri }, "No episodes yet");
        }
        return page;
    }
    function curPage() {
        var s = stacks[view];
        return s ? s[s.length - 1] : null;
    }
    function mainList(page) {
        if (page.type == "music") {
            if (page.section != "recent")
                return page.lists[page.section];
            var l = page.lists.recent;
            l.items = l.view = recentItems();
            l.state = l.view.length ? "ok" : "empty";
            l.next = null;
            return l;
        }
        return page.lists.main || null;
    }
    // A library tab the catalog refuses is taken off the bar. One request per tab when the main screen
    // comes up (four in all, and the catalog layer paces them), and the next time it comes up they are
    // asked again, so a tab the catalog starts answering returns. An error or no answer says nothing
    // either way. Nothing is kept across starts.
    var TAB_PROBES = [["browse", "browse", {}], ["music", "liked", { offset: 0 }], ["playlists", "playlists", { offset: 0 }],
        ["search", "search", { query: "a", offset: 0 }]];
    var refusedTabs = {}, probeRound = 0;
    function setTabRefused(tab, refused) {
        if (!!refusedTabs[tab] == refused)
            return;
        refusedTabs[tab] = refused;
        var el = app.querySelector('.tab[data-tab="' + tab + '"]');
        if (el)
            el.hidden = refused;
        console.log("tabs: " + tab + (refused ? " hidden, the catalog refused it" : " back, the catalog answered"));
        if (refused && view == tab) {
            mode = "compact";
            showView("now");
            focusFirst();
        }
        if (refused)
            delete stacks[tab];
    }
    function probeTabs() {
        if (!catalogOk())
            return;
        var round = ++probeRound;
        TAB_PROBES.forEach(function (p) {
            ask(p[1], p[2], function (d) {
                if (round !== probeRound)
                    return;
                if (d.unavailable === true)
                    setTabRefused(p[0], true);
                else if (d.ok)
                    setTabRefused(p[0], false);
            });
        });
    }
    function resetLib() {
        probeRound++;
        for (var tab in refusedTabs)
            setTabRefused(tab, false);
        // A search waiting on its typing delay goes with its page.
        for (var s in stacks)
            for (var i = 0; i < stacks[s].length; i++)
                clearTimeout(stacks[s][i].timer);
        if (shownPage)
            clearTimeout(shownPage.timer);
        stacks = {};
        if (shownPage)
            leaveLib();
    }
    function leaveLib() {
        var body = $("lib-body");
        if (body && shownPage)
            shownPage.bodyScroll = body.scrollTop;
        $("v-lib").innerHTML = "";
        shownPage = null;
    }
    function topHtml(page) {
        var t = page.type;
        if (t == "music") {
            var html = '<div class="segs">';
            for (var i = 0; i < SECTIONS.length; i++) {
                var on = SECTIONS[i][0] == page.section;
                html += '<button class="seg' + (on ? " on" : "") + '" data-act="seg" data-sec="' + SECTIONS[i][0] + '" data-key="seg:' + SECTIONS[i][0] +
                    '" aria-pressed="' + on + '">' + SECTIONS[i][1] + '</button>';
            }
            return html + '</div>';
        }
        if (t == "search")
            return '<div class="search-bar"><input id="q" type="text" data-key="q" maxlength="100" autocomplete="off" autocorrect="off" autocapitalize="off" ' +
                'spellcheck="false" placeholder="Search for songs, albums and artists" aria-label="Search"></div>';
        if (t == "playlist" || t == "album" || t == "artist" || t == "show")
            return '<div class="hdr" id="lib-hdr"></div>';
        return "";
    }
    function renderLib() {
        var page = curPage(), host = $("v-lib");
        shownPage = page;
        if (!page) {
            host.innerHTML = "";
            return;
        }
        host.innerHTML = '<div class="lib-page">' + topHtml(page) + '<div class="scroll lib-body" id="lib-body"></div></div>';
        if (page.type == "search") {
            $("q").value = page.query;
            $("q").oninput = onQuery;
        }
        ensureLoaded(page);
        renderBody(page);
    }
    function ensureLoaded(page) {
        if (!catalogOk())
            return;
        var list = mainList(page);
        if (list && !list.local && list.state == "idle")
            fetchList(list);
        if (page.type == "artist" && page.state == "idle")
            loadOne(page, "artist", { uri: page.args.uri });
        // Browse asks again each time it shows: the radio shelf follows the track.
        if (page.type == "browse" && !page.req)
            loadOne(page, "browse", {});
    }
    function loadOne(page, kind, args) {
        if (page.state != "ok")
            page.state = "loading";
        var id = page.req = ask(kind, args, function (d) {
            if (page.req !== id)
                return;
            page.req = 0;
            if (d.ok && d.data) {
                page.data = d.data;
                page.state = "ok";
                var data = d.data;
                noteLiked(data.header ? [data.header] : []);
                noteLiked((data.topTracks || []).concat(data.albums || [], data.singles || [], data.related || []));
                for (var i = 0; data.shelves && i < data.shelves.length; i++)
                    noteLiked(data.shelves[i].items);
            } else if (page.state != "ok") {
                page.state = d.unavailable ? "unavailable" : "error";
                page.error = failText(d);
            }
            if (page === shownPage)
                renderBody(page);
        });
    }
    function renderBody(page) {
        var body = $("lib-body");
        if (page !== shownPage || !body)
            return;
        var key = keyOfFocus(), keepTop = body.scrollTop;
        body._vl = null;
        page.shelves = {};
        if ($("lib-hdr")) {
            $("lib-hdr").innerHTML = headerHtml(page);
            refreshHearts();
        }
        body.innerHTML = bodyHtml(page);
        var list = page.type == "artist" || page.type == "browse" || page.type == "search" ? null : mainList(page);
        if (list && list.state == "ok") {
            var vl = new VList(body, $("vl"), list);
            body._vl = vl;
            body.scrollTop = list.scroll;
            vl.update();
            footer(list);
        } else {
            fillRows(page);
            body.scrollTop = keepTop || page.bodyScroll;
        }
        if (key && keyOfFocus() !== key) {
            var el = byKey(key);
            if (el)
                el.focus();
            else
                focusLib();
        }
        artSoon();
    }
    function bodyHtml(page) {
        if (!catalogOk())
            return stateHtml("unavailable", "This copy of the app can't browse Spotify.");
        var t = page.type;
        if (t == "browse") return browseHtml(page);
        if (t == "artist") return artistHtml(page);
        if (t == "search") return searchHtml(page);
        var list = mainList(page);
        if (list.state == "ok")
            return '<div class="vl" id="vl"></div><div class="vl-foot" id="vl-foot"></div>';
        return stateFor(list.state, list.error, list.empty);
    }
    function browseHtml(page) {
        var html = shelfHtml(page, "recent", "Recently played here", recentItems());
        if (FEATURES.webApi)
            html = '<p class="honest">' + esc(WEB_API_TEXT) + '</p>' + html;
        if (page.state == "unavailable")
            return html || '<div class="state quiet">' + icon("browse") + '</div>';
        if (page.state != "ok")
            return html + stateFor(page.state, page.error, "");
        var shelves = page.data.shelves || [], any = false;
        for (var i = 0; i < shelves.length; i++) {
            var s = shelfHtml(page, "s:" + shelves[i].id, shelves[i].title, shelves[i].items);
            any = any || !!s;
            html += s;
        }
        if (FEATURES.webApi)
            return any ? html : html + stateHtml("empty", "Nothing to browse yet");
        return any || html ? html : '<div class="state quiet">' + icon("browse") + '</div>';
    }
    function artistHtml(page) {
        if (page.state != "ok")
            return stateFor(page.state, page.error, "");
        var d = page.data, html = "";
        page.lists.top = { name: "top", view: d.topTracks || [], contextUri: d.contextUri || page.args.uri, page: page };
        if (page.lists.top.view.length)
            html += '<p class="group">Popular</p><ul class="rows" data-rows="top"></ul>';
        html += shelfHtml(page, "albums", "Albums", d.albums) + shelfHtml(page, "singles", "Singles", d.singles) +
            shelfHtml(page, "related", "Related Artists", d.related);
        return html || stateHtml("empty", "Nothing here yet");
    }
    function headerHtml(page) {
        var t = page.type, item = page.args.item || {}, list = page.lists.main;
        var h = (t == "artist" ? page.data && page.data.header : list && list.header) || {};
        var title = h.title || item.title || "", art = h.art || item.art || "";
        var label = t == "playlist" ? "Playlist" : t == "artist" ? "Artist" : t == "show" ? "Podcast" : ALBUM_TYPES[h.albumType || item.albumType] || "Album";
        var sub = t == "playlist" ? joinDot(h.owner ? "By " + h.owner : "", countText(h.count, "song")) :
            t == "album" ? joinDot(h.artist || item.artist, h.year || item.year) : t == "show" ? h.publisher || item.publisher || "" : "";
        var html = '<button class="round" data-act="back" data-key="back" aria-label="Back">' + icon("back") + '</button>' +
            '<div class="art' + (t == "artist" ? " round-art" : "") + '" style="background-image:' + esc(artFor(page.args.uri).image) + '">' +
            '<img class="pic" alt="" data-art="' + esc(art) + '"></div>' +
            '<div class="txt"><p class="hk">' + label + '</p><p class="ht">' + esc(title) + '</p><p class="hs">' + esc(sub) + '</p>' +
            (h.description ? '<p class="hd">' + esc(h.description) + '</p>' : '') + '</div>';
        html += '<button class="wide play" data-act="hplay" data-key="hplay" aria-label="Play">' + icon("play") + '<span>Play</span></button>';
        if (t != "show")
            html += '<button class="wide" data-act="hshuffle" data-key="hshuffle" aria-label="Shuffle Play">' + icon("shuffle") + '<span>Shuffle play</span></button>';
        if (t != "playlist")
            html += '<button class="round heart" data-act="rowheart" data-key="hheart" data-id="' + esc(page.args.uri) + '" aria-pressed="false" aria-label="Like">' +
                icon("heart") + '</button>';
        return html;
    }

    // Search: as you type, SEARCH_DELAY_MS after the last key and SEARCH_MIN_CHARS or more.
    function trim(s) { return String(s || "").replace(/^\s+|\s+$/g, ""); }
    function searchMode(page) {
        var q = trim(page.query);
        return !q ? "recent" : q.length < SEARCH_MIN_CHARS && page.resultsFor !== q ? "short" : page.results ? "results" : "wait";
    }
    function onQuery() {
        var page = shownPage;
        if (!page || page.type != "search")
            return;
        var was = searchMode(page);
        page.query = $("q").value;
        clearTimeout(page.timer);
        var q = trim(page.query);
        page.req = 0;
        page.results = null;
        page.resultsFor = "";
        if (q.length >= SEARCH_MIN_CHARS) {
            page.timer = setTimeout(function () { runSearch(page, q); }, SEARCH_DELAY_MS);
        }
        if (searchMode(page) != was || q.length < SEARCH_MIN_CHARS)
            renderBody(page);
    }
    function runSearch(page, q) {
        clearTimeout(page.timer);
        if (!q)
            return;
        var id = page.req = ask("search", { query: q, offset: 0 }, function (d) {
            if (page.req !== id || trim(page.query) !== q)
                return;
            page.req = 0;
            page.results = d;
            page.resultsFor = q;
            if (d.ok && d.data)
                noteLiked((d.data.tracks || []).concat(d.data.albums || [], d.data.artists || []));
            renderBody(page);
        });
    }
    function searchNow() {
        var page = shownPage;
        if (!page || page.type != "search")
            return;
        page.query = $("q").value;
        var q = trim(page.query);
        if (!q)
            return;
        rememberSearch(q);
        runSearch(page, q);
        if (!page.results)
            renderBody(page);
    }
    function runRecentSearch(i) {
        var page = shownPage, q = recentSearches[i];
        if (!page || page.type != "search" || !q)
            return;
        $("q").value = page.query = q;
        page.results = null;
        rememberSearch(q);
        runSearch(page, q);
        renderBody(page);
    }
    function clearSearches() {
        recentSearches = [];
        saveKept("connectu.recentSearches", recentSearches);
        if (shownPage)
            renderBody(shownPage);
    }
    function searchHtml(page) {
        var mode = searchMode(page), i;
        if (mode == "recent") {
            if (!recentSearches.length)
                return stateHtml("empty", "Search for songs, albums and artists.");
            var rs = '<p class="group">Recent searches</p><ul class="rs-list">';
            for (i = 0; i < recentSearches.length; i++)
                rs += '<li><button class="rs" data-act="rsearch" data-i="' + i + '" data-key="rs:' + i + '">' + icon("search") + '<span>' +
                    esc(recentSearches[i]) + '</span></button></li>';
            return rs + '</ul><button class="wide" data-act="rclear" data-key="rclear">Clear recent searches</button>';
        }
        if (mode == "short")
            return stateHtml("empty", "Type two letters or more.");
        var r = page.results;
        if (!r)
            return stateHtml("loading");
        if (!r.ok || !r.data)
            return r.unavailable ? stateHtml("empty", "No results") : stateFor("error", failText(r), "");
        var d = r.data, html = "";
        page.lists.tracks = { name: "tracks", view: (d.tracks || []).slice(0, SEARCH_TRACKS_MAX), contextUri: d.contextUri || "", page: page };
        if (page.lists.tracks.view.length)
            html += '<p class="group">Tracks</p><ul class="rows" data-rows="tracks"></ul>';
        html += shelfHtml(page, "albums", "Albums", d.albums) + shelfHtml(page, "artists", "Artists", d.artists);
        if (!html)
            html = stateHtml("empty", 'Nothing found for "' + page.resultsFor + '"');
        return html;
    }

    // Choosing things
    function setSection(sec) {
        var page = shownPage;
        if (!page || page.type != "music" || page.section == sec)
            return;
        page.section = sec;
        var segs = $("v-lib").querySelectorAll(".seg");
        for (var i = 0; i < segs.length; i++) {
            var on = segs[i].getAttribute("data-sec") == sec;
            segs[i].className = "seg" + (on ? " on" : "");
            segs[i].setAttribute("aria-pressed", on ? "true" : "false");
        }
        ensureLoaded(page);
        renderBody(page);
    }
    function chooseRow(el) {
        var li = el.parentNode, page = shownPage;
        if (!page || !li || !li.getAttribute)
            return;
        var list = page.lists[li.getAttribute("data-list")], item = list && list.view[+li.getAttribute("data-i")];
        if (item)
            choose(page, list, item);
    }
    function chooseTile(el) {
        var page = shownPage, name = el.getAttribute("data-list");
        var items = page && page.shelves[name], item = items && items[+el.getAttribute("data-i")];
        if (!item)
            return;
        if (name == "s:radio")
            startRadio(page, item);
        else
            choose(page, { name: name, contextUri: "", page: page }, item);
    }
    function choose(page, list, item) {
        var t = item.type;
        if (page.type == "search")
            rememberSearch(trim(page.resultsFor || page.query));
        if (t == "track") {
            if (item.playable === false) {
                banner("This song can't be played", true);
                return;
            }
            var ctx = list.contextUri || (page.type == "album" || page.type == "playlist" ? page.args.uri : "");
            playFrom(ctx || item.uri, item.uri, ctx ? contextInfo(page) : null);
        } else if (t == "album" || t == "artist" || t == "show" || t == "playlist") {
            openPage(t, item);
        } else if (t == "folder") {
            page.collapsed[item.uri] = !page.collapsed[item.uri];
            refilter(list);
            var body = $("lib-body");
            if (body && body._vl)
                body._vl.redraw();
        } else if (t == "episode") {
            // A podcast's episodes play in the show, a playlist's in the playlist, as its songs do.
            var from = page.type == "show" ? page.args.uri : list.contextUri || (page.type == "playlist" ? page.args.uri : "");
            if (!from) {
                banner("That didn't start. Try again.", true);
                return;
            }
            playFrom(from, item.uri, contextInfo(page));
        } else if (t == "context") {
            openRecent(item);
        }
    }
    function contextInfo(page) {
        if (page.type == "music")
            return { type: "collection", title: "Liked Songs", art: "", thumb: "" };
        if (page.type == "search")
            return { type: "search", title: trim(page.resultsFor || page.query), art: "" };
        var h = page.type == "artist" ? page.data && page.data.header : page.lists.main && page.lists.main.header;
        var item = page.args.item || {};
        return { type: page.type, title: (h && h.title) || item.title || "", art: (h && h.art) || item.art || "", thumb: item.thumb || "" };
    }
    var pendingShuffle = false, shuffleTimer = 0;
    function clearShuffle() {
        pendingShuffle = false;
        clearTimeout(shuffleTimer);
    }
    function playFrom(ctx, trackUri, info, keepShuffle) {
        if (!keepShuffle)
            clearShuffle();
        var ok = false;
        try {
            ok = connect.playContext(ctx, trackUri || "") === true;
        } catch (e) {
            ok = false;
        }
        if (!ok) {
            clearShuffle();
            banner("That didn't start. Try again.", true);
            return false;
        }
        if (info)
            rememberPlayed({ uri: ctx, type: info.type, title: info.title, art: info.art || "", thumb: info.thumb || "" });
        mode = "compact";
        showView("now");
        $("btn-play").focus();
        return true;
    }
    function playHeader(shuffled) {
        var page = shownPage;
        if (!page)
            return;
        var ctx = page.type == "artist" ? (page.data && page.data.contextUri) || page.args.uri :
            (page.lists.main && page.lists.main.contextUri) || page.args.uri;
        if (page.type == "show") {
            // The newest episode is the first row. The account's resume point for it, if any, is applied
            // by the player when it starts.
            var rows = page.lists.main && page.lists.main.items || [], first = "";
            for (var i = 0; i < rows.length && !first; i++)
                if (rows[i].type == "episode")
                    first = rows[i].uri;
            playFrom(ctx, first, contextInfo(page));
            return;
        }
        if (shuffled) {
            // A rejected shuffle waits for the context's track event before it is sent again.
            var early = false;
            try {
                early = connect.shuffle(true) === true;
            } catch (e) {
                early = false;
            }
            clearShuffle();
            if (!early) {
                pendingShuffle = true;
                shuffleTimer = setTimeout(function () {
                    if (pendingShuffle) {
                        clearShuffle();
                        banner("Couldn't start shuffle. Try again.", true);
                    }
                }, 10000);
            }
            playFrom(ctx, "", contextInfo(page), true);
            return;
        }
        playFrom(ctx, "", contextInfo(page));
    }
    // The playing track's artist or album page, opened over Browse. Back leaves it for now playing.
    var openedFromNow = null;
    function openFromNow(type) {
        var t = snapshot && shownTrack();
        if (!t || isEpisode(t) || confirmOpen || menuOpen)
            return;
        var uri = type == "artist" ? t.artistUri : t.albumUri;
        if (!uri)
            return;
        var title = type == "artist" ? String(subOf(t)).split(", ")[0] : t.album;
        var link = document.activeElement;
        showView("browse");
        openPage(type, { type: type, uri: uri, title: title, art: type == "album" ? t.artUrl || "" : "", artist: type == "album" ? subOf(t) : "" });
        openedFromNow = { page: curPage(), link: link && link.id ? link.id : "title-b" };
        console.log("page: opened the " + type + " page of the playing track");
    }
    function addQueue(uri) {
        var ok = false;
        try {
            ok = !!uri && typeof connect.addToQueue == "function" && connect.addToQueue(uri) === true;
        } catch (e) {
            ok = false;
        }
        banner(ok ? "Added to queue" : "Play something first", !ok);
    }
    function playNext(uri) {
        var ok = !!uri && callBridge("playNext", uri);
        banner(ok ? "Playing next" : "Play something first", !ok);
    }
    function startRadio(page, item) {
        var id = page.radioReq = ask("radio", { uri: item.uri }, function (d) {
            if (page.radioReq !== id)
                return;
            page.radioReq = 0;
            if (!d.ok || !d.data || !d.data.uri) {
                banner(failText(d), true);
                return;
            }
            if (page === shownPage)
                openPage("playlist", { type: "playlist", uri: d.data.uri, title: item.title, art: item.art });
        });
    }
    function openRecent(item) {
        var t = item.ctype;
        if (t == "album" || t == "playlist" || t == "artist" || t == "show")
            openPage(t, { type: t, uri: item.uri, title: item.title, art: item.art });
        else if (t == "collection")
            goTab("music", function (p) { p.section = "liked"; });
        else if (t == "search")
            goTab("search", function (p) { p.query = item.title; p.results = null; });
    }
    function goTab(tab, prep) {
        if (refusedTabs[tab])
            return;
        if (!stacks[tab])
            stacks[tab] = [makePage(tab)];
        stacks[tab].length = 1;
        prep(stacks[tab][0]);
        mode = "compact";
        showView(tab);
        var page = stacks[tab][0];
        if (tab == "search")
            runSearch(page, trim(page.query));
        var tabs = $("tabs").childNodes;
        for (var i = 0; i < tabs.length; i++)
            if (tabs[i].getAttribute("data-tab") == tab)
                tabs[i].focus();
    }
    function openPage(type, item) {
        var s = stacks[view], cur = curPage();
        if (!s)
            return;
        if (cur) {
            cur.focusKey = keyOfFocus();
            var body = $("lib-body");
            if (body)
                cur.bodyScroll = body.scrollTop;
        }
        s.push(makePage(type, { uri: item.uri, item: item }));
        if (s.length > STACK_MAX)
            s.splice(1, 1);
        renderLib();
        focusLib();
    }
    function popPage() {
        stacks[view].pop();
        renderLib();
        var el = byKey(curPage().focusKey);
        if (el)
            el.focus();
        else
            focusLib();
    }
    function retry() {
        var page = shownPage;
        if (!page)
            return;
        if (page.type == "artist" || page.type == "browse") {
            page.state = "idle";
            page.req = 0;
            ensureLoaded(page);
        } else if (page.type == "search") {
            page.results = null;
            runSearch(page, trim(page.query));
        } else {
            var list = mainList(page);
            if (list.state == "error" && list.next > 0 && !list.items.length)
                list.error = "";
            else
                resetList(list);
            fetchList(list);
        }
        renderBody(page);
    }
    function retryMore() {
        var list = shownPage && mainList(shownPage);
        if (!list)
            return;
        list.pageError = "";
        fetchList(list);
        footer(list);
    }

    // Focus, scrolling and the pointer in the library
    function byKey(key) {
        if (!key)
            return null;
        var all = $("v-lib").querySelectorAll("[data-key]");
        for (var i = 0; i < all.length; i++)
            if (all[i].getAttribute("data-key") === key && visible(all[i]))
                return all[i];
        return null;
    }
    function keyOfFocus() {
        var a = document.activeElement;
        return a && a != document.body && $("v-lib").contains(a) ? a.getAttribute("data-key") || "" : "";
    }
    // The page's Play, else the first control in its body, else the first on the page, else its tab.
    // Never the search field, which would bring up the keyboard.
    function focusLib() {
        var pick = byKey("hplay"), host = $("v-lib");
        var sets = [$("lib-body") ? $("lib-body").querySelectorAll("button") : [], host.querySelectorAll("button")];
        for (var s = 0; s < sets.length && !pick; s++)
            for (var i = 0; i < sets[s].length && !pick; i++)
                if (visible(sets[s][i]) && !clippedAway(sets[s][i], null))
                    pick = sets[s][i];
        if (!pick) {
            var tabs = $("tabs").childNodes;
            for (var t = 0; t < tabs.length; t++)
                if (tabs[t].getAttribute("data-tab") == view)
                    pick = tabs[t];
        }
        if (pick)
            pick.focus();
    }
    function scroller(el, across) {
        var c = typeof el.className == "string" ? el.className : "";
        return across ? /(^| )shelf( |$)/.test(c) : /(^| )scroll( |$)/.test(c);
    }
    // True when b sits outside the visible part of a scrolling box that cur isn't in, so the D-pad
    // only steps into hidden rows from inside their own list.
    function clippedAway(b, cur) {
        var r = null;
        for (var p = b.parentNode; p && p != app; p = p.parentNode) {
            if (!(scroller(p, false) || scroller(p, true)) || (cur && p.contains(cur)))
                continue;
            r = r || b.getBoundingClientRect();
            var s = p.getBoundingClientRect();
            if (r.bottom <= s.top + 1 || r.top >= s.bottom - 1 || r.right <= s.left + 1 || r.left >= s.right - 1)
                return true;
        }
        return false;
    }
    // The focused control comes fully into view in each box that scrolls around it.
    function reveal(el) {
        for (var p = el.parentNode; p && p != app; p = p.parentNode) {
            var across = scroller(p, true);
            if (!across && !scroller(p, false))
                continue;
            var r = el.getBoundingClientRect(), s = p.getBoundingClientRect(), pad = 8;
            if (across) {
                if (r.left < s.left + pad) p.scrollLeft -= s.left + pad - r.left;
                else if (r.right > s.right - pad) p.scrollLeft += r.right - (s.right - pad);
            } else {
                // In Settings the whole row comes up, above the bottom fade that is the box's bottom padding.
                var row = p.parentNode && p.parentNode.id == "v-settings" && el.closest ? el.closest(".set-row") : null;
                var low = row ? Math.max(pad, parseFloat(getComputedStyle(p).paddingBottom) || 0) : pad;
                if (row)
                    r = row.getBoundingClientRect();
                if (r.top < s.top + pad) p.scrollTop -= s.top + pad - r.top;
                else if (r.bottom > s.bottom - low) p.scrollTop += r.bottom - (s.bottom - low);
                // The notice at the end of a box comes up with the padding under it, clear of the fade.
                if (el.classList.contains("fine") && el == p.lastElementChild)
                    p.scrollTop = p.scrollHeight;
            }
            if (p._vl) {
                p._vl.list.scroll = p.scrollTop;
                p._vl.update();
            }
        }
        artSoon();
    }
    // L and R on the GamePad: a page of the list. Focus goes to the control wholly in view nearest
    // the spot the focused one was at, or the top left one when focus was elsewhere.
    function pageScroll(dir) {
        var s = view == "queue" ? document.querySelector("#v-queue .scroll") : LIB_TABS[view] ? $("lib-body") : view == "settings" ? $("set-scroll") : view == "devices" ? $("dev-scroll") : null;
        if (view == "lyrics" && lyricSync == "unsynced") {
            var body = $("lyr-body");
            body.scrollTop += dir * Math.max(80, body.clientHeight - 80);
            return;
        }
        if (!s)
            return;
        var cur = document.activeElement, box = s.getBoundingClientRect();
        var at = cur && s.contains(cur) ? cur.getBoundingClientRect() : null;
        var x = at ? at.left : box.left, y = at ? at.top : box.top;
        s.scrollTop += dir * Math.max(80, s.clientHeight - 80);
        if (s._vl) {
            s._vl.list.scroll = s.scrollTop;
            s._vl.update();
        }
        var all = s.querySelectorAll("button"), pick = null, bestScore = 1e9;
        for (var i = 0; i < all.length; i++) {
            if (!visible(all[i]))
                continue;
            var q = all[i].getBoundingClientRect();
            if (q.top < box.top - 1 || q.bottom > box.bottom + 1)
                continue;
            var score = Math.abs(q.top - y) * 4 + Math.abs(q.left - x);
            if (score < bestScore) {
                bestScore = score;
                pick = all[i];
            }
        }
        if (pick)
            pick.focus();
    }
    function listenLib() {
        // A press focuses what it lands on before the release, and scrolling that into view then
        // moves it out from under the finger, so the release misses it and no click comes. Only
        // focus that comes from no press brings a control into view.
        var pressing = false;
        app.addEventListener("mousedown", function () { pressing = true; }, true);
        app.addEventListener("touchstart", function () { pressing = true; }, true);
        var released = function () { pressing = false; };
        document.addEventListener("mouseup", released, true);
        document.addEventListener("touchend", released, true);
        document.addEventListener("touchcancel", released, true);
        app.addEventListener("focus", function (e) {
            if (!pressing && e.target && e.target != app && e.target.getBoundingClientRect)
                reveal(e.target);
        }, true);
        app.addEventListener("scroll", function (e) {
            var t = e.target;
            if (t && t._vl) {
                t._vl.list.scroll = t.scrollTop;
                t._vl.update();
            }
            if (t && t.id == "lyr-body" && lyricSync != "line")
                snapPlainLyrics();
            if (t && t.nodeType == 1 && t != app)
                markMoving(t);
            artSoon();
        }, true);
        // Boxes clip with overflow hidden, so the wheel scrolls them here and there's no bar to drag.
        // A drag's steps come as wheel events too: one that goes more across than along, over a box
        // that only scrolls along, moves it by its along part, and one that moves nothing isn't
        // taken, which tells the app a glide has hit the end.
        var wheel = function (e) {
            var dx = e.deltaX || 0, dy = e.deltaY === undefined ? -(e.wheelDelta || 0) : e.deltaY;
            var unit = e.deltaMode == 1 ? 40 : e.deltaMode == 2 ? 400 : 1, across = Math.abs(dx) > Math.abs(dy);
            var down = null, side = null;
            for (var p = e.target; p && p != app; p = p.parentNode) {
                if (!down && scroller(p, false)) down = p;
                if (!side && scroller(p, true)) side = p;
            }
            // The box along the step's main axis, or the other one when nothing scrolls that way.
            across = across ? !!side : !down && !!side;
            var box = across ? side : down, d = (across ? dx : dy) * unit;
            if (!box || !d)
                return;
            var at = across ? box.scrollLeft : box.scrollTop;
            if (across) box.scrollLeft += d;
            else box.scrollTop += d;
            if ((across ? box.scrollLeft : box.scrollTop) != at)
                e.preventDefault();
        };
        app.addEventListener("onwheel" in document ? "wheel" : "mousewheel", wheel);
        // A finger drags the Settings and Devices boxes, which clip with overflow hidden too.
        var drag = null;
        app.addEventListener("touchstart", function (e) {
            var p = e.target, t = e.touches && e.touches[0];
            drag = null;
            while (p && p != app && !(p.id == "set-scroll" || p.id == "dev-scroll"))
                p = p.parentNode;
            if (t && p && p != app)
                drag = { box: p, y: t.clientY, top: p.scrollTop, on: false };
        });
        app.addEventListener("touchmove", function (e) {
            var t = e.touches && e.touches[0];
            if (!drag || !t)
                return;
            if (!drag.on && Math.abs(t.clientY - drag.y) < 8)
                return;
            drag.on = true;
            drag.box.scrollTop = drag.top + drag.y - t.clientY;
            e.preventDefault();
        });
        app.addEventListener("touchend", function () { drag = null; });
    }

    // Views and focus
    // The tab a view belongs to: Devices is a page of Settings.
    function tabOf(v) { return v == "devices" ? "settings" : v; }
    function showView(v) {
        if (v != "video" && videoWanted)
            stopVideo(true);
        if (shownPage && v != view)
            leaveLib();
        view = v;
        app.setAttribute("data-view", v);
        app.setAttribute("data-mode", mode);
        $("art-main").disabled = !MINIMAL || mode == "minimal" || !!elsewhereNow();
        var ids = { now: "v-now", queue: "v-queue", devices: "v-devices", lyrics: "v-lyrics", video: "v-video", settings: "v-settings" };
        var all = ["v-now", "v-queue", "v-devices", "v-lib", "v-lyrics", "v-video", "v-settings"];
        var target = ids[v] || "v-lib";
        for (var i = 0; i < all.length; i++)
            $(all[i]).hidden = all[i] != target;
        $("tabs").hidden = v == "lyrics" || v == "video" || (v == "now" && mode == "carousel");
        var tabs = $("tabs").childNodes;
        for (var t = 0; t < tabs.length; t++)
            tabs[t].className = "tab" + (tabs[t].getAttribute("data-tab") == tabOf(v) ? " active" : "");
        if (target == "v-lib") {
            if (!stacks[v])
                stacks[v] = [makePage(v)];
            renderLib();
        }
        if (v == "lyrics") {
            lyricMetrics = null;
            followLyrics(lyricPositionNow());
            applyLyricScroll();
        }
        if (v == "video")
            vidWake();
        lyricTick();
    }

    function visible(b) { return !b.disabled && !b.classList.contains("off") && b.offsetWidth > 0 && b.offsetHeight > 0; }
    function focusables() {
        var all = (shareState ? $("share") : confirmOpen ? $("confirm") : menuOpen ? $("menu") : $("stage")).querySelectorAll("button, input, .fine, .lnk"), out = [];
        for (var i = 0; i < all.length; i++)
            if (visible(all[i]))
                out.push(all[i]);
        return out;
    }
    function focusFirst() {
        var pick = view == "video" ? (vidFull ? $("btn-vid-play") : $("btn-vid-back")) : view == "lyrics" ? $("btn-lyr-play") : view == "now" ? $("btn-play") : null;
        if (!pick || !visible(pick)) {
            var f = focusables();
            pick = f[0];
        }
        if (pick)
            pick.focus();
    }
    // D-pad: the nearest button in that direction, preferring one on the same row or column. On now playing
    // Up from any control goes to the bar and on to the heart, Down from the heart or Lyrics goes back
    // through the bar to that control, and Left from the heart goes along its row and no further.
    var lastControl = null;
    // True when no visible control sits above this one: the only row on the TV, the upper of two on the GamePad.
    function topRow(btn) {
        var top = btn.getBoundingClientRect().top, sib = btn.parentNode.childNodes;
        for (var i = 0; i < sib.length; i++)
            if (visible(sib[i]) && sib[i].getBoundingClientRect().top < top - 1)
                return false;
        return true;
    }
    // True when no visible control sits below this one.
    function bottomRow(btn) {
        var bot = btn.getBoundingClientRect().bottom, sib = btn.parentNode.childNodes;
        for (var i = 0; i < sib.length; i++)
            if (visible(sib[i]) && sib[i].getBoundingClientRect().bottom > bot + 1)
                return false;
        return true;
    }
    // The visible controls over the bar from left to right: Lyrics, the GamePad's video pill when it
    // sits on that row, Miiverse, the carousel and the heart.
    function likeRowOrder() {
        var like = $("btn-heart").parentNode.getBoundingClientRect(), ids = ["btn-lyrics", "btn-video", "btn-miiverse", "btn-carousel", "btn-heart"], out = [];
        for (var i = 0; i < ids.length; i++) {
            var el = $(ids[i]), r = el && visible(el) ? el.getBoundingClientRect() : null;
            if (r && r.top + r.height / 2 >= like.top && r.top + r.height / 2 <= like.bottom)
                out.push(el);
        }
        return out.sort(function (x, y) { return x.getBoundingClientRect().left - y.getBoundingClientRect().left; });
    }
    function move(dir) {
        var list = focusables(), cur = document.activeElement;
        if (!cur || list.indexOf(cur) < 0) {
            focusFirst();
            return;
        }
        var heart = $("btn-heart");
        var tvPill = visible($("btn-video")) && $("btn-video").parentNode.id == "v-now" ? $("btn-video") : null;
        if (view == "now" && visible(heart)) {
            if (dir == "ArrowDown" && visible(heart) && cur.classList.contains("lnk") && (cur.id == "album-b" || (cur.id == "artist-b" && !visible($("album-b"))))) {
                (tvPill ? tvPill : visible($("btn-lyrics")) ? $("btn-lyrics") : heart).focus();
                return;
            }
            if (cur == $("bar") && dir == "ArrowUp") {
                heart.focus();
                return;
            }
            if (cur == $("bar") && dir == "ArrowDown") {
                (lastControl && visible(lastControl) ? lastControl : visible($("btn-play")) ? $("btn-play") : $("btn-here")).focus();
                return;
            }
            if (tvPill && cur == tvPill && dir != "ArrowUp") {
                if (dir == "ArrowDown")
                    (visible($("btn-lyrics")) ? $("btn-lyrics") : heart).focus();
                return;
            }
            if (tvPill && cur == $("btn-lyrics") && dir == "ArrowUp") {
                tvPill.focus();
                return;
            }
            var overBar = cur == heart || cur == $("btn-lyrics") || cur == $("btn-miiverse") || cur == $("btn-carousel") || cur == $("btn-video");
            if (overBar && dir == "ArrowDown" && visible($("bar"))) {
                $("bar").focus();
                return;
            }
            if (overBar && dir == "ArrowDown") {
                (lastControl && visible(lastControl) ? lastControl : visible($("btn-play")) ? $("btn-play") : $("btn-here")).focus();
                return;
            }
            // Left and Right along the row over the bar, in the order it is drawn; Left stops at its start.
            var row = likeRowOrder(), at = row.indexOf(cur);
            if (at >= 0 && dir == "ArrowLeft") {
                if (at > 0)
                    row[at - 1].focus();
                return;
            }
            if (at >= 0 && at < row.length - 1 && dir == "ArrowRight") {
                row[at + 1].focus();
                return;
            }
            if (dir == "ArrowUp" && cur.parentNode.className == "controls" && topRow(cur)) {
                lastControl = cur;
                (visible($("bar")) ? $("bar") : heart).focus();
                return;
            }
        }
        if (view == "now" && dir == "ArrowDown" && cur.parentNode.className == "controls" && !visible($("chip-device")) && !visible($("chip-sleep")) && bottomRow(cur))
            return;
        // Down from the search field goes to the top result.
        if (dir == "ArrowDown" && cur.id == "q" && $("lib-body")) {
            var boxes = [$("lib-body")].concat(Array.prototype.slice.call($("lib-body").querySelectorAll("*")));
            for (var b = 0; b < boxes.length; b++) {
                if (!boxes[b].scrollTop)
                    continue;
                boxes[b].scrollTop = 0;
                if (boxes[b]._vl) {
                    boxes[b]._vl.list.scroll = 0;
                    boxes[b]._vl.update();
                }
            }
            for (var f = 0; f < list.length; f++)
                if ($("lib-body").contains(list[f])) {
                    list[f].focus();
                    return;
                }
        }
        var r = cur.getBoundingClientRect();
        // In the library's body, Left and Right stay on the row or shelf they're in. Left and Right never
        // cross between the body and the rest, and Up and Down leave the body only from its first or last
        // control, so rows scrolled out above still come back one press at a time.
        var body = $("lib-body"), sideways = dir == "ArrowRight" || dir == "ArrowLeft";
        var curIn = !!(body && body.contains(cur));
        var inRow = sideways && curIn;
        var cx = r.left + r.width / 2, cy = r.top + r.height / 2, best = null, bestScore = 1e9;
        for (var i = 0; i < list.length; i++) {
            if (list[i] == cur || clippedAway(list[i], cur))
                continue;
            var otherSide = !!(body && body.contains(list[i])) != curIn;
            if (otherSide && sideways)
                continue;
            var c = list[i].getBoundingClientRect();
            var dx = c.left + c.width / 2 - cx, dy = c.top + c.height / 2 - cy;
            var along = dir == "ArrowRight" ? dx : dir == "ArrowLeft" ? -dx : dir == "ArrowDown" ? dy : -dy;
            var across = Math.abs(dir == "ArrowRight" || dir == "ArrowLeft" ? dy : dx);
            if (along <= 4)
                continue;
            var half = (sideways ? Math.max(r.height, c.height) : Math.max(r.width, c.width)) / 2;
            if (inRow && across >= half)
                continue;
            var score = along + (across < half ? 0 : across * 3 + 1000) + (otherSide ? 1e6 : 0);
            if (score < bestScore) {
                bestScore = score;
                best = list[i];
            }
        }
        // Up into the tabs lands on the view's own tab.
        var own = document.querySelector(".tab.active");
        if (best && dir == "ArrowUp" && best.classList.contains("tab") && !cur.classList.contains("tab") && own && visible(own))
            best = own;
        if (best)
            best.focus();
    }
    function back() {
        if (shareState) {
            if (shareState == "ask")
                closeShare(true);
            return;
        }
        if (confirmOpen) {
            closeConfirm(true);
            return;
        }
        if (menuOpen) {
            closeMenu(true);
            return;
        }
        if (screen == "pairing") {
            if (snapshot.pairingCode)
                callBridge("pairWithCode", false);
            return;
        }
        if (screen != "main")
            return;
        if (openedFromNow && curPage() === openedFromNow.page) {
            var from = openedFromNow;
            openedFromNow = null;
            stacks[view].pop();
            showView("now");
            var link = $(from.link);
            if (link && visible(link))
                link.focus();
            else
                focusFirst();
            return;
        }
        if (stacks[view] && stacks[view].length > 1) {
            popPage();
            return;
        }
        if (view == "video") {
            if (vidFull) {
                setVidFull(false);
                $("btn-vid-full").focus();
            } else
                leaveVideo();
        } else if (view == "lyrics") {
            showView("now");
            $("btn-lyrics").focus();
        } else if (view == "now" && mode == "carousel") {
            mode = "compact";
            showView("now");
            $("btn-carousel").focus();
        } else if (view == "now" && mode == "minimal") {
            mode = "compact";
            showView("now");
            $("art-main").focus();
        } else if (view == "devices") {
            var home = devicesFrom;
            showView(home);
            var from = home == "settings" ? $("btn-devices") : $("chip-device");
            if (from && visible(from))
                from.focus();
            else
                $("tabs").childNodes[0].focus();
        } else if (view != "now") {
            showView("now");
            var tab = $("tabs").childNodes[0];
            tab.focus();
        }
    }

    function openConfirm(from) {
        if (menuOpen)
            closeMenu(false);
        confirmOpen = true;
        confirmAt = nowMs();
        confirmFrom = from;
        $("confirm").hidden = false;
        $("btn-keep").focus();
    }
    function closeConfirm(refocus) {
        if (!confirmOpen)
            return;
        confirmOpen = false;
        $("confirm").hidden = true;
        if (refocus && confirmFrom && visible(confirmFrom))
            confirmFrom.focus();
    }

    function find(el) {
        while (el && el != app) {
            if (el.getAttribute && el.getAttribute("data-act"))
                return el;
            el = el.parentNode;
        }
        return null;
    }
    function act(el) {
        var what = el.getAttribute("data-act"), id = el.getAttribute("data-id");
        var playing = playbackState == "playing" || playbackState == "buffering";
        if (what == "play") playing ? connect.pause() : connect.play();
        else if (what == "prev") connect.previous();
        else if (what == "next") connect.next();
        else if (what == "shuffle") connect.shuffle(!snapshot.shuffle);
        else if (what == "repeat") connect.repeat(snapshot.repeat == "off" ? "context" : snapshot.repeat == "context" ? "track" : "off");
        else if (what == "heart" && shownTrack()) like(shownTrack().id);
        else if (what == "rowheart") like(id);
        else if (what == "lyrics") { showView("lyrics"); focusFirst(); }
        else if (what == "retrylyrics") retryLyrics();
        else if (what == "video") openVideo();
        else if (what == "vidfull") { setVidFull(!vidFull); $(vidFull ? "btn-vid-exit" : "btn-vid-full").focus(); }
        else if (what == "vidaudio") leaveVideo();
        else if (what == "vidseek") return;
        else if (what == "carousel") { mode = mode == "carousel" ? "compact" : "carousel"; showView("now"); focusFirst(); }
        else if (what == "minimal") { if (MINIMAL) { mode = "minimal"; showView("now"); focusFirst(); } }
        else if (what == "community") openCommunity();
        else if (what == "miiversepost") postNowPlaying();
        else if (what == "shareyes") sharePost();
        else if (what == "shareno") {
            // The second tap of a double tap on the Miiverse button lands on the backdrop, and the status box takes none.
            if (shareState == "wait" || (el.id == "share" && nowMs() - shareAt < CONFIRM_GUARD_MS))
                return;
            closeShare(true);
        }
        else if (what == "opendevices") {
            devicesFrom = view == "settings" ? "settings" : "now";
            mode = "compact";
            showView("devices");
            var own = document.querySelector(".tab.active");
            if (own)
                own.focus();
        }
        else if (what == "tab") {
            var tab = el.getAttribute("data-tab");
            mode = "compact";
            // The active tab again goes back to its first page.
            if (tab == view && stacks[tab])
                stacks[tab].length = 1;
            showView(tab);
        }
        else if (what == "back") back();
        else if (what == "qplay") { if (el.getAttribute("data-uid") && !el.parentNode.classList.contains("current")) queueDo("playQueued", el.getAttribute("data-uid")); }
        else if (what == "qup") queueDo("moveInQueue", el.getAttribute("data-uid"), -1);
        else if (what == "qdown") queueDo("moveInQueue", el.getAttribute("data-uid"), 1);
        else if (what == "qremove") queueDo("removeFromQueue", el.getAttribute("data-uid"));
        else if (what == "qclear") queueDo("clearQueue");
        else if (what == "addnext") playNext(id);
        else if (what == "sleep") openMenu(el);
        else if (what == "quality") openQualityMenu(el);
        else if (what == "qualityset") pickVideoQuality(el.getAttribute("data-q"));
        else if (what == "sleepset") setSleep(+el.getAttribute("data-n"));
        else if (what == "menuclose") closeMenu(true);
        else if (what == "here") bringBack();
        else if (what == "paircode") {
            if (!callBridge("pairWithCode", true))
                banner("Couldn't start that. Try again.", true);
        }
        else if (what == "item") chooseRow(el);
        else if (what == "tile") chooseTile(el);
        else if (what == "seg") setSection(el.getAttribute("data-sec"));
        else if (what == "retry") retry();
        else if (what == "more") retryMore();
        else if (what == "hplay") playHeader(false);
        else if (what == "hshuffle") playHeader(true);
        else if (what == "openartist") openFromNow("artist");
        else if (what == "openalbum") openFromNow("album");
        else if (what == "addq") addQueue(id);
        else if (what == "rsearch") runRecentSearch(+el.getAttribute("data-i"));
        else if (what == "rclear") clearSearches();
        else if (what == "dev") pickDevice(id);
        else if (what == "forget") openConfirm(el);
        else if (what == "retrynow") callBridge("retryNow");
        else if (what == "setquality") setQuality(+el.getAttribute("data-n"));
        else if (what == "setdisplay") setDisplayMode(el.getAttribute("data-n") == "1");
        else if (what == "settoggle") toggleSetting(el.getAttribute("data-name"));
        else if (what == "confirmno") {
            // The second tap of a double tap lands on the backdrop, which leaves the panel up.
            if (el.id == "confirm" && nowMs() - confirmAt < CONFIRM_GUARD_MS)
                return;
            closeConfirm(true);
        }
        else if (what == "confirmyes") {
            if (nowMs() - confirmAt < CONFIRM_GUARD_MS)
                return;
            closeConfirm(false);
            connect.forgetAccount();
        }
    }
    function like(id) {
        var was = likedOf(id), on = !was, last = lastLikeId;
        liked[id] = itemLiked[id] = on;
        lastLikeId = id;
        if (!callBridge("like", id, on)) {
            liked[id] = itemLiked[id] = was;
            lastLikeId = last;
            banner("Couldn't change that. Try again.", true);
        } else {
            var out = pendingLikes[id] || (pendingLikes[id] = { confirmed: was, out: 0 });
            out.out++;
        }
        refreshHearts();
    }
    // One like on uri answered: ok with the heart it set, or failed. Once none are out the heart is
    // the last one the app confirmed.
    function settleLike(uri, ok, on) {
        var out = pendingLikes[uri];
        if (!out)
            return;
        if (ok)
            out.confirmed = on;
        if (--out.out > 0)
            return;
        liked[uri] = itemLiked[uri] = out.confirmed;
        delete pendingLikes[uri];
        refreshHearts();
    }

    // Start
    if (!connect) {
        app.innerHTML = '<div id="stage"><p class="empty" id="nobridge">This page needs the app: there is no window.wiiu.connect here.</p></div>';
        return;
    }
    console.log("page: list rows " + VLIST_MAX_ROWS + ", list cap " + LIST_MAX_ITEMS + ", art in flight " + ART_MAX_INFLIGHT +
        ", art kept " + ART_LRU_THUMBS + " thumbs and " + ART_LRU_COVERS + " covers");
    build();
    layout();
    window.addEventListener("resize", layout);
    // A key on the TV page with the GamePad on its own page is a controller on the TV, so the tab bar comes back.
    document.addEventListener("keydown", function () {
        if (app.getAttribute("data-pad") == "1" && app.getAttribute("data-layout") == "tv")
            app.setAttribute("data-remote", "1");
    }, true);
    // A finger down on a control, tab or row dims and shrinks it on the GamePad.
    if (window.Pressed)
        window.Pressed.install("[data-act]:not(#bar)", function () { return app.getAttribute("data-layout") === "gamepad"; },
            function (el) { return el.classList.contains("row-main") && el.parentNode.classList.contains("row") ? el.parentNode : el; });
    listenLib();
    listenBar();
    app.addEventListener("click", function (e) {
        var el = find(e.target);
        if (el && el.id == "bar") {
            // A tap that came with no pointer events. A key's own click has no position.
            if (snapshot && nowMs() - seekPointerAt > 700 && e.clientX > 0 && e.clientY > 0 && seekable() && seekPendingTo < 0)
                seekTo(seekFromX(e.clientX), "tap");
            return;
        }
        if (el && el.id == "vid-bar") {
            if (snapshot && e.clientX > 0 && e.clientY > 0 && seekable() && seekPendingTo < 0)
                seekTo(seekFromX(e.clientX, el), "video tap");
            return;
        }
        if (el && snapshot)
            act(el);
    });
    // Touch, the Wii Remote pointer and the sticks all end up as these.
    // A tap on the bare picture shows the controls, and hides them again when they were up and it plays, the
    // way the stock player's does. A tap on a control is that control's.
    var vidView = $("v-video"), vidEvents = ["pointerdown", "pointermove", "mousemove", "touchstart", "mousedown", "click"];
    var vidTapShown = null, vidMovedFromIdle = false;
    function bareVideo(el) {
        for (; el && el != $("vid-body"); el = el.parentNode)
            if (el.tagName == "BUTTON" || el.id == "menu" || el.id == "confirm")
                return false;
        return !!el;
    }
    // A pointer that moves onto the picture wakes the controls, so a click right after it shows nothing new to hide.
    function vidPointer(e) {
        if (e.type == "pointermove" || e.type == "mousemove") {
            if (vidIdle)
                vidMovedFromIdle = true;
        } else if (vidTapShown === null) {
            vidTapShown = !vidIdle && !vidMovedFromIdle;
            setTimeout(function () { vidTapShown = null; }, 1000);
        }
        if (e.type == "click") {
            var hide = vidTapShown && bareVideo(e.target) && renderState.playing && !menuOpen && !confirmOpen;
            vidTapShown = null;
            vidMovedFromIdle = false;
            if (hide) {
                clearTimeout(vidIdleTimer);
                vidSleep();
                return;
            }
        }
        vidWake();
    }
    for (var ve = 0; ve < vidEvents.length; ve++)
        vidView.addEventListener(vidEvents[ve], vidPointer, true);
    document.addEventListener("keydown", function (e) {
        if (view != "video")
            return;
        var wasIdle = vidIdle;
        vidWake();
        if (wasIdle && e.key == "Enter") {
            e.preventDefault();
            e.stopPropagation();
        }
    }, true);
    document.addEventListener("keydown", function (e) {
        var key = e.key, field = e.target && e.target.tagName == "INPUT";
        // The status box takes no key, back included, and a held key doesn't press Yes.
        if (shareState == "wait" || (shareState && e.repeat)) {
            e.preventDefault();
            return;
        }
        // In the search field Left, Right and Backspace edit the text, and Enter searches.
        if (field && (key == "ArrowLeft" || key == "ArrowRight" || key == "Backspace" || key == "Delete" || key == "Home" || key == "End"))
            return;
        if (field && key == "Enter") {
            e.preventDefault();
            searchNow();
            return;
        }
        var code = e.keyCode, side = key == "ArrowLeft" || key == "ArrowRight";
        if (screen == "main" && !confirmOpen && !menuOpen && !shareState && !field) {
            // ZL and ZR, X and Y: the console's own keys for them.
            if (key == "MediaRewind" || code == 412 || key == "MediaFastForward" || code == 417) {
                e.preventDefault();
                seekBy(key == "MediaRewind" || code == 412 ? -SEEK_JUMP_MS : SEEK_JUMP_MS, "zl/zr");
                return;
            }
            if ((key == "ColorF0Red" || code == 403) && shownTrack()) {
                e.preventDefault();
                like(shownTrack().id);
                return;
            }
            if (key == "ColorF1Green" || code == 404) {
                e.preventDefault();
                goTab("search", function () { });
                return;
            }
            // Left and Right on the bar move the position; with nothing focused on now playing they skip.
            if (side && (document.activeElement == $("bar") || document.activeElement == $("vid-bar"))) {
                e.preventDefault();
                seekBy(key == "ArrowLeft" ? -SEEK_STEP_MS : SEEK_STEP_MS, "key");
                return;
            }
            if (side && view == "now" && mode != "carousel" && (!document.activeElement || document.activeElement == document.body)) {
                e.preventDefault();
                key == "ArrowLeft" ? connect.previous() : connect.next();
                return;
            }
        }
        if (key == "Enter" && !field) {
            // A on the GamePad: press what the D-pad focused.
            var pressed = find(document.activeElement);
            if (pressed && snapshot) {
                e.preventDefault();
                act(pressed);
            }
        } else if (key == "ArrowUp" || key == "ArrowDown" || key == "ArrowLeft" || key == "ArrowRight") {
            e.preventDefault();
            if (screen == "main" || screen == "reconnect" || screen == "error" || screen == "pairing")
                move(key);
        } else if (key == "Escape" || key == "Backspace") {
            e.preventDefault();
            back();
        } else if ((key == "PageDown" || key == "PageUp") && screen == "main" && !shareState) {
            e.preventDefault();
            pageScroll(key == "PageDown" ? 1 : -1);
        }
    });

    // A command that was taken and failed later: one line in the banner, and what it left waiting goes.
    // Likes still out, by uri: the heart the app last confirmed and how many are out.
    var pendingLikes = {};
    var lastLikeId = null;
    var FAILED_TEXT = { "not-playable": "That can't be played here", "no-device": "That device isn't available",
        offline: "Not connected to Spotify right now", unknown: "That didn't work",
        "not-saved": "Couldn't save that to the SD card. It lasts until the app closes." };
    function onCommandFailed(d) {
        var reason = has(FAILED_TEXT, d.reason) ? d.reason : "unknown";
        console.log("page: " + String(d.command).replace(/[^A-Za-z]/g, "") + " failed, " + reason);
        if (d.command == "seek")
            seekClear("it failed");
        if (d.command == "playContext")
            clearShuffle();
        if (d.command == "transfer")
            clearTransfer();
        if (d.command == "like") {
            var uri = typeof d.uri == "string" ? d.uri : lastLikeId;
            if (uri)
                settleLike(uri, false);
        }
        banner(FAILED_TEXT[reason], true);
    }

    connect.onevent = function (type, detail) {
        if (!snapshot)
            return;
        detail = noEmoji(detail);
        if (type == "commandFailed") {
            onCommandFailed(detail || {});
            return;
        }
        if (type == "catalog") {
            onCatalog(detail);
            return;
        }
        if (type == "likeDone") {
            if (detail && typeof detail.uri == "string")
                settleLike(detail.uri, true, !!detail.liked);
            return;
        }
        if (type == "lyrics") {
            onLyrics(detail);
            return;
        }
        if (type == "lyricsState") {
            onLyricsState(detail);
            return;
        }
        if (type == "videoState") {
            onVideoState(detail);
            return;
        }
        if (type == "videoStream") {
            onVideoStream(detail);
            return;
        }
        if (type == "state") {
            if (snapshot.state != "paused" && detail.state == "paused")
                pausedAt = nowMs();
            snapshot.state = detail.state;
            confirmTransfer();
        }
        else if (type == "pairing") snapshot.pairingText = detail.text;
        else if (type == "track") {
            snapshot.track = detail.track;
            if (pendingShuffle && detail.track) {
                clearShuffle();
                if (!callBridge("shuffle", true))
                    banner("Couldn't start shuffle. Try again.", true);
            }
        }
        else if (type == "position") {
            var settled = seekPendingTo < 0;
            if (!seekLanded(detail.positionMs))
                return;
            snapshot.positionMs = detail.positionMs;
            var jump = false;
            if (typeof detail.serial == "number") {
                jump = detail.serial != positionSerial;
                positionSerial = detail.serial;
            }
            if (settled && posRunning && !jump) {
                // How far the page's own clock had run from the player's, positive when it was ahead.
                var drift = Math.round(correctPosition(detail.positionMs));
                lyricCount.events++;
                if (Math.abs(drift) > Math.abs(lyricCount.drift))
                    lyricCount.drift = drift;
                if (Math.abs(drift) >= 250)
                    console.log("page: position event " + detail.positionMs + " ms, the page clock was " + drift + " ms off");
                renderPosition(positionNow(), detail.durationMs);
                return;
            }
            takePosition(detail.positionMs);
            renderPosition(detail.positionMs, detail.durationMs, jump);
            return;
        }
        else if (type == "queue") {
            snapshot.queue = detail.queue;
            queueRev++;
            if (typeof detail.at == "number")
                snapshot.queueAt = detail.at;
        }
        else if (type == "elsewhere") { snapshot.elsewhere = detail.elsewhere; confirmTransfer(); }
        else if (type == "sleep") { snapshot.sleep = detail.sleep; takeSleep(detail.sleep); }
        else if (type == "pairingCode") snapshot.pairingCode = detail.pairingCode;
        else if (type == "settings") { snapshot.settings = detail.settings; takeLyricLead(detail.settings); restartLyrics(detail.settings); }
        else if (type == "account") { snapshot.account = detail.account; snapshot.loginSaveFailed = !!detail.loginSaveFailed; takeAccount(detail.account); takeLoginSave(snapshot.loginSaveFailed); }
        else if (type == "mode") { snapshot.shuffle = detail.shuffle; snapshot.repeat = detail.repeat; }
        else if (type == "error") { snapshot.error = detail.error; takeRetry(detail.error ? detail.retryInMs || 0 : 0); }
        else if (type == "devices") snapshot.devices = detail.devices;
        else if (type == "liked") { snapshot.liked = detail.liked; takeLiked(detail.liked); refreshHearts(); }
        render();
        maybeFired();
    };

    snapshot = noEmoji(connect.snapshot);
    // A page that loads under the reconnect chip takes what's playing from playback.
    if (snapshot.playback && snapshot.playback != "reconnecting" && snapshot.playback != "connecting")
        playbackState = snapshot.playback;
    takeAccount(snapshot.account || "");
    takeLyricLead(snapshot.settings);
    sendSettings();
    takePosition(snapshot.positionMs);
    takeLiked(snapshot.liked);
    takeSleep(snapshot.sleep);
    takeRetry(snapshot.error ? snapshot.retryInMs || 0 : 0);
    render();
    setTint(null);
    takeLoginSave(!!snapshot.loginSaveFailed);
})();
