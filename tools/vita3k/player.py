"""Offline UI and persistence checks on the actual dev VPK in Vita3K."""
import json
import math
import re
import shutil
from contextlib import contextmanager
from linux import ADDRESS, DATA, OUT, ROOT, boot, command, shot, state, time, vitactl, wait_for

VPK = ROOT / "build/dev/spotivita.vpk"


@contextmanager
def fresh_install():
    # Keep any previous test profile intact, even when an assertion fails.
    if vitactl.listens(ADDRESS, vitactl.PORT):
        raise RuntimeError("Another devkit is already running")
    if (DATA / "authBlob.json").exists():
        raise RuntimeError("Use an emulator profile without Spotify credentials")
    DATA.parent.mkdir(parents=True, exist_ok=True)
    prior = DATA.with_name("cspot-before-test")
    if prior.exists():
        raise RuntimeError(f"Restore the previous test profile from {prior} first")
    if DATA.exists():
        DATA.rename(prior)
    try:
        yield
    finally:
        if DATA.exists():
            shutil.rmtree(DATA)
        if prior.exists():
            prior.rename(DATA)


def expect(key, value):
    try:
        wait_for(lambda: state()["view"][key] == value, 4)
    except TimeoutError:
        raise AssertionError(f"{key}: expected {value}, got {state()['view'][key]}") from None


def enter():
    command("ui screen playback")
    wait_for(lambda: state()["screen"] == "playback")


def check_pad():
    command("press square")
    expect("expanded", True)
    shot("expanded-pad")
    command("press down")
    command("press cross")
    expect("expanded", False)
    expect("tab", "queue")
    command("press circle")
    expect("tab", "library")
    command("press select")
    expect("tab", "search")
    command("press select")
    expect("tab", "settings")
    # Focus must enter Settings. A stale focus would activate Home here.
    for key, theme in [("right", "light"), ("right", "aero"), ("left", "light"), ("left", "oled")]:
        command("press " + key)
        command("press cross")
        expect("theme", theme)
    command("press select")
    expect("tab", "queue")
    command("press select")
    expect("tab", "lyrics")
    command("press select")
    expect("tab", "library")
    print("PASS Square, down, confirm, back, SELECT cycle and D-pad theme switch")


def check_expanded():
    command("tap 132 499")
    expect("expanded", True)
    shot("expanded")
    command("swipe 520 246 798 246 12")
    wait_for(lambda: abs(state()["track"]["position_ms"] - 139420) < 10, 4)
    command("tap 805 451")
    expect("expanded", False)
    expect("tab", "lyrics")
    expect("lyric_line", 3)
    command("ui fixture")
    expect("lyric_line", 2)
    command("tap 132 499")
    expect("expanded", True)
    command("tap 44 40")
    expect("expanded", False)
    expect("tab", "lyrics")
    command("tap 94 36")  # start each cover test at Home
    expect("tab", "library")
    expect("pages", [])
    for theme, expand in [("oled", "tap 132 499"), ("aero", "tap 90 27")]:
        command("ui theme " + theme)
        expect("theme", theme)
        command(expand)
        expect("expanded", True)
        command("tap 232 281")
        expect("expanded", False)
        expect("pages", ["list:spotify:album:fixture"])
        command("press circle")
        expect("pages", [])
    command("ui theme oled")
    expect("theme", "oled")
    print("PASS mini player, seek from 0:48 to 2:19, lyrics, collapse and both expanded covers")


def check_browse():
    command("tap 96 148")
    shot("library")
    command("tap 82 260")
    playlist = ["list:spotify:playlist:fixture0"]
    expect("pages", playlist)
    command("tap 654 231")
    expect("popup", True)
    shot("menu")
    command("press circle")
    expect("popup", False)
    expect("pages", playlist)
    command("tap 831 111")
    album = playlist + ["list:spotify:album:fixture"]
    expect("pages", album)
    shot("album")
    command("tap 878 415")
    expect("pages", album + ["artist:spotify:artist:fixture"])
    shot("artist")
    command("press circle")
    expect("pages", album)
    command("tap 96 88")
    expect("tab", "search")
    shot("search")
    command("press down")   # the search field, then a filter, then the song
    shot("search-pad")
    command("press down")
    command("press down")
    expect("row_focused", True)
    command("press triangle")
    expect("popup", True)
    command("press circle")
    expect("popup", False)
    print("PASS playlist, touch menu, album, artist, back, D-pad after tap and triangle menu")


def check_remote(theme):
    # This profile has no API token. Only the local transport state can change.
    assert not state()["token"]
    command("ui connect fake Smartphone paused")
    expect("remote", "Smartphone: Clear Water (paused)")
    if theme == "aero":
        # The injected phone has a different URI and no lyrics available.
        expect("tab", "lyrics")
        expect("lyrics_uri", "spotify:track:fake")
        expect("lyric_line", -1)
    command("press square")
    expect("expanded", True)
    command("press cross")
    expect("remote", "Smartphone: Clear Water (playing)")
    command("tap 480 495" if theme == "aero" else "tap 693 347")
    expect("remote", "Smartphone: Clear Water (paused)")
    command("press circle")
    expect("expanded", False)
    command("tap 132 499")
    expect("expanded", True)
    command("press cross")
    expect("remote", "Smartphone: Clear Water (playing)")
    command("press circle")
    expect("expanded", False)
    command("press start")
    expect("remote", "Smartphone: Clear Water (paused)")
    command("press start")
    expect("remote", "Smartphone: Clear Water (playing)")
    command("tap 480 495" if theme == "aero" else "tap 480 482")
    expect("remote", "Smartphone: Clear Water (paused)")
    command("ui connect fake off")
    expect("remote", None)
    print(f"PASS {theme} play/pause via confirm, START and touch on a simulated phone")


def check_gestures():
    """The rear panel and the swipe over a cover."""
    command("ui open 1")
    pages = state()["view"]["pages"]
    command("ui connect fake Smartphone paused")
    paused, playing = ("Smartphone: Clear Water (paused)", "Smartphone: Clear Water (playing)")
    expect("remote", paused)
    double = "rear 960 500 962 500 0 90 960 500 960 502 200 90"
    both = "rear 800 500 800 502 0 100 1100 500 1100 502 10 100"
    for line in (double, both, "swipe 860 160 740 160 8"):
        command(line)
        time.sleep(0.8)
    expect("remote", paused)   # scrolling is all it does at first
    expect("expanded", False)
    expect("pages", pages)     # a swiped cover does not open its album
    command("rear gestures")
    command(double)
    expect("remote", playing)
    command(both)
    expect("expanded", True)
    time.sleep(0.6)            # two gestures so close would be a hand that moves
    command(both)
    expect("expanded", False)
    command("rear 960 500 962 505 0 1500")
    time.sleep(1.6)
    expect("remote", playing)
    command("rear scroll")
    command("ui connect fake off")
    expect("remote", None)
    command("ui fixture")
    print("PASS rear panel double tap, two fingers, resting finger, and a swipe that does not tap")


def paint(seed, side):
    """A made-up sleeve: a sun over hills, in one of four palettes."""
    from PIL import Image, ImageDraw, ImageFilter
    sky, sun, near, far = [((214, 74, 58), (255, 214, 140), (62, 18, 46), (128, 34, 60)),
                           ((38, 88, 190), (240, 244, 255), (10, 22, 62), (24, 52, 122)),
                           ((226, 160, 40), (255, 240, 205), (70, 40, 12), (150, 88, 22)),
                           ((44, 150, 110), (225, 255, 220), (8, 44, 40), (20, 92, 74))][seed % 4]
    image = Image.new("RGB", (side, side), sky)
    draw = ImageDraw.Draw(image)
    for y in range(side):
        mix = y / side * 0.55
        draw.line((0, y, side, y), tuple(int(a + (b - a) * mix) for a, b in zip(sky, sun)))
    r = side * 0.19
    draw.ellipse((side / 2 - r, side * 0.38 - r, side / 2 + r, side * 0.38 + r), sun)
    for color, base, height, wave in ((far, 0.66, 0.10, 2.3), (near, 0.80, 0.07, 3.7)):
        ridge = [(x, side * (base + height * math.sin(x / side * wave * math.pi + seed))) for x in range(0, side + 1, 4)]
        draw.polygon([(0, side), *ridge, (side, side)], color)
    return image.filter(ImageFilter.GaussianBlur(side / 900))


def check_covers():
    """Real JPEG files, from the disk caches to the screen."""
    from PIL import Image
    expect("cover", None)
    (DATA / "cache").mkdir(exist_ok=True)
    (DATA / "thumbs").mkdir(exist_ok=True)
    paint(0, 640).save(DATA / "cache/ab67616d0000b273fixture", "JPEG", quality=92)
    for i in range(1, 4):
        name = 1469598103934665603
        for byte in f"https://i.scdn.co/image/fixture{i}".encode():
            name = (name ^ byte) * 1099511628211 % 2**64
        paint(i, 300).save(DATA / f"thumbs/{name:016x}", "JPEG", quality=92)
    command("ui fixture covers")
    wait_for(lambda: state()["view"]["cover"], 4)
    tint = state()["view"]["cover"]
    r, g, b = (int(tint[i:i + 2], 16) for i in (1, 3, 5))
    assert r > 2 * max(g, b), f"A red sleeve gave {tint}"
    shot("covers")
    command("press square")
    expect("expanded", True)
    shot("covers-expanded")
    # The sleeve is drawn pixel for pixel, and its colour fills the page.
    screen = Image.open(OUT / "covers-expanded.png").convert("RGB")
    sun = screen.getpixel((43 + 189, 92 + 144))
    assert max(abs(a - b) for a, b in zip(sun, (255, 214, 140))) < 12, sun
    top = screen.getpixel((500, 2))
    assert max(abs(a - b) for a, b in zip(top, (r, g, b))) < 6, (top, tint)
    command("press circle")
    command("ui fixture")
    expect("cover", None)
    print(f"PASS cover and thumbnails from 640 and 300 px JPEG files, page colour {tint}")


def check_added():
    """The player puts a song next, one after it, and one in a queue played shuffled."""
    command("ui added 1")
    command("ui added 2")
    expect("queue", {"size": 5, "at": 0, "next": 5})
    command("ui shuffle")
    command("ui added 3")
    expect("queue", {"size": 6, "at": 0, "next": 6})
    command("ui shuffle")
    expect("queue", {"size": 6, "at": 0, "next": 6})
    command("ui added 40")   # out of the list known here
    expect("queue", {"size": 6, "at": 0, "next": 6})
    print("PASS songs added to the queue, shuffled or not")


def names(*expected):
    expect("queue_names", list(expected))


def check_queue():
    """A song moves in the queue or leaves it, by its handle and by its menu."""
    command("ui fixture")
    command("ui tab queue")
    names("Clear Water", "Daybreak", "Orbit")
    command("swipe 663 210 663 290 14")
    names("Clear Water", "Orbit", "Daybreak")
    expect("carry", -1)
    command("swipe 663 280 663 60 14")   # never before the song that plays
    names("Clear Water", "Daybreak", "Orbit")
    command("tap 620 210")
    expect("popup", True)
    shot("queue-menu")
    command("tap 370 295")   # Move
    expect("popup", False)
    expect("carry", 1)
    time.sleep(0.3)
    shot("queue-move")
    command("press circle")
    expect("carry", -1)
    expect("tab", "queue")
    command("tap 620 210")
    expect("popup", True)
    command("tap 370 295")
    expect("carry", 1)
    command("press down")
    expect("carry", 2)
    command("press down")    # the last place
    expect("carry", 2)
    command("press cross")
    expect("carry", -1)
    names("Clear Water", "Orbit", "Daybreak")
    command("press triangle")   # the D-pad stayed on the song it moved
    expect("popup", True)
    command("tap 370 355")   # Remove from queue
    names("Clear Water", "Orbit")
    expect("queue", {"size": 2, "at": 0, "next": 2})
    command("tap 620 140")   # the song that plays stays where it is
    expect("popup", True)
    command("tap 370 355")
    command("press circle")
    expect("popup", False)
    names("Clear Water", "Orbit")
    time.sleep(0.4)
    command("ui fixture")
    # A list of which the player holds the first hundred songs.
    def sizes(size, held):
        expect("queue", {"size": size, "at": 0, "next": held})

    command("ui queue 103")
    sizes(103, 100)
    for line, size, held in [("102 -1", 102, 100), ("101 50", 102, 101), ("50 101", 102, 100),
                             ("101 -1", 101, 100), ("100 -1", 100, 100)]:
        command("ui edit " + line)
        sizes(size, held)
    command("ui sleep queue")
    command("ui ended")   # nothing is left to send
    expect("sleep", "off")
    command("ui fixture")
    print("PASS a queue put in order and shortened, by handle, by menu and by D-pad, past what the player holds too")


def check_equalizer():
    command("ui tab equalizer")
    expect("bands", [0] * 5)
    command("tap 387 103")
    expect("equalizer", "Bass up")
    shot("equalizer-bass")
    command("tap 265 103")
    expect("bands", [0] * 5)
    command("tap 608 215")
    expect("bands", [12, 0, 0, 0, 0])
    command("swipe 452 303 373 303 14")
    expect("bands", [12, 0, -6, 0, 0])
    expect("equalizer", "Custom")
    command("swipe 452 390 452 250 14")   # up the page: the bands stay
    expect("bands", [12, 0, -6, 0, 0])
    command("tap 608 215")
    command("press down")   # shows the D-pad where the finger was, then moves
    command("press down")
    command("press right")
    command("press right")
    expect("bands", [12, 0, -4, 0, 0])
    command("press left")
    expect("bands", [12, 0, -5, 0, 0])
    shot("equalizer")
    for theme in ["light", "aero"]:
        command("ui theme " + theme)
        shot("equalizer-" + theme)
    command("ui theme oled")
    bands = state()["view"]["bands"]
    time.sleep(1.2)   # written once the finger is gone
    saved = json.loads((DATA / "config.json").read_text())["equalizer"]
    assert saved == ",".join(map(str, bands)), saved
    command("press circle")
    expect("tab", "settings")
    print("PASS equalizer by preset, finger and D-pad, saved as " + saved)
    return bands


def check_sleep():
    command("ui tab settings")
    command("ui sleep queue")
    expect("sleep", "queue")
    command("ui finished")
    expect("sleep", "off")
    wait_for(lambda: state()["toast"] == "Sleep timer: paused.")
    command("ui sleep track")
    expect("sleep", "track")
    command("ui sleep off")
    command("ui finished")   # without a timer, the end of a list says nothing
    expect("sleep", "off")
    wait_for(lambda: not state()["toast"])
    print("PASS sleep timer at the end of the song and of the playlist")


def check_home():
    """What was played last comes first, here and after a restart."""
    expect("recent", [])
    command("ui open 1")
    command("ui play 1")
    expect("recent", ["spotify:playlist:fixture0 "])
    command("ui open 4")
    command("ui play 0")
    recent = ["spotify:album:fixture Tidal Pool", "spotify:playlist:fixture0 "]
    expect("recent", recent)
    command("ui back")
    command("ui fixture")
    command("ui tab library")
    for theme in ["light", "aero", "oled"]:
        command("ui theme " + theme)
        shot("home-recent-" + theme)
    command("tap 320 105")
    expect("pages", ["list:spotify:album:fixture"])
    command("press circle")
    command("tap 570 105")
    expect("pages", ["list:spotify:playlist:fixture0"])
    command("press circle")
    print("PASS Home starts with the lists played last")
    return recent


def check_likes():
    """The heart, with an account that answers and with one that does not."""
    expect("liked", False)
    command("ui likes refused")
    command("tap 282 499")
    wait_for(lambda: state()["toast"] == "No answer: this song was not added.")
    expect("liked", False)
    command("ui likes accepted")
    command("tap 282 499")
    expect("liked", True)
    expect("liked_songs", 1)
    time.sleep(0.4)
    shot("liked")
    command("tap 282 499")
    expect("liked", False)
    expect("liked_songs", 0)
    command("tap 282 499")
    expect("liked", True)
    wait_for(lambda: "0000000001" in (DATA / "tracks/liked.tsv").read_text())
    print("PASS a song in and out of Liked Songs, and one the account refused")


def check_saved():
    """The list of an earlier version, song by song or whole."""
    expect("saved", 3)
    expect("liked_songs", 1)
    command("ui tab saved")
    for theme in ["oled", "light", "aero"]:
        command("ui theme " + theme)
        shot("saved-" + theme)
    command("ui theme oled")
    time.sleep(0.3)
    command("tap 660 322")   # the cross of the last one
    expect("saved", 2)
    expect("liked_songs", 1)
    command("ui likes unread")   # the account did not say yet what it has
    command("tap 445 113")
    wait_for(lambda: state()["toast"].startswith("Your Liked Songs"))
    expect("saved", 2)
    command("ui fixture")
    command("ui likes refused")
    command("tap 445 113")
    wait_for(lambda: state()["toast"] == "No answer: this song was not added.")
    expect("saved", 1)
    expect("liked_songs", 1)
    command("ui likes accepted")
    command("tap 445 113")
    expect("saved", 0)
    expect("liked_songs", 2)   # one of the two was there already
    expect("tab", "library")
    print("PASS the songs saved on the Vita go to Liked Songs, or away")


def check_release():
    command("ui tab library")
    wait_for(lambda: not state()["toast"])
    command("ui release 0.0.1")
    expect("release_state", "loaded")
    expect("release_newer", False)
    assert not state()["toast"]
    command("ui release 99.1.0")
    wait_for(lambda: state()["toast"] == "Version 99.1.0 is out. See Settings.")
    for theme in ["oled", "light", "aero"]:
        command("ui theme " + theme)
        expect("theme", theme)
        shot("release-told-" + theme)
        command("ui tab settings")
        time.sleep(0.4)
        shot("release-settings-" + theme)
        command("ui tab library")
    command("ui theme oled")
    wait_for(lambda: not state()["toast"])
    command("ui release 99.2.0")   # told once
    expect("release", "99.2.0")
    time.sleep(0.3)
    assert not state()["toast"]
    command("ui release 0.0.1")
    command("ui tab settings")
    time.sleep(0.4)
    shot("release-settings-latest")
    command("ui tab library")
    command("tap 908 487")   # by finger: the D-pad then enters the page, on the theme
    expect("tab", "settings")
    command("press up")
    shot("release-pad-theme")
    command("press up")
    shot("release-pad")
    command("press cross")   # the button keeps the D-pad while its words change
    expect("release_state", "failed")   # nobody answers here
    command("ui release 0.0.1")
    expect("release_state", "loaded")
    command("press cross")
    expect("release_state", "failed")
    expect("release", "0.0.1")
    command("ui tab library")
    print("PASS newer release: told once, a dot by Settings, a button that asks again")


def check_lyrics():
    """A line plays from the finger or the pad; a drag only moves them."""
    def at(ms):
        wait_for(lambda: abs(state()["track"]["position_ms"] - ms) < 10, 4)

    command("tap 400 202")
    at(24000)
    expect("lyric_line", 1)
    time.sleep(0.4)
    command("swipe 400 330 400 200 12")
    expect("lyric_middle", 3)
    at(24000)
    wait_for(lambda: state()["view"]["lyric_middle"] == 1, 8)   # back by themselves
    time.sleep(0.4)
    command("press down")
    command("press down")
    expect("lyric_middle", 2)
    shot("lyrics-pad")
    command("press cross")
    at(46000)
    expect("lyric_line", 2)
    print("PASS a line of the lyrics plays, and they scroll away and back")


def check():
    with boot(VPK, "player"):
        wait_for(lambda: state()["screen"] == "login")
        shot("login")
        command("tap 870 48")
        wait_for(lambda: (DATA / "aero").exists())
        shot("aero-login")
        command("tap 870 26")
        wait_for(lambda: not (DATA / "aero").exists())
        command("press triangle")
        wait_for(lambda: state()["view"]["pairing"]["phase"] == "code")
        pairing = state()["view"]["pairing"]
        assert pairing["offline"] and pairing["code"] == "VITA3K"
        shot("pair")
        command("ui pair cancel")
        wait_for(lambda: state()["view"]["pairing"]["phase"] == "idle")
        device = (DATA / "device_id").read_text().strip()
        assert re.fullmatch("[a-f0-9]{40}", device)
        enter()
        expect("theme", "oled")
        command("press square+select")
        time.sleep(0.35)
        expect("tab", "library")
        expect("expanded", False)
        assert state()["screen_off"]
        command("press l")  # draws again at once; nothing plays to go back in
        wait_for(lambda: not state()["screen_off"])
        command("ui fixture")
        expect("saved", 0)
        expect("artist_text", "夜空 • 蓝海 • 서울")
        shot("home")
        check_covers()
        check_pad()
        check_browse()
        check_expanded()
        command("tap 830 498")
        expect("tab", "queue")
        assert state()["view"]["queue"]["size"] == 3
        expect("artist_text", "夜空 • 蓝海 • 서울")
        shot("oled")
        check_remote("oled")
        check_gestures()
        command("ui shuffle")
        expect("shuffle", True)
        command("ui shuffle")
        expect("shuffle", False)
        assert state()["view"]["queue"] == {"size": 3, "at": 0, "next": 3}
        check_added()
        check_queue()
        bands = check_equalizer()
        check_sleep()
        recent = check_home()
        check_release()
        command("ui fixture refused")
        expect("issue", "Spotify refused the audio key (code 2). Press play to try again.")
        expect("loading", False)
        assert state()["track"]["paused"]
        shot("refused")
        command("ui fixture")
        expect("issue", "")
        command("tap 752 490")
        expect("tab", "lyrics")
        expect("lyric_line", 2)
        check_lyrics()
        check_likes()
        command("tap 907 490")
        expect("tab", "settings")
        command("tap 601 157")
        expect("theme", "aero")
        shot("aero-settings")
        command("tap 90 27")
        expect("expanded", True)
        time.sleep(0.4)
        shot("aero-expanded")
        command("tap 614 308")
        expect("expanded", False)
        expect("tab", "queue")
        shot("aero-queue")
        command("tap 548 27")
        expect("tab", "lyrics")
        wait_for(lambda: not state()["toast"])
        shot("aero-lyrics")
        check_remote("aero")
    (DATA / "saved.tsv").write_text("spotivita-tracks 2\n" + "".join(
        f"spotify:track:{n:022d}\t{name}\t夜空\tTidal Pool\t200000\t0\t{i}\n"
        for i, (n, name) in enumerate([(1, "Clear Water"), (9, "Harbour"), (8, "Lantern")])))
    with boot(VPK, "restart", expect_exit=True):
        wait_for(lambda: state()["screen"] == "login")
        assert device == (DATA / "device_id").read_text().strip()
        enter()
        expect("theme", "aero")
        expect("bands", bands)
        expect("recent", recent)
        command("ui fixture")
        expect("liked", True)
        check_saved()
        command("ui theme aero")
        command("ui likes accepted")
        command("tap 294 495")
        expect("liked", False)
        command("tap 661 27")
        expect("tab", "settings")
        command("tap 473 226")
        expect("theme", "oled")
        assert not (DATA / "aero").exists()
        assert not (DATA / "authBlob.json").exists()
        # Simulate both stages of an interrupted write after startup. No
        # credentials are read from disk on this run.
        files = [DATA / (name + suffix) for name in ("saved.tsv", "home.tsv", "authBlob.json", "playlists.json", "sorts.json")
                 for suffix in ("", ".old", ".3.tmp")]
        for path in files:
            path.write_text("test")
        command("swipe 445 403 445 60 14")
        time.sleep(1.3)
        try:
            command("tap 445 272")
        except (OSError, EOFError):
            pass  # The guest can exit before the devkit replies.
    assert not any(path.exists() for path in files)
    print("PASS offline pairing, OLED default, queue, shuffle, key refusal, lyrics, display shortcut, Aero and device ID on restart, unlink")


if __name__ == "__main__":
    with fresh_install():
        check()
