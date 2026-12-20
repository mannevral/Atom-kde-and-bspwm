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
    """Build and load Atom's passive native KWin effect."""
    cmake = shutil.which("cmake")
    config = shutil.which("kwriteconfig6") or shutil.which("kwriteconfig")
    dbus = shutil.which("qdbus6") or shutil.which("qdbus")
    missing = [
        name for name, value in (
            ("cmake", cmake),
            ("kwriteconfig6", config),
            ("qdbus6", dbus),
        ) if not value
    ]
    if missing:
        raise RuntimeError(
            "для нативного KDE-рендера нужны команды: " + ", ".join(missing)
        )

    source = ROOT / "backends/kde/native"
    if not (source / "CMakeLists.txt").is_file():
        raise RuntimeError("исходники нативного KWin effect не найдены")

    cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache")) / "atom" / "kwin"
    cache.mkdir(parents=True, exist_ok=True, mode=0o700)
    build = cache / "build"
    prefix = Path.home() / ".local"
    plugin_dir = prefix / "lib/qt6/plugins/kwin/effects/plugins"
    plugin = plugin_dir / "atom-kde.so"

    _run(
        cmake,
        "-S", str(source),
        "-B", str(build),
        f"-DCMAKE_INSTALL_PREFIX={prefix}",
        "-DKDE_INSTALL_PLUGINDIR=lib/qt6/plugins",
    )
    _run(cmake, "--build", str(build), "--parallel")
    _run(cmake, "--install", str(build))
    # Remove the previous mismatched filename so KWin cannot discover two
    # libraries that advertise the same effect ID.
    (plugin_dir / "atomkwin.so").unlink(missing_ok=True)
    if not plugin.is_file():
        raise RuntimeError(
            f"KWin effect собрался, но библиотека не найдена: {plugin}"
        )

    # Native effects are Qt plugins, so make the per-user plugin directory
    # visible to KWin at the next Plasma login.
    config_home = Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config"))
    env_dir = config_home / "plasma-workspace/env"
    env_dir.mkdir(parents=True, exist_ok=True)
    env_script = env_dir / "atom-kwin-plugin-path.sh"
    plugin_root = str(prefix / "lib/qt6/plugins")
    env_script.write_text(
        "# Add Atom's per-user native KWin plugin directory.\n"
        f'export QT_PLUGIN_PATH="{plugin_root}${{QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}}"\n',
        encoding="utf-8",
    )
    env_script.chmod(0o644)

    # The old QML SceneEffect and its file-read workaround are no longer used.
    data_home = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local/share"))
    shutil.rmtree(data_home / "kwin/effects/atom-kde", ignore_errors=True)
    old_env_script = env_dir / "atom-qml-file-read.sh"
    old_env_script.unlink(missing_ok=True)

    _run(
        config,
        "--file", "kwinrc",
        "--group", "Effect-atom-kde",
        "--key", "RuntimePath",
        str(runtime),
    )
    _run(
        config,
        "--file", "kwinrc",
        "--group", "Plugins",
        "--key", "atom-kdeEnabled",
        "true",
    )

    # Reload so an already-running older plugin cannot remain mapped.
    _run(
        dbus,
        "org.kde.KWin",
        "/Effects",
        "org.kde.kwin.Effects.unloadEffect",
        "atom-kde",
    )
    loaded = _run(
        dbus,
        "org.kde.KWin",
        "/Effects",
        "org.kde.kwin.Effects.loadEffect",
        "atom-kde",
    )
    if loaded.lower() not in {"true", "1"}:
        raise RuntimeError(
            "Нативный Atom effect установлен. Полностью выйди из Plasma и войди "
            "снова, чтобы KWin увидел пользовательский Qt-плагин; затем запусти atom -kde."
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
