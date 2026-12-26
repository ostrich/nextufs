# Running the tests

Run `make test` from the top of the checkout. It builds `nextufs` and the
helpers it needs, then runs the default cases on generated images. This
covers the build, C API, CLI, file operations, resize, checker, VDI and
Python tools. It needs no VM, OS image or working mount.

To build and test without libfuse3, use `make WITH_FUSE=0 test`. That's
the default build on macOS. Repeat the same `WITH_FUSE` value on later
Make commands. Builds use separate directories for each mode, and
`./nextufs` points to the last one selected.

## Choose a suite

| Command | What it runs | Additional requirements |
| --- | --- | --- |
| `make test-list` | List the generated cases without running them | Python 3 |
| `make test-fsck` | [Check and repair tests](fsck/README.md) including the corruption corpus | Run `make test-tools` first |
| `make test-stress` | Seeded offline operations and batch runs | None |
| `make test-qcow2` | [QCOW2](qcow2/README.md) reads, writes, copy-on-write, repair and failure tests | QEMU tools |
| `make test-vdi` | [VDI](vdi/README.md) chains, repairs, interoperability, failures and mounted writes | QEMU tools and FUSE |
| `make test-fuse` | Real mounts, permissions, concurrent clients, readback and stress | QEMU tools and FUSE |
| `make test-all` | All generated cases, including stress and mounts | QEMU tools and FUSE |

QEMU cases need both `qemu-img` and `qemu-io`. FUSE cases need
`WITH_FUSE=1` and either `fusermount3` with access to `/dev/fuse` on Linux
or macFUSE with FSKit and `umount` on macOS. See [mount setup](../docs/mount.md).
The runner checks these requirements before starting the selected cases.
Without QEMU, one optional comparison inside the default Python unit tests
can be skipped.

## Reproduce one failure

Build the helpers once. Then pass case names, groups or quoted shell
patterns to [the runner](run.py). Overlapping selections run each case once.

```sh
make test-tools
python3 -B tests/run.py --list fsck
python3 -B tests/run.py --keep fsck/corpus/dup-block
python3 -B tests/run.py 'filesystem/*' cli/browse
```

Those runner commands assume the FUSE build. For the offline build,
select both the command and its matching helpers explicitly.

```sh
make WITH_FUSE=0 test-tools
python3 -B tests/run.py --nextufs build/bin/fuse-0/nextufs \
    --bin-dir build/tests/fuse-0 --keep filesystem/truncate
```

A failed run prints the path to `.scratch/tests/run-*/`. Start with
`results.json` for per-case exit codes and elapsed times, then open the
case's `output.log` for the command and combined output. For example,
`fsck/corpus/dup-block` writes under `fsck-corpus-dup-block/`. Mount tests
also record `mount.log` when using the Python mount helper.

Each case gets a private directory and `TMPDIR`. The runner removes
successful cases unless you use `--keep` or `make test TEST_ARGS=--keep`.
`--work-root` changes the parent directory. `--timeout` sets the outer
time limit in seconds per case (default 1800). Some commands have shorter
limits of their own. Counts in the summary refer to cases. Look in the log
for the individual assertions and Python unit tests.

## Test an installed OPENSTEP system

```sh
make test-image TEST_IMAGE=/path/to/openstep.img
```

This target expects a labeled OPENSTEP system disk. The read test looks
for `/etc` as a symlink to `private/etc`, checks the start of `/etc/passwd`
and reads through indirect blocks in `/mach_kernel`. The stress test
copies the disk into its work directory and writes under `/private/tmp`
on that copy. Use a standalone file since the copy won't include parents
of a snapshot chain.

To run only the read test after `make test-tools` with FUSE enabled, use
`python3 -B tests/run.py image/read --image /path/to/openstep.img`.

## Sanitizers and coverage

```sh
make WITH_FUSE=1 test-sanitize
make WITH_FUSE=0 test-sanitize TEST_ARGS=default
make test-sanitize TEST_ARGS='cli filesystem'
```

`test-sanitize` builds the command and C helpers with AddressSanitizer
and UndefinedBehaviorSanitizer. By default it selects all generated cases.
`WITH_FUSE=0` removes mount cases but still selects QEMU tests unless
you specify a group such as `default`.

The builds, logs and retained images live under `.scratch/instrumentation/`.
Expect a deliberate overflow in `sanitizer-gate.log`. The harness checks
that UBSan stops the faulty program and that the command runner detects
the failure. Sanitized extraction still compares every byte but omits
the normal address-space limit because of ASan's shadow mapping.

For the narrower `test-qcow2-sanitize` and `test-qcow2-coverage` targets,
see [instrumenting the QCOW2 probe](qcow2/README.md#instrument-the-probe).
