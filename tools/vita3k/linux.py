#!/usr/bin/env python3
"""Run the VPK on a private X display, with a disposable emulator profile.

From the repo root, after tools/linux-build.sh dev:
    build/host/python/bin/python tools/vita3k/linux.py setup
    build/host/python/bin/python tools/vita3k/linux.py smoke
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import resource
import shutil
import socket
import subprocess
import sys
import time
import zipfile
from contextlib import contextmanager

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import vitactl

ROOT = Path(__file__).resolve().parents[2]
HOST = ROOT / "build/host"
APP = HOST / "AppDir/AppRun"
PROFILE = APP.parent / "bin/portable"
FS = PROFILE / "fs"
DATA = FS / "ux0/data/cspot"
OUT = ROOT / "build/captures"
ADDRESS = "127.0.0.1"
PUPS = {
    "PSVUPDAT.PUP": ("psv", "2022_0209/rel_f2c7b12fe85496ec88a0391b514d6e3b",
                     "6ef6dc8da6db026f28647713e473486d770087a605c52a8d751bfca7478386cf"),
    "PSP2UPDAT.PUP": ("psp2", "2019_0924/sd_8b5f60b56c3da8365b973dba570c53a5",
                      "f372d306a7f2711125bea29aa75cbcb1eb19724e9648478fba07b8d655b37344"),
}


def download(url, target, digest):
    def matches(path):
        with path.open("rb") as src:
            return hashlib.file_digest(src, "sha256").hexdigest() == digest
    if target.exists() and matches(target):
        return
    temp = target.with_suffix(".part")
    subprocess.run(["curl", "-fsSL", "--retry", "2", url, "-o", temp], check=True)
    if not matches(temp):
        raise ValueError(f"{target.name} checksum mismatch")
    temp.replace(target)


def environment():
    home = HOST / "run"
    home.mkdir(exist_ok=True)
    env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
               XDG_DATA_HOME=str(home / "data"), SDL_AUDIO_DRIVER="dummy",
               SDL_AUDIODRIVER="dummy", SDL_VIDEO_DRIVER="x11", QT_QPA_PLATFORM="offscreen")
    env.pop("WAYLAND_DISPLAY", None)
    return env


def setup():
    HOST.mkdir(parents=True, exist_ok=True)
    if not APP.exists():
        url = "https://api.github.com/repos/Vita3K/Vita3K/releases/tags/continuous"
        meta = json.loads(subprocess.check_output(["curl", "-fsSL", url]))
        asset = next(a for a in meta["assets"] if a["name"] == "Vita3K-x86_64.AppImage")
        file = HOST / "Vita3K.AppImage"
        download(asset["browser_download_url"], file, asset["digest"].removeprefix("sha256:"))
        file.chmod(0o755)
        subprocess.run([file, "--appimage-extract"], cwd=HOST, stdout=subprocess.DEVNULL, check=True)
    PROFILE.mkdir(parents=True, exist_ok=True)
    subprocess.run([APP, "--version"], env=environment(), cwd=HOST, check=True)
    for name, (platform, release, digest) in PUPS.items():
        url = f"http://dus01.{platform}.update.playstation.net/update/{platform}/image/{release}/{name}?dest=us"
        download(url, HOST / name, digest)
        subprocess.run([APP, "--firmware", HOST / name], cwd=HOST, env=environment(), check=True, timeout=180)
    configure()


def configure():
    # Portable mode looks beside the executable, unlike a desktop install.
    for asset in (APP.parent / "share/Vita3K").iterdir():
        link = PROFILE.parent / asset.name
        if not link.exists():
            link.symlink_to(asset)
    path = PROFILE / "config.yml"
    text = path.read_text()
    for key, value in {"initial-setup": "true", "show-welcome": "false", "warn-missing-firmware": "false",
                       "check-for-updates-mode": 0, "discord-rich-presence": "false", "audio-volume": 0,
                       "backend-renderer": "Vulkan", "screenshot-format": 2, "keyboard-take-screenshot": "F9",
                       "validation-layer": "false", "log-level": 2, "cpu-pool-size": 4, "pref-path": '""'}.items():
        text = re.sub(f"^{key}:.*$", f"{key}: {value}", text, flags=re.M)
    path.write_text(text)


def limit_logs():
    # A guest fault can otherwise write gigabytes of identical errors in seconds.
    resource.setrlimit(resource.RLIMIT_FSIZE, (32 << 20, 32 << 20))
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def command(line):
    link = vitactl.Link(ADDRESS, timeout=4)
    try:
        reply = link.text(line)
    finally:
        link.sock.close()
    if not reply.startswith("OK"):
        raise RuntimeError(f"{line}: {reply}")
    return reply[3:]


def state():
    return json.loads(command("state"))


def wait_for(predicate, seconds=15):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        if result := predicate():
            return result
        time.sleep(0.15)
    raise TimeoutError("Vita3K did not reach expected state")


@contextmanager
def boot(vpk, name, dev=True, expect_fault=False, test_ca=None, expect_exit=False, saved_login=None):
    if not re.fullmatch(r"[a-zA-Z0-9_-]+", name):
        raise ValueError("Use a plain file stem")
    if not os.environ.get("DISPLAY"):
        raise RuntimeError("Run on a private X display, e.g. xvfb-run -a")
    if not (FS / "vs0").exists():
        raise RuntimeError("Run setup first")
    with socket.socket() as test:
        if not test.connect_ex((ADDRESS, vitactl.PORT)):
            raise RuntimeError("Another devkit is already running")
    configure()
    OUT.mkdir(exist_ok=True)
    DATA.mkdir(parents=True, exist_ok=True)
    if (DATA / "authBlob.json").exists():
        raise RuntimeError("Use a profile without Spotify credentials")
    if saved_login:   # a made-up account, for access_point.py
        (DATA / "authBlob.json").write_text(saved_login)
    (DATA / "loopback").touch()
    target = FS / "ux0/app/SPOTIVITA"
    with zipfile.ZipFile(vpk) as archive:
        if "eboot.bin" not in archive.namelist() or b"SPOTIVITA" not in archive.read("sce_sys/param.sfo"):
            raise ValueError("Expected a Spotivita VPK")
        if target.exists():
            shutil.rmtree(target)
        archive.extractall(target)
    if test_ca:
        # A temporary root for the local HTTPS test, only inside this profile.
        if not dev:
            raise ValueError("The release must run unmodified")
        shutil.copyfile(test_ca, target / "cacert.pem")
    log = OUT / (name + ".log")
    with log.open("wb") as stream:
        proc = subprocess.Popen([APP, "--frontend", "sdl", "-B", "Vulkan", "-r", "SPOTIVITA"],
                                cwd=HOST, env=environment(), preexec_fn=limit_logs,
                                stdout=stream, stderr=subprocess.STDOUT)
        try:
            def ready():
                if proc.poll() is not None:
                    raise RuntimeError(f"Vita3K exited ({proc.returncode}), see {log}")
                try:
                    return command("ping") == "pong"
                except OSError:
                    return False
            if dev:
                wait_for(ready, 40)
            yield proc
            if expect_exit:
                wait_for(lambda: "The app exited with code 0" in log.read_text(errors="replace"), 4)
            elif proc.poll() is not None:
                raise RuntimeError(f"Vita3K stopped during test, see {log}")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(4)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
    if not expect_fault:
        with log.open(errors="replace") as lines:
            for line in lines:
                if "[invalid_access]" in line or "SCE_GXM_ERROR_" in line or "SCE_KERNEL_ERROR_FAULT" in line:
                    raise RuntimeError(f"Guest fault in {log}: {line.rstrip()}")


def shot(name):
    from PIL import Image, ImageGrab
    time.sleep(0.65)
    windows = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True)
    rect = re.search(r'.*SPOTIVITA.*?\s(\d+)x(\d+)[+-]\d+[+-]\d+\s+([+-]\d+)([+-]\d+)', windows)
    if not rect:
        raise RuntimeError("Vita3K window missing")
    width, height, x, y = map(int, rect.groups())
    target = OUT / (name + ".png")
    if os.environ.get("WAYLAND_DISPLAY") and shutil.which("os"):
        # Rootless Xwayland can't read the composited root window.
        subprocess.run(["os", "screen", "shot", "--out", target], check=True, stdout=subprocess.DEVNULL)
        frame = Image.open(target).crop((x, y, x + width, y + height))
    else:
        frame = ImageGrab.grab((x, y, x + width, y + height), xdisplay=os.environ["DISPLAY"])
    if frame.convert("L").getextrema()[1] < 32 or (width, height) != (960, 544):
        raise RuntimeError(f"Bad frame {width}x{height}")
    frame.save(OUT / (name + ".png"))


def smoke(vpk, name):
    with boot(vpk, name):
        wait_for(lambda: state()["screen"] == "login")
        shot(name + "-login")
        command("ui screen playback")
        wait_for(lambda: state()["screen"] == "playback")
        shot(name + "-player")
        command("press select")
        wait_for(lambda: state()["view"]["tab"] == "search")
        command("ui tab settings")
        wait_for(lambda: state()["view"]["tab"] == "settings")
        shot(name + "-settings")
    print("PASS login, playback, SELECT, search, settings")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["setup", "smoke", "release"])
    parser.add_argument("--name", default="smoke")
    args = parser.parse_args()
    if args.action == "setup":
        setup()
    elif args.action == "release":
        with boot(ROOT / "build/release/spotivita.vpk", "release", False):
            time.sleep(8)
            shot("release")
            if vitactl.listens(ADDRESS, vitactl.PORT):
                raise RuntimeError("Release exposes the devkit")
        print("PASS release frame, no devkit listener")
    else:
        smoke(ROOT / "build/dev/spotivita.vpk", args.name)
