#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITARM="${DEVKITARM:-$DEVKITPRO/devkitARM}"
export PATH="$DEVKITARM/bin:$DEVKITPRO/tools/bin:$PATH"
export CTRPFLIB="${CTRPFLIB:-$DEVKITPRO/libctrpf}"
export THREEGXTOOL="${THREEGXTOOL:-$DEVKITPRO/tools/bin/3gxtool}"

for file in "$DEVKITARM/3ds_rules" "$CTRPFLIB/lib/libctrpf.a" "$THREEGXTOOL"; do
  if [[ ! -f "$file" ]]; then
    echo "Missing $file. See the battle preview plugin requirements in README.md." >&2
    exit 1
  fi
done

# devkitARM make rules require a working path without spaces.
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -R include source Makefile 3gx.ld SequencePreview.plgInfo "$work/"
cp ../src/native/battle_versions.h "$work/include/"
make -C "$work" -j4
cp "$work/SequencePreview.3gx" "$1/"
