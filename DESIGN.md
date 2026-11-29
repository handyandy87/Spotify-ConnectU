# Connect: design

What the skeleton is, how the parts split, which thread runs what, and what gets written next. Nothing
here is measured on a console.

## What it is

A Wii U app that appears in Spotify's device list and plays what a phone sends it. The phone is the
controller and Spotify's servers are the source. The app does three things: pair and sign in, keep a
session and the Connect state, and fetch, decrypt and decode the audio. A web page on the engine is the
screen.

Decisions:

- Written from scratch. No source from any other Wii U receiver.
- The device name phones list is "Nintendo Wii U". The app's own name isn't settled and can't contain
  Spotify's name or logo. `src/AppName.h` is the one place either is written.
- Premium only.
- Persistent login is on by default. The reusable credential is stored on the SD card under the app's
  folder, with a "forget this account" command that wipes it.
- Audio is held in memory and never written to the SD card. There is no audio cache.
- No Audio Crystalizer and no spectrum visualizer.
- Lyrics are built (see Lyrics below). Scrobbling isn't built.
- Roséverse comes later. Nothing in the code is reserved for it.

## The split

| Part | Where | Why |
|---|---|---|
| Zeroconf pairing: the mDNS responder, the `getInfo` and `addUser` server, the DH exchange, checking and decrypting the blob | native C++ in `src/` | needs sockets and threads, and the Mac tests it against vectors with fake sockets |
| Sign-in to the access point, the Shannon-encrypted session, the dealer connection, the Connect state, the key request, the CDN chunk fetch, AES-CTR, Vorbis decode | native C++ in `src/` | the same, and none of it belongs on core 1 |
| Audio out | `Media::AudioOutput` behind `AudioSink` | AX voices to the TV and the GamePad together, `played()` as the clock |
| Screens: pairing, now playing, queue, later library and search | a web page in `data/web/`, rendered by the engine | quick to change, GPU compositing is on |
| The window between them | `window.wiiu.connect` | the engine's bridge, `connect` version 4 |

The native side never touches the page directly. It keeps a snapshot and a list of events behind a
`Biscotti::Connect::Driver` (`ConnectModel.h` in the engine's wiiu/ port), and the engine's binding polls it
from a 100 ms timer on the engine thread.

## Threads and cores

The engine is on core 1 with JavaScriptCore's threads. Network work stays off core 1, since the HOME menu
doesn't come up while a curl thread waits in `select` there. Core 2 is the only one that runs while HOME has
the foreground, so what waits long in a file call goes there. `src/Executor.h` names the rows, and each
takes its core and priority from the engine's thread table, so `THREAD_CORE_<row>` in `env.txt` moves ours
too:

| Row | Core | Priority | Engine row | Runs |
|---|---|---|---|---|
| Engine | 1 | 17 | ENGINE | the page, the bridge, the driver's tick; jobs wait for the engine thread's loop |
| Network | 0 | 16 | NETWORK | the pairing server, the session, the dealer, chunk fetches |
| Decode | 2 | 15 | DECODE | AES-CTR and Vorbis |
| Audio | 0 | 14 | AUDIO | feeding the sink |
| Storage | 2 | 20 | SD_WRITER | the credential and the log |
| AP sign-in | 0 | 17 | CONNECT_AP | the access point's attempts: apresolve, the connect, the handshake and the login, and the pairing code's requests |
| Catalog | 0 | 15 | CONNECT_CATALOG | the page's catalog calls, one at a time, with an HTTP client, token and spclient of their own |

The access point's attempt has a thread of its own rather than a state machine on the network thread.
The connect, apresolve's HTTPS request and the handshake's RSA and DH all block in calls that don't step
(a connect with a 5 s timeout, curl, the big-number math), so a state machine would still block in them
or need a non-blocking connect and an async resolve. On its thread the attempt keeps its blocking
code and its timeouts, and the network thread only posts it and picks up how it went on a later step.
It sits on core 0 one step below the network thread, so the RSA check never delays an mDNS answer.

A job posted to a row runs on that row's thread in order. `FakeExecutor` runs them when a test says, so
the Mac needs no threads.

## Interfaces

Each is its own header, with a fake in `src/fake/` for the Mac tests and the console's in `src/console/`.

| Interface | Fake | Console |
|---|---|---|
| `Clock` | `FakeClock`, moved by the test | `ConsoleClock`, OSGetSystemTime |
| `Random` | `FakeRandom`, a repeatable stream | `ConsoleRandom`, getentropy |
| `UdpMulticastSocket`, `TcpListener`, `TcpStream`, `TcpConnector` (`Net.h`) | `FakeUdpSocket` and the others, queues the test fills; `FakeTcpConnector` hands out what a factory makes | `ConsoleNet`, BSD sockets with a select for every wait; the connector sets each socket up the engine's way, with a 128 KiB receive window |
| `HttpClient` | `FakeHttpClient`, a table of URLs | `ConsoleHttpClient`, curl with the app's `ca-bundle.crt` |
| `Storage` | `FakeStorage`, in memory | `FileStorage`, POSIX over `/vol/external01/wiiu/<app>/`; it runs on the Mac over a temp folder too |
| `AudioSink` | `FakeAudioSink`, a ring the test drains | `ConsoleAudioSink`, `Media::AudioOutput` |
| `Executor` | `FakeExecutor` | `ConsoleExecutor`, Cafe OS threads |

`Storage` takes paths relative to the app's folder and refuses anything else: a leading slash, `..`, an
empty part, a backslash or a colon. `write` goes to a `.tmp` file, flushes and renames, and the credential is
made 0600. `wipe` overwrites the credential and any half-written copy with zeros, then removes them, and
leaves `env.txt` and the log.

## The state machine

`State.h` has seven states, Unpaired, Pairing, Connecting, Idle, Playing, Paused and Error, and thirteen
events. The table in `State.cpp` lists every legal move, and `test/state-test.cpp` checks every pair of state
and event against a second copy of it. Anything not in the table is refused and the state stays. Only the
pairing, session and player code report events, and the page reads the state's name.

The page also gets two names that aren't states. "unavailable" is a track being skipped while it
plays (a player that stops on a failure stays "paused", with the reason in error), and
"reconnecting" is a quiet reconnect: the access point dropped, or the dealer is getting a new
connection, while the state is Idle, Playing or Paused. The state, the device, the dealer and the
player all stay, the session signs in again from the welcome's credential, and the page shows a chip
on whatever view it's on. Only a refused credential, or no access point for 60 s
(`kQuietReconnectMs`), moves it to the reconnect or pairing screen. Back from the reconnect screen the
page keeps its view.

## Config

`Config.cpp` reads `env.txt`: the device name, `CONNECT_PERSISTENT_LOGIN`, `CONNECT_AP_PLATFORM`, `CONNECT_BITRATE`
(96, 160 or 320), `CONNECT_MEMORY_BUFFER_SECONDS` (5 to 60), `CONNECT_NORMALIZE`, `CONNECT_START_LEAD_MS`,
`CONNECT_PLAYER` and `CONNECT_LOG`. Every line also goes into the environment for the engine's own
switches. The buffer's cap is the heap: a web app has about 4 MiB of headroom. The player's whole budget,
`AudioPlayer::memoryBudget`, is 2.0 MB at the defaults and 3.9 MB at 60 s and 320 kbit/s. The README has
the table.

## The settings view

The Settings tab holds the stream quality, loudness, lyrics, Sounds and the account with Forget. The page
keeps each as a `pref:` value in localStorage and sends quality, loudness and lyrics to the app with
`setSetting` at every start, since the app starts from its defaults and `env.txt`. `Config` records which
of those three `env.txt` sets and the snapshot's `settings.locked` names them: `setSetting` is refused for
those and the view shows them with no press. `env.txt` is the developer override and wins when set.
`SessionDriver` takes the call on the engine thread and applies it on the network thread, which owns the
player and the lyrics. Quality and loudness reach the tracks loaded after the call, because the loading
or playing one has its file and gain already; lyrics start or stop for the playing track at once. Sounds is
the page's own: the app loads its sounds held and the page calls `window.wiiu.sound.mute`, always muting
while music plays; `UI_SOUNDS=1` turns them on whatever the page says and the row shows On with no press.
The account line is the sign-in's user name, or "Signed in to Spotify" when that is a long run of letters
and digits, since a display name needs a profile request the app doesn't make. Forget there opens the same
panel the Devices view's does.

## The bridge

`window.wiiu.connect` version 6 and the `connect` capability. State, pairing text, track, position,
queue, mode, error, devices, liked, catalog, lyrics, elsewhere, sleep, pairingCode, settings and account events go to the
page; play, pause, seek, next, previous, shuffle, repeat, like, forgetAccount, playContext, addToQueue,
removeFromQueue, moveInQueue, clearQueue, playNext, playQueued, transfer, sleepTimer, pairWithCode, setSetting, retryNow and
catalog come back. `retryNow` ends the wait between sign-in attempts, so the error screen's Try again now
doesn't sit out the backoff. A failed like's `commandFailed` event carries the uri, so the page puts back
that heart only. Queue edits go out as `set_queue` sent as this device's own command, and
connect-state answering with an error applies them here. A relay is matched to the command it came
from by its endpoint and the fields it acts on (the context, the track, the list), so another
command with the same endpoint doesn't stand in for it, and the relays of commands applied here
already are dropped. A transfer is a POST to
`/connect-state/v1/connect/transfer/from/<from>/to/<to>`. The sleep timer is `set_sleep_timer` both
ways and field 38 of the PUT's player state, with capability 34. Episodes come from EPISODE_V4 and
resume from herodotus's resumption service, written every 60 s while one plays. The pairing code is the
OAuth device code flow, and its token signs in to the access point as auth type 3. There's no volume anywhere in
the driver, the bridge or the page: the TV and the GamePad set it. The engine's README has the shapes, and
`test/driver-test.cpp` checks the JSON. `SessionDriver` is the driver: the pairing, the sign-in and the
state. `CONNECT_FAKE_PHONE=1` picks `FakeDriver` instead, which walks the states and "plays" made-up
tracks with no service behind it. Both are an `AppDriver`, so the engine thread doesn't know which.

## What comes next, in order

1. Zeroconf pairing, written: `Pairing` runs the mDNS responder and the HTTP `getInfo` and `addUser`
   server on the network thread. The DH group is RFC 2409's 768-bit one with generator 2 and a 95-byte
   exponent, numbers big-endian with no leading zeros. The blob's HMAC is checked before the AES-128-CTR
   decrypt, and the login blob inside is AES-192-ECB under a key from the device id and user name. The
   login goes to a callback, and the sign-in below takes it.
2. The access point sign-in, written. `ApResolver` asks apresolve once a run through `HttpClient`,
   parses the answer strictly, puts port 443 first and 80 last, and falls back to ap.spotify.com on 443
   and 80. `ApSession` does the handshake (ClientHello with the IDs in `ClientId.h`, DH group 1 with
   generator 2, the server's DH value checked against the service's RSA key, the keys from HMAC-SHA1
   over the secret with no leading zeros and the two messages), then Shannon packets: the Login with
   the pairing's credential or the stored one, APWelcome or APLoginFailed, then pings, country and
   product info. The welcome's reusable credential goes to `CredentialStore`, which writes
   `credentials.bin` (magic, version, user name, type, credential, nothing else) through `Storage`
   when persistent login is on. `SessionDriver` ties the pairing and the session to the state
   machine: a stored credential signs in at the start with no phone, a refusal that pairing fixes
   (bad credentials, can't validate, not Premium, extra verification) forgets the file and goes back
   to Pairing with the reason on the page, any other refusal stays in Error, and a round of failed
   attempts shows "Can't reach the service" with the seconds to the next round. A start with a stored
   credential waits for mDNS to claim its name (3 s at most) before it signs in. Any packet
   from the server counts as life; 125 s with none drops the connection. Every log line carries
   lengths and states only. `test/session-test.cpp` runs all of it against a fake access point.

   On the console, every socket read takes what's already queued before it waits in select, since
   select there only wakes for data that arrives during the wait. Unix time comes from the engine's
   clock_gettime, which is UTC with no overflow; a clock before 2020 doesn't check release dates.

   The console's clock isn't set from the network, and the phone moves a playing position on by its own
   time minus the state's timestamp, so a console clock that's N seconds behind shows as the phone running N
   seconds ahead. `ServerClock` takes the offset from the Date of every spotify.com answer (`TimedHttpClient`
   passes them on): each answer bounds the offset to a window a second wide plus the round trip, the
   windows are intersected with a drift allowance, and the middle is applied by `CorrectedClock`, which is
   the `Clock` everything gets. Three answers in a row that miss the window start it over; cached answers
   (an Age) and other hosts are left out. `CONNECT_SERVER_TIME=0` leaves the console's time in place and
   still logs the offset. `test/server-clock-test.cpp` and the clockSkew part of `test/device-test.cpp`
   run it against a console clock 6 s behind.

   The attempt runs on the AP sign-in thread: `ApSession::step()` posts it and returns, and a later
   step takes its outcome, the welcome's credential and the connection, so mDNS, the pairing server
   and the dealer keep running through a reconnect and the page's chip shows the whole time. One
   attempt runs at a time; a sign-in with the same credential during it joins it, one with another
   credential cancels it and the next attempt starts once it has ended. `close()` cancels the attempt
   and waits for it (the rest of a connect at most), so the network thread's `stopNetwork()` ends it
   before the executor stops the thread, which comes after Network in the rows. The network wait is
   shared between mDNS, the access point's socket while signed in and the dealer while the device is
   on, so the dealer reads the phone's commands during a reconnect too.

   mDNS joins its group on the console's own address (`CONNECT_MDNS_JOIN_OWN=0` joins on INADDR_ANY),
   falls back to INADDR_ANY when that join fails, joins again after an address change, and logs which.
   It announces twice a second apart, then with gaps of 2, 4, 8 and 16 s and every 30 s while
   nothing is signed in, and every 100 s once something is. The console's address is checked every 5 s
   and a new one is announced at once. The phone shows the Wii U as soon as it hears an announcement
   or an answer to its own query, then calls zeroconf `getInfo` on the address from the A record. The
   account's device list is separate: the Wii U is on it once the state PUT after sign-in goes through.

   On the console, through an access point drop (or an 80 s one):
   - `ap: attempt N took M ms on the sign-in thread` for each attempt, and the `ap: trying` line's
     time next to the network thread's own lines, which keep coming during it;
   - `mdns so far: N datagrams, ...` above 0 while nothing is signed in, after `mdns: joined
     224.0.0.251 on <address>, the console's own address`;
   - `dealer:` pings and a phone's command answered between `driver: the access point dropped` and
     `driver: the access point is back after N ms, the page never left`;
   - no `ap: the socket went unread` line around a reconnect;
   - closing the app during a reconnect logs `ap: closing, waiting for the attempt on the sign-in
     thread to end` and `ap: the sign-in thread's attempt ended`; with `CONNECT_LOG=debug` the start
     logs `thread ap sign-in on core 0 priority 17`.

   An APLoginFailed retry delay, up to 600 s, is the floor of the wait before the next attempt,
   logged as `ap: waiting <n> ms before the next attempt, the server's retry delay`. The audio key's packets go to the player,
   and anything else past ping, pong ack, country and product info is dropped.
3. Connect, written. When the access point's welcome comes, `SessionDriver` starts a `ConnectDevice`
   with the welcome's reusable credential, held in memory. `Login5` posts it to login5 (hand-written
   protobuf, the keymaster client id, no client token) and solves a hashcash challenge when one comes;
   `TokenProvider` keeps the token and its expiry in memory and gets a new one 5 minutes before the end,
   or when spclient or the dealer answers 401. apresolve gives the dealer and spclient hosts, with
   dealer.spotify.com and spclient.wg.spotify.com when it doesn't. `Dealer` opens
   `wss://<host>/?access_token=` over `TlsConnector` (curl CONNECT_ONLY on the console, with the app's
   ca-bundle.crt), sends a JSON ping every 30 s, drops the socket after 40 s without a pong, and connects
   again after 1 s, doubling to 60 s, with a new token after a 401. The first message carries the
   connection id; on it and on every new one the device PUTs connect-state with NEW_DEVICE, which puts
   it on the list, and Connecting becomes Idle only once that PUT is answered. Pushes are gzip when the
   headers say so; `Gzip` inflates with zlib and stops at 2 MiB, and a WebSocket message stops at 2 MiB.
   The device's capabilities say `disable_volume`, its volume is a fixed 65535, and a volume message is
   logged and dropped. Commands come as dealer requests and get a reply each: transfer, play, pause,
   resume, seek_to, skip_next, skip_prev, set_shuffling_context, set_repeating_context,
   set_repeating_track, set_options, set_queue, add_to_queue and update_context; anything else gets
   success false. A command with the sender and message id of one of the last 16 isn't applied twice
and gets the answer the first one got.
   Each one changes one `PlayerState`, which goes back in a PUT with the command's ids, at most one
   every 200 ms and after Retry-After on a 429. Cluster updates naming this device are echoes and
   change nothing; one naming another device with a player timestamp newer than this device's turn
   means it was taken over, and the device stops and PUTs BECAME_INACTIVE. Contexts come from the
   command or context-resolve, a page at a time, up to 500 tracks, and playback ends or wraps after
   the 500th; the queue goes first, then the
   context; the track's name, artists, album, art and length come from extended-metadata for the
   tracks the page shows; likes go through the collection endpoints, and a collection push asks the
   playing song's heart again. A login5 refusal signs in on the
   access point once more with the same credential; a second one forgets it and goes back to Pairing.
   The dealer's `hm://connect-state/v1/connect/logout` does what Forget does, then puts "Signed out from
   your phone." ahead of the pairing screen's line.
   `Player` is the interface the audio fills (load, play, pause, seek, stop, position, ended);
   `FakePlayer` moves the position by the clock, and `CONNECT_PLAYER=0` still picks it. `test/device-test.cpp` runs it against a fake
   dealer and a fake spclient, and `dealertest/` runs it alone on the console.

   Left to do: a console run with a phone. Whether a phone really hides its volume slider for
   `disable_volume` is unchecked.
4. The player, written. `AudioPlayer` is the real `Player`. It takes a track in four steps:
   - extended-metadata's TRACK_V4 gives the gid, the files and the restrictions. The file is the Ogg
     Vorbis one at `CONNECT_BITRATE`, else the nearest (160 falls to 96, then 320). A restriction
     for the account's catalogue and country, or a date not reached yet, skips it, and an
     alternative that plays is taken instead.
   - the audio key comes over the access point: RequestKey with the file id, the gid and a sequence
     number, answered by AesKey or AesKeyError. 0x0002 and no answer in 2 s get three tries in all, a
     second apart. 0x0001, any other code and an answer of the wrong size end it at once. A refused
     key is never asked for again, and the audio never comes any other way.
   - storage-resolve v2, then v1, gives up to eight CDN urls.
   - Range GETs of 128 KiB each, with the `Content-Range` checked to the byte, three tries each with a
     backoff, then the next url, then storage-resolve once more. The CDN client keeps its connection
     and opens sockets with the 128 KiB window.

   Each chunk is decrypted with AES-128-CTR (the fixed IV, the counter at offset / 16) into a window of
   `CONNECT_MEMORY_BUFFER_SECONDS` at the file's bitrate. The first 167 bytes carry the gain, and
   `CONNECT_NORMALIZE` applies the track's, capped by its peak and at 4x. stb_vorbis (pushdata, a
   fixed 320 KiB arena) decodes on the Decode row into a 65536-frame PCM ring. The Audio row feeds the
   sink at the file's own 44.1 kHz, so AX's voices resample. The position comes from `playedFrames()`.
   Nothing goes to storage.

   A seek inside what's fetched starts from a page in the byte-to-granule index; past it, 16 KiB probes
   bisect the file, ten at most. `ConnectDevice` names the next track 30 s before the end, and the
   player fetches its key and its first 10 s. Once the current track is decoded the decoder goes
   straight on into the next, so it follows with no gap and the sink stays open. A track that can't
   play is skipped with "This track can't be played here" on the page. Ten in a row and it stops,
   paused, with "None of these tracks can be played here". HOME pauses and says so to the phone, and
   coming back plays again. The page shows "buffering" while the ring runs dry.
   `test/player-test.cpp` runs all of it against a fake spclient, CDN and access point, with
   `test/vectors/tone.ogg` encrypted at run time, half an hour against the memory budget, and
   damaged files. `playertest/` runs it alone on the console.

   Left to do: a console run. Whether the access point gives this client keys at all, how long the
   CDN takes from the console, the decode's share of core 2, what HOME does to the voices, and
   whether stb_vorbis keeps up at 320 kbit/s are all unmeasured. Episodes play through the same player.
   No volume control, by design.
5. The page: built on fake state (`data/web/`), with a TV layout, a GamePad layout and the queue. The track, the
   queue, the device list and likes come from the account now, and the player's buffering and skips
   show. The album art comes from its url and the pairing fallback is there. What is left is scrobbling.
   A cluster often lists a device with no name or type, or its id as the name. `ConnectDevice` keeps the
   last real name and known type of up to 64 ids, under the map key and under the second id the same
   entry's device_info carries, and fills in only what an update leaves out. It never keeps "Unknown
   device" or an id as a name, and Forget clears it. The log line counts what was missing and what was
   filled in, with no ids.
   While another device is active, the cluster it publishes can list a speaker under a key this one
   never saw, with no name. So the cache also keys each entry by device_info's deduplication_id (18).
   A device never seen named shows its first device_aliases display name (20), then its model with
   the brand in front (14, 15), then "Unknown device"; neither is kept as a name. The log line also
   lists which device_info field numbers the nameless entries carried.
   The cache is in `devices.txt` in the app's folder: an `account=` line with a 64-bit FNV-1a hash of
   the account's name, then one `id=type,name` line per id, oldest first. It holds device ids and
   deduplication ids in the clear, which the SD card can't keep owner-only. It's read when the
   Connect device is made, before the first cluster, for that account only; written when a name or
   type changes; removed on Forget. A line that doesn't parse is skipped, and ids and names over
   256 bytes aren't kept. A cached device shows only while a cluster lists it.

6. Library, browse and search, written. `catalog(kind, args)` queues a request (eight at most) and
   the network thread answers one a step through `Catalog`, which sends back a "catalog" event. All of
   it uses the session's own login5 token on spclient, so no app registration:

   | Screen | Kind | Request |
   |---|---|---|
   | Liked Songs | liked | context-resolve `spotify:user:<name>:collection`, then its next pages |
   | Albums, Artists, Podcasts | albums, artists, shows | POST `/collection/v2/paging`, sets `collection` (album uris kept), `artist`, `show`, 300 a page |
   | Playlists and folders | playlists | GET `/playlist/v2/user/<name>/rootlist`, 100 a page, ten pages at most; start-group and end-group make the folders |
   | A playlist | playlist | GET `/playlist/v2/playlist/<id>` |
   | Album, artist, show | album, artist, show | extended-metadata ALBUM_V4, ARTIST_V4, SHOW_V4 |
   | Every row's names and covers | | extended-metadata TRACK_V4, ALBUM_V4, ARTIST_V4, SHOW_V4, EPISODE_V4, 50 a batch |
   | Hearts | | POST `/collection/v2/contains` per set; like writes `/collection/v2/write` |
   | Search | search | context-resolve `spotify:search:<query>`: tracks only, so albums and artists come from those tracks; playlists and shows are left out (with CONNECT_WEBAPI=1 the answer marks them `unavailable` and carries `webApi: true`) |

   A tab the catalog refuses is hidden. When the main screen comes up the page probes each of the four
   library tabs with one catalog request (browse, liked, playlists, and search for a one-letter query),
   so four more requests per session and no new bridge call, paced like the rest by the queue. An answer
   with `unavailable: true` (a 403) hides that tab: off the bar, out of the focus order and no Y key, and
   the page goes to Now Playing if it was on it. An ok answer shows the tab again, an error or no answer
   changes nothing, and each return to the main screen probes again. A page opened over Browse by a title,
   artist or album link doesn't need the tab. The log has `tabs: <tab> hidden, the catalog refused it`
   and `tabs: <tab> back, the catalog answered`.
   | Browse | browse | the user's playlists, albums and artists, and a radio from the playing track; new releases, genres and the home feed are left out (same switch) |
   | Radio | radio | GET `/inspiredby-mix/v2/seed_to_playlist/<track uri>` |

   The answer's `data` per kind: a list is `{items, offset, total, next, contextUri}` with 50 items
   (the rootlist 100), `next` the offset of the next page or null, `total` -1 until the end is known.
   playlist, album and show add a `header`; artist is `{header, topTracks, albums, singles, related,
   contextUri}`; search is `{query, tracks, albums, artists, offset, next, contextUri}`; browse is
   `{shelves: [{id, title, items}]}`; radio is `{uri}`. With `CONNECT_WEBAPI=1` search also carries
   `playlists`, `shows`, `webApi: true` and `unavailable: ["playlists", "shows"]`, and browse carries
   `webApi: true` and `unavailable: ["newReleases", "genres", "home"]`. The page turns its own
   `FEATURES.webApi` on from `webApi: true` and, with it off, draws nothing for those parts: no
   section, no note, no text. The switch is off by default because the app has no Web API registration.
   Items are tracks, albums, artists, playlists, folders, shows and episodes, each with `type`, `uri`,
   `title`, `art` (nearest 300 px) and `thumb` (the smallest), plus what the type has. A list stops at
   1,000 rows.

   Memory: rows' metadata sit in an LRU of 1,000 items, about 300 bytes each, and six lists are kept
   for paging, each 1,000 uris at most, so about 0.7 MB together at the worst. A list is fetched
   again for offset 0 and after 5 minutes. One answer makes six source requests at most.

   Play from here: `playContext` posts a play command to this device on
   `/connect-state/v1/player/command/from/<id>/to/<id>`, the way a phone's comes, with the context
   uri and skip_to the track. When connect-state refuses it, or the command doesn't come back over the
   dealer in 3 s, `ConnectDevice` applies it here. `addToQueue` does the same with add_to_queue. Likes
   take tracks and albums to the `collection` set, artists to `artist` and shows to `show`.

   The log has one line per request (`catalog: <request> <status>, <bytes> bytes, <ms> ms`) and one
   per answer, with no uri, name, query or account in either.

   Left to do: all of it against the service. The collection paging path and the set names for
   artists and shows, the rootlist's folder markers, connect-state's command path and how it relays
   our own command, and inspiredby-mix's answer are from the references, not from a run.

After that: the Wii Remote through the input framework, a sleep timer.

### The page's slots

The page draws a heart per track, a scrolling lyrics list, a device list and a code for pairing.
`fake-bridge.js` sends the same events the app does, from invented data, and keeps the pairing fallback
in `connect.mock`, which the page leaves out when it isn't there.

### Page layout rules

- The banner (unavailable track, a transfer, a toast) sits in the header band to the right of the logo, so
  it covers no tab, chip, control or row. The GamePad's header band is 35 px tall.
- Focus fills the control's own box and draws nothing outside it: no outline, no outer shadow. The fill
  is #84bd00 with #111 text and icons; on a control that is already green or white (a selected pill or
  setting, Play, the search field) it is #355000 with #fbffff. An unselected pill takes #fbffff with #111,
  since green on a pill row means selected. `scripts/contrast-check` holds the pairs.
- Pills are fully round with no border: #222222 with #fbffff, selected #84bd00 with #111. 36 px on the TV,
  32 px on the GamePad, and a 44 px touch target on both.
- Now playing: the title block beside the art has a fixed height, so the Lyrics and heart row, the bar and the
  controls stay in the same place from track to track. Lyrics sits over the elapsed time and the heart over the
  total, on one row; Lyrics isn't a tab. The controls go shuffle, previous, play, next, repeat, one row on both
  screens.
- The Lyrics row ends with the carousel and the heart on the TV and the heart alone on the GamePad. With
  `window.wiiu.community` (on by default; `HOMEBREW_COMMUNITY=0` in env.txt turns it off, and the Settings
  Miiverse community row goes with it) there is a Miiverse post button too: left of the carousel on the TV, left of the heart
  on the GamePad, hidden while another device plays. Its glyph is the heart's height (same 7 px padding), even-odd
  filled. A press calls `post({text})` with "I'm listening to <artist> - <title>" for the shown track, at most 200
  UTF-16 units: a long title is cut with an ellipsis outside a surrogate pair, the artist stays. No image: the
  engine's canvas encodes PNG only. Each answer gets a banner in the Settings row's words; posted says Posted
  to Miiverse. Left and Right walk that row in the order it is drawn.
- The sleep timer is a row in Settings on both screens (Set opens the choices, the state is under it). The TV
  keeps its chip under the track; the GamePad's now playing has no sleep control. The GamePad's Settings is
  longer than the screen, so a focused row scrolls up clear of the bottom fade.
- GamePad now playing: the title takes up to three lines with an ellipsis, then the artist and the album one
  line each, then the status (two lines at most; "Playing on ..." is sentence case there). A tall block is
  cut at the status first.
- The minimal view (tap the art, or A on it: the art as tall as the view, beside it the bar and previous, play and
  next) is off. Opening the page with `?minimal=1` turns it back on; the page tests cover it that way.
- TV now playing: the art, the title block, the bar, the controls and the chips are one group as tall as the art. The
  chips end on the art's bottom edge, the bar sits just under the middle of the art, and the group's top is set so
  the space from the tab strip's bottom edge to the group equals the space from the group to the bottom of the screen
  (the screen, not the safe area).
- GamePad now playing: the art and the title block sit in the middle of the band between the tab strip and the
  Lyrics glyph; the Lyrics row, bar and controls stay on the bottom edge, 8 px above the safe area's.
- Tabs, on both screens, are icons, and the name shows only on the highlighted tab. Devices isn't a tab: it is a row
  in Settings (Open), the Settings tab stays highlighted while it is up, and B goes back to the row, or to the chip
  it was opened from.
- The GamePad's Play Queue and Devices views drop their title (the active tab says it), which leaves room
  for four queue rows.
- A scroller whose last row can be cut gets a soft fade over its bottom edge (a gradient on the view that
  holds it, since masks are out). The scroller keeps the fade's height as padding at its end so the last
  row clears it. The side queue on the GamePad fades the same way.
- The lyrics box shows whole lines and its top sits on a line's top. Synced lyrics keep the box one height
  for the view and hide the lines under the last one that fits whole, so blank space can sit under it; the
  active line stays near 40% to within a line and is never hidden. Unsynced ones end the box at the last
  line that fits and scroll a line at a time.
  The GamePad shows at least five.
- The pairing panel ("Other ways to connect") keeps 10 px under it on the screen and clear of the steps.

### Lyrics

`LyricsSource` asks spclient's `/color-lyrics/v2/track/{id}` (the base62 id, with `format=json`,
`vocalRemoval=false` and `market=from_token`, `Accept: application/json` and `App-Platform: WebPlayer`)
with the session's login5 token, the same way every other spclient call goes. The service answers a
request it won't take with a 400 and no body; a 400 tries the web player's own image form,
`/color-lyrics/v2/track/{id}/image/{cover url, percent-escaped}` with the same query, and the form that
last answered goes first from then on. Only tracks have lyrics; an episode is "none" without a request.

- The answer is JSON: `lyrics.syncType`, `lyrics.lines[{startTimeMs, words}]` with the times as strings,
  `providerDisplayName`, `language` and `isRtlLanguage`. The colors are ignored. LINE_SYNCED, or any other
  kind with a time on every line, follows the clock. UNSYNCED, or a line missing its time, is plain text.
  Lines out of order are sorted. Lines are kept as the service sends them, masked words included.
- Caps: 256 KiB of answer, 1,000 lines, 400 bytes a line (cut at a character), 64 for the provider,
  times 0 to 24 h. Past the line cap the rest are left out; a time out of range makes it plain text.
- "none": a 204, 403 or 404, an empty answer, no lines, or only music notes and spaces (an
  instrumental). The page says "No lyrics for this song".
- "refused": a 400 on every form. The page says "Spotify turned down the lyrics request". It isn't
  asked again for that track, since the same request gets the same answer.
- Anything else is "error": the page says it's trying again, and the driver asks again 20 s later, twice.
  After that it's "failed" and the page says to play the song again. Neither is cached, so the next play
  asks again.
- The page follows the player's position plus the lead (LYRIC_LEAD_MS) on every path: its timer, which
  fires when the next line is due or after 200 ms, position events and its own seeks. While it plays on,
  the lines go forward one at a time and never back. When the page falls behind (a late timer, the
  clock moving on), the lines it crossed show in order, each for its own gap or 250 ms, whichever is
  less, and at least a frame; a line whose time ended more than 1.5 s ago is passed over. Catch-up lines
  and a line whose next one is within 300 ms get short transitions, and a catch-up line up for under
  150 ms gets none. Only a seek or a load lands on the due line at once: position events carry a `serial` that
  `ConnectDevice` raises on every accepted seek and every playback load, and the page jumps when it
  changes. New lyrics or the view coming back start fresh on the due line.
- The last 4 answers, "none" among them, stay in memory, 96 KiB at most. One bigger than that is shown
  and not kept. Nothing goes to storage.
- A command the page's call took and that then fails sends "commandFailed" with the command's name
  and a reason class (not-playable, no-device, offline, unknown), never the server's text or an id.
  It goes as an event, not in the snapshot, since it's a one-time answer to a call and a page that
  loads later has nothing to show for it. The driver logs `driver: the page's <command> had nothing
  to act on, <reason>` when the device turned it down at once, and `... failed after it was taken,
  <reason>` when connect-state didn't relay it and applying it here failed too.
- `SessionDriver` sends "lyricsState" loading as soon as a track is the playing one, and asks once it has
  stayed so for 1.2 s, so skipping through a queue doesn't ask for each track. The answer waits one step
  of the network thread: if the dealer moved to another track while the request was out, it is dropped.
  The page drops any answer whose `trackId` isn't the playing track too.
- Music videos, with `CONNECT_VIDEO=1`. A track's metadata names its videos in `original_video` (field 38 of the
  Track, a list of gids), which `TrackFiles` reads. `SessionDriver` asks `VideoSource` once a track has stayed the
  playing one for 1.2 s, and sends "videoState" with the track id and none, marked, ready or error. Only ready
  makes the page show Switch to video; marked is a video with no stream here, and is only logged. The app passes
  `VideoSource` no playable check, so nothing is ever ready outside the tests until a check turns a gid into a
  clear stream. The page's `video(true)` is answered with a "videoStream" event ({trackId, url, mime}) for the
  playing track when its state is ready; `video(false)` stops. The page plays the stream muted in its video
  view and moves it to the track's position when it drifts by more than 0.8 s.
- Video probes, both off, for a console run that shows what Spotify says about a song's video. They print
  structure only, behind the `shape:` log prefix, through `Shape.cpp`: a field number, a wire type, a length,
  and a varint's value only under 64. Strings, ids, names, urls and tokens never print, and a key name prints only
  when it is a plain identifier (letters, digits, `_`, `.`, `-`; not an id or a hex run).
  `CONNECT_VIDEO_SHAPE=1` logs (a) every `original_video` message of a marked track whole, so fields the
  parser drops show up, (b) with `CONNECT_VIDEO=1`, the answers to the video gid asked as `spotify:track:` and
  as `spotify:episode:` over the same extended-metadata call, once per marked track and then cached, with each
  entry's status and its `spotify.` type name, and (c) the key names of any string map on the track in the
  transfer's playback, in the connect-state cluster's player state and in the play command's context tracks, once
  per name per session. `CONNECT_VIDEO_TYPES=1` adds `video/episode` and `video/track` after `audio/episode` in the
  device's supported types (field 9 of the capabilities), which the app cannot play, and logs the layout of the
  transfer's playback and of the first player state after it. With both off nothing differs: the PUT is the same bytes
  and no ask is added.
- The video view is full screen by default. `videoState` also carries `fullscreen` (`CONNECT_VIDEO_FULLSCREEN`, on unless 0)
  and `auto`. `SessionDriver` notes when a page command (next, previous, play context, play queued) last changed the
  track, and a track that begins more than 10 s after that says `auto: true`: a transfer, the phone, the queue running
  on. The page opens the video by itself for a ready, auto track, and when playback comes back from another device,
  unless the user left the video for that track, a menu or a text field is up, or the screen isn't the main one. A
  skip made inside the video carries on into the next track that has one. Full screen is CSS: `#vid-body` goes
  `position: fixed` over the whole page, past the safe area, and the controls, the track info and their scrims lay
  over it inside the safe area. The `<video>` box is the whole page there, so the engine's hole covers the whole
  screen on both. Windowed, `#vid-body` is the largest 16:9 box that fits under the head, centered, and the transport and the chips stack in two rows inside it. On the TV the Switch to video pill is right aligned with the info column, the edge the heart and the track time end on. The overlays hide 3 s after input while it plays and stay up paused or with a menu open. A tap on
  the bare picture shows them or hides them; a pointer that moves onto it only shows them. B leaves full screen
  first. The Exit full screen icon is in the track info strip and the Full screen icon in the windowed head. The TV picture is drawn into a 1280x720 buffer on 720p and 1080p sets, so the picture is not native 1080p.
- The page runs its own clock from the position events while synced lyrics are on screen and the state
  is playing. Position events reach the page late by a varying amount, up to about 500 ms when one waits
  behind a line change, so one that puts the clock behind moves it forward, and the clock goes back only
  when three in a row put it more than 40 ms ahead, by the smallest of the three. A correction is spread
  over 500 ms, a step back over twice its size if that's longer. A step forward past 250 ms or back past
  1.5 s is set at once. A pause keeps the position it got to, and the next position event or seek sets
  it again.
- At each track change the page logs `page: lyrics summary:` with the lines shown in order, how many of
  them caught up, passed over, seeks landed, events behind the line on screen (held), the latest a line
  started, and the page clock's largest error at a position event. It logs the first 12 lines of a song
  and up to 36 more that start 150 ms late or later. The active line sits at 40% of the list's
  height and its neighbors are dimmer and smaller. The GamePad shows the same list.
- `CONNECT_LYRICS=0` asks for none, and the page says there are none.
- The idle screensaver card follows the track only; lyrics don't change it.

### Slots

Scrobbling isn't built. It would hang off the player's "track started", "track ended" and
"position" events, and would bring its own capability name beside `connect` so the page can ask for it.

### HOME

A ProcUI release stops every audio voice, so music stops at HOME. The player sees the voices lose the
foreground, the device pauses and says so to the phone, and coming back plays again. A track paused before
HOME stays paused. No background playback is promised. A console test will say what the system allows.

## The pressed look

On the GamePad, a finger down on a button, tab, pill or row darkens it and shrinks it to 0.97 within 60 ms, and it takes 120 ms to come back when the finger lifts, slides off, or turns into a scroll. `pressed.js` does it: it puts `pressed` on the element, then `press-out` for the way back, and page.css has the two rules. The engine sends the GamePad's touch as mouse events, so the script listens to those and to touch events, and it only acts in the GamePad layout. Only the element's own box changes.

## Drag scrolling

A finger on the GamePad goes through the shared gesture layer (`webkit/present/PageGestures.h`): past
13 px on either axis it's a drag, and each step after that reaches the page as a wheel event at the
finger. The lists clip with overflow hidden, so page.js's wheel handler scrolls them: a `.scroll` box
takes the down part of a step and a `.shelf` the sideways part. A step that goes more sideways than
down over a box that only scrolls down moves it by its down part. A step the box can't take, at an
end, isn't marked as taken, and the engine counts it as moving nothing, which stops a glide there.

ConnectU turns on two of the layer's app settings. The move that takes a drag past the slop scrolls
by what it went past the slop, so a first move that comes in one lump from a slow loop pass isn't
lost (`CONNECT_FLING=0` drops it as the other apps do). Each drag gets a `gestures: drag of` line
with its distance, time, lift speed, glide, how many scrolls moved something, the biggest step, and
the loop passes' longest and mean gap while it ran.

A lift's glide speed is the line through the stylus's points of the last 30 ms, and 0 when it was
held still for the last 40 ms, from GamePadInput, as in Biscotti Web. Biscotti Web's edge guard only
works for a drag that scrolls the page itself, so here the page not taking a step at an end does
that job.

## Emoji

The fonts have no emoji glyphs, so the page takes them out of everything the bridge hands it: the snapshot and every event's detail go through `emoji.js` (`webkit/webshared/emoji.js`, a copy `scripts/check-shared-web` keeps equal) before anything reads them, and the Miiverse post text goes through it too. Text symbols the fonts draw (the copyright sign, arrows, card suits) stay, and the spaces a removed emoji leaves fold into one.
