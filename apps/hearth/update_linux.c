#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static int write_all(int fd, const uint8_t *bytes, uint64_t size) {
    size_t done = 0;
    while ((uint64_t)done < size) {
        ssize_t n = write(fd, bytes + done, (size_t)(size - (uint64_t)done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        done += (size_t)n;
    }
    return 1;
}

static int same_file(int dir_fd, const char *name, const struct stat *want) {
    struct stat st;
    return fstatat(dir_fd, name, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
        S_ISREG(st.st_mode) && st.st_dev == want->st_dev && st.st_ino == want->st_ino;
}

static int trusted_dir(const struct stat *st, uid_t me) {
    if (!S_ISDIR(st->st_mode) || ((st->st_mode & S_IWOTH) && !(st->st_mode & S_ISVTX))) return 0;
    return (st->st_uid == me && me != 0) || (st->st_uid == 0 && (st->st_mode & S_ISVTX));
}

int32_t hearth_update_install(const uint8_t *bytes, uint64_t size) {
    int32_t ok = 0;
    int self_fd = -1, dir_fd = -1, tmp_fd = -1, have_tmp = 0;
    char tmp[32], path[PATH_MAX + 1];
    struct stat run, st, staged;

    if (!bytes || size == 0 || size > 64ULL * 1024ULL * 1024ULL) return 0;
    uid_t me = geteuid();
    self_fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    if (self_fd < 0 || fstat(self_fd, &run) != 0) goto out;
    if (!S_ISREG(run.st_mode) || run.st_uid == 0 || run.st_uid != me) goto out;
    if (run.st_mode & (S_ISUID | S_ISGID)) goto out;
    while (flock(self_fd, LOCK_EX | LOCK_NB) != 0) {
        if (errno != EINTR) goto out;
    }

    ssize_t n = readlink("/proc/self/exe", path, PATH_MAX);
    if (n <= 0 || n >= PATH_MAX) goto out;
    path[n] = '\0';
    char *base = strrchr(path, '/');
    if (!base) goto out;
    *base++ = '\0';
    if (!base[0] || !strcmp(base, ".") || !strcmp(base, "..")) goto out;
    if (!path[0]) strcpy(path, "/");

    dir_fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir_fd < 0 || fstat(dir_fd, &st) != 0 || !trusted_dir(&st, me)) goto out;
    if (!same_file(dir_fd, base, &run)) goto out;

    uint64_t rnd = 0;
    ssize_t rn;
    do rn = getrandom(&rnd, sizeof rnd, 0); while (rn < 0 && errno == EINTR);
    if (rn != (ssize_t)sizeof rnd) goto out;
    snprintf(tmp, sizeof tmp, ".hearth-update-%016llx", (unsigned long long)rnd);
    tmp_fd = openat(dir_fd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (tmp_fd < 0) goto out;
    have_tmp = 1;
    if (!write_all(tmp_fd, bytes, size)) goto out;
    if (fchmod(tmp_fd, (mode_t)(run.st_mode & 0777)) != 0 || fsync(tmp_fd) != 0) goto out;
    if (fstat(tmp_fd, &staged) != 0 || !same_file(dir_fd, tmp, &staged)) goto out;
    if (!same_file(dir_fd, base, &run)) goto out;
    if (renameat(dir_fd, tmp, dir_fd, base) != 0) goto out;
    have_tmp = 0;
    ok = 1;
    (void)fsync(dir_fd);

out:
    if (have_tmp && dir_fd >= 0) (void)unlinkat(dir_fd, tmp, 0);
    if (tmp_fd >= 0) (void)close(tmp_fd);
    if (dir_fd >= 0) (void)close(dir_fd);
    if (self_fd >= 0) (void)close(self_fd);
    return ok;
}
