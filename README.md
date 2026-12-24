# nanozip-re

A native C++17 reimplementation of the **NanoZip 0.09 alpha** archiver `nz`, decoder and encoder, with
a console identical to the original's. It lists, tests and extracts (`l`, `t`, `x`) archives of all
twelve compressor settings byte-exact, and it compresses (`a`, `s`, `w32c`) with all twelve, writing the
original's archive byte for byte on most inputs measured so far; the exceptions are under
[Known limits](#known-limits). No original binary is needed or used at runtime, except that `w32c`
copies the original's `nz_w32c.sfx` stub (see [Usage](#usage)).

NanoZip (Sami Runsas, 2008–2011) is a closed-source archiver with five compressors of its own —
`nz_lzpf`, `nz_lzhd`, `nz_lzhds`, `nz_optimum1/2`, `nz_cm` — plus audio and image models, text
transforms and an x86 filter. Only stripped Linux and Windows binaries of the last alpha exist.

📖 **[Wiki](https://github.com/YadeWira/nanozip-re/wiki)** · 📋 **[Original quirks catalogue](docs/ORIGINAL_QUIRKS.md)** · ⬇️ **[Releases](https://github.com/YadeWira/nanozip-re/releases)**

## Why

NanoZip's author supposedly died around 2013; 0.09 alpha is the last build he published, and the
closed binary is all that exists of the format. This project is preservation: an executable
specification that keeps `.nz` archives readable once that binary no longer runs.

The rule that follows is **fidelity first**. Format and output bytes are identical, always; console,
messages and switches are identical except where timing makes them unobservable; behaviour is
identical *including the alpha's defects*, so the two binaries can be compared on equal terms and
every difference is a bug on this side. The defects are catalogued in
[docs/ORIGINAL_QUIRKS.md](docs/ORIGINAL_QUIRKS.md) (86 numbered items), and the maintainer's decision
(2026-09-24) is that they are reproduced, with three permanent exceptions (below) and a few others whose reason the catalogue gives; fixes belong to a future separate project. The decode
phase closed with v0.9.9-pre and the encoder has written eight of the twelve compressor settings since v0.15.0-pre and all of them since v1.0.0-rc1; every
release before 1.0.0 is a pre-release. The only escape hatches are environment
variables (`NZ_SAFE=1`, `NZ_STRICT_EXIT=1`), never new switches. Three harmful defects are the permanent exceptions: the extractor never writes
outside the directory it extracts into (the original follows `../` in a stored name, quirk 29), an
archive of only empty files extracts instead of crashing (quirk 28), and the overwrite question
takes the end of input as No instead of asking forever (quirk 3).

## Status

The original binary is the oracle. For decoding, it compresses the fixtures, its extraction is the
reference, and stdout/stderr/exit status/written trees are compared byte for byte. For compression,
its own `a` on the same inputs with the same switches (`-t1`) is the reference, archive against archive.

### Decode

| what | result |
|---|---|
| Synthetic fixtures, 12 × 8 codecs (`tests/native_only_v2.sh`) | 96/96 byte-exact (2026-09-23) |
| Multi-file archives, 12 selectors × 9 shapes, trees + listings (`tests/multifile_v2.sh`); multi-block `-t1` attribute records (`tests/parity/multiblock_attrs.sh`) | 144/144 + 72/72; 105/105, the original's `l` mode shift reproduced ([quirk 76](docs/ORIGINAL_QUIRKS.md)) (2026-09-23) |
| Release verification package: 87 `.nz` and 8 self-extracting `.exe` archives (all eight codecs, single- and multi-file, parallel containers, a `-co` archive with a stored LZ block), plus one whose stored name is not valid UTF-8, checked by content | 245/245 checks on each of the four v1.0.0-rc1 binaries, the Windows two on a real Windows 10 from inside the release zips; on a real Windows XP SP3 the 32-bit `.exe` tests the 95 archives with `t` (2026-12-23) |
| Real files: 61 × 8 codecs (`tests/real_corpus_sweep.sh`), 155 × 8, a stratified 3037 × 8, and 744 file × codec pairs of 20-300 MB | 488/488, 1240/1240, 24 272/24 272, and no open failure (2026-09-02 to 2026-09-05) |
| One entry over 4 GB: a reporter's 4.6 GB `-cO` archive, and a 4.5 GB entry written by the original with each codec | all eight codecs `t` OK and extract byte-identically on a 64-bit build (v0.14.0-pre); a 32-bit build decodes the 4.6 GB archive too, checksum verified (v0.14.2-pre) |
| One file over 4 GiB split across the compressors of a parallel archive: a 4.63 GB DVD image, `a -cf` by the original (16 slices, 8-byte offset records) | v0.18.4-pre `x` identical to the image, `t` OK, and the original extracts ours; `-cf -t1` byte-identical to the original's archive. Every earlier version wrote the slices past 4 GiB 4 GiB early, silently. The 32-bit builds ran out of memory on it at the default thread count up to v0.18.6-pre (`a` and `t`); since v0.18.7-pre they compress it, check it and read it there with `-cf`, `-cF`, `-cd`, `-cD` and `-co`, in at most 1.2 GB (2026-12-17). At `-t1` a 32-bit build writes a single-container archive of the image with each of the eight codecs and tests it since v0.18.6-pre; before, `-cf` crashed, `-cd`/`-cD` failed their self-check, and `t`/`x` of a `-cc` archive ran out of memory at once (2026-12-11) |
| Every checksum setting × 8 codecs × single and parallel containers (`tests/checksum_modes.sh`) | 240/240 (2026-09-23) |
| `-cf`/`-cF` archives whose window wraps more than once: the original's, of 127 real files (13 MB), at budgets from `-m1m` to `-m256m` (windows from 64 KB to the whole input, so most of them wrap several times), single container and `-p2`/`-p8` (`tests/lzpf_ring_laps.sh`) | 30/30 test clean and extract identically; v0.17.4-pre: 15/30, and the same defect is in every release measured, back to v0.14.2-pre (2026-09-24) |
| Archives made by the **Windows** original, 8 codecs (`tests/windows_original.sh` through wine, `tests/parity/windows_vm_check.ps1` on Windows 10) | 24/24 through wine; on Windows 47/48 identical, one progress-tick difference, file attributes included (2026-09-04) |
| Damaged and truncated archives, 8 codecs (`tests/parity/`) | 48 damaged variants of the fixtures the harness builds (`make_fixtures.sh`): 48/48 identical file sets, report lines identical in `x` 44/48, `l` 48/48, `t` 44/48 (v1.0.0-rc1, 2026-12-23); on the release package's fixtures v0.14.2-pre gave 42/48 and `x` 38/48, and `-cf`/`-cF` gave 9/12 identical file sets there on 2026-09-22, before 5be60d5 moved their single containers to the streaming path; file filters on a damaged archive 8/8 (`filter_checksum.sh`); 130/152 identical reports over 19 cut points on 64 bits, 129 on 32 (v1.0.0-rc1, 2026-12-23; 105 in v0.17.5-pre: a stored `-cn` archive cut inside its data now extracts as the original's does), ours stable run to run, the original's not on two cut `-cd` archives; damaged parallel containers, five `-p4` fixtures × seven damages: 34/35 extract the original's tree, reports identical in v0.16.0-pre, v0.17.0-pre and v0.17.1-pre (2026-09-23). The rest include the original's crashes, uninitialised memory and garbage decodes ([quirks 26, 27, 47, 51](docs/ORIGINAL_QUIRKS.md)) |
| Writing the files (`tests/parity/sink_files.sh`): many files, name collisions, empty entries, a full disk; 4 codecs, single and `-p4` | 28/28 identical (2026-09-23); a 3000-file archive extracts whole on Windows 10. `-forceout` over a parallel container still differs; there the original's own result varies run to run |
| Fuzzing on damaged archives, 64- and 32-bit builds, each case in a sandbox | about 13 000 inputs under ASan + UBSan and 304 under ThreadSanitizer: no invalid memory access and no data race. The campaign found two signed overflows and three ways for a forged size to claim gigabytes, all fixed; on the fixed code 1064 inputs under ASan + UBSan, 96 under ThreadSanitizer and 565 forged tables and windows gave no finding; the forged ones, on a normal build, peaked at 487 MiB (2026-12-23) |
| Switch values at and past their limits, and archives of only empty files (`tests/parity/option_matrix.py`): exit status, console and files | 193/193 (2026-12-23); of the 149 that do not use the `p`/`P` variants, v0.18.9-pre: 78 |
| Console (`tests/parity/`) | 35-case CLI matrix: two known differences, `argv[0]` in the usage line and a progress interleaving (v0.15.1-pre); `a` and `s` at four budgets × three codecs identical (v0.15.0-pre); banner core count and `Threads:` identical (v0.15.3-pre) |

### Encode

| what | result |
|---|---|
| Encode oracle (`tests/encode/oracle.sh`): all twelve compressors; the `-s`, `-r`, `-sp`, `-x`, `-pN`, checksum and metadata switches; block and piece boundaries; empty, text, random, ELF, audio, image, CRLF, PGN and block-RLE inputs | 179/179 archives byte-identical, 179/179 read back by the other binary in both directions (2026-12-23); the consoles differ in a few cases, others each run, only in how many times the progress is redrawn |
| `-cdp`, `-cdP`, `-cDp`, `-cDP` (written since v1.0.0-rc1): 154 mixed corpus files and 89 images and other files | 616/616 and 356/356 archives byte-identical at `-t1`; above one thread, for a single file, the same bytes except where the checksum record falls and, for several files, how their tables are grouped (both follow the original's timing, [quirk 58](docs/ORIGINAL_QUIRKS.md)), and the original's own race ([quirk 86](docs/ORIGINAL_QUIRKS.md)); a 140 MB text (128 MB window) identical too (2026-12-23) |
| 45 BMP/TGA/TIFF/PNM images, at `-t1` | `-cn`, `-cf`, `-cF`, `-cd`, `-cD`, `-cc` 45/45; `-co`, `-cO` 44/45; the original extracts all 360 archives back to the source (2026-12-23) |
| 127 mixed real files, at `-t1` | `-co`, `-cO`, `-cc` 126/126; the 127th has `[1]` in its name, which the original does not archive under that name (2026-12-23) |
| 294 corpus files at `-m4m`; 45 groups of four consecutive corpus files | `-co`, `-cO`, `-cc` 294 each at `-t1`, `-t2` and `-t8`, 0 declined (`-t1` and `-t8` on v1.0.0-rc1, 2026-12-23; `-t2` on v0.18.2-pre; v0.18.1: `-co` 290/289/289, `-cO` 290/291/291); groups 45/44/45 of 45 (last measured at v0.15.2-pre) |
| Multi-file archives of real size: five shapes, from two 3 MB files to an 18-file tree, × 12 codecs (`tests/encode/multifile_sizes.sh`) | 60/60 byte-identical at `-t1` and read by the original, which also reads the default-thread-count archives (2026-12-23) |
| A folder of 3977 small files (19.9 MB), `a -r` (`-pN` split, reader stops at file ends, read-ahead thread, permission runs: [quirks 82, 84](docs/ORIGINAL_QUIRKS.md)) | all eight codecs at `-p4 -t1` (both Linux builds) and `-p1 -t1` (x64) byte-identical; `-cc` also at `-t2` and `-t8 -nm`; v0.18.2-pre: 0/8 at `-p4`. Not yet: `-cO` above one thread (about 3 KB of 2.9 MB, in the threaded compressor) (v0.18.3-pre, 2026-12-04) |
| Above the automatic split (8 MB): `a -t4` of 20 MB × 12 codecs read back and extracted by the original, with its compressor count; `-t1 -p3`/`-p16` for `-co`/`-cO`/`-cc`; the original's `-cc -p12`/`-p16` read at `-t1` (`tests/encode/parallel_readback.sh`) | 20/20 (2026-12-23) |
| Worker streams compressed on several threads (`tests/encode/parallel_determinism.sh`), the 11 compressing methods: `-p4 -t4` against `-p4 -t1` on a folder with empty, one-byte and unreadable files; the automatic split against a pool of one thread; repeated runs and runs under `MALLOC_PERTURB_`/`MALLOC_ARENA_MAX`; the self-check; and [quirk 56](docs/ORIGINAL_QUIRKS.md) for the 9 methods that run the dictionary transform, with the text in each of three streams or all, against the original's `-p3 -t1`, after one input per method has been shown to depend on the inheritance | 171/171 (2026-12-23); ThreadSanitizer found one race, a debug counter in the `-co`/`-cO` reader (fixed), and nothing after it; ASan + UBSan nothing, on the 7 methods (2026-09-24) |
| `-cd` across the 128 MB window (`tests/encode/large_window.sh`), and real files to 328 MB | byte-identical, memory line included, from 132 087 807 bytes to 328 MB; `-cD` too (2026-09-23) |
| Real audio, mixed-type and image files | 54 audio, 64 mixed-type and 24 image files byte-identical under `-cf`, `-cF`, `-cd` (v0.10.0-pre) and `-cD` (v0.11.0-pre) |
| Memory budgets (`-m`) | 100/100 archives identical over five codecs × twenty budgets (v0.11.0-pre); `-co` sizing 552/552 points (v0.14.0-pre); `-cc` sizing 91/91 and 16/64/256 MB × 3 codecs × 5 files 45/45 (v0.15.0-pre) |
| Other builds | 32-bit Linux writes the 64-bit build's bytes on the 294 files (v0.15.0-pre); both Windows builds against the Windows original, 7 files × 3 codecs: 21/21 each (v0.15.1-pre) |
| Round trip through the original | the original extracts every archive written for the image and mixed corpora and matches the source, except a name containing `[1]`, which neither program finds when archiving: `[...]` is read as a character class (2026-09-22) |

### Speed

128 MB of distinct real corpus files (text, documents, images, executables, audio), one thread
(`-t1`), best of 2, v0.17.0-pre, measured 2026-09-23. nz-re's time divided by the original's.
**Single-threaded, this port compresses slower than the original on every method; it decompresses
level with it on `-cn` and `-cF` and slower on the rest.**

| method | compress | decompress |
|---|---|---|
| `-cn` | 1.70× | 1.02× |
| `-cf` | 1.65× | 1.16× |
| `-cF` | 1.64× | 0.99× |
| `-cd` | 1.47× | 1.59× |
| `-cD` | 1.80× | 1.41× |
| `-co` | 1.85× | 1.31× |
| `-cO` | 1.54× | 1.19× |
| `-cc` | 1.29× | 1.08× |

The table has not been re-measured. Since then, CPU cycles on another 128 MB of real files (2026-10-09,
`-t1 -p1`, the self-check on as by default; v0.17.8-pre against the Linux original, two runs): compress
`-cn` 1.39–1.46×, `-cf` 2.09–2.11×, `-cF` 2.81–2.91×, `-cd` 1.30–1.44×, `-cD` 1.15–1.27×, most of the
excess being the self-check's read-back; decompress (`t`) `-cn` 0.43–0.46×, `-cf` 1.04–1.07×, `-cF`
0.96–1.06×, `-cd` 1.02–1.03×, `-cD` 1.01–1.02×. Details in the v0.17.7-pre and v0.17.8-pre release notes.
For `-co` and `-cO`, on 16 MB of mixed files and 16 MB of text (2026-10-13, same conditions, v0.17.9-pre):
compress `-co` 1.58–1.62×, `-cO` 1.29–1.39×; decompress `-co` 1.17–1.18×, `-cO` 1.10–1.14× (v0.17.9-pre
release notes).

Every extraction matched the source. The `-cn`, `-cf`, `-cF`, `-cD` and `-cc` archives are the
original's bytes. The `-cd` one was not, at v0.17.0-pre: from an input of 132 087 808 bytes the `-cd`
window rounds to 128 MB, and a window that size gives the original's match finder a second table the
port did not have. Fixed in v0.17.1-pre: byte-identical from just below that size up to 328 MB. The
`-co` and `-cO` archives differed from the original's here; this input has not been measured again since
v0.18.2-pre, which reproduces the memory the original never clears between blocks ([quirk 72](docs/ORIGINAL_QUIRKS.md))
and with it makes both 16 MB fixtures byte-identical at `-t1`.

**With the default threads, where the input is split into worker streams, the compression itself is
faster than the original's** (since v0.17.5-pre, which runs the streams at the same time). Same 128 MB,
16 streams (the automatic split where `Threads:` says 16: a 32-core, 64-thread host), each program's own
archive, best of 2, the self-check off, 2026-09-25: `-cf` 0.34×, `-cF` 0.58×, `-cd` 0.72×, `-cD` 0.33×,
`-co` 0.28× of the original's time, and `-cO`/`-cc` under `-p16` 0.23×/0.20×. **With the self-check on,
as by default,** `-cf` 0.67×, `-cD` 0.43× and `-co` 0.33× stay faster and `-cF` (1.36×) and `-cd`
(1.23×) are slower than the original. `-cn` stays serial, and `-cO`/`-cc` without `-pN` keep one
stream unless the input is mostly media files, so for them threads change nothing.

Parallel (`-pN`) archives compress (since v0.17.5-pre; not `-cn`) and decode on one thread per worker
stream. The compressor runs at most the `Threads:` count at once; the decoder, and the self-check's
read-back with it, follows its own rule: `NZ_THREADS`, else `-t<n>`, else the machine's logical CPU
count. Method and full
tables: [Performance](https://github.com/YadeWira/nanozip-re/wiki/Performance). Details: [Decode Coverage](https://github.com/YadeWira/nanozip-re/wiki/Decode-Coverage),
[Console Parity](https://github.com/YadeWira/nanozip-re/wiki/Console-Parity), [Component Status](https://github.com/YadeWira/nanozip-re/wiki/Component-Status), [Changelog](https://github.com/YadeWira/nanozip-re/wiki/Changelog).

### Known limits

- **A damaged archive whose first block does not decode**, of a single file: the original can leave an empty file
  behind, over an existing one too (seen on cut archives); this port leaves an existing file alone and creates none, except with
  `-cf`, where it can write the part it decoded.
- **A few `-co`/`-cO` archives are not the original's bytes**; the ones checked round-trip, through the
  original too. At `-t1`, of the files measured on 2026-12-23, one is left: `i19_lighthouse_rgb48.ppm`,
  under both. The other cases listed here before (`150_menu.tbk_`, `089_SERVICES.PLA_`,
  `157_sp1ainet.tbk_`, `i36_fax2d.tif`) are byte-identical now: v0.18.2-pre began to reproduce the
  memory pool the original never clears between blocks ([quirk 72](docs/ORIGINAL_QUIRKS.md)). Above one thread the
  original's own `-co` archive of a large input changes from run to run, so there is nothing to match; `-cO` there
  is known to differ on the folder of 3977 small files above.
- **The stored LZ block form** (the raw block the original writes when its LZ engine cannot shrink
  one) is written since v0.17.3-pre; before, `-co` declined the inputs that need it
  (a 12 MB folder of 21 corpus files, an 8 MB slice of real data). Up to v0.17.2-pre this port also
  could not DECODE some original `-co` archives: a stored block that reaches the end of the window's
  ring, whose 32 KB pieces do not happen to end where the port's window feed left the cursor, followed
  by an LZ block (`tests/encode/stored_lz_block.sh`).
- **Declines and the self-check.** A block `a` cannot write is declined in one line and no archive is
  left behind; an existing archive of the same name is left as it was (before v0.17.1-pre it was
  truncated first, and a decline deleted it). Every coded `-co`/`-cO` BWT block is decoded back through the bucket decoder before it is
  committed; LZ blocks were decoded back through a second engine too, which since v0.17.6-pre is done
  only where the whole-archive check below does not run (`s`, and `NZ_NO_SELFCHECK=1`). Since v0.17.4-pre `a` and `w32c` also decode the WHOLE archive
  they have just written, in-process, before keeping it (a replacement is renamed over the old archive
  only after it passes), and compare every entry with what was
  read from disk: the same names, the same sizes, the same CRC-64 of the content. That covers what the
  per-block check could not see -- the multi-file table defect fixed in v0.17.0-pre (e7c8973) and the
  worker header fixed in v0.17.1-pre both went out as archives nothing could read. On success it prints
  nothing and the footer's time is still the compression's; on failure it prints `Self-check failed:
  the archive does not read back (...); no archive was created.` and writes nothing (an archive it was
  replacing stays as it was); when the archive cannot be read back here at all (not enough memory), it
  is kept and a `Note:` line says it was not checked. The original does no such check. It costs a
  decode: on 12 MB of real files at `-t1`, `-cn` +14 %, `-cf` +59 %, `-cF` +100 %, `-cd` +34 %, `-cD`
  +17 %, `-co` +17 %, `-cO` +21 %, `-cc` +92 % (the CM decodes as slowly as it encodes).
  Since v0.18.0, `-co`, `-cO` and `-cc` with more than one thread make that decode WHILE they
  compress: each stream gets a decoder of its own, on its own thread, fed every record the moment it
  goes to the file, and once the file is closed only the container is read back (the same entries,
  names, sizes and checksums, and a file on disk identical to what was written). The archive is the
  same; the decode runs beside the compression instead of after it. For as long as it runs it holds a
  decoder's memory next to the encoder's (for `-cc`, a second model of the same size), so a 32-bit
  build keeps the check after the fact when that would pass 1 GB, so does a machine with less available
  memory than the two together plus 256 MiB, and so does `-t1` (the check is a thread of its own). `NZ_SELFCHECK_AFTER=1` asks for the check after the fact;
  `NZ_NO_SELFCHECK=1` turns it off. `s` writes nothing, so it has nothing to check. In v0.17.4-pre it
  wrongly refused `a -cF` of a folder of many files at the default thread count (and `-cf`/`-cF` at
  small `-m`): the archive was right, this port's reader was not (fixed in v0.17.5-pre, see
  `tests/lzpf_ring_laps.sh`).
- **Threads.** From 8 MB of input `a` splits into worker streams by the original's rule (since
  v0.17.1-pre: `-cn`, `-cO`, `-cc` and the `p`/`P` variants keep one compressor unless the input is mostly media files), and
  `-pN` asks for N. Without `-pN`, `-t<n>` (capped at the `Threads:` count the original's rule
  derives from the machine) is what sets the automatic split's N, as in the original, so `a -t4` of
  more than 8 MB writes what `a -t1 -p4` writes, not what `a -t1` writes. Since v0.17.5-pre the
  streams are compressed at the same time, one thread each, up to that `Threads:` count (the store,
  `-cn`, stays serial); up to v0.17.4-pre they were compressed one after another. How many run at once
  never changes the archive: for a given N and `-t` it is the one a pool of one thread writes
  (`NZ_THREADS=1`), byte for byte. `NZ_THREADS=n` sets only how many run at once, never N, and never
  the thread count the compressors themselves see (that is `-t`, below).
  The thread count also changes the bytes INSIDE a stream, for `-co`, `-cO` and `-cc`
  ([quirk 82](docs/ORIGINAL_QUIRKS.md)): above one thread the original searches for block cuts in two
  halves, writes metadata where its reader thread has got to, lets an async job find the `-co`/`-cO`
  match candidates and splits BWT blocks into several buckets. Since v0.18.0 this port does the same
  for the `Threads:` count it reports (before, it always wrote the one-thread form). With several
  small files the original's output above one thread can still change from run to run
  ([quirk 58](docs/ORIGINAL_QUIRKS.md)), so a byte comparison of such inputs needs `-t1`.
- **Decode memory** is above the original's. Peak resident memory, 128 MB of real files, `x -t1`,
  2026-09-25 (the original / this port): `-cn` 129 / 132 MiB, `-cf` 133 / 180, `-cF` 196 / 239, `-cd`
  110 / 153, `-cD` 110 / 152, `-co` 222 / 333, `-cO` 238 / 367, `-cc` 448 / 585 (v0.17.5-pre: `-cd`
  359, `-cD` 353, `-cc` 866). The `-cd`/`-cD` single container now streams to disk one data record at
  a time, as `-cf`/`-cF`, `-co`/`-cO` and `-cc` already did and as the original does, except under
  `NZ_SAFE=1` or when checksums cannot be judged entry by entry (those still buffer the whole output). Most of what is left is the archive's mapping, which the
  original reads through a buffer instead, and, for `-co`/`-cO`, the output of one large block.
  Up to v0.18.5-pre the `-cc` single container's reader also copied the whole archive into memory
  before decoding it: `t -t1` of a 4.2 GB archive had passed 4.4 GiB on a 64-bit build when it was
  stopped, and a 32-bit build stopped at once with `Out of memory!` on that archive. Since v0.18.6-pre it
  reads one record at a time: 528 MiB on a 64-bit build and 520 MiB on a 32-bit one, same archive.
- **Encode memory** is above the original's, by more as the input grows. Peak resident memory of `a`,
  64 MiB inputs, 2026-12-10, v0.18.4-pre / v0.18.5-pre (byte-identical archives), in MiB: random bytes
  `-co -t1` 3302 / 1567, `-cO -t1` 3301 / 1568, `-co` at the default thread count 1549 / 846; `-cn` of a
  64 MiB mixed file 134 / 71, of 512 MB 1030 / 519. On text and mixed files `-co`/`-cO` are roughly unchanged
  (650-870 MiB). On 2.7-8.5 GB disc images at the default thread count, `-cf`/`-cF`/`-cd`/`-cD`/`-co` took
  2.9-15 GB (`-cO` about 2.4 GB, `-cn`/`-cc` about 1.1 GB) against at most 1.06 GiB for the original
  (v0.18.3-pre and a pre-release v0.18.4 build).
  Most of that was the parallel writer holding the whole archive until the end. Since v0.18.7-pre the
  workers write their records as they produce them, as the original does: on a 4.6 GB DVD image at the
  default thread count, `a` (the check included) takes 576 MiB to 1.21 GiB on a 64-bit build with
  `-cf`/`-cF`/`-cd`/`-cD`/`-co`, against 4.5 to 8.0 GiB for v0.18.6-pre (2026-12-17). Up to v0.18.7-pre
  archives of several files in a parallel container were decoded per stream in memory by `t`/`x` and
  by the check. Since v0.18.8-pre each worker hands its output to the files as it decodes it, as the
  single-file paths do: `t` of six files at 8 threads, peak resident memory, v0.18.7 / v0.18.8 on a
  64-bit build, v0.18.8 on a 32-bit one, the original's 32-bit build: `-cd` 1.35 GiB 1.71 GiB / 389 /
  388 / 374 MiB (v0.18.7's 32-bit build: `Out of memory!`), `-co` 288 MiB 594 / 253 / 180 / 312 MiB. Since
  v0.18.9-pre `-cf`/`-cF` too: a worker hands its output over one data record (1 MiB) at a time, as
  the original's does, where it held its whole stream (64-bit, `-cf` 2.57 GiB -> 545 MiB, `-cF` 2.25
  GiB -> 546 MiB; the original 550 / 533 MiB). A parallel `-cn` of several files still copies each
  stream whole.
  Since v0.18.9-pre `-co`/`-cO` no longer zero the BWT bucket coder's bit area (sized to the rest of
  the pool, about three times the block) by hand, nor keep copies of each block the encoder never
  reads: `a -co` of a 100 MB XML file, 64-bit build, v0.18.8 / v0.18.9 / the original's 32-bit build,
  1022 MiB / 775 MiB / 445 MiB at 8 threads and 1.07 GiB / 789 MiB / 508 MiB at one (archives of the
  same size; at one thread byte-identical). What is left is mostly buffers the original keeps inside its one pool and this port keeps
  beside the pool's image, and, above one thread, the check that follows each stream as it is written.
- **Address-space limits** (`ulimit -v`). Up to v0.18.8-pre a limit too tight for a method could end
  the program with `terminate called ...` (a thread that could not start, an allocation failing in a
  worker) or a crash, and `t` could report a sound archive as `Archive corrupted` when the archive's
  mapping failed for lack of address space. Since v0.18.9-pre every method stops with `Out of memory!`
  (exit status 255) and leaves no archive -- the original stops with the same message but leaves a few
  bytes of stub -- and thread pools run with fewer threads when they cannot start all of them. On Linux (glibc) the per-thread heaps are capped at four and threads get 2 MiB
  stacks, so the same work fits in much less address space (`a -co` of 400 MB, 64-bit: 4.46 GiB -> 1.18
  GiB reserved; the original 556 MiB). The encoders of `-co`, `-cO` and `-cc` still need more than the
  original's under such a limit (`a -co` of 100 MB: 1 GB against 600 MB).
- **Console.** The banner's MHz field is a measured figure in the original, not the clock, and is not
  matched. On a mapped archive the footer's `IO-in` figure is the mapping call (0.00 s, an enormous
  rate) where the original times a read.
- **Unexercised.** Format constructs the original's encoder never emits (`0xd`/`0xe` sub-chunks, image
  predictor modes other than 2) are ported but unexercised.

## Usage

```
nz-re x -y archive.nz            # extract (-y: overwrite without asking)
nz-re l archive.nz               # list
nz-re t archive.nz               # test: decode and verify, write nothing
nz-re x -y -oout/ archive.nz     # into a directory; -sp strips paths; -x<glob> excludes
nz-re a archive.nz files...      # compress with the default compressor, -co (nz_optimum1)
nz-re a -cd -r archive.nz dir    # choose one of -cn -cf -cF -cd -cdp -cdP -cD -cDp -cDP -co -cO -cc; -r recurses
nz-re a -cO -m1.2g archive.nz f  # -m: memory budget (default 512m)
nz-re s -cc files...             # simulate: compress and report the size, write nothing
nz-re w32c archive files...      # self-extractor archive.exe: nz_w32c.sfx + the archive
```

Switches, messages, prompts and the exit status follow the original exactly (exit status is always 0,
as in the original); `nz-re help` lists the advanced options, and `*`, `?` and (since v0.17.0-pre)
`[...]` in names match as in the original. `w32c` reads the original's `nz_w32c.sfx` from the directory
of the `nz-re` binary. Since v0.18.0 the Windows zips carry it next to `nz-re.exe` (NanoZip 0.09a's file,
unchanged); with the bare binaries it has to be copied there from NanoZip 0.09a. Before v0.13.0-pre the binary was called
`nz_recon`. Environment variables, all optional:

| variable | effect |
|---|---|
| `NZ_SAFE=1` | on a damaged archive write only entries whose checksum verifies, skip the rest with the `Checksum mismatch` line, exit 2 (the original writes whatever it decoded) |
| `NZ_STRICT_EXIT=1` | distinct exit codes for damage and usage errors |
| `NZ_THREADS=n` | thread count: of the decoder (default `-t<n>`, else the logical CPU count) and of the pool that runs `a`'s worker streams (default the `Threads:` count, `-t<n>` capped at what the original's rule derives from the machine); it replaces that count for the pool, but never changes how many streams `a` writes, so never the archive |
| `NZ_TRACE_CONSTRUCTS=1` | print each format construct met, once (`[construct] k=v` on stderr) |
| `NZ_NO_SELFCHECK=1` | `a`/`w32c`: skip the whole-archive self-check |
| `NZ_TRACE_SELFCHECK=1` | `a`/`w32c`: one `[selfcheck]` line on stderr with the verdict, entries, bytes and time |
| `NZ_SELFCHECK_AFTER=1` | `a`/`w32c`: make the self-check after the compression, as before v0.18.0, also where it would run during it |
| `NZ_SELFCHECK_LIVE=1` | tests only: make the self-check of `-co`/`-cO`/`-cc` during the compression even at `-t1` |
| `NZ_SELFCHECK_FAULT=flip\|trunc\|name\|hdr` | tests only: damage the archive `a` writes (a byte, the last two bytes, a stored name, a `-pN` worker header) so the self-check can be shown to catch it |
| `NZ_TEST_Q56_ISOLATED=1` | tests only: `a`'s worker streams, run on several threads, do not inherit the dictionary table from the streams before them ([quirk 56](docs/ORIGINAL_QUIRKS.md)), so a test can show that its inputs depend on that inheritance |

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
```

Produces `bin/nz-re`; Release is the default build type since v0.15.0-pre (a build with no `-O` flag
ran 4-5× slower). Each release ships four static binaries (Linux and Windows, 64- and 32-bit) with
`SHA256SUMS.txt`, built as `g++ -std=c++17 -O2 -DNDEBUG -D_FILE_OFFSET_BITS=64 -Iinclude -static -pthread -o nz-re src/*.cpp` (and the mingw-w64 equivalents for Windows); `tools/release/build.sh <version> <nz_w32c.sfx>` builds all four
and the two Windows zips. `-D_FILE_OFFSET_BITS=64` is required: with a 32-bit `off_t` an archive over 2 GB cannot even be measured, so the code refuses to compile without it.

**Minimum Windows version: XP SP3 for the 32-bit `.exe`, Vista (NT 6.0) for the 64-bit one.** Since
v0.18.0 the 32-bit build declares subsystem 5.01 and is built with `NZ_XP_COMPAT`
(`src/nz_xp_compat.cpp`): mingw-w64's libstdc++ in the win32 thread model implements `std::thread`
and `std::condition_variable` on the `CONDITION_VARIABLE` functions and `GetThreadId`, which XP does
not have -- XP refused the earlier `.exe` outright ("not a valid Win32 application") -- so the build
supplies those five itself, using the real ones on Vista and later and, on XP, condition variables
made of per-waiter events. (Not the POSIX-threads mingw-w64 compiler: its emulated TLS runs
`thread_local` destructors over storage it has already released, measured in 1199 of 1200 cases, and
made about one `t` in 25 of a 4-stream `-cD` archive fail.) Checked on a real Windows XP SP3: the
release package reads back, all eight methods compress and extract identically, and the archives are
the same bytes the Vista-only build writes. The 64-bit `.exe` keeps subsystem 6.00. Both import only
`kernel32.dll` and `msvcrt.dll`. Linux builds have no such floor.

**macOS: theoretical support only, untested.** The code is meant to be portable C++17, but it has never
been compiled or run on macOS, no release ships a macOS binary, and nothing here claims that it works
there. Expect to have to adapt it: the release command's `-static` is not for macOS, and the memory and
CPU figures come from Linux's `/proc`. Every result in this file was measured on Linux or Windows.

The 32-bit Windows build is linked `--large-address-aware` (since v0.18.0), as the original's 32-bit
`nz.exe` is: on 64-bit Windows it gets 4 GB of address space instead of 2, which large `-m` settings
need (`a -cc -m1500m` ran out of memory before).

The 32-bit builds add `-m32 -msse2`, which compiles the SSE2 paths (audio predictor, `-cO` mixer): a 19 % shorter `-cO` decode on a 137 MB mixed tar, for a Pentium 4-class minimum (the original needed MMX).

## Tests

See [tests/README.md](tests/README.md). The regression set before every commit: `tests/native_only_v2.sh`,
`tests/multifile_v2.sh`, `tests/real_corpus_sweep.sh` and, for compression, `tests/encode/oracle.sh`
(the last two need the original binary at `../linux32/nz`, or `NZ_LEGACY_ORACLE` / `NZ_ORIG`), plus
the release-package hash check and the console matrices kept with the project's private tooling.

## How it was done

Ghidra (headless decompile), GDB tracing against the real `linux32/nz` (golden vectors, watchpoints,
per-stage dumps), differential decoding between codecs that share a front end, and diffs against the
community reference decoder where it exists (`encode_su/nzdec_v0`, incomplete). Encoder differences
were run down the same way, the same state dumped from both binaries and diffed. The tools,
workflow and every finding (addresses, formulas, table contents) are in the wiki's
[Reverse Engineering Notes](https://github.com/YadeWira/nanozip-re/wiki/Reverse-Engineering-Notes);
the source layout is in [Architecture](https://github.com/YadeWira/nanozip-re/wiki/Architecture).

## License

The reconstruction code in this repository is original work released under the **MIT License**.

NanoZip 0.09a binaries are not included and remain the property of their author. This project
contains no extracted binary data, no verbatim decompiled output, and no proprietary assets. The C++
code is an independent reimplementation derived from behavioral observation and dynamic tracing.
