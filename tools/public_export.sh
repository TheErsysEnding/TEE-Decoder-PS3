#!/bin/bash
# public_export.sh DST : the public TEE-Decoder-PS3 tree from this (private) repository's HEAD - every tracked file
# (git archive), the author's machine taken out:
#   - the console scripts read the PS3's address from PS3_IP (else ~/.tee-ps3-ip) instead of a written one;
#   - vp9/tools' paths of the private VP9 project folder become the script's own vp9/ folder, home paths $HOME (in
#     scripts) or ~ (in documents), the RPCS3 path RPCS3_APP with a default below $HOME, the TEE Karts intro video
#     (a source clip of make_streams.sh / make_audio.sh, not in the repository) the variable KARTS;
#   - in documents the console's address becomes <PS3-IP>, other home-network addresses <IP>;
#   - README.md and vp9/START-HERE.md say so (the public repository starts at these versions, without the history).
# Then checked: no address, no home path, no mail address but the allowed ones (hevc/tools/check_repo.mjs on a fresh
# git repository with one commit), every changed script parses (bash -n), the building blocks' sha256 lists hold.
# DST must not exist or be empty. The address is read from ~/.tee-ps3-ip at run time, never written here.
# Prints "EXPORT OK <files>" last, else "EXPORT FAILED: <why>" (exit 1).
set -euo pipefail
DST=${1:?destination folder}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
fail() { echo "EXPORT FAILED: $*"; exit 1; }
[ -f ~/.tee-ps3-ip ] || fail "no ~/.tee-ps3-ip (the address to take out)"
IP=$(tr -d ' \n' < ~/.tee-ps3-ip); export IP
export USERNAME_=$(id -un)
[ ! -e "$DST" ] || [ -z "$(ls -A "$DST")" ] || fail "$DST is not empty"
mkdir -p "$DST"
git archive "${REF:-HEAD}" | tar -x -C "$DST"     # (REF: another commit or tree)
cd "$DST"
SKIP='^\./(tools/public_export\.sh|hevc/tools/check_repo\.mjs)$'

# the scripts
find . -type f -name '*.sh' | grep -Ev "$SKIP" | while read -r f; do
	perl -0pi -e '
		my $u = quotemeta($ENV{USERNAME_}); my $ip = quotemeta($ENV{IP});
		s{^PS3=$ip;}{PS3=\${PS3_IP:-\$(cat ~/.tee-ps3-ip 2>/dev/null)}; [ -n "\$PS3" ] || { echo "set PS3_IP to the console\x27s address (or put it in ~/.tee-ps3-ip)"; exit 2; };}mg;
		s{cp \x27/Users/$u/Desktop/CLAUDE-CODE/TEE-VP9-SPU-TEST/tools/ps3_cycle\.sh\x27}{cp "\$(dirname "\$0")/ps3_cycle.sh"}g;
		s{P=\x27?/Users/$u/Desktop/CLAUDE-CODE/TEE-VP9-SPU-TEST\x27?}{P=\$(cd "\$(dirname "\$0")/.." && pwd)}g;
		s{^KARTS=/Users/$u/\S+}{KARTS=\${KARTS:?the path of the TEE Karts intro video (1080p60) - not part of this repository}}mg;
		s{^APP=/Users/$u/(\S+)}{APP=\${RPCS3_APP:-\$HOME/$1}}mg;
		s{/Users/$u/}{\$HOME/}g;
	' "$f"
done
# the documents and everything else that is text
find . -type f \( -name '*.md' -o -name '*.txt' -o -name '*.c' -o -name '*.h' -o -name '*.mjs' -o -name '*.js' \
	-o -name '*.py' -o -name 'Makefile' -o -name '*.mk' \) | grep -Ev "$SKIP" | while read -r f; do
	perl -0pi -e '
		my $u = quotemeta($ENV{USERNAME_}); my $ip = quotemeta($ENV{IP});
		s{(?<![0-9.])$ip(?![0-9])}{<PS3-IP>}g;
		s{(?<![0-9.])(?:192\.168|10\.\d{1,3})\.\d{1,3}\.\d{1,3}(?![0-9])}{<IP>}g;
		s{/Users/$u/}{~/}g;
	' "$f"
done

# vp9/START-HERE.md: its list of what to scrub before going public
perl -0pi -e 's{## Vor dem Veröffentlichen ansehen\n.*?(?=\n## )}{## Angaben vom Rechner des Autors\n\nDie Skripte unter `tools/` lesen die Adresse der PS3 aus `PS3_IP` (oder `~/.tee-ps3-ip`), Pfade beginnen bei\n`\$HOME`, das Quellvideo der Karts-Clips nennt `KARTS`. In Dokumenten steht statt der Adresse `<PS3-IP>`.\n}s' vp9/START-HERE.md
grep -q 'Angaben vom Rechner des Autors' vp9/START-HERE.md || fail "vp9/START-HERE.md: its section not replaced"

# README.md: the tags of the public repository, the scripts' address
perl -0pi -e '
	s{ \(tag `vp9-0\.4\.12`; older blocks as tags `vp9-0\.4\.11` down to `vp9-0\.4\.0`\)}{ (tag `vp9-0.4.12`)}g;
	s{; 0\.2\.2 tagged `hevc-0\.2\.2`}{}g;
	s{; 0\.2\.2 is tagged `hevc-0\.2\.2`\.}{.}g;
	s{ The tags `vp9-0\.4\.0`\s+and `vp9-0\.4\.1` are older than that file:.*?`git -c core\.autocrlf=false clone …`\.}{}s;
	s{`hevc/tools/rpcs3_run.sh` still names a path on the author\x27s Mac as its default\s+RPCS3 \(`\$RPCS3_APP` overrides it\)}{the RPCS3 scripts take RPCS3 from `\$RPCS3_APP`}s;
	s{Note: the scripts in `vp9/tools/` still carry the author\x27s console address and machine paths; they are to be\s+parameterised before the repository goes public\.}{The console scripts read the PS3\x27s address from `PS3_IP` (or `~/.tee-ps3-ip`); paths start at `\$HOME`.}s;
' README.md
for t in 'older blocks as tags' 'hevc-0.2.2' 'vp9-0.4.0' 'to be$' 'parameterised before'; do
	! grep -q -- "$t" README.md || fail "README.md still says \"$t\""
done
perl -0pi -e 's{\n## Licence\n}{\n**This public repository starts at these versions (3 December 2026)**: VP9 0.4.12, HEVC 0.2.3 and the player\nV0.0.2 and the TEE Decoder (H.264) 1.3.0, each with its tag; the development history before them is not published.\nThe documents still name older versions and their tags - those exist only in the private history, as does the\nrepository\x27s earlier name TEE-PS3-Codecs.\n\n## Licence\n}' README.md
grep -q 'This public repository starts' README.md || fail "README.md: the note on the history not added"

# the test apps' screen font: Source Code Pro (OFL) in place of the Menlo Bold cells of the private trees
for d in vp9/ps3/source h264/ps3/source; do
	[ -f "$d/font_data.h" ] || fail "$d/font_data.h missing"
	cp "$ROOT/tools/public/font_data.h" "$d/font_data.h"
	perl -pi -e 's{16x32 Menlo Bold cells}{16x32 Source Code Pro cells}g' "$d/screen.h"
done
! grep -rl "Menlo" --include='*.h' --include='*.c' . | grep -q . || fail "Menlo still named in: $(grep -rl Menlo --include='*.h' --include='*.c' . | tr '\n' ' ')"
perl -0pi -e 's{\n\nNothing of Sony}{\n| the test apps\x27 screen font (`vp9/ps3/source/font_data.h`, `h264/ps3/source/font_data.h`, made by `tools/public/make_font_scp.c`) | Source Code Pro, Adobe | SIL Open Font License 1.1: `player/assets/fonts/OFL.txt` |\n\nNothing of Sony}' THIRD-PARTY.md
grep -q 'make_font_scp' THIRD-PARTY.md || fail "THIRD-PARTY.md: the font's row not added"

# checks
IPRE=$(printf '%s' "$IP" | sed 's/\./\\./g')
! grep -rlE "(^|[^0-9.])$IPRE([^0-9]|\$)" . | grep -Ev "$SKIP" | grep -q . || fail "the address is still in: $(grep -rlE "(^|[^0-9.])$IPRE([^0-9]|\$)" . | head -3 | tr '\n' ' ')"
! grep -rl "/Users/$USERNAME_/" . | grep -q . || fail "home paths still in: $(grep -rl "/Users/$USERNAME_/" . | head -3 | tr '\n' ' ')"
for f in $(find . -name '*.sh'); do bash -n "$f" || fail "$f does not parse"; done
for d in vp9/baustein/tee_vp9 hevc/baustein/tee_hevc; do
	s=$(ls "$d"/*.sha256 2>/dev/null | head -1)
	[ -n "$s" ] || continue
	(cd "$d" && shasum -a 256 -c "$(basename "$s")" > /dev/null) || fail "$s does not hold"
done
git init -q -b main
git add -A
git -c user.name=TheErsysEnding -c user.email=70489198+TheErsysEnding@users.noreply.github.com commit -q -m scan
out=$(node hevc/tools/check_repo.mjs --scan-only 2>&1) || fail "check_repo: $(echo "$out" | grep -E 'FINDING' | head -5 | tr '\n' ' ')"
rm -rf .git
echo "EXPORT OK $(find . -type f | wc -l | tr -d ' ') files, $(du -sh . | cut -f1)"
