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

    def test_kde_installer_builds_native_effect_and_sets_runtime(self):
        with tempfile.TemporaryDirectory() as temp:
            home = Path(temp)
            plugin = home / ".local/lib/qt6/plugins/kwin/effects/plugins/atomkwin.so"
            old_package = home / "data/kwin/effects/atom-kde"
            old_package.mkdir(parents=True)
            (old_package / "legacy.qml").write_text("legacy")
            env_dir = home / "config/plasma-workspace/env"
            env_dir.mkdir(parents=True)
            old_env = env_dir / "atom-qml-file-read.sh"
            old_env.write_text("export QML_XHR_ALLOW_FILE_READ=1")
            commands = {
                "cmake": "/usr/bin/cmake",
                "kwriteconfig6": "/usr/bin/kwriteconfig6",
                "qdbus6": "/usr/bin/qdbus6",
            }

            def fake_run(*args):
                if args[0] == "/usr/bin/cmake" and args[1] == "--install":
                    plugin.parent.mkdir(parents=True, exist_ok=True)
                    plugin.write_bytes(b"native plugin test stub")
                return "true"

            with (
                patch.dict(os.environ, {
                    "XDG_CACHE_HOME": str(home / "cache"),
                    "XDG_CONFIG_HOME": str(home / "config"),
                    "XDG_DATA_HOME": str(home / "data"),
                }),
                patch("pathlib.Path.home", return_value=home),
                patch(
                    "atom_runtime.backend_renderers.shutil.which",
                    side_effect=commands.get,
                ),
                patch("atom_runtime.backend_renderers._run", side_effect=fake_run) as run,
            ):
                install_kde_effect(home / "runtime")

            self.assertTrue(plugin.is_file())
            self.assertFalse(old_package.exists())
            self.assertFalse(old_env.exists())
            plugin_env = env_dir / "atom-kwin-plugin-path.sh"
            self.assertIn("QT_PLUGIN_PATH=", plugin_env.read_text())
            self.assertIn("export QT_PLUGIN_PATH=", plugin_env.read_text())
            run.assert_any_call(
                "/usr/bin/kwriteconfig6",
                "--file", "kwinrc",
                "--group", "Effect-atom-kde",
                "--key", "RuntimePath",
                str(home / "runtime"),
            )
            run.assert_any_call(
                "/usr/bin/kwriteconfig6",
                "--file", "kwinrc",
                "--group", "Plugins",
                "--key", "atom-kdeEnabled",
                "true",
            )
            run.assert_any_call(
                "/usr/bin/qdbus6",
                "org.kde.KWin",
                "/Effects",
                "org.kde.kwin.Effects.unloadEffect",
                "atom-kde",
            )
            run.assert_any_call(
                "/usr/bin/qdbus6",
                "org.kde.KWin",
                "/Effects",
                "org.kde.kwin.Effects.loadEffect",
                "atom-kde",
            )



if __name__ == "__main__":
    unittest.main()
