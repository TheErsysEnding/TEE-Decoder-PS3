#!/bin/sh
# tools_selftest.sh - the console tools of this folder against a local stand-in of the console (never the console):
# player/tests/plat/tools_selftest.sh (gate G4 of leaf 1.5) does the work and prints "PS3 TOOLS OK".
exec /bin/bash "$(cd "$(dirname "$0")" && pwd)/../../tests/plat/tools_selftest.sh" "$@"
