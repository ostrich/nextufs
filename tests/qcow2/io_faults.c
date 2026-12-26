/* Test-only linker wrappers, never linked into production nextufs. */
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>

#ifdef __APPLE__
/* dyld interposes calls from test executables linked with this library. */
#define WRAPPED(name) nextufs_test_##name
#define ORIGINAL(name) name
#define NEXTUFS_INTERPOSE(replacement, replacee) \
	__attribute__((used)) static struct { \
		const void *replacement_fn, *replacee_fn; \
	} nextufs_interpose_##replacee \
	    __attribute__((section("__DATA,__interpose"))) = { \
		replacement, replacee \
	}
#else
#define WRAPPED(name) __wrap_##name
#define ORIGINAL(name) __real_##name
ssize_t __real_pwrite(int, const void *, size_t, off_t);
ssize_t __real_pread(int, void *, size_t, off_t);
int __real_fsync(int);
int __real_ftruncate(int, off_t);
#endif

int qcow_probe_opened;

static int
fail_call(const char *name, unsigned *calls)
{
	const char *value = getenv(name);
	(*calls)++;
	if (value && *calls == strtoul(value, NULL, 10)) {
		errno = EIO;
		return 1;
	}
	return 0;
}

ssize_t
WRAPPED(pwrite)(int fd, const void *buf, size_t size, off_t off)
{
	static unsigned calls, persistent_calls;
	const char *from = getenv("NEXTUFS_FAIL_PWRITE_FROM");
	if (from && qcow_probe_opened &&
	    ++persistent_calls >= strtoul(from, NULL, 10)) {
		errno = EIO;
		return -1;
	}
	if (fail_call("QCOW_FAIL_PWRITE", &calls))
		return -1;
	return ORIGINAL(pwrite)(fd, buf, size, off);
}

ssize_t
WRAPPED(pread)(int fd, void *buf, size_t size, off_t off)
{
	static unsigned calls, after_open;
	if ((qcow_probe_opened && fail_call("QCOW_FAIL_PREAD_AFTER_OPEN", &after_open)) ||
	    fail_call("QCOW_FAIL_PREAD", &calls))
		return -1;
	return ORIGINAL(pread)(fd, buf, size, off);
}

int
WRAPPED(fsync)(int fd)
{
	static unsigned calls;
	if (fail_call("QCOW_FAIL_FSYNC", &calls))
		return -1;
	return ORIGINAL(fsync)(fd);
}

int
WRAPPED(ftruncate)(int fd, off_t length)
{
	static unsigned calls;
	if (fail_call("QCOW_FAIL_FTRUNCATE", &calls))
		return -1;
	return ORIGINAL(ftruncate)(fd, length);
}

#ifdef __APPLE__
NEXTUFS_INTERPOSE(WRAPPED(pwrite), pwrite);
NEXTUFS_INTERPOSE(WRAPPED(pread), pread);
NEXTUFS_INTERPOSE(WRAPPED(fsync), fsync);
NEXTUFS_INTERPOSE(WRAPPED(ftruncate), ftruncate);
#endif

