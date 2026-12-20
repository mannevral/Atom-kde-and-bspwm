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
    data_home = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local/share"))
    package = data_home / "kwin/effects/atom-kde"
    ui = package / "contents/ui"
    ui.mkdir(parents=True, exist_ok=True)
    metadata = ROOT / "backends/kde/metadata.json"
    qml = ROOT / "backends/kde/contents/ui/main.qml"
    qml_text = qml.read_text()
    qml_text = qml_text.replace('"__ATOM_RUNTIME__"', json.dumps(str(runtime)))
    (package / "metadata.json").write_text(metadata.read_text())
    (ui / "main.qml").write_text(qml_text)

    # KWin disables XMLHttpRequest file:// reads unless this variable is
    # present in its environment. Plasma sources these scripts at login.
    config_home = Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config"))
    env_dir = config_home / "plasma-workspace/env"
    env_dir.mkdir(parents=True, exist_ok=True)
    env_script = env_dir / "atom-qml-file-read.sh"
    env_script.write_text(
        "# Allow Atom's KWin effect to read its local compositor state.\\n"
        "export QML_XHR_ALLOW_FILE_READ=1\\n"
    )
    env_script.chmod(0o644)

    config = shutil.which("kwriteconfig6") or shutil.which("kwriteconfig")
    if not config:
        raise RuntimeError("не найден kwriteconfig6 для включения KWin effect")
    _run(
        config,
        "--file",
        "kwinrc",
        "--group",
        "Plugins",
        "--key",
        "atom-kdeEnabled",
        "true",
    )
    dbus = shutil.which("qdbus6") or shutil.which("qdbus")
    if not dbus:
        raise RuntimeError("не найден qdbus6 для перезагрузки конфигурации KWin")
    _run(dbus, "org.kde.KWin", "/KWin", "reconfigure")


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
