"""Validated palette snapshots and atomic state-file writes."""

import json
import math
import os
from pathlib import Path
import re
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def visual_state(value):
    """Accept only complete semantic palettes; never publish a partial QML write."""
    palette = {
        key: value["palette"][key]
        for key in ("background", "accent", "cool", "foreground")
    }
    if "secondary" in value["palette"]:
        palette["secondary"] = value["palette"]["secondary"]
    if any(
        not isinstance(c, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", c)
        for c in palette.values()
    ):
        raise ValueError("invalid semantic palette")
    epoch = value["epochMs"]
    if type(epoch) not in (float, int) or not math.isfinite(epoch) or epoch <= 0:
        raise ValueError("invalid epoch")
    if type(value["reduced"]) is not bool:
        raise ValueError("invalid motion preference")
    return dict(palette=palette, epochMs=epoch, reduced=value["reduced"])


def atomic_json(path, value):
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="w", dir=path.parent, delete=False
        ) as stream:
            temporary = Path(stream.name)
            json.dump(value, stream, ensure_ascii=False, indent=2)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
        descriptor = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(descriptor)
        finally:
            os.close(descriptor)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
