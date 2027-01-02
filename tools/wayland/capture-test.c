#define _GNU_SOURCE
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint64_t hearth_screen_list(uint8_t *, uint64_t);
uint64_t hearth_screen_open(uint64_t);
int32_t hearth_screen_grab(uint64_t, uint8_t *, uint64_t);
void hearth_screen_close(uint64_t);

static uint8_t rgba[1280 * 720 * 4];

static double seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void fail(const char *message)
{
    fprintf(stderr, "FAIL %s\n", message);
    exit(1);
}

static uint64_t open_choice(void)
{
    uint8_t sources[16384];
    uint64_t id;
    if (hearth_screen_list(sources, sizeof(sources)) < 12) fail("no source listed");
    memcpy(&id, sources, sizeof(id));
    uint64_t handle = hearth_screen_open(id);
    if (!handle) fail("could not open the portal");
    return handle;
}

static int32_t wait_for(uint64_t handle, double limit)
{
    double end = seconds() + limit;
    int32_t result;
    while ((result = hearth_screen_grab(handle, rgba, sizeof(rgba))) == -1 && seconds() < end) usleep(5000);
    return result;
}

static const uint8_t *pixel(int x, int y)
{
    return rgba + (y * 1280 + x) * 4;
}

static int is_color(const uint8_t *p, const char *hex)
{
    unsigned r, g, b;
    if (sscanf(hex, "%2x%2x%2x", &r, &g, &b) != 3) fail("bad expected colour");
    return abs(p[0] - (int)r) < 4 && abs(p[1] - (int)g) < 4 && abs(p[2] - (int)b) < 4 && p[3] == 255;
}

static void expect_corners(uint64_t handle, int half_width, char **colors)
{
    double end = seconds() + 8;
    int x[] = {640 - half_width + 60, 640 + half_width - 60};
    while (seconds() < end) {
        if (wait_for(handle, 2) == 0) fail("sharing stopped early");
        if (is_color(pixel(x[0], 60), colors[0]) && is_color(pixel(x[1], 60), colors[1]) &&
            is_color(pixel(x[0], 660), colors[2]) && is_color(pixel(x[1], 660), colors[3]) &&
            (half_width == 640 || is_color(pixel(620 - half_width, 360), "000000"))) return;
    }
    for (int i = 0; i < 4; i++) {
        const uint8_t *p = pixel(x[i % 2], i < 2 ? 60 : 660);
        fprintf(stderr, "corner %d is %02x%02x%02x, expected %s\n", i, p[0], p[1], p[2], colors[i]);
    }
    fail("wrong picture");
}

static int open_files(void)
{
    int count = 0;
    DIR *directory = opendir("/proc/self/fd");
    while (readdir(directory)) count++;
    closedir(directory);
    return count;
}

static void close_quickly(uint64_t handle)
{
    double start = seconds();
    hearth_screen_close(handle);
    double took = seconds() - start;
    if (took > 0.5) fail("closing took more than half a second");
    printf("closed in %.0f ms\n", took * 1000);
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    const char *mode = argv[1];
    if (!strcmp(mode, "corners") && argc == 7) {
        uint64_t handle = open_choice();
        expect_corners(handle, atoi(argv[2]), argv + 3);
        close_quickly(handle);
    } else if (!strcmp(mode, "resized") && argc == 8) {
        uint64_t handle = open_choice();
        expect_corners(handle, atoi(argv[2]), argv + 4);
        printf("sharing\n");
        fflush(stdout);
        expect_corners(handle, atoi(argv[3]), argv + 4);
        close_quickly(handle);
    } else if (!strcmp(mode, "stalled")) {
        uint64_t handle = open_choice();
        if (wait_for(handle, 12) != 0) fail("a share that never started did not end");
        close_quickly(handle);
    } else if (!strcmp(mode, "motion")) {
        uint64_t handle = open_choice();
        if (wait_for(handle, 8) != 1) fail("no first frame");
        int frames = 0, changed = 0;
        uint32_t last = 0;
        for (double end = seconds() + 3; seconds() < end; usleep(66000)) {
            if (hearth_screen_grab(handle, rgba, sizeof(rgba)) != 1) continue;
            uint32_t hash = 2166136261u;
            for (size_t i = 0; i < sizeof(rgba); i += 997) hash = (hash ^ rgba[i]) * 16777619u;
            frames++;
            changed += hash != last;
            last = hash;
        }
        printf("%d frames, %d different, in 3 seconds\n", frames, changed);
        if (changed < 30) fail("the picture did not keep moving");
        close_quickly(handle);
    } else if (!strcmp(mode, "still")) {
        uint64_t handle = open_choice();
        if (wait_for(handle, 8) != 1) fail("no first frame");
        if (wait_for(handle, 3) != 1) fail("a still picture was not repeated");
        close_quickly(handle);
    } else if (!strcmp(mode, "refused")) {
        uint64_t handle = open_choice();
        if (wait_for(handle, 8) != 0) fail("a refused choice did not end sharing");
        close_quickly(handle);
    } else if (!strcmp(mode, "pending")) {
        uint64_t handle = open_choice();
        if (wait_for(handle, 1.5) != -1) fail("sharing did not wait for a choice");
        close_quickly(handle);
    } else if (!strcmp(mode, "revoked")) {
        uint64_t handle = open_choice();
        if (wait_for(handle, 8) != 1) fail("no first frame");
        printf("sharing\n");
        fflush(stdout);
        double end = seconds() + 10;
        int32_t result = 1;
        while (result && seconds() < end) {
            result = hearth_screen_grab(handle, rgba, sizeof(rgba));
            usleep(5000);
        }
        if (result) fail("sharing continued after its source disappeared");
        close_quickly(handle);
    } else if (!strcmp(mode, "repeat")) {
        int before = 0;
        for (int i = 0; i < 12; i++) {
            uint64_t handle = open_choice();
            double start = seconds();
            int32_t result = wait_for(handle, 8);
            if (result != 1) {
                fprintf(stderr, "attempt %d returned %d after %.1f s\n", i, result, seconds() - start);
                fail("no frame after reopening");
            }
            hearth_screen_close(handle);
            if (i == 1) before = open_files();
        }
        printf("open files: %d then %d\n", before, open_files());
        if (open_files() > before) fail("reopening leaks files");
    } else {
        return 2;
    }
    printf("PASS %s\n", mode);
}
