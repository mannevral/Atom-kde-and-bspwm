import subprocess
import unittest

from atom_runtime.backend import detect_backend, resolve_backend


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


if __name__ == "__main__":
    unittest.main()
