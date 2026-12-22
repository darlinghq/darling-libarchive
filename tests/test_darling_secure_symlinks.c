/*
 * Extraction with ARCHIVE_EXTRACT_SECURE_SYMLINKS must not write or change
 * anything outside the extraction directory through a symlink entry.
 * Build in the guest: cc test_darling_secure_symlinks.c -larchive
 * Run in a writable directory; exits 0 on success.
 */
#include <sys/stat.h>

#include <archive.h>
#include <archive_entry.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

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
	r = archive_write_header(a, e);
	if (r == ARCHIVE_OK && size > 0)
		(void)archive_write_data(a, data, size);
	(void)archive_write_finish_entry(a);
	archive_entry_free(e);
	return (r);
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

	check(lstat("../outside/file", &st) != 0, "nothing created outside");
	check(lstat("../outside/dir", &st) != 0, "no directory created outside");
	check(stat(target, &st) == 0 && st.st_size == 0 &&
	    (st.st_mode & 07777) == 0600 && st.st_nlink == 1,
	    "file outside is unchanged");

	if (failures == 0)
		printf("PASS\n");
	return (failures != 0);
}
