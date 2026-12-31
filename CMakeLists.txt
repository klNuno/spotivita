cmake_minimum_required(VERSION 3.18)

set(VITA_APP_NAME "Spotivita")
# Own TITLEID so Spotivita installs alongside the old CSpot (CSPOT0021), not over it.
set(VITA_TITLEID  "SPOTIVITA")
# param.sfo APP_VER, XX.YY: 00.11 is release 0.1.1.
set(VITA_VERSION  "00.21")

if(NOT CMAKE_TOOLCHAIN_FILE AND DEFINED ENV{VITASDK})
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake")
endif()
if(NOT CMAKE_TOOLCHAIN_FILE)
  message(FATAL_ERROR "Set VITASDK or use tools/linux-build.sh")
endif()

# CMake passes no -O flag without a build type: the Vorbis decoder, AES and the
# UI ran unoptimized in every release up to 0.1.1.
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Release, Debug, RelWithDebInfo or MinSizeRel" FORCE)
endif()

project(spotivita C CXX)
include("${VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -std=gnu11")
# GCC >= 13 stopped pulling <cstdint> in transitively; the pinned cspot sources
# rely on it, so force it instead of patching every submodule file.
# The same for <stdexcept>, which they had from <iostream> (see below).
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fno-rtti -std=c++20 -include cstdint -include stdexcept")
set(CMAKE_CXX_STANDARD 20)
# Small first: the app is read from the memory card when it starts, and none of
# it computes for long. What does keeps its speed (further down).
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  set(CMAKE_C_FLAGS_RELEASE "-Os -DNDEBUG")
  set(CMAKE_CXX_FLAGS_RELEASE "-Os -DNDEBUG")
endif()
# Each function in its own section, and only those something calls in the app.
add_compile_options(-ffunction-sections -fdata-sections)
option(SPOTIVITA_DEVKIT "Build the port 2138 debug server" OFF)
if(NOT SPOTIVITA_DEVKIT)
  # Keep local paths out of assertions and log records in distributed builds.
  add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.")
endif()

# libstdc++ decides at runtime whether threads exist by checking a WEAK reference
# to pthread_cancel (gthr-posix.h, non-glibc branch). In a static Vita link nothing
# pulls pthread_cancel in, the weak ref resolves to 0, and every std::mutex /
# std::lock_guard / std::condition_variable silently becomes a no-op (and
# std::thread throws "Enable multithreading"). That broke the audio ring buffer,
# PlayerModel and cspot's Mercury/Shannon locking. Force the symbol in.
# The rest of gthr-posix.h is weak too: once threads count as active, nothing
# pulled pthread_cond_* or pthread_once in either, so std::condition_variable
# and std::call_once jumped to address 0 (found under Vita3K). Force them all;
# check with `nm spotivita | grep " w pthread"`, only the stack hook may stay.
foreach(_sym pthread_cancel pthread_once pthread_cond_wait pthread_cond_timedwait
             pthread_cond_signal pthread_cond_broadcast pthread_cond_destroy)
  set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--undefined=${_sym}")
endforeach()

# vita-elf-create appends about 3 KB of SCE tables (module info, imports) to the
# end of the text segment. The data segment starts at the next 64 KB boundary,
# so a text segment ending less than that before it made vita-elf-create
# overlap the two (heap corruption, or "Cannot allocate ... segment overlaps"
# in newer versions). vitasdk's linker script adds __sce_headroom bytes there.
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--defsym=__sce_headroom=0x2000")

# --- Patch the pinned cspot submodule for the Vita toolchain ---------
# The cspot submodule is pinned at an old commit; these overrides are applied
# in-place at configure time so the checkout itself stays otherwise clean.

# Full-file Vita replacements copied over the submodule. The copies happen at
# configure time, so an edit under patch/ must re-run configure. Not file(COPY):
# it skips a file whose date is within a second of the one it replaces, and the
# build then goes on with the old one.
file(GLOB_RECURSE _patch_files ${CMAKE_CURRENT_SOURCE_DIR}/patch/*)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_patch_files})
function(replace_in destination)
    set(patch ${CMAKE_CURRENT_SOURCE_DIR}/patch)
    foreach(item IN LISTS ARGN)
        get_filename_component(parent ${patch}/${item} DIRECTORY)
        if(IS_DIRECTORY ${patch}/${item})
            file(GLOB_RECURSE files RELATIVE ${parent} ${patch}/${item}/*)
        else()
            get_filename_component(files ${item} NAME)
        endif()
        foreach(file IN LISTS files)
            configure_file(${parent}/${file} ${destination}/${file} COPYONLY)
        endforeach()
    endforeach()
endfunction()
# Its log lines go to the app. Upstream they went to a logger of bell.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           Logger.h)
# The server that phones talk to is ours (support/HttpServer.h), and so is what
# announces it: vitasdk has no dns_sd.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           ZeroconfAuthenticator.cpp)
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           ZeroconfAuthenticator.h
           MdnsPacket.h)
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           ApResolve.cpp)
# A forged or damaged login from the network was sliced with sizes read out of it.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           LoginBlob.cpp)
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           LoginBlob.h)
# Shannon MAC mismatch = desynced stream cipher. Upstream logged and kept
# reading garbage in a tight loop (starved the GUI mid-GPU-frame and wedged the
# whole console). The patch throws so MercuryManager's existing reconnection
# path rebuilds the session cleanly. A failed write left writeMutex locked, so
# the next ping reply hung the recv thread (Spotify gone until a restart); it
# now shuts the socket down instead of throwing, and the recv thread reconnects.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           ShannonConnection.cpp)
# Session::authenticate dropped the welcome packet (its own TODO), which holds
# the reusable credentials, and took "try another access point" for a refusal.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           Session.cpp)
# The sizes in an answer were used without a look at how long it is.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           MercuryResponse.cpp)
# connect() with a limit, for ApResolve and PlainConnection.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           NetConnect.h)
# Network loss: upstream read an uninitialised addrinfo list after a failed DNS
# lookup (crash on every reconnect without Wi-Fi), spun on a closed socket and
# added a -1 read count to its index. The patch throws on each failure instead.
# A write that the Wi-Fi does not take waits in the header's buffer instead of
# holding the thread of the buttons, and packets are read out of another.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           PlainConnection.cpp)
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           PlainConnection.h)
# The link's cipher shifted fifteen words at each step: an index turns instead.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           Shannon.cpp)
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           Shannon.h)
# Reconnect path is exception-unsafe: recvPacket/reconnectedCallback (spirc
# subscribe) throw std::runtime_error on a blipped AP link, and the throw
# unwinds out of the recv thread -> std::terminate -> abort (coredump-confirmed
# _kill_r/__verbose_terminate_handler crash). The patch broadens the catch and
# guards reconnectedCallback so a reconnect never crashes the process.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           MercuryManager.cpp)
# Mercury callbacks run on the cspot thread while the player thread deletes a
# finished track, which unregisters them: the header adds the mutex both take,
# and an owner so a track only clears its own audio key callback. Skipping fast
# crashed in the audio key callback of a deleted track.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           MercuryManager.h
           MercuryManagerSupport.h
           PlayerSupport.h
           SongFiles.h
           Player.h
           ChunkedAudioStream.h)
# Local playback (playTracks, seek, shuffle, repeat): the Web API player
# endpoints answer 429 to tokens minted for this client, so the Vita builds its
# own queue instead of asking Spotify's servers to start playback.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           SpircController.h)
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           SpircController.cpp)
# Audio file choice: the configured bitrate, then any other Vorbis file, instead
# of stalling silently when a track lacks the configured one.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           SpotifyTrack.cpp)
# The setting of the same loudness for every song.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           ConfigJSON.cpp)
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           ConfigJSON.h)
# TrackInfo carries the track gid, so the app can open its album and artists.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           SpotifyTrack.h)
# Which accounts a country restriction is about.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/protobuf
           metadata.proto
           metadata.options)
# Why an answer is empty: no such song, or a server to ask again.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/protobuf
           mercury.proto)
# A reconnect fails every pending audio chunk. Upstream kept reading the failed
# chunk in a busy loop (silence, controls starved); these re-request it, end an
# unreadable stream like a finished track, and lock currentTrack, which the
# player task deletes while the spirc thread pauses or cancels it.
# A chunk that never came left the player and the controls waiting for good:
# every wait is bounded and ends when the track is cancelled.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           ChunkedByteStream.cpp
           ChunkedAudioStream.cpp
           Player.cpp)
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           ChunkedByteStream.h)
# Audio chunks: decrypting the end of a file wrote up to 15 bytes past its
# buffer, both threads shared plain flags, and each packet was copied 3 times.
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/src
           AudioChunk.cpp
           AudioChunkManager.cpp)
replace_in(${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/include
           AudioChunk.h
           AudioChunkManager.h)
# One <iostream> anywhere links every C++ stream and its locales, 400 KB that
# start with the app. Nothing here needs them: the includes go, and the one
# place that did (bytes to hexadecimal) does without.
foreach(_file include/ConfigJSON.h include/FileHelper.h include/LoginBlob.h include/TrackReference.h
              include/Utils.h src/Utils.cpp)
  set(_file "${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot/${_file}")
  file(READ "${_file}" _before)
  string(REGEX REPLACE "#include <(iostream|sstream|fstream|iomanip|regex)>\r?\n" "" _c "${_before}")
  string(REPLACE "std::stringstream ss;" "static const char digits[] = \"0123456789abcdef\";\n    std::string ss;" _c "${_c}")
  string(REPLACE "    ss << std::hex << std::setfill('0');\n" "" _c "${_c}")
  string(REPLACE "ss << std::setw(2) << static_cast<unsigned>(*it);" "ss += digits[*it >> 4];\n        ss += digits[*it & 15];" _c "${_c}")
  string(REPLACE "return ss.str();" "return ss;" _c "${_c}")
  if(_c MATCHES "stringstream|std::regex")
    message(FATAL_ERROR "${_file} still uses C++ streams: it changed since they were taken out")
  endif()
  # Written only once: a new date would build everything again.
  if(NOT _c STREQUAL _before)
    file(WRITE "${_file}" "${_c}")
  endif()
endforeach()

if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tremor/info.c)
  message(FATAL_ERROR "Libraries missing: run tools/submodules.sh")
endif()
# mbed TLS and curl.
include(tools/network.cmake)

# --- The engine: cspot, what it needs around it (support/) and its libraries ---
# Not with cspot's own CMakeLists, which builds the library bell too: bell has no
# licence, and nothing of it is here (patch/README.md).
set(_engine ${CMAKE_CURRENT_SOURCE_DIR}/cspot/cspot)

# Tremor decodes Ogg Vorbis. Its files, but for those of patch/tremor: a song
# opens without the end of its file, which was one more answer to wait for, and
# damaged headers no longer write outside the tables. They include each other by
# name, so they share a folder.
set(_tremor ${CMAKE_CURRENT_BINARY_DIR}/tremor)
foreach(_folder patch/tremor third_party/tremor)
  file(GLOB _files RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/${_folder} ${_folder}/*.c ${_folder}/*.h)
  list(REMOVE_ITEM _files ivorbisfile_example.c ${_tremor_files})
  foreach(_file IN LISTS _files)
    configure_file(${_folder}/${_file} ${_tremor}/${_file} COPYONLY)
  endforeach()
  list(APPEND _tremor_files ${_files})
endforeach()
list(FILTER _tremor_files INCLUDE REGEX "\\.c$")
list(TRANSFORM _tremor_files PREPEND ${_tremor}/)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nanopb/extra)
# A build folder remembers where nanopb was: inside bell, until December 2026.
if(NOT "${NANOPB_INCLUDE_DIRS}" STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nanopb")
  get_cmake_property(_remembered CACHE_VARIABLES)
  list(FILTER _remembered INCLUDE REGEX "__nano_pb_file$|^NANOPB_(INCLUDE_DIRS|GENERATOR_SOURCE_DIR)$")
  foreach(_name ${_remembered})
    unset(${_name} CACHE)
  endforeach()
endif()
find_package(Nanopb REQUIRED)
set(NANOPB_OPTIONS "-I${_engine}")
file(GLOB _protos ${_engine}/protobuf/*.proto)
nanopb_generate_cpp(_proto_sources _proto_headers RELPATH ${_engine} ${_protos})

file(GLOB _engine_sources ${_engine}/src/*.cpp support/*.cpp support/platform/*.cpp)
add_library(cspot STATIC ${_engine_sources} ${_proto_sources} ${_proto_headers}
  third_party/cJSON/cJSON.c ${_tremor_files})
target_include_directories(cspot PUBLIC ${_engine}/include support third_party/cJSON
  ${NANOPB_INCLUDE_DIRS} ${CMAKE_CURRENT_BINARY_DIR} ${_tremor})
target_compile_definitions(cspot PUBLIC VITA PB_ENABLE_MALLOC PB_FIELD_32BIT)
target_link_libraries(cspot PUBLIC mbedcrypto)
set_target_properties(cspot PROPERTIES CXX_STANDARD 17)   # the one it was written for
# The Vorbis decoder, the ciphers and cJSON.
set_source_files_properties(${_tremor_files} third_party/cJSON/cJSON.c support/Crypto.cpp
  ${_engine}/src/Shannon.cpp ${_engine}/src/AudioChunk.cpp PROPERTIES COMPILE_OPTIONS -O3)
# Pictures and drawing.
set_source_files_properties(src/Utils.cpp src/Picture.cpp src/Render.cpp src/DrawClip.cpp src/SystemGlyphs.cpp
  src/CircularBuffer.cpp PROPERTIES COMPILE_OPTIONS -O3)

add_executable(${PROJECT_NAME}
  src/main.cpp
  src/API.cpp
  src/Login5.cpp
  src/Utils.cpp
  src/Keyboard.cpp
  src/CliFile.cpp
  src/VitaAudioSink.cpp
  src/CircularBuffer.cpp
  src/Gui.cpp
  src/Theme.cpp
  src/AeroLayout.cpp
  src/SystemGlyphs.cpp
  src/Lyrics.cpp
  src/Pairing.cpp
  third_party/qrcodegen/qrcodegen.c
  src/DeviceId.cpp
  src/PlaybackScreen.cpp
  src/PlayerLayout.cpp
  src/LoginScreen.cpp
  src/GuiUtils.cpp
  src/Log.cpp
  src/Input.cpp
  src/Release.cpp
  src/Render.cpp
  src/DrawClip.cpp
  src/Picture.cpp
  src/NetWorker.cpp
  src/Threads.cpp
  src/Perf.cpp
  src/ConnectWatch.cpp
  src/DealerHosts.cpp
  src/DevKit.cpp
  src/Proto.cpp
  src/Catalog.cpp
  src/Thumbs.cpp
  src/SongCovers.cpp
  src/FontCache.cpp
  src/Widgets.cpp
  src/Browse.cpp
  src/EqualizerPage.cpp
  src/Home.cpp
  src/LikedSongs.cpp
  src/QueuePage.cpp
  src/TrackLists.cpp
  src/Compat.c
)

target_compile_definitions(${PROJECT_NAME} PRIVATE SPOTIVITA_VERSION="${VITA_VERSION}")
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR} include
  ${VITASDK}/arm-vita-eabi/include/freetype2)

# Remote-control test server (see include/DevKit.h). It reads and writes files
# over the LAN, so it is off unless a dev build asks for it.
if(SPOTIVITA_DEVKIT)
  target_compile_definitions(${PROJECT_NAME} PRIVATE SPOTIVITA_DEVKIT)
  target_link_libraries(${PROJECT_NAME} SceNetCtl_stub SceRegistryMgr_stub)
endif()

option(SPOTIVITA_PROBES "Enable destructive Vita3K tests on loopback" OFF)
if(SPOTIVITA_PROBES)
  if(NOT SPOTIVITA_DEVKIT)
    message(FATAL_ERROR "Vita3K probes require a devkit build")
  endif()
  target_sources(${PROJECT_NAME} PRIVATE tools/vita3k/probes.cpp)
  target_compile_definitions(${PROJECT_NAME} PRIVATE SPOTIVITA_PROBES)
endif()

# Waits that sleep until they are woken, instead of twice a millisecond
# (Compat.c). For this target only: CMake's own link tests do not hold it.
target_link_options(${PROJECT_NAME} PRIVATE -Wl,--wrap=pte_osSemaphoreCancellablePend)
# What nothing calls stays out. Not in CMAKE_EXE_LINKER_FLAGS: CMake would test
# the toolchain with it.
target_link_options(${PROJECT_NAME} PRIVATE -Wl,--gc-sections)

target_link_libraries(${PROJECT_NAME}
  freetype png bz2 jpeg
  SceBgAppUtil_stub
  SceNotificationUtil_stub
  pthread
  cspot
  m
  SceAudio_stub
  SceAVConfig_stub
  SceShellSvc_stub
  # Dear ImGui 1.79 core plus the two precompiled GXP shaders (src/Render.cpp).
  imgui_vita2d
  vita2d
  SceAppMgr_stub
  SceAppUtil_stub
  SceCommonDialog_stub
  SceCtrl_stub
  SceDisplay_stub
  SceGxm_stub
  SceKernelDmacMgr_stub
  SceLibKernel_stub
  ScePower_stub
  SceSysmodule_stub
  SceTouch_stub
  taihen_stub
  CURL::libcurl
  mbedtls mbedx509 mbedcrypto
  z
)

vita_create_self(eboot.bin
  ${PROJECT_NAME}
  UNSAFE
  ATTRIBUTE 0x0000000E
  MEMSIZE 0x0
)

set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE=17338440 -d ATTRIBUTE2=0 -d ATTRIBUTE_MINOR=17 -s CATEGORY=gdc")

include(tools/notices.cmake)
vita_create_vpk(${PROJECT_NAME}.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE "${notices}" licenses.txt
  FILE common_data/sce_sys/icon0.png sce_sys/icon0.png
  FILE common_data/sce_sys/livearea/contents/bg0.png sce_sys/livearea/contents/bg0.png
  FILE common_data/sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE common_data/sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
  FILE common_data/fa-solid-900.ttf fa-solid-900.ttf
  FILE common_data/logo-oled.png logo-oled.png
  FILE common_data/logo-light.png logo-light.png
  FILE common_data/logo-aero.png logo-aero.png
  FILE common_data/PlusJakartaSans-Regular.ttf PlusJakartaSans-Regular.ttf
  FILE common_data/PlusJakartaSans-Medium.ttf PlusJakartaSans-Medium.ttf
  FILE common_data/PlusJakartaSans-Bold.ttf PlusJakartaSans-Bold.ttf
  FILE common_data/Roboto-Regular.ttf Roboto-Regular.ttf
  FILE common_data/Roboto-Bold.ttf Roboto-Bold.ttf
  FILE common_data/cacert.pem cacert.pem
  FILE common_data/selawk.ttf selawk.ttf
  FILE common_data/selawksb.ttf selawksb.ttf
  FILE common_data/sky.jpg sky.jpg
  FILE common_data/aero.png aero.png
)
