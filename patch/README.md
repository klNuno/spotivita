These files replace files of [cspot](https://github.com/feelfreelinux/cspot) when
CMake configures the build, and those of `tremor` stand for files of
[Tremor](https://github.com/anszom/jl-tremor). cspot is Copyright (C) 2020
feelfreelinux and alufers, GPL-3.0-or-later.

They were changed for the PS Vita from June to December 2026. `git log -- patch`
gives the date and the author of each change, and CMakeLists.txt says why each
file is here.

## Without bell

This version of cspot needs the library [bell](https://github.com/feelfreelinux/bell),
which has no licence. Nothing of it is here, and `tools/submodules.sh` does not
fetch it. The folder `support` stands for it:

- `JSONObject`, `AudioSink.h`, `platform/WrappedMutex.h` and
  `platform/WrappedSemaphore` are cspot's own, from
  [`fe14a05`](https://github.com/feelfreelinux/cspot/tree/fe14a05), its last
  version that held them (GPL-3.0-or-later). The sound comes in a plain buffer
  now, and a wait can have a limit.
- `Crypto`, `HttpServer`, `NanoPBHelper.h`, `Queue.h` and `Task.h` were written
  for Spotivita and spotiPSP in December 2026.
