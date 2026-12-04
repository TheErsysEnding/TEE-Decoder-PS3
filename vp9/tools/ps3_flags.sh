#!/bin/bash
# ps3_flags.sh - switch the test app's flag files in the PS3 stream folder by renaming (FLAG <-> OFF_FLAG).
#   ps3_flags.sh list                 active flags (files without OFF_ that are not streams or references)
#   ps3_flags.sh on  NAME [NAME ...]  OFF_NAME -> NAME; a flag that does not exist yet is created empty
#   ps3_flags.sh off NAME [NAME ...]  NAME -> OFF_NAME (nothing is ever deleted)
# Never touches DUMP (TEE's rule) and refuses names with a slash. Only renames and empty new files.
set -uo pipefail
PS3=${PS3_IP:-$(cat ~/.tee-ps3-ip 2>/dev/null)}; [ -n "$PS3" ] || { echo "set PS3_IP to the console's address (or put it in ~/.tee-ps3-ip)"; exit 2; }; D=/dev_hdd0/tmp/teevp9/streams; FTP="ftp://$PS3$D/"
ls_names() { curl -sS -m 20 --user anonymous: --list-only "$FTP" | tr -d '\r'; }
is_flag() { [[ "$1" != *.* || "$1" == PICK_* ]] && [[ "$1" != *.ivf && "$1" != *.ivs && "$1" != *.framemd5 && "$1" != *.ref && "$1" != *.full && "$1" != *.txt && "$1" != *.aac && "$1" != *.aref && "$1" != *.opk* && "$1" != . && "$1" != .. ]]; }
ren() { curl -sS -m 20 --user anonymous: --list-only "$FTP" -Q "RNFR $D/$1" -Q "RNTO $D/$2" > /dev/null; }
cmd=${1:-list}; shift || true
names=$(ls_names) || { echo "FLAGS FEHLER: PS3 nicht erreichbar"; exit 2; }
case "$cmd" in
  list)
    for n in $names; do is_flag "$n" && [[ "$n" != OFF_* ]] && echo "$n"; done; exit 0 ;;
  on|off)
    for f in "$@"; do
      [[ "$f" == */* || "$f" == DUMP || "$f" == OFF_* || -z "$f" ]] && { echo "FLAGS FEHLER: Name nicht erlaubt: $f"; exit 3; }
      has() { grep -qx -- "$1" <<<"$names"; }
      if [[ $cmd == on ]]; then
        if has "$f"; then echo "schon an: $f"
        elif has "OFF_$f"; then ren "OFF_$f" "$f" && echo "an: $f" || { echo "FLAGS FEHLER: Umbenennen $f"; exit 4; }
        else e=$(mktemp); curl -sS -m 20 --user anonymous: -T "$e" "$FTP$f" && echo "neu an: $f" || { rm -f "$e"; echo "FLAGS FEHLER: Anlegen $f"; exit 4; }; rm -f "$e"
        fi
      else
        if has "$f"; then
          if has "OFF_$f"; then echo "FLAGS FEHLER: OFF_$f gibt es schon, $f bleibt an"; exit 4; fi
          ren "$f" "OFF_$f" && echo "aus: $f" || { echo "FLAGS FEHLER: Umbenennen $f"; exit 4; }
        else echo "schon aus: $f"
        fi
      fi
      names=$(ls_names)
    done ;;
  *) echo "usage: ps3_flags.sh list | on NAME... | off NAME..."; exit 1 ;;
esac
echo "aktiv: $(for n in $(ls_names); do is_flag "$n" && [[ "$n" != OFF_* ]] && printf '%s ' "$n"; done)"
