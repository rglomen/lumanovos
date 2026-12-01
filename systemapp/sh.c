/* LumanovOS kabugu (lsh)
 *  - Boru hatti: cmd1 | cmd2 | cmd3
 *  - Yonlendirme: < giris, > cikis, >> ekle (tum komutlarda)
 *  - Komut gecmisi (Yukari/Asagi ok), Tab ile dosya/komut tamamlama
 *  - Degiskenler ($HOME, $USER, $PWD, export AD=DEGER) ve betik (.sh) calistirma */
#include "lum.h"

#define MAXARGS  32
#define MAXPIPE  8
#define LINE     384
#define HIST_MAX 20
#define ENV_MAX  16

static char hist[HIST_MAX][LINE];
static int nhist;
static struct { char k[24], v[96]; } vars[ENV_MAX];
static int nvars;
static char sh_home[64], sh_user[32];

static void set_var(const char *k, const char *v) {
    for (int i = 0; i < nvars; i++)
        if (!strcmp(vars[i].k, k)) { snprintf(vars[i].v, sizeof vars[0].v, "%s", v); return; }
    if (nvars >= ENV_MAX) return;
    snprintf(vars[nvars].k, sizeof vars[0].k, "%s", k);
    snprintf(vars[nvars].v, sizeof vars[0].v, "%s", v);
    nvars++;
}

static const char *get_var(const char *k) {
    static char cwd[LUM_PATH_MAX];
    if (!strcmp(k, "PWD")) { getcwd(cwd, sizeof cwd); return cwd; }
    for (int i = 0; i < nvars; i++) if (!strcmp(vars[i].k, k)) return vars[i].v;
    return "";
}

/* $DEG ve ~ genisletmesi */
static void expand_vars(const char *in, char *out, size_t max) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < max;) {
        if (in[i] == '~' && (i == 0 || in[i - 1] == ' ' || in[i - 1] == '=') &&
            (!in[i + 1] || in[i + 1] == '/' || in[i + 1] == ' ')) {
            const char *h = get_var("HOME");
            size_t l = strlen(h);
            if (o + l < max) { memcpy(out + o, h, l); o += l; }
            i++;
            continue;
        }
        if (in[i] == '$' && ((in[i + 1] >= 'A' && in[i + 1] <= 'Z') ||
                             (in[i + 1] >= 'a' && in[i + 1] <= 'z') || in[i + 1] == '_')) {
            i++;
            char key[24];
            int kl = 0;
            while (((in[i] >= 'A' && in[i] <= 'Z') || (in[i] >= 'a' && in[i] <= 'z') ||
                    (in[i] >= '0' && in[i] <= '9') || in[i] == '_') && kl < 23)
                key[kl++] = in[i++];
            key[kl] = '\0';
            const char *val = get_var(key);
            size_t l = strlen(val);
            if (o + l < max) { memcpy(out + o, val, l); o += l; }
            continue;
        }
        out[o++] = in[i++];
    }
    out[o] = '\0';
}

/* Tab tamamlama: ilk kelimedeyse /bin, degilse dizindeki dosyalar */
static void complete_word(char *buf, int *len, int max) {
    buf[*len] = '\0';
    int start = *len;
    while (start > 0 && buf[start - 1] != ' ') start--;
    bool first_word = true;
    for (int i = 0; i < start; i++) if (buf[i] != ' ') { first_word = false; break; }

    const char *tok = buf + start;
    const char *slash = strrchr(tok, '/');
    char dir[LUM_PATH_MAX], pref[64];
    if (slash) {
        size_t dl = (size_t)(slash - tok);
        if (dl == 0) strcpy(dir, "/");
        else { if (dl >= sizeof dir) return; memcpy(dir, tok, dl); dir[dl] = '\0'; }
        snprintf(pref, sizeof pref, "%s", slash + 1);
    } else if (first_word) {
        strcpy(dir, "/bin");
        snprintf(pref, sizeof pref, "%s", tok);
    } else {
        getcwd(dir, sizeof dir);
        snprintf(pref, sizeof pref, "%s", tok);
    }

    size_t pl = strlen(pref);
    char match[64] = "";
    uint32_t mtype = 0;
    int count = 0;
    struct lum_dirent e;
    for (int i = 0; readdir(dir, i, &e) > 0; i++) {
        if (!pl && e.name[0] == '.') continue;
        if (!strncmp(e.name, pref, pl)) {
            if (count == 0) { snprintf(match, sizeof match, "%s", e.name); mtype = e.type; }
            else {
                int k = 0;
                while (match[k] && match[k] == e.name[k]) k++;
                match[k] = '\0';
            }
            count++;
        }
    }
    if (count == 0) return;
    const char *add = match + pl;
    for (; *add && *len < max - 2; add++) {
        buf[(*len)++] = *add;
        putchar(*add);
    }
    if (count == 1) {
        char suf = (!first_word && mtype == FT_DIR) ? '/' : ' ';
        if (*len < max - 1) { buf[(*len)++] = suf; putchar(suf); }
    }
    buf[*len] = '\0';
}

static void replace_line(char *buf, int *len, const char *s) {
    while (*len > 0) {
        do (*len)--; while (*len && ((unsigned char)buf[*len] & 0xC0) == 0x80);
        write(1, "\b \b", 3);
    }
    *len = (int)strlen(s);
    if (*len >= LINE) *len = LINE - 1;
    memcpy(buf, s, (size_t)*len);
    buf[*len] = '\0';
    if (*len) write(1, buf, (size_t)*len);
}

static int sh_readline(char *buf, int max) {
    int len = 0, hpos = nhist;
    char saved[LINE] = "";
    for (;;) {
        int c = getchar();
        if (c < 0) return -1;
        if (c == '\n' || c == '\r') { putchar('\n'); buf[len] = '\0'; return len; }
        if (c == '\t') { complete_word(buf, &len, max); continue; }
        if (c == 27) {                      /* ANSI ok tuslari: ESC [ A/B */
            int c1 = getchar();
            if (c1 == '[') {
                int c2 = getchar();
                if (c2 == 'A' && hpos > 0) {
                    if (hpos == nhist) { buf[len] = '\0'; snprintf(saved, sizeof saved, "%s", buf); }
                    hpos--;
                    replace_line(buf, &len, hist[hpos]);
                } else if (c2 == 'B' && hpos < nhist) {
                    hpos++;
                    replace_line(buf, &len, hpos == nhist ? saved : hist[hpos]);
                }
            }
            continue;
        }
        if (c == '\b' || c == 127) {
            if (!len) continue;
            do len--; while (len && ((unsigned char)buf[len] & 0xC0) == 0x80);
            write(1, "\b \b", 3);
            continue;
        }
        if (((c >= 32 && c < 127) || c >= 0x80) && len < max - 1) {
            buf[len++] = (char)c;
            char ch = (char)c;
            write(1, &ch, 1);
        }
    }
}

static int tokenize(char *s, char **argv) {
    int argc = 0;
    char *p = s;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#' || argc >= MAXARGS - 1) break;
        if (*p == '"') {
            argv[argc++] = ++p;
            while (*p && *p != '"') p++;
            if (*p) *p++ = '\0';
        } else if (*p == '>' || *p == '<') {
            if (*p == '>' && p[1] == '>') {
                argv[argc++] = ">>";
                p += 2;
            } else {
                argv[argc++] = *p == '>' ? ">" : "<";
                p++;
            }
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '>' && *p != '<') p++;
            if (*p == '>' || *p == '<') {
                /* bitisik yonlendirme: echo merhaba>a.txt */
                char tmp = *p;
                *p = '\0';
                if (argc < MAXARGS - 1) {
                    if (tmp == '>' && p[1] == '>') { argv[argc++] = ">>"; p += 2; }
                    else { argv[argc++] = tmp == '>' ? ">" : "<"; p++; }
                }
                continue;
            }
            if (*p) *p++ = '\0';
        }
    }
    argv[argc] = 0;
    return argc;
}

static void do_help(int out_fd) {
    dprintf(out_fd, "Yerlesik komutlar: cd, pwd, echo, export, env, sync, clear, help, exit, reboot\n");
    dprintf(out_fd, "Ozellikler: cmd1 | cmd2, > cikis, >> ekle, < giris, &, Yukari/Asagi gecmis, Tab\n");
    dprintf(out_fd, "Programlar (/bin):\n ");
    struct lum_dirent e;
    int col = 1;
    for (int i = 0; readdir("/bin", i, &e) > 0; i++) {
        dprintf(out_fd, " %-10s", e.name);
        if (++col % 6 == 0) dprintf(out_fd, "\n ");
    }
    dprintf(out_fd, "\n");
}

static int run_script(const char *path);

/* Tek asamayi calistir: yerlesikse dogrudan out_fd'ye yazar, degilse surec baslatip pid dondurur */
static int start_stage(char *seg, int in_fd, int out_fd, bool bg, bool is_single) {
    char *raw[MAXARGS], *argv[MAXARGS];
    int rargc = tokenize(seg, raw);
    if (!rargc) return 0;

    int argc = 0;
    int r_in = -1, r_out = -1;
    for (int i = 0; i < rargc; i++) {
        if (!strcmp(raw[i], "<") && i + 1 < rargc) {
            if (r_in >= 0) close(r_in);
            r_in = open(raw[++i], O_RDONLY);
            if (r_in < 0) { printf("sh: %s: %s\n", raw[i], strerror(r_in)); return -1; }
        } else if ((!strcmp(raw[i], ">") || !strcmp(raw[i], ">>")) && i + 1 < rargc) {
            bool app = raw[i][1] == '>';
            if (r_out >= 0) close(r_out);
            r_out = open(raw[++i], O_WRONLY | O_CREAT | (app ? O_APPEND : O_TRUNC));
            if (r_out < 0) { printf("sh: %s: %s\n", raw[i], strerror(r_out)); if (r_in >= 0) close(r_in); return -1; }
        } else {
            argv[argc++] = raw[i];
        }
    }
    argv[argc] = 0;
    if (!argc) { if (r_in >= 0) close(r_in); if (r_out >= 0) close(r_out); return 0; }

    int use_in = r_in >= 0 ? r_in : in_fd;
    int use_out = r_out >= 0 ? r_out : out_fd;
    int pid = 0;

    /* Durum degistiren yerlesikler (tek asama) */
    if (is_single && !strcmp(argv[0], "cd")) {
        int r = chdir(argc > 1 ? argv[1] : sh_home);
        if (r < 0) printf("cd: %s: %s\n", argv[1], strerror(r));
        goto cleanup;
    }
    if (is_single && !strcmp(argv[0], "export")) {
        for (int i = 1; i < argc; i++) {
            char *eq = strchr(argv[i], '=');
            if (eq) { *eq = '\0'; set_var(argv[i], eq + 1); }
        }
        goto cleanup;
    }
    if (!strcmp(argv[0], "sync")) { sync(); goto cleanup; }
    if (!strcmp(argv[0], "clear")) { dprintf(use_out, "\033[2J\033[H"); goto cleanup; }
    if (!strcmp(argv[0], "reboot")) {
        sync();
        if (reboot() < 0 && wm_ctl(WMCTL_POWEROFF, 1) < 0)
            printf("reboot: izin yok (root degilsin ve masaustu calismiyor)\n");
        return 1;
    }
    if (!strcmp(argv[0], "pwd")) {
        char cwd[LUM_PATH_MAX];
        getcwd(cwd, sizeof cwd);
        dprintf(use_out, "%s\n", cwd);
        goto cleanup;
    }
    if (!strcmp(argv[0], "env")) {
        for (int i = 0; i < nvars; i++) dprintf(use_out, "%s=%s\n", vars[i].k, vars[i].v);
        dprintf(use_out, "PWD=%s\n", get_var("PWD"));
        goto cleanup;
    }
    if (!strcmp(argv[0], "help")) { do_help(use_out); goto cleanup; }
    if (!strcmp(argv[0], "echo")) {
        for (int i = 1; i < argc; i++) dprintf(use_out, "%s%s", i > 1 ? " " : "", argv[i]);
        dprintf(use_out, "\n");
        goto cleanup;
    }

    char path[LUM_PATH_MAX];
    if (strchr(argv[0], '/')) snprintf(path, sizeof path, "%s", argv[0]);
    else {
        /* arama yolu: /bin, sonra Linux programlari (/usr/bin, /usr/local/bin) */
        static const char *const dirs[] = { "/bin", "/usr/bin", "/usr/local/bin", 0 };
        snprintf(path, sizeof path, "/bin/%s", argv[0]);
        for (int d = 0; dirs[d]; d++) {
            char t[LUM_PATH_MAX];
            struct lum_stat st;
            snprintf(t, sizeof t, "%s/%s", dirs[d], argv[0]);
            if (stat(t, &st) == 0) { snprintf(path, sizeof path, "%s", t); break; }
        }
    }

    /* .sh uzantili betik dosyasi mi? */
    size_t pl = strlen(path);
    if (pl > 3 && !strcmp(path + pl - 3, ".sh")) {
        run_script(path);
        goto cleanup;
    }

    int fds[3] = {use_in, use_out, 2};
    pid = spawn_io(path, argv, bg ? SPAWN_DETACH : 0, fds);
    if (pid < 0) {
        if (pid == -E_NOENT) printf("%s: komut bulunamadi\n", argv[0]);
        else printf("%s: %s\n", argv[0], strerror(pid));
    }

cleanup:
    if (r_in >= 0) close(r_in);
    if (r_out >= 0) close(r_out);
    return pid;
}

static int last_status;                 /* son komutun cikis kodu ($?, &&, ||, sh -c) */

static bool exec_line(const char *raw_line) {
    char expanded[LINE];
    expand_vars(raw_line, expanded, sizeof expanded);

    char *p = expanded;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p || *p == '#') return true;
    if (!strcmp(p, "exit")) return false;

    /* Sonda '&' var mi? */
    bool bg = false;
    size_t l = strlen(p);
    while (l > 0 && (p[l - 1] == ' ' || p[l - 1] == '\t')) p[--l] = '\0';
    if (l > 1 && p[l - 1] == '&' && p[l - 2] == ' ') {
        bg = true;
        p[--l] = '\0';
    }

    /* '|' karakterlerine gore bol (tirnak icindekilere dokunma) */
    char *segs[MAXPIPE];
    int nseg = 0;
    segs[nseg++] = p;
    bool in_q = false;
    for (char *q = p; *q && nseg < MAXPIPE; q++) {
        if (*q == '"') in_q = !in_q;
        else if (*q == '|' && !in_q) { *q = '\0'; segs[nseg++] = q + 1; }
    }

    int pids[MAXPIPE], npid = 0;
    int prev_r = 0;
    for (int i = 0; i < nseg; i++) {
        int pfds[2] = {-1, -1};
        int out_fd = 1;
        if (i < nseg - 1) {
            if (pipe(pfds, 0) < 0) { printf("sh: pipe olusturulamadi\n"); break; }
            out_fd = pfds[1];
        }
        int pid = start_stage(segs[i], prev_r, out_fd, bg && (i == nseg - 1), nseg == 1);
        if (pfds[1] >= 0) close(pfds[1]);
        if (prev_r != 0) close(prev_r);
        prev_r = pfds[0] >= 0 ? pfds[0] : 0;
        if (pid > 0) pids[npid++] = pid;
    }
    if (prev_r != 0) close(prev_r);

    if (bg && npid > 0) {
        printf("[%d] arka planda calisiyor\n", pids[npid - 1]);
    } else {
        for (int i = 0; i < npid; i++) last_status = wait(pids[i]);
    }
    if (!npid && !bg) last_status = 127;
    return true;
}

/* "a; b", "a && b", "a || b": tirnak disindaki ayiricilara gore sirayla calistir */
static bool exec_list(const char *line) {
    char buf[LINE];
    snprintf(buf, sizeof buf, "%s", line);
    char *p = buf;
    int op = 0;                                 /* onceki ayirici: 0 ';', 1 '&&', 2 '||' */
    bool in_q = false;
    for (char *q = buf;; q++) {
        if (*q == '"') { in_q = !in_q; continue; }
        int next = -1, skip = 0;
        if (!*q) next = 0;
        else if (!in_q && *q == ';') { next = 0; skip = 1; }
        else if (!in_q && q[0] == '&' && q[1] == '&') { next = 1; skip = 2; }
        else if (!in_q && q[0] == '|' && q[1] == '|') { next = 2; skip = 2; }
        if (next < 0) continue;
        bool end = !*q;
        *q = '\0';
        bool run = op == 0 || (op == 1 && last_status == 0) || (op == 2 && last_status != 0);
        if (run && !exec_line(p)) return false;
        if (end) break;
        op = next;
        q += skip - 1;
        p = q + 1;
    }
    return true;
}

static int run_script(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { printf("sh: %s: %s\n", path, strerror(fd)); return -1; }
    char buf[2048];
    long n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    for (char *l = buf; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = '\0';
        if (!exec_list(l)) break;
        if (!e) break;
        l = e + 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    struct user u;
    snprintf(sh_home, sizeof sh_home, "%s", home_dir());
    snprintf(sh_user, sizeof sh_user, "%s", user_by_uid(getuid(), &u) == 0 ? u.name : "lumanov");
    set_var("HOME", sh_home);
    set_var("USER", sh_user);
    set_var("PATH", "/bin:/usr/bin:/sbin:/usr/sbin");

    int ai = 1;
    while (ai < argc && (!strcmp(argv[ai], "-l") || !strcmp(argv[ai], "-i") || !strcmp(argv[ai], "--login"))) ai++;
    if (ai < argc && !strcmp(argv[ai], "-c")) {         /* sh -c "komut" (su -c, system() ...) */
        if (ai + 1 >= argc) { printf("sh: -c: komut eksik\n"); return 2; }
        exec_list(argv[ai + 1]);
        return last_status;
    }
    if (ai < argc) return run_script(argv[ai]) < 0 ? 1 : 0;

    {   /* baslangic klasoru: devralinan (or. "Terminalde Ac"); kok dizindeyse ev dizini */
        char wd[LUM_PATH_MAX];
        if (getcwd(wd, sizeof wd) < 0 || !strcmp(wd, "/")) chdir(sh_home);
    }
    printf("\n\033[36mLumanovOS\033[0m kabuguna hos geldin! Komutlar icin 'help' yaz.\n\n");

    char line[LINE], cwd[LUM_PATH_MAX];
    for (;;) {
        getcwd(cwd, sizeof cwd);
        const char *disp = cwd;
        size_t hl = strlen(sh_home);
        char short_cwd[LUM_PATH_MAX];
        if (hl > 1 && !strncmp(cwd, sh_home, hl) && (!cwd[hl] || cwd[hl] == '/')) {
            snprintf(short_cwd, sizeof short_cwd, "~%s", cwd + hl);
            disp = short_cwd;
        }
        printf("\033[%sm%s\033[0m:\033[34m%s\033[0m%s ", getuid() == 0 ? "31" : "32", sh_user, disp, getuid() == 0 ? "#" : "$");
        if (sh_readline(line, sizeof line) < 0) return 0;
        if (!line[0]) continue;
        if (nhist == 0 || strcmp(hist[nhist - 1], line) != 0) {
            if (nhist == HIST_MAX) {
                memmove(hist[0], hist[1], (HIST_MAX - 1) * sizeof hist[0]);
                nhist--;
            }
            snprintf(hist[nhist++], LINE, "%s", line);
        }
        if (!exec_list(line)) return 0;
    }
}
