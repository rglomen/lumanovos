/* host - DNS sorgusu */
#include "lum.h"

int main(int argc, char **argv) {
    if (argc < 2) { printf("kullanim: host <ad>\n"); return 1; }
    uint32_t ip;
    int r = net_resolve(argv[1], &ip);
    if (r < 0) { printf("host: %s bulunamadi (%s)\n", argv[1], strerror(r)); return 1; }
    char s[16];
    ip_to_str(ip, s);
    printf("%s -> %s\n", argv[1], s);
    return 0;
}
