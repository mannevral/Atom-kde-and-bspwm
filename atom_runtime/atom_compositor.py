"""Build and load Atom's compositor renderer against the running Hyprland ABI."""

import fcntl
import hashlib
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

from .state import ROOT


def run(*args):
    result = subprocess.run(args, text=True, capture_output=True, timeout=90)
    if result.returncode:
        raise RuntimeError(
            result.stderr.strip() or result.stdout.strip() or f"{args[0]} failed"
        )
    return result.stdout.strip()


def build(version):
    flags = shlex.split(run("pkg-config", "--cflags", "hyprland", "json-c"))
    libs = shlex.split(run("pkg-config", "--libs", "hyprland", "json-c"))
    includes = [Path(f[2:]) for f in flags if f.startswith("-I")]
    header = next(
        (
            p / "hyprland/src/version.h"
            for p in includes
            if (p / "hyprland/src/version.h").is_file()
        ),
        None,
    )
    if header is None:
        header = next(
            (p / "src/version.h" for p in includes if (p / "src/version.h").is_file()),
            None,
        )
    if header is None:
        raise RuntimeError("нужны заголовки разработки установленной версии Hyprland")
    definitions = dict(
        re.findall(r'^#define\s+(\w+)\s+"([^"]*)"', header.read_text(), re.M)
    )
    try:
        abi = definitions["GIT_COMMIT_HASH"]
        for role, key in (
            ("aq", "AQUAMARINE"),
            ("hu", "HYPRUTILS"),
            ("hg", "HYPRGRAPHICS"),
            ("hc", "HYPRCURSOR"),
            ("hlg", "HYPRLANG"),
        ):
            abi += "_" + role + "_" + definitions[key + "_VERSION"].rsplit(".", 1)[0]
    except KeyError as error:
        raise RuntimeError(f"Incomplete Hyprland version header: {header}") from error
    if abi != version.get("abiHash"):
        raise RuntimeError(
            "заголовки Hyprland не совпадают с работающим композитором; перезапусти сессию после обновления"
        )
    compiler = os.environ.get("CXX", "g++")
    sources = [
        ROOT / "atom/compositor.cpp",
        ROOT / "atom/compositor-shader.hpp",
        ROOT / "atom/interaction.hpp",
        ROOT / "atom/lava.hpp",
        ROOT / "atom/state.hpp",
    ]
    digest = hashlib.sha256(
        (abi + run(compiler, "--version") + repr(flags + libs)).encode()
    )
    for source in sources:
        digest.update(source.read_bytes())
    identity = digest.hexdigest()[:20]
    cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache")) / "atom"
    cache.mkdir(parents=True, exist_ok=True, mode=0o700)
    output = cache / f"field-{identity}.so"
    with (cache / "build.lock").open("w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if not output.exists():
            fd, temporary = tempfile.mkstemp(suffix=".so", dir=cache)
            os.close(fd)
            try:
                run(
                    compiler,
                    "-std=c++26",
                    "-O2",
                    "-shared",
                    "-fPIC",
                    "-fno-gnu-unique",
                    f'-DATOM_BUILD_ID="{identity}"',
                    *flags,
                    str(sources[0]),
                    "-o",
                    temporary,
                    *libs,
                )
                os.replace(temporary, output)
            finally:
                Path(temporary).unlink(missing_ok=True)
    return output, identity


def load(folder, version, plugins):
    output, identity = build(version)
    existing = next((p for p in plugins if p.get("name") == "atom"), None)
    if existing:
        if existing.get("version") != "0.1-" + identity:
            raise RuntimeError(
                "работает другой рендер Atom; заверши его перед запуском обновлённой версии"
            )
    else:
        result = run("hyprctl", "plugin", "load", str(output))
        if result != "ok":
            raise RuntimeError(f"не удалось загрузить Atom: {result}")
    try:
        confirmed = (folder / "compositor-ready").read_text() == identity
    except OSError:
        confirmed = False
    if not confirmed:
        if not existing:
            unload(output)
        raise RuntimeError("рендер Atom не подтвердил запуск")
    return output


def unload(output):
    run("hyprctl", "plugin", "unload", str(output))
