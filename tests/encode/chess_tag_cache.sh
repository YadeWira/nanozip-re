#!/usr/bin/env bash
# chess_tag_cache.sh -- the text pipeline's chess/PGN transform (bit 0x40) on
# bracketed text that is not chess.
#
# The transform caches "[tag ...]" lines in 64 two-way sets. On a miss the
# original always sends the two bytes after '[' raw: it seeds every slot with the
# input pointer, so its "empty slot" tests never fire. Our port read them as
# "unset slot" and, while way 1 of a set was still unused, let those two bytes run
# through the loop -- "expr[[n1" then cached the inner '[' as a tag the decoder
# never sees, the slots drifted, and a later reference chose the other way. The
# archive differed from the original's and often did not decode at all: `a -cd`
# of 1.4 GB of mixed corpus text stopped with "Self-check failed" (v0.18.7-pre and
# before; -cD, -co, -cO and -cc too, the transform is shared).
#
# Per seed and codec: our `a -t1` archive against the original's, byte for byte,
# and the original must extract ours to the input.
#
# usage: tests/encode/chess_tag_cache.sh [workdir]   (NZ_ORIG, NZ_RECON as elsewhere)
set -u
HERE=$(cd "$(dirname "$0")/../.." && pwd)
ORIG=${NZ_ORIG:-$HERE/../linux32/nz}; OURS=${NZ_RECON:-$HERE/bin/nz-re}
W=${1:-/tmp/nzre_chess_tag_cache}
[ -x "$ORIG" ] || { echo "SKIP: no original at $ORIG"; exit 0; }
rm -rf "$W"; mkdir -p "$W"; cd "$W" || exit 1

python3 - <<'PY'
import random
words = ("returns the list of all elements signal value impulse response filter "
         "order sample rate given when").split()
for seed in range(1, 7):
    r = random.Random(seed)
    out = []
    for i in range(1500):
        k = r.randrange(6)
        if k == 0: out.append("Impulse[n] returns %s %s.\r\n" % (r.choice(words), r.choice(words)))
        elif k == 1: out.append("expr[[n%d, n%d]] %s %s[n].\r\n" % (r.randrange(9), r.randrange(9), r.choice(words), r.choice(words)))
        elif k == 2: out.append(":[font = text; inactive; preserveAspect; endGroup; ]\r\n")
        elif k == 3: out.append("Fir[n, %d] will be %s to %d Impulse[n].\r\n" % (r.randrange(9), r.choice(words), r.randrange(9)))
        elif k == 4: out.append("Sqrt[x[n]] %s %s %s\r\n" % (r.choice(words), r.choice(words), r.choice(words)))
        else: out.append("%s %s %s %s.\r\n" % tuple(r.choice(words) for _ in range(4)))
    open("s%d.txt" % seed, "w", newline="").write("".join(out))
PY

pass=0; fail=0
for s in 1 2 3 4 5 6; do
  for m in cd cD cdp cdP cDp cDP co cO cc; do
    d=$W/w_${s}_$m; mkdir -p "$d/o" "$d/r" "$d/x"
    cp -p "s$s.txt" "$d/o/s.txt"; cp -p "s$s.txt" "$d/r/s.txt"   # one mtime: it is in the archive
    (cd "$d/o" && "$ORIG" a -$m -t1 -y ../g.nz s.txt </dev/null >/dev/null 2>&1)
    (cd "$d/r" && "$OURS" a -$m -t1 -y ../n.nz s.txt </dev/null >/dev/null 2>&1)
    (cd "$d/x" && "$ORIG" x ../n.nz </dev/null >/dev/null 2>&1)
    if [ -s "$d/n.nz" ] && cmp -s "$d/g.nz" "$d/n.nz" && cmp -s "$d/x/s.txt" "s$s.txt"; then
      pass=$((pass + 1))
    else
      fail=$((fail + 1)); echo "FAIL seed $s -$m"
    fi
  done
done
echo "chess_tag_cache: $pass/$((pass + fail)) identical to the original and extracted by it"
[ "$fail" -eq 0 ]
