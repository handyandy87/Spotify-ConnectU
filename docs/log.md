# Files, sign-in and log

Everything lives in `sd:/wiiu/spotifyconnectu/`, and the app doesn't write anywhere else on the
card.

| File | What it is | Safe to share |
|---|---|---|
| `log.txt`, `log.prev.txt` | This run's log and the one before it | Yes, but read it first |
| `env.txt` | Switches you set (see [settings](settings.md)) | Yes, but remove anything private, like a proxy password |
| `settings.txt` | Quality, loudness, lyrics, and Display Mode from the Settings tab | Yes |
| `device-id.txt`, `devices.txt` | The ID Spotify knows this Wii U by, and your devices' names | Better not |
| `wiimote-calibration.txt` | Calibration for the Wii Remote pointer | Yes |
| `credentials.bin` | Your saved Spotify sign-in | **Never** |
| `data/` | Caches, cookies, and web storage | **Never** |

A `.new` file is left behind when a power cut interrupts a save. The app finishes it or cleans it up
at the next start. Treat `credentials.bin.new` the same as `credentials.bin`.

## Your sign-in

When a phone pairs, Spotify gives the app a reusable sign-in. The app saves it in `credentials.bin`
with your account's user name, so the next start needs no phone. It isn't encrypted, so anyone with
the card can use it just like a saved password.

- **Forget** in Settings overwrites the file with zeros, deletes it, and goes back to pairing.
  Logging the Wii U out from Spotify on your phone does the same. To do it by hand, close the app
  and delete `credentials.bin` and any `credentials.bin.new`.
- `CONNECT_PERSISTENT_LOGIN=0` keeps the app from saving your sign-in and deletes one that's already
  there, so you pair again each start.
- If Spotify stops accepting it, such as after a password change, the app deletes it and asks you to
  pair again.
- The short-lived token Connect uses stays in memory and never goes to the card or the log.

## Reset

Close the app and delete `data/`. The app creates it again at the next start. You lose your last
searches and the Sounds setting, while staying signed in. To put the rest of the Settings tab back
to its defaults, delete `settings.txt` too.

## Reporting a problem

Send `log.txt` from the run that went wrong, plus `log.prev.txt` if you've opened the app again
since then, and `env.txt` if you made one. Read through them first. Say what you did and which
version you have, and never zip the whole folder.

Set `LOG_LEVEL=info` first if you can make the problem happen again. The default log only records
warnings and errors.

## Reading the log

Each line looks like `[12.345] W slow card: 450 ms`: the seconds since the start, followed by E, W,
I, or D for error, warning, info, or debug.

| Name | Default | What it does |
|---|---|---|
| `LOG_LEVEL` | warning | `error`, `warning`, `info`, or `debug`. Debug also turns on the keyboard, memory, image, and GC traces |
| `CONNECT_LOG` | info | Filters the app's own lines on top of `LOG_LEVEL`: `off`, `error`, `info`, or `debug`. App debug lines need both `CONNECT_LOG=debug` and `LOG_LEVEL=debug` |
| `LOG_MAX_KB` | 1024 | Maximum KiB a run may write. `LOG_MAX_KB=0` removes the limit. Crash traces are always written |
| `LOG_SD_SPACE` | 0 | Setting this to 1 logs the card's free space after 60 s, at info |
| `CONSOLE_LOG` | 1 | `CONSOLE_LOG=2` puts the page's own lines in `log.txt` too, with `LOG_LEVEL=info` |
| `KEYBOARD_TRACE` | on at debug | `KEYBOARD_TRACE=0` or `KEYBOARD_TRACE=1` overrides it |
| `CRASH_CONTEXT` | 1 | `CRASH_CONTEXT=0` leaves a crash to the system |
| `HEARTBEAT` | 1 | `HEARTBEAT=0` turns the stall watchdog off |
| `HEARTBEAT_MAIN_STALL_MS`, `HEARTBEAT_ENGINE_STALL_MS` | 3000, 10000 | How long a loop stops before the app logs a `watchdog` record |

- A crash puts its call stack at the end of `log.txt`.
- Lines from `env.txt` are logged with secrets removed, and any name nothing reads gets a warning
  with the nearest real one.
- At info, each GamePad drag logs a `gestures: drag of` line with its distance, speed, and how long
  the loop took.
- With `CONSOLE_LOG=2`, the page logs when a lyric comes due and when its clock is 250 ms or more
  off from the player's.

The engine's `docs/sdk/logging.md` has the rest.
