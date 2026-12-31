"""Pictures and clip of the project page, from the dev VPK in Vita3K.

    build/host/python/bin/python -B tools/vita3k/showcase.py stills
    build/host/python/bin/python -B tools/vita3k/showcase.py film

Runs on the private X display of linux.py. A made-up library with drawn
sleeves stands in for an account: nothing here reaches Spotify. The files land
in build/captures.
"""
import argparse
import json
import os
import re
import subprocess
import time

import numpy as np

import clip
import sleeves
from PIL import Image, ImageDraw
from linux import DATA, OUT, boot, command, shot, state, wait_for
from player import VPK, enter, expect, fresh_install

IMAGE = "https://i.scdn.co/image/"
ARTISTS = ["Marlow Quay", "Okapi Club", "Ines Vandermeer", "夜空", "Velvet Atlas"]
# title, artist, album, seconds, where the song stands when it is shown
SONGS = [("Salt and Neon", 0, "Low Sun", 214, 47), ("Static Bloom", 1, "Pulse Width", 187, 62),
         ("Slow Aurora", 2, "Slow Aurora", 251, 90), ("Corner Shapes", 1, "Quarter Turns", 173, 40),
         ("小さな惑星", 3, "軌道", 238, 71), ("Paper Sea", 0, "Paper Sea", 226, 55),
         ("Last Tram Home", 4, "Lit Windows", 262, 104), ("Petal by Petal", 2, "Bloom", 199, 33),
         ("Red Dots", 1, "Halftone", 168, 25), ("Dune Letters", 4, "Dune Letters", 241, 80),
         ("Spiral Stairs", 3, "螺旋", 205, 58), ("Five Colours", 2, "Five Colours", 222, 66)]
LISTS = [("Night drive", 6, [6, 0, 4, 10, 1, 2, 9, 5, 3, 11, 8, 7]), ("Breakfast", 7, [7, 11, 5, 2, 9, 0, 3]),
         ("Slow Sunday", 3, [3, 9, 11, 7, 5, 0, 2, 8]), ("Beach week", 5, [5, 0, 9, 7, 11, 8, 2]),
         ("Focus", 4, [4, 2, 10, 9, 6, 1]), ("On repeat", 2, [2, 0, 6, 1, 5, 10, 3, 8, 4])]
WORDS = ["The harbour lights hum low", "I left my shoes beside the tide",
         "You said the radio would know", "Where summer went to hide",
         "Salt and neon, salt and neon", "Keep the window open wide",
         "Salt and neon, salt and neon", "We were only here to ride",
         "The ferris wheel is half asleep", "The last boat writes in foam",
         "What we were meant to keep", "It knows a shorter way back home"]
LINE_MS = 2000
FPS = 30


def artist_uri(i):
    return f"spotify:artist:show{i}"


def album(i):
    title, who, name, _, _ = SONGS[i]
    return {"kind": 2, "uri": f"spotify:album:show{i}", "name": name, "sub": f"Album, {2026 - i % 5}",
            "image": f"{IMAGE}show{i}", "artist": ARTISTS[who], "artist_uri": artist_uri(who)}


def song(i):
    title, who, name, seconds, at = SONGS[i]
    first = (at - 1) * 1000 - 2 * LINE_MS
    lines = [{"startTimeMs": str(first + n * LINE_MS), "words": words} for n, words in enumerate(WORDS)]
    return {"kind": 0, "uri": f"spotify:track:{i:022d}", "name": title, "sub": ARTISTS[who], "ms": seconds * 1000,
            "image": f"{IMAGE}show{i}", "album": name, "album_uri": f"spotify:album:show{i}",
            "artist": ARTISTS[who], "artist_uri": artist_uri(who), "cover": f"{IMAGE}ab67616d00001e02show{i}",
            "at": at * 1000, "lyrics": json.dumps({"lyrics": {"syncType": "LINE_SYNCED", "lines": lines}})}


def artist(i):
    return {"kind": 1, "uri": artist_uri(i), "name": ARTISTS[i], "sub": "Artist", "image": f"{IMAGE}face{i}"}


def playlist(i):
    name, cover, songs = LISTS[i]
    return {"kind": 3, "uri": f"spotify:playlist:show{i}", "name": name, "image": f"{IMAGE}show{cover}"}


def library():
    lists = [dict(playlist(i), songs=[song(s) for s in LISTS[i][2]]) for i in range(len(LISTS))]
    lists.append(dict(album(0), songs=[dict(song(0), name=name, ms=ms * 1000) for name, ms in
                                       [("Salt and Neon", 214), ("Ferris Wheel", 188), ("Shorter Way Home", 243),
                                        ("Postcards", 171), ("Low Sun", 296)]]))
    return {"songs": [song(i) for i in range(len(SONGS))], "lists": lists,
            "artist": dict(artist(0), listeners=0, popular=[song(0), song(5), song(9), song(2)],
                           albums=[album(0), album(5), album(9)], related=[artist(i) for i in (4, 2, 1)]),
            "search": {"query": "sea", "songs": [song(5), song(0), song(9)], "artists": [artist(0), artist(4), artist(2)],
                       "albums": [album(5), album(0), album(9)], "playlists": [playlist(3), playlist(0)]}}


def thumb_file(url):
    name = 1469598103934665603
    for byte in url.encode():
        name = (name ^ byte) * 1099511628211 % 2**64
    return DATA / f"thumbs/{name:016x}"


def furnish():
    for folder in ("cache", "thumbs"):
        (DATA / folder).mkdir(parents=True, exist_ok=True)
    for i in range(len(SONGS)):
        picture = sleeves.sleeve(i, 640)
        picture.save(DATA / f"cache/ab67616d0000b273show{i}", "JPEG", quality=94)
        picture.resize((300, 300)).save(thumb_file(f"{IMAGE}show{i}"), "JPEG", quality=94)
    for i in range(len(ARTISTS)):
        sleeves.face(i, 300).save(thumb_file(f"{IMAGE}face{i}"), "JPEG", quality=94)
    (DATA / "showcase.json").write_text(json.dumps(library(), ensure_ascii=False), encoding="utf-8")


def play(i):
    command(f"ui showcase {i}")
    wait_for(lambda: state()["view"]["cover"], 4)


def stills():
    shot("page-login")
    enter()
    play(0)
    time.sleep(1.5)   # the pictures come off the disk
    shot("page-home")
    command("tap 96 148")
    shot("page-library")
    command("ui open 1")
    time.sleep(0.8)
    shot("page-playlist")
    command("tap 878 415")
    time.sleep(0.8)
    shot("page-artist")
    command("tap 96 88")
    time.sleep(0.8)
    shot("page-search")
    for i, name in ((0, "page-player"), (5, "page-player-sea"), (4, "page-player-orbit")):
        play(i)
        command("tap 132 499")
        expect("expanded", True)
        shot(name)
        command("tap 44 40")
        expect("expanded", False)
    play(0)
    command("tap 752 490")
    shot("page-lyrics")
    command("tap 830 498")
    time.sleep(0.8)
    shot("page-queue")
    command("ui tab equalizer")
    time.sleep(0.4)
    command("tap 620 143")   # Loudness
    shot("page-equalizer")
    command("ui theme light")
    command("ui tab library")
    time.sleep(0.8)
    shot("page-light")
    command("tap 752 490")
    for key in ("down", "down", "up"):   # in by the line sung, then around it
        time.sleep(0.5)
        command("press " + key)
    time.sleep(0.6)
    shot("page-light-lyrics")
    command("ui theme aero")
    command("tap 90 27")
    play(0)
    time.sleep(0.8)
    shot("page-aero")
    command("tap 222 27")
    time.sleep(0.8)
    shot("page-aero-library")
    command("tap 548 27")
    time.sleep(0.8)
    shot("page-aero-lyrics")


def marked(seconds, touches):
    """The frames of the take, with the finger drawn on."""
    source = subprocess.Popen(["ffmpeg", "-v", "error", "-i", OUT / "page-film.mkv", "-vf", f"fps={FPS}",
                               "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], stdout=subprocess.PIPE)
    for n in range(int(seconds * FPS)):
        data = source.stdout.read(960 * 544 * 3)
        if len(data) < 960 * 544 * 3:
            break
        frame = Image.frombytes("RGB", (960, 544), data)
        for t in touches:
            age = n / FPS - t["at"]
            move = 0.25 if t["from"] != t["to"] else 0
            fade = min(1, (age + 0.2) / 0.12, (move + 0.35 - age) / 0.25)
            if fade <= 0:
                continue
            k = min(1, max(0, age / move)) if move else 0
            x, y = (a + (b - a) * k for a, b in zip(t["from"], t["to"]))
            spot = Image.new("L", (240, 240), 0)
            ImageDraw.Draw(spot).ellipse((20, 20, 220, 220), 120, 230, 12)
            spot = spot.resize((60, 60), Image.LANCZOS).point(lambda v: int(v * fade))
            frame.paste((255, 255, 255), (round(x) - 30, round(y) - 30), spot)
        yield np.asarray(frame)
    source.kill()
    source.wait()


def mark(seconds, touches):
    """Writes the clip as WebP for the page and MP4 for the rest."""
    clip.write(OUT / "demo.webp", marked(seconds, touches), FPS)
    size = ["-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "960x544", "-r", str(FPS), "-i", "-"]
    sink = subprocess.Popen(["ffmpeg", "-v", "error", "-y", *size, "-pix_fmt", "yuv420p", "-c:v", "libx264",
                             "-preset", "slow", "-crf", "20", "-movflags", "+faststart", OUT / "demo.mp4"],
                            stdin=subprocess.PIPE)
    for frame in marked(seconds, touches):
        sink.stdin.write(frame.tobytes())
    sink.communicate()
    if sink.returncode:
        raise RuntimeError("ffmpeg could not write the clip")
    print(f"worst block {clip.worst_block(OUT / 'demo.webp', marked(seconds, touches), FPS):.1f}")


def film():
    """One take, with the place and time of each touch for the marker."""
    enter()
    play(4)   # the Japanese characters load on first sight
    command("ui open 1")
    time.sleep(1.5)
    command("tap 94 36")
    command("ui release 0.0.1")   # Settings then says Up to date
    play(6)
    time.sleep(1)
    windows = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True)
    window = re.search(r'(0x[0-9a-f]+) .*SPOTIVITA.*\s960x544', windows).group(1)
    take = OUT / "page-film.mkv"
    take.unlink(missing_ok=True)
    recorder = subprocess.Popen(["ffmpeg", "-v", "error", "-y", "-f", "x11grab", "-framerate", "30", "-draw_mouse", "0",
                                 "-window_id", window, "-i", os.environ["DISPLAY"],
                                 "-c:v", "libx264rgb", "-preset", "ultrafast", "-qp", "0", "-flush_packets", "1",
                                 "-cluster_time_limit", "50", take], stdin=subprocess.PIPE)
    try:
        wait_for(lambda: take.exists() and take.stat().st_size > 0, 5)
        start = time.monotonic()
        touches = []

        def touch(px, py, then=None, to=None):
            touches.append({"at": time.monotonic() - start, "from": [px, py], "to": to or [px, py]})
            if to:
                command(f"swipe {px} {py} {to[0]} {to[1]} 14")
            else:
                command(then or f"tap {px} {py}")

        time.sleep(1.2)
        touch(566, 104)
        time.sleep(1.3)
        touch(420, 430, to=[420, 210])
        time.sleep(1.5)
        touch(132, 499)
        time.sleep(1.7)
        touch(786, 347, "ui showcase 4")
        time.sleep(1.5)
        touch(786, 347, "ui showcase 0")
        time.sleep(1.7)
        touch(805, 451)
        time.sleep(3.0)
        touch(907, 490)
        time.sleep(1.0)
        touch(601, 157)
        time.sleep(1.2)
        touch(548, 27)
        time.sleep(2.6)
        touch(90, 27)
        time.sleep(2.4)
        seconds = time.monotonic() - start
        recorder.communicate(b"q", timeout=15)
    finally:
        if recorder.poll() is None:
            recorder.kill()
            recorder.wait()
    mark(seconds, touches)
    print(f"PASS film of {seconds:.1f} s, {len(touches)} touches")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("what", choices=["stills", "film"])
    what = parser.parse_args().what
    with fresh_install():
        furnish()
        with boot(VPK, "showcase"):
            wait_for(lambda: state()["screen"] == "login")
            stills() if what == "stills" else film()
    print("DONE")
