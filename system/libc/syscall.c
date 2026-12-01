/* Sistem cagrisi sarmalayicilari: int 0x80 */
#include "lum.h"

static inline long sc(long n, long a, long b, long c) {
    long r;
    __asm__ volatile("int $0x80"
                     : "=a"(r)
                     : "a"(n), "D"(a), "S"(b), "d"(c)
                     : "memory");
    return r;
}

static inline long sc4(long n, long a, long b, long c, long d) {
    long r;
    register long r10 __asm__("r10") = d;
    __asm__ volatile("int $0x80"
                     : "=a"(r)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10)
                     : "memory");
    return r;
}

int main(int argc, char **argv);

/* r10 = 0: cocuk, stdio'yu ebeveynden devralir */
int spawn(const char *p, char *const argv[], int flags) { return (int)sc4(SYS_SPAWN, (long)p, (long)argv, flags, 0); }

__attribute__((noreturn)) void __libc_start(int argc, char **argv) {
    exit(main(argc, argv));
}

__attribute__((noreturn)) void exit(int code) {
    sc(SYS_EXIT, code, 0, 0);
    for (;;) {}
}

long write(int fd, const void *buf, size_t len) { return sc(SYS_WRITE, fd, (long)buf, (long)len); }
long read(int fd, void *buf, size_t len)        { return sc(SYS_READ, fd, (long)buf, (long)len); }
int  open(const char *path, int flags)          { return (int)sc(SYS_OPEN, (long)path, flags, 0); }
int  close(int fd)                              { return (int)sc(SYS_CLOSE, fd, 0, 0); }
int  dup2(int oldfd, int newfd)                 { return (int)sc(SYS_DUP2, oldfd, newfd, 0); }
void sync(void)                                 { sc(SYS_SYNC, 0, 0, 0); }
long seek(int fd, long off, int whence)         { return sc(SYS_SEEK, fd, off, whence); }

int  wait(int pid)                              { return (int)sc(SYS_WAIT, pid, 0, 0); }
int  getpid(void)                               { return (int)sc(SYS_GETPID, 0, 0, 0); }
void sleep_ms(uint64_t ms)                      { sc(SYS_SLEEP, (long)ms, 0, 0); }
void *sbrk(long incr)                           { return (void *)sc(SYS_SBRK, incr, 0, 0); }
int  readdir(const char *p, int i, struct lum_dirent *e) { return (int)sc(SYS_READDIR, (long)p, i, (long)e); }
int  mkdir(const char *p)                       { return (int)sc(SYS_MKDIR, (long)p, 0, 0); }
int  unlink(const char *p)                      { return (int)sc(SYS_UNLINK, (long)p, 0, 0); }
int  clone(const char *s, const char *d)        { return (int)sc(SYS_CLONE, (long)s, (long)d, 0); }
int  rename(const char *s, const char *d)       { return (int)sc(SYS_RENAME, (long)s, (long)d, 0); }
int  stat(const char *p, struct lum_stat *st)   { return (int)sc(SYS_STAT, (long)p, (long)st, 0); }
int  chdir(const char *p)                       { return (int)sc(SYS_CHDIR, (long)p, 0, 0); }
int  getcwd(char *buf, size_t len)              { return (int)sc(SYS_GETCWD, (long)buf, (long)len, 0); }
int  sysinfo(struct lum_sysinfo *si)            { return (int)sc(SYS_SYSINFO, (long)si, 0, 0); }
int  ps(struct lum_procinfo *b, int max)        { return (int)sc(SYS_PS, (long)b, max, 0); }
void clear_screen(void)                         { sc(SYS_CLEAR, 0, 0, 0); }
int  reboot(void)                               { return (int)sc(SYS_REBOOT, 0, 0, 0); }
int  kill(int pid)                              { return (int)sc(SYS_KILL, pid, 0, 0); }
uint64_t time(void)                             { return (uint64_t)sc(SYS_TIME, 0, 0, 0); }
int  fsinfo(struct lum_fsinfo *fi)              { return (int)sc(SYS_FSINFO, (long)fi, 0, 0); }
int  spawn_io(const char *p, char *const argv[], int flags, const int fds[3]) {
    return (int)sc4(SYS_SPAWN, (long)p, (long)argv, flags, (long)fds);
}
int  pipe(int fds[2], int flags)                { return (int)sc(SYS_PIPE, (long)fds, flags, 0); }
int  get_font(void *buf4096)                    { return (int)sc(SYS_FONT, (long)buf4096, 0, 0); }
long net_call(long op, long a, long b, long c) { return sc4(SYS_NET, op, a, b, c); }
int  net_info(struct lum_netinfo *n)       { return (int)net_call(NET_INFO, (long)n, 0, 0); }
int  net_dhcp(void)                        { return (int)net_call(NET_DHCP, 0, 0, 0); }
long net_ping(uint32_t ip, long timeout)   { return net_call(NET_PING, ip, timeout, 0); }
int  net_resolve(const char *n, uint32_t *ip) { return (int)net_call(NET_RESOLVE, (long)n, (long)ip, 0); }
long net_ntp(void)                         { return net_call(NET_NTP, 0, 0, 0); }
int  tcp_open(uint32_t ip, int port)       { return (int)net_call(NET_TCP_OPEN, ip, port, 0); }
long tcp_send(int s, const void *b, long n) { return net_call(NET_TCP_SEND, s, (long)b, n); }
long tcp_recv(int s, void *b, long n)      { return net_call(NET_TCP_RECV, s, (long)b, n); }
int  tcp_close(int s)                      { return (int)net_call(NET_TCP_CLOSE, s, 0, 0); }
int  tcp_listen(int port)                  { return (int)net_call(NET_TCP_LISTEN, port, 0, 0); }
int  tcp_accept(int s, long timeout_ms)    { return (int)net_call(NET_TCP_ACCEPT, s, timeout_ms, 0); }
long tcp_poll(int s)                       { return net_call(NET_TCP_POLL, s, 0, 0); }
long sound_call(long op, long a)           { return sc(SYS_SOUND, op, a, 0); }
int  sound_play_pcm(const void *data, uint32_t bytes, uint32_t rate, int channels, int bits) {
    struct lum_pcm p = {(uint64_t)data, bytes, rate, (uint32_t)channels, (uint32_t)bits};
    return (int)sc(SYS_SOUND, SND_PLAY_PCM, (long)&p, 0);
}
void sound_stop(void)                      { sc(SYS_SOUND, SND_STOP, 0, 0); }
long sound_status_ms(void)                 { return sc(SYS_SOUND, SND_STATUS, 0, 0); }
int  getrandom(void *buf, size_t len)      { return (int)sc(SYS_GETRANDOM, (long)buf, (long)len, 0); }
int radio_list(struct lum_radio *r, int max) { return (int)sc(SYS_RADIO, 0, (long)r, max); }
int usock_listen(const char *name) { return (int)sc(SYS_USOCK, USOCK_LISTEN, (long)name, 0); }
int usock_accept(int fd) { return (int)sc(SYS_USOCK, USOCK_ACCEPT, fd, 0); }
long usock_read(int fd, void *buf, long len) { return sc4(SYS_USOCK, USOCK_READ, fd, (long)buf, len); }
long usock_write(int fd, const void *buf, long len) { return sc4(SYS_USOCK, USOCK_WRITE, fd, (long)buf, len); }
void usock_wait(long ms) { sc(SYS_USOCK, USOCK_WAIT, ms, 0); }
int radio_scan(void) { return (int)sc(SYS_RADIO, 1, 0, 0); }
int devlist(struct lum_devinfo *d, int max) { return (int)sc(SYS_DEVLIST, (long)d, max, 0); }

/* ---- IPC, aygitlar, kullanicilar */
long shm_create(uint64_t size)              { return sc(SYS_SHM, SHM_CREATE, (long)size, 0); }
void *shm_map(long id)                      { long r = sc(SYS_SHM, SHM_MAP, id, 0); return r < 0 ? 0 : (void *)r; }
int  blk_list(struct lum_blkinfo *b, int max)  { return (int)sc(SYS_BLK, BLK_OP_LIST, (long)b, max); }
int  blk_io(int write, struct lum_blkio *io)   { return (int)sc(SYS_BLK, write ? BLK_OP_WRITE : BLK_OP_READ, (long)io, 0); }
void *shm_map_linux_sz(long shmid, unsigned long *size) { long r = sc(SYS_SHM, SHM_MAP_LX, shmid, (long)size); return r < 0 ? 0 : (void *)r; }
int  shm_unmap(void *addr)                  { return (int)sc(SYS_SHM, SHM_UNMAP, (long)addr, 0); }
int  shm_free(long id)                      { return (int)sc(SYS_SHM, SHM_FREE, id, 0); }
int  shm_grant(long id, int pid)            { return (int)sc(SYS_SHM, SHM_GRANT, id, pid); }
int  port_create(const char *name)          { return (int)sc4(SYS_PORT, PORT_CREATE, (long)name, 0, 0); }
int  port_lookup(const char *name)          { return (int)sc4(SYS_PORT, PORT_LOOKUP, (long)name, 0, 0); }
int  port_send(int port, struct lum_msg *m) { return (int)sc4(SYS_PORT, PORT_SEND, port, (long)m, 0); }
int  port_recv(int port, struct lum_msg *m, long timeout_ms) { return (int)sc4(SYS_PORT, PORT_RECV, port, (long)m, timeout_ms); }
int  port_destroy(int port)                 { return (int)sc4(SYS_PORT, PORT_DESTROY, port, 0, 0); }
int  port_watch(int port)                   { return (int)sc4(SYS_PORT, PORT_WATCH, port, 0, 0); }
int  fb_info(struct lum_fbinfo *i)          { return (int)sc(SYS_FB, FB_INFO, (long)i, 0); }
void *fb_map(void)                          { long r = sc(SYS_FB, FB_MAP, 0, 0); return r < 0 ? 0 : (void *)r; }
int  fb_setmode(int w, int h)               { return (int)sc(SYS_FB, FB_SETMODE, w, h); }
int  fb_release(void)                       { return (int)sc(SYS_FB, FB_RELEASE, 0, 0); }
void fb_damage(int x, int y, int w, int h)  { (void)x; (void)y; (void)w; (void)h; }
int  input_claim(int port)                  { return (int)sc(SYS_INPUT, INPUT_CLAIM, port, 0); }
const void *fb_map_ro(long old_pages)       { long r = sc(SYS_FB, FB_MAP_RO, old_pages, 0); return r < 0 ? 0 : (const void *)r; }
int  input_inject(const struct lum_input *e) { return (int)sc(SYS_INPUT, INPUT_INJECT, (long)e, 0); }
int  sysctl(int op, long v)                 { return (int)sc(SYS_SYSCTL, op, v, 0); }
int  getuid(void)                           { return (int)sc(SYS_GETUID, 0, 0, 0); }
int  geteuid(void)                          { return getuid(); }
char **lx_environ(void)                     { return 0; }
int  lx_setenv(const char *kv)               { (void)kv; return -E_NOSYS; }
void *lx_fbdev_map(int *w, int *h, int *pitch, int *bpp, uint64_t *ident, uint64_t *size) {
    (void)w; (void)h; (void)pitch; (void)bpp; (void)ident; (void)size; return 0;
}
void lx_fbdev_unmap(void *p, uint64_t size) { (void)p; (void)size; }
uint64_t lx_fbdev_ident(void) { return 0; }
void lx_console_graphics(int on) { (void)on; }
int  wifi_arayuz(char *out, int n) { (void)out; (void)n; return -E_NOSYS; }
int  wifi_durum(struct lum_wifi_durum *d) { memset(d, 0, sizeof *d); return -E_NOSYS; }
int  wifi_tara(void) { return -E_NOSYS; }
int  wifi_liste(struct lum_wifi_ag *out, int max) { (void)out; (void)max; return -E_NOSYS; }
int  wifi_baglan(const char *ssid, const char *parola) { (void)ssid; (void)parola; return -E_NOSYS; }
int  wifi_kes(void) { return -E_NOSYS; }
int  wifi_unut(const char *ssid) { (void)ssid; return -E_NOSYS; }
int  lx_execve(const char *p, char *const argv[], char *const envp[]) { (void)p; (void)argv; (void)envp; return -E_NOSYS; }
int  lx_set_ids(int uid, int gid, int ngroups, const int *groups) { (void)gid; (void)ngroups; (void)groups; return setuid(uid); }
int  lx_echo(int fd, int on) { (void)fd; (void)on; return -E_NOSYS; }
int  setuid(int uid)                        { return (int)sc(SYS_SETUID, uid, 0, 0); }
int  chmod(const char *p, int mode)         { return (int)sc(SYS_CHMOD, (long)p, mode, 0); }
int  chown(const char *p, int uid)          { return (int)sc(SYS_CHOWN, (long)p, uid, 0); }
uint64_t uptime_ms(void)                    { return (uint64_t)sc(SYS_UPTIME, 0, 0, 0); }
