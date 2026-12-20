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

for command in python3 quickshell; do
    if ! command -v "$command" >/dev/null 2>&1; then
        echo "Atom: missing dependency: $command" >&2
        exit 1
    fi
done

target="$prefix/bin/atom"
mkdir -p -- "$prefix/bin"

if [ -e "$target" ] || [ -L "$target" ]; then
    existing_real=$(readlink -f -- "$target" 2>/dev/null || true)
    # Safely upgrade a previous Atom checkout symlink. Keep it as a backup
    # so an unrelated executable is never silently destroyed.
    if [ -L "$target" ] &&
       [ "$(basename -- "$existing_real")" = "atom" ] &&
       [ -f "$(dirname -- "$(dirname -- "$existing_real")")/atom_runtime/atom.py" ]; then
        backup="$target.backup.$(date +%Y%m%d%H%M%S)"
        mv -- "$target" "$backup"
        if ! ln -s -- "$project_root/bin/atom" "$target"; then
            mv -- "$backup" "$target"
            echo "Atom: could not install; restored previous launcher." >&2
            exit 1
        fi
        printf 'Updated: %s\nPrevious launcher backed up to: %s\n' "$target" "$backup"
    elif [ "$existing_real" = "$project_root/bin/atom" ]; then
        printf 'Already installed: %s\n' "$target"
    else
        echo "Atom: $target already exists and is not a recognizable previous Atom symlink." >&2
        echo "To avoid overwriting another program, move it aside or install with --prefix DIRECTORY." >&2
        exit 1
    fi
else
    ln -s -- "$project_root/bin/atom" "$target"
    printf 'Installed: %s\n' "$target"
fi

printf 'Keep this checkout in place; the command links to it.\n'
printf 'Add %s/bin to PATH, then run: atom\n' "$prefix"
