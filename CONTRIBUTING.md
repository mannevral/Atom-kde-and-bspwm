# Working on Atom

`bin/atom` is the entry point. The Python runtime starts the palette worker and
keeps terminal clients registered through file locks. Mutable colors use separate
atomic JSON files so an update cannot replace a client's lock.

`atom/compositor.cpp` owns the Hyprland hooks and OpenGL resources. `FrameBuilder`
prepares the shader inputs; `interaction.hpp` handles contacts, mixing and volume
exchange. `state.hpp` validates worker snapshots before applying them. The QML
files publish the live Qt palette and motion preference.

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

Formatting uses Black, clang-format and Qt's qmlformat:

```sh
make format
make check-format
```

Override `PYTHON`, `CXX` or `QMLFORMAT` if those tools live elsewhere. Keep fixes
and behavior changes in focused commits, and describe the user-visible change
in the commit subject. Add a regression test when fixing a reproducible bug.
