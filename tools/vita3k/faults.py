"""One isolated process per probe. Run after tools/linux-build.sh probes."""
import re
import subprocess
from linux import DATA, OUT, ROOT, boot, command, state, time, wait_for

STAGE = DATA / "stage.txt"   # written by the probes, removed at each launch


def stages():
    return STAGE.read_text() if STAGE.exists() else ""


def probe(name):
    prefix = "fault-" + name
    with boot(ROOT / "build/probes/spotivita.vpk", prefix, expect_fault=True) as proc:
        wait_for(lambda: state()["screen"] == "login")
        before = len(stages())
        try:
            command("ui probe " + name)
            time.sleep(0.5)
            command("ui screen playback")
            alive = state()["screen"] == "playback"
        except (ConnectionError, TimeoutError, OSError):
            alive = False
        events = stages()[before:].splitlines()
        if f"probe {name}" not in events:
            raise RuntimeError(f"probe {name} did not run")
        print(name, events[1:], "GUI responsive" if alive else f"GUI lost, process status {proc.poll()}",
              f"log: {OUT / (prefix + '.log')}", flush=True)
        return events, alive


def decode():
    """A song decoded on a cspot thread, which must have stack to spare: the
    console stops a thread that runs past its stack, Vita3K does not."""
    song = DATA / "probe.ogg"
    with boot(ROOT / "build/probes/spotivita.vpk", "decode"):
        wait_for(lambda: state()["screen"] == "login")
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                        "anoisesrc=d=3:c=pink:r=44100:a=0.3", "-ac", "2", "-c:a", "libvorbis", "-q:a", "5", song],
                       check=True)
        try:
            command("ui probe decode")
            line = wait_for(lambda: re.search(r"decode stack (\d+) used (\d+) pcm (-?\d+)",
                                              stages()), 30)
        finally:
            song.unlink()
    size, used, pcm = map(int, line.groups())
    print(line.group(0), flush=True)
    if pcm != 3 * 44100 * 4:
        raise SystemExit("The song was not decoded whole")
    if size < 4 * used:
        raise SystemExit("A cspot thread has too little stack")


if __name__ == "__main__":
    for case in ("network", "memory", "gxm", "null"):
        markers, live = probe(case)
        if case == "network" and (not live or "network status 0" not in markers):
            raise SystemExit("Local connection failure did not recover")
        # Outside a scene: 6 in the SDK and Vita3K 4805, 7 in Vita3K 4555.
        expected = {"null": "Invalid write at 0x0 ", "memory": "0x80024302", "gxm": "0x805B000[67]"}
        log = (OUT / ("fault-" + case + ".log")).read_text(errors="replace")
        if case in expected and not re.search(expected[case], log):
            raise SystemExit(f"Missing guest fault: {expected[case]}")
    decode()
    print("PASS a song decoded with stack to spare")
    print("PASS network recovery, allocation refusal, invalid GXM call and null write detected")
