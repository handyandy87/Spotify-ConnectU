# Spotify ConnectU

Spotify ConnectU turns your Wii U into a speaker in Spotify's device list. Pick it on your phone,
and the music plays on both the TV and the GamePad.

![A song playing, with its controls](docs/screenshots/now-playing.jpg)

![Lyrics in time with the song](docs/screenshots/lyrics.jpg)

![A playlist open in Browse](docs/screenshots/playlist.jpg)

## What it does

- Plays songs, podcasts, and audiobooks sent from any Spotify app on your account.
- Lets you browse your library and playlists, and search, right on the console.
- Lets you edit the queue, and your phone sees the changes.
- Shows lyrics in time with the song.
- Moves playback to and from your other devices.
- Includes a sleep timer and a screensaver.

## What you need

- A Wii U with Aroma.
- A network connection. Your phone has to be on the same network the first time.
- Spotify Premium.

## Install

1. Download `SpotifyConnectU.wuhb` from this repo's Releases.
2. Copy it to `sd:/wiiu/apps/`.
3. Open Spotify ConnectU from the Wii U Menu, then pick **Nintendo Wii U** in Spotify on your phone.

## Controls

| Button | What it does |
|---|---|
| D-pad, A | Move and select |
| B | Back |
| + | Play or pause |
| L / R | Previous or next track |
| ZL / ZR | Skip 15 seconds back or forward |
| X | Like the song |
| Y | Search |
| HOME | Leave the app |

Touch works everywhere too.

## If something goes wrong

- **Log:** `sd:/wiiu/spotifyconnectu/log.txt`.
- **Reset:** close the app and delete `sd:/wiiu/spotifyconnectu/data/`. To sign out, press Forget in
  Settings.
- **Never share `credentials.bin` or `data/`, or a zip of the whole folder.** `credentials.bin`
  holds your saved Spotify sign-in. It's as good as a password, and anyone with your SD card can use
  it.

## More

- [Using it](docs/using.md): every screen, button, and feature.
- [Settings](docs/settings.md): the Settings tab and `env.txt`.
- [Files, sign-in and log](docs/log.md): what's on the SD card and what to send with a bug report.
- [Building](docs/building.md): building the app, tests, and the source layout.

## Credits

| Project | By | What it's used for |
|---|---|---|
| [librespot](https://github.com/librespot-org/librespot) | Paul Lietar and the librespot contributors | The reference for Spotify's protocol |
| [go-librespot](https://github.com/devgianlu/go-librespot) | devgianlu | A second reference for the protocol |
| [stb_vorbis](https://github.com/nothings/stb) | Sean Barrett | Decoding Ogg Vorbis music |
| [Figtree](https://github.com/erikdkennedy/figtree) | Erik Kennedy | The font |
| [webkitty](https://github.com/jacadcaps/webkitty) | jacadcaps | The WebKit port the engine is built from |
| [WebKit](https://github.com/WebKit/WebKit) | The WebKit project | The web engine under webkitty |
| [moonlight-wiiu](https://github.com/GaryOderNichts/moonlight-wiiu) | GaryOderNichts | The H.264 video decoding code |
| [Moonlight Embedded](https://github.com/moonlight-stream/moonlight-embedded) | Iwan Timmer and the Moonlight project | What moonlight-wiiu is a port of |
| [FFmpeg](https://github.com/FFmpeg/FFmpeg) | The FFmpeg project | Decoding AAC and MP3 sound |
| [curl](https://github.com/curl/curl) | Daniel Stenberg and contributors | Network requests |
| [OpenSSL](https://github.com/openssl/openssl) | The OpenSSL Project | Secure connections |
| [wut](https://github.com/devkitPro/wut) | devkitPro and the wut authors | The Wii U toolkit the app is built with |
| [CafeGLSL](https://github.com/Exzap/CafeGLSL) | Exzap | Compiling the shaders when the app is built |
| [Aroma](https://github.com/wiiu-env/Aroma) | wiiu-env | The homebrew environment the app runs in |

`NOTICE` has the rest, with versions and licenses.

## Built with AI assistance

Written with Claude, and reviewed and tested before anything shipped.

## License

GPL-3.0, see `LICENSE`. `NOTICE` lists the third-party parts. This is an independent project, not affiliated with, endorsed by or sponsored by Spotify AB. Wii U is a trademark of Nintendo Co., Ltd.
