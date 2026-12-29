#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char portal_script[] = {
#embed "portal.py" suffix(,)
    0
};

typedef struct {
    pid_t pid;
    int frames, control;
    size_t fill;
    uint64_t repeat_at;
    uint8_t frame[1280 * 720 * 4];
} Portal;

static int portal_pipe(int fds[2]) {
    if (pipe2(fds, O_CLOEXEC) < 0) return -1;
    for (int i = 0; i < 2; i++) {
        if (fds[i] > STDERR_FILENO) continue;
        int fd = fcntl(fds[i], F_DUPFD_CLOEXEC, 3);
        if (fd < 0) return -1;
        close(fds[i]);
        fds[i] = fd;
    }
    return 0;
}

void *hearth_portal_open(void) {
    Portal *portal = calloc(1, sizeof(*portal));
    if (!portal) return NULL;
    int frames[2] = {-1, -1}, control[2] = {-1, -1};
    posix_spawn_file_actions_t actions;
    if (portal_pipe(frames) || portal_pipe(control) ||
        fcntl(frames[0], F_SETFL, O_NONBLOCK) < 0 ||
        posix_spawn_file_actions_init(&actions)) goto fail;
    char *const argv[] = {"/usr/bin/python3", "-I", "-c", (char *)portal_script, NULL};
    int failed = posix_spawn_file_actions_adddup2(&actions, control[0], STDIN_FILENO) ||
        posix_spawn_file_actions_adddup2(&actions, frames[1], STDOUT_FILENO) ||
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) ||
        posix_spawn_file_actions_addclosefrom_np(&actions, 3) ||
        posix_spawn(&portal->pid, argv[0], &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (failed) goto fail;
    close(control[0]);
    close(frames[1]);
    portal->frames = frames[0];
    portal->control = control[1];
    return portal;
fail:
    for (int i = 0; i < 2; i++) {
        if (frames[i] >= 0) close(frames[i]);
        if (control[i] >= 0) close(control[i]);
    }
    free(portal);
    return NULL;
}

static uint64_t portal_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int32_t hearth_portal_grab(void *handle, uint8_t *rgba, uint64_t len) {
    Portal *p = handle;
    if (!p || !rgba || len != sizeof(p->frame)) return 0;
    uint64_t deadline = portal_ms() + 20;
    while (p->fill < len) {
        ssize_t n = read(p->frames, p->frame + p->fill, len - p->fill);
        if (n > 0) {
            p->fill += (size_t)n;
            continue;
        }
        if (n == 0) return 0;
        if (errno == EINTR) continue;
        if (errno != EAGAIN) return 0;
        uint64_t now = portal_ms();
        if (!p->fill && p->repeat_at && now >= p->repeat_at) break;
        if (p->fill == 0 || now >= deadline) return -1;
        struct pollfd fd = {.fd = p->frames, .events = POLLIN};
        if (poll(&fd, 1, (int)(deadline - now)) < 0 && errno != EINTR) return 0;
    }
    memcpy(rgba, p->frame, len);
    p->fill = 0;
    p->repeat_at = portal_ms() + 1000;
    return 1;
}

void hearth_portal_close(void *handle) {
    Portal *p = handle;
    if (!p) return;
    close(p->control);
    close(p->frames);
    pid_t pid = p->pid;
    free(p);
    for (int i = 0; i < 30; i++) {
        pid_t result = waitpid(pid, NULL, WNOHANG);
        if (result == pid || (result < 0 && errno == ECHILD)) return;
        if (i == 20) kill(pid, SIGTERM);
        nanosleep(&(struct timespec){0, 5000000L}, NULL);
    }
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}
