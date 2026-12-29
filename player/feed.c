/* Test only: feeds a clip to huiplayer. feed SOCKET CLIP SECONDS FPS JITTER_MS GAP(0|1) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
static uint64_t us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }
int main(int c, char **v) {
    if (c != 7) return 2;
    int fd = open(v[2], O_RDONLY); struct stat st; if (fd < 0 || fstat(fd, &st)) return 3;
    unsigned char *d = mmap(0, st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0); static uint32_t at[8192]; int n = 0;
    for (long i = 0; i + 5 < st.st_size && n < 8191; i++) if (!d[i] && !d[i+1] && !d[i+2] && d[i+3] == 1 && (d[i+4] & 31) == 9) at[n++] = i;
    at[n] = st.st_size;
    struct sockaddr_un a = {.sun_family = AF_UNIX}; strcpy(a.sun_path, v[1]);
    int s = socket(AF_UNIX, SOCK_STREAM, 0); if (connect(s, (void *)&a, sizeof a)) { perror("connect"); return 4; }
    int fps = atoi(v[4]), jitter = atoi(v[5]) * 1000, gap = atoi(v[6]), total = atoi(v[3]) * fps, asks = 0, ready = 0, skipping = 0;
    usleep(1500000); uint64_t base = us(); srand(7);
    for (int i = 0; i < total; i++) {
        uint64_t due = base + i * 1000000ull / fps + (jitter ? rand() % jitter : 0), now = us(); if (due > now) usleep(due - now);
        char r[16]; ssize_t g = recv(s, r, sizeof r, MSG_DONTWAIT); if (!g) { puts("player closed"); return 5; }
        for (ssize_t k = 0; k < g; k++) { if (r[k] == 'I') asks++; if (r[k] == 'R') ready++; }
        int k = i % n; uint32_t key = k % 120 == 0;
        if (gap && i % (fps * 4) == fps * 3) skipping = 1; // lost frames until the next keyframe, as on a bad network
        if (skipping && !key) continue;
        skipping = 0;
        struct { uint32_t b, k; uint64_t t; } h = {at[k+1] - at[k], key, us()};
        if (send(s, &h, sizeof h, MSG_NOSIGNAL) < 0 || send(s, d + at[k], h.b, MSG_NOSIGNAL) != (ssize_t)h.b) { puts("send failed"); return 6; }
    }
    usleep(200000); printf("fed %d ready=%d asks=%d\n", total, ready, asks); return 0;
}
