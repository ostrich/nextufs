# nextufs

`nextufs` reads, edits and repairs NEXTSTEP and OPENSTEP UFS images on
Linux and macOS. It opens raw filesystems and NeXT-labeled disks and CDs.
You can also work directly with [VirtualBox VDI](docs/vdi.md) and
[QCOW2](docs/qcow2.md) images, including snapshot chains. Only `mount`
needs FUSE.

## Build

Run `make` with a C compiler, GNU Make, Bash and Python 3 installed.

- On Linux, `make` also needs `pkg-config` and the libfuse3 development
  files. Use `make WITH_FUSE=0` to build without mount support.
- On macOS, the default build omits mounting. To enable it, install
  [macFUSE](docs/mount.md#macos) and run `make WITH_FUSE=1`.

You can run `./nextufs` from the source tree. `make install` installs the
command and manpage under `/usr/local`. For a per-user install, use
`make prefix="$HOME/.local" install`. Keep the same `WITH_FUSE` setting
for installation and [`make test`](tests/README.md).

## Read a disk or CD

You can list a directory, extract a file and check the filesystem without
changing the image. This example uses an OPENSTEP installation CD.

```sh
./nextufs info openstep.iso
./nextufs browse openstep.iso /etc
./nextufs browse --raw openstep.iso /etc/hosts > hosts
./nextufs fsck -n openstep.iso
```

For scripts, `info` and `browse` can [print JSON](docs/browse.md).
To [mount an image](docs/mount.md) read-only on an empty directory,
run `./nextufs mount disk.img mnt`. Add `-o rw` to allow writes.

Shut down the VM before opening its disk. For a snapshot chain, use the
image attached to the current VM state. Work on a copy when [editing or
repairing](docs/writes.md). Changing a shared base can damage every
snapshot that depends on it.

## Create and grow a disk

```sh
./nextufs mkimg --label Work work.img 64M &&
./nextufs mkfile --from-file work.img /README README.md &&
./nextufs resize grow work.img 128M &&
./nextufs fsck -n work.img
```

`mkimg` creates a [labeled disk](docs/writes.md#create-a-disk) by default.
Use `--raw` for a bare filesystem. `resize grow` takes the final size.
Neither command creates or resizes VDI or QCOW2 containers.

Run `man ./man/nextufs.1` for the [command reference](man/nextufs.1).

[MIT license](LICENSE)
