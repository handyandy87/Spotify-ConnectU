# Spotify ConnectU

Spotify ConnectU makes the Wii U show up as a speaker in Spotify's device list, so you can pick it on your phone and play to the TV and the GamePad. It needs Spotify Premium, as every Connect device does.

This is the pairing, the sign-in, Spotify Connect itself and the player: a phone can pick the Wii U and
play to it, and play, pause, seek, skip, shuffle, repeat and the queue all work and show on the phone and
the page. All of it is tested on a Mac against fakes, and `pairingtest`, `aptest`, `dealertest` and
`playertest` run it alone on the console. With `CONNECT_FAKE_PHONE=1` a fake player walks through the
states and "plays" three made-up tracks, so the page can be built on a Mac. None of the Connect part or
the player has run on a console yet, so whether Spotify hands this client the audio at all is unknown.

`src/AppName.h` holds the app's name, its title and the device name in one place. The device name phones list is "Nintendo Wii U". It is fixed, and the
page reads it from the snapshot so the pairing steps and the Devices list always say what phones see.
An env.txt that still has a device name line from before is read like any line the app doesn't know,
so the line does nothing.

## What it does

- Shows "Open Spotify on your phone and choose Nintendo Wii U" until a phone connects, then the track, the
  queue and the controls, on the TV at 1280x720 and the same picture on the GamePad.
- The Wii U keyboard on the GamePad for any text box on the page.
- When the page doesn't load, a screen says why with Try again and Leave buttons: tap one, or press A to try again. B does nothing there.
- Signs in to Spotify with what the phone hands over, and stays signed in. The next start signs in from
  `credentials.bin` with no phone.
- Shows up on phones on the same network a few seconds after it starts, and keeps announcing itself while
  nothing is signed in. After a network change it announces its new address.
- Shows up in the device list of every phone and computer on your account once it's signed in, and takes
  their commands: play, pause, seek, next, previous, shuffle, repeat, a track from the list and adding to
  the queue. The page shows the track, the queue and the other devices on your account.
- The heart puts the track in your Liked Songs, or takes it out. It asks Spotify again whenever a song becomes the current one, so it shows the song's real state. Albums, artists and podcasts have
  one too.
- Your Music lists your Liked Songs, saved albums, followed artists, saved podcasts and what you
  last played on the Wii U. Playlists lists yours, in your folders. Browse shows your playlists,
  albums and artists and a radio from the playing track. Search finds tracks as you type, with the
  albums and artists they're on, and keeps your last searches on the console.
- The first picture on both screens is the app's boot picture, drawn as soon as the screen starts.
- Library pages start a little below the tabs, and a scroll bar shows while a list scrolls.
- Artist, album, playlist and podcast pages. Picking a track or pressing Play starts it on the Wii U,
  and any track can go in the queue.
- New releases, genres, Spotify's home feed, and playlists and podcasts in search need Spotify's Web
  API, which takes a registered app this one doesn't have. They're in the code but off, and the page
  doesn't show them. `CONNECT_WEBAPI=1` turns them back on for development.
- The Queue tab shows what you queued, then what comes next from the album or playlist, with art.
  Any entry can be removed, moved up or down, or played now, a track from anywhere can play next, and
  Clear empties what you queued. Edits go to Spotify, so the phone's queue shows them too.
- Devices is a row in Settings (its button says View), and the Listening on chip on the TV opens it too. It lists every device on your
  account with its type and which one is playing. Pick one to move playback there, or pick the Wii U to bring it back, even when the Wii U has no track of its own. A device keeps the last real name it was listed with, so a row doesn't turn into an id. Now playing says which device has it. The
  Wii U shows no volume for any device and never changes one.
- Podcast and audiobook episodes play through the same player, with the show, the cover and the show
  notes. An episode starts where your account says you left off, and the Wii U saves where you are
  every minute and when you pause or move on. Playback speed isn't there: the Wii U's audio has no
  way to change speed without changing pitch. An episode only offered in a format other than Ogg
  Vorbis can't play.
- A sleep timer of 15, 30, 45 or 60 minutes, or to the end of the track, pauses playback and shows on
  the phone too. The phone can set it as well. It is a row in Settings on both screens, and the TV also
  has a Sleep timer chip under the track.
- When no phone on your network can see the Wii U, the pairing screen can show a code to type at
  spotify.com/pair, with the address and a QR code to scan. `CONNECT_PAIR_CODE=0` turns it off.
- Has no volume of its own. The TV or the GamePad sets it, and the phone's volume slider does nothing.
- Plays the track in Ogg Vorbis at `CONNECT_BITRATE`, with no gap between tracks, at the loudness each
  track's file asks for unless `CONNECT_NORMALIZE=0`.
- Skips a track Spotify won't hand over and shows "This track can't be played here". After ten in a row
  it stops and waits for you to press play. A rule it can't check, like a country before the sign-in has
  said which, doesn't stop a track, and the first track after a sign-in waits up to 5 s for the country.
- When the connection to Spotify drops while a track is loaded, the page stays where it is with a small
  "Reconnecting" chip and the app signs in again by itself. Your phone still finds the Wii U and its
  buttons still work while it does. You only see the reconnect screen after a minute with no
  connection, and the pairing screen only if Spotify stops taking the sign-in.
- Pauses when you press HOME and plays again when you come back.
- Keeps nothing of the music on the SD card, ever. Audio is held in memory, ahead of the speakers, and
  that's all. There is no audio cache. `CONNECT_MEMORY_BUFFER_SECONDS` says how much.
- Shows the playing song's lyrics when Spotify has them: synced ones follow the song, line by line,
  and the rest show as plain text you can scroll. Open them with Lyrics, over the elapsed time on now
  playing. Songs with none, and instrumentals, just say "No lyrics for this song". The lyric clock can run ahead of the track to cover the speakers' delay: `?lyricLead=` and a number of milliseconds (up to 5000) on the page's address sets it, and 500 is the default. The log says when a lyric line comes due, and when the page's clock is 250 ms or more off the player's position.
- With `CONNECT_VIDEO=1` it looks for a music video on the playing song. A song whose video the app can
  play gets a Switch to video button (a pill under the track info on the TV, a pill above the artist on the GamePad), and the video shows muted over the app's own audio,
  kept at the song's position. Press B to go back. It's off by default, because the app has no way yet
  to turn a song's video into a stream: until it does, a song with a video only shows up in the log
  as `video: ... has no stream here`, and no button appears.
  Controls sit over the picture: a seek bar with the time played and left, then previous, play or pause
  and next centered under it, and a Switch to audio chip at the far right. When a video offers more than
  one quality, a chip beside it shows the current one and opens a list of the choices and Auto. Any
  touch, key or pointer move shows the controls, and they fade after 3 seconds while it plays and stay up
  while paused or while the list is open. Pause pauses the music too.
  The video opens full screen, both when you tap Switch to video and when a video starts on its own (a transfer
  to the Wii U, or the phone starting a song with a video here): the picture takes the whole screen and the
  controls and a strip with the art, title, artist and album lay over it, in the screen's safe area. A tap on the
  picture shows them, and another hides them while it plays. The icon at the top right leaves full
  screen, and B does too; B again goes back to now playing. Leaving the video for a song keeps it from opening
  by itself on that song again. With `CONNECT_VIDEO_FULLSCREEN=0` it opens in the window instead, with a Full
  screen icon at the right end of the title.
- The album art is just a picture. There's no bigger art view.
- Scrobbling isn't there.

| Button | What it does |
|---|---|
| A | Presses the control the D-pad focused. On the progress bar it does nothing; tap or drag the bar, or use Left and Right |
| B | Goes back one level. On a page opened from the title, artist or album it goes back to now playing. It does nothing on the reconnect and error screens |
| D-pad | Moves the focus. Left and Right on the progress bar move 5 seconds back or on |
| Plus | Plays or pauses, on every screen |
| L / R | Previous / next track, on every screen |
| ZL / ZR | 15 seconds back / on, on every screen while this console is playing |
| X | Likes the playing song, or takes the like back, on every screen |
| Y | Opens Search |
| Sticks | Scroll the page |
| Touch | Taps what's under your finger, drags a list to scroll it and flicks it to glide, and drags along the progress bar to seek |

The progress bar, ZL and ZR work for songs and episodes alike. They do nothing while another device is
playing. Each press of ZL or ZR goes out at once and moves on from where the last one was
going, and the bar shows that until the player answers. The title, artist and album on now playing open the album's and the artist's page when
the song has them (an episode doesn't). Album, artist and playlist pages have Play and SHUFFLE PLAY. A podcast page has Play, which starts its
newest episode, and tapping an episode starts that one.

What works where:

| Feature | Status |
|---|---|
| Queue: remove, move, clear, play next, play now | Works on the Mac tests and the fake dealer, needs a console run against Spotify |
| Moving playback to and from another device | Needs a console run: connect-state's transfer answer is only seen live |
| Episodes and resume points | Needs a console run: EPISODE_V4 and the resume point service are only seen live |
| Episode playback speed | Not possible: no pitch-preserving rate change in the audio path |
| Episodes that aren't Ogg Vorbis | Not possible: only Ogg Vorbis decodes |
| Sleep timer | Works on the Mac tests, needs a console run to see the phone show it |
| Pairing code | Works on the Mac tests, needs a console run: the access point taking the code's token is unproven |
| Scrobbling | Not there |

HOME leaves the app. B goes back one level and never leaves.

## Building and installing

Build the app (see Build below) and copy `SpotifyConnectU.wuhb` to `sd:/wiiu/apps/`. It shows up on the
menu as Spotify ConnectU.

## Where files go

Everything is in `sd:/wiiu/spotifyconnectu/`:

- `env.txt`, the switches below.
- `log.txt`, the app's log.
- `credentials.bin`, the sign-in the phone handed over, when persistent login is on.
- `data/`, what the engine keeps between runs.

The app writes nowhere else on the card.

## Your sign-in

When a phone connects to the Wii U, Spotify gives the app a reusable sign-in. With persistent login on,
which is the default, the app keeps it in `credentials.bin` so the next start connects without the phone.
The file holds that sign-in and your account's user name, nothing else. It's the same kind of secret as a
saved password: whoever has the card can use it. The file is written in
one piece, so a power cut leaves the old file or the new one. It's created with the least access the file
system allows, which on the SD card's FAT is none, since FAT has no owners.

- A name lookup that the resolver never answers is given up on at the connect's timeout, so a dead
  resolver can't hold the thread that reads the access point. `CONNECT_DNS_BOUND=0` goes back to waiting on the lookup.
- `CONNECT_PERSISTENT_LOGIN=0` turns it off. The sign-in then lives in memory only, and you pair again
  after each start. A `credentials.bin` from before is deleted at the next start.
- The page's "Forget this account" button opens a panel that asks first. Forget there wipes it: the
  file is overwritten with zeros, removed, and the app goes back to waiting for a phone. Deleting the file by hand does the same.
- If Spotify stops taking the stored sign-in, say after a password change, the app tries it once more,
  then deletes it, says why and waits for the phone again.
- Logging the Wii U out from Spotify on your phone does the same as Forget, and the pairing screen
  says it was signed out from your phone.
- Connect also needs a short-lived token, which the app gets from the same sign-in and keeps in memory
  only. It's never written to the card or the log.

## Screensaver

After 15 minutes with no input, both screens go black with a card on them, moving to a new place about every 30 seconds with a short fade. The card is the album art, title, artist and album of what's playing, with the logo under it, or the logo on a dark tile when nothing is. A new track fades in where the card is. Music keeps playing, and a command from the phone doesn't wake it unless `IDLE_PHONE_COMMANDS_WAKE=1` is set. The card's text wraps to two lines and the card is half the screen wide. Any button, touch, stick, GamePad motion or Wii Remote press or move wakes it, and the press or touch that woke it goes no further. The screens dim and power down on the system's own timers. `IDLE=0` in `env.txt` turns it off, `IDLE_SCREENSAVER_SECONDS` sets the wait (5 to 86400) and `IDLE_SCREENSAVER_MOVE_SECONDS` the time between moves.

## Wii Remote and Pro Controller

Point a Wii Remote at the TV and a hand shows where it points, with its shadow on the GamePad. A
clicks what's under the hand, and holding A while you move the remote scrolls. Holding 1 and 2
together for half a second turns tilt scrolling on: tip the remote to scroll, and hold 1 and 2 again
for off. The remote buzzes softly when the hand goes over something you can press, but not while a
video is up.

Press the D-pad and the hand goes away and the D-pad moves the focus. A presses the control that's focused and B goes
back. Plus plays and pauses. With nothing focused on now playing, Left and Right on the D-pad skip to the
previous and next track, and 1 and 2 keep doing what they did. The Pro Controller and the Classic Controller work like the GamePad's
buttons.

To line the pointer up with your TV, hold - and + together on a Wii Remote for 3 seconds. A cross
shows near each corner of the picture in turn: point at its middle and press A. B cancels. A green
frame means it took, a red one that two points were too close. It's saved as
`wiimote-calibration.txt` in the app's folder on the SD and used from then on.

In `env.txt`, `WIIMOTE=0` leaves the remotes alone, `WIIMOTE_CALIBRATION=0` ignores the saved
calibration and turns the combo off, and `WIIMOTE_RUMBLE=0` stops the buzz. The remote's speaker
stays off.

## The log

The shared log defaults to warnings and errors (`LOG_LEVEL=warning`), with 1024 KiB per run for
ordinary lines (`LOG_MAX_KB=1024`). `LOG_LEVEL=info` or `debug` in `env.txt` raises that level;
`CONNECT_LOG` also filters the app's own lines, so app debug lines need `CONNECT_LOG=debug` too.
`LOG_MAX_KB=0` removes the byte cap. At the cap one notice is saved and further ordinary lines go
to the system log only. Crash and abort traces still append to `log.txt`, even past the cap.

Keyboard, memory, memory breakdown, image and GC traces default off. `LOG_LEVEL=debug` turns
their defaults on; individual switches take precedence, including `KEYBOARD_TRACE=0` at debug
and `KEYBOARD_TRACE=1` at warning (its info lines stay out of `log.txt`). See the engine's
`docs/sdk/logging.md` for the trace defaults.

Before reading saved state at launch, the app recovers `credentials.bin.new`,
`settings.txt.new`, `device-id.txt.new`, `devices.txt.new`, `wiimote-calibration.txt.new` and
`compat.log.new` by exact name. A lone replacement is promoted, or kept if promotion fails;
cleanup only removes a replacement whose canonical file exists. Replacement-only bytes are
retained for their owner's content validation, including garbage. Other files stay.
One line counts removals, at warning when nonzero so repeated interrupted
writes appear in tester logs, otherwise at info.

`sd:/wiiu/spotifyconnectu/log.txt` has a stamp and a level letter in front of every line, like `[12.345] I
load: ...`. The number is seconds and milliseconds since the app started, and the letter is I for a
note, W for a warning and E for an error. The first lines say what the console's uptime and local time
were at zero, so a line can be matched to the system log, and whether the card took a write.
`LOG_SD_SPACE=1` adds the free space after 60 s. Writes to the card that fail are counted with the
error number, and a save that fails is tried once more. The run before this one is kept as
`log.prev.txt`. If the app aborts or
crashes, the call stack goes at the end of `log.txt`, and the screen says the app crashed and where
the log is (`CRASH_CONTEXT=0` leaves a crash to the system). If the main loop stops for 3 s or the
engine's for 10 s, a `watchdog` record with every thread's state goes in `log.txt` within the byte cap
(`HEARTBEAT_MAIN_STALL_MS` and `HEARTBEAT_ENGINE_STALL_MS` change those, `HEARTBEAT=0` turns it off).
If the page runs out of memory, the page loads again. The `env.txt` lines are logged one by one at
warning with the default level, with secrets redacted, then
`env: N lines, M unknown, K equal to the default`. A name nothing reads shows up as a warning with the
nearest name that is read, so a typo is easy to see. A line over 1023 bytes is skipped.

With `LOG_LEVEL=info` or `debug`, each drag on the GamePad gets one `gestures: drag of` line once it
and its glide are over: how far
the finger went and how long it took, the lift speed in px a frame, whether it glided, how many of its
scrolls moved a list, the biggest single step, and how long the loop passes took while it ran.

## If something is wrong

Spotify ConnectU needs Aroma, the app copied to `sd:/wiiu/apps/`, and a network connection, on the same network as the phone that casts to it. The first start writes
about 25 MB of fonts into `sd:/wiiu/spotifyconnectu/data/`, so it takes longer than the ones after it.

- **Reset.** Close the app, then delete `sd:/wiiu/spotifyconnectu/data/`. It holds caches, cookies and fonts, and
  the app makes it again on the next start. To forget the Spotify account, use the page's Forget this account button, or delete `credentials.bin`. To reset everything else, delete `data/`.
- **What to send.** `sd:/wiiu/spotifyconnectu/log.txt` from the run that went wrong, `log.prev.txt` next to it
  if you started the app again since (it keeps only the run before the current one), and `env.txt`
  if you made one. Say what you did before it went wrong and which build you have. Read
  through `log.txt` before you post it.
- **Never share.**
  - `credentials.bin`: it is a saved Spotify sign-in, the same as a password.
  - `data/`: it can hold cookies and tokens.
  - The whole folder, zipped. Send the two logs and `env.txt` instead.

## Settings

The Settings tab has the stream quality (96, 160 or 320 kbit/s), loudness, lyrics, Display Mode, Sounds, the sleep timer
(Set, with the timer's state under it), Devices, and the account that is signed in with Forget. Quality, loudness, lyrics and Display Mode are kept by the app in `settings.txt` beside `env.txt` and are there from the first track. Sounds is kept by the page. Both come back at the next start. Quality and
loudness apply from the next track, lyrics and Sounds at once, and Display Mode at the next start.
Mirrored (the default) shows the TV's picture fitted on the GamePad. GamePad Optimized gives the GamePad its own page at its own size and leaves the tab bar off the TV's Now Playing view, which has a Now Playing header there instead. A setting `env.txt` sets shows its value
and can't be changed in the tab: `env.txt` wins when it sets one. Forget asks twice, the button and then
the panel.

`env.txt` in the app's folder takes one name=value to a line. A line that starts with # is a comment, and
so is the end of a line after a space and a #. A value the app doesn't accept is logged and the setting
stays as it was.

| Name | Values | Default | What it does |
|---|---|---|---|
| `CONNECT_PERSISTENT_LOGIN` | 0 or 1 | 1 | 0 doesn't keep the sign-in on the SD card |
| `CONNECT_AP_PLATFORM` | 0 to 40 | 8 | The platform number the sign-in reports to Spotify. 8 is Linux on x86-64. Change it only to test another |
| `CONNECT_BITRATE` | 96, 160 or 320 | 160 | The stream quality asked for, in kbit/s |
| `LYRIC_LEAD_MS` | 0 to 5000 | 500 | Milliseconds the lyrics run ahead of the music. If the lyrics run behind the music, raise it (try 250 at a time); if they run ahead, lower it, down to 0 |
| `CONNECT_MEMORY_BUFFER_SECONDS` | 5 to 60 | 30 | Seconds of audio held in memory ahead of the speakers, never saved |
| `CONNECT_NORMALIZE` | 0 or 1 | 1 | 0 plays every track as it is, without the loudness gain its file asks for |
| `CONNECT_START_LEAD_MS` | 200 to 10000 | 1000 | Milliseconds of a track fetched before it starts playing. Raise it if tracks stutter right after they start |
| `CONNECT_PLAYER` | 0 or 1 | 1 | 0 plays nothing and only counts the time, as if each track played. For testing the device list and the phone's controls |
| `CONNECT_LOG` | off, error, info or debug (or 0 to 3) | info | Filters the app's own lines as well as `LOG_LEVEL`, whose default is warning |
| `CONNECT_DEALER` | 0 or 1 | 1 | 0 stops after the sign-in, so the Wii U isn't in any device list. For testing the sign-in alone |
| `CONNECT_PAIR_CODE` | 0 or 1 | 1 | Whether the pairing screen can offer a code to type at spotify.com/pair, for a phone that can't see the console. 0 turns it off |
| `CONNECT_MDNS_JOIN_OWN` | 0 or 1 | 1 | Whether the Wii U listens for the phone's searches on its own Wi-Fi address. 0 leaves that to the system. Try 0 if the phone never lists the Wii U until a minute or two after the start |
| `CONNECT_KEEP_SETTINGS` | 0 or 1 | 1 | Whether the app keeps the Settings tab's quality, loudness and lyrics in settings.txt beside env.txt, so a track a phone starts before the page loads already has them. 0 leaves the file alone |
| `CONNECT_SERVER_TIME` | 0 or 1 | 1 | Whether the times the app reports to Spotify (when a position was true, when the app was asked to play) follow Spotify's clock, taken from the Date of its answers, instead of the Wii U's own. The Wii U's clock isn't set from the network and can be seconds off, which shows on the phone as a song running ahead of the Wii U. 0 reports the console's clock as it is; the log still shows the difference |
| `CONNECT_CATALOG_THREAD` | 0 or 1 | 1 | Whether browse and search calls run on a thread of their own. 0 runs them on the network thread again, where a slow search holds up pause and next |
| `CONNECT_WEBAPI` | 0 or 1 | 0 | 1 turns on the parts of the library that need Spotify's public Web API (new releases, genres, the home feed, playlists and podcasts in search). They're off because the app has no registration for it |
| `CONNECT_LYRICS` | 0 or 1 | 1 | 0 never asks Spotify for lyrics, and the Lyrics screen says there are none |
| `CONNECT_VIDEO` | 0 or 1 | 0 | 1 asks for the playing song's music video and shows Switch to video when the app has a stream for it. Songs with a video but no stream are only logged |
| `CONNECT_VIDEO_FULLSCREEN` | 0 or 1 | 1 | With `CONNECT_VIDEO=1`, 1 opens the video full screen, from Switch to video and when a video starts on its own. 0 opens it in the window, and the Full screen icon goes full screen |
| `CONNECT_VIDEO_SHAPE` | 0 or 1 | 0 | 1 logs, with a `shape:` prefix, only structure and never a value, id, name, url or token. The key names of the string maps on the tracks the app receives (transfer, play command, connect-state update), each name once per session with a count. With `CONNECT_VIDEO=1` also the field layout of a song's video marker, and of what Spotify answers for the video's id asked as a track and as an episode, two extra metadata asks per marked song. At every track start it also logs one `shape: track` line: whether `associated_video_id` is there, its length and first four characters, `video_rendering_enabled`, and whether the track has a field 38 (`original_video`), never the track's uri or name |
| `CONNECT_AUDIO_TRACE` | 0 or 1 | 0 | 1 logs an `audio: trace` line once a second while sound goes to the speakers: the left and right peak, RMS and bass (under about 150 Hz) in dBFS after the gain, the samples clipped since the last line, the gain, the frames in the AX ring, the decoded frames waiting, the AX frames that came late and the underruns. Numbers only, no samples. For finding where a drop-out starts |
| `CONNECT_VIDEO_TYPES` | 0 or 1 | 0 | 1 adds `video/episode` and `video/track` to the types the app tells Spotify it plays, to see what a phone sends a device that takes video. The app can't play them. It also logs the field layout (no values) of the transfer's playback and of the first player state after it |
| `CONNECT_UPDATE_CONTEXT` | 0 or 1 | 1 | 0 answers the phone's playlist edits for the playing context and changes nothing, so the queue stays as it was loaded |
| `CONNECT_GZIP_PUSHES` | 0 or 1 | 1 | 0 asks Spotify to send its updates uncompressed. Change it only if updates from the phone never arrive |
| `BISCOTTI_APP_SAVE_MS` | 0 to 1000 | 250 | The most milliseconds the app waits at HOME for the page's cookies and web storage to be written. 0 skips that save |
| `STORAGE_BUDGET_MB` | 0 to 2047 | 64 | Combined launch budget in MiB for each account profile's IndexedDB, AppCache and retained CacheStorage. Oldest origin groups go whole when over budget; cache trash is purged each launch. Runtime defaults are 32 MiB of IndexedDB estimates shared by all profile origins, also capped per origin, and 32 MiB global for AppCache. 0 disables eviction and runtime quotas. Runtime writes can exceed the combined budget. localStorage stays at 64 MiB per site. See the engine's `docs/sdk/storage.md` |
| `UI_SOUNDS` | 0 or 1 | 0 | 1 turns on the Wii U browser's sounds for taps on the page, quiet while music plays. The Settings tab has a Sounds switch, and 1 here turns it on for good. The keyboard's key taps aren't affected, and play while music does |
| `UI_SOUNDS_VOLUME` | 0 to 100 | 100 | How loud those sounds are |
| `CONNECT_FAKE_PHONE` | 0 or 1 | 0 | 1 swaps the sign-in for the fake player, which acts as if a phone paired three seconds after the start, so the page shows a track with no network. Goes away with the fake player |
| `BISCOTTI_IDLE_SKIP` | 0 or 1 | 0 | 1 lets a still page with nothing going on skip the paint and sleep up to 100 ms between passes. A GamePad press or touch ends the sleep within 8 ms, and a page timer can run up to 100 ms late. The log says `loop: idle` and `loop: awake` when it flips |
| `CONNECT_UI_SCALE` | 1.00 to 1.25 | 1 | Draws the page that much bigger, for the GamePad's small screen |
| `CONNECT_LAYOUT` | tv, gamepad or auto | auto | The page's layout. `gamepad` lays it out at the GamePad's own 854 pixels, so a TV shows it bigger. `auto` picks by the picture's width, which is `tv` on a 720p or 1080p set |
| `CONNECT_GAMEPAD_PAGE` | 0 or 1 | 0 | The Display Mode setting from env.txt: 1 is GamePad Optimized, 0 is Mirrored, and the Settings tab leaves the row alone. 1 gives the GamePad its own page at its own size, so it shows the GamePad layout while the TV shows the TV one. Both follow the same player. Touch and the GamePad's buttons go to the GamePad's page, the Wii Remote to the TV's. It runs the page twice, so it costs memory and time. `CONNECT_LAYOUT` is left out while it's on. The log says `gamepad page:` |
| `GAMEPAD_TIGHT` | 0 or 1 | 1 | 0 reads the GamePad once a frame in VPAD's loose mode, which can miss a quick press. `VPAD_TIGHT` is its old name |
| `GAMEPAD_STICKS` | 0 or 1 | 1 | 0 stops the sticks scrolling the page |
| `GAMEPAD_KEYS` | 0 or 1 | 1 | 0 stops the buttons the player doesn't take sending keys to the page |
| `GAMEPAD_STICK_DEADZONE`, `GAMEPAD_STICK_CURVE`, `GAMEPAD_STICK_SCROLL_MAX` | number | 0.15, 1.5, 16 | the stick scroll's dead zone, curve and px a frame all the way over |
| `GAMEPAD_SAMPLE_MS` | ms | 5.56 | The time between two touch samples of one read |
| `GAMEPAD_SETTLE` | 0 or 1 | 1 | 0 keeps the first touch sample after the stylus lands even when it's far off the next two |
| `GAMEPAD_FILTER` | 0 or 1 | 1 | 0 leaves touch points unfiltered |
| `GAMEPAD_MEDIAN` | 0 or 1 | 1 | 0 takes out spikes with a gate instead of the 3-sample median, which trails a fast stylus less |
| `GAMEPAD_GATE_PX` | px | 40 | With `GAMEPAD_MEDIAN=0`, how far a sample can be from the last kept one before it's held a slot |
| `GAMEPAD_FILTER_MINCUTOFF` | Hz | 1.5 | Lower holds a still stylus steadier |
| `GAMEPAD_FILTER_BETA` | 0 up | 0.04 | Higher keeps a fast stylus from trailing |
| `GAMEPAD_VELOCITY_MS` | ms | 30 | How far back a lift's speed is worked out over. Longer is steadier through noise |
| `GAMEPAD_DRAG_SCROLL` | 0 or 1 | 1 | 0 hands every touch to the page as the mouse, with no scrolling |
| `GAMEPAD_AXIS_LOCK` | 0 or 1 | 1 | 0 lets a drag go any way rather than staying on the axis it started along |
| `GAMEPAD_TAP_SLOP` | px, 1 to 60 | 13 | How far a touch goes before it's a drag and not a tap. 20 for a stylus tap that keeps turning into a drag |
| `GAMEPAD_WHEEL_AT_TOUCH` | 0 or 1 | 1 | 0 scrolls the page itself rather than whatever scrolls under the finger |
| `GAMEPAD_BUSY_LOOP_MS` | 0 to 33 | 16 | The engine loop's floor while a finger is down or a glide runs. 0 keeps 33 throughout |
| `CONNECT_FLING` | 0 or 1 | 1 | 0 drops the move that takes a drag past the slop, as the other apps do. On, the part of it past the slop scrolls, so a quick drag doesn't lose its start |

The engine's own switches work in the same file. `WEBKIT_CONNECT=0` leaves `window.wiiu.connect` off the
page.

## The page

The app is called Spotify ConnectU (`kAppTitle` in `src/AppName.h`). The pairing, reconnecting and error screens show the Spotify ConnectU logo at the top, and the boot splash is the same logo on black. The device in a phone's list is
still "Nintendo Wii U". `data/web/index.html`, `page.js`, `page.css` and `fonts/` are the app's page, packed into
the content. It is one page with two layouts: the TV at 1280x720 and the GamePad at 854x480. `?view=tv` or
`?view=gamepad` picks one, and with neither the viewport does (900 px wide or less is the GamePad).

The look is a dark teal vignette, an art carousel and a tab bar under a header band, with `#84bd00` for the progress fill and
the likes. The screens are pairing (the steps, a waiting animation, and a code and address as a fallback),
now playing, the art carousel, lyrics, the queue, the device list, and the states: buffering, paused, a
track that isn't available (it skips), an error, and signed in while reconnecting. The header band holds the logo at the top left, in the same place on every screen except the pairing, reconnecting and error screens, which show it large; everything else starts below it. On now playing the title block sits at the top beside the art. Under it, Lyrics sits over the elapsed time (with the art carousel next to it on the TV), the like heart sits above the end of the progress bar, and the controls (shuffle, previous, play and pause, next, repeat) sit in one row under the bar. Every screen can be
driven with the arrows, Enter and Escape: Up from the controls goes to the progress bar, then the heart, and Down comes back. The GamePad layout keeps text at 16.5 px or more and targets at
66 px or more, except the controls (56 px) and the heart (40 px) on now playing, which have to fit the 308 px left of the queue. The TV picture is scaled by 2/3 to that screen, and both layouts keep a 5% margin.

The track names, artists, albums, the queue, the device list and the likes are your account's. The art on
now playing is still drawn by code from the track id. The lyrics come from Spotify for the playing track;
the ones in the Mac page are invented.

Browse, Your Music, Playlists and Search come from `window.wiiu.connect.catalog`. Browse shows shelves
(recently played, your playlists, albums and artists, and the home feed when Spotify gives one). Your Music
has liked songs, albums, artists, shows and recently played. Playlists lists yours, folders included, and
opens one. Search answers as you type, after 2 letters and a 400 ms pause, and keeps your last searches on
the console. An artist page has top tracks, albums and related artists, and an album page its tracks. Enter
on a row plays it in its album or playlist on this console, every row has a heart, and a row's queue button adds it
to the queue. Escape goes back a page, up to 8 deep. When Spotify won't answer one of them without an app
of its own, that screen says so instead of showing an empty list.

A tab Spotify refuses outright (a 403 for its first request) isn't shown. When the main screen comes
up the page asks once for each of Browse, Your Music, Playlists and Search, four requests in all, and a
tab whose request is refused leaves the bar, the D-pad order and the Y key. Nothing on screen says why. An
error or no answer leaves the tab where it is. The next time the main screen comes up, say after a
reconnect, the four are asked again and a tab the catalog answers comes back. Nothing is kept across starts.

The page keeps its size down for the console's browser:

- A list keeps at most 60 row nodes (the rows in view and 12 past each edge, reused as it scrolls), and its
  model at most 1,000 rows. The next page is asked for 15 rows before the end.
- A shelf shows at most 50 tiles.
- At most 4 pictures load at once, the rest wait in line. Loaded pictures stay in two LRUs: 96 row
  thumbnails (about 64 px, about 1.5 MB decoded) and 24 covers (about 300 px, about 8.6 MB decoded).

The font is Figtree, bundled in `data/web/fonts/` under the SIL Open Font License (its text is beside it and in
`NOTICE`).

To work on it on a Mac, open `data/web/dev.html` in a browser. It loads `fake-bridge.js` in front of the page,
which is the same `window.wiiu.connect` as the app's, from a made-up track list and a timer, and it starts
by pairing and then plays. A strip at the bottom puts the player in each state. `?auto=0` holds every timer,
`?scenario=<name>` starts in a state, and `?panel=0` hides the strip. `fake-bridge.js` and `dev.html` aren't
packed into the app.

## Build

devkitPPC, wut and the engine's own needs, which its README lists. The engine is the folder
`BISCOTTI` in the Makefile names, which is `biscotti/`, a git submodule, in a clone of this repo.
Fetch the engine, then build:

    git submodule update --init
    make

```
make              the engine with the baseline JIT and the DFG in, then SpotifyConnectU.wuhb
make app          the wuhb alone, against the engine as it stands
make JSC_DFG=0 JSC_JIT=1  the baseline JIT only, into build-jit/, and JSC_DFG=0 neither, into build-nojit/
make connect-test the Mac tests, below
make web-test     the fake bridge's own checks (node)
make page-test    the page in a headless WebKit against the fake bridge (node, PLAYWRIGHT_DIR)
make branding-test  the committed pictures against their sources
make syntax       the console files through devkitPPC, nothing linked
```

## Tests

    make connect-test

compiles the shared core once into `build/test/obj/` and links each test against it (`make -j8 connect-test` compiles the files side by side). It runs on a Mac with no engine and no toolchain: every pair of state and event against the table, the env.txt
parsing, the storage with a temp folder (path rules, atomic write, `wipe()`), the fake player against the
state machine, the bridge's JSON, and the fakes the protocol code will be tested with. Then the pairing:
the crypto against vectors from `test/zeroconf-vectors.py` (kept in `test/vectors/`; rerun it with
pycryptodome only to change them), the DNS parser and the mDNS responder with a fuzzer (`FUZZ_ROUNDS` sets
how many packets), the HTTP server's limits, and a whole pairing over loopback sockets. Then the sign-in:
Shannon and its framing against vectors in `test/vectors/ap.txt`, the RSA check, DH and the keys, the
messages, apresolve and `credentials.bin`, each parser with a fuzzer, and the session against a fake
access point on fake sockets and a fake clock (welcome, pings, refusals, hangs, garbage, reconnects, and
attempts on a thread of their own with a slow, a hanging and a dropped sign-in), up to
a pairing blob that leaves `credentials.bin` and a restart that signs in from it. Then Connect: login5 and
its hashcash, JSON, gzip, WebSocket frames and the dealer's messages, each parser with a fuzzer, and the
Connect device against a fake dealer and a fake spclient (signing in, the device list, a phone's transfer,
play, pause, seek, next, the queue, an ignored volume command, a dropped dealer, an expired token, bad and
oversize messages, and replayed and echoed state). Then the player against a fake spclient, CDN and access
point, with `test/vectors/tone.ogg` encrypted as the CDN would serve it: AES-CTR against SP 800-38A, every
way the audio key can be refused, CDN failures and failover, seeks in and past what's fetched, gapless, pause,
HOME, damaged files, and half an hour against the memory budget. `test/make-tone.py` remakes tone.ogg.
Then the catalog: each parser (rootlist, playlist, collection pages, extended-metadata, track, album,
artist, show, episode, radio) against messages the test builds from made-up data, each fuzzed, and
every catalog kind against a fake spclient, with paging, hearts, errors, the cache caps and the log.
Nothing talks to Spotify.
`make syntax` checks the console's files with devkitPPC's compiler and `-fsyntax-only`. `make web-test`
checks the fake bridge with node. `make page-test` runs the page in a headless WebKit against it (screens,
wording, likes, the lyrics following the clock, the D-pad reaching every control, both layouts and their
size floors, and the CSS the page may use), and a second test of seeking, X and Y, the title, artist and
album links and Shuffle Play. It needs `PLAYWRIGHT_DIR`, as `test/web/run.sh` says.

## What is here

```
src/main.cpp          the main thread: ProcUI and a frame on both screens every vsync
src/EngineThread.cpp  the engine thread: the page, the GamePad and the player's tick
src/AppName.h         the app's name, its on-screen title and the device name
src/Config.*          env.txt
src/State.*           the state machine
src/SessionDriver.*   the driver behind window.wiiu.connect: the pairing, the sign-in and the state
src/FakeDriver.*      the fake player, for CONNECT_FAKE_PHONE=1
src/Storage.h         the app's folder on the card; FileStorage.* is the real one
src/Pairing.*         the zeroconf pairing: ZeroconfHandler (getInfo, addUser), HttpServer, MdnsResponder
                      and Dns, PairingBlob (the blob's two layers), DiffieHellman, Sha1, Aes, Base64
src/ApSession.*       the access point: ApResolve (apresolve), ApProtocol (the messages), Shannon, Rsa,
                      Protobuf, ClientId.h; CredentialStore.* is credentials.bin
src/ConnectDevice.*   Connect: Login5 (the token), Dealer and WebSocket (the push channel), Spclient (the
                      API), ConnectProto (its messages), Json, Gzip; Player.h and FakePlayer.h are the player
src/Catalog.*         library, browse and search for the page: CatalogProto (its messages)
src/AudioPlayer.*     the player: TrackFiles (the track's file), AudioKey (the key), AudioDecrypt (AES-CTR),
                      OggPages, VorbisStream (stb_vorbis)
vendor/stb_vorbis/    the Ogg Vorbis decoder, as published
src/Clock.h, Random.h, Net.h, HttpClient.h, AudioSink.h, Executor.h, Player.h
                      what the protocol code will use, each with a fake in src/fake/ and the console's in src/console/
data/web/             the page, its font and the Mac's fake bridge
test/web/             the page tests
test/                 the Mac tests
pairingtest/          a console app that runs the pairing alone and logs what the phone does
aptest/               a console app that pairs, signs in and keeps the session up, and logs states and lengths
dealertest/           a console app that goes on to Connect and takes a phone's commands, with no sound
playertest/           a console app with the real player that plays what a phone picks and writes what played
syntax.sh             the console files through devkitPPC with -fsyntax-only
DESIGN.md             how it is split, the threads, what comes next
NOTICE, LICENSE       the third-party notices and the license
```

## License

GPL-3.0, since the engine's video player takes GPL-3.0 code. The full text is in `LICENSE`, and `NOTICE`
lists the third-party components with their licenses.

## Built with AI assistance

Written with Claude, and reviewed and tested before anything shipped.
