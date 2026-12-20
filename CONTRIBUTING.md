# Working on Atom

`bin/atom` is the entry point. `atom_runtime/backend.py` selects a backend before
any compositor-specific module is imported. The Python runtime starts the palette
worker and keeps terminal clients registered through file locks. Mutable colors
use separate atomic JSON files so an update cannot replace a client's lock.

Each backend owns its renderer:
- `atom/compositor.cpp` is the original Hyprland plugin and OpenGL field.
- `backends/kde/native/` is the native C++ KWin 6 effect. It samples the shared ten-drop metaball cluster into a crisp low-resolution texture and composites it without input grabs.
- `backends/bspwm/renderer.cpp` is the independent X11/Cairo overlay.

The backends share the lease and palette-state protocol, not the rendering code.

Run the tests without loading a plugin into your desktop:

```sh
make test
```

The native tests need a C++26 compiler and json-c headers. To compile the actual
plugin against your running Hyprland session, use:

```sh
./bin/atom --build
```

`make preview` builds an optional offscreen shader renderer using EGL and GLES.
Its input is five RGB palette colors followed by optional per-node RGBA pigments,
all expressed as floats between zero and one. Output is a raw RGBA file; run the
binary without arguments for its command-line syntax.

The KDE effect is built against the target machine's installed KWin ABI when `atom -kde` runs. Its CMake project can also be built directly with `cmake -S backends/kde/native -B build/kde`.

Formatting uses Black, clang-format and Qt's qmlformat:

```sh
make format
make check-format
```

Override `PYTHON`, `CXX` or `QMLFORMAT` if those tools live elsewhere. Keep fixes
and behavior changes in focused commits, and describe the user-visible change
in the commit subject. Add a regression test when fixing a reproducible bug.
