# Testing `nextufs fsck`

For help repairing a real disk, see [Check and repair UFS](../../docs/writes.md#check-and-repair-ufs).
The commands here work on generated images.

```sh
make test-tools
make test-fsck
```

Build the helpers first on a fresh checkout. The failure tests use the
`qcow2-fault` executable even when the image is raw. To isolate one repair
and keep its files, use the [test runner](../README.md#reproduce-one-failure).

```sh
python3 -B tests/run.py --keep fsck/corpus/unreferenced-dir
```

That example uses the FUSE build's helper directory. In an offline build,
add `--bin-dir build/tests/fuse-0`. Neither build needs to mount anything.

## What a repair must preserve

Each [case description](cases/) names a test. In `unreferenced-dir`, for
example, the generator clears the root entry for `/dir` but leaves the
directory and its contents allocated. The repair must reconnect the
original directory under `/lost+found/#<inode>` with `file` still inside.

[The corpus test](test_corpus.py) starts with a clean seed, damages a
copy and checks the following sequence.

1. `fsck -n` returns 8 and leaves every byte unchanged.
2. `fsck -y` returns 0 and a fresh `fsck -n` succeeds.
3. [An independent Python reader](model.py) walks the repaired image.
   It checks directory entries, parent links, link counts, block ownership,
   allocation maps and sector counts. The `.before.json` and `.after.json`
   files describe the original and repaired trees.
4. [The preservation checks](fixtures.py) compare inode identities, metadata
   and content hashes. `LOSS` lists files that the repair is expected to
   remove. `RELOCATE` lists entries expected in `lost+found`.
5. A further writable pass can clear the dirty flag. Once it has run,
   repeating the repair must leave the image byte-for-byte unchanged.

To add a case, implement it in [the generator](tools/corrupt_raw_case.c)
and add `cases/<name>.txt` with the same name. The runner discovers the
file automatically. Check what survives the repair before adding any
case-specific exceptions to `fixtures.py`. Run the new case with
`--keep`, inspect the two snapshots, then run the full corpus with
`python3 -B tests/run.py fsck/corpus`.

## Other cases

- [`fsck/images`](test_images.sh) checks raw and labeled disks, larger
  fragments, CD sector sizes and [filename handling](test_names.py).
- [`fsck/matrix`](test_matrix.py) includes orphan trees, a full
  `lost+found`, allocation errors outside cylinder group zero and the
  difference between a clean preen skip and a dirty image needing repair.
- [`fsck/failures`](test_failures.py) injects write and sync errors and
  checks recovery on the next invocation.
- [`fsck/lab`](test_lab.py) verifies that the tests catch lost or altered
  files and that a missing, crashing or ineffective checker fails comparison.
- [`vdi/repair` and `qcow2/repair`](test_containers.py) belong to the
  container suites. They damage the base, repair the child, check the
  exported UFS tree and require the parent to remain identical.

## Compare a second checker

The optional lab accepts `-n`, `-y` or `-p`. Run `make test-tools` first.
The scripts use `./nextufs` and `build/tests/fuse-1/corrupt` by default.
For an offline build, set `export CORRUPT="$PWD/build/tests/fuse-0/corrupt"`.
Use `NEXTUFS` to select a different build of this command.

```sh
tests/fsck/lab/run_case.sh shipped -n bad-block-count
```

This returns the checker's actual status, normally 8 for this example.
The seed, damaged images, working copy and output are kept under
`.scratch/fsck-lab/run-*/`. For a known directory, set `FSCK_LAB_DIR`
to a fresh path. Reusing it regenerates the fixtures.

For a comparison, point `FSCK_REFERENCE_BIN` at an executable that
accepts the mode and image path directly, with no `fsck` subcommand.

```sh
export FSCK_REFERENCE_BIN=/path/to/reference-fsck
tests/fsck/lab/compare_case.sh -y bad-block-count
tests/fsck/lab/compare_all_cases.sh -n
```

Each comparison creates a `compare-*/` directory under `FSCK_LAB_DIR`
or `.scratch/fsck-lab/`. It records executable paths and hashes in
`provenance.json`. Each case has its own images, logs and JSON reports.
The comparison checks exit status and diagnostics after replacing the
image paths. For successful repairs it also compares filesystem snapshots,
omitting access and modification times from the comparison between builds.
Preen comparisons mark both copies dirty and reject skipped checks.
The all-case script reports all differences before exiting.
