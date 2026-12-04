#!/bin/bash
# ps3_library.sh - the media library of TEE Media Player PS3 (V0.0.2) on TEE's console: /dev_hdd0/TEE_mediaplayer with
# its folders video/, audio/, bilder/ (the app makes them at its start and watches them live: src/library/), by FTP.
# Nothing on the console is ever deleted; the script reaches only the library's three folders and two things in
# /dev_hdd0/tmp/teemp (the run's log.txt to read, the folder moved/ to rename into).
#   ps3_library.sh list                        the library's folders and files (five levels), with sizes
#   ps3_library.sh put [--live] [--skip-same] FILE DEST [NAME]
#                                              FILE into /dev_hdd0/TEE_mediaplayer/DEST/ as NAME (default: its own
#                                              name); DEST is video, audio or bilder with up to five folders below
#                                              ("video/Serien/Staffel 1") - missing folders are made; the console's size
#                                              must be the local size afterwards. --skip-same: nothing when a file of
#                                              that name and size is there already
#   ps3_library.sh move-out [--live] REL       the library's file or folder REL ("video/Serien/x.mkv") renamed to
#                                              /dev_hdd0/tmp/teemp/moved/<HHMMSS>-<name>: the way a test takes something
#                                              away without deleting anything
#   ps3_library.sh live SCRIPT                 for a console run (run_console.sh library): waits until the new run's
#                                              log (/dev_hdd0/tmp/teemp/log.txt, its first line not the one before)
#                                              names the test playlist's first entry, then does SCRIPT's steps at their
#                                              times after that moment; after each it reads the log until the app's
#                                              library names the change ("library: + REL", "library: - REL"): "seen
#                                              after <s> s" - from the end of the upload or rename to the line read
#                                              back, by the Mac's clock, so an upper bound - or "NOT SEEN"
# SCRIPT: one step a line, fields split by "|", a line starting with "#" is a comment:
#   <seconds> | put | <FILE> | <DEST> [| <NAME>]    FILE: absolute, or relative to $PLAYER_MEDIA
#                                                   (default ~/Library/Caches/tee-player-media)
#   <seconds> | move-out | <REL>
# Without --live (put, move-out) only while the console is in the XMB; live steps go on while the app runs (the app's
# library watch is what they test). Names: never "..", nothing with DUMP in it (TEE's rule), no leading ".", no
# control characters, none of \ : * ? " < > | - letters (UTF-8 too), digits, spaces and the rest are fine.
# The console's address: the one line of ~/.tee-ps3-ip only - never written into the repository; without it the script
# refuses to run. (TEEMP_TEST_HTTP_PORT / TEEMP_TEST_FTP_PORT / TEEMP_TEST_FAST: only for the self-test against a local
# stand-in, player/tests/plat/tools_selftest.sh.)
# LIVE_LIMIT (default 4 s): a change seen later than this fails the live run; SEEN_WAIT (15 s): how long a step waits
# for its line; START_WAIT (600 s): how long the live run waits for the run's first entry.
# Exit: 0 done ("LIBRARY LIVE OK: ..." for live), 1 usage / a step line wrong / a local file missing, 2 no address /
#   not in the XMB, 3 a name or path not allowed, 4 a transfer or its check failed, 5 live: a change not seen within
#   LIVE_LIMIT, 6 live: the run did not start, or ended before the last step was seen.

if [ -z "${TEEMP_BASH:-}" ]; then export TEEMP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset TEEMP_BASH
set -uo pipefail

ROOT=/dev_hdd0/TEE_mediaplayer
MOVED=/dev_hdd0/tmp/teemp/moved
LOGR=/dev_hdd0/tmp/teemp/log.txt
MEDIA=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}
LIVE_LIMIT=${LIVE_LIMIT:-4}
SEEN_WAIT=${SEEN_WAIT:-15}
START_WAIT=${START_WAIT:-600}
MAXD=6                                    # parts of a folder path: the kind and up to five folders below
FAST=0                                    # (the stand-in test makes every wait a tenth)
[ -n "${TEEMP_TEST_FAST:-}" ] && FAST=1

say() { echo "$(date +%H:%M:%S) $*"; }
die() { local c=$1; shift; echo "LIBRARY ERROR: $*"; exit "$c"; }
now() { perl -MTime::HiRes=time -e 'printf "%.3f\n", time'; }
nap() { if [ $FAST -eq 1 ]; then sleep "$(awk -v n="$1" 'BEGIN { printf "%.3f", n / 10 }')"; else sleep "$1"; fi; }
scaled() { if [ $FAST -eq 1 ]; then awk -v n="$1" 'BEGIN { printf "%.3f", n / 10 }'; else echo "$1"; fi; }
usage() {
  echo "usage: ps3_library.sh list | put [--live] [--skip-same] FILE DEST [NAME] | move-out [--live] REL | live SCRIPT"
  exit 1
}

ps3_address() {   # the console's IPv4 address from ~/.tee-ps3-ip, or nothing
  local ip=''
  [ -f "$HOME/.tee-ps3-ip" ] && ip=$(head -n 1 "$HOME/.tee-ps3-ip" | tr -d ' \t\r')
  case "$ip" in ''|*[!0-9.]*) return 1 ;; esac
  echo "$ip" | awk -F. '{ ok = NF == 4; for (i = 1; i <= NF; i++) if ($i == "" || $i > 255) ok = 0 } END { exit !ok }' || return 1
  echo "$ip"
}

# ---- names and paths ---------------------------------------------------------------------------------------------------
name_ok() {       # one folder or file name the script may create, move or look for
  local n=$1
  [ -n "$n" ] && [ ${#n} -le 200 ] || return 1
  case "$n" in .*|*..*|*DUMP*|*/*) return 1 ;; esac
  if printf '%s' "$n" | LC_ALL=C grep -q '[[:cntrl:]\\:*?"<>|]'; then return 1; fi
  return 0
}
rel_ok() {        # rel_ok REL MAXPARTS: a path inside the library - video, audio or bilder, then names
  local rel=$1 max=$2 p
  local -a parts
  case "$rel" in ''|/*|*/|*//*) return 1 ;; esac
  IFS=/ read -r -a parts <<< "$rel"
  [ ${#parts[@]} -ge 1 ] && [ ${#parts[@]} -le "$max" ] || return 1
  case "${parts[0]}" in video|audio|bilder) ;; *) return 1 ;; esac
  for p in "${parts[@]:1}"; do name_ok "$p" || return 1; done
  return 0
}
remote_ok() {     # a console path this script may touch: the library's folders, moved/, the run's log (to read)
  case "$1" in
    *dev_flash*|*dev_blind*|*DUMP*|*/../*|*/..|*/./*|*//*) return 1 ;;
    "$ROOT"|"$ROOT"/video|"$ROOT"/audio|"$ROOT"/bilder) return 0 ;;
    "$ROOT"/video/*|"$ROOT"/audio/*|"$ROOT"/bilder/*) rel_ok "${1#"$ROOT"/}" $((MAXD + 1)) ;;
    "$MOVED") return 0 ;;
    "$MOVED"/*) name_ok "${1#"$MOVED"/}" ;;
    "$LOGR") return 0 ;;
    *) return 1 ;;
  esac
}
refuse() { die 3 "not allowed: $*"; }
urlenc() { python3 -I -c 'import sys, urllib.parse; sys.stdout.write(urllib.parse.quote(sys.argv[1], safe="/"))' "$1"; }

# ---- FTP -----------------------------------------------------------------------------------------------------------
ftp_size() {      # the console's size of the file REMOTE, or nothing when it is not there
  remote_ok "$1" || refuse "$1"
  curl -sS -m 20 --user anonymous: -I "$FTP$(urlenc "$1")" 2> /dev/null | tr -d '\r' |
    awk 'tolower($1) == "content-length:" { print $2 }' | tail -1
}
ftp_list() {      # ftp_list FOLDER: "<d|f>\t<size>\t<name>" for each entry; nothing when it is not there
  remote_ok "$1" || refuse "$1"
  curl -sS -m 30 --user anonymous: "$FTP$(urlenc "$1")/" 2> /dev/null | tr -d '\r' |
    awk 'NF >= 9 { t = substr($1, 1, 1) == "d" ? "d" : "f"; n = $9; for (i = 10; i <= NF; i++) n = n " " $i
                   if (n != "." && n != "..") print t "\t" $5 "\t" n }'
}
ftp_kind() {      # ftp_kind REMOTE: "d" (a folder), "f" (a file) or nothing (not there) - from its parent's listing
  local parent=${1%/*} name=${1##*/} t s n
  while IFS=$'\t' read -r t s n; do
    [ "$n" = "$name" ] && { echo "$t"; return 0; }
  done < <(ftp_list "$parent")
}
fetch_log() {     # fetch_log LOCAL: the run's log from the console; 1 when it cannot be read
  remote_ok "$LOGR" || refuse "$LOGR"
  curl -fsS -m 30 --user anonymous: -o "$1" "$FTP$LOGR" 2> /dev/null
}
in_xmb() {
  curl -sS -m 10 "$HTTP/cpursx.ps3" 2> /dev/null | grep -o -E 'MEM: [^<]{0,40}' | head -1 | grep -q '(XMB)'
}

put_file() {      # put_file FILE DEST NAME SKIP: the upload and its check; prints one line
  local f=$1 dest=$2 name=$3 skip=$4 remote want have t0 t1
  remote="$ROOT/$dest/$name"
  remote_ok "$remote" || refuse "$remote"
  want=$(stat -f %z "$f")
  if [ "$skip" -eq 1 ] && [ "$(ftp_size "$remote")" = "$want" ]; then
    echo "same size there already: $dest/$name ($want bytes)"
    return 0
  fi
  t0=$(now)
  # (no overall time limit for big files: a transfer slower than 10 KB/s for a minute is given up)
  if ! curl -sS --user anonymous: --ftp-create-dirs --speed-limit 10240 --speed-time 60 -T "$f" \
       "$FTP$(urlenc "$remote")" > /dev/null 2>&1; then
    die 4 "the transfer of $dest/$name failed"
  fi
  t1=$(now)
  have=$(ftp_size "$remote")
  [ "$have" = "$want" ] || die 4 "$dest/$name has ${have:-no} bytes on the console, $want here"
  echo "put: $dest/$name ($want bytes, $(awk -v a="$t0" -v b="$t1" 'BEGIN { printf "%.1f", b - a }') s)"
}

move_out() {      # move_out REL: renamed into moved/; prints one line
  local rel=$1 from to kind stamp name want='' have
  from="$ROOT/$rel"
  name=${rel##*/}
  stamp=$(date +%H%M%S)
  to="$MOVED/$stamp-$name"
  remote_ok "$from" && remote_ok "$to" || refuse "$from -> $to"
  kind=$(ftp_kind "$from")
  [ -n "$kind" ] || die 4 "there is no $rel on the console"
  [ "$kind" = f ] && want=$(ftp_size "$from")
  [ -z "$(ftp_kind "$to")" ] || die 4 "moved/$stamp-$name is there already"
  # MKD of moved/ may fail (it is there): "*" lets curl go on; RNFR / RNTO must succeed
  curl -sS -m 30 --user anonymous: --list-only -Q "*MKD $MOVED" -Q "RNFR $from" -Q "RNTO $to" \
    "$FTP$(urlenc "$MOVED")/" > /dev/null 2>&1 || die 4 "the rename of $rel failed"
  [ -z "$(ftp_kind "$from")" ] || die 4 "$rel is still in the library after the rename"
  [ "$(ftp_kind "$to")" = "$kind" ] || die 4 "moved/$stamp-$name is not there after the rename"
  if [ "$kind" = f ]; then
    have=$(ftp_size "$to")
    [ "$have" = "$want" ] || die 4 "moved/$stamp-$name has ${have:-no} bytes, $want before"
  fi
  echo "moved out: $rel -> $to"
}

list_tree() {     # list_tree FOLDER LEVELS INDENT
  local d=$1 levels=$2 ind=$3 t s n
  while IFS=$'\t' read -r t s n; do
    if [ "$t" = d ]; then
      echo "$ind$n/"
      [ "$levels" -gt 1 ] && remote_ok "$d/$n" && list_tree "$d/$n" $((levels - 1)) "$ind  "
    else
      echo "$ind$n  ($s bytes)"
    fi
  done < <(ftp_list "$d")
}

# ---- the arguments --------------------------------------------------------------------------------------------------
cmd=${1:-}
[ $# -gt 0 ] && shift
live=0
skip=0
while [ $# -gt 0 ]; do
  case "$1" in
    --live) live=1; shift ;;
    --skip-same) skip=1; shift ;;
    --) shift; break ;;
    -*) usage ;;
    *) break ;;
  esac
done
case "$cmd" in
  list) [ $# -eq 0 ] || usage ;;
  put) [ $# -eq 2 ] || [ $# -eq 3 ] || usage ;;
  move-out) [ $# -eq 1 ] || usage ;;
  live) [ $# -eq 1 ] && [ $live -eq 0 ] && [ $skip -eq 0 ] || usage ;;
  *) usage ;;
esac

# the steps are checked before the console is asked anything
STEP_T=(); STEP_OP=(); STEP_A=(); STEP_B=(); STEP_C=()
trim() { local s=$1; s=${s#"${s%%[![:space:]]*}"}; s=${s%"${s##*[![:space:]]}"}; printf '%s' "$s"; }
local_file() {    # local_file NAME: the file itself, or in $MEDIA
  case "$1" in /*) printf '%s' "$1" ;; *) printf '%s' "$MEDIA/$1" ;; esac
}
check_put() {     # check_put FILE DEST NAME (exits on a wrong one)
  [ -f "$1" ] && [ -s "$1" ] || die 1 "no file $1"
  rel_ok "$2" "$MAXD" || refuse "the folder $2 (video, audio or bilder, then up to five names)"
  name_ok "$3" || refuse "the name $3"
}
if [ "$cmd" = put ]; then
  f=$1
  check_put "$f" "$2" "${3:-$(basename "$f")}"
elif [ "$cmd" = move-out ]; then
  rel_ok "$1" $((MAXD + 1)) && [ "${1%%/*}" != "$1" ] || refuse "the path $1"
elif [ "$cmd" = live ]; then
  [ -f "$1" ] || die 1 "no step file $1"
  no=0
  last=0
  while IFS= read -r line || [ -n "$line" ]; do
    no=$((no + 1))
    l=$(trim "$line")
    case "$l" in ''|'#'*) continue ;; esac
    IFS='|' read -r t op a b c rest <<< "$l"
    t=$(trim "$t"); op=$(trim "$op"); a=$(trim "${a:-}"); b=$(trim "${b:-}"); c=$(trim "${c:-}")
    [ -z "$(trim "${rest:-}")" ] || die 1 "$1 line $no: too many fields"
    [[ "$t" =~ ^[0-9]+(\.[0-9]+)?$ ]] || die 1 "$1 line $no: \"$t\" is not a time in seconds"
    awk -v a="$t" -v b="$last" 'BEGIN { exit !(a >= b) }' || die 1 "$1 line $no: the times must not go back"
    last=$t
    case "$op" in
      put)
        [ -n "$a" ] && [ -n "$b" ] || die 1 "$1 line $no: put | FILE | DEST [| NAME]"
        f=$(local_file "$a")
        [ -n "$c" ] || c=$(basename "$f")
        check_put "$f" "$b" "$c"
        STEP_A+=("$f"); STEP_B+=("$b"); STEP_C+=("$c") ;;
      move-out)
        [ -n "$a" ] && [ -z "$b" ] || die 1 "$1 line $no: move-out | REL"
        rel_ok "$a" $((MAXD + 1)) && [ "${a%%/*}" != "$a" ] || refuse "$1 line $no: the path $a"
        STEP_A+=("$a"); STEP_B+=(""); STEP_C+=("") ;;
      *) die 1 "$1 line $no: \"$op\" is neither put nor move-out" ;;
    esac
    STEP_T+=("$t"); STEP_OP+=("$op")
  done < "$1"
  [ ${#STEP_T[@]} -gt 0 ] || die 1 "$1 has no steps"
fi

PS3=$(ps3_address) || die 2 "no console address - write it (one line) into ~/.tee-ps3-ip"
HTTP="http://$PS3:${TEEMP_TEST_HTTP_PORT:-80}"
FTP="ftp://$PS3:${TEEMP_TEST_FTP_PORT:-21}"
T=$(mktemp -d "${TMPDIR:-/tmp}/ps3_library.XXXXXX")
trap 'rm -rf "$T"' EXIT

case "$cmd" in
  list)
    if [ -z "$(ftp_list "$ROOT")" ]; then
      echo "the library $ROOT is not there yet or empty (the app makes its folders at its start)"
      exit 0
    fi
    echo "$ROOT/"
    list_tree "$ROOT" $((MAXD)) "  "
    exit 0 ;;
  put)
    [ $live -eq 1 ] || in_xmb || die 2 "the console is not in the XMB (or webMAN does not answer): without --live only between runs"
    put_file "$f" "$2" "${3:-$(basename "$f")}" "$skip"
    exit 0 ;;
  move-out)
    [ $live -eq 1 ] || in_xmb || die 2 "the console is not in the XMB (or webMAN does not answer): without --live only between runs"
    move_out "$1"
    exit 0 ;;
esac

# ---- live -----------------------------------------------------------------------------------------------------------
L="$T/log.txt"
first_before=''
fetch_log "$L" && first_before=$(head -1 "$L")
say "live: ${#STEP_T[@]} steps; waiting for the run (the log's first line now: ${first_before:-none})"
t_wait=$(now)
while :; do
  if fetch_log "$L"; then
    first=$(head -1 "$L")
    if [ -n "$first" ] && [ "$first" != "$first_before" ]; then
      grep -q 'test: entry 1/' "$L" && break
      grep -q 'TEEMP RUN END' "$L" && die 6 "the run ended before the test playlist's first entry"
    fi
  fi
  awk -v a="$t_wait" -v b="$(now)" -v m="$(scaled "$START_WAIT")" 'BEGIN { exit !(b - a > m) }' &&
    die 6 "no run with a test playlist within $START_WAIT s"
  nap 2
done
t0=$(now)
say "live: the run is at its first entry: ${first:0:90}"

worst=0
missed=0
k=0
for k in "${!STEP_T[@]}"; do
  at=$(awk -v a="$t0" -v b="$(scaled "${STEP_T[$k]}")" 'BEGIN { printf "%.3f", a + b }')
  wait_s=$(awk -v a="$at" -v b="$(now)" 'BEGIN { d = a - b; if (d < 0) d = 0; printf "%.3f", d }')
  sleep "$wait_s"
  if fetch_log "$L" && grep -q 'TEEMP RUN END' "$L"; then
    say "live: the run ended before step $((k + 1)) (+${STEP_T[$k]} s) - nothing more done"
    exit 6
  fi
  if [ "${STEP_OP[$k]}" = put ]; then
    what=$(put_file "${STEP_A[$k]}" "${STEP_B[$k]}" "${STEP_C[$k]}" 0) || { echo "$what"; exit 4; }
    want="library: + ${STEP_B[$k]}/${STEP_C[$k]}"
  else
    what=$(move_out "${STEP_A[$k]}") || { echo "$what"; exit 4; }
    want="library: - ${STEP_A[$k]}"
  fi
  t_done=$(now)
  seen=''
  while :; do
    if fetch_log "$L"; then
      if awk -v e="$want" 'length($0) >= length(e) && substr($0, length($0) - length(e) + 1) == e { f = 1 }
                           END { exit !f }' "$L"; then
        seen=$(now); break
      fi
      grep -q 'TEEMP RUN END' "$L" && { say "live: step $((k + 1)) (+${STEP_T[$k]} s) $what - the run ended before it was seen"; exit 6; }
    fi
    awk -v a="$t_done" -v b="$(now)" -v m="$(scaled "$SEEN_WAIT")" 'BEGIN { exit !(b - a > m) }' && break
    nap 0.5
  done
  if [ -n "$seen" ]; then
    d=$(awk -v a="$t_done" -v b="$seen" 'BEGIN { printf "%.1f", b - a }')
    say "live: step $((k + 1)) (+${STEP_T[$k]} s) $what - seen after $d s"
    awk -v d="$d" -v w="$worst" 'BEGIN { exit !(d > w) }' && worst=$d
  else
    say "live: step $((k + 1)) (+${STEP_T[$k]} s) $what - NOT SEEN within $SEEN_WAIT s (\"$want\")"
    missed=$((missed + 1))
  fi
done
n=${#STEP_T[@]}
if [ $missed -gt 0 ]; then
  echo "LIBRARY LIVE FAILED: $missed of $n changes not seen within $SEEN_WAIT s"
  exit 5
fi
if awk -v d="$worst" -v m="$LIVE_LIMIT" 'BEGIN { exit !(d > m) }'; then
  echo "LIBRARY LIVE FAILED: the slowest change was seen after $worst s (limit $LIVE_LIMIT s)"
  exit 5
fi
echo "LIBRARY LIVE OK: $n changes, the slowest seen after $worst s (the upload's end to the log line read back)"
