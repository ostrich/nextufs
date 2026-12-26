# Mounting an image

Stop the VM first. Use an empty directory as the mount point and leave
the image and its backing files in place until you unmount it. For a
single file, [`browse --raw`](browse.md) works without FUSE.

## Linux

Install the libfuse3 development files and `pkg-config`. To mount as a
regular user you'll need access to `/dev/fuse` and the `fusermount3`
utility. Run these commands from the source tree.

```sh
make
mkdir mnt
./nextufs mount disk.img mnt
ls mnt
fusermount3 -u mnt
```

## macOS

Install [macFUSE](https://github.com/macfuse/macfuse/wiki/Getting-Started)
with libfuse3 and make sure `pkg-config --modversion fuse3` prints a
version. The default macOS build omits mounting. Pass `WITH_FUSE=1` to
`make` and to `make install` if you install it.

On macOS 26, enable the macFUSE extensions in **System Settings → General
→ Login Items & Extensions → File System Extensions**. Select the
[FSKit backend](https://github.com/macfuse/macfuse/wiki/FUSE-Backends)
with `backend=fskit` to mount without a kernel extension.

```sh
make WITH_FUSE=1
mkdir mnt
./nextufs mount disk.img mnt -o ro,backend=fskit
ls mnt
umount mnt
```

If the volume is busy, close files and Finder windows and leave the
mounted directory in any open shells. You can also use
`diskutil unmount "$PWD/mnt"`.

### FSKit restrictions

You can read files with multiple hard links. On writable FSKit mounts,
`nextufs` refuses to create hard links or change files with multiple
links. It also refuses to unlink an open file or rename anything over
an existing destination. Editors that save by renaming a temporary file
over the original can fail for this reason.

In tests on macOS, FSKit also refused FIFO creation and reported device
numbers as zero through `stat`. macOS may leave `._` AppleDouble files
in a writable image. To avoid those files or work around FSKit restrictions,
unmount the image and use [`nextufs mkfile`](writes.md).

## Write access and permissions

The default is `ro,mode=su`. You can read files regardless of their
permissions inside the image.

- `ro` or `rw` controls whether the image can change. Only `rw` opens
  it for writing. A writable mount holds an exclusive lock until it closes,
  so even `nextufs info` on the same image will fail while it's mounted.
- `mode=su` ignores permission bits inside the image. Newly created files
  belong to UID 0. Host permissions still apply.
- `mode=user` checks the image's permissions using the calling process's
  UID and GID. Override either ID with `uid=` or `gid=` (decimal, 0–32767).
  These options change the credentials used for access checks, leaving
  existing file ownership intact. FSKit supplies no supplementary groups.

This example mounts a copy on Linux as image user 501 with primary group 20.

```sh
./nextufs mount copy.img mnt -o rw,mode=user,uid=501,gid=20
```

On FSKit, add `,backend=fskit` to the option list. New files inherit
their directory's group. Changing a file's permissions doesn't revoke
access through an already open descriptor.

To see mount errors in the terminal, add `-f` and unmount from another
shell. If `./nextufs mount --help` says support is unavailable, rebuild
with `make WITH_FUSE=1`. Switching modes doesn't require a clean build.
