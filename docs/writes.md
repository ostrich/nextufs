# Editing and repairing images

Shut down the VM and unmount the image before editing it. Keep the
original intact. For a standalone disk, make a copy under a new name.

```sh
cp disk.img work.img
nextufs info work.img
nextufs fsck -n work.img
```

For [VirtualBox snapshots](vdi.md) or [QCOW2 overlays](qcow2.md), make
sure your working copy includes the data inherited from earlier images.
Copying an overlay alone leaves it dependent on its parents.

## Check and repair UFS

Use `nextufs fsck -n` for diagnosis. It opens the image read-only and
declines all repairs. Status 8 can mean the checker found damage or that
it couldn't complete the check. Read the output before deciding to repair.

If the image is damaged, [extract](browse.md) any files you can't afford
to lose first. Repairs can discard damaged files and reconnect others by
inode number under `/lost+found`.

```sh
nextufs fsck work.img
nextufs fsck -n work.img
nextufs browse work.img /lost+found
```

The first command asks about repairs. Use `fsck -y` on the copy if you're
prepared to accept every proposed change. If the checker prints
`Run fsck again to clean.`, run another writable pass even if it returned
zero. A read-only check can confirm the repairs but can't clear the dirty
flag. Finish with `fsck -n` and check the files you care about.

If the primary superblock is damaged, look for the list of backup
locations that `mkimg` printed when it formatted the disk. If the list
for this filesystem includes sector 16, try
`nextufs fsck -n -b 16 work.img`. The number counts 1 KiB units from the
start of UFS, even on a labeled disk. A writable run with `-b` can replace
the primary superblock with the selected copy.

## Add a file without mounting

`mkfile --from-file` takes the destination inside the image first and the
host file last. The destination must be new. It copies bytes, so set the
mode separately for an executable.

```sh
nextufs mkfile --mkdir work.img /tools
nextufs mkfile --from-file work.img /tools/demo ./demo
nextufs mkfile --chmod work.img /tools/demo 0755
nextufs browse --raw work.img /tools/demo > demo.readback
cmp ./demo demo.readback
nextufs fsck -n work.img
```

For short text, pass a string directly. `mkfile` doesn't add a newline.
By default it acts as the superuser inside the image. Here the first two
commands create a file and give it to user 501. The last appends to it
as that user.

```sh
nextufs mkfile work.img /note "hello"
nextufs mkfile --chown work.img /note 501 20
nextufs mkfile --policy user --uid 501 --gid 20 --append work.img /note '!'
```

Put the policy and IDs before the operation. Omitted IDs default to
zero. New files inherit their parent directory's group. Non-root users
can't allocate from the filesystem's reserved space. A file can grow to
2 GiB minus one byte, including holes.

`--overwrite` and `--append` require an existing regular file. All hard
links to the file see the update. To replace just one entry, create a
new file under a spare name and use `--rename` to move it into place.

## Create a disk

`nextufs mkimg --label Work work.img 64M` creates a 64 MiB NeXT disk
with one UFS partition. It reserves the first 160 KiB for the label and
boot area. The new filesystem contains only the root directory and
`lost+found`. You'll still need an operating system and boot loader to
boot from it.

With this size you may see `32 sector(s) in last cylinder unallocated`.
The partition ends partway through the last cylinder. You can confirm
with `nextufs info work.img` that the filesystem fills the partition.
Save the list of backup superblocks that `mkimg` prints in case you
need [an alternate superblock](#check-and-repair-ufs) later.

Use `--dry-run` to check the layout before creating a file. The formatter
refuses to overwrite an existing path unless you pass `--force-overwrite`.
That option truncates the file, even if it contains a VM disk. Naming
the target `.vdi` or `.qcow2` doesn't select a container format.

## Grow a disk

```sh
nextufs resize grow work.img 512M
nextufs info work.img
nextufs fsck -n work.img
```

`512M` is the new total file length, including any disk label. It must
exceed the current file length, even if UFS uses only part of the disk.
Bare numbers count 1 KiB sectors. Both `mkimg` and `resize grow` stop at
4,294,836,224 bytes (4 GiB minus 128 KiB) by default. Use `--force-size`
only if you can forgo NEXTSTEP and OPENSTEP compatibility.

If growth fails, check the [layout](browse.md#read-the-layout).

- A raw filesystem must start at byte zero. A labeled disk must have one
  `4.3BSD` root partition that runs to the end of the file. The label
  copies must agree on the partition boundaries and fit the new size.
- The new partition length must be a multiple of the fragment size.
  A partial final cylinder group is fine if there's room for its metadata.
  If the target ends before that metadata, choose a larger size.
- VDI and QCOW2 containers can't be grown in place. Shrinking is unsupported.

## What happens if a write fails?

Readers take shared advisory locks. A writer takes an exclusive lock on
the image you name and shared locks on its parents. If the exclusive
lock is busy, a write request fails immediately. The checker can fall
back to read-only access and will print `NO WRITE`. Other software may
ignore these locks.

When you open a clean filesystem for editing, `nextufs` marks it dirty
and syncs that change before the first write. A successful close restores
the clean flag. An already unclean filesystem stays unclean until a
writable check.

| Operation | What can remain after an error |
| --- | --- |
| `mkfile` or a write through FUSE | The writer tries to undo the failed operation. Earlier successful operations remain. A single host command such as `cp` can issue many writes. |
| `resize grow` | The writer tries to restore the old length, labels and metadata. It may already have moved data to make room for a larger cylinder summary. Those moves can survive a failed resize. |
| `fsck` | Repairs take effect as the checker writes them. Check the copy again before using it. |
| `mkimg` | Formatting can leave an incomplete file. `--force-overwrite` truncates the old file and can't restore it. |

File changes use an anonymous temporary file to save the bytes about to be
overwritten. Allow temporary space for data and repeated metadata writes.
On error, the writer replays these records in reverse order and syncs the
image. Restoring guest bytes can still leave a larger VDI or QCOW2 file.

The undo file disappears when the process exits. After a crash or power
loss, or if rollback itself fails, stop writing and unmount the image.
Preserve a copy, check the VM container if applicable, then run
`nextufs fsck -n` on the copy. An interrupted rename can leave missing or
extra names. An interrupted allocation or truncation can leave block maps
out of sync with the files that use them.

### C callers

Zero-initialize [`nextufs_write_ctx`](../include/nextufs_mutate.h) before
setting the policy and credentials. Leaving `session` null gives each call
its own open and close. A writable FUSE mount keeps one
`nextufs_write_session` until unmount and serializes callbacks. Other
callers sharing a session must serialize operations themselves.

Replacing the file at the session's path makes subsequent changes fail
with `ESTALE`. If undo or its sync fails, the call returns `-EUCLEAN`
on Linux or `-ENOTRECOVERABLE` on macOS and the session refuses further
writes. Check the return value of `nextufs_write_session_close()` for
a final sync error.
