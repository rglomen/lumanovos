/* CMOS gercek zaman saati: acilista tarih/saati okur, sonra PIT ile ilerletir */
#include "drivers.h"
#include "io.h"

static uint64_t boot_unix, boot_tick;

static uint8_t cmos(uint8_t reg) {
    outb(0x70, reg);
    return inb(0x71);
}

static uint8_t bcd(uint8_t v) { return (uint8_t)((v & 0x0F) + (v >> 4) * 10); }

/* Howard Hinnant'in algoritmasi: takvim -> 1970'ten beri gun */
static int64_t days_from_civil(int64_t y, int64_t m, int64_t d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void rtc_init(void) {
    while (cmos(0x0A) & 0x80) {}            /* guncelleme bitsin */
    uint8_t s = cmos(0x00), mi = cmos(0x02), h = cmos(0x04);
    uint8_t d = cmos(0x07), mo = cmos(0x08), y = cmos(0x09);
    uint8_t regb = cmos(0x0B);
    bool pm = h & 0x80;
    h &= 0x7F;
    if (!(regb & 0x04)) {
        s = bcd(s); mi = bcd(mi); h = bcd(h); d = bcd(d); mo = bcd(mo); y = bcd(y);
    }
    if (!(regb & 0x02)) {                   /* 12 saat modu */
        if (pm && h != 12) h += 12;
        if (!pm && h == 12) h = 0;
    }
    boot_unix = (uint64_t)days_from_civil(2000 + y, mo, d) * 86400 + h * 3600u + mi * 60u + s;
    boot_tick = pit_ticks();
}

uint64_t time_boot(void) { return boot_unix; }

/* saati duzelt (NTP): acilis zamanini kaydir */
void time_set(uint64_t unix) {
    boot_unix = unix - (pit_ticks() - boot_tick) / pit_hz();
}

/* saat dilimi (saniye), Ayarlar'dan degisir; varsayilan Turkiye UTC+3 */
static int32_t tz = 3 * 3600;
int32_t time_tz(void) { return tz; }
void time_set_tz(int32_t s) { if (s >= -12 * 3600 && s <= 14 * 3600) tz = s; }
uint64_t time_now(void)  { return boot_unix + (pit_ticks() - boot_tick) / pit_hz(); }
