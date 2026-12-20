import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from atom_runtime.backend import detect_backend, resolve_backend
from atom_runtime.backend_renderers import install_kde_effect


class BackendDetectionTests(unittest.TestCase):
    def test_hyprland_has_priority(self):
        self.assertEqual(
            detect_backend({"HYPRLAND_INSTANCE_SIGNATURE": "session"}),
            "hyprland",
        )

    def test_kde_wayland(self):
        self.assertEqual(
            detect_backend(
                {
                    "XDG_CURRENT_DESKTOP": "KDE",
                    "KDE_FULL_SESSION": "true",
                    "WAYLAND_DISPLAY": "wayland-0",
                }
            ),
            "kde",
        )

    def test_bspwm_requires_live_bspc_query(self):
        def which(name):
            return "/usr/bin/bspc" if name == "bspc" else None

        def run(*args, **kwargs):
            return subprocess.CompletedProcess(args[0], 0)

        self.assertEqual(
            detect_backend({"DISPLAY": ":0"}, which=which, run=run),
            "bspwm",
        )

    def test_bspwm_does_not_match_arbitrary_x11_session(self):
        def which(_name):
            return "/usr/bin/bspc"

        def run(*args, **kwargs):
            return subprocess.CompletedProcess(args[0], 1)

        with self.assertRaises(RuntimeError):
            detect_backend({"DISPLAY": ":0"}, which=which, run=run)

    def test_explicit_backend(self):
        self.assertEqual(resolve_backend("kde", environ={}), "kde")

    def test_unknown_backend(self):
        with self.assertRaises(ValueError):
            resolve_backend("sway", environ={})

    def test_kde_installer_substitutes_runtime_path(self):
        with tempfile.TemporaryDirectory() as temp:
            runtime = Path(temp) / "runtime"
            commands = {
                "kwriteconfig6": "/usr/bin/kwriteconfig6",
                "qdbus6": "/usr/bin/qdbus6",
            }
            with (
                patch.dict(
                    os.environ,
                    {
                        "XDG_DATA_HOME": temp,
                        "XDG_CONFIG_HOME": str(Path(temp) / "config"),
                    },
                ),
                patch(
                    "atom_runtime.backend_renderers.shutil.which",
                    side_effect=commands.get,
                ),
                patch("atom_runtime.backend_renderers._run") as run,
            ):
                install_kde_effect(runtime)

            qml = (
                Path(temp)
                / "kwin/effects/atom-kde/contents/ui/main.qml"
            ).read_text()
            self.assertIn(
                f'property string runtimePath: "{runtime}"',
                qml,
            )
            self.assertNotIn("__ATOM_RUNTIME__", qml)
            env_script = (
                Path(temp)
                / "config/plasma-workspace/env/atom-qml-file-read.sh"
            )
            self.assertIn("export QML_XHR_ALLOW_FILE_READ=1", env_script.read_text())
            run.assert_any_call(
                "/usr/bin/kwriteconfig6",
                "--file",
                "kwinrc",
                "--group",
                "Plugins",
                "--key",
                "atom-kdeEnabled",
                "true",
            )
            run.assert_any_call(
                "/usr/bin/qdbus6",
                "org.kde.KWin",
                "/KWin",
                "reconfigure",
            )


if __name__ == "__main__":
    unittest.main()
