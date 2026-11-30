/* grep - metin icinde desen arama (boru hatti ya da dosya)
 * Kullanim: grep [-i] [-n] desen [dosya...] */
#include "lum.h"

static bool opt_i, opt_n;

static char lo(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static bool match_at(const char *s, const char *p) {
    for (; *p; s++, p++) {
        if (!*s) return false;
        if (opt_i ? lo(*s) != lo(*p) : *s != *p) return false;
    }
    return true;
}

static bool has_pattern(const char *line, const char *pat) {
    if (!*pat) return true;
    for (const char *s = line; *s; s++)
        if (match_at(s, pat)) return true;
    return false;
}

static void grep_fd(int fd, const char *pat, const char *prefix) {
    char buf[512], line[512];
    int lpos = 0, lno = 0;
    long n;
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        for (long i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\r') continue;
            if (c == '\n' || lpos >= (int)sizeof line - 1) {
                line[lpos] = '\0';
                lno++;
                if (has_pattern(line, pat)) {
                    if (prefix) printf("%s:", prefix);
                    if (opt_n) printf("%d:", lno);
                    printf("%s\n", line);
                }
                lpos = 0;
            } else {
                line[lpos++] = c;
            }
        }
    }
    if (lpos > 0) {
        line[lpos] = '\0';
        lno++;
        if (has_pattern(line, pat)) {
            if (prefix) printf("%s:", prefix);
            if (opt_n) printf("%d:", lno);
            printf("%s\n", line);
        }
    }
}

int main(int argc, char **argv) {
    int argi = 1;
    while (argi < argc && argv[argi][0] == '-' && argv[argi][1]) {
        for (const char *f = argv[argi] + 1; *f; f++) {
            if (*f == 'i') opt_i = true;
            else if (*f == 'n') opt_n = true;
        }
        argi++;
    }
    if (argi >= argc) {
        printf("kullanim: grep [-i] [-n] desen [dosya...]\n");
        return 1;
    }
    const char *pat = argv[argi++];
    if (argi >= argc) {
        grep_fd(0, pat, 0);
        return 0;
    }
    bool multi = (argc - argi) > 1;
    for (; argi < argc; argi++) {
        int fd = open(argv[argi], O_RDONLY);
        if (fd < 0) { printf("grep: %s: %s\n", argv[argi], strerror(fd)); continue; }
        grep_fd(fd, pat, multi ? argv[argi] : 0);
        close(fd);
    }
    return 0;
}
