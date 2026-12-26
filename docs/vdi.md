# VirtualBox disks and snapshots

`nextufs` opens dynamic and differencing VDI 1.1 images directly. Fixed-size
VDIs are unsupported. For a standalone dynamic disk, pass the `.vdi` file to
`info`, `browse`, `mount`, `fsck` or `mkfile`.

## Find the current disk

With snapshots, the base disk alone shows an older filesystem. Shut down
the VM and find the image attached to the state you want in VirtualBox.
The read-only helper in the source tree can show how the files fit together.

```sh
tools/vdi_chain.py scan vm
tools/vdi_chain.py trace vm/Snapshots/current.vdi
nextufs info vm/Snapshots/current.vdi
```

Substitute the actual snapshot filename for `current.vdi`. The scan lists
each base and its descendants. A **head** has no children in the scan.
There can be several heads after a branch, and the helper doesn't know
which one the VM uses. An **orphan** has a parent UUID the scan couldn't
match.

`trace` prints the ancestors it found, oldest first, ending with the
selected file. If the first entry still has a parent UUID, part of the
chain is missing. Both commands accept `--json`. For a directory without
a top-level VDI or a `Snapshots` subdirectory, use `scan --force`.

## If the scan works but the image won't open

The helper searches recursively. When opening an image, `nextufs` looks
for each parent by UUID in the child's directory and the directory
immediately above it. If you're already inside `Snapshots`, use
`nextufs info "$PWD/current.vdi"`. A bare filename leaves no parent
directory in the path to search.

- Keep parent filenames visible and use a lowercase `.vdi` suffix.
- Keep backups outside both search directories. If two different files match
  the requested UUID, `nextufs` refuses to choose between them.
- Check for cycles and count the files from the base through the head.
  The limit is 32, including both ends.

The helper reads headers only. `nextufs info` also opens the backing files,
checks the VDI block maps and looks for UFS.

## Before writing

Copy the entire chain into a separate directory, preserving its layout.
A differencing image alone is an incomplete backup. Open the copied head
and verify that it resolves before [making changes](writes.md).

Reads inherit unallocated blocks from parents. Writes go to the file you
named. A write to an inherited block first copies the block into that file.
Parents stay read-only, but `nextufs` can't tell whether the file you chose
is itself a parent of other snapshots. Never edit a shared base in place.
