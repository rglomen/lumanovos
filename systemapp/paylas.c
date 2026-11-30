/* paylas - ekran paylasimi (VNC sunucusu)
 *   paylas            durum
 *   paylas ac <parola> | paylas ac   (kayitli parolayla)
 *   paylas kapat */
#include "lum.h"

int main(int argc, char **argv) {
    char addr[128];
    long r;
    if (argc >= 2 && !strcmp(argv[1], "ac")) r = wm_ctl_str(WMCTL_SHARING, 1, argc >= 3 ? argv[2] : "", addr, sizeof addr);
    else if (argc >= 2 && !strcmp(argv[1], "kapat")) r = wm_ctl_str(WMCTL_SHARING, 0, "", addr, sizeof addr);
    else if (argc >= 2) { printf("kullanim: paylas [ac <parola> | kapat]\n"); return 1; }
    else r = wm_ctl_str(WMCTL_SHARING, -1, "", addr, sizeof addr);
    if (r == -E_PERM) { printf("paylas: yalnizca yonetici degistirebilir\n"); return 1; }
    if (r == -E_INVAL) { printf("paylas: parola 4-32 karakter olmali\n"); return 1; }
    if (r < 0) { printf("paylas: pencere sunucusuna ulasilamadi (%s)\n", strerror((int)r)); return 1; }
    printf("Ekran paylasimi: %s%s\n", r & SHARE_ON ? "ACIK" : "kapali",
           (r & SHARE_ON) && !(r & SHARE_RUNNING) ? " (sunucu baslatiliyor)" : "");
    if (r & SHARE_ON) printf("  adres : vnc://%s\n", addr);
    printf("  parola: %s\n", r & SHARE_HAS_PW ? "belirlendi" : "yok");
    return 0;
}
