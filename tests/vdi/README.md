# VDI tests

For help choosing an image, see [VirtualBox disks and snapshots](../../docs/vdi.md).

`make WITH_FUSE=1 test-vdi` runs the full group. It needs FUSE,
`qemu-img` and `qemu-io`. The default suite includes the generated chain
tests and runs the helper tests under `tools/unit`. See the
[test guide](../README.md) for running a single case or keeping its files.

## Where to look when a test fails

| Case | What the test checks |
| --- | --- |
| [`vdi/backend`](test_backend.py) | A child inherits data, changes it without touching the parent, and rejects invalid maps, cycles and a 33rd image. |
| [`vdi/parents`](test_parents.py) | Parent lookup finds the base above `Snapshots` and rejects missing, mismatched or duplicate UUIDs across both search directories. |
| [`vdi/matrix`](test_matrix.py) | Guest bytes match a raw model across block boundaries, explicit zeros, unallocated blocks, short parents, partial last blocks and per-block prefixes. |
| [`vdi/failures`](test_failures.py) | After a single read, write or sync failure during allocation, the image reopens with the previous guest bytes. Persistent failures prevent further writes through the session. |
| [`vdi/repair`](../fsck/test_containers.py) | Repairing inherited UFS damage changes only the child. The exported filesystem retains the expected files. |
| [`vdi/interop`](test_interop.py) | QEMU converts a standalone disk to dynamic VDI and back. The raw export must match every byte read through the native VDI code. |
| [`vdi/helper`](../tools/test_vdi_chain.py) | The discovery script reports UUIDs and chain roles, traces snapshots and handles duplicate identities, cycles and invalid inputs. |
| [`filesystem/io-failures`](../filesystem/test_io_failures.py) | The same write failures and session checks run against raw and VDI images. |
| [`fuse/native-vdi`](../fuse/test_native.py) | Clients share a real mount while another writer is excluded. Writes, truncation, directory replacement, links and attributes are checked through FUSE. |

The differencing tests generate their own chains with [`vdi()`](../support.py).
Only the standalone dynamic image goes through QEMU in `vdi/interop`. These
tests don't start VirtualBox or boot a guest.

After a failed allocation, compare the guest view with the original bytes.
The host file can grow even when the guest data is fully restored. Check
each parent separately for byte-for-byte identity. See
[write failure handling](../../docs/writes.md#what-happens-if-a-write-fails)
for the limits of recovery.
