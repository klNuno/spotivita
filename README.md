<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/logo-dark.svg">
  <img src="docs/logo-light.svg" width="150" alt="">
</picture>

# Spotivita

A Spotify player for the PS Vita.<br>
Your playlists, search, synced lyrics and Spotify Connect, streamed on the console itself.

[![Download spotivita.vpk](https://img.shields.io/badge/Download-spotivita.vpk-1ed760?style=for-the-badge&labelColor=121212)](https://github.com/klNuno/spotivita/releases/latest/download/spotivita.vpk)

[![Latest release](https://img.shields.io/github/v/release/klNuno/spotivita?label=release&color=1ed760)](https://github.com/klNuno/spotivita/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/klNuno/spotivita/total?color=1ed760)](https://github.com/klNuno/spotivita/releases)
[![CI](https://github.com/klNuno/spotivita/actions/workflows/ci.yml/badge.svg)](https://github.com/klNuno/spotivita/actions/workflows/ci.yml)

![A tour of Spotivita: a playlist, the player, synced lyrics and the Aero theme](docs/demo.webp)

</div>

> [!WARNING]
> Spotivita is experimental, and it needs Spotify Premium.
>
> Even with Premium, your songs may not play. Spotify is closing players like
> this one to [newer accounts](https://github.com/librespot-org/librespot/issues/1649),
> and to some older ones too ([one from 2020](https://github.com/klNuno/spotiPSP/issues/7)).
> Nobody has found a way around it. You would still sign in and browse, then
> Spotivita says that Spotify refuses the songs.
>
> Spotify has not approved this program: use it at your own risk.

Tried it? [Tell us how it went](https://github.com/klNuno/spotivita/issues/new/choose),
even when everything worked. It was made on one PS Vita, so every other console,
router and account teaches us something.

## What you need

- A PS Vita with [HENkaku or Enso](https://vita.hacks.guide) and VitaShell,
  and "Enable Unsafe Homebrew" turned on in HENkaku Settings.
- Spotify Premium, and rather an old account: see the warning above.
- Wi-Fi. Songs are streamed, nothing is kept for offline listening.

## Install

1. Download [spotivita.vpk](https://github.com/klNuno/spotivita/releases/latest/download/spotivita.vpk)
   and install it with VitaShell. Its TITLEID is `SPOTIVITA`, so it sits next
   to an existing CSpot install instead of replacing it.
2. Open Spotivita and choose Get a code, or press triangle.
3. Scan the QR code with your phone, or visit
   [spotify.com/pair](https://spotify.com/pair) and enter the code shown on the
   Vita.

You can also sign in from the Spotify app. On the same Wi-Fi, open its device
picker and select Spotivita.

After a successful login the Vita saves reusable credentials. Keep
`ux0:data/cspot/authBlob.json` private. Unlink the account in Settings
before sharing the console. Each installation keeps its own device ID.

To update, install the new VPK over the old one: the account and the settings
stay. A minute after it starts, Spotivita asks GitHub once whether a newer
version is out, and tells you. Settings has a button to ask again.

## Pictures

| Player | Synced lyrics |
| --- | --- |
| ![Large cover, seek bar and controls, on a page tinted by the cover](docs/player.png) | ![Lyrics with the current line highlighted](docs/lyrics.png) |

| Home | A playlist |
| --- | --- |
| ![Home shortcuts next to the song playing](docs/home.png) | ![Songs of a playlist with sort, filter and shuffle](docs/playlist.png) |

| Search | An artist |
| --- | --- |
| ![Search results with songs, artists, albums and playlists](docs/search.png) | ![Artist page with popular songs](docs/artist.png) |

| Queue | Equalizer |
| --- | --- |
| ![The queue, each song to come with a handle to move it](docs/queue.png) | ![Eight presets above five bands](docs/equalizer.png) |

| Aero theme | An artist in Aero |
| --- | --- |
| ![A record in its jewel case beside the song, between two bars of black glass](docs/aero.png) | ![An artist page on a white sheet beside the record](docs/aero-library.png) |

| Light theme | Lyrics in the light |
| --- | --- |
| ![An artist page on white panels with dark text](docs/light.png) | ![Lyrics on a page tinted by the cover, a line chosen with the D-pad](docs/light-lyrics.png) |

They come from the app in the [Vita3K](https://vita3k.org) emulator, with a
made-up library.

## Controls

| Action | Touch | Buttons |
| --- | --- | --- |
| Open the full player | Tap the song at bottom left, or Now playing in Aero | Square |
| Play or pause | Tap the play button | START |
| Previous or next | Tap either side of Play, or swipe the cover | L or R |
| Move through a list | Swipe up or down, on the screen or on the rear touch pad | D-pad or left stick to select, right stick to scroll |
| Open the song menu | Tap the three dots | Triangle on a song |
| Play from a line of the lyrics | Tap the line | D-pad to choose it, then confirm |
| Return | Tap Back or the down arrow | Cancel (usually circle) |
| Switch views | Tap a shortcut | SELECT cycles through Library, Search, Settings, Queue and Lyrics |

The rear touch pad scrolls, so your fingers leave the screen free. In Settings
it can also take gestures (swipe sideways for the next or previous song, tap
twice to pause, tap with two fingers for the full player) or do nothing.

Drag the seek bar to move within a song. The expanded player gives you a
longer bar, larger buttons and direct access to Queue and Lyrics. Press
square and SELECT together to turn the display off.

## What it does

### Library

- Home starts with what your account played last, on any device.
- The heart adds the song to Liked Songs on your account, or takes it out.
  Up to version 0.2.0 it kept a list on the Vita instead: that list is no
  longer shown and was never sent, so press the heart again on those songs.
- Your playlists and folders follow the order Spotify shows them. The list
  opens at once from a cache and refreshes in the background at each launch.
- Playlists load whole. A 3800-song playlist lists every title in about 3
  seconds the first time, then opens at once. Each one shows its song count
  and total length.
- Sort a playlist by title, artist, album, date added or duration, either way.
  Each playlist keeps its sort. The filter keeps the songs whose title, artist
  or album match what you type.
- Shuffle play, a button that scrolls to the song playing, and a fast-scroll
  thumb that shows the letter, date or position under your finger. The right
  stick scrolls faster the longer you hold it.

### Search and browsing

- Search for songs, artists, albums and playlists. The first page shows a few
  of each, with the top artist first when it matches. A chip opens one kind
  with every result, a page at a time.
- Artist pages list popular songs, albums, singles and EPs, compilations,
  "Appears on", playlists and similar artists. Each section has a "See all"
  page, and the artist plays in order or shuffled.
- Albums and public playlists open like your own playlists, with their cover,
  sort and filter. Browsing never adds anything to your account: only the heart does.
- Every song has a menu (the dots, or triangle on the row) that adds it to the
  queue or to Liked Songs, or goes to its album or one of its artists. On the player,
  the cover and the title open the album and the artist line opens the artist.
  OLED also has Album and Artist buttons below the cover.

### Playback

- Queue shows the list started on this Vita. Tap a row to jump to a song. Drag
  the three lines at its right to move it. Its menu moves it with the D-pad, or
  removes it.
  "Add to queue" in the menu of a song plays it after the current one, behind
  those you added before.
  The player prepares the next track while the current one is playing.
  Slow downloads and transitions between queue windows can still leave a gap.
- Lyrics highlights each line when Spotify supplies timing. Scroll them and
  tap a line to play from there. Some tracks have plain text or no lyrics.
- Headphones that come out, wired or Bluetooth, pause the music.
- A song that Spotify refuses to this account is skipped. After three in a
  row the player stops and says why. Press play to try again.
- Play, pause, next, previous, seek, shuffle and repeat, handled on the Vita.
  Previous restarts the song after its first 3 seconds, like Spotify.
- The console's volume buttons set the level. The app plays at full until the
  volume is moved from the Spotify app, and says so.
- A sleep timer stops the music after 15 minutes, 30 minutes, 1 hour, at the
  end of the song or at the end of the playlist.
- An equalizer in Settings: five bands of 12 dB each way, and eight presets.
- Audio quality in Settings: Low (96 kb/s), Normal (160 kb/s) or Very high
  (320 kb/s, the default).
- "Same loudness for every song" in Settings turns the loud ones down, with the
  level Spotify stores in each file. Off by default.
- Press the PS button and the music keeps playing, screen off included. The
  interface stops drawing while it is in the background.
- Wi-Fi off at launch or lost mid-song: the app keeps retrying, at most 5
  seconds apart, and picks the song up again once it reconnects.

### Spotify Connect

- The Vita shows up in the device list of the Spotify app, so your phone can
  drive it.
- One device plays at a time, like Spotify. Start a song on your phone and the
  Vita pauses. Start one on the Vita and the phone pauses.
- While another device plays, the Vita shows its song and controls it: play,
  pause, next, previous and seek. "Play here" moves the music to the Vita at
  the same spot.

### Display

- Three themes in Settings: OLED black, Light and Aero. The choice survives a
  restart.
- OLED black is the default, and Light has the same layout. The library sits on
  the left, the current song on the right and the playback controls along the
  bottom.
- Tap "Try Aero" before signing in or pick Aero in Settings. The tabs move to
  the top, the song sits in a jewel case whose disc turns while it plays, and
  the controls line up on a bar of black glass.
- The player uses built-in fonts for Latin, Greek and Cyrillic. Japanese,
  Chinese and Korean characters load on demand from the Vita's system fonts.
- It draws with vita2d and precompiled shaders, so `libshacccg.suprx` is not
  needed.

- Settings shows the version, and tells when a newer one is out here. The
  question is asked when you open Settings, never at launch.

## When something goes wrong

- "Spotify refuses audio keys to this account": it is not Premium, or Spotify
  refuses it in this kind of player. Another program built on librespot would
  get the same answer.
- The phone does not list Spotivita: a guest network hides devices from each
  other. Use the main one, or sign in with a code.
- Anything else: `ux0:data/cspot/log.txt` tells what happened. Each start erases
  the one before, so copy it with VitaShell before you open Spotivita again, and
  attach it to a [bug report](https://github.com/klNuno/spotivita/issues/new?template=2-bug.yml).
  It holds the titles played and the names of your Spotify devices, never your
  account. Never send `authBlob.json` or a crash dump: they open your account.

## Status

The Linux tests run the VPK in Vita3K with a local profile, sample songs and
no Spotify account. They check the interface, pairing flow, persistence, TLS
and simulated failures. Sound, Wi-Fi recovery and Spotify Connect are checked
by hand on a console.

Each CI run on `master` also attaches a build as the `spotivita-vpk` artifact
(Actions tab, GitHub login needed).

## How it talks to Spotify

- cspot keeps the session with Spotify's access point, streams and decodes the
  audio (Ogg Vorbis), and answers Spotify Connect.
- Playlists, song names, albums and the album and artists of a song come from
  spclient. Search and artist pages use the same GraphQL endpoint as the web
  player.
- The public Web API answers 429 to every request from this client, so nothing
  depends on it. When you play a song, the Vita builds the queue itself and
  hands it to cspot.
- Search and artist pages send query hashes taken from the web player. When
  Spotify rotates them, those pages show "Spotify changed its API" until the
  app is updated.

## Building

On Linux x86-64, install Git, curl, tar, xz, Python 3 and uv. The script
downloads the pinned VitaSDK and packages into `build/host`, checks their
hashes and builds `build/release/spotivita.vpk`.

```shell
git clone https://github.com/klNuno/spotivita.git
cd spotivita
tools/linux-build.sh release
```

With your own [VitaSDK](https://vitasdk.org), install vita2d, imgui-vita2d,
FreeType, bzip2, PNG, libjpeg-turbo, zlib and taiHEN. The host needs CMake,
protoc and Python with protobuf and setuptools. Run `tools/submodules.sh`,
then `cmake -S . -B build && cmake --build build`. CMake downloads the pinned
sources of curl and mbed TLS. The VPK includes the [GPLv3 license](LICENSE) and
[third-party notices](notices).

## Testing without the console in your hands

A devkit build adds a TCP server on port 2138. It returns the app state as
JSON and takes taps, swipes, buttons, screenshots, logs, file transfers and
eboot hot swaps. It can read and write files on the console, so release builds
leave it out.

```shell
cmake -B build/dev -DSPOTIVITA_DEVKIT=ON && cmake --build build/dev
python tools/vitactl.py find                 # finds the Vita on your /24
VITA_HOST=<vita-ip> python tools/vitactl.py deploy build/dev/eboot.bin
VITA_HOST=<vita-ip> python tools/vitactl.py "state; tap 660 492; shot s.png"
```

- `tools/vitasetup.py` prepares a console once. Open VitaShell, press SELECT
  to start its FTP server, run the script, then reboot. It installs
  [vitacompanion](https://github.com/devnoname120/vitacompanion), which serves
  FTP, takes launch, quit and reboot commands, and keeps the Vita awake. It also
  copies the dev build over the installed app, or leaves the VPK in
  `ux0:data/spotivita/` for VitaShell when the app is not installed yet. After
  that, `vitactl deploy` works even when the app has crashed.
- The [Linux test loop](tools/vita3k/README.md) runs offline on a private
  display. Use `bash tests/run.sh` for the host tests.
- `tools/vita3k` also runs the build in Vita3K on a hidden Windows desktop,
  with no window on your screen. `tools/vita3k/login.py` logs the emulator in
  without a phone. Details are in [tools/vita3k/README.md](tools/vita3k/README.md).
- `vitactl netdrop` cuts the link to Spotify's access point the way a Wi-Fi
  loss does, and `netdrop write` makes the next send fail.

## Contributing

Results from other consoles, bug reports and fixes are all welcome:
[CONTRIBUTING.md](.github/CONTRIBUTING.md) says how. For a security problem, see
[SECURITY.md](.github/SECURITY.md).

## Credits

- [cspot_vita](https://github.com/michal4132/cspot_vita) by Michał Bogdziewicz,
  the project Spotivita started from.
- [VitaSpotify contributors](https://github.com/ohquebacan/vitaspotify) for
  the pairing reference (MIT).
- Font Awesome Free 5.15.4 (SIL OFL 1.1) and FreeType.
- [feelfreelinux](https://github.com/feelfreelinux) and contributors for cspot.
- [go-librespot](https://github.com/devgianlu/go-librespot) by devgianlu and
  contributors, for the proof of work of the sign-in (GPL-3.0), and
  [librespot](https://github.com/librespot-org/librespot) (MIT).
- The vitasdk, vita2d, Dear ImGui and vitacompanion projects.
- [Plus Jakarta Sans](https://github.com/tokotype/PlusJakartaSans) (OFL) and
  [Roboto](https://github.com/googlefonts/roboto) (Apache License 2.0, see
  `common_data/Roboto-LICENSE.txt`).

## Disclaimer

Using this code to connect to Spotify's API may be prohibited by their terms of
service. Use at your own risk. The developers are not responsible for any
negative consequences, including account closure.

Spotivita is an unofficial project. It is not affiliated with, endorsed or
sponsored by Spotify AB or Sony Interactive Entertainment. Spotify, PlayStation
and PS Vita are trademarks of their respective owners.
