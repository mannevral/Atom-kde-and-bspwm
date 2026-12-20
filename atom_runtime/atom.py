"""Command-line client and palette-worker lifecycle."""

import argparse
from contextlib import contextmanager, ExitStack
import fcntl
import json
import os
import select
import signal
import subprocess
import sys
import termios
import time
import tty

from .backend import BACKENDS, resolve_backend
from .colors import color_value, next_theme_role
from .session import (
    ClientLease,
    MAX_CORES,
    PROTOCOL,
    client_colors,
    hypr_json,
    leases,
    runtime,
    service_ready,
)
from .state import ROOT, atomic_json, visual_state


@contextmanager
def signal_handlers(handler):
    previous = {}
    try:
        for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
            previous[sig] = signal.signal(sig, handler)
        yield
    finally:
        for sig, old in previous.items():
            signal.signal(sig, old)


@contextmanager
def terminal_session(token):
    saved = termios.tcgetattr(sys.stdin)
    entered = False
    try:
        tty.setcbreak(sys.stdin)
        entered = True
        sys.stdout.write("\033[22;0t\033]2;" + token + "\007\033[?1049h\033[?25l")
        sys.stdout.flush()
        yield
    finally:
        try:
            if entered:
                sys.stdout.write("\033[0m\033[?25h\033[?1049l\033[23;0t")
                sys.stdout.flush()
        finally:
            termios.tcsetattr(sys.stdin, termios.TCSADRAIN, saved)


def clear_readiness(folder):
    (folder / "ready").unlink(missing_ok=True)
    (folder / "compositor-state.json").unlink(missing_ok=True)


def stop_process(process):
    if process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


def watch():
    folder = runtime()
    previous = None
    colors = {}
    visual = None
    empty_since = None
    stopping = False

    def stop(_sig, _frame):
        nonlocal stopping
        stopping = True

    with signal_handlers(stop):
        try:
            while not stopping:
                tokens = sorted(leases(folder))[:MAX_CORES]
                if not tokens:
                    empty_since = empty_since or time.monotonic()
                    if time.monotonic() - empty_since > 2:
                        return 0
                else:
                    empty_since = None
                try:
                    visual = visual_state(
                        json.loads((folder / "visual.json").read_text())
                    )
                except (OSError, ValueError, KeyError, TypeError):
                    pass
                if visual:
                    colors = {
                        token: color
                        for token, color in colors.items()
                        if token in tokens
                    }
                    colors.update(client_colors(folder, tokens))
                    data = dict(
                        visual,
                        tokens=tokens,
                        ownerPid=os.getpid(),
                        nodeColors=colors.copy(),
                    )
                    if data != previous:
                        atomic_json(folder / "compositor-state.json", data)
                        previous = data
                        atomic_json(
                            folder / "ready", dict(protocol=PROTOCOL, pid=os.getpid())
                        )
                time.sleep(0.05)
        finally:
            clear_readiness(folder)
    return 0


def overlay(backend):
    from .atom_compositor import load, unload

    folder = runtime()
    with (folder / "overlay.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return 0

        child = None
        renderer = None
        stopping = False

        def stop(_sig, _frame):
            nonlocal stopping
            stopping = True
            for process in (child, renderer):
                if process is not None and process.poll() is None:
                    process.terminate()

        with signal_handlers(stop), ExitStack() as cleanup:
            clear_readiness(folder)
            (folder / "visual.json").unlink(missing_ok=True)
            if backend == "hyprland":
                output = load(folder, hypr_json("version"), hypr_json("plugin list"))
                cleanup.callback(unload, output)
            elif backend == "kde":
                from .backend_renderers import install_kde_effect

                install_kde_effect(folder)
            elif backend != "bspwm":
                raise RuntimeError(f"неподдерживаемый backend: {backend}")

            cleanup.callback(clear_readiness, folder)
            if stopping:
                return 0
            env = dict(
                os.environ,
                ATOM_RUNTIME=str(folder),
                ATOM_PYTHON=sys.executable,
                ATOM_COMMAND=str(ROOT / "bin/atom"),
                ATOM_BACKEND=backend,
            )
            child = subprocess.Popen(
                ["quickshell", "-p", str(ROOT / "shell/atom.qml")], env=env
            )
            cleanup.callback(stop_process, child)
            if backend == "bspwm":
                from .backend_renderers import build_bspwm_renderer

                binary = build_bspwm_renderer()
                renderer_log = (folder / "overlay.log").open("a")
                cleanup.callback(renderer_log.close)
                renderer = subprocess.Popen(
                    [str(binary), str(folder)],
                    stdin=subprocess.DEVNULL,
                    stdout=renderer_log,
                    stderr=renderer_log,
                )
                cleanup.callback(stop_process, renderer)
            if stopping:
                stop_process(child)
            while child.poll() is None:
                if renderer is not None and renderer.poll() not in (None, 0):
                    stop_process(child)
                    raise RuntimeError("bspwm renderer завершился с ошибкой")
                time.sleep(0.1)
            return 0 if stopping else child.returncode


def stop_legacy(folder, identity):
    # Let the old worker release its lock before starting its replacement.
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
        subprocess.run(
            ["quickshell", "kill", "-p", str(ROOT / "shell/atom.qml")],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=5,
        )
        deadline = time.monotonic() + 5
        while ready.exists() and time.monotonic() < deadline:
            time.sleep(0.05)
        # The worker removes readiness before its parent unloads the plugin.
        # Wait for that parent too, so the replacement cannot lose the lock race.
        with (folder / "overlay.lock").open("a") as lock:
            while True:
                try:
                    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    break
                except BlockingIOError:
                    if time.monotonic() >= deadline:
                        raise RuntimeError(
                            "старый рендер Atom ещё завершает работу; повтори запуск"
                        )
                    time.sleep(0.05)


def background(folder):
    try:
        value = visual_state(json.loads((folder / "visual.json").read_text()))[
            "palette"
        ]["background"][1:]
        # A darker shade of the live surface gives the luminous material depth.
        shade = 0.38
        return (
            "\033[48;2;"
            + ";".join(str(round(int(value[i : i + 2], 16) * shade)) for i in (0, 2, 4))
            + "m"
        )
    except (OSError, ValueError, KeyError, TypeError):
        return "\033[49m"


def wait_for_service(folder, launcher, stopping):
    deadline = time.monotonic() + 90
    while not service_ready(folder):
        if stopping():
            return False
        if launcher.poll() not in (None, 0) or time.monotonic() > deadline:
            raise RuntimeError(
                f"рендер Atom не запустился; журнал: {folder / 'overlay.log'}"
            )
        time.sleep(0.05)
    return True


def run_terminal(folder, lease, stopping):
    last = None
    while not stopping():
        state = (os.get_terminal_size(), background(folder))
        if state != last:
            sys.stdout.write(state[1] + "\033[2J\033[H")
            sys.stdout.flush()
            last = state
        if select.select([sys.stdin], [], [], 0.1)[0]:
            keys = os.read(sys.stdin.fileno(), 32)
            if not keys or any(key in keys for key in (b"q", b"Q", b"\x1b", b"\x03")):
                return
            if b"c" in keys or b"C" in keys:
                lease.set_color(next_theme_role(lease.color))
        if not service_ready(folder):
            raise RuntimeError("рендер Atom остановился")


def client(color="theme", backend="hyprland"):
    if not sys.stdin.isatty() or not sys.stdout.isatty():
        raise RuntimeError("запусти Atom внутри терминала")
    if backend == "hyprland":
        from .atom_compositor import build

        if not os.environ.get("HYPRLAND_INSTANCE_SIGNATURE"):
            raise RuntimeError("Atom требует сессию Hyprland")
        folder = runtime()
        _, identity = build(hypr_json("version"))
        stop_legacy(folder, identity)
    elif backend == "kde":
        if not os.environ.get("WAYLAND_DISPLAY"):
            raise RuntimeError("KDE backend требует Wayland-сессию")
        folder = runtime()
    elif backend == "bspwm":
        if not os.environ.get("DISPLAY"):
            raise RuntimeError("bspwm backend требует X11 DISPLAY")
        folder = runtime()
    else:
        raise RuntimeError(f"неподдерживаемый backend: {backend}")

    stopping = False

    def stop(_sig, _frame):
        nonlocal stopping
        stopping = True

    with signal_handlers(stop), ClientLease(folder, color) as lease:
        with (folder / "overlay.log").open("a") as log:
            launcher = subprocess.Popen(
                [
                    sys.executable,
                    str(ROOT / "bin/atom"),
                    "--backend",
                    backend,
                    "--overlay",
                ],
                stdin=subprocess.DEVNULL,
                stdout=log,
                stderr=log,
                start_new_session=True,
            )
        try:
            if wait_for_service(folder, launcher, lambda: stopping):
                with terminal_session(lease.token):
                    run_terminal(folder, lease, lambda: stopping)
        finally:
            launcher.poll()
    return 0


def main():
    parser = argparse.ArgumentParser(
        description="Atom — связанные пиксельные ядра. Выход: Q / Esc / Ctrl+C."
    )
    backend_group = parser.add_mutually_exclusive_group()
    backend_group.add_argument(
        "--backend", choices=BACKENDS, help="явно выбрать renderer backend"
    )
    backend_group.add_argument(
        "-hyprland",
        dest="backend",
        action="store_const",
        const="hyprland",
        help="использовать рендер Hyprland",
    )
    backend_group.add_argument(
        "-kde",
        dest="backend",
        action="store_const",
        const="kde",
        help="использовать рендер KDE Plasma Wayland",
    )
    backend_group.add_argument(
        "-bspwm",
        dest="backend",
        action="store_const",
        const="bspwm",
        help="использовать рендер bspwm/X11",
    )
    parser.add_argument("--overlay", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--watch", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument(
        "--build",
        action="store_true",
        help="собрать GPU-рендер без загрузки в Hyprland",
    )
    parser.add_argument(
        "-c",
        "--color",
        type=color_value,
        default="theme",
        help="цвет ядра: red, blue, синий, '#RRGGBB', accent/cool/secondary; C меняет цвет",
    )
    args = parser.parse_args()
    try:
        backend = resolve_backend(args.backend)
        if args.build:
            if backend != "hyprland":
                raise RuntimeError("--build сейчас собирает только Hyprland plugin")
            from .atom_compositor import build

            print(build(hypr_json("version"))[0])
            return 0
        if args.watch:
            return watch()
        if args.overlay:
            return overlay(backend)
        return client(args.color, backend)
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"Atom: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
