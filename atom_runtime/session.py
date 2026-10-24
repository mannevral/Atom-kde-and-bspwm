"""Hyprland IPC and the files shared by Atom clients and the palette worker."""

import argparse
from contextlib import ExitStack
import fcntl
import json
import os
from pathlib import Path
import socket
import tempfile
import uuid

from .colors import color_value
from .state import atomic_json

PROTOCOL = 2
MAX_CORES = 16


def runtime():
    signature = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE", "none")
    base = Path(os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}"))
    folder = base / "atom" / Path(signature).name
    folder.mkdir(parents=True, exist_ok=True, mode=0o700)
    return folder


def hypr_json(command):
    base = os.environ.get("XDG_RUNTIME_DIR")
    signature = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE")
    if not base or not signature:
        raise RuntimeError(
            "Atom requires a local Hyprland session with XDG_RUNTIME_DIR set"
        )
    path = Path(base) / "hypr" / signature / ".socket.sock"
    with socket.socket(socket.AF_UNIX) as connection:
        connection.settimeout(2)
        connection.connect(str(path))
        connection.sendall(("j/" + command).encode())
        chunks = []
        while chunk := connection.recv(65536):
            chunks.append(chunk)
    try:
        return json.loads(b"".join(chunks))
    except json.JSONDecodeError as error:
        raise RuntimeError(
            f"Hyprland returned an invalid JSON reply for {command}"
        ) from error


def color_path(folder, token):
    return folder / f"color-{token}.json"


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
                    color_path(folder, path.name.removeprefix("client-")).unlink(
                        missing_ok=True
                    )
        except FileNotFoundError:
            pass
    return tokens


class ClientLease:
    """Hold a lock for the client's lifetime; publish color changes separately.

    Replacing the lock file would release its ownership from the reader's point
    of view. A separate atomic JSON file lets readers see a complete color update
    without disturbing that lock.
    """

    def __init__(self, folder, color):
        self.folder = folder
        self.color = color
        self.token = "Atom:" + uuid.uuid4().hex
        self.path = folder / ("client-" + self.token)
        self._cleanup = None

    def __enter__(self):
        with (self.folder / "admission.lock").open("a") as admission:
            fcntl.flock(admission, fcntl.LOCK_EX)
            if len(leases(self.folder)) >= MAX_CORES:
                raise RuntimeError(f"одновременно поддерживается до {MAX_CORES} ядер")
            with ExitStack() as cleanup:
                stream = tempfile.NamedTemporaryFile(
                    mode="w+", prefix=".client-", dir=self.folder, delete=False
                )
                temporary = Path(stream.name)
                cleanup.callback(stream.close)
                cleanup.callback(temporary.unlink, missing_ok=True)
                cleanup.callback(
                    color_path(self.folder, self.token).unlink, missing_ok=True
                )
                cleanup.callback(self.path.unlink, missing_ok=True)
                fcntl.flock(stream, fcntl.LOCK_EX)
                json.dump({"pid": os.getpid(), "color": self.color}, stream)
                stream.flush()
                self.set_color(self.color)
                # The watcher must never see a lease before its lock is held.
                os.replace(temporary, self.path)
                self._cleanup = cleanup.pop_all()
        return self

    def set_color(self, color):
        atomic_json(color_path(self.folder, self.token), {"color": color})
        self.color = color

    def __exit__(self, *exception):
        return self._cleanup.__exit__(*exception)


def client_colors(folder, tokens):
    colors = {}
    for token in tokens:
        path = color_path(folder, token)
        if not path.exists():
            # Clients from the first release keep their color in the lease.
            path = folder / ("client-" + token)
        try:
            value = json.loads(path.read_text())
            colors[token] = color_value(value.get("color", "theme"))
        except (
            OSError,
            ValueError,
            TypeError,
            AttributeError,
            argparse.ArgumentTypeError,
        ):
            continue
    return colors


def service_ready(folder):
    try:
        data = json.loads((folder / "ready").read_text())
        if not isinstance(data, dict) or type(data.get("protocol")) is not int:
            return False
        if data["protocol"] != PROTOCOL:
            return False
        pid = data.get("pid")
        if type(pid) is not int or not 0 < pid <= 2**31 - 1:
            return False
        os.kill(pid, 0)
        return True
    except (OSError, ValueError):
        return False
