#!/bin/bash
# runs a snapshot of ps3_cycle.sh so the original can be edited meanwhile
T=$(mktemp /tmp/ps3_cycle_run.XXXXXX); cp "$(dirname "$0")/ps3_cycle.sh" "$T"; bash "$T" "$@"; rc=$?; rm -f "$T"; exit $rc
