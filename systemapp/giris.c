/* Metin konsolu oturum acma programi (/bin/giris)
 * init (pid 1) tarafindan root olarak baslatilir; kullaniciyi dogrulayip
 * yetkisini dusurerek /bin/sh kabugunu calistirir. */
#include "lum.h"

static int read_secret(char *buf, int max) {
    int len = 0;
    for (;;) {
        int c = getchar();
        if (c < 0) return -1;
        if (c == '\n' || c == '\r') { putchar('\n'); buf[len] = '\0'; return len; }
        if (c == '\b' || c == 127) {
            if (!len) continue;
            do len--; while (len && ((unsigned char)buf[len] & 0xC0) == 0x80);
            write(1, "\b \b", 3);
            continue;
        }
        if (((c >= 32 && c < 127) || c >= 0x80) && len < max - 1) {
            buf[len++] = (char)c;
            putchar('*');
        }
    }
}

int main(void) {
    char motd[256];
    int fd = open("/etc/motd", O_RDONLY);
    if (fd >= 0) {
        long n = read(fd, motd, sizeof motd - 1);
        close(fd);
        if (n > 0) { motd[n] = '\0'; printf("\n%s", motd); }
    }

    for (;;) {
        char name[32], pw[64];
        printf("\nkullanici (Enter = lumanov): ");
        if (readline(name, sizeof name) < 0) return 0;
        if (!name[0]) strcpy(name, "lumanov");

        struct user u;
        if (!strcmp(name, "root")) {
            memset(&u, 0, sizeof u);
            strcpy(u.name, "root");
            u.uid = 0;
            strcpy(u.home, "/");
            u.admin = 1;
            if (!user_check_password("root", "")) {
                printf("parola: ");
                if (read_secret(pw, sizeof pw) < 0) return 0;
                if (!user_check_password("root", pw)) {
                    printf("Giris basarisiz.\n");
                    sleep_ms(600);
                    continue;
                }
            }
        } else {
            if (user_by_name(name, &u) < 0) {
                printf("Kullanici bulunamadi: %s\n", name);
                continue;
            }
            if (!user_check_password(u.name, "")) {
                printf("parola: ");
                if (read_secret(pw, sizeof pw) < 0) return 0;
                if (!user_check_password(u.name, pw)) {
                    printf("Parola yanlis.\n");
                    sleep_ms(600);
                    continue;
                }
            }
        }

        chdir(u.home);
        char *argv[] = {"sh", 0};
        int pid = spawn(LUM_BIN "sh", argv, u.uid ? (SPAWN_AS_UID | (u.uid << 16)) : 0);
        if (pid < 0) {
            printf("giris: kabuk baslatilamadi (%s)\n", strerror(pid));
            sleep_ms(1000);
            continue;
        }
        wait(pid);
        return 0;
    }
}
