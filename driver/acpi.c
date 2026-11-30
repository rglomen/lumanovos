/* ACPI: kapatma ve yeniden baslatma icin FADT + DSDT'deki \_S5 nesnesi.
 * Tam bir AML yorumlayicisi degil; \_S5 paketini dogrudan bayt duzeyinde okur
 * (hobi isletim sistemlerinde yaygin yontem). QEMU, VirtualBox, VMware ve
 * cogu gercek anakartta calisir; bulunamazsa bilinen portlar denenir. */
#include "drivers.h"
#include "boot.h"
#include "io.h"
#include "lib.h"

struct rsdp { char sig[8]; uint8_t csum; char oem[6]; uint8_t rev; uint32_t rsdt, len; uint64_t xsdt; } __attribute__((packed));
struct sdt  { char sig[4]; uint32_t len; uint8_t rev, csum; char oem[6], oemt[8]; uint32_t oemrev, creator, crev; } __attribute__((packed));

static bool ok;
static uint32_t pm1a, pm1b, smi_cmd;
static uint8_t acpi_enable_val;
static uint16_t slp_a, slp_b;
static uint8_t reset_space, reset_val;
static uint64_t reset_addr;
static bool reset_ok;
static uint32_t ncpus = 1;
static uint64_t lapic_base;
static uint8_t lapic_ids[32];
static int lapic_id_cnt;
static bool has_bat;

static void parse_madt(struct sdt *madt) {
    if (madt->len < sizeof *madt + 8) return;
    uint8_t *p = (uint8_t *)madt;
    lapic_base = *(uint32_t *)(p + sizeof *madt);
    uint32_t found = 0, off = (uint32_t)sizeof *madt + 8;
    lapic_id_cnt = 0;
    while (off + 2 <= madt->len) {
        uint8_t type = p[off], elen = p[off + 1];
        if (elen < 2 || off + elen > madt->len) break;
        if (type == 0 && elen >= 8 && (*(uint32_t *)(p + off + 4) & 3u)) {
            if (lapic_id_cnt < (int)ARRAY_SIZE(lapic_ids))
                lapic_ids[lapic_id_cnt++] = p[off + 3];
            found++;
        } else if (type == 5 && elen >= 12) {
            lapic_base = *(uint64_t *)(p + off + 4);
        }
        off += elen;
    }
    if (found > 0) ncpus = found;
}

static void scan_battery_aml(struct sdt *tbl) {
    uint8_t *p = (uint8_t *)tbl + sizeof *tbl, *end = (uint8_t *)tbl + tbl->len;
    for (uint8_t *q = p; q + 8 < end; q++) {
        if ((q[0] == 0x41 && q[1] == 0xD0 && q[2] == 0x0C && q[3] == 0x0A) || !memcmp(q, "PNP0C0A", 7)) {
            has_bat = true;
            return;
        }
    }
}

static int ec_read_byte(uint8_t reg) {
    uint8_t st = inb(0x66);
    if (st == 0xFF) return -1;
    for (int i = 0; i < 2000; i++) if (!(inb(0x66) & 2u)) goto ibf1;
    return -1;
ibf1:
    outb(0x66, 0x80);
    for (int i = 0; i < 2000; i++) if (!(inb(0x66) & 2u)) goto ibf2;
    return -1;
ibf2:
    outb(0x62, reg);
    for (int i = 0; i < 2000; i++) if (inb(0x66) & 1u) return inb(0x62);
    return -1;
}

static bool sum_ok(const void *p, uint32_t n) {
    uint8_t s = 0;
    for (uint32_t i = 0; i < n; i++) s += ((const uint8_t *)p)[i];
    return s == 0;
}

static struct rsdp *scan(uint64_t from, uint64_t len) {
    for (uint64_t a = from; a < from + len; a += 16)
        if (!memcmp((void *)a, "RSD PTR ", 8) && sum_ok((void *)a, 20)) return (struct rsdp *)a;
    return 0;
}

static struct sdt *table_ok(uint64_t a) {
    if (!a || a >= 0x100000000ULL) return 0;
    struct sdt *t = (struct sdt *)a;
    if (t->len < sizeof *t || t->len > 0x100000 || !sum_ok(t, t->len)) return 0;
    return t;
}

static void parse_s5(struct sdt *dsdt) {
    uint8_t *p = (uint8_t *)dsdt, *end = p + dsdt->len;
    for (uint8_t *q = p + sizeof *dsdt; q + 8 < end; q++) {
        if (memcmp(q, "_S5_", 4) || !(q[-1] == 0x08 || (q[-2] == 0x08 && q[-1] == '\\')) || q[4] != 0x12) continue;
        q += 5;
        q += ((*q & 0xC0) >> 6) + 1;            /* PkgLength */
        q++;                                    /* NumElements */
        if (*q == 0x0A) q++;                    /* BytePrefix */
        slp_a = (uint16_t)(*q++ << 10);
        if (*q == 0x0A) q++;
        slp_b = (uint16_t)(*q << 10);
        ok = true;
        return;
    }
}

void acpi_init(void) {
    struct rsdp *r = 0;
    if (g_boot_info && g_boot_info->rsdp_addr && g_boot_info->rsdp_addr < 0x100000000ULL) {
        struct rsdp *cand = (struct rsdp *)g_boot_info->rsdp_addr;
        if (!memcmp(cand->sig, "RSD PTR ", 8) && sum_ok(cand, 20)) r = cand;
    }
    if (!r) {
        uint64_t ebda = (uint64_t)(*(volatile uint16_t *)0x40E) << 4;
        r = (ebda >= 0x80000 && ebda < 0xA0000) ? scan(ebda, 1024) : 0;
    }
    if (!r) r = scan(0xE0000, 0x20000);
    if (!r) return;
    bool x = r->rev >= 2 && r->xsdt;
    struct sdt *root = table_ok(x ? r->xsdt : r->rsdt);
    if (!root) return;
    uint32_t n = (root->len - sizeof *root) / (x ? 8 : 4);
    uint8_t *ent = (uint8_t *)root + sizeof *root;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t a = x ? *(uint64_t *)(ent + i * 8) : *(uint32_t *)(ent + i * 4);
        struct sdt *t = table_ok(a);
        if (!t) continue;
        if (!memcmp(t->sig, "APIC", 4)) { parse_madt(t); continue; }
        if (!memcmp(t->sig, "SSDT", 4)) { scan_battery_aml(t); continue; }
        if (memcmp(t->sig, "FACP", 4)) continue;
        uint8_t *f = (uint8_t *)t;
        smi_cmd = *(uint32_t *)(f + 48);
        acpi_enable_val = f[52];
        pm1a = *(uint32_t *)(f + 64);
        pm1b = *(uint32_t *)(f + 68);
        if (t->len >= 129 && (*(uint32_t *)(f + 112) & (1u << 10))) {
            reset_space = f[116];
            reset_addr = *(uint64_t *)(f + 120);
            reset_val = f[128];
            reset_ok = reset_addr != 0;
        }
        uint64_t dsdt = *(uint32_t *)(f + 40);
        if (t->len >= 148 && *(uint64_t *)(f + 140)) dsdt = *(uint64_t *)(f + 140);
        struct sdt *d = table_ok(dsdt);
        if (d) {
            if (pm1a) parse_s5(d);
            scan_battery_aml(d);
        }
    }
}

bool acpi_available(void) { return ok; }
uint32_t acpi_cpu_count(void) { return ncpus; }
bool acpi_lapic_ok(void) { return lapic_base != 0; }
uint64_t acpi_lapic_addr(void) { return lapic_base; }
int acpi_lapic_ids(uint8_t *out, int max) {
    int n = lapic_id_cnt < max ? lapic_id_cnt : max;
    for (int i = 0; i < n; i++) out[i] = lapic_ids[i];
    return n;
}

void acpi_battery_info(uint32_t *present, uint32_t *percent, uint32_t *charging) {
    *present = has_bat ? 1u : 0u;
    *percent = 100u;
    *charging = 1u;
    if (!has_bat) return;
    int cap = ec_read_byte(0x2A);
    int st  = ec_read_byte(0x21);
    if (cap >= 0 && cap <= 100) *percent = (uint32_t)cap;
    if (st >= 0) *charging = (st & 2) ? 1u : 0u;
}

void acpi_poweroff(void) {
    cpu_cli();
    if (ok) {
        if (smi_cmd && acpi_enable_val && !(inw((uint16_t)pm1a) & 1)) {
            outb((uint16_t)smi_cmd, acpi_enable_val);
            for (int i = 0; i < 3000000 && !(inw((uint16_t)pm1a) & 1); i++) io_wait();
        }
        outw((uint16_t)pm1a, slp_a | (1 << 13));
        if (pm1b) outw((uint16_t)pm1b, slp_b | (1 << 13));
        for (int i = 0; i < 1000000; i++) io_wait();
    }
    outw(0x604, 0x2000);                        /* QEMU */
    outw(0xB004, 0x2000);                       /* Bochs / eski QEMU */
    outw(0x4004, 0x3400);                       /* VirtualBox */
    for (;;) cpu_hlt();
}

void acpi_reboot(void) {
    cpu_cli();
    if (reset_ok) {
        if (reset_space == 1) outb((uint16_t)reset_addr, reset_val);
        else if (reset_space == 0 && reset_addr < 0x100000000ULL) *(volatile uint8_t *)reset_addr = reset_val;
        for (int i = 0; i < 100000; i++) io_wait();
    }
    for (int i = 0; i < 100000 && (inb(0x64) & 2); i++) {}
    outb(0x64, 0xFE);                           /* klavye denetleyicisi */
    for (int i = 0; i < 100000; i++) io_wait();
    outb(0xCF9, 0x02);                          /* PCI reset kontrol yazmaci */
    outb(0xCF9, 0x06);
    for (int i = 0; i < 100000; i++) io_wait();
    struct { uint16_t lim; uint64_t base; } __attribute__((packed)) z = {0, 0};
    __asm__ volatile("lidt %0; int $3" :: "m"(z));      /* son care: uclu hata */
    for (;;) cpu_hlt();
}
