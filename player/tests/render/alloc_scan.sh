#!/bin/sh
# alloc_scan.sh FILE... - the portable renderer allocates nothing (no per-frame allocation by construction): no call of
# malloc / calloc / realloc / free / strdup / alloca in its code (comments and strings stripped first).
fail=0
for f in "$@"; do
  hits=$(sed -e 's://.*$::' "$f" | perl -0777 -pe 's{/\*.*?\*/}{}gs; s{"(?:\\.|[^"\\])*"}{""}g' |
         grep -nE '\b(malloc|calloc|realloc|free|strdup|alloca)[[:space:]]*\(' || true)
  if [ -n "$hits" ]; then
    echo "alloc_scan: $f allocates:"; echo "$hits"; fail=1
  fi
done
[ $fail -eq 0 ] && echo "alloc_scan: no allocation in $*"
exit $fail
