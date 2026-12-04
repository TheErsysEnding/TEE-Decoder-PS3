#!/bin/bash
# run_console.sh ui|repro|probe|mem|media|perf|library|music|pictures|smoke [--no-upload] [--keep-flags] - one console run
# of TEE Media Player PS3 with a test playlist (src/ui/ui_test.c), under TEE's console rules (player/tools/console/
# ps3_cycle.sh keeps them):
#   1. the run's media (playlist-<run>.txt names them: /dev_hdd0/tmp/teemp/media/<name>) go onto the console with
#      ps3_upload_media.sh --skip-same, from ~/Library/Caches/tee-player-media (mkmedia.sh) and its perf/ (mkperf.sh);
#      library-<run>.txt, when there, fills the media library before the start (ps3_library.sh put --skip-same, one
#      "put | FILE | DEST [| NAME]" a line, FILE in ~/Library/Caches/tee-player-media);
#   2. the playlist goes to /dev_hdd0/tmp/teemp/playlist.txt (FTP, overwritten, its size read back);
#   3. the flags (ps3_flags.sh, renamed - never deleted): PLAY on, AUTOQUIT on with the run's limit, SHOTS off;
#   4. the EBOOT.BIN: player/ps3's build (make -C player/ps3), signed again for the slot it runs in - TEEMP_SLOT,
#      default TEEHEVC01 (the HEVC test app, installed by TEE) while TEEM00001 is not installed - with that slot's
#      content id UP0001-<slot>_00-0000000000000000; TEEMP_SLOT=TEEM00001 runs the installed player itself;
#   5. ps3_cycle.sh --deploy --app <slot> --eboot <it>: XMB and stock clock checked, the slot's EBOOT.BIN backed up,
#      the player started with play.ps3, its end line awaited, the slot's own EBOOT.BIN put back; live-<run>.txt, when
#      there, runs beside it (ps3_library.sh live: files put into the library and moved out while the app runs, each
#      change awaited in the log) - its output in <run folder>/live.txt, its verdict printed;
#   6. the flags back off (PLAY, AUTOQUIT) unless --keep-flags;
#   7. summary.mjs over the run's log (perf: against the targets) into <run folder>/summary.md, printed.
# The console's address: ~/.tee-ps3-ip only. Exit: ps3_cycle.sh's code (0 the run ended), 1 usage, 20 a step before
# the cycle failed (nothing started). "RUN CONSOLE DONE <run folder>" at the end.
# (under bash, from a copy of itself: the file may be edited while a run goes on - bash reads a script as it runs)
if [ -z "${TEEMP_RUN_COPY:-}" ]; then
  me=$(cd "$(dirname "$0")" && pwd)/$(basename "$0")
  copy=$(mktemp "${TMPDIR:-/tmp}/run_console.XXXXXX") || exit 20
  cp "$me" "$copy" || exit 20
  export TEEMP_RUN_COPY="$copy" TEEMP_RUN_ME="$me"
  exec /bin/bash "$copy" "$@"
fi
rm -f "$TEEMP_RUN_COPY"
set -uo pipefail
HERE=$(cd "$(dirname "$TEEMP_RUN_ME")" && pwd)
PLAYER=$(cd "$HERE/../.." && pwd)
TOOLS=$PLAYER/tools/console
MEDIA=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}
SLOT=${TEEMP_SLOT:-TEEHEVC01}
run=${1:-}
upload=1
keepflags=0
shift || true
for a in "$@"; do
  case "$a" in
    --no-upload) upload=0 ;;
    --keep-flags) keepflags=1 ;;
    *) echo "usage: run_console.sh ui|repro|probe|mem|media|perf|library|music|pictures|smoke [--no-upload] [--keep-flags]"; exit 1 ;;
  esac
done
case "$run" in
  ui) LIMIT=300 ;;
  repro) LIMIT=300 ;;
  probe) LIMIT=300 ;;
  mem) LIMIT=400 ;;
  media) LIMIT=1500 ;;
  perf) LIMIT=1200 ;;
  library) LIMIT=420 ;;
  music) LIMIT=720 ;;
  pictures) LIMIT=600 ;;
  smoke) LIMIT=120 ;;
  *) echo "usage: run_console.sh ui|repro|probe|mem|media|perf|library|music|pictures|smoke [--no-upload] [--keep-flags]"; exit 1 ;;
esac
LIST=$HERE/playlist-$run.txt
say() { echo "$(date +%H:%M:%S) $*"; }
fail() { say "RUN CONSOLE FAILED: $*"; exit 20; }
[ -s "$HOME/.tee-ps3-ip" ] || fail "no ~/.tee-ps3-ip"
IP=$(head -1 "$HOME/.tee-ps3-ip" | tr -d ' \r\n')
FTP="ftp://$IP"
[[ "$SLOT" =~ ^[A-Z0-9]{9}$ ]] || fail "TEEMP_SLOT $SLOT is not a title id"

# ---- 1. the media ------------------------------------------------------------------------------------------------------
files=()
for n in $(grep -oE '/dev_hdd0/tmp/teemp/media/[A-Za-z0-9._-]+' "$LIST" | sort -u | sed 's|.*/||'); do
  if [ -s "$MEDIA/$n" ]; then files+=("$MEDIA/$n")
  elif [ -s "$MEDIA/perf/$n" ]; then files+=("$MEDIA/perf/$n")
  elif [ -s "$MEDIA/audio/$n" ]; then files+=("$MEDIA/audio/$n")
  elif [ -s "$MEDIA/images/$n" ]; then files+=("$MEDIA/images/$n")
  else fail "$n is not in $MEDIA or its perf/, audio/, images/ (tools/media/mkmedia.sh, mkperf.sh, mkaudio.sh, mkimages.sh)"; fi
done
say "$run: ${#files[@]} media, slot $SLOT"
if [ $upload -eq 1 ] && [ ${#files[@]} -gt 0 ]; then
  sh "$TOOLS/ps3_upload_media.sh" --skip-same "${files[@]}" | tail -3 || fail "the upload failed"
fi
BEFORE=$HERE/library-$run.txt
LIVE=$HERE/live-$run.txt
if [ $upload -eq 1 ] && [ -f "$BEFORE" ]; then
  n=0
  while IFS= read -r line || [ -n "$line" ]; do
    case "$line" in ''|'#'*) continue ;; esac
    IFS='|' read -r op a b c <<< "$line"
    op=$(echo "$op" | xargs); a=$(echo "${a:-}" | sed 's/^ *//; s/ *$//'); b=$(echo "${b:-}" | sed 's/^ *//; s/ *$//')
    c=$(echo "${c:-}" | sed 's/^ *//; s/ *$//')
    [ "$op" = put ] && [ -n "$a" ] && [ -n "$b" ] || fail "$BEFORE: \"$line\" is not put | FILE | DEST [| NAME]"
    case "$a" in /*) ;; *) a=$MEDIA/$a ;; esac
    PLAYER_MEDIA=$MEDIA bash "$TOOLS/ps3_library.sh" put --skip-same "$a" "$b" ${c:+"$c"} | tail -1 ||
      fail "the library's upload of $a failed"
    n=$((n + 1))
  done < "$BEFORE"
  say "library: $n files in place before the start"
fi

# ---- 2. the playlist ---------------------------------------------------------------------------------------------------
size=$(wc -c < "$LIST" | tr -d ' ')
ok=0
for try in 1 2 3; do
  if curl -fsS -m 60 --user anonymous: -T "$LIST" "$FTP/dev_hdd0/tmp/teemp/playlist.txt" 2> /dev/null; then
    got=$(curl -sS -m 20 --user anonymous: -I "$FTP/dev_hdd0/tmp/teemp/playlist.txt" 2> /dev/null | tr -d '\r' |
          sed -n 's/^Content-Length: //p')
    if [ "$got" = "$size" ]; then ok=1; break; fi
  fi
  sleep 5
done
[ $ok -eq 1 ] || fail "the playlist did not arrive whole"
say "playlist: $size bytes on the console"

# ---- 3. the flags ------------------------------------------------------------------------------------------------------
sh "$TOOLS/ps3_flags.sh" on PLAY > /dev/null || fail "flag PLAY"
sh "$TOOLS/ps3_flags.sh" on AUTOQUIT "$LIMIT" > /dev/null || fail "flag AUTOQUIT"
if sh "$TOOLS/ps3_flags.sh" list 2> /dev/null | grep -E '^on:' | grep -qE ' SHOTS(=|$| )'; then
  sh "$TOOLS/ps3_flags.sh" off SHOTS > /dev/null || fail "flag SHOTS off"
fi
sh "$TOOLS/ps3_flags.sh" list | grep -E '^(on|off):' 

# ---- 4. the EBOOT.BIN for the slot ------------------------------------------------------------------------------------
make -s -C "$PLAYER/ps3" -j8 > /dev/null 2>&1 || fail "the PS3 build failed (make -C player/ps3)"
ELF=$PLAYER/ps3/build/stripped/tee-media-player.elf
[ -s "$ELF" ] || fail "no $ELF"
WORK=$(mktemp -d "${TMPDIR:-/tmp}/teemp_run.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
if [ "$SLOT" = TEEM00001 ]; then
  cp "$PLAYER/ps3/build/pkg/USRDIR/EBOOT.BIN" "$WORK/EBOOT.BIN"
else
  "$HOME/ps3dev/bin/make_self_npdrm" "$ELF" "$WORK/EBOOT.BIN" "UP0001-${SLOT}_00-0000000000000000" > /dev/null ||
    fail "make_self_npdrm"
fi
say "EBOOT.BIN for $SLOT: $(wc -c < "$WORK/EBOOT.BIN" | tr -d ' ') bytes, $(shasum -a 256 "$WORK/EBOOT.BIN" | cut -c1-16)"

# ---- 5. the cycle ------------------------------------------------------------------------------------------------------
LPID=''
if [ -f "$LIVE" ]; then
  PLAYER_MEDIA=$MEDIA bash "$TOOLS/ps3_library.sh" live "$LIVE" > "$WORK/live.txt" 2>&1 &
  LPID=$!
  say "library: the live steps of $(basename "$LIVE") wait for the run (output: live.txt)"
fi
CYCLE_MAX=$((LIMIT + 300)) bash "$TOOLS/ps3_cycle.sh" --deploy --app "$SLOT" --eboot "$WORK/EBOOT.BIN" | tee "$WORK/cycle.txt"
rc=${PIPESTATUS[0]}
RUN=$(sed -n 's/^.* log: \(.*\)\/log\.txt$/\1/p' "$WORK/cycle.txt" | tail -1)
[ -n "$RUN" ] || RUN=$(ls -dt "${TEEMP_RESULTS:-$HOME/Library/Caches/tee-player-console}"/run-* 2> /dev/null | head -1)
cp "$WORK/cycle.txt" "$RUN/cycle.txt" 2> /dev/null
if [ -n "$LPID" ]; then
  for _ in $(seq 1 60); do kill -0 "$LPID" 2> /dev/null || break; sleep 1; done
  if kill -0 "$LPID" 2> /dev/null; then
    kill "$LPID" 2> /dev/null
    echo "LIBRARY LIVE FAILED: still waiting a minute after the cycle - stopped" >> "$WORK/live.txt"
  fi
  wait "$LPID" 2> /dev/null
  cp "$WORK/live.txt" "$RUN/live.txt" 2> /dev/null
  say "library live: $(grep -E '^LIBRARY (LIVE|ERROR)' "$WORK/live.txt" | tail -1)"
fi

# ---- 6. the flags back -------------------------------------------------------------------------------------------------
if [ $keepflags -eq 0 ] && [ $rc -eq 0 ]; then
  sh "$TOOLS/ps3_flags.sh" off PLAY > /dev/null || say "flag PLAY could not be switched off"
  sh "$TOOLS/ps3_flags.sh" off AUTOQUIT > /dev/null || say "flag AUTOQUIT could not be switched off"
fi

# ---- 7. the summary ----------------------------------------------------------------------------------------------------
if [ -s "$RUN/log.txt" ]; then
  node "$HERE/summary.mjs" "$RUN/log.txt" $([ "$run" = perf ] && echo --perf) | tee "$RUN/summary.md"
fi
say "RUN CONSOLE DONE $RUN (cycle exit $rc)"
exit $rc
