# QCOW2 disks and backing files

`nextufs` reads and writes QCOW2 v2 and v3 images without QEMU. Shut down
the VM, then pass the file that contains the current changes to `nextufs`.
In a chain, that's the last overlay, also called the head.

```sh
nextufs info vm/current.qcow2
nextufs browse vm/current.qcow2 /etc
nextufs fsck -n vm/current.qcow2
```

## Check the chain

The Python helper in the source tree reads headers without changing the
images. Use `scan` to see branches under a directory and `trace` to follow
one overlay back to its base.

```sh
tools/qcow2_chain.py scan vm
tools/qcow2_chain.py trace vm/current.qcow2
tools/qcow2_chain.py trace --json vm/current.qcow2
```

`trace` prints the base first and the selected image last. A parent can be
outside the scanned directory. A file shown as a head may have children
elsewhere, so confirm which branch the VM uses before writing.

The JSON report contains `images`, `errors`, `scope` and `validation`.
`physical_size` is the host file length in bytes, including holes.
`virtual_size` is the disk size seen by the guest. Missing parents, cycles,
malformed headers and chains longer than 32 files give exit status 1 and a
partial report. Check `nextufs_header_issues` even on success. The helper
can flag unsupported features but can't detect compressed clusters or
validate mapping tables, reference counts or UFS.

## Make a working copy

Writes go to the file you name. Backing files are opened read-only. A
copy of the head still depends on those files. Relative backing paths
resolve from each child's directory, so moving an overlay can break the
chain or select a different parent.

If you have QEMU, you can flatten the chain to a new, independent disk
image before [repair or growth](writes.md). Choose an unused output path.

```sh
qemu-img convert -f qcow2 -O raw vm/current.qcow2 copy.img
nextufs info copy.img
nextufs fsck -n copy.img
```

The copy retains any NeXT disk label. You can use `resize grow` on a
supported raw or labeled copy. It can't grow a QCOW2 file directly.

## Format limits

- Backing files may be raw or QCOW2. `nextufs` uses the declared backing
  format when present and otherwise inspects the file. The 32-file limit
  includes the base.
- Both versions need standard L2 entries, 16-bit reference counts and
  clusters from 512 bytes to 2 MiB. Sparse images, preallocation and zero
  clusters are supported.
- `nextufs` rejects compressed clusters, encryption, internal snapshots,
  extended L2 entries, external data files and persistent bitmaps. All v3
  feature bitmaps must be zero. This excludes lazy refcounts and images
  marked dirty or corrupt.
- L1 tables may occupy up to 32 MiB and refcount tables up to 8 MiB. The
  host file may span at most 16,777,216 clusters. New allocations append
  to the file. Deleting a guest file won't compact the container.

After an interrupted write, check the container with a QCOW2 tool such as
`qemu-img check vm/current.qcow2` before checking the guest filesystem.
Version 3 has a dirty flag for outstanding writes. Version 2 has no such
flag. `nextufs fsck` can repair UFS only.
