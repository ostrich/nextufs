# QCOW2 tests

`make test-qcow2` requires `qemu-img` and `qemu-io` and works with
`WITH_FUSE=0`. The tests use QEMU to create fixtures, check container
metadata and export guest bytes for comparison. For supported image
features and backing chains, see [the QCOW2 guide](../../docs/qcow2.md).

## What each case checks

| Case | Checks |
| --- | --- |
| [`qcow2/reads`](test_reads.py) | Reads across versions and cluster sizes, virtual and host lengths, raw and QCOW2 parents, and operation with QEMU absent from `PATH`. |
| [`qcow2/writes`](test_writes.py) | Writes to raw and labeled disks in overlays, unchanged parents and readback after conversion. A 9 MiB write with 512-byte clusters forces the refcount table to move. |
| [`qcow2/matrix`](test_matrix.py) | Both versions at every power-of-two cluster size from 512 bytes to 2 MiB. Partial and overlapping writes, holes, L2 boundaries, end-of-disk access and persistence after close. |
| [`qcow2/cow`](test_cow.py) | Shared L2 tables and data clusters, zero clusters, preallocation and mixed backing chains. Changing one mapping must preserve its aliases. |
| [`qcow2/failures`](test_failures.py) | Malformed headers, mappings and refcounts, unsupported features, parent lookup, cycles, depth limits, failed I/O and the v3 dirty flag. Unknown extensions must survive writes. |
| [`qcow2/repair`](../fsck/test_containers.py) | Repair of inherited damage in an overlay. QEMU checks and exports the result. The [UFS reader](../fsck/model.py) checks the recovered files, and the base must be unchanged. |

The [matrix](test_matrix.py) compares both a native read and QEMU's raw
export with expected bytes held in memory. For large sparse disks it
compares windows around the L2 boundary. When debugging an allocation
error, keep the fixture and check both the container and the exported
bytes. A valid refcount table alone can't tell you whether a write changed
the right cluster.

Two mounted cases live in `make test-fuse`.
[`fuse/native-qcow2`](../fuse/test_native.py) exercises concurrent clients
and file operations on one mount. [`fuse/qcow2`](../stress/test_stress.py)
runs a seeded sequence of 120 operations, then checks UFS and QCOW2.
The [chain helper tests](../tools/test_qcow2_chain.py) run under `tools/unit`
in `make test`.

## Instrument the probe

```sh
make test-qcow2-sanitize
make test-qcow2-coverage
```

These targets replace the [byte I/O probe](backend_probe.c) for one run.
The CLI and checker keep using the ordinary build.

- The sanitizer target instruments the probe and `src/core/*.c` with
  ASan and UBSan. To instrument the CLI and checker too, run
  `make test-sanitize TEST_ARGS=qcow2`.
- The coverage target uses GCC and gcov to measure
  [`src/core/qcow2.c`](../../src/core/qcow2.c) as called by the probe.
  Open `coverage.txt` and the annotated `.gcov` file in the printed
  `.scratch/instrumentation/coverage-*/` directory.

To substitute your own probe, build the other helpers with `make test-tools`
and pass `--probe /path/to/probe` to [the runner](../README.md#reproduce-one-failure).

## Limits of the failure tests

[Injected errors](io_faults.c) cover allocating writes to an empty v3
image and selected repair failures. They don't simulate power loss or
exercise every failure during shared-L2 updates, refcount table relocation
or v2 writes. The probe checks persistence after close, but close can't
report a failed flush to its caller. Use an explicit sync and check its
result when testing write errors.
