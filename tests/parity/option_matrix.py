#!/usr/bin/env python3
"""option_matrix.py -- switch values at and past their limits, against the original.

NZ_ORIG=<original nz> NZ_RECON=<nz-re> python3 -I tests/parity/option_matrix.py [workdir]

Each command runs with both programs in a fresh copy of the same small tree; exit
status, console (times, rates, MHz and memory figures masked) and the files left
behind must be equal. Everything is -t1 or below 8 MB with one stream wherever an
archive is compared: above one thread the original orders the streams of a -pN
archive by chance (quirk 14), so those cases compare the archive's size only.
"""
import hashlib, itertools, os, re, shutil, subprocess, sys, tempfile

BIN = {"o": os.environ["NZ_ORIG"], "n": os.environ["NZ_RECON"]}
top = sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix="nzre_optm.", dir="/tmp")
os.makedirs(top, exist_ok=True); os.chdir(top)

def write(path, data):
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with open(path, "wb") as f: f.write(data)
    os.utime(path, (1700000000, 1700000000)); os.chmod(path, 0o644)

shutil.rmtree("fx", True)
state, words = 12345, []
for _ in range(40000):
    state = (state * 1103515245 + 12345) & 0x7fffffff
    words.append(b"%x " % (state >> 19))
write("fx/data.bin", b"".join(words)); write("fx/mini", b"hola\n")
for n in ("empty", "e2", "e3", "solo/a", "solo/b"): write("fx/" + n, b"")
for i in range(12): write("fx/m/f%d" % i, b"line %d\n" % i)
subprocess.run([BIN["o"], "a", "-t1", "-y", "ok.nz", "data.bin"], cwd="fx", stdin=subprocess.DEVNULL, capture_output=True)

many = ["m/f%d" % i for i in range(12)]
cases = ["", "help", "zzz", "a", "a z.nz", "a z.nz missing", "x missing.nz", "t data.bin", "l empty",
         "a -c z.nz data.bin", "a -zz z.nz data.bin", "a -hZ z.nz data.bin", "a -sz z.nz data.bin",
         "a -t1 -m0 z.nz data.bin", "a -t1 -m1 z.nz data.bin", "a -t1 -m-1 z.nz mini", "a -t1 -m z.nz mini",
         "a -t1 -cf -m9999999g z.nz mini", "a -t1 -cf -m18446744073709551616 z.nz mini",
         "a -t1 -cf -m99999999999999999999 z.nz mini", "a -t1 -br99999999999999999999 z.nz mini",
         "a -t1 -br5g -bw5g z.nz mini", "a -t99999999999 z.nz mini", "a -t4294967297 z.nz mini",
         "a -p99999999999 z.nz data.bin", "a -p4294967297 -t1 z.nz data.bin", "a -t1 -p17 -cf z.nz data.bin",
         "a -t1 -p3 z.nz missing", "l -p20 ok.nz", "t -t1 -p3 missing", "x -y -cdp -p2 -t1 ok.nz",
         "t -br300k ok.nz", "t -t1 -bw300k ok.nz", "t -br10m -bw300k ok.nz", "s -t1 -br5m mini",
         "a -t1 z.nz " + " ".join(many), "a -t1 z.nz " + " ".join(many[:9]), "a -t1 z.nz " + " ".join(many[:10]),
         "s -t1 " + " ".join(many), "x -y ok.nz " + " ".join(many), "a -t1 -forcemem -p40 z.nz " + " ".join(many)]
for m in "cn cf cF cd cD co cO cc".split():
    cases += ["a -t1 -%s z.nz empty" % m, "a -t1 -%s -p3 z.nz empty" % m, "a -t1 -%s -p2 z.nz empty e2 e3" % m,
              "a -t1 -%s -hn -p2 z.nz empty" % m, "a -t1 -%s -r z.nz solo" % m, "a -t1 -%s -p20 z.nz data.bin" % m,
              "a -t1 -%s -p3 z.nz mini" % m, "a -t1 -%s -m0 z.nz data.bin" % m, "s -t1 -%s -p2 data.bin" % m]
for m in "cdp cdP cDp cDP".split():
    cases += ["a -t1 -%s z.nz data.bin" % m, "s -t1 -%s data.bin" % m, "a -t1 -%s -p2 z.nz data.bin mini" % m,
              "a -t1 -%s -p3 z.nz empty" % m, "a -t1 -%s -m0 z.nz data.bin" % m]
    # the memory figure follows -t; the archive's record order too (quirk 14), so only `s` here
    cases += ["s -t%d -%s data.bin" % (t, m) for t in (2, 3, 4, 8, 16, 40)]
for t, b, m in itertools.product(("-t1", "-t2"), ("-br10m", "-bw3m", "-br10m -bw3m", "-br300k", "-bw300k",
                                 "-bw600k -v", "-br3m -p3 -v", "-br1m -p4 -v", "-v"), ("cf", "cO")):
    cases.append("a %s %s -%s z.nz mini" % (t, b, m))

def norm(raw, k):
    s = raw.decode("latin1").replace(BIN[k], "BIN")
    for pat, rep in ((r"\|\d+ MHz\|", "|M|"), (r"\d+/\d+ MB", "MEM"), (r"only \d+ MB free", "only N MB free"),
                     (r"\d[\d,.]*s\b", "S"), (r"[\d ]+ [KMG]?B/s", "R"), (r"Linux(32|64)", "LX"),
                     (r"[^\n]*\r|\x08", ""), (r" +", " "), (r" IO-out: S,R\.?", "")):
        s = re.sub(pat, rep, s)
    return s

def tree(by_size):
    out = {}
    for d, _, files in os.walk("."):
        for f in files:
            p = os.path.join(d, f)
            with open(p, "rb") as fh: data = fh.read()
            out[p] = len(data) if by_size else hashlib.sha256(data).hexdigest()
    return out

same = 0
for c in cases:
    by_size = "-p" in c and "-t1" not in c
    res = {}
    for k in BIN:
        shutil.rmtree("w", True); shutil.copytree("fx", "w")
        try:
            p = subprocess.run([BIN[k]] + c.split(), cwd="w", stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
            here = os.getcwd(); os.chdir("w"); files = tree(by_size); os.chdir(here)
            res[k] = (p.returncode, norm(p.stdout, k), norm(p.stderr, k), files)
        except subprocess.TimeoutExpired:
            res[k] = ("timeout " + k,)
    if res["o"] == res["n"]: same += 1
    else:
        what = [n for n, a, b in zip(("status", "stdout", "stderr", "files"), res["o"], res["n"]) if a != b]
        print("DIFF nz %s : %s" % (c, ", ".join(what)))
        if "stdout" in what: print("   original: %r\n   nz-re:    %r" % (res["o"][1][-300:], res["n"][1][-300:]))
shutil.rmtree("w", True)
print("option_matrix: %d/%d same (exit status, console, files)" % (same, len(cases)))
sys.exit(same != len(cases))
