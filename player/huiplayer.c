/* SPDX-License-Identifier: GPL-3.0-or-later
 * Shows H.264 access units from the Moonlight bridge with the TV's own player.
 * huiplayer SOCKET UID   Started as root only to create the socket, then runs as the
 * browser's user without capabilities. One stream at a time, each in its own process.
 * In:  { u32 bytes, u32 keyframe, u64 receive time in us } + data.  Out: 'R' first frame shown, 'I' send a keyframe. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <grp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#define PLAYER_ID 313
#define MAX_FRAME (2u << 20)
#define RING 512
typedef void *Handle;
static int (*SysInit)(void), (*InjInit)(void), (*Open)(void *, Handle *), (*RegCb)(Handle, void *, void *);
static int (*SetCodec)(Handle, int, int, void *), (*SetRect)(Handle, void *), (*Start)(Handle), (*Stop)(Handle), (*Close)(Handle);
static int (*Write)(Handle, void *, unsigned, unsigned, uint64_t), (*GetPts)(Handle, uint64_t *);
static Handle handle;
static volatile int leaving, client = -1, shown;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct { uint64_t pts, received, arrived; } ring[RING];
static unsigned ring_at;
static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }
static void tell(char c) { if (send(client, &c, 1, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) {} }
static void on_alarm(int s) { static const char m[] = "PLAYER watchdog\n"; (void)s; if (write(1, m, sizeof m - 1)) {} _exit(9); }
static void on_term(int s) { (void)s; leaving = 1; if (client >= 0) shutdown(client, SHUT_RDWR); }
static int event(uint32_t h, uint32_t kind, uint32_t a, uint32_t b) {
    (void)h; (void)a; (void)b;
    printf("PLAYER event %u\n", kind);
    if (kind == 4) { shown = 1; tell('R'); }
    return 0;
}
static int order(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static void *watch(void *unused) { // Logs every 5 s what the player says it shows, compared with what came in.
    double full[512], own[512], gap = 0; int n = 0; uint64_t last = ~0ull, last_at = 0, tick = now_us(); unsigned in_before = 0;
    (void)unused;
    while (!leaving) {
        uint64_t pts = 0; int bad = GetPts(handle, &pts); uint64_t t = now_us();
        if (!bad && pts != last) {
            pthread_mutex_lock(&lock);
            for (unsigned i = 0; i < RING; i++) if (ring[i].received && ring[i].pts == pts) {
                if (n < 512) { full[n] = (t - ring[i].received) / 1000.0; own[n++] = (t - ring[i].arrived) / 1000.0; }
                break;
            }
            pthread_mutex_unlock(&lock);
            if (last_at && (t - last_at) / 1000.0 > gap) gap = (t - last_at) / 1000.0;
            last = pts; last_at = t;
        }
        if (t - tick >= 5000000) {
            unsigned in = ring_at;
            if (n) { qsort(full, n, sizeof *full, order); qsort(own, n, sizeof *own, order);
                printf("PLAYER 5s in=%u shown=%d delay=%.1f/%.1f player=%.1f/%.1f gap=%.0f\n", in - in_before, n, full[n / 2], full[n - 1], own[n / 2], own[n - 1], gap); }
            else printf("PLAYER 5s in=%u shown=0\n", in - in_before);
            fflush(stdout); in_before = in; n = 0; gap = 0; tick = t;
        }
        usleep(3000);
    }
    return 0;
}
static int take(void *to, size_t size) {
    char *p = to;
    while (size) {
        struct pollfd w = {.fd = client, .events = POLLIN};
        int r = poll(&w, 1, 1000);
        alarm(10);
        if (leaving) return 0;
        if (r < 0 && errno != EINTR) return 0;
        if (r <= 0) continue;
        ssize_t got = recv(client, p, size, 0);
        if (got <= 0) return 0;
        p += got; size -= got;
    }
    return 1;
}
static int step(const char *name, int result) { printf("PLAYER %s=%d\n", name, result); fflush(stdout); return result; }
static int play(void) {
    signal(SIGALRM, on_alarm); alarm(20);
    if (!dlopen("libesplayerplugin.so", RTLD_LAZY | RTLD_GLOBAL)) { printf("PLAYER %s\n", dlerror()); return 6; }
#define S(p, s) if (!(*(void **)&p = dlsym(RTLD_DEFAULT, "HUI_" s))) { printf("PLAYER missing " s "\n"); return 7; }
    S(SysInit, "SysInit") S(InjInit, "StreamInjectInit") S(Open, "StreamInjectOpen") S(RegCb, "StreamInjectRegisterCallback")
    S(SetCodec, "StreamInjectSetCodec") S(SetRect, "StreamInjectSetDisplayRect") S(Start, "StreamInjectStart") S(Stop, "StreamInjectStop")
    S(Close, "StreamInjectClose") S(Write, "StreamInjectWriteData") S(GetPts, "StreamInjectGetPts")
    if (step("sysinit", SysInit()) || step("init", InjInit())) return 8;
    unsigned char *data = malloc(MAX_FRAME); if (!data) return 8;
    int open = 0, code = 0, place = 0, need_key = 1, asked = 0, polling = 0; uint64_t last_pts = 0, epoch = 0; pthread_t watcher;
    unsigned failed = 0, dropped = 0; uint32_t rect[5] = {0, 0, 3840, 2160, 0}; // panel units, whatever the stream size
    for (;;) {
        struct { uint32_t bytes, key; uint64_t received; } head;
        if (!take(&head, sizeof head)) break;
        if (!head.bytes || head.bytes > MAX_FRAME) { code = 3; break; }
        if (!take(data, head.bytes)) break;
        if (need_key && !head.key) { dropped++; if (!asked) { asked = 1; tell('I'); } continue; }
        if (!open) { // Opened only when there is something to show.
            uint32_t p[18] = {0}, colour[3] = {0};
            p[1] = 2; p[5] = 2; p[16] = 1; // video, video only, low latency
            if (step("open", Open(p, &handle))) { code = 10; break; }
            open = 1;
            if (step("callback", RegCb(handle, event, 0)) || step("codec", SetCodec(handle, 1, 0, colour)) ||
                ((place = step("rect", SetRect(handle, rect)) ? 20 : 0), step("start", Start(handle)))) { code = 11; break; }
            epoch = now_us();
        }
        uint64_t arrived = now_us(), pts = (arrived - epoch) / 1000;
        if (pts <= last_pts && ring_at) pts = last_pts + 1;
        last_pts = pts;
        pthread_mutex_lock(&lock);
        ring[ring_at % RING].pts = pts; ring[ring_at % RING].received = head.received; ring[ring_at % RING].arrived = arrived; ring_at++;
        pthread_mutex_unlock(&lock);
        if (Write(handle, data, head.bytes, 0, pts)) { failed++; need_key = 1; asked = 1; tell('I'); if (failed > 100) { code = 12; break; } }
        else { need_key = 0; asked = 0; }
        // After an earlier stream the TV refuses to place the picture until it shows: try again then, on up to 20 frames.
        if (place && shown) place = step("rect again", SetRect(handle, rect)) ? place - 1 : 0;
        if (!polling) polling = !pthread_create(&watcher, 0, watch, 0);
    }
    leaving = 1; alarm(8); if (polling) pthread_join(watcher, 0);
    if (open) { step("stop", Stop(handle)); step("close", Close(handle)); }
    printf("PLAYER done frames=%u failed=%u dropped=%u code=%d\n", ring_at, failed, dropped, code); fflush(stdout);
    return code;
}
int main(int argc, char **argv) {
    struct sockaddr_un at = {.sun_family = AF_UNIX};
    if (argc != 3 || strlen(argv[1]) >= sizeof at.sun_path || geteuid()) return 2;
    uid_t allowed = atoi(argv[2]);
    strcpy(at.sun_path, argv[1]); unlink(argv[1]);
    int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (server < 0 || bind(server, (void *)&at, sizeof at) || chmod(argv[1], 0666) || listen(server, 1)) { perror("socket"); return 3; }
    gid_t g[] = {214,307,314,338,401,501,505,545,601,703,808,901,902,931,940,3010,3013,3015,3016,3017,3020,3022};
    if (setgroups(sizeof g / sizeof *g, g) || setgid(PLAYER_ID) || setuid(PLAYER_ID) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || !setuid(0)) return 5;
    signal(SIGPIPE, SIG_IGN); signal(SIGHUP, SIG_IGN);
    struct sigaction stop = {.sa_handler = on_term}; sigaction(SIGTERM, &stop, 0); // interrupts accept and waitpid
    printf("PLAYER ready\n"); fflush(stdout);
    while (!leaving) {
        int c = accept4(server, 0, 0, SOCK_CLOEXEC);
        if (c < 0) continue;
        struct ucred who; socklen_t size = sizeof who;
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &who, &size) || (who.uid != allowed && who.uid)) { close(c); continue; }
        fflush(stdout); if (ftruncate(1, 0)) {} // The log keeps the latest stream only.
        pid_t child = fork();
        if (!child) { close(server); client = c; prctl(PR_SET_PDEATHSIG, SIGTERM); _exit(play()); }
        close(c);
        int status = 0; while (child > 0 && waitpid(child, &status, 0) < 0 && errno == EINTR) if (leaving) kill(child, SIGTERM);
        printf("PLAYER stream ended status=%x\n", status); fflush(stdout);
    }
    return 0;
}
