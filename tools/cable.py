"""A test of the console by its USB cable, without a network.

    cable.py make DIR     writes DIR/cspot: a made-up library, muted, offline, and script.txt
    cable.py emulate      runs that folder in Vita3K
    cable.py read FILE OUT  prints script.out and writes its pictures into OUT
"""
import json, re, sys, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent / "vita3k"))
import showcase

SCROLL = ["swipe 640 420 640 120 14", "wait 900", "swipe 640 420 640 120 14", "wait 900",
          "swipe 640 120 640 420 14", "wait 900", "swipe 640 120 640 420 14", "wait 1200"]


def measured(name, steps):
    return ["perf", "ui mark " + name, *steps, "perf"]


def screens(theme):
    out = ["ui theme " + theme, "ui tab library", "ui showcase 0", "wait 2000", "shot"]
    out += measured(f"{theme} home scroll", SCROLL)
    out += ["ui open 1", "wait 900", "shot"] + measured(f"{theme} playlist scroll", SCROLL)
    out += ["ui tab lyrics", "wait 900"] + measured(f"{theme} lyrics glide", ["wait 4000"]) + ["shot"]
    out += ["ui tab settings", "wait 700", "shot"] + measured(f"{theme} settings scroll", SCROLL)
    out += ["ui tab library", "press square", "wait 900", "shot"] + measured(f"{theme} large player", ["wait 2500"])
    return out + ["press circle", "wait 500"]


def script(ends=12):
    end = "ui toast Test fini. Branche un casque, puis débranche-le."
    return ["wait 2500", "state", "perf", "shot", "ui screen playback", "wait 500", *screens("oled"),
            "ui tab queue", "wait 700", "shot", "ui tab search", "wait 700", "shot",
            "ui showcase 4", "ui tab lyrics", "wait 1500", "shot", "log 60000",
            "quit", "wait 2500", "state", "log 60000", "ui screen playback", "wait 500", *screens("light"),
            *screens("aero"), "ui theme oled", "wait 500", "state", "perf", "log 60000",
            *[line for _ in range(ends) for line in (end, "wait 8000")], "state", "log 60000"]


def make(folder):
    data = Path(folder) / "cspot"
    data.mkdir(parents=True, exist_ok=True)
    showcase.DATA = data
    showcase.furnish()
    for flag in ("loopback", "mute"):
        (data / flag).touch()
    (data / "script.txt").write_text("\n".join(script()) + "\n", encoding="utf-8")
    return data


def answers(raw):
    """(command, answer) pairs; a blob is bytes."""
    at = 0
    while at < len(raw):
        end = raw.index(b"\n", at)
        command = raw[at + 2:end].decode()
        at = end + 1
        end = raw.find(b"\n", at)
        if raw[at:at + 2] == b"> " or end < 0:
            yield command, ""
            continue
        head, at = raw[at:end].decode("utf8", "replace"), end + 1
        size = re.fullmatch(r"OK (\d+)", head)
        if command.split()[0] in ("shot", "log", "get") and size:
            yield command, raw[at:at + int(size[1])]
            at += int(size[1])
        else:
            yield command, head
            if raw[at:at + 1] == b"\n":
                at += 1


def read(file, out):
    import io
    from PIL import Image
    out = Path(out); out.mkdir(parents=True, exist_ok=True)
    shots, theme, tab, name, before = 0, "", "", "", None
    for command, answer in answers(Path(file).read_bytes()):
        if command == "shot":
            shots += 1
            if isinstance(answer, bytes):
                Image.open(io.BytesIO(answer)).save(out / f"{shots:02d}-{theme}-{tab}.png")
            continue
        if command.startswith("ui theme"): theme = command.split()[-1]
        if command.startswith(("ui tab", "ui open", "ui showcase")): tab = "-".join(command.split()[1:])
        if command.startswith("press"): tab = command.split()[-1]
        if command.startswith("ui mark"): name = command[8:]; continue
        if command == "perf" and answer.startswith("OK"):
            p = json.loads(answer[3:])
            if name and before:
                n, s = max(1, p["frames"]), (p["time_us"] - before["time_us"]) / 1e6
                cpu = {t["name"]: t["cpu_us"] for t in before["threads"]}
                busy = sorted(((t["cpu_us"] - cpu.get(t["name"], 0)) / s / 1e4, t["name"]) for t in p["threads"])[::-1][:3]
                print(f"{name:24} {n / s:5.1f} fps  late {p['late']:3}/{n:<4} worst gap {p['worst_gap'] / 1000:6.1f} ms"
                      f"  build {p['sum']['build'] / n / 1000:4.1f} ms  heap {p['heap'] / 1048576:5.1f} MB  "
                      + " ".join(f"{who} {share:.0f}%" for share, who in busy))
            before, name = p, ""
            continue
        if command.startswith("log") and isinstance(answer, bytes):
            (out / f"log-{sum(1 for _ in out.glob('log-*')) + 1}.txt").write_bytes(answer)
            continue
        if isinstance(answer, str) and answer.startswith("ERR"):
            print("ERR", command, answer)
    print(shots, "pictures asked")


if __name__ == "__main__":
    if sys.argv[1] == "make":
        print(make(sys.argv[2]))
    elif sys.argv[1] == "read":
        read(sys.argv[2], sys.argv[3])
    else:
        import shutil, linux, player
        with player.fresh_install():
            made = make(linux.DATA.parent / "made")
            shutil.copytree(made, linux.DATA); shutil.rmtree(made.parent)
            t = time.time()
            for last in (False, True):   # opened again after "quit"
                with linux.boot(player.VPK, "cable", expect_exit=not last):
                    out = linux.DATA / "script.out"
                    while time.time() - t < 110 and (b"> ui toast" if last else b"> quit") not in (
                            out.read_bytes() if out.exists() else b""):
                        time.sleep(1)
            shutil.copy(linux.DATA / "script.out", linux.OUT / "script.out")
            print(f"{time.time() - t:.0f} s")
