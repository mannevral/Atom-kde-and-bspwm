"""Atom paths and atomic state writes (standard library only)."""
from dataclasses import dataclass
import os
from pathlib import Path
import tempfile
import json
ROOT = Path(__file__).resolve().parents[1]
@dataclass(frozen=True)
class Paths:
    runtime: Path
    @classmethod
    def current(cls):
        return cls(Path(os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")))

def atomic_json(path, value):
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, delete=False) as stream:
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
