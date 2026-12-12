"""One isolated process per probe. Run after tools/linux-build.sh probes."""
from linux import DATA, OUT, ROOT, boot, command, state, time, wait_for


def probe(name):
    prefix = "fault-" + name
    with boot(ROOT / "build/probes/spotivita.vpk", prefix, expect_fault=True) as proc:
        wait_for(lambda: state()["screen"] == "login")
        stage = DATA / "stage.txt"
        offset = stage.stat().st_size
        try:
            command("ui probe " + name)
            time.sleep(0.5)
            command("ui screen playback")
            alive = state()["screen"] == "playback"
        except (ConnectionError, TimeoutError, OSError):
            alive = False
        events = stage.read_bytes()[offset:].decode().splitlines()
        if f"probe {name}" not in events:
            raise RuntimeError(f"probe {name} did not run")
        print(name, events[1:], "GUI responsive" if alive else f"GUI lost, process status {proc.poll()}",
              f"log: {OUT / (prefix + '.log')}", flush=True)
        return events, alive


if __name__ == "__main__":
    for case in ("network", "memory", "gxm", "null"):
        markers, live = probe(case)
        if case == "network" and (not live or "network status 0" not in markers):
            raise SystemExit("Local connection failure did not recover")
        expected = {"null": "Invalid write at 0x0 ", "memory": "0x80024302", "gxm": "0x805B0007"}
        log = (OUT / ("fault-" + case + ".log")).read_text(errors="replace")
        if case in expected and expected[case] not in log:
            raise SystemExit(f"Missing guest fault: {expected[case]}")
    print("PASS network recovery, allocation refusal, invalid GXM call and null write detected")
