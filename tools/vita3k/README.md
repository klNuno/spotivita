# Vita3K test harness

## Linux x86-64

Use a private 960x544 X11 or Xwayland display with Vulkan, xwininfo and
an available loopback port 2138. The TLS test uses OpenSSL on the host and
port 14433. The emulator's audio is muted. The first setup downloads the
Vita3K continuous AppImage and the official system and font firmware packages.
Keep the extracted files in the ignored `build/host` folder. Firmware and
system fonts are never packed with the application.

```sh
tools/linux-build.sh dev
py=build/host/python/bin/python
"$py" -B tools/vita3k/linux.py setup
"$py" -B tools/vita3k/linux.py smoke
"$py" -B tools/vita3k/player.py
"$py" -B tools/vita3k/access_point.py
tools/linux-build.sh probes
"$py" -B tools/vita3k/faults.py
"$py" -B tools/vita3k/tls.py
tools/linux-build.sh release
"$py" -B tools/vita3k/linux.py release
```

These commands use a separate portable profile, replace the installed test
application and refuse a profile with saved credentials. Run one instance
at a time. `player.py` starts with a fresh data folder and restores the
previous one afterwards. The loopback marker disables LAN discovery and
selects a fake pairing transport. The sample code cannot sign in.

To check the theme by hand, open the player with `vitactl.py ui screen playback`
and load the sample catalog with `vitactl.py ui fixture`. Open Queue and tap
the mini player. Close it with the down arrow. Tap Settings, choose Aero,
then open Lyrics. The highlighted line should match the paused position.
Press square to expand the player using the buttons. The focus starts on
Play. Down and confirm opens Queue. The display shortcut, square + SELECT,
must leave the player layout unchanged.

`showcase.py stills` and `showcase.py film` make the pictures and the clip of
the project page, with a made-up library and sleeves drawn by `sleeves.py`.
They land in `build/captures` as `page-*.png` and `demo.webp`: look at them,
then copy them to `docs/`. The clip needs ffmpeg.

![A tour of the player filmed in Vita3K](../../docs/demo.webp)

PNG captures and logs go in `build/captures`. The harness fails ordinary
runs on invalid guest accesses or GXM errors even if the UI still works.
The probes build is only for the emulator. Each deliberate failure gets
a separate process. The test checks a refused local connection, a 600 MiB
allocation, an unmatched endScene and a write to address zero. It then
decodes a song on a cspot thread and compares the stack used with the stack
given, because Vita3K does not stop a thread that overflows and the console
does. `faults.py` needs ffmpeg for that song. `access_point.py` plays
Spotify's access point on this machine, with a made-up account: it checks
which credentials the app saves and logs in with again. The TLS
test changes the CA file in the disposable install to check a local server
with a valid, untrusted or mismatched certificate.

### Console acceptance

Install the VPK in VitaShell. For dev builds use a trusted network only.
With vitacompanion running, set `VITA_HOST` to the console and run
`python3 tools/vitactl.py deploy build/dev/eboot.bin`. The setup script
`tools/vitasetup.py` changes the plugin configuration. Check the existing
installation before using it. Use the release VPK after testing.

- Check code sign-in, restart and phone handover in both directions.
- Listen across two tracks of a continuous album. Try pause, seek and rapid
  skips. Check the screen turns off with square + SELECT and audio continues.
- Disconnect Wi-Fi during playback for 10 seconds, then for a minute. Check
  that controls still respond and playback returns when the network does.
- If the app hangs or crashes, use FTP before relaunching it. Copy
  `ux0:data/cspot/log.txt` and any `ux0:data/psp2core-*.psp2dmp`. Keep PrincessLog output if available.
  A restart truncates the log. Treat logs and dumps as private.

## Windows

`vita3k.ps1` installs a VPK into the Vita3K emulator, boots it by TITLE ID, saves a 960x544 PNG of the emulated screen and stops the emulator. It runs without any window on the user's screen, so it can be used while someone works on the same PC.

### Usage

```powershell
pwsh -File tools/vita3k/vita3k.ps1 setup                      # once; safe to re-run
pwsh -File tools/vita3k/vita3k.ps1 install build/spotivita.vpk
pwsh -File tools/vita3k/vita3k.ps1 run VITA3KTST -Seconds 5
pwsh -File tools/vita3k/vita3k.ps1 shot out/screen.png
pwsh -File tools/vita3k/vita3k.ps1 stop

# or all four steps in one call (always stops the emulator at the end)
pwsh -File tools/vita3k/vita3k.ps1 smoke build/spotivita.vpk out/screen.png
```

`status` prints the running instance and its windows. Options: `-Renderer Vulkan|OpenGL` (default Vulkan), `-Root <dir>` (default `.vita3k` at the repo root, or `$env:VITA3K_ROOT`), `-BootTimeout <s>`, `-LogLimitMB <n>` (default 256), `-Update` (setup re-downloads Vita3K), `-PrintWindow` (shot, diagnosis only).

## How it works

- Install layout: `<Root>/bin` holds the Vita3K Windows build (continuous release). An empty `bin/portable` folder switches Vita3K to portable mode, so config, the emulated file system (`portable/fs/ux0`, `vs0`, `sa0`), logs and screenshots stay under it. `<Root>/firmware` keeps the PUP files, `<Root>/run/state.json` the running pid.
- `setup` downloads Vita3K and the firmware (`PSVUPDAT.PUP` 3.74 and the font package `PSP2UPDAT.PUP`, both from Sony's update servers), installs them with `Vita3K.exe --firmware`, then writes `portable/config.yml`: welcome dialog, update check, Discord and the missing-firmware prompt off, audio volume 0, v-sync off, screenshot format PNG, screenshot hotkey F9. It also sets `confirmExitApp=false` in `portable/gui-configs/CurrentSettings.ini` so closing never asks a question.
- Every Vita3K process is started with `CreateProcess` on a separate desktop created by `CreateDesktop` (`vita3k-harness`), suspended, then given BelowNormal priority and affinity `0xAAAA` before it resumes. The environment carries `SDL_AUDIO_DRIVER=dummy` (Vita3K has no null audio backend). Windows on that desktop are never shown and cannot take focus.
- `install` runs `Vita3K.exe <file.vpk>`. Vita3K installs the archive before its GUI starts, then boots the app; the harness waits for `ux0/app/<TITLEID>/eboot.bin` and the first window, then stops it. The TITLE ID comes from `sce_sys/param.sfo` in the VPK. The old app folder is deleted first (Vita3K replaces it anyway; save data is kept).
- `run` starts `Vita3K.exe -B <renderer> -r <TITLEID>` and waits for the game window, whose title contains `(<TITLEID>)`.
- `shot` posts F9 key down/up to the game window. Vita3K then reads the guest frame back from the renderer and writes a PNG under `portable/screenshots`, which the harness moves to the requested path and checks for 960x544.
- Every start also launches a small watcher on the same hidden desktop. A guest stuck in a faulting loop makes Vita3K log the same exception without end (30 GB in three minutes once); past `-LogLimitMB` the watcher kills Vita3K, trims `vita3k.log` to the limit (the first faults are at the top) and writes `run/log-overflow.txt`.
- `stop` posts `WM_CLOSE` to the main window, which ends the app and exits. After 15 s it kills the process. The hidden desktop disappears when the last process on it exits.

## Limits

- Use Vulkan. With OpenGL the game runs at 60 FPS on the hidden desktop but the native screenshot comes back all black.
- `-PrintWindow` (`PrintWindow` with `PW_RENDERFULLCONTENT` from a thread attached to the hidden desktop) returns a blank white image for both backends. It is kept only for diagnosis.
- Window handles on the hidden desktop are invalid (error 1400) for threads on the user's desktop. Messages are posted from a worker thread that called `SetThreadDesktop`.
- Vita3K buffers its log file (`portable/vita3k.log`), so the log is complete only after the process exits. The harness waits on files and windows, not on log lines.
- One instance at a time. `run` refuses to start while `state.json` points at a live Vita3K.
- The first `--firmware` call in a fresh portable folder can fail in logging init (`boost::filesystem::create_directories: Invalid argument`). `setup` retries once.
- No input injection from the harness itself. Taps, swipes and buttons go through the app's devkit server (`tools/vitactl.py`, see below).
- While the system IME is open, Vita3K's native screenshot times out. Drive search with `vitactl.py ui search <query>` instead of the keyboard.
- The guest framebuffer (`sceDisplayGetFrameBuf`) stays black: Vita3K renders on the host. `vitactl.py shot` says so; use `vita3k.ps1 shot`.

## Networking

Guest BSD sockets (`sceNetSocket`, `sceNetBind`, `sceNetListen`, `sceNetAccept`) map one to one onto host WinSock sockets (`vita3k/net/src/posixsocket.cpp`); addresses and ports are copied without translation. A guest server bound to `INADDR_ANY:2138` listens on the host's `0.0.0.0:2138`, so `127.0.0.1:2138` on the host reaches it. On Windows a first listen on a non-loopback address by a new executable can raise the Windows Defender Firewall prompt on the user's desktop, so the app has a loopback mode: with `ux0:data/cspot/loopback` present (create it under `portable/fs/ux0/data/cspot/`), the devkit server and the one that phones sign in with (port 2137) bind `127.0.0.1`, and nothing announces the console on the network.

Vita3K's `sceNetAccept` writes the peer address unconditionally: `accept(fd, NULL, NULL)` crashed the emulator itself (host write at 0x0) on the first connection. Pass real out-parameters.

## Driving the app

A devkit build (`cmake -DSPOTIVITA_DEVKIT=ON`) serves port 2138; `tools/vitactl.py` talks to it:

```powershell
pwsh -File tools/vita3k/vita3k.ps1 install build/dev/spotivita.vpk
pwsh -File tools/vita3k/vita3k.ps1 run SPOTIVITA -Seconds 6
python tools/vitactl.py wait 15
python tools/vitactl.py "ui screen playback; press select; state"
pwsh -File tools/vita3k/vita3k.ps1 shot out/search.png
pwsh -File tools/vita3k/vita3k.ps1 stop
```

Without a Spotify login (Zeroconf needs a phone on the LAN), `ui screen playback` shows the player UI so layout and navigation can still be checked.

## Logging in without a phone

`python tools/vita3k/login.py` writes `ux0:data/cspot/authBlob.json` in the emulator, so the app boots logged in and every network flow (library, search, playback) runs in Vita3K. It prints a Spotify authorize URL; log in from a browser on the same PC and the redirect to `127.0.0.1:5588` comes back on its own. From another device, paste the dead `127.0.0.1` address into `tools/vita3k/redirect.txt` instead. The code is traded for a token, librespot (`cargo install librespot`, or `LIBRESPOT=<path>`) turns it into reusable stored credentials, and the script converts them to the app's format. It prints no secret. The same file copied to `ux0:data/cspot/` on a console skips Zeroconf there too.

Audio goes to SDL's dummy driver, so playback is silent; `state` shows the position moving.
