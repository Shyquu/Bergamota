#!/bin/sh
# Builds the port's package with Bergamota's port tool (sdk/port.py package)
# on macOS and Linux: dist/<Name>/ and dist/<Name>-<version>-<system>-<arch>.tar.gz.
# What goes in, and from where, is port.toml's (Bergamota's docs/porting.md,
# "The package"). packaging/package.ps1 is the same for Windows.
#
#   sh packaging/package.sh [version] [runtime build folder]
#
# RUNTIME names another Bergamota checkout (the external/runtime submodule by default).
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
runtime=${RUNTIME:-$root/external/runtime}
tool=$runtime/sdk/port.py
[ -f "$tool" ] || { echo "no $tool: a Bergamota with sdk/ is needed (RUNTIME=<checkout>)" >&2; exit 1; }
set -- --version "${1:-0.1.0}" ${2:+--runtime-build "$2"}
exec python3 -I "$tool" package --port "$root" "$@"
