/* LumanovOS Linux katmani testi: AF_UNIX (soyut + yol), epoll, eventfd, timerfd, is parcacigi */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <time.h>

static int ok = 1;
#define CHECK(c, m) do { if (!(c)) { printf("HATA: %s\n", m); ok = 0; } else printf("tamam: %s\n", m); } while (0)

static void *server(void *arg) {
    int l = *(int *)arg;
    int c = accept(l, 0, 0);
    char b[64];
    int n = (int)read(c, b, sizeof b);
    for (int i = 0; i < n; i++) if (b[i] >= 'a' && b[i] <= 'z') b[i] -= 32;
    write(c, b, n);
    /* buyuk veri: 1 MB */
    static char big[1 << 20];
    long got = 0;
    while (got < (long)sizeof big) { long r = read(c, big + got, sizeof big - got); if (r <= 0) break; got += r; }
    long sum = 0;
    for (long i = 0; i < got; i++) sum += (unsigned char)big[i];
    write(c, &sum, sizeof sum);
    close(c);
    return 0;
}

int main(void) {
    /* soyut adli dinleyici */
    int l = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path, "\0lumtest", 8);
    CHECK(bind(l, (struct sockaddr *)&a, 2 + 8) == 0, "bind (soyut ad)");
    CHECK(listen(l, 4) == 0, "listen");
    pthread_t t;
    pthread_create(&t, 0, server, &l);
    int c = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(connect(c, (struct sockaddr *)&a, 2 + 8) == 0, "connect");
    write(c, "merhaba x11", 11);
    char b[64] = {0};
    int n = (int)read(c, b, sizeof b);
    CHECK(n == 11 && !memcmp(b, "MERHABA X11", 11), "unix soket istek/yanit");
    static char big[1 << 20];
    long sum = 0;
    for (long i = 0; i < (long)sizeof big; i++) { big[i] = (char)(i * 7); sum += (unsigned char)big[i]; }
    long w = 0;
    while (w < (long)sizeof big) { long r = write(c, big + w, sizeof big - w); if (r <= 0) break; w += r; }
    long rs = 0;
    read(c, &rs, sizeof rs);
    CHECK(rs == sum, "1 MB aktarim + saglama");
    pthread_join(t, 0);

    /* epoll + eventfd + timerfd */
    int ep = epoll_create1(0), e = eventfd(0, EFD_NONBLOCK), tf = timerfd_create(CLOCK_MONOTONIC, 0);
    struct epoll_event ev = { .events = EPOLLIN, .data.u32 = 1 };
    epoll_ctl(ep, EPOLL_CTL_ADD, e, &ev);
    ev.data.u32 = 2;
    epoll_ctl(ep, EPOLL_CTL_ADD, tf, &ev);
    struct epoll_event out[4];
    CHECK(epoll_wait(ep, out, 4, 0) == 0, "epoll bos");
    uint64_t one = 3;
    write(e, &one, 8);
    int k = epoll_wait(ep, out, 4, 100);
    CHECK(k == 1 && out[0].data.u32 == 1, "epoll eventfd olayi");
    uint64_t v = 0;
    read(e, &v, 8);
    CHECK(v == 3, "eventfd deger");
    struct itimerspec its = { .it_value = { 0, 50 * 1000000 }, .it_interval = { 0, 50 * 1000000 } };
    timerfd_settime(tf, 0, &its, 0);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    k = epoll_wait(ep, out, 4, 1000);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK(k == 1 && out[0].data.u32 == 2 && ms >= 30 && ms < 300, "timerfd epoll ile (~50 ms)");
    read(tf, &v, 8);
    CHECK(v >= 1, "timerfd sayac");
    printf(ok ? "EV TESTI BASARILI\n" : "EV TESTI BASARISIZ\n");
    return !ok;
}
