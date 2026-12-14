#!/bin/bash

# Cargo and TARGET_DIR resolve from the crate folder.
cd "$(dirname "$0")" || exit 1

# The extension packages the binaries from its own server/target folder.
TARGET_DIR=../vscode-extension/server/target

# The target triple of the machine we're running on.
HOST=$(rustc -vV | sed -n 's/^host: //p')
[[ -n "$HOST" ]] || exit 1

# Each OS builds its own two targets, like '.github/workflows/vsix.yml' does; keep the triples in sync with it.
case "$OSTYPE" in
  darwin*) TARGETS=(x86_64-apple-darwin aarch64-apple-darwin) ;;
  linux*) TARGETS=(x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu) ;;
  msys | cygwin) TARGETS=(x86_64-pc-windows-msvc aarch64-pc-windows-msvc) ;;
  *) echo "Unsupported OS: $OSTYPE" >&2; exit 1 ;;
esac

# On Linux, the other architecture links with its cross GCC (e.g. from the 'gcc-aarch64-linux-gnu' package).
[[ "$HOST" == x86_64-unknown-linux-gnu ]] && export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER=aarch64-linux-gnu-gcc
[[ "$HOST" == aarch64-unknown-linux-gnu ]] && export CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER=x86_64-linux-gnu-gcc

# Prints why this machine can't build the given target, or prints nothing if it can.
why_not() {
  [[ "$1" == "$HOST" ]] && return
  case "$1" in
    *-linux-gnu)
      local gcc="${1%%-*}-linux-gnu-gcc"
      [[ $("$gcc" -print-file-name=crt1.o 2> /dev/null) == /* ]] || echo "'$gcc' or its C library isn't installed" ;;
    *-windows-msvc)
      local tools=x86.x64 vswhere
      [[ "$1" == aarch64-* ]] && tools=ARM64
      vswhere="$(cygpath -F 42)/Microsoft Visual Studio/Installer/vswhere.exe" # 42 = Program Files (x86)
      [[ -n $("$vswhere" -latest -prerelease -products '*' -property installationPath \
        -requires "Microsoft.VisualStudio.Component.VC.Tools.$tools" 2> /dev/null) ]] ||
        echo "the MSVC $tools build tools aren't installed" ;;
  esac
}

BUILT=()
for TARGET in "${TARGETS[@]}"; do
  REASON=$(why_not "$TARGET")
  if [[ -n "$REASON" ]]; then
    echo "Skipping '$TARGET' because $REASON."
  else
    echo "Building for $TARGET..."
    rustup target add "$TARGET" && cargo build --release --target "$TARGET" --target-dir "$TARGET_DIR" || exit 1
    BUILT+=("$TARGET")
  fi
done

echo "Built: ${BUILT[*]:-nothing}"
[[ -n "${BUILT[*]}" ]]
