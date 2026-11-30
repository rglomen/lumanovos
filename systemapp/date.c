/* date - tarih ve saat (Turkiye, UTC+3) */
#include "lum.h"

int main(void) {
    static const char *days[] = {"Pazar", "Pazartesi", "Sali", "Carsamba", "Persembe", "Cuma", "Cumartesi"};
    static const char *months[] = {"", "Ocak", "Subat", "Mart", "Nisan", "Mayis", "Haziran",
                                   "Temmuz", "Agustos", "Eylul", "Ekim", "Kasim", "Aralik"};
    struct tm_lite tm;
    time_to_tm(time() + TZ_OFFSET, &tm);
    printf("%d %s %d %s, %02d:%02d:%02d (TRT)\n", tm.day, months[tm.mon], tm.year, days[tm.wday],
           tm.hour, tm.min, tm.sec);
    return 0;
}
