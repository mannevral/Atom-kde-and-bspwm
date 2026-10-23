#!/bin/sh
set -eu

project_root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
prefix="${HOME}/.local"
if [ "${1-}" = "--prefix" ] && [ "$#" -eq 2 ]; then
    prefix=$2
elif [ "$#" -ne 0 ]; then
    echo 'Usage: ./install.sh [--prefix DIRECTORY]' >&2
    exit 2
fi

for command in python3 g++ pkg-config hyprctl quickshell; do
    if ! command -v "$command" >/dev/null 2>&1; then
        echo "Atom: missing dependency: $command" >&2
        exit 1
    fi
done
if ! pkg-config --exists hyprland json-c; then
    echo 'Atom: install development headers for Hyprland and json-c.' >&2
    exit 1
fi

target="$prefix/bin/atom"
if [ -e "$target" ] || [ -L "$target" ]; then
    if [ "$(readlink -f -- "$target" 2>/dev/null || true)" != "$project_root/bin/atom" ]; then
        echo "Atom: $target already belongs to another installation; choose another --prefix." >&2
        exit 1
    fi
else
    mkdir -p -- "$prefix/bin"
    ln -s -- "$project_root/bin/atom" "$target"
fi
printf 'Installed: %s\nKeep this checkout in place; the command links to it.\n' "$target"
printf 'Add %s/bin to PATH, then run: atom\n' "$prefix"
