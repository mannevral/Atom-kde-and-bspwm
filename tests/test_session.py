import io
import json
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import termios
import unittest
from unittest.mock import patch, Mock

from atom_runtime import atom
from atom_runtime.session import (
    ClientLease,
    MAX_CORES,
    PROTOCOL,
    client_colors,
    leases,
    service_ready,
)


class ClientLeaseTests(unittest.TestCase):
    def test_lease_is_locked_before_it_becomes_visible(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            replace = os.replace
            observed = []

            def publish(source, target):
                # Run the real watcher at the point where an unprotected lease
                # used to be visible. Its scan must not remove the new client.
                observed.append(leases(folder))
                replace(source, target)
                if Path(target).name.startswith("client-"):
                    self.assertEqual(leases(folder), {lease.token})

            lease = ClientLease(folder, "#ff0000")
            with patch("os.replace", side_effect=publish), lease:
                self.assertTrue(observed)
                self.assertEqual(
                    client_colors(folder, [lease.token]), {lease.token: "#ff0000"}
                )
            self.assertEqual(leases(folder), set())
            self.assertEqual(list(folder.glob("color-*")), [])

    def test_color_updates_do_not_replace_the_lock_inode(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            with ClientLease(folder, "blue") as lease:
                inode = lease.path.stat().st_ino
                for color in ("red", "cool", "#abc"):
                    lease.set_color(color)
                    self.assertEqual(lease.path.stat().st_ino, inode)
                    self.assertEqual(leases(folder), {lease.token})
                    self.assertEqual(
                        client_colors(folder, [lease.token])[lease.token],
                        atom.color_value(color),
                    )

    def test_admission_failure_does_not_disturb_existing_clients(self):
        from contextlib import ExitStack

        with tempfile.TemporaryDirectory() as temp, ExitStack() as clients:
            folder = Path(temp)
            for _ in range(MAX_CORES):
                clients.enter_context(ClientLease(folder, "theme"))
            with self.assertRaises(RuntimeError):
                with ClientLease(folder, "red"):
                    self.fail("client limit was ignored")
            self.assertEqual(len(leases(folder)), MAX_CORES)

    def test_failed_initial_publish_removes_lock_and_color_files(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            with patch(
                "atom_runtime.session.atomic_json", side_effect=OSError("disk full")
            ):
                with self.assertRaises(OSError):
                    with ClientLease(folder, "theme"):
                        pass
            self.assertEqual(list(folder.iterdir()), [folder / "admission.lock"])

    def test_readiness_rejects_process_groups_and_non_integer_pids(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            for pid in (0, -1, True, "1", 2**63, None):
                with self.subTest(pid=pid), patch("os.kill") as kill:
                    (folder / "ready").write_text(
                        json.dumps({"protocol": PROTOCOL, "pid": pid})
                    )
                    self.assertFalse(service_ready(folder))
                    kill.assert_not_called()
            for value in ([], None, 1):
                (folder / "ready").write_text(json.dumps(value))
                self.assertFalse(service_ready(folder))


class CleanupTests(unittest.TestCase):
    def test_invalid_ipc_reply_has_a_useful_error(self):
        with (
            patch.dict(
                os.environ,
                XDG_RUNTIME_DIR="/run/user/1000",
                HYPRLAND_INSTANCE_SIGNATURE="test",
            ),
            patch("atom_runtime.session.socket.socket") as socket,
        ):
            connection = socket.return_value.__enter__.return_value
            connection.recv.side_effect = [b"not json", b""]
            with self.assertRaisesRegex(RuntimeError, "invalid JSON reply for version"):
                atom.hypr_json("version")

    def test_missing_hyprland_environment_has_a_useful_error(self):
        with patch.dict(os.environ, {}, clear=True):
            with self.assertRaisesRegex(RuntimeError, "local Hyprland session"):
                atom.hypr_json("version")

    def test_incomplete_version_header_has_a_useful_error(self):
        from atom_runtime import atom_compositor

        with tempfile.TemporaryDirectory() as temp:
            header = Path(temp) / "hyprland/src/version.h"
            header.parent.mkdir(parents=True)
            header.write_text("// missing the generated version definitions\n")
            with patch.object(
                atom_compositor, "run", side_effect=["-I" + temp, "-ljson-c"]
            ):
                with self.assertRaisesRegex(
                    RuntimeError, "Incomplete Hyprland version header"
                ):
                    atom_compositor.build({})

    def test_terminal_reset_and_lease_cleanup_survive_termios_failure(self):
        output = io.StringIO()
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            original = signal.getsignal(signal.SIGTERM)
            with (
                patch.object(atom.sys, "stdout", output),
                patch.object(atom.termios, "tcgetattr", return_value=[0] * 7),
                patch.object(atom.tty, "setcbreak"),
                patch.object(
                    atom.termios, "tcsetattr", side_effect=termios.error("tty closed")
                ),
            ):
                with self.assertRaises(termios.error):
                    with (
                        atom.signal_handlers(lambda *_: None),
                        ClientLease(folder, "theme") as lease,
                    ):
                        with atom.terminal_session(lease.token):
                            raise RuntimeError("renderer disconnected")
            self.assertEqual(signal.getsignal(signal.SIGTERM), original)
            self.assertEqual(leases(folder), set())
            self.assertIn("\033[?25h\033[?1049l\033[23;0t", output.getvalue())

    def test_unresponsive_child_is_killed_and_reaped(self):
        child = Mock()
        child.poll.return_value = None
        child.wait.side_effect = [subprocess.TimeoutExpired("quickshell", 3), 0]
        atom.stop_process(child)
        child.terminate.assert_called_once()
        child.kill.assert_called_once()
        self.assertEqual(child.wait.call_count, 2)

    def test_unconfirmed_plugin_is_unloaded_after_failed_startup(self):
        from atom_runtime import atom_compositor

        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            output = folder / "field.so"
            with (
                patch.object(
                    atom_compositor, "build", return_value=(output, "build-id")
                ),
                patch.object(atom_compositor, "run", return_value="ok"),
                patch.object(atom_compositor, "unload") as unload,
            ):
                with self.assertRaisesRegex(RuntimeError, "не подтвердил"):
                    atom_compositor.load(folder, {}, [])
                unload.assert_called_once_with(output)

    def test_existing_plugin_is_not_unloaded_on_readiness_failure(self):
        from atom_runtime import atom_compositor

        with tempfile.TemporaryDirectory() as temp:
            with (
                patch.object(
                    atom_compositor,
                    "build",
                    return_value=(Path(temp) / "field.so", "build-id"),
                ),
                patch.object(atom_compositor, "unload") as unload,
            ):
                with self.assertRaises(RuntimeError):
                    atom_compositor.load(
                        Path(temp), {}, [{"name": "atom", "version": "0.1-build-id"}]
                    )
                unload.assert_not_called()
