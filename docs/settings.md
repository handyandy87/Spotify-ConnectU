# Settings

## The Settings tab

| Row | What it does | Applies |
|---|---|---|
| Quality | Picks 96, 160, or 320 kbit/s | Next track |
| Loudness | Plays every track at about the same volume | Next track |
| Lyrics | Shows lyrics | At once |
| Display Mode | Mirrored shows the TV's picture on the GamePad. GamePad Optimized gives the GamePad its own page | Next start |
| Sounds | Plays the Wii U browser's tap sounds, kept quiet while music plays | At once |
| Sleep timer | Sets or clears the sleep timer | At once |
| Devices | Lists the devices on your account | |
| Miiverse community | Opens the community when a Miiverse revival is set up | |
| Account | Forget signs you out after asking first | |

If the next track is already loaded, it keeps the old quality and loudness settings. Quality is what
the app asks for, so a track without that bitrate plays in the nearest one Spotify has.

Any row set by `env.txt` shows its value here and can't be changed in the app.

## env.txt

You don't need this file. To create one, put `env.txt` in `sd:/wiiu/spotifyconnectu/` with one
NAME=value per line. A # starts a comment, either at the start of a line or after a space, and any
value the app doesn't accept does nothing.

### Playback and lyrics

| Name | Default | What it does |
|---|---|---|
| `CONNECT_BITRATE` | 160 | Sets audio quality to 96, 160, or 320 kbit/s |
| `CONNECT_NORMALIZE` | 1 | Setting 0 plays tracks without loudness gain |
| `CONNECT_MEMORY_BUFFER_SECONDS` | 30 | Seconds of audio kept in memory, 5 to 60 |
| `CONNECT_START_LEAD_MS` | 1000 | 200 to 10000. How much of a track is fetched before it starts; raise it if tracks stutter at the start |
| `CONNECT_LYRICS` | 1 | Setting 0 stops the app from asking for lyrics |
| `LYRIC_LEAD_MS` | 500 | 0 to 5000. Raise it if lyrics run behind the music, or lower it if they run ahead |

### Sign-in and network

| Name | Default | What it does |
|---|---|---|
| `CONNECT_PERSISTENT_LOGIN` | 1 | Setting 0 stops keeping your sign-in on the SD card |
| `CONNECT_PAIR_CODE` | 1 | Setting 0 removes the code from the pairing screen |
| `CONNECT_MDNS_JOIN_OWN` | 1 | Try 0 if your phone takes a minute or two to list the Wii U |
| `CONNECT_SERVER_TIME` | 1 | Follows Spotify's clock since the console's can drift. Setting 0 uses the console's |

### Screen, sound and sticks

| Name | Default | What it does |
|---|---|---|
| `CONNECT_GAMEPAD_PAGE` | 0 | Controls the Display Mode row: 1 is GamePad Optimized, 0 is Mirrored. Setting 1 runs the page twice, costing extra memory and time |
| `CONNECT_UI_SCALE` | 1 | 1.00 to 1.25. Draws the page bigger |
| `CONNECT_LAYOUT` | auto | `tv`, `gamepad`, or `auto`. Picks the page's layout. Ignored while `CONNECT_GAMEPAD_PAGE` is on |
| `CONNECT_KEEP_SETTINGS` | 1 | Setting 0 stops saving the Settings tab to `settings.txt` |
| `UI_SOUNDS` | 0 | Setting 1 turns tap sounds on for good |
| `UI_SOUNDS_VOLUME` | 100 | Tap sound volume, 0 to 100 |
| `HOMEBREW_COMMUNITY` | 1 | `HOMEBREW_COMMUNITY=0` removes Miiverse from the app |
| `IDLE` | 1 | `IDLE=0` turns the screensaver off |
| `IDLE_SCREENSAVER_SECONDS` | 900 | 5 to 86400. How long to wait before it starts |
| `IDLE_SCREENSAVER_MOVE_SECONDS` | 30 | How often the card moves |
| `IDLE_PHONE_COMMANDS_WAKE` | 0 | `IDLE_PHONE_COMMANDS_WAKE=1` lets commands from your phone wake the screen |
| `WIIMOTE` | 1 | `WIIMOTE=0` ignores Wii Remotes |
| `WIIMOTE_CALIBRATION` | 1 | `WIIMOTE_CALIBRATION=0` ignores the saved calibration and disables the button combo |
| `WIIMOTE_RUMBLE` | 1 | `WIIMOTE_RUMBLE=0` turns off the buzz |
| `GAMEPAD_STICKS` | 1 | Setting 0 stops the sticks from scrolling |
| `GAMEPAD_TAP_SLOP` | 13 | 1 to 60 px before a touch counts as a drag. Try 20 if taps turn into drags |

### Development

| Name | Default | What it does |
|---|---|---|
| `CONNECT_FAKE_PHONE` | 0 | Setting 1 runs a fake player with made-up tracks and no network |
| `CONNECT_PLAYER` | 1 | Setting 0 plays nothing and only counts the time |
| `CONNECT_DEALER` | 1 | Setting 0 stops after sign-in, so the Wii U won't appear in your account's device list |
| `CONNECT_WEBAPI` | 0 | Setting 1 turns on parts of the library that need Spotify's Web API, which refuses this app |
| `CONNECT_CATALOG_THREAD` | 1 | Setting 0 runs browse and search on the network thread |
| `CONNECT_UPDATE_CONTEXT` | 1 | Setting 0 ignores edits your phone makes to the playing playlist |
| `CONNECT_GZIP_PUSHES` | 1 | Setting 0 asks Spotify for uncompressed updates |
| `CONNECT_AP_PLATFORM` | 8 | 0 to 40. The platform number reported at sign-in (8 is Linux on x86-64) |
| `CONNECT_DNS_BOUND` | 1 | `CONNECT_DNS_BOUND=0` removes the time limit on name lookups |
| `CONNECT_FLING` | 1 | Setting 0 drops the move that takes a drag past the slop |
| `CONNECT_AUDIO_TRACE` | 0 | Setting 1 logs audio levels, clipping, and underruns once a second, with no samples |
| `CONNECT_VIDEO` | 0 | Setting 1 looks for the song's music video. The app has no stream for one yet, so it only writes log lines |
| `CONNECT_VIDEO_FULLSCREEN` | 1 | With `CONNECT_VIDEO=1`, setting 0 opens a video in the window |
| `CONNECT_VIDEO_TYPES` | 0 | Setting 1 tells Spotify the app accepts video to see what a phone sends, though it can't play it |
| `CONNECT_VIDEO_SHAPE` | 0 | Setting 1 logs the field layout of what Spotify sends about videos: names, counts, and lengths, plus the first four characters of a track's video id |
| `BISCOTTI_IDLE_SKIP` | 0 | Setting 1 lets a still page skip painting and sleep up to 100 ms |
| `BISCOTTI_APP_SAVE_MS` | 250 | 0 to 1000. How long HOME waits for cookies and web storage to save |
| `STORAGE_BUDGET_MB` | 64 | 0 to 2047. MiB of the page's databases and caches kept between runs (0 for no limit) |

The log's switches are in [log.md](log.md). The engine's own switches work here too, such as
`WEBKIT_CONNECT=0`, which keeps `window.wiiu.connect` off the page. They're listed in the engine's
`docs/sdk/env-switches.md`, while the rest of the touch and stick tuning (`GAMEPAD_KEYS`,
`GAMEPAD_TIGHT`, the `GAMEPAD_FILTER` and `GAMEPAD_STICK` families, and so on) is in its
`docs/display.md` and `docs/web.md`.
