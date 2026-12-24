/*
 * Extraction with ARCHIVE_EXTRACT_SECURE_SYMLINKS must not write or change
 * anything outside the extraction directory through a symlink entry.
 * Build in the guest: cc test_darling_secure_symlinks.c -larchive
 * Run in a writable directory; exits 0 on success. The root directory case
 * needs a writable /, and the unreadable parents a user other than root.
 */
#include <sys/stat.h>
#include <sys/xattr.h>

#include <archive.h>
#include <archive_entry.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MTIME 1000000

static int failures;

static void
check(int ok, const char *what)
{
	if (!ok) {
		fprintf(stderr, "FAIL: %s\n", what);
		failures++;
	}
}

static int
put(struct archive *a, const char *path, int type, const char *symlink_to,
    const char *hardlink_to, int mode, const char *data, int size)
{
	struct archive_entry *e = archive_entry_new();
	int r;

	archive_entry_copy_pathname(e, path);
	archive_entry_set_mode(e, type | mode);
	if (symlink_to != NULL)
		archive_entry_copy_symlink(e, symlink_to);
	if (hardlink_to != NULL)
		archive_entry_copy_hardlink(e, hardlink_to);
	archive_entry_set_size(e, size);
	archive_entry_set_mtime(e, MTIME, 0);
	r = archive_write_header(a, e);
	if (r == ARCHIVE_OK && size > 0)
		(void)archive_write_data(a, data, size);
	(void)archive_write_finish_entry(a);
	archive_entry_free(e);
	return (r);
}

/* Directory modes and times are applied at close, after d became a symlink. */
static void
deferred_fixups(void)
{
	char outside[PATH_MAX];
	struct archive *a;
	struct stat st;

	if (mkdir("../outside/e", 0700) != 0 ||
	    realpath("../outside", outside) == NULL) {
		check(0, "setup of the deferred fixup case");
		return;
	}
	a = archive_write_disk_new();
	archive_write_disk_set_options(a, ARCHIVE_EXTRACT_SECURE_SYMLINKS |
	    ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_TIME);
	(void)put(a, "plain", AE_IFDIR, NULL, NULL, 0711, NULL, 0);
	(void)put(a, "d2", AE_IFDIR, NULL, NULL, 0777, NULL, 0);
	(void)put(a, "d", AE_IFDIR, NULL, NULL, 0777, NULL, 0);
	(void)put(a, "d/e", AE_IFDIR, NULL, NULL, 0777, NULL, 0);
	(void)put(a, "d/e", AE_IFREG, NULL, "d2", 0777, NULL, 0);
	check(put(a, "d", AE_IFLNK, outside, NULL, 0755, NULL, 0) ==
	    ARCHIVE_OK, "replace the directory by a symlink");
	archive_write_free(a);

	check(stat("../outside/e", &st) == 0 &&
	    (st.st_mode & 07777) == 0700 && st.st_mtime != MTIME,
	    "directory outside keeps mode and time");
	check(stat("plain", &st) == 0 && (st.st_mode & 07777) == 0711 &&
	    st.st_mtime == MTIME, "ordinary directory gets mode and time");
}

/* Search and write permission on the parents must be enough. */
static void
unreadable_parents(void)
{
	struct archive *a;

	if (mkdir("wx", 0755) != 0 || chmod("wx", 0333) != 0) {
		check(0, "setup of the unreadable parent case");
		return;
	}
	a = archive_write_disk_new();
	archive_write_disk_set_options(a, ARCHIVE_EXTRACT_SECURE_SYMLINKS);
	check(put(a, "wx/file", AE_IFREG, NULL, NULL, 0644, "data", 4) ==
	    ARCHIVE_OK, "file in an unreadable directory");
	archive_write_disk_set_options(a, 0);
	check(put(a, "wx/plainfile", AE_IFREG, NULL, NULL, 0644, "data", 4) ==
	    ARCHIVE_OK, "same without secure symlinks");
	archive_write_disk_set_options(a, ARCHIVE_EXTRACT_SECURE_SYMLINKS);
	if (chdir("wx") == 0) {
		check(put(a, "here", AE_IFREG, NULL, NULL, 0644, "data", 4) ==
		    ARCHIVE_OK, "file in an unreadable current directory");
		check(chdir("..") == 0, "leave the unreadable directory");
	} else
		check(0, "enter the unreadable directory");
	archive_write_free(a);
	(void)chmod("wx", 0755);
}

/* The root directory, as the first entry of cpio -pd /, and a file in it. */
static void
file_in_root(void)
{
	char path[64];
	struct archive *a;

	snprintf(path, sizeof(path), "/secure_symlinks.%d", (int)getpid());
	a = archive_write_disk_new();
	archive_write_disk_set_options(a, ARCHIVE_EXTRACT_SECURE_SYMLINKS);
	check(put(a, "/", AE_IFDIR, NULL, NULL, 0755, NULL, 0) == ARCHIVE_OK,
	    "the root directory");
	check(put(a, path, AE_IFREG, NULL, NULL, 0644, "data", 4) ==
	    ARCHIVE_OK, "file in the root directory");
	archive_write_free(a);
	check(unlink(path) == 0, "the file is in the root directory");
}

/* The symlinks of a quarantined archive are kept, its files are quarantined. */
static void
quarantined_archive(void)
{
	static const char record[] = "0083;5f000000;test;";
	const char *attr = "com.apple.quarantine";
	struct archive *a;
	struct archive_entry *e;
	char to[16] = "", value[64];
	int entries = 0;

	a = archive_write_new();
	archive_write_set_format_pax_restricted(a);
	check(archive_write_open_filename(a, "../q.tar") == ARCHIVE_OK &&
	    put(a, "qfile", AE_IFREG, NULL, NULL, 0644, "data", 4) ==
	    ARCHIVE_OK && put(a, "qlink", AE_IFLNK, "qfile", NULL, 0755,
	    NULL, 0) == ARCHIVE_OK && archive_write_free(a) == ARCHIVE_OK &&
	    setxattr("../q.tar", attr, record, strlen(record), 0, 0) == 0,
	    "setup of the quarantined archive");

	a = archive_read_new();
	archive_read_support_format_tar(a);
	check(archive_read_open_filename(a, "../q.tar", 10240) == ARCHIVE_OK,
	    "open the quarantined archive");
	while (archive_read_next_header(a, &e) == ARCHIVE_OK) {
		entries++;
		if (archive_read_extract(a, e,
		    ARCHIVE_EXTRACT_SECURE_SYMLINKS) != ARCHIVE_OK) {
			fprintf(stderr, "%s\n", archive_error_string(a));
			check(0, "extract an entry of a quarantined archive");
		}
	}
	archive_read_free(a);
	check(entries == 2, "both entries are read");
	check(readlink("qlink", to, sizeof(to) - 1) == 5 &&
	    strcmp(to, "qfile") == 0, "the symlink is there");
	check(getxattr("qfile", attr, value, sizeof(value), 0, 0) > 0,
	    "the file is quarantined");
}

int
main(void)
{
	char root[] = "secure_symlinks.XXXXXX";
	char outside[PATH_MAX], target[PATH_MAX];
	struct archive *a;
	struct stat st;
	FILE *f;

	if (mkdtemp(root) == NULL || chdir(root) != 0 ||
	    mkdir("outside", 0755) != 0 || mkdir("extract", 0755) != 0 ||
	    realpath("outside", outside) == NULL ||
	    (f = fopen("outside/victim", "w")) == NULL) {
		perror("setup");
		return (2);
	}
	fclose(f);
	snprintf(target, sizeof(target), "%s/victim", outside);
	if (chmod(target, 0600) != 0 || chdir("extract") != 0) {
		perror("setup");
		return (2);
	}

	a = archive_write_disk_new();
	archive_write_disk_set_options(a,
	    ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_PERM);

	check(put(a, "link", AE_IFLNK, outside, NULL, 0755, NULL, 0) ==
	    ARCHIVE_OK, "create the symlink entry");
	check(put(a, "link/file", AE_IFREG, NULL, NULL, 0644, "data", 4) ==
	    ARCHIVE_FAILED, "file below a symlink is refused");
	check(put(a, "link/dir/file", AE_IFREG, NULL, NULL, 0644, "data", 4) ==
	    ARCHIVE_FAILED, "file deeper below a symlink is refused");
	check(put(a, "hard", AE_IFREG, NULL, "link/victim", 0777, NULL, 0) !=
	    ARCHIVE_OK, "hardlink through a symlink is refused");

	check(put(a, "leaf", AE_IFLNK, target, NULL, 0755, NULL, 0) ==
	    ARCHIVE_OK, "create the symlink to a file");
	(void)put(a, "alias", AE_IFREG, NULL, "leaf", 0777, "data", 4);
	archive_write_free(a);

	deferred_fixups();
	unreadable_parents();
	if (access("/", W_OK) == 0)
		file_in_root();
	else
		printf("SKIP: / is not writable\n");
	quarantined_archive();

	check(lstat("../outside/file", &st) != 0, "nothing created outside");
	check(lstat("../outside/dir", &st) != 0, "no directory created outside");
	check(stat(target, &st) == 0 && st.st_size == 0 &&
	    (st.st_mode & 07777) == 0600 && st.st_nlink == 1,
	    "file outside is unchanged");

	if (failures == 0)
		printf("PASS\n");
	return (failures != 0);
}
