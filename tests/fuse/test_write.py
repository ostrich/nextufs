import errno
import os
from pathlib import Path
import stat
import sys
from support import check, image, mounted, read, tool

work = Path(sys.argv[1])
disk = image(work / 'image.img')
if sys.platform == 'darwin':
    tool('mkfile', disk, '/prelinked', 'preserve hard links')
    tool('mkfile', '--link', disk, '/prelinked', '/prelinked-alias')
    tool('mkfile', '--chmod', disk, '/prelinked', '0666')
    tool('mkfile', '--symlink', disk, 'prelinked', '/linked-symlink')
    tool('mkfile', '--link', disk, '/linked-symlink', '/linked-symlink-alias')
with mounted(disk, work, compact_options=sys.platform == 'darwin') as mount:
    if sys.platform == 'darwin':
        def rejected(operation):
            try:
                operation()
            except OSError as error:
                assert error.errno == errno.ENOTSUP, error
            else:
                raise AssertionError('FSKit mutated a pre-existing hard link')

        def open_writable(path, flags):
            fd = os.open(path, flags)
            os.close(fd)

        for name in ('prelinked', 'prelinked-alias'):
            alias = mount / name
            assert alias.read_bytes() == b'preserve hard links'
            rejected(lambda: open_writable(alias, os.O_WRONLY))
            rejected(lambda: open_writable(alias, os.O_RDWR | os.O_TRUNC))
            rejected(lambda: os.truncate(alias, 2))
            rejected(lambda: alias.rename(mount / 'moved-hard-link'))
            rejected(alias.unlink)
            assert alias.read_bytes() == b'preserve hard links'
        for name in ('linked-symlink', 'linked-symlink-alias'):
            alias = mount / name
            assert os.readlink(alias) == 'prelinked'
            rejected(alias.unlink)
            rejected(lambda: alias.rename(mount / 'moved-linked-symlink'))
            assert os.readlink(alias) == 'prelinked'
    source = mount / 'file'
    source.write_bytes(b'hello')
    with source.open('ab') as stream:
        stream.write(b'+world')
    renamed = mount / 'renamed'
    source.rename(renamed)
    if sys.platform == 'darwin':
        import ctypes

        replacement = mount / 'replacement'
        replacement.write_bytes(b'keep')
        try:
            renamed.rename(replacement)
        except OSError as error:
            assert error.errno == errno.ENOTSUP
        else:
            raise AssertionError('FSKit overwrote an existing destination')
        with replacement.open('rb', buffering=0) as opened_destination:
            try:
                renamed.rename(replacement)
            except OSError as error:
                assert error.errno == errno.ENOTSUP
            else:
                raise AssertionError('FSKit overwrote an open destination')
            assert opened_destination.read() == b'keep'
            assert replacement.read_bytes() == b'keep'
        assert replacement.read_bytes() == b'keep'
        with renamed.open('rb', buffering=0) as opened_source:
            try:
                renamed.unlink()
            except OSError as error:
                assert error.errno == errno.EBUSY
            else:
                raise AssertionError('FSKit unlinked an open file')
            assert opened_source.read() == b'hello+world'
        assert renamed.read_bytes() == b'hello+world'
        libc = ctypes.CDLL(None, use_errno=True)
        libc.renamex_np.argtypes = (ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint)
        libc.renamex_np.restype = ctypes.c_int
        ctypes.set_errno(0)
        assert libc.renamex_np(os.fsencode(renamed), os.fsencode(replacement), 2) == -1
        assert ctypes.get_errno() == errno.ENOTSUP
        assert renamed.read_bytes() == b'hello+world'
        assert replacement.read_bytes() == b'keep'
        replacement.unlink()
    if sys.platform == 'darwin':
        try:
            os.link(renamed, mount / 'hard')
        except OSError as error:
            assert error.errno == errno.ENOTSUP
        else:
            raise AssertionError('FSKit accepted an unsafe hard link')
        assert not (mount / 'hard').exists()
    else:
        os.link(renamed, mount / 'hard')
    (mount / 'soft').symlink_to('renamed')
    (mount / 'directory').mkdir()
    with renamed.open('r+b') as stream:
        stream.truncate(14000)
        stream.seek(12288)
        stream.write(b'tail')
    expected = b'hello+world' + b'\0' * (12288 - 11) + b'tail' + b'\0' * (14000 - 12292)
    assert renamed.read_bytes() == expected
    assert os.readlink(mount / 'soft') == 'renamed'
    if sys.platform == 'darwin':
        try:
            os.mkfifo(mount / 'fifo')
        except OSError as error:
            assert error.errno == errno.ENOTSUP
        else:
            raise AssertionError('FSKit unexpectedly created a FIFO')
        assert not (mount / 'fifo').exists()
    else:
        os.mkfifo(mount / 'fifo')
        assert stat.S_ISFIFO((mount / 'fifo').stat().st_mode)
    assert (mount / 'directory').is_dir()
    if sys.platform != 'darwin':
        (mount / 'fifo').unlink()
    (mount / 'directory').rmdir()
for path in (['/renamed', '/soft'] if sys.platform == 'darwin'
             else ['/renamed', '/hard', '/soft']):
    assert read(disk, path) == expected
if sys.platform == 'darwin':
    assert read(disk, '/prelinked') == b'preserve hard links'
    assert read(disk, '/prelinked-alias') == b'preserve hard links'
check(disk)

# An escaped comma inside an option value must not turn its suffix into rw.
escaped_work = work / 'escaped-options'
escaped_work.mkdir()
with mounted(disk, escaped_work, options=r'fsname=archive\,rw') as mount:
    try:
        (mount / 'unexpected-write').write_bytes(b'no')
    except OSError as error:
        assert error.errno == errno.EROFS, error
    else:
        raise AssertionError('escaped option enabled a writable mount')
tool('browse', disk, '/unexpected-write', status=1)
