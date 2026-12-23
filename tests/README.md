# Tests

Everything here measures the native decoder against the original `nz` 0.09a (`../linux32/nz`,
the oracle: it compresses the fixtures and its own extraction is the reference output). There is
no bridge of any kind; the environment variables about bridges that older scripts export are
ignored by the binary.

## Regression suites (run before every commit)

| script | what it checks |
|---|---|
| `native_only_v2.sh` | 12 synthetic fixtures × 8 codecs, byte-diffed against the original; includes a hand-built BWT-with-entropy-layer case. Headline: 96/96. |
| `multifile_v2.sh` | Multi-file archives: whole-tree compare (contents, mode, mtime) over 12 compressor selectors × 9 shapes, metadata switches (`-nt -np -nm -hn -hc -hC`), 72 `l` listings. Pins the metadata record layout. 144 + 72. |
| `encode/oracle.sh` | The encode oracle: 129 `a` invocations (`-cn` single and `-pN`, `-cf`/`-cF`, `-cd`, `-cD`; file order, `-r`, `-x`, unreadable files, every checksum kind, boundaries, audio, images, text shapes) run through the original under `-t1` and through `nz-re`; archives byte-compared, each read by the other binary, consoles compared. Headline: 132/135 (the three left are the two codecs not yet ported and the one `-co` shape whose text transform is not written yet). |
| `encode/multifile_sizes.sh` | Five multi-file shapes whose files span blocks (two 3 MB files and others) × 8 codecs: byte-identical to the original's `a` and read back by it. 40/40. |
| `encode/parallel_readback.sh` | Above the automatic split: `a -t4` of 20 MB × 8 codecs, and `-t1 -p3`/`-p16` for `-co`/`-cO`/`-cc`, read back and extracted by the original, with its compressor count; the original's own `-cc -p12`/`-p16` read at `-t1`. 16/16. |
| `encode/large_window.sh` | `a -cd` on both sides of the 128 MB window, where the original's match finder gets its second table: archive and memory line against the original. 2/2. |
| `encode/stored_lz_block.sh` | A `-co` input the LZ engine cannot shrink (two corpus files): the stored LZ block written byte-identical to the original's, each binary reading the other's; `-cO` and `-cc` on the same input. Refuses to count the `-co` case if the original stops storing a block there. 3/3. |
| `encode/selfcheck.sh` | The whole-archive self-check after `a`: silent and changing nothing across 8 codecs × 6 shapes and `w32c`; every injected fault (`NZ_SELFCHECK_FAULT`) first shown to break the archive with the check off, then caught with it on (no file left, exit 0, 1 under `NZ_STRICT_EXIT`); a failed replace leaves the old archive byte-identical. No original needed. 86/86. |
| `encode/parallel_determinism.sh` | The worker streams compressed on several threads write the one-thread archive: `-p4 -t4` = `-p4 -t1` on a folder with empty, one-byte and unreadable files; the automatic split = the same with a pool of one (`NZ_THREADS=1`); two more runs and runs under `MALLOC_PERTURB_=85` / `MALLOC_ARENA_MAX=1`; the self-check; quirk 56 with the text in each of three streams or all, `-p3 -t3` = `-p3 -t1` = the original's `-p3 -t1`, after `NZ_TEST_Q56_ISOLATED=1` has shown that at least one input per codec depends on the inheritance. 103/103. About seven minutes. |
| constructs (`NZ_TRACE_CONSTRUCTS=1`) | Each distinct format construct the decoder meets, once per process: sub-chunk kinds, image modes, text-transform bits, block kinds, container shape (single/parallel, streams, one/many files), store reassembly, the winning lzpf dictionary candidate, and BWT rank prefixes of 20 bits or more. The verification package exercises 68 of them. |
| `parity/` | The console and damaged-archive harnesses that back the parity numbers in the README, with a fixture builder (`parity/make_fixtures.sh`) that makes its archives with the original instead of shipping them: `parity/matrix.sh`, `matrix2.sh`, `matrix3.sh` (+ `matrix3_diff.sh`), `parity/pty_prompt.py` for the overwrite prompt through a real pty, `parity/pty_prompt_parallel.py` for the same question during a `-p1`/`-p4` extraction (7 methods x 3 answers, 42 cases), `parity/option_matrix.py` for switch values at and past their limits (149 cases), `parity/stored_names.sh` for the name `a` stores for each way of typing a path (36 cases with wine and both Windows binaries, 26 without), `parity/corrupt_compare_all.sh` and `parity/corrupt_compare_parallel.sh` for damaged single- and multi-stream containers, and `parity/compare.sh`, which diffs a matrix run after normalising the differences that are inherent (the platform word in the banner, the host line, timings and the progress figures they drive). |
| `windows_original.sh` | Archives made by the **Windows** original (run through `wine`): all eight codecs extracted and listed against the Linux original's own output, which is what settles the attribute records it stores instead of POSIX modes; plus our Windows build's console against the Windows original's. 24 checks. |
| `parity/windows_vm_check.ps1` | The same comparison run ON Windows, where the attribute restore is visible: eight codecs archived with the Windows original, extracted by it and by both of our builds, contents/sizes/**attributes** and the `l`/`t` console compared. |
| `sweep_dirs.sh` | Directory trees: deep paths, empty files, UTF-8 and space names, symlinks (file/dir/absolute), an unreadable file, setuid/sticky modes, extreme timestamps; every codec plus `-fo`, compared against the original's own extraction (contents, mode, mtime, links). 16/16. |
| `lzpf_ring_laps.sh` | `-cf`/`-cF` archives whose window ring wraps more than once, made by the original from a folder of many real files (`NZ_LAPS_DIR`) at budgets from `-m1m` to `-m256m` (windows from 64 KB to the whole input, most of them wrapping several times), single and `-p2`/`-p8`: ours tests clean and extracts every file. Pins the ring's first-wrap-only zeroing (FUN_080b6bb0); v0.17.4-pre gave 15/30. Skipped without the original or the folder. 30/30. |
| `env_switches.sh` | `NZ_SAFE`, `NZ_STRICT_EXIT`, `NZ_THREADS`: exit codes and trees on a damaged and an intact parallel archive. 8/8. |
| `sfx_exe.sh` | Self-extracting archives: the original's `w32c` builds one `.exe` per codec (PE stub + archive), and `l`/`t`/`x` are compared against it. 8/8 byte-exact. |
| `real_corpus_sweep.sh` | Real-world files: every file in `$NZ_REAL_CORPUS` compressed by the original under all 8 codecs and decoded by both. Resumable (`NZ_RESULTS_TSV`), shardable (`NZ_SHARD=i/N`), directory fixtures (`NZ_DIR_MODE=1`), per-call `NZ_TIMEOUT`. Collects `[construct]` lines (see below). |
| `stress_matrix.sh` | 5 consecutive runs × 8 codecs over single/multi/multi-block shapes: a non-determinism tripwire. |
| `smoke_suite.sh` | CLI basics (no args, unknown command/switch), file errors, extraction metadata smoke. |
| `coverage_matrix.sh` | `l`/`t`/`x` matrix over a corpus built by the original. |
| `big_record.sh` | A record of 256 MB or more, both sides of the boundary, five codecs. Needs the original to build the fixture and about 1.2 GB of scratch, so it is opt-in. 10/10. |
| `huge_archive.sh` | Archives this reader cannot hold: past `size_t` on a 32-bit build, past a 32-bit address space, and 4.3 GB of zeros against the header walk's record budget. Sparse fixtures, so the disk cost is nil; `BIN32=<a 32-bit build>` adds the two 32-bit cases. 3/3. |
| `test_lzpf_arith.cpp`, `test_optimum_lz.cpp`, `test_optimum2_lz.cpp` | Unit tests against GDB-captured golden vectors (lzpf bit reader/Huffman/LZ77, `-co` and `-cO` engines). |

`~/.cache/nzre_tools/release_verify_pkg/check.sh <binary>` (47 archives, 95 hashes) is the release gate;
`~/.cache/nzre_tools/cli_parity/` holds the console-parity matrices (`matrix.sh`, `matrix2.sh`,
`matrix3.sh`, `pty_prompt.py`) and `corrupt_compare_all.sh` (damaged-archive parity, 48 cases).

## The wide sweep

```bash
tests/corpus_select.sh /tmp/nzre_corpus            # ~3000 stratified files from the sample collection
tests/sweep_run.sh /tmp/nzre_corpus 8 /tmp/nzre_sweep/results.tsv   # 8 background shards, resumable
tests/sweep_report.py /tmp/nzre_sweep/results.tsv /tmp/nzre_corpus/MANIFEST.tsv
```

Do not rebuild `bin/nz-re` while shards run (it invents failures). To rerun only the failures
after a fix: `grep -v FAIL results.tsv > r && mv r results.tsv`, then `sweep_run.sh` again.

`NZ_TRACE_CONSTRUCTS=1` makes the decoder print one `[construct] key=value` line per distinct
format construct it meets (sub-chunk kinds, image-model modes, text-transform bits, block kinds,
mid-stream checksum records); the sweep aggregates them into a "constructs observed" table so a
release can say what was exercised. `tests/gen_image_variants.py <dir>` writes BMP/PGM/PPM/PBM/TGA/
TIFF variants that trigger the image detectors.

## Speed and debug builds

`tests/bench_vs_original.sh` builds a ~140 MB mixed tar from a sample collection, has the original
compress it in the six codecs and times `t` for both binaries (the numbers on the wiki's Performance
page). `tests/debug_build_check.sh` syntax-checks the trace/dump switches, which compile in only with
`-DNZOPT_DEBUG` (the `-cO` model-write watch with `-DNZO2_WATCH`) and are off in every normal build.

## RE helpers

`legacy_optimum_trace_path.sh`, `legacy_optimum_path_matrix.py`, `legacy_stream_dump.py`,
`legacy_optimum_raw_wrapper.sh`, `legacy_optimum_bwt_tail_primary.sh`: tracing and record dumps
of the original, used while porting; not assertions.
