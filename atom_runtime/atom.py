"""Text-free terminal leases and live palette for Atom's single GPU field."""
import argparse
import fcntl
import json
import math
import os
from pathlib import Path
import re
import select
import signal
import socket
import subprocess
import sys
import termios
import time
import tty
import uuid

from .state import Paths, ROOT, atomic_json

PROTOCOL = 1


def runtime():
    signature = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE", "none")
    folder = Paths.current().runtime / "atom" / Path(signature).name
    folder.mkdir(parents=True, exist_ok=True, mode=0o700)
    return folder


def hypr_json(command):
    path = Path(os.environ["XDG_RUNTIME_DIR"]) / "hypr" / os.environ["HYPRLAND_INSTANCE_SIGNATURE"] / ".socket.sock"
    with socket.socket(socket.AF_UNIX) as connection:
        connection.settimeout(2)
        connection.connect(str(path))
        connection.sendall(("j/" + command).encode())
        chunks = []
        while True:
            chunk = connection.recv(65536)
            if not chunk:
                break
            chunks.append(chunk)
    return json.loads(b"".join(chunks))


def leases(folder):
    tokens = set()
    for path in folder.glob("client-*"):
        try:
            with path.open("r+") as stream:
                try:
                    fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
                except BlockingIOError:
                    tokens.add(path.name.removeprefix("client-"))
                else:
                    path.unlink(missing_ok=True)
        except FileNotFoundError:
            pass
    return tokens


def visual_state(value):
    """Accept only complete semantic palettes; never publish a partial QML write."""
    palette = {key: value["palette"][key] for key in ("background", "accent", "cool", "foreground")}
    if "secondary" in value["palette"]:
        palette["secondary"] = value["palette"]["secondary"]
    if any(not isinstance(c, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", c) for c in palette.values()):
        raise ValueError("invalid semantic palette")
    epoch = value["epochMs"]
    if type(epoch) not in (float, int) or not math.isfinite(epoch) or epoch <= 0:
        raise ValueError("invalid epoch")
    if type(value["reduced"]) is not bool:
        raise ValueError("invalid motion preference")
    return dict(palette=palette, epochMs=epoch, reduced=value["reduced"])


NAMED_COLORS = {
    "red": "#ff0000", "blue": "#0000ff", "green": "#00ff00",
    "yellow": "#ffff00", "orange": "#ff8800", "purple": "#8000ff",
    "pink": "#ff69b4", "cyan": "#00ffff", "white": "#ffffff", "black": "#000000",
}
COLOR_ALIASES = dict(zip(
    ("красный", "синий", "зелёный", "желтый", "оранжевый", "фиолетовый", "розовый", "бирюзовый", "белый", "черный"),
    NAMED_COLORS))
COLOR_ALIASES.update({"зеленый":"green", "жёлтый":"yellow", "чёрный":"black", "голубой":"cyan", "violet":"purple"})


def color_value(value):
    value = value.strip().lower()
    value = NAMED_COLORS.get(COLOR_ALIASES.get(value,value),value)
    if value in ("theme", "accent", "cool", "secondary"):
        return value
    if re.fullmatch(r"#[0-9a-f]{3}", value):
        return "#" + "".join(c*2 for c in value[1:])
    if re.fullmatch(r"#[0-9a-f]{6}", value):
        return value
    raise argparse.ArgumentTypeError("цвет: red/blue/green…, красный/синий…, '#RRGGBB' или accent/cool/secondary")


def client_colors(folder, tokens):
    colors = {}
    for token in tokens:
        try:
            colors[token] = color_value(json.loads((folder / ("client-"+token)).read_text()).get("color", "theme"))
        except (OSError, ValueError, TypeError, AttributeError, argparse.ArgumentTypeError):
            pass
    return colors


def watch():
    folder = runtime()
    previous = None
    visual = None
    empty_since = None
    stopping = False

    def stop(_sig, _frame):
        nonlocal stopping
        stopping = True

    for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        signal.signal(sig, stop)
    try:
        while not stopping:
            tokens = sorted(leases(folder))[:16]
            if not tokens:
                empty_since = empty_since or time.monotonic()
                if time.monotonic() - empty_since > 2:
                    return 0
            else:
                empty_since = None
            try:
                visual = visual_state(json.loads((folder / "visual.json").read_text()))
            except (OSError, ValueError, KeyError, TypeError):
                pass
            if visual:
                data = dict(visual, tokens=tokens, ownerPid=os.getpid(), nodeColors=client_colors(folder,tokens))
                if data != previous:
                    atomic_json(folder / "compositor-state.json", data)
                    previous = data
                    atomic_json(folder / "ready", dict(protocol=PROTOCOL, pid=os.getpid()))
            time.sleep(.05)
    finally:
        (folder / "ready").unlink(missing_ok=True)
        (folder / "compositor-state.json").unlink(missing_ok=True)
    return 0


def overlay():
    from .atom_compositor import load, unload
    folder = runtime()
    with (folder / "overlay.lock").open("w") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return 0
        (folder / "ready").unlink(missing_ok=True)
        (folder / "visual.json").unlink(missing_ok=True)
        output = load(folder, hypr_json("version"), hypr_json("plugin list"))
        env = dict(os.environ, ATOM_RUNTIME=str(folder),
                   ATOM_PYTHON=sys.executable, ATOM_COMMAND=str(ROOT / "bin/atom"))
        child = None
        try:
            child = subprocess.Popen(["quickshell", "-p", str(ROOT / "shell/atom.qml")], env=env)
            return child.wait()
        finally:
            (folder / "ready").unlink(missing_ok=True)
            (folder / "compositor-state.json").unlink(missing_ok=True)
            if child and child.poll() is None:
                child.terminate()
                child.wait(timeout=3)
            unload(output)


def service_ready(folder):
    try:
        data = json.loads((folder / "ready").read_text())
        if data["protocol"] != PROTOCOL:
            return False
        os.kill(data["pid"], 0)
        return True
    except (OSError, ValueError, KeyError, TypeError):
        return False


def stop_legacy(folder, identity):
    # Older workers cannot understand live styles. Stop only Atom's service;
    # its clients restore their terminal before the new instance starts.
    ready = folder / "ready"
    try:
        data = json.loads(ready.read_text())
        outdated = data.get("protocol") != PROTOCOL
        try:
            outdated = outdated or (folder / "compositor-ready").read_text() != identity
        except OSError:
            outdated = True
    except (ValueError, AttributeError):
        outdated = True
    except FileNotFoundError:
        return
    if outdated:
        subprocess.run(["quickshell", "kill", "-p", str(ROOT / "shell/atom.qml")],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5)
        deadline = time.monotonic() + 5
        while ready.exists() and time.monotonic() < deadline:
            time.sleep(.05)
        # The worker removes readiness before its parent unloads the plugin.
        # Wait for that parent too, so the replacement cannot lose the lock race.
        with (folder / "overlay.lock").open("a") as lock:
            while True:
                try:
                    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    break
                except BlockingIOError:
                    if time.monotonic() >= deadline:
                        raise RuntimeError("старый рендер Atom ещё завершает работу; повтори запуск")
                    time.sleep(.05)


def background(folder):
    try:
        value = visual_state(json.loads((folder / "visual.json").read_text()))["palette"]["background"][1:]
        # A darker shade of the live surface gives the luminous material depth.
        shade = .38
        return "\033[48;2;" + ";".join(str(round(int(value[i:i+2], 16)*shade)) for i in (0, 2, 4)) + "m"
    except (OSError, ValueError, KeyError, TypeError):
        return "\033[49m"


def client(color="theme"):
    if not sys.stdin.isatty() or not sys.stdout.isatty():
        raise RuntimeError("запусти Atom внутри терминала")
    if not os.environ.get("HYPRLAND_INSTANCE_SIGNATURE"):
        raise RuntimeError("Atom требует сессию Hyprland")
    folder = runtime()
    from .atom_compositor import build
    _, identity = build(hypr_json("version"))
    stop_legacy(folder, identity)
    token = "Atom:" + uuid.uuid4().hex
    path = folder / ("client-" + token)
    # Serialize admission so simultaneous terminals cannot exceed shader limits.
    with (folder / "admission.lock").open("w") as admission:
        fcntl.flock(admission, fcntl.LOCK_EX)
        if len(leases(folder)) >= 16:
            raise RuntimeError("одновременно поддерживается до 16 ядер")
        lease = path.open("w")
        fcntl.flock(lease, fcntl.LOCK_EX)
        json.dump(dict(renderer="compositor", pid=os.getpid(), color=color), lease)
        lease.flush()
    saved = termios.tcgetattr(sys.stdin)
    stopping = entered = False
    launcher = None

    def stop(_signum, _frame):
        nonlocal stopping
        stopping = True

    handlers = {s: signal.signal(s, stop) for s in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP)}
    try:
        with (folder / "overlay.log").open("a") as log:
            launcher = subprocess.Popen([sys.executable, str(ROOT / "bin/atom"), "--overlay"],
                                        stdin=subprocess.DEVNULL, stdout=log, stderr=log, start_new_session=True)
        deadline = time.monotonic() + 90
        while not service_ready(folder):
            if stopping:
                return 0
            if launcher.poll() not in (None, 0) or time.monotonic() > deadline:
                raise RuntimeError(f"рендер Atom не запустился; журнал: {folder / 'overlay.log'}")
            time.sleep(.05)
        tty.setcbreak(sys.stdin)
        entered = True
        sys.stdout.write("\033[22;0t\033]2;" + token + "\007\033[?1049h\033[?25l")
        last = None
        while not stopping:
            launcher.poll()
            state = (os.get_terminal_size(), background(folder))
            if state != last:
                sys.stdout.write(state[1] + "\033[2J\033[H")
                sys.stdout.flush()
                last = state
            if select.select([sys.stdin], [], [], .1)[0]:
                keys = os.read(sys.stdin.fileno(), 32)
                if not keys or any(c in keys for c in (b"q", b"Q", b"\x1b", b"\x03")):
                    break
                if b"c" in keys or b"C" in keys:
                    roles = ("accent", "cool", "secondary", "theme")
                    color = roles[(roles.index(color)+1)%len(roles)] if color in roles else roles[0]
                    lease.seek(0)
                    json.dump(dict(renderer="compositor", pid=os.getpid(), color=color), lease)
                    lease.truncate(); lease.flush()
            if not service_ready(folder):
                raise RuntimeError("рендер Atom остановился")
    finally:
        termios.tcsetattr(sys.stdin, termios.TCSADRAIN, saved)
        if entered:
            sys.stdout.write("\033[0m\033[?25h\033[?1049l\033[23;0t")
            sys.stdout.flush()
        path.unlink(missing_ok=True)
        lease.close()
        if launcher:
            launcher.poll()
        for sig, handler in handlers.items():
            signal.signal(sig, handler)
    return 0


def main():
    parser = argparse.ArgumentParser(description="Atom — связанные пиксельные ядра. Выход: Q / Esc / Ctrl+C.")
    parser.add_argument("--overlay", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--watch", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--build", action="store_true", help="собрать GPU-рендер без загрузки в Hyprland")
    # Previous launch commands remain valid; all select the single lava design.
    parser.add_argument("--style", choices=("lava", "lavat", "living", "mercury", "aurora", "plasma"), help=argparse.SUPPRESS)
    parser.add_argument("-c", "--color", type=color_value, default="theme", help="цвет ядра: red, blue, синий, '#RRGGBB', accent/cool/secondary; C меняет цвет")
    args = parser.parse_args()
    try:
        if args.build:
            from .atom_compositor import build
            print(build(hypr_json("version"))[0])
            return 0
        return watch() if args.watch else overlay() if args.overlay else client(args.color)
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"Atom: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
