import fcntl
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

from atom_runtime.atom import (
    PROTOCOL,
    hypr_json,
    leases,
    service_ready,
    visual_state,
    color_value,
    client_colors,
)
from atom_runtime.state import ROOT


class AtomProtocolTests(unittest.TestCase):
    def visual(self):
        return dict(
            epochMs=1792750000000,
            reduced=False,
            palette=dict(
                background="#111e23",
                accent="#abcdef",
                cool="#012345",
                foreground="#ffffff",
            ),
        )

    def test_palette_is_semantic_and_preserves_intermediate_colors(self):
        data = self.visual()
        self.assertEqual(visual_state(data), data)
        data["palette"]["cool"] = "#9643ab"
        data["reduced"] = True
        self.assertEqual(visual_state(data), data)

    def test_partial_or_invalid_palette_never_reaches_native_renderer(self):
        for change in (
            {"epochMs": float("nan")},
            {"epochMs": 0},
            {"reduced": "false"},
            {"palette": {"background": "#fff"}},
            {"palette": dict(self.visual()["palette"], accent="#123456junk")},
        ):
            with self.subTest(change=change), self.assertRaises((ValueError, KeyError)):
                visual_state(dict(self.visual(), **change))

    def test_dead_lease_is_removed_and_held_lease_is_retained(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            path = folder / "client-Atom:test"
            with path.open("w") as stream:
                fcntl.flock(stream, fcntl.LOCK_EX)
                self.assertEqual(leases(folder), {"Atom:test"})
            self.assertEqual(leases(folder), set())
            self.assertFalse(path.exists())

    def test_readiness_requires_current_protocol_and_live_process(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            ready = folder / "ready"
            for data in (
                "",
                json.dumps(dict(protocol=PROTOCOL - 1, pid=os.getpid())),
                json.dumps(dict(protocol=PROTOCOL, pid=2147483647)),
            ):
                ready.write_text(data)
                self.assertFalse(service_ready(folder))
            ready.write_text(json.dumps(dict(protocol=PROTOCOL, pid=os.getpid())))
            self.assertTrue(service_ready(folder))

    def test_native_state_publisher_follows_leases_and_theme_then_cleans_up(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp) / "atom/test"
            folder.mkdir(parents=True)
            with (folder / "client-Atom:test").open("w") as stream:
                fcntl.flock(stream, fcntl.LOCK_EX)
                visual = self.visual()
                (folder / "visual.json").write_text(json.dumps(visual))
                worker = subprocess.Popen(
                    [str(ROOT / "bin/atom"), "--watch"],
                    env=dict(
                        os.environ,
                        XDG_RUNTIME_DIR=temp,
                        XDG_STATE_HOME=temp + "/state",
                        HYPRLAND_INSTANCE_SIGNATURE="test",
                    ),
                )
                try:

                    def wait_for(check):
                        until = time.monotonic() + 3
                        while time.monotonic() < until:
                            try:
                                data = json.loads(
                                    (folder / "compositor-state.json").read_text()
                                )
                                if check(data):
                                    return data
                            except (OSError, ValueError):
                                pass
                            time.sleep(0.02)
                        self.fail("publisher did not publish expected state")

                    initial = wait_for(lambda d: d["tokens"] == ["Atom:test"])
                    self.assertEqual(initial["ownerPid"], worker.pid)
                    (folder / "client-Atom:test").write_text('{"color":"#F84"}')
                    wait_for(lambda d: d["nodeColors"].get("Atom:test") == "#ff8844")
                    visual["palette"]["accent"] = "#bc91ab"
                    visual["reduced"] = True
                    (folder / "visual.json").write_text(json.dumps(visual))
                    updated = wait_for(lambda d: d["reduced"])
                    self.assertEqual(updated["palette"], visual["palette"])
                    self.assertNotIn("variant", updated)
                    # An interrupted QML write retains the last complete palette.
                    (folder / "visual.json").write_text("{")
                    time.sleep(0.12)
                    self.assertEqual(
                        json.loads((folder / "compositor-state.json").read_text()),
                        updated,
                    )
                    (folder / "client-Atom:test").unlink()
                    wait_for(lambda d: d["tokens"] == [])
                    self.assertEqual(worker.wait(timeout=4), 0)
                    self.assertFalse((folder / "ready").exists())
                    self.assertFalse((folder / "compositor-state.json").exists())
                finally:
                    if worker.poll() is None:
                        worker.terminate()
                        worker.wait(timeout=3)

    def test_direct_ipc_reads_complete_reply_without_spawning_commands(self):
        with tempfile.TemporaryDirectory(prefix="atom-") as temp:
            folder = Path(temp) / "hypr/test"
            folder.mkdir(parents=True)
            expected = [{"title": "x" * 70000}]
            payload = json.dumps(expected).encode()
            requests = []
            with socket.socket(socket.AF_UNIX) as server:
                server.bind(str(folder / ".socket.sock"))
                server.listen(1)

                def respond():
                    with server.accept()[0] as connection:
                        requests.append(connection.recv(128))
                        connection.sendall(payload[:100])
                        connection.sendall(payload[100:])

                worker = threading.Thread(target=respond)
                worker.start()
                with (
                    patch.dict(
                        os.environ,
                        XDG_RUNTIME_DIR=temp,
                        HYPRLAND_INSTANCE_SIGNATURE="test",
                    ),
                    patch("subprocess.run") as run,
                ):
                    actual = hypr_json("clients")
                    run.assert_not_called()
                worker.join(timeout=1)
                self.assertFalse(worker.is_alive())
                self.assertEqual(actual, expected)
                self.assertEqual(requests, [b"j/clients"])

    def test_per_client_colors_are_validated_and_isolated(self):
        import argparse

        self.assertEqual(color_value("#F84"), "#ff8844")
        self.assertEqual(color_value("COOL"), "cool")
        self.assertEqual(color_value("синий"), "#0000ff")
        self.assertEqual(color_value(" red "), "#ff0000")
        self.assertEqual(color_value("зелёный"), color_value("green"))
        from atom_runtime.atom import main

        with (
            patch("sys.argv", ["atom", "-hyprland", "-c", "синий"]),
            patch("atom_runtime.atom.client", return_value=0) as client,
        ):
            self.assertEqual(main(), 0)
            client.assert_called_once_with("#0000ff", "hyprland")
        for value in ("redd", "#12345678", "#gg0011"):
            with self.assertRaises(argparse.ArgumentTypeError):
                color_value(value)
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            (folder / "client-Atom:a").write_text('{"color":"#F84"}')
            (folder / "client-Atom:b").write_text('{"color":"cool"}')
            self.assertEqual(
                client_colors(folder, ["Atom:a", "Atom:b"]),
                {"Atom:a": "#ff8844", "Atom:b": "cool"},
            )
            (folder / "client-Atom:a").write_text('{"color":"secondary"}')
            self.assertEqual(client_colors(folder, ["Atom:a"]), {"Atom:a": "secondary"})

    def test_mismatched_hyprland_abi_is_rejected_before_compile_or_load(self):
        from atom_runtime.atom_compositor import build
        import shutil

        if (
            not shutil.which("pkg-config")
            or subprocess.run(
                ["pkg-config", "--exists", "hyprland", "json-c"]
            ).returncode
        ):
            self.skipTest("Hyprland development headers are not installed")
        with self.assertRaisesRegex(RuntimeError, "не совпадают"):
            build({"abiHash": "definitely-not-the-running-abi"})


if __name__ == "__main__":
    unittest.main()
