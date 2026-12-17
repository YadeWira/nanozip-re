#!/usr/bin/env python3
"""same_streams.py A.nz B.nz -- the same archive up to how its streams alternate?

Above one thread each worker writes its records as it produces them (quirk 14),
so two runs differ in the order in which the streams' records alternate and in
nothing else. Splits both files into records (which must end exactly at the end
of the file) and compares, per stream, the sequence of records byte for byte.
Exit 0: same. 1: different. 2: a file does not parse.

same_streams.py --alternates A.nz -- exit 0 if some stream writes again after
another one did: a test that never sees that has not exercised the writer."""
import hashlib, sys

def records(path):
    d = open(path, 'rb').read()
    p = 0
    while p < len(d):
        q = p; c = d[q]; q += 1
        tag = c & 0x7f; sh = 7
        while c & 0x80:
            c = d[q]; q += 1
            tag += ((c & 0x7f) + 1) << sh; sh += 7
        st = 0
        if tag & 15 == 15:
            r = d[q]; q += 1
            if r >= 0xf8: r = (r & 7) + 8 * d[q] + 248; q += 1
            st = r >> 4
        end = q + (tag >> 4)
        if end > len(d): raise ValueError('the record at %d passes the end of the file' % p)
        yield st, d[p:end]
        p = end

def streams(path):
    h = {}
    for st, rec in records(path): h.setdefault(st, hashlib.sha256()).update(rec)
    if not h: raise ValueError('empty')
    return {k: v.hexdigest() for k, v in h.items()}

def alternates(path):
    runs = []
    for st, _ in records(path):
        if not runs or runs[-1] != st: runs.append(st)
    # serially: the signature (0), the last worker's header, then 1..N-1, then 0
    return len(runs) > len(set(runs)) + 2

try:
    if sys.argv[1] == '--alternates': sys.exit(0 if alternates(sys.argv[2]) else 1)
    a, b = streams(sys.argv[1]), streams(sys.argv[2])
except (OSError, ValueError, IndexError) as e:
    print('same_streams: %s' % e, file=sys.stderr); sys.exit(2)
if a == b: sys.exit(0)
print('streams that differ: %s' % sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))); sys.exit(1)
