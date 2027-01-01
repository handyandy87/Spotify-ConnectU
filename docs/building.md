# Building Spotify ConnectU

You'll need devkitPPC, wut, and what the engine's README lists. The engine lives in the folder named
by `BISCOTTI` in the Makefile, which is the `biscotti/` git submodule in a clone of this repo.

```
git submodule update --init
make
```

Copy `SpotifyConnectU.wuhb` to `sd:/wiiu/apps/`.

| Command | What it does |
|---|---|
| `make` | Builds the engine with the baseline JIT and DFG, then the wuhb |
| `make app` | Builds the wuhb alone, using the engine as it stands |
| `make JSC_DFG=0 JSC_JIT=1` | Builds with the baseline JIT only, into `build-jit/` |
| `make JSC_DFG=0` | Builds with no JIT, into `build-nojit/` |
| `make -j8 connect-test` | Runs the C++ tests on a Mac |
| `make web-test` | Runs the fake bridge's checks (needs node) |
| `make page-test` | Runs the page in a headless WebKit. Needs node and `PLAYWRIGHT_DIR` (see `test/web/run.sh`) |
| `make branding-test` | Checks the committed icon and boot pictures against their sources (needs python3 with Pillow) |
| `make syntax` | Compiles the console files with devkitPPC without linking |

The four test targets need no engine build and no toolchain.

## Tests

Nothing in the tests talks to Spotify. `connect-test` runs the shared core against fakes: a clock,
sockets, an access point, a dealer, a spclient, and a CDN. It covers the state machine, `env.txt`,
storage, pairing, sign-in, Connect, the player, the catalog, and lyrics. The parsers are fuzzed, and
`FUZZ_ROUNDS` sets how much in the mDNS and catalog tests.

`page-test` covers the screens, wording, D-pad, both layouts, lyrics timing, paint cost, and the CSS
the page is allowed to use. Because it's sensitive to timing, run it on a quiet machine.

`test/zeroconf-vectors.py` remakes the pairing vectors (needs pycryptodome) and `test/make-tone.py`
remakes `tone.ogg`. You only need them when changing what's in `test/vectors/`.

## The page

`data/web/` holds the app's page. It's a single page with two layouts, TV at 1280x720 and GamePad at
854x480, picked by width. `?view=tv` or `?view=gamepad` forces one.

To work on the page on a Mac, open `data/web/dev.html` in a browser. It loads `fake-bridge.js` ahead
of the page to stand in for `window.wiiu.connect` with made-up tracks. `?auto=0` holds the made-up
delays, `?scenario=<name>` starts in a chosen state, and `?panel=0` hides the strip at the bottom.
The comment at the top of `fake-bridge.js` has the rest. Neither file is packed into the app.

A few limits keep the page light on the console:

- A list keeps 60 row nodes and 1,000 rows of data.
- A shelf shows 50 tiles.
- 4 pictures load at once, while 96 thumbnails and 24 covers stay loaded.

The font is Figtree, under the SIL Open Font License in `data/web/fonts/`.

## Names and pictures

`src/AppName.h` defines the app's name, title, folder, and the device name phones list. The
Makefile's `TARGET` and `TITLE` have to match it. `branding/make_branding.py` makes the Menu icon
and boot screens from `assets/`.

## Source layout

| Path | What's in it |
|---|---|
| `src/main.cpp`, `src/EngineThread.*` | The main thread, plus the engine thread running the page and controllers |
| `src/Config.*`, `src/State.*`, `src/Storage.h` | `env.txt`, the state machine, and the app's folder on the card |
| `src/SessionDriver.*`, `src/FakeDriver.*` | The driver behind `window.wiiu.connect` and the fake one |
| `src/Pairing.*` | Zeroconf pairing: `HttpServer`, `MdnsResponder`, `PairingBlob`, and the crypto |
| `src/ApSession.*`, `src/CredentialStore.*` | Access point sign-in and `credentials.bin` |
| `src/ConnectDevice.*` | Connect: `Login5`, `Dealer`, `WebSocket`, and `Spclient` |
| `src/Catalog.*`, `src/Lyrics.*` | Library, browse, search, and lyrics |
| `src/AudioPlayer.*` | The player: `TrackFiles`, `AudioKey`, `AudioDecrypt`, and `VorbisStream` |
| `src/console/`, `src/fake/` | The console side of each interface and the tests' side |
| `vendor/stb_vorbis/` | The Ogg Vorbis decoder, as published |
| `data/web/` | The page |
| `test/`, `test/web/` | The C++ tests and page tests |

`DESIGN.md` covers the threads, the protocol, and how the parts talk to each other.
