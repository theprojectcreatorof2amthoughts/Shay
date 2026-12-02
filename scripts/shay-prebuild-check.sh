#!/bin/sh
# Validate every project .shay source before the compiler and entry packer are built.
set -eu

interpreter=${1:?usage: shay-prebuild-check.sh SHAI_INTERPRETER [SOURCE_ROOT]}
source_root=${2:-.}

if [ ! -x "$interpreter" ]; then
  printf 'Shay pre-build check: interpreter is not executable: %s\n' "$interpreter" >&2
  exit 2
fi
if [ ! -d "$source_root" ]; then
  printf 'Shay pre-build check: source directory not found: %s\n' "$source_root" >&2
  exit 2
fi

find_sources() {
  find "$source_root" \
    \( -type d \( -name .git -o -name build -o -name node_modules -o -name .venv \) -prune \) -o \
    \( -type f -name '*.shay' -print \)
}

if ! find_sources | grep -q .; then
  printf 'Shay pre-build check: no .shay source files found; skipping.\n'
  exit 0
fi

printf 'Shay pre-build check: validating .shay sources and their imports/resources...\n'
find "$source_root" \
  \( -type d \( -name .git -o -name build -o -name node_modules -o -name .venv \) -prune \) -o \
  \( -type f -name '*.shay' -exec sh -c '
      interpreter=$1
      shift
      status=0
      for source do
        printf "  Checking %s\n" "$source"
        if ! "$interpreter" --check "$source"; then
          status=1
        fi
      done
      exit "$status"
    ' sh "$interpreter" {} + \)
