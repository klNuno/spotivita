# Contributing

## Without writing code

Spotivita was made on one PS Vita. The rest was only seen in an emulator, which
does not show how good the Wi-Fi, the sound or the touch of a real console is.
[Tell us how it went on yours](https://github.com/klNuno/spotivita/issues/new?template=1-feedback.yml),
even when everything worked. The PS TV, unusual routers and new accounts teach
us the most.

## Build and run

The README has the [build](../README.md#building), on Linux x86-64. For a
change you want to see, use the development build:

```sh
tools/linux-build.sh dev                # build/dev/spotivita.vpk
```

You need neither a PS Vita nor a Spotify account to work on it. The emulator
installs itself into `build/host`, and `player.py` walks through the app with
an invented library:

```sh
py=build/host/python/bin/python
"$py" -B tools/vita3k/linux.py setup    # once
"$py" -B tools/vita3k/player.py         # its pictures land in build/captures
```

It needs a display with Vulkan: see [the test loop](../tools/vita3k/README.md).
On a real console, `tools/vitactl.py deploy` replaces the program over Wi-Fi.

| Folder | |
| --- | --- |
| `src`, `include` | The program: screens, network, touch, sound output |
| `patch` | Files that replace those of cspot, the Spotify protocol and the player |
| `support` | What cspot needs around it: cryptography, the server phones talk to, threads |
| `cspot` | cspot itself, a submodule. Never commit a change there, use `patch` |
| `tests` | Tests that run on your computer |
| `tools` | Build, emulator checks, remote control of a console, pictures |

## Before a pull request

CI runs the linters and the tests of `tests`, then builds the VPK. It does not
run the emulator, so run the checks that match your change yourself:

```sh
./lint                                  # needs cpplint and cppcheck
bash tests/run.sh && bash tests/playback/run.sh
```

Say what you tested, and where. "Emulator only" is a good answer; "it works"
without a console is not.

There is no formatter: keep the style of the lines around yours.

## What a change has to respect

- The sound comes first. Nothing on the screen may make it stop.
- Name the stack size of every thread. The PS Vita gives 4 KB otherwise, and
  the emulator does not notice when a thread runs over it.
- Everything works by touch and with the buttons alone.
- OLED black is the default. A change of the interface also has to look right in
  Light and Aero.
- Certificates are always checked, and nothing that opens an account reaches a
  log.
- The development server stays out of release builds: it reads and writes files
  over the network.
- Pictures use invented songs, never someone's library or real covers.

## What is welcome

- Bug fixes, with a test when the bug can be reproduced in one.
- Results and fixes for the PS TV and the consoles we have not tried.
- Less memory, less battery, a faster start, with the numbers before and after.

Not welcome: anything that downloads or keeps songs, or that gets around
Premium. Open an issue before you write a new feature.

By sending a change you agree to license it under GPL-3.0, like the rest.
