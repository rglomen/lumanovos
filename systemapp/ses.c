/* ses - ses aygiti bilgisi ve sistem sesleri
 *   ses               aygit ve seviye
 *   ses cal <0-4>     acilis, bildirim, hata, cam, pit sesi
 *   ses seviye <0-100> */
#include "lum.h"

int main(int argc, char **argv) {
    static const char *names[] = {"acilis", "bildirim", "hata", "cam", "pit"};
    if (argc > 2 && !strcmp(argv[1], "cal")) {
        int id = atoi(argv[2]);
        if (sound_play(id) < 0) { printf("ses: aygit yok\n"); return 1; }
        printf("caliniyor: %s\n", names[id % 5]);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "seviye")) { sound_volume(atoi(argv[2])); }
    struct lum_soundinfo s;
    sound_info(&s);
    printf("Aygit : %s\nSeviye: %%%u%s\n", s.device, s.volume, s.muted ? " (sessiz)" : "");
    return 0;
}
