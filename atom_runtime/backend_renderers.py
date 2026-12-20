"""Native renderer launchers for non-Hyprland desktop backends."""

import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess

from .state import ROOT


def _run(*args):
    result = subprocess.run(args, text=True, capture_output=True, timeout=120)
    if result.returncode:
        raise RuntimeError(
            result.stderr.strip()
            or result.stdout.strip()
            or f"{args[0]} failed"
        )
    return result.stdout.strip()


def install_kde_effect(runtime):
    """Disable the unsafe legacy SceneEffect renderer.

    KWin's QuickSceneEffect grabs the keyboard and intercepts all pointer
    events whenever it becomes visible. A passive desktop decoration cannot
    be implemented with SceneEffect; keep it disabled until the native
    non-interactive KWin renderer is available.
    """
    config = shutil.which("kwriteconfig6") or shutil.which("kwriteconfig")
    dbus = shutil.which("qdbus6") or shutil.which("qdbus")
    if not config:
        raise RuntimeError("не найден kwriteconfig6 для отключения небезопасного KDE effect")
    if not dbus:
        raise RuntimeError("не найден qdbus6 для выгрузки KDE effect")

    _run(
        config,
        "--file",
        "kwinrc",
        "--group",
        "Plugins",
        "--key",
        "atom-kdeEnabled",
        "false",
    )
    # Unload immediately if the old effect is currently active, then apply
    # the disabled setting. The effect must never be allowed to grab input.
    _run(
        dbus,
        "org.kde.KWin",
        "/Effects",
        "org.kde.kwin.Effects.unloadEffect",
        "atom-kde",
    )
    _run(dbus, "org.kde.KWin", "/KWin", "reconfigure")

    data_home = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local/share"))
    shutil.rmtree(data_home / "kwin/effects/atom-kde", ignore_errors=True)
    raise RuntimeError(
        "KDE renderer временно отключён: старый SceneEffect перехватывает "
        "мышь и клавиатуру. Нужен нативный KWin effect без захвата ввода; "
        "безопасный режим оставляет Plasma управляемой."
    )


def build_bspwm_renderer():
    compiler = os.environ.get("CXX", "g++")
    packages = ["x11", "xrender", "xext", "cairo", "json-c"]
    try:
        flags = shlex.split(_run("pkg-config", "--cflags", *packages))
        libs = shlex.split(_run("pkg-config", "--libs", *packages))
    except (OSError, RuntimeError) as error:
        raise RuntimeError(
            "для bspwm-рендера нужны X11, XRender, Xext, Cairo и json-c (pkg-config)"
        ) from error

    source = ROOT / "backends/bspwm/renderer.cpp"
    digest = hashlib.sha256(source.read_bytes() + repr(flags + libs).encode())
    digest.update(_run(compiler, "--version").encode())
    identity = digest.hexdigest()[:20]
    cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache")) / "atom"
    cache.mkdir(parents=True, exist_ok=True, mode=0o700)
    output = cache / f"bspwm-{identity}"
    if not output.exists():
        temporary = output.with_suffix(".tmp")
        try:
            _run(
                compiler,
                "-std=c++20",
                "-O2",
                "-Wall",
                "-Wextra",
                str(source),
                "-o",
                str(temporary),
                *flags,
                *libs,
            )
            os.replace(temporary, output)
        finally:
            temporary.unlink(missing_ok=True)
    return output
