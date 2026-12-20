"""Desktop backend selection for Atom.

The renderer implementations are deliberately isolated: selecting a backend
must never import another compositor's libraries or inspect its IPC protocol.
"""

import os
import shutil
import subprocess


BACKENDS = ("hyprland", "kde", "bspwm")


def detect_backend(environ=None, which=shutil.which, run=subprocess.run):
    env = os.environ if environ is None else environ
    if env.get("HYPRLAND_INSTANCE_SIGNATURE"):
        return "hyprland"

    desktops = {
        item.strip().lower()
        for item in env.get("XDG_CURRENT_DESKTOP", "").replace(":", ";").split(";")
        if item.strip()
    }
    kde_session = env.get("KDE_FULL_SESSION", "").lower() in {"1", "true", "yes"}
    if env.get("WAYLAND_DISPLAY") and (
        kde_session or "kde" in desktops or "plasma" in desktops
    ):
        return "kde"

    if env.get("DISPLAY") and which("bspc"):
        try:
            result = run(
                ["bspc", "query", "-M"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
                timeout=2,
            )
            if result.returncode == 0:
                return "bspwm"
        except (OSError, subprocess.SubprocessError):
            pass

    raise RuntimeError(
        "не удалось определить окружение. Укажи backend явно: "
        "-hyprland, -kde или -bspwm"
    )


def resolve_backend(
    requested=None, environ=None, which=shutil.which, run=subprocess.run
):
    if requested is None or requested == "auto":
        return detect_backend(environ=environ, which=which, run=run)
    if requested not in BACKENDS:
        raise ValueError(f"неизвестный backend: {requested}")
    return requested
