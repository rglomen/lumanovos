/* PS/2 klavye (IRQ1, scancode set 1) + ortak giris tamponu.
 *  - Metin modu: US duzeni, ASCII -> kabuk giris tamponu
 *  - Masaustu  : Turkce Q duzeni, Unicode -> pencere yoneticisi */
#include "drivers.h"
#include "arch.h"
#include "io.h"
#include "task.h"
#include "wm.h"

#define INPUT_BUF 256

static volatile char buf[INPUT_BUF];
static volatile uint32_t head, tail;
static bool shift, ctrl, alt, altgr, caps, ext;
static bool layout_us;                  /* masaustunde Ingilizce (ABD) duzeni */

static const char keymap[58] = {
    0, 27, '1','2','3','4','5','6','7','8','9','0','-','=','\b','\t',
    'q','w','e','r','t','y','u','i','o','p','[',']','\n', 0,
    'a','s','d','f','g','h','j','k','l',';','\'','`', 0, '\\',
    'z','x','c','v','b','n','m',',','.','/', 0, '*', 0, ' ',
};
static const char keymap_shift[58] = {
    0, 27, '!','@','#','$','%','^','&','*','(',')','_','+','\b','\t',
    'Q','W','E','R','T','Y','U','I','O','P','{','}','\n', 0,
    'A','S','D','F','G','H','J','K','L',':','"','~', 0, '|',
    'Z','X','C','V','B','N','M','<','>','?', 0, '*', 0, ' ',
};

/* Turkce Q (Unicode). 0x56 = '<' tusu ayrica islenir. */
static const uint16_t tr_map[58] = {
    0, 0, '1','2','3','4','5','6','7','8','9','0','*','-', 0, 0,
    'q','w','e','r','t','y','u',0x131,'o','p',0x11F,0xFC, 0, 0,
    'a','s','d','f','g','h','j','k','l',0x15F,'i','"', 0, ',',
    'z','x','c','v','b','n','m',0xF6,0xE7,'.', 0, '*', 0, ' ',
};
static const uint16_t tr_shift[58] = {
    0, 0, '!','\'','^','+','%','&','/','(',')','=','?','_', 0, 0,
    'Q','W','E','R','T','Y','U','I','O','P',0x11E,0xDC, 0, 0,
    'A','S','D','F','G','H','J','K','L',0x15E,0x130,0xE9, 0, ';',
    'Z','X','C','V','B','N','M',0xD6,0xC7,':', 0, '*', 0, ' ',
};
/* AltGr ile: @ # $ { [ ] } \ | ~ */
static uint16_t tr_altgr(uint8_t code) {
    switch (code) {
    case 0x10: return '@'; case 0x04: return '#'; case 0x05: return '$';
    case 0x08: return '{'; case 0x09: return '['; case 0x0A: return ']';
    case 0x0B: return '}'; case 0x0C: return '\\'; case 0x0D: return '|';
    case 0x1B: return '~'; case 0x56: return '|';
    default: return 0;
    }
}

static int input_wait;   /* bekleme kanali olarak adresi kullanilir */

void *input_chan(void) { return &input_wait; }

/* Kesme baglaminda cagrilir (klavye ve seri port) */
void input_push(char c) {
    if (c == 3) { sched_interrupt_fg(); return; }   /* Ctrl+C */
    uint32_t next = (head + 1) % INPUT_BUF;
    if (next == tail) return;           /* tampon dolu: dusur */
    buf[head] = c;
    head = next;
    task_wakeup(&input_wait);
}

bool input_try_getchar(char *c) {
    if (head == tail) return false;
    *c = buf[tail];
    tail = (tail + 1) % INPUT_BUF;
    return true;
}

char input_getchar(void) {
    for (;;) {
        __asm__ volatile("cli");
        char c;
        if (input_try_getchar(&c)) return c;
        if (sched_running()) task_block(&input_wait);
        else __asm__ volatile("sti; hlt");
    }
}

static bool is_letter(uint32_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == 0x131 || c == 0x130 ||
           c == 0x11F || c == 0x11E || c == 0xFC || c == 0xDC || c == 0x15F || c == 0x15E ||
           c == 0xF6 || c == 0xD6 || c == 0xE7 || c == 0xC7 || c == 'i' || c == 'I';
}

static void gui_key(uint8_t code, bool extended) {
    uint32_t mods = (shift ? MOD_SHIFT : 0) | (ctrl ? MOD_CTRL : 0) | (alt ? MOD_ALT : 0);
    if (extended) {
        uint32_t k = 0;
        switch (code) {
        case 0x48: k = KEY_UP; break;    case 0x50: k = KEY_DOWN; break;
        case 0x4B: k = KEY_LEFT; break;  case 0x4D: k = KEY_RIGHT; break;
        case 0x53: k = KEY_DELETE; break; case 0x47: k = KEY_HOME; break;
        case 0x4F: k = KEY_END; break;   case 0x1C: k = KEY_ENTER; break;
        case 0x35: wm_key_event(KEY_CHAR, '/', mods); return;
        case 0x49: k = KEY_PGUP; break;  case 0x51: k = KEY_PGDN; break;
        }
        if (k) wm_key_event(k, 0, mods);
        return;
    }
    switch (code) {
    case 0x01: wm_key_event(KEY_ESC, 0, mods); return;
    case 0x0E: wm_key_event(KEY_BACKSPACE, 0, mods); return;
    case 0x0F: wm_key_event(KEY_TAB, 0, mods); return;
    case 0x1C: wm_key_event(KEY_ENTER, 0, mods); return;
    case 0x57: wm_key_event(KEY_F11, 0, mods); return;
    case 0x58: wm_key_event(KEY_F12, 0, mods); return;
    }
    if (code >= 0x3B && code <= 0x44) { wm_key_event(KEY_F1 + (uint32_t)(code - 0x3B), 0, mods); return; }
    uint32_t ch = 0;
    if (layout_us) {
        if (code < sizeof keymap) {
            char c = shift ? keymap_shift[code] : keymap[code];
            if (caps && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) c ^= 0x20;
            if (c >= 32) wm_key_event(KEY_CHAR, (uint32_t)c, mods);
        } else if (code == 0x56) wm_key_event(KEY_CHAR, shift ? '|' : '\\', mods);
        return;
    }
    if (altgr) ch = tr_altgr(code);
    else if (code == 0x56) ch = shift ? '>' : '<';
    else if (code < sizeof tr_map / sizeof tr_map[0]) {
        uint32_t base = tr_map[code];
        bool up = shift;
        if (caps && is_letter(base)) up = !up;
        ch = up ? tr_shift[code] : base;
    }
    if (ch) wm_key_event(KEY_CHAR, ch, mods);
}

/* Set 1 tarama kodu isle: PS/2 kesmesi ve USB klavye (HID -> set 1 cevirisi) ortak yolu.
 * Kesmeler kapaliyken cagrilmalidir. */
void keyboard_scancode(uint8_t sc) {
    if (sc == 0xE0) { ext = true; return; }
    bool was_ext = ext;
    ext = false;

    bool release = sc & 0x80;
    uint8_t code = sc & 0x7F;
    if (code == 0x2A || code == 0x36) { shift = !release; return; }
    if (code == 0x1D) { ctrl = !release; return; }
    if (code == 0x38) { if (was_ext) altgr = !release; else alt = !release; return; }
    if (code == 0x3A) { if (!release) caps = !caps; return; }
    if (release) return;

    if (wm_active()) { gui_key(code, was_ext); return; }

    if (was_ext || code >= sizeof(keymap)) return;  /* metin modunda ok tuslari yok */
    char c = shift ? keymap_shift[code] : keymap[code];
    if (!c) return;
    if (caps && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) c ^= 0x20;
    if (ctrl && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) c &= 0x1F;
    input_push(c);
}

void keyboard_set_layout(int us) { layout_us = us != 0; }

/* tus tekrari: PS/2 klavyeye "typematic" komutu, USB icin yazilim tekrari */
void keyboard_set_repeat(int delay_ms, int rate_cps) {
    static const uint8_t rates10[32] = {255, 255, 240, 218, 200, 185, 171, 160, 150, 133, 120, 109, 100, 92, 86, 80,
                                        75, 67, 60, 55, 50, 46, 43, 40, 37, 33, 30, 27, 25, 23, 21, 20};
    int d = delay_ms / 250 - 1;
    if (d < 0) d = 0;
    if (d > 3) d = 3;
    int r = 31;
    for (int i = 0; i < 32; i++) if (rates10[i] <= rate_cps * 10 + 5) { r = i; break; }
    static int last = -1;
    int val = d << 5 | r;
    if (ps2_present() && val != last) {
        last = val;
        for (int i = 0; i < 10000 && (inb(0x64) & 2); i++) {}
        outb(0x60, 0xF3);
        for (int i = 0; i < 10000 && (inb(0x64) & 2); i++) {}
        outb(0x60, (uint8_t)val);
    }
    usb_hid_set_repeat(delay_ms, rate_cps);
}

/* i8042 cikis tamponunu tamamen bosalt; her bayti durum bitine gore (AUX = fare)
 * dogru surucuye ver. Kesmeler kenar tetiklemeli oldugundan okunmamis bir bayt
 * kalirsa yeni kesme gelmez ve girdi tamamen durur: PIT de bunu bekci olarak cagirir. */
void ps2_drain(void) {
    static bool have;
    if (!have) { if (!ps2_present()) return; have = true; }
    for (int i = 0; i < 32; i++) {
        uint8_t st = inb(0x64);
        if (!(st & 1)) break;
        uint8_t b = inb(0x60);
        if (st & 0x20) mouse_byte(b);
        else keyboard_scancode(b);
    }
}

static void keyboard_irq(struct regs *r) {
    (void)r;
    ps2_drain();
}

/* PS/2 denetleyicisi (8042) var mi? Yeni PC'lerde olmayabilir: durum
 * portu 0xFF okunur. O durumda klavye USB'den gelir. */
bool ps2_present(void) { return inb(0x64) != 0xFF; }

void keyboard_init(void) {
    if (!ps2_present()) return;
    for (int i = 0; i < 64 && (inb(0x64) & 1); i++) inb(0x60);    /* eski veriyi temizle */
    irq_register(1, keyboard_irq);
    pic_unmask(1);
}
