"""Offline UI and persistence checks on the actual dev VPK in Vita3K."""
import re
import shutil
from contextlib import contextmanager
from linux import ADDRESS, DATA, ROOT, boot, command, shot, state, time, vitactl, wait_for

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


def check():
    with boot(VPK, "player"):
        wait_for(lambda: state()["screen"] == "login")
        shot("login")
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
        command("ui fixture")
        expect("saved", 0)
        command("tap 125 487")
        expect("tab", "queue")
        assert state()["view"]["queue"]["size"] == 3
        expect("artist_text", "夜空 • 蓝海 • 서울")
        shot("oled")
        command("ui shuffle")
        expect("shuffle", True)
        command("ui shuffle")
        expect("shuffle", False)
        assert state()["view"]["queue"] == {"size": 3, "next": 3}
        command("ui fixture refused")
        expect("issue", "Spotify refused the audio key (code 2). Press play to try again.")
        expect("loading", False)
        assert state()["track"]["paused"]
        shot("refused")
        command("ui fixture")
        expect("issue", "")
        command("tap 256 487")
        expect("tab", "lyrics")
        expect("lyric_line", 2)
        command("tap 361 487")
        expect("saved", 1)
        command("ui tab settings")
        expect("tab", "settings")
        command("tap 820 130")
        expect("theme", "aero")
        shot("aero-settings")
        command("ui tab lyrics")
        wait_for(lambda: not state()["toast"])
        shot("aero-lyrics")
    with boot(VPK, "restart", expect_exit=True):
        wait_for(lambda: state()["screen"] == "login")
        shot("aero-login")
        assert device == (DATA / "device_id").read_text().strip()
        enter()
        expect("theme", "aero")
        expect("saved", 1)
        command("ui tab saved")
        shot("aero-saved")
        command("ui fixture")
        command("tap 361 487")
        expect("saved", 0)
        command("ui tab settings")
        command("tap 554 130")
        expect("theme", "oled")
        assert not (DATA / "aero").exists()
        assert not (DATA / "authBlob.json").exists()
        # Simulate both stages of an interrupted write after startup. No
        # credentials are read from disk on this run.
        files = [DATA / (name + suffix) for name in ("saved.tsv", "authBlob.json")
                 for suffix in ("", ".old", ".tmp")]
        for path in files:
            path.write_text("test")
        command("swipe 676 401 676 69 14")
        time.sleep(1.3)
        try:
            command("tap 680 315")
        except (OSError, EOFError):
            pass  # The guest can exit before the devkit replies.
    assert not any(path.exists() for path in files)
    print("PASS offline pairing, OLED default, queue, shuffle, key refusal, lyrics, saved songs, display shortcut, Aero and device ID on restart, unlink")


if __name__ == "__main__":
    with fresh_install():
        check()
