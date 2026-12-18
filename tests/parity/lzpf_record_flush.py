#!/usr/bin/env python3
"""Damaged -cf/-cF parallel archives of several files: which bytes reach disk.

A parallel lzpf worker hands its output over one data record (1 MiB of output)
at a time, and fails a record that yields more than that or whose last block
runs into the next record; its failure is printed shifted (status<<8|slot)
whatever lies ahead. Up to v0.18.8-pre the port held each stream whole and
dropped it on failure, so a flip in a stream's third record left an empty file
where the original leaves the 2 MiB before it.

The archives are the ORIGINAL's (`a -cf/-cF -p4` of four 6 MB synthetic text
files, six records per stream); each case flips one byte inside one record and
compares `x` of both programs: the files written (sizes and contents).

Usage: NZ_ORIG=<original nz> NZ_RECON=<nz-re> lzpf_record_flush.py <workdir>
The original's own result varies on a few such cases from run to run, so the
pass mark is a count, printed as "lzpf_record_flush: N/M files same".
"""
import hashlib, os, random, re, shutil, subprocess, sys

ORIG = os.environ.get("NZ_ORIG", "/home/forum/git/nanozip/work/linux32/nz")
RECON = os.environ.get("NZ_RECON")
# The record map comes from NZ_TRACE_PARSTREAM; v0.18.9-pre's 32-bit builds print its
# offsets as 0 (a format bug in the trace only), so NZ_LIST can name another nz-re for it.
LISTER = os.environ.get("NZ_LIST") or RECON
if not RECON or len(sys.argv) != 2:
    sys.exit("usage: NZ_ORIG=.. NZ_RECON=.. lzpf_record_flush.py <workdir>")
W = os.path.abspath(sys.argv[1])
shutil.rmtree(W, ignore_errors=True)
os.makedirs(W)

rng = random.Random(20261218)
words = ["".join(rng.choice("abcdefghijklmnopqrstuvwxyz") for _ in range(rng.randint(2, 9))) for _ in range(3000)]
names = []
for i in range(4):
    out, n = [], 0
    while n < 6_000_000:
        line = " ".join(rng.choice(words) for _ in range(rng.randint(4, 14))) + "\n"
        out.append(line); n += len(line)
    names.append(f"g{i}.bin")
    with open(os.path.join(W, names[-1]), "w") as f:
        f.write("".join(out)[:6_000_000])


def run(cmd, **kw):
    return subprocess.run(cmd, cwd=W, capture_output=True, stdin=subprocess.DEVNULL, timeout=900, **kw)


def records(archive):
    env = dict(os.environ, NZ_TRACE_PARSTREAM="1")
    err = run([LISTER, "l", archive], env=env).stderr.decode(errors="replace")
    seen, out = set(), []
    for m in re.finditer(r"\[PAR\] rec sid=(\d+) ct=0 csz=(\d+) at (\d+)", err):
        key = (int(m.group(1)), int(m.group(3)))
        if key not in seen:
            seen.add(key)
            out.append((int(m.group(1)), int(m.group(2)), int(m.group(3))))
    return out


def extract(prog, archive):
    d = os.path.join(W, "x")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    run([prog, "x", "-y", "-o" + d, archive])
    files = {}
    for f in sorted(os.listdir(d)):
        p = os.path.join(d, f)
        with open(p, "rb") as fh:
            files[f] = (os.path.getsize(p), hashlib.md5(fh.read()).hexdigest())
    shutil.rmtree(d)
    return files


same = total = 0
for m in ("cf", "cF"):
    arc = f"o_{m}.nz"
    run([ORIG, "a", f"-{m}", "-p4", "-y", arc] + names)
    recs = records(arc)
    if len({s for s, _, _ in recs}) < 2 or len(recs) < 8:
        sys.exit(f"lzpf_record_flush: the original's -{m} archive is not a multi-record parallel container")
    data = open(os.path.join(W, arc), "rb").read()
    for sid in sorted({s for s, _, _ in recs}):
        rs = [r for r in recs if r[0] == sid]
        for ri in range(len(rs)):
            for frac in (0.1, 0.5, 0.9):
                _, csz, at = rs[ri]
                bad = bytearray(data)
                bad[at + int(csz * frac)] ^= 0x55
                with open(os.path.join(W, "bad.nz"), "wb") as f:
                    f.write(bad)
                o, r = extract(ORIG, "bad.nz"), extract(RECON, "bad.nz")
                total += 1
                if o == r:
                    same += 1
                else:
                    print(f"DIFF -{m} stream {sid} record {ri} at {frac}: "
                          f"orig {{{', '.join(f'{k}: {v[0]}' for k, v in o.items())}}} "
                          f"ours {{{', '.join(f'{k}: {v[0]}' for k, v in r.items())}}}")
print(f"lzpf_record_flush: {same}/{total} files same")
