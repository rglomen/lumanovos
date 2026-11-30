#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "abi.h"

/* Acik dosya nesnesi (fd tablosundaki girdiler) */
enum {
    F_CONSOLE = 1, F_FILE = 2, F_PIPE_R = 3, F_PIPE_W = 4,
    F_DIR = 5, F_DEV_NULL = 6, F_DEV_ZERO = 7, F_DEV_URANDOM = 8,
    F_SOCK_TCP = 9, F_SOCK_UDP = 10, F_LUMPORT = 11, F_MEMBUF = 12,
    F_SOCKPAIR = 13, F_EPOLL = 14, F_EVENTFD = 15, F_TIMERFD = 16, F_USOCK = 17, F_USOCK_LISTEN = 18,
    F_SHMFILE = 19
};
struct file {
    int      kind;
    int      flags;
    int      refs;
    uint32_t ino;               /* F_SOCK_*: soket indeksi, F_LUMPORT: port id */
    uint64_t off;
    struct pipe *pipe;          /* F_SOCKPAIR: okuma borusu */
    struct pipe *pipe_w;        /* F_SOCKPAIR: yazma borusu */
    char    *membuf;
    uint32_t memlen;
    void    *priv;              /* F_EPOLL/F_EVENTFD/F_TIMERFD/F_USOCK*: ozel veri */
};

/* pipe.c */
int     pipe_create(struct file **r, struct file **w, bool nonblock_read);
int64_t pipe_read(struct file *f, char *buf, uint64_t len);
int64_t pipe_write(struct file *f, const char *buf, uint64_t len);
bool    pipe_readable(struct file *f);
bool    pipe_writable(struct file *f);
void    pipe_release(struct file *f);
struct pipe;
int     pipe_fd_push(struct pipe *p, struct file *f);       /* SCM_RIGHTS */
struct file *pipe_fd_take(struct pipe *p);
bool    pipe_fd_pending(struct pipe *p);
extern int usock_activity;

/* linux_abi.c: Unix soketleri (Linux surecleri ve yerel sunucular ortak) */
struct file *usock_listen(const char *name);               /* "/yol" ya da "@soyut" */
struct file *usock_accept(struct file *lf);                /* bekleyen yoksa 0 */
void    lx_file_release(struct file *f);

/* LumFS - tum yollar mutlak ve normalize edilmis olmalidir */
struct blkdev;
int     fs_mount(struct blkdev *dev);
bool    fs_is_live(void);
struct blkdev *fs_device(void);
int     fs_getattr(uint32_t ino, int *uid, int *mode);
int     fs_setattr(uint32_t ino, int uid, int mode);    /* -1 = degistirme */
bool    fs_mounted(void);
int     fs_resolve(const char *path, uint32_t *ino);
int     fs_stat_ino(uint32_t ino, struct lum_stat *st);
int64_t fs_read(uint32_t ino, uint64_t off, void *buf, uint64_t len);
int64_t fs_write(uint32_t ino, uint64_t off, const void *buf, uint64_t len);
int     fs_truncate(uint32_t ino);
int     fs_resize(uint32_t ino, uint64_t new_size);
int     fs_create(const char *path, int type, uint32_t *ino);
int     fs_unlink(const char *path);
int     fs_clone(const char *src, const char *dst);    /* CoW kopya */
int     fs_rename(const char *src, const char *dst);   /* sadece yol degisir */
int     fs_readdir(uint32_t dir, uint32_t index, struct lum_dirent *out);
void    fs_info(struct lum_fsinfo *out);
void    fs_sync(void);
