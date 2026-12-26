# Reading a disk or CD image

Start with `nextufs info openstep.iso`. The `.iso` file for an OPENSTEP
installation CD can contain a NeXT disk label and UFS. A disc containing
only ISO 9660 won't work.

## Find a file

```sh
nextufs browse openstep.iso
nextufs browse openstep.iso /etc
nextufs browse openstep.iso /etc/hosts
nextufs browse --raw openstep.iso /etc/hosts > hosts
```

Plain `browse` always prints the root directory first. Look for the
`lookup` line to find the requested directory listing or a hex preview
of up to 256 bytes. Use `--raw` to extract a regular file. Check the exit
status before using the result. A read error can leave a partial file,
and the shell truncates an existing output file before it runs `nextufs`.

`browse` resolves absolute symlinks from the root of the image. This is
useful when a link points to a path such as `/private/etc`. If you follow
the same link through a [mount](mount.md), the host resolves an absolute
path from its own root.

## List a directory in a script

On the OPENSTEP 4.2 User CD, `/etc` points to `private/etc`. Plain `browse`
and `--raw` follow symbolic links. With `--json`, only links along the way
are followed. A link at the end of the path gets its own record.

```sh
nextufs browse --json openstep.iso /etc
nextufs browse --json openstep.iso /private/etc
```

The first returns one record for the symlink. The second returns a record
for the directory followed by its immediate children. The first record
always has the name `.`, even for a file. The list omits the directory's
own `.` and `..` entries.

Use `name` for display. Invalid UTF-8 bytes appear as replacement characters,
so two distinct names can look alike. This Python example prints the
original name bytes of each regular file and its size.

```python
import json
import stat
import subprocess

listing = subprocess.check_output(
    ["nextufs", "browse", "--json", "openstep.iso", "/private/etc"]
)
for entry in json.loads(listing)[1:]:
    if stat.S_ISREG(entry["mode"]):
        print(bytes.fromhex(entry["name_bytes_hex"]), entry["size"])
```

## Read the layout

`nextufs info --json` reports sizes and offsets in bytes. A labeled disk
can have `source_format` set to `raw`. That field describes the container
format (`raw`, `vdi` or `qcow2`). Check `used_disk_label` to see whether
`nextufs` found the filesystem through a NeXT label.

| Field | Meaning |
| --- | --- |
| `backing_bytes` | Length of the host file you opened, excluding any parents |
| `image_bytes` | Size of the disk the guest sees |
| `slice_base`, `slice_bytes` | Offset and length of the selected UFS partition in that disk |
| `superblock_base` | Offset of the primary superblock from the start of the disk |
| `filesystem_bytes` | Size recorded in the UFS superblock |
| `trailing_slice_slack` | Unused bytes between the end of UFS and the end of its partition |

For example, a 64 MiB disk made with `mkimg` starts partition `a` at byte
163840. Its primary superblock is at byte 172032. With `mkimg --raw` the
filesystem starts at zero and the superblock is at byte 8192. On a VDI or
QCOW2 disk these offsets refer to the virtual disk. Seeking to the same
offset in the container file won't locate the superblock.
