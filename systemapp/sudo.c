/* sudo - komutu yonetici (root) haklariyla calistir
 *
 *   sudo komut [arguman...]
 *   sudo -i            root kabugu
 *
 * Linux tabaninda setuid-root kurulur (/bin/sudo, 4755). Yalnizca "sudo"
 * grubundaki kullanicilar (yoneticiler) kendi parolalariyla kullanabilir.
 * Komut temiz bir ortamla calisir (LD_* vb. aktarilmaz). */
#include "lum.h"

static const char *const keep[] = {"DISPLAY=", "LANG=", "TERM=", "COLUMNS=", "LINES=", "TZ=", 0};

static int ask(const char *user, char *pw, size_t n) {
    printf("[sudo] %s parolası: ", user);
    int echo_off = lx_echo(0, 0) == 0;
    size_t k = 0;
    char ch;
    for (;;) {
        long r = read(0, &ch, 1);
        if (r <= 0) { if (!k) { if (echo_off) lx_echo(0, 1); printf("\n"); return -1; } break; }
        if (ch == '\n' || ch == '\r') break;
        if ((ch == '\b' || ch == 127) && k) { k--; continue; }
        if (k + 1 < n) pw[k++] = ch;
    }
    pw[k] = '\0';
    if (echo_off) lx_echo(0, 1);
    printf("\n");
    return 0;
}

static bool find_cmd(const char *name, char *out, size_t n) {
    if (strchr(name, '/')) { snprintf(out, n, "%s", name); return true; }
    static const char *const dirs[] = {"/bin", "/usr/bin", "/sbin", "/usr/sbin", "/usr/local/bin", 0};
    for (int i = 0; dirs[i]; i++) {
        struct lum_stat st;
        snprintf(out, n, "%s/%s", dirs[i], name);
        if (stat(out, &st) == 0 && st.type == FT_FILE) return true;
    }
    return false;
}

int main(int argc, char **argv) {
    char **envp = lx_environ();
    if (argc < 2) {
        printf("kullanım: sudo komut [argüman...]   |   sudo -i (root kabuğu)\n");
        return 1;
    }
    if (geteuid() != 0) {
        printf("sudo: bu sistemde kullanılamıyor (setuid root değil)\n");
        return 1;
    }
    int ruid = getuid();
    struct user u;
    if (user_by_uid(ruid, &u) < 0) { printf("sudo: kullanıcı bulunamadı (uid %d)\n", ruid); return 1; }
    if (ruid != 0) {
        if (!u.admin) {
            printf("sudo: %s yönetici değil (sudo grubunda değil). Bu işlem için bir yöneticiye başvur.\n", u.name);
            return 1;
        }
        if (!user_check_password(u.name, "")) {
            bool ok = false;
            for (int t = 0; t < 3 && !ok; t++) {
                char pw[128];
                if (ask(u.name, pw, sizeof pw) < 0) return 1;
                ok = user_check_password(u.name, pw);
                memset(pw, 0, sizeof pw);
                if (!ok) { sleep_ms(1500); printf("Üzgünüm, tekrar deneyin.\n"); }
            }
            if (!ok) { printf("sudo: 3 hatalı parola denemesi\n"); return 1; }
        }
    }
    char path[LUM_PATH_MAX];
    char *shell_argv[] = {"sh", 0};
    char **cmd = argv + 1;
    if (!strcmp(argv[1], "-i") || !strcmp(argv[1], "-s")) cmd = shell_argv;
    if (!find_cmd(cmd[0], path, sizeof path)) { printf("sudo: %s: komut bulunamadı\n", cmd[0]); return 127; }

    static char *env[16];
    int k = 0;
    env[k++] = "PATH=/bin:/usr/bin:/sbin:/usr/sbin";
    env[k++] = "HOME=/root";
    env[k++] = "USER=root";
    env[k++] = "LOGNAME=root";
    env[k++] = "SHELL=/bin/sh";
    static char sudo_user[48];
    snprintf(sudo_user, sizeof sudo_user, "SUDO_USER=%s", u.name);
    env[k++] = sudo_user;
    for (char **e = envp; e && *e && k < 15; e++)
        for (int i = 0; keep[i]; i++) if (!strncmp(*e, keep[i], strlen(keep[i]))) { env[k++] = *e; break; }
    env[k] = 0;

    int g0 = 0;
    if (lx_set_ids(0, 0, 1, &g0) < 0) { printf("sudo: kimlik değiştirilemedi\n"); return 1; }
    if (cmd == shell_argv) chdir("/root");
    int r = lx_execve(path, cmd, env);
    printf("sudo: %s: %s\n", path, strerror(r));
    return 126;
}
