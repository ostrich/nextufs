#define FUSE_USE_VERSION 31

#include "nextufs_internal.h"
#include "nextufs_mutate.h"
#include "nextufs_report.h"
#include "nextufs_size.h"

#include <errno.h>
#include <fcntl.h>
#include <fuse.h>
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#ifdef __APPLE__
#include <sys/stdio.h>
#endif
#include <unistd.h>
#include <time.h>

static struct nextufs_write_session g_session = {.image.fd = -1};
#define g_img g_session.image
static const char *g_image_path;
static char g_image_path_buf[PATH_MAX];
enum nextufs_mount_mode {
	NEXTUFS_MOUNT_SU = 0,
	NEXTUFS_MOUNT_USER = 1,
};

static enum nextufs_mount_mode g_mount_mode = NEXTUFS_MOUNT_SU;
static int g_mount_readonly;
static int g_mount_request_rw;
static int g_mount_saw_access_opt;
static uid_t g_mount_uid;
static gid_t g_mount_gid;
static int g_mount_uid_set;
static int g_mount_gid_set;
#ifdef __APPLE__
static int g_mount_fskit;

/* Use libfuse's option parser so escaped commas and values select the same
 * backend here that macFUSE will actually mount. */
static int
nextufs_detect_fskit(int argc, char **argv)
{
	struct backend_option {
		char *backend;
	} option = {0};
	static const struct fuse_opt opts[] = {
		{ "backend=%s", offsetof(struct backend_option, backend), 1 },
		FUSE_OPT_END
	};
	struct fuse_args args = FUSE_ARGS_INIT(0, NULL);
	int i;
	int rc;

	if (fuse_opt_add_arg(&args, argv[0]) != 0)
		return -ENOMEM;
	for (i = 2; i < argc; i++) {
		if (fuse_opt_add_arg(&args, argv[i]) != 0) {
			fuse_opt_free_args(&args);
			return -ENOMEM;
		}
	}
	rc = fuse_opt_parse(&args, &option, opts, NULL);
	if (rc == 0)
		g_mount_fskit = option.backend &&
		    strcmp(option.backend, "fskit") == 0;
	free(option.backend);
	fuse_opt_free_args(&args);
	return rc == 0 ? 0 : -EINVAL;
}
#endif

static void
nextufs_effective_ids(uid_t *uid_out, gid_t *gid_out)
{
	const struct fuse_context *fctx;
	uid_t uid;
	gid_t gid;

	uid = getuid();
	gid = getgid();
	fctx = fuse_get_context();
	if (fctx != NULL) {
		uid = fctx->uid;
		gid = fctx->gid;
	}
	if (g_mount_uid_set)
		uid = g_mount_uid;
	if (g_mount_gid_set)
		gid = g_mount_gid;
	*uid_out = uid;
	*gid_out = gid;
}

static int
nextufs_fill_mutation_ctx(struct nextufs_write_ctx *ctx)
{
	memset(ctx, 0, sizeof(*ctx));
	ctx->policy = g_mount_mode == NEXTUFS_MOUNT_SU ?
	    NEXTUFS_WRITE_SU : NEXTUFS_WRITE_USER;
	static gid_t groups[65536];
	nextufs_effective_ids(&ctx->uid, &ctx->gid);
	ctx->session = &g_session;
	if (g_mount_mode == NEXTUFS_MOUNT_USER) {
		int count = fuse_getgroups(65536, groups);
#ifdef __APPLE__
		/* FSKit does not provide the calling process's supplementary groups. */
		if (count == -ENOSYS || count == -ENOTSUP)
			count = 0;
#endif
		if (count < 0)
			return count;
		if (count > 65536)
			return -EOVERFLOW;
		ctx->groups = groups;
		ctx->group_count = (size_t)count;
	}
	return 0;
}

static int
nextufs_parse_mode_option(const char *value)
{
	if (strcmp(value, "su") == 0) {
		g_mount_mode = NEXTUFS_MOUNT_SU;
		return 0;
	}
	if (strcmp(value, "user") == 0) {
		g_mount_mode = NEXTUFS_MOUNT_USER;
		return 0;
	}
	return -1;
}

static int
nextufs_parse_id_option(const char *value, unsigned int *id_out)
{
	uint64_t parsed;
	if (nextufs_parse_number(value, 10, INT16_MAX, &parsed) < 0)
		return -EINVAL;
	*id_out = (unsigned int)parsed;
	return 0;
}

static int
nextufs_strip_mode_from_optarg(const char *optarg, char **rebuilt_out)
{
	char *copy;
	char *token;
	char *cursor;
	size_t out_len;
	char *rebuilt;
	int kept_any;

	copy = strdup(optarg);
	if (copy == NULL)
		return -ENOMEM;
	out_len = strlen(optarg) + 1;
	rebuilt = malloc(out_len);
	if (rebuilt == NULL) {
		free(copy);
		return -ENOMEM;
	}
	rebuilt[0] = '\0';
	kept_any = 0;
	for (cursor = copy; *cursor != '\0'; ) {
		char *end = cursor;
		for (; *end != '\0'; end++) {
			if (*end == '\\' && end[1] != '\0') {
				end++;
				continue;
			}
			if (*end == ',')
				break;
		}
		int more = *end == ',';
		*end = '\0';
		token = cursor;
		cursor = more ? end + 1 : end;
		if (*token == '\0')
			continue;
		if (strncmp(token, "mode=", 5) == 0) {
			if (nextufs_parse_mode_option(token + 5) < 0) {
				free(rebuilt);
				free(copy);
				return -EINVAL;
			}
			continue;
		}
		if (strncmp(token, "uid=", 4) == 0) {
			unsigned int parsed;

			if (nextufs_parse_id_option(token + 4, &parsed) < 0) {
				free(rebuilt);
				free(copy);
				return -EINVAL;
			}
			g_mount_uid = (uid_t)parsed;
			g_mount_uid_set = 1;
			continue;
		}
		if (strncmp(token, "gid=", 4) == 0) {
			unsigned int parsed;

			if (nextufs_parse_id_option(token + 4, &parsed) < 0) {
				free(rebuilt);
				free(copy);
				return -EINVAL;
			}
			g_mount_gid = (gid_t)parsed;
			g_mount_gid_set = 1;
			continue;
		}
		if (strcmp(token, "rw") == 0) {
			g_mount_request_rw = 1;
			g_mount_saw_access_opt = 1;
		} else if (strcmp(token, "ro") == 0) {
			g_mount_request_rw = 0;
			g_mount_saw_access_opt = 1;
		}
		if (kept_any)
			strcat(rebuilt, ",");
		strcat(rebuilt, token);
		kept_any = 1;
	}
	free(copy);
	*rebuilt_out = rebuilt;
	return kept_any;
}

static int
nextufs_build_fuse_args(int argc, char **argv, struct fuse_args *args_out)
{
	int i;

	args_out->argc = 0;
	args_out->argv = NULL;
	args_out->allocated = 0;
	if (fuse_opt_add_arg(args_out, argv[0]) != 0)
		return -ENOMEM;
	for (i = 2; i < argc; i++) {
		const char *optarg = NULL;
		if (strcmp(argv[i], "-o") == 0 && i + 1 < argc)
			optarg = argv[++i];
		else if (strncmp(argv[i], "-o", 2) == 0 && argv[i][2] != '\0')
			optarg = argv[i] + 2;
		if (optarg != NULL) {
			char *rebuilt = NULL;
			int rc = nextufs_strip_mode_from_optarg(optarg, &rebuilt);

			if (rc < 0) {
				fuse_opt_free_args(args_out);
				return rc;
			}
			if (rc > 0) {
				if (fuse_opt_add_arg(args_out, "-o") != 0 ||
				    fuse_opt_add_arg(args_out, rebuilt) != 0) {
					free(rebuilt);
					fuse_opt_free_args(args_out);
					return -ENOMEM;
				}
			}
			free(rebuilt);
			continue;
		}
		if (fuse_opt_add_arg(args_out, argv[i]) != 0) {
			fuse_opt_free_args(args_out);
			return -ENOMEM;
		}
	}
	if (fuse_opt_add_arg(args_out, "-s") != 0)
		return -ENOMEM;
	return 0;
}

static int
nextufs_refresh_image(void)
{
	if (g_session.failed)
		return -EIO;
	return nextufs__image_refresh(&g_img);
}

static int
mount_lookup(const char *path, int follow, struct nextufs_node *node)
{
	struct nextufs_write_ctx ctx;
	int rc;
	if (g_session.failed)
		return -EIO;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	return nextufs_node_lookup_as(&ctx, &g_img, path, follow, node);
}

static int
nextufs_require_writable(void)
{
	return g_mount_readonly ? -EROFS : 0;
}

static int
nextufs_require_access(const struct nextufs_node *node, int mask)
{
	struct nextufs_write_ctx ctx;
	int rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	if (g_mount_mode == NEXTUFS_MOUNT_SU)
		return 0;
	return nextufs__node_check_access(node, ctx.uid, ctx.gid, ctx.groups,
					  ctx.group_count, mask,
					  !g_mount_readonly);
}

struct open_file {
	unsigned ino;
	uint32_t gen;
	int flags;
#ifdef __APPLE__
	struct open_file *next;
#endif
};
#ifdef __APPLE__
static struct open_file *g_open_files;
#endif

static int
handle_node(struct fuse_file_info *fi, struct nextufs_node *node)
{
	struct open_file *handle = (void *)(uintptr_t)fi->fh;
	int rc;
	if (!handle || g_session.failed)
		return -EBADF;
	rc = nextufs_node_get_by_inode(&g_img, handle->ino, node);
	if (!rc && node->inode.gen != handle->gen)
		rc = -ESTALE;
	return rc;
}

static int
nextufs_reject_fskit_hardlinked_node(const struct nextufs_node *node)
{
#ifdef __APPLE__
	/* FSKit can cache each name independently through high-level libfuse. */
	if (g_mount_fskit && node->inode.nlink > 1 &&
	    !nextufs_node_is_dir(node))
		return -ENOTSUP;
#else
	(void)node;
#endif
	return 0;
}

static int
nextufs_reject_fskit_hardlinked_path(const char *path, int follow)
{
#ifdef __APPLE__
	struct nextufs_node node;
	int rc;

	if (!g_mount_fskit)
		return 0;
	rc = mount_lookup(path, follow, &node);
	if (rc < 0)
		return rc;
	return nextufs_reject_fskit_hardlinked_node(&node);
#else
	(void)path;
	(void)follow;
	return 0;
#endif
}

static int
nextufs_reject_fskit_hardlinked_handle(struct fuse_file_info *fi)
{
#ifdef __APPLE__
	struct nextufs_node node;
	int rc;

	if (!g_mount_fskit)
		return 0;
	rc = handle_node(fi, &node);
	if (rc < 0)
		return rc;
	return nextufs_reject_fskit_hardlinked_node(&node);
#else
	(void)fi;
	return 0;
#endif
}

static int
nextufs_release(const char *path, struct fuse_file_info *fi)
{
	struct open_file *handle = (void *)(uintptr_t)fi->fh;
#ifdef __APPLE__
	struct open_file **link = &g_open_files;
#endif

	(void)path;
#ifdef __APPLE__
	while (*link && *link != handle)
		link = &(*link)->next;
	if (*link)
		*link = handle->next;
#endif
	free(handle);
	fi->fh = 0;
	return 0;
}

static int
nextufs_getattr(const char *path, struct stat *st, struct fuse_file_info *fi)
{
	struct nextufs_node node;
	int rc;
	rc = fi && fi->fh ? handle_node(fi, &node) :
	    mount_lookup(path, 0, &node);
	if (rc < 0)
		return rc;
	return nextufs_node_stat(&node, st);
}

static int
nextufs_open(const char *path, struct fuse_file_info *fi)
{
	struct nextufs_node node;
	struct nextufs_write_ctx ctx;
	int rc;

	rc = mount_lookup(path, 1, &node);
	if (rc < 0)
		return rc;
	if (!nextufs_node_is_reg(&node))
		return -EISDIR;
	if ((fi->flags & O_ACCMODE) == O_RDWR)
		rc = nextufs_require_access(&node, R_OK | W_OK);
	else if ((fi->flags & O_ACCMODE) == O_WRONLY)
		rc = nextufs_require_access(&node, W_OK);
	else
		rc = nextufs_require_access(&node, R_OK);
	if (rc < 0)
		return rc;
	if ((fi->flags & (O_WRONLY | O_RDWR)) != 0 && g_mount_readonly)
		return -EROFS;
	if ((fi->flags & (O_WRONLY | O_RDWR | O_TRUNC)) != 0) {
		rc = nextufs_reject_fskit_hardlinked_node(&node);
		if (rc < 0)
			return rc;
	}
	if ((fi->flags & O_TRUNC) != 0) {
		rc = nextufs_require_writable();
		if (rc < 0)
			return rc;
		rc = nextufs_fill_mutation_ctx(&ctx);
		if (rc < 0)
			return rc;
		rc = nextufs_path_truncate(&ctx, g_image_path, path, 0);
		if (rc < 0)
			return rc;
		rc = nextufs_refresh_image();
		if (rc < 0)
			return rc;
	}
	struct open_file *handle = malloc(sizeof(*handle));
	if (!handle)
		return -ENOMEM;
	handle->ino = node.inode_no;
	handle->gen = node.inode.gen;
	handle->flags = fi->flags;
#ifdef __APPLE__
	handle->next = g_open_files;
	g_open_files = handle;
#endif
	fi->fh = (uint64_t)(uintptr_t)handle;
	return 0;
}

static int
nextufs_read(const char *path, char *buf, size_t size, off_t offset,
    struct fuse_file_info *fi)
{
	struct nextufs_node node;
	size_t got;
	int rc;
	(void)path;
	if (offset < 0 || !fi || !fi->fh)
		return -EBADF;
	struct open_file *handle = (void *)(uintptr_t)fi->fh;
	if ((handle->flags & O_ACCMODE) == O_WRONLY)
		return -EBADF;
	rc = handle_node(fi, &node);
	if (rc < 0)
		return rc;
	rc = nextufs_inode_read_data(&g_img, &node.inode, (uint64_t)offset,
	    (uint8_t *)buf, size, &got);
	if (rc < 0)
		return rc;
	return (int)got;
}

static int
nextufs_write(const char *path, const char *buf, size_t size, off_t offset,
    struct fuse_file_info *fi)
{
	struct nextufs_write_ctx ctx;
	int rc;
	(void)path;
	if (offset < 0 || !fi || !fi->fh)
		return -EBADF;
	struct open_file *handle = (void *)(uintptr_t)fi->fh;
	if ((handle->flags & O_ACCMODE) == O_RDONLY)
		return -EBADF;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_reject_fskit_hardlinked_handle(fi);
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs__opened_file_update(&ctx, g_image_path, handle->ino,
	    handle->gen, buf, size, (uint64_t)offset, 0);
	if (rc < 0)
		return rc;
	rc = nextufs_refresh_image();
	if (rc < 0)
		return rc;
	return (int)size;
}

static int
nextufs_readlink(const char *path, char *buf, size_t size)
{
	struct nextufs_node node;
	int rc = mount_lookup(path, 0, &node);
	if (rc < 0)
		return rc;
	return nextufs_inode_readlink(&g_img, &node.inode, buf, size);
}

struct readdir_ctx {
	void *buf;
	fuse_fill_dir_t filler;
};

static int
readdir_cb(const struct nextufs_node *node, const char *name, size_t name_len,
    void *ctx_ptr)
{
	struct readdir_ctx *ctx = ctx_ptr;
	char namebuf[256];
	size_t copy_len;
	struct stat st;

	copy_len = name_len < sizeof(namebuf) - 1 ? name_len : sizeof(namebuf) - 1;
	memcpy(namebuf, name, copy_len);
	namebuf[copy_len] = '\0';
	if (strcmp(namebuf, ".") != 0 && strcmp(namebuf, "..") != 0) {
		if (nextufs_node_stat(node, &st) == 0)
			ctx->filler(ctx->buf, namebuf, &st, 0, FUSE_FILL_DIR_PLUS);
		else
			ctx->filler(ctx->buf, namebuf, NULL, 0, 0);
	}
	return 0;
}

static int
nextufs_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
    off_t offset, struct fuse_file_info *fi, enum fuse_readdir_flags flags)
{
	struct readdir_ctx ctx;
	struct nextufs_node node;
	int rc;
	(void)offset;
	(void)fi;
	(void)flags;

	rc = mount_lookup(path, 1, &node);
	if (rc < 0)
		return rc;
	if (!nextufs_node_is_dir(&node))
		return -ENOTDIR;
	rc = nextufs_require_access(&node, R_OK | X_OK);
	if (rc < 0)
		return rc;
	filler(buf, ".", NULL, 0, 0);
	filler(buf, "..", NULL, 0, 0);
	ctx.buf = buf;
	ctx.filler = filler;
	return nextufs_directory_iterate_nodes_path(&g_img, path, 1, readdir_cb,
	    &ctx);
}

static int
nextufs_access(const char *path, int mask)
{
	struct nextufs_node node;
	int rc;

	rc = mount_lookup(path, 1, &node);
	if (rc < 0)
		return rc;
	return nextufs_require_access(&node, mask);
}

static int
nextufs_statfs(const char *path, struct statvfs *stvfs)
{
	(void)path;
	return nextufs_fs_statvfs(&g_img, stvfs);
}

static int
nextufs_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
	struct nextufs_write_ctx ctx;
	int rc;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs_path_mknod(&ctx, g_image_path, path,
	    NEXTUFS_IFREG | (mode & 07777), 0);
	if (rc < 0)
		return rc;
	rc = nextufs_refresh_image();
	if (rc < 0)
		return rc;
	return nextufs_open(path, fi);
}

static int
nextufs_mknod(const char *path, mode_t mode, dev_t rdev)
{
	struct nextufs_write_ctx ctx;
	int rc;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs_path_mknod(&ctx, g_image_path, path, (uint16_t)mode,
	    (uint32_t)rdev);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_unlink(const char *path)
{
	struct nextufs_write_ctx ctx;
	int rc;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_reject_fskit_hardlinked_path(path, 0);
	if (rc < 0)
		return rc;
#ifdef __APPLE__
	if (g_mount_fskit) {
		struct nextufs_node node;
		struct open_file *handle;

		/* hard_remove avoids libfuse renaming an open destination before
		 * our rename callback. Refuse open-file unlink so its handle remains
		 * usable until release. */
		rc = mount_lookup(path, 0, &node);
		if (rc < 0)
			return rc;
		for (handle = g_open_files; handle; handle = handle->next) {
			if (handle->ino == node.inode_no && handle->gen == node.inode.gen)
				return -EBUSY;
		}
	}
#endif
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs_path_unlink(&ctx, g_image_path, path);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_mkdir(const char *path, mode_t mode)
{
	struct nextufs_write_ctx ctx;
	int rc;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs_path_mkdir(&ctx, g_image_path, path, (uint16_t)mode);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_rmdir(const char *path)
{
	struct nextufs_write_ctx ctx;
	int rc;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs_path_rmdir(&ctx, g_image_path, path);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_rename(const char *from, const char *to, unsigned int flags)
{
	struct nextufs_write_ctx ctx;
	int rc;

#ifdef __APPLE__
	if (flags & ~RENAME_EXCL)
		return -EINVAL;
#else
	if (flags != 0)
		return -EINVAL;
#endif
	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_reject_fskit_hardlinked_path(from, 0);
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
#ifdef __APPLE__
	if ((flags & RENAME_EXCL) || g_mount_fskit) {
		struct nextufs_node existing;

		/* FSKit loses RENAME_SWAP on an existing destination. Refuse an
		 * overwrite so a swap request cannot silently destroy that file. */
		rc = nextufs_node_lookup_as(&ctx, &g_img, to, 0, &existing);
		if (rc == 0)
			return (flags & RENAME_EXCL) ? -EEXIST : -ENOTSUP;
		if (rc != -ENOENT)
			return rc;
	}
#endif
	rc = nextufs_path_rename(&ctx, g_image_path, from, to);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_link(const char *from, const char *to)
{
	struct nextufs_write_ctx ctx;
	int rc;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
#ifdef __APPLE__
	/* High-level libfuse gives the alias a distinct node ID. FSKit then
	 * reports EIO even though the link was created, with unsafe cache state. */
	if (g_mount_fskit)
		return -ENOTSUP;
#endif
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs_path_link(&ctx, g_image_path, from, to);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_symlink(const char *target, const char *linkpath)
{
	struct nextufs_write_ctx ctx;
	int rc;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs_path_symlink(&ctx, g_image_path, target, linkpath);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{
	struct nextufs_write_ctx ctx;
	int rc;
	(void)fi;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_reject_fskit_hardlinked_path(path, 0);
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs_path_chmod(&ctx, g_image_path, path, (uint16_t)mode);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_chown(const char *path, uid_t uid, gid_t gid, struct fuse_file_info *fi)
{
	struct nextufs_write_ctx ctx;
	int rc;
	(void)fi;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_reject_fskit_hardlinked_path(path, 0);
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	rc = nextufs_path_chown(&ctx, g_image_path, path, uid, gid);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_truncate(const char *path, off_t size, struct fuse_file_info *fi)
{
	struct nextufs_write_ctx ctx;
	int rc;

	if (size < 0)
		return -EINVAL;
	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = fi && fi->fh ? nextufs_reject_fskit_hardlinked_handle(fi) :
	    nextufs_reject_fskit_hardlinked_path(path, 0);
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	if (fi && fi->fh) {
		struct open_file *handle = (void *)(uintptr_t)fi->fh;
		if ((handle->flags & O_ACCMODE) == O_RDONLY)
			return -EBADF;
		rc = nextufs__opened_file_update(&ctx, g_image_path, handle->ino,
		    handle->gen, NULL, 0, (uint64_t)size, 1);
	} else
		rc = nextufs_path_truncate(&ctx, g_image_path, path, (uint64_t)size);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_utimens(const char *path, const struct timespec ts[2],
    struct fuse_file_info *fi)
{
	struct nextufs_write_ctx ctx;
	int rc;
	(void)fi;

	rc = nextufs_require_writable();
	if (rc < 0)
		return rc;
	rc = nextufs_reject_fskit_hardlinked_path(path, 0);
	if (rc < 0)
		return rc;
	rc = nextufs_fill_mutation_ctx(&ctx);
	if (rc < 0)
		return rc;
	struct nextufs_node node;
	uint32_t times[2];
	rc = mount_lookup(path, 0, &node);
	if (rc < 0)
		return rc;
	for (unsigned i = 0; i < 2; i++) {
		if (ts[i].tv_nsec == UTIME_OMIT)
			times[i] = i ? node.inode.mtime : node.inode.atime;
		else if (ts[i].tv_nsec == UTIME_NOW)
			times[i] = (uint32_t)time(NULL);
		else {
			if (ts[i].tv_sec < 0 ||
			    (uint64_t)ts[i].tv_sec > UINT32_MAX)
				return -EOVERFLOW;
			times[i] = (uint32_t)ts[i].tv_sec;
		}
	}
	rc = nextufs_path_utimes(&ctx, g_image_path, path, times[0], times[1]);
	if (rc < 0)
		return rc;
	return nextufs_refresh_image();
}

static int
nextufs_fsync(const char *path, int datasync, struct fuse_file_info *fi)
{
	(void)path;
	(void)datasync;
	(void)fi;
	if (g_mount_readonly)
		return 0;
	return nextufs__image_fsync(&g_img);
}

static void *
nextufs_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
	(void)conn;
#ifdef __APPLE__
	/* Without this, libfuse moves an open rename destination to a hidden
	 * name before calling nextufs_rename. A rejected overwrite then loses
	 * the destination when its final handle closes. */
	if (g_mount_fskit)
		cfg->hard_remove = 1;
#endif
	cfg->use_ino = 1;
	cfg->kernel_cache = 0;
	cfg->attr_timeout = 0;
	cfg->entry_timeout = 0;
	cfg->negative_timeout = 0;
	return NULL;
}

static const struct fuse_operations nextufs_ops = {
	.init = nextufs_init,
	.getattr = nextufs_getattr,
	.open = nextufs_open,
	.release = nextufs_release,
	.read = nextufs_read,
	.write = nextufs_write,
	.readlink = nextufs_readlink,
	.readdir = nextufs_readdir,
	.access = nextufs_access,
	.statfs = nextufs_statfs,
	.create = nextufs_create,
	.mknod = nextufs_mknod,
	.unlink = nextufs_unlink,
	.mkdir = nextufs_mkdir,
	.rmdir = nextufs_rmdir,
	.rename = nextufs_rename,
	.link = nextufs_link,
	.symlink = nextufs_symlink,
	.chmod = nextufs_chmod,
	.chown = nextufs_chown,
	.truncate = nextufs_truncate,
	.utimens = nextufs_utimens,
	.fsync = nextufs_fsync,
};

int
nextufs_mount_main(int argc, char **argv)
{
	if (argc == 2 &&
	    (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
		fputs("usage: nextufs mount <source> <mountpoint> [fuse "
		      "options]\n\n-o ro|rw           read-only (default) or "
		      "writable\n-o mode=su|user    image permission policy "
		      "(default su)\n-o uid=N,gid=N     override image "
		      "credentials\n-f                 foreground\nOperations "
		      "are serialized; writable mounts hold an exclusive image "
		      "lock.\n",
		      stdout);
#ifdef __APPLE__
		fputs("On macOS, use -o backend=fskit with macFUSE. FSKit mounts "
		      "reject hard-link creation, mutations to existing hardlinked "
		      "files, destination-overwriting renames, and unlinking an "
		      "open file.\n",
		      stdout);
#endif
		return 0;
	}
	struct fuse_args args;
	int rc;

	if (argc < 3) {
		fprintf(stderr, "usage: %s <source> <mountpoint> [fuse options]\n",
		    argv[0]);
		return 1;
	}
	g_mount_mode = NEXTUFS_MOUNT_SU;
	g_mount_request_rw = 0;
	g_mount_saw_access_opt = 0;
	g_mount_uid_set = 0;
	g_mount_gid_set = 0;
#ifdef __APPLE__
	g_open_files = NULL;
	g_mount_fskit = 0;
#endif
	rc = nextufs_build_fuse_args(argc, argv, &args);
	if (rc < 0) {
		nextufs_report_errno(stderr, "mount", "parse FUSE args", NULL,
		    rc);
		return 1;
	}
#ifdef __APPLE__
	rc = nextufs_detect_fskit(argc, argv);
	if (rc < 0) {
		nextufs_report_error(stderr, "mount", "parse backend option");
		fuse_opt_free_args(&args);
		return 1;
	}
#endif
	if (realpath(argv[1], g_image_path_buf) == NULL) {
		nextufs_report_errno(stderr, "mount", "resolve image path",
		    argv[1], errno);
		fuse_opt_free_args(&args);
		return 1;
	}
	g_image_path = g_image_path_buf;
	g_mount_readonly = !g_mount_request_rw;
	if (!g_mount_request_rw && !g_mount_saw_access_opt) {
		if (fuse_opt_add_arg(&args, "-o") != 0 ||
		    fuse_opt_add_arg(&args, "ro") != 0) {
			nextufs_report_error(stderr, "mount",
			    "failed to set read-only FUSE args");
			fuse_opt_free_args(&args);
			return 1;
		}
	}
	rc = g_mount_readonly
		 ? nextufs_image_open(&g_img, g_image_path)
		 : nextufs_write_session_open(&g_session, g_image_path);
	if (!rc)
		rc = nextufs_image_validate(&g_img);
	if (rc < 0) {
		nextufs_report_errno(stderr, "mount", "open source", argv[1],
		    rc);
		fuse_opt_free_args(&args);
		return 1;
	}
	rc = fuse_main(args.argc, args.argv, &nextufs_ops, NULL);
	fuse_opt_free_args(&args);
	if (g_mount_readonly)
		nextufs_image_close(&g_img);
	else if (nextufs_write_session_close(&g_session) < 0)
		rc = 1;
	return rc;
}
