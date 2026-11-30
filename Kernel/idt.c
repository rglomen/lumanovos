/* Interrupt Descriptor Table + CPU istisnalari + IRQ + syscall dagitimi */
#include "arch.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"
#include "smp.h"
#include "task.h"
#include "wm.h"

struct idt_entry {
    uint16_t off_lo;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  attr;
    uint16_t off_mid;
    uint32_t off_hi;
    uint32_t zero;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct idt_ptr idtp;
static irq_handler_t irq_handlers[16];

extern uint64_t isr_stub_table[48];
extern void isr_stub_128(void);
extern void isr_stub_240(void);
extern void isr_stub_241(void);
extern void isr_stub_242(void);
extern void isr_stub_255(void);

static const char *exception_names[32] = {
    "Sifira bolme (#DE)", "Debug (#DB)", "NMI", "Breakpoint (#BP)",
    "Overflow (#OF)", "Bound Range (#BR)", "Gecersiz komut (#UD)", "Aygit yok (#NM)",
    "Double Fault (#DF)", "Coprocessor Segment", "Gecersiz TSS (#TS)", "Segment yok (#NP)",
    "Yigin hatasi (#SS)", "Genel koruma hatasi (#GP)", "Sayfa hatasi (#PF)", "Ayrilmis",
    "x87 FPU (#MF)", "Hizalama (#AC)", "Machine Check (#MC)", "SIMD (#XM)",
    "Sanallastirma (#VE)", "Control Protection (#CP)", "Ayrilmis", "Ayrilmis",
    "Ayrilmis", "Ayrilmis", "Ayrilmis", "Ayrilmis",
    "Hypervisor (#HV)", "VMM Communication (#VC)", "Guvenlik (#SX)", "Ayrilmis",
};

static void idt_set_gate(int n, uint64_t handler, uint8_t attr, uint8_t ist) {
    idt[n].off_lo   = handler & 0xFFFF;
    idt[n].selector = 0x08;
    idt[n].ist      = ist;
    idt[n].attr     = attr;
    idt[n].off_mid  = (handler >> 16) & 0xFFFF;
    idt[n].off_hi   = (uint32_t)(handler >> 32);
    idt[n].zero     = 0;
}

void idt_init(void) {
    for (int i = 0; i < 48; i++)
        idt_set_gate(i, isr_stub_table[i], 0x8E, i == 8 ? 1 : 0);   /* #DF -> IST1 */
    idt_set_gate(0x80, (uint64_t)isr_stub_128, 0xEE, 0);             /* ring 3 cagirabilir */
    idt_set_gate(VEC_LAPIC_TIMER, (uint64_t)isr_stub_240, 0x8E, 0);
    idt_set_gate(VEC_IPI_RESCHED, (uint64_t)isr_stub_241, 0x8E, 0);
    idt_set_gate(VEC_IPI_TLB,     (uint64_t)isr_stub_242, 0x8E, 0);
    idt_set_gate(VEC_LAPIC_SPUR,  (uint64_t)isr_stub_255, 0x8E, 0);
    idtp.limit = sizeof(idt) - 1;
    idtp.base = (uint64_t)idt;
    __asm__ volatile("lidt %0" :: "m"(idtp));
}

void idt_load(void) {
    __asm__ volatile("lidt %0" :: "m"(idtp));
}

void irq_register(uint8_t irq, irq_handler_t handler) {
    if (irq < 16) irq_handlers[irq] = handler;
}

static void dump_regs(struct regs *r) {
    kprintf("RIP=%016lx  CS=%04lx  RFLAGS=%016lx\n", r->rip, r->cs, r->rflags);
    kprintf("RSP=%016lx  SS=%04lx  ERR=%016lx\n", r->rsp, r->ss, r->err_code);
    kprintf("RAX=%016lx RBX=%016lx RCX=%016lx\n", r->rax, r->rbx, r->rcx);
    kprintf("RDX=%016lx RSI=%016lx RDI=%016lx\n", r->rdx, r->rsi, r->rdi);
    kprintf("CR2=%016lx CR3=%016lx\n", read_cr2(), read_cr3());
}

static void handle_exception(struct regs *r) {
    if (r->int_no == 3) {
        kprintf("[istisna] Breakpoint @ %016lx - devam ediliyor\n", r->rip);
        return;
    }
    uint64_t cr2 = read_cr2();
    /* Talep uzerine eslenen anonim sayfalar (PTE_LAZY) */
    if (r->int_no == 14 && !(r->err_code & 1) && current && current->is_user &&
        cr2 >= USER_BASE && cr2 < USER_END) {
        if (vmm_handle_lazy_fault(current->cr3, cr2) == 0) return;
    }
    /* Kullanici yigini otomatik buyume (demand paging: 4 MB'a kadar) */
    if (r->int_no == 14 && !(r->err_code & 1) && current && current->is_user &&
        cr2 >= USER_STACK_TOP - (uint64_t)USER_STACK_MAX * PAGE_SIZE && cr2 < USER_STACK_TOP) {
        if (vmm_alloc_page(current->cr3, cr2) == 0) return;
    }
    bool from_user = r->cs & 3;
    /* kernel, syscall sirasinda bozuk bir kullanici isaretcisine dokunduysa */
    bool user_ptr = r->int_no == 14 && current && current->is_user && cr2 >= USER_BASE && cr2 < USER_END;
    if (from_user || user_ptr) {
        kprintf("\n[kernel] '%s' (pid %d) sonlandirildi: %s, adres %016lx, rip %016lx\n",
                current->name, current->pid, exception_names[r->int_no], cr2, r->rip);
        if (current->is_linux) {
            extern void lx_describe_addr(uint64_t cr3, uint64_t a);
            kprintf("[kernel]   rsp %016lx rax %lx rbx %lx rcx %lx rdx %lx rsi %lx rdi %lx\n",
                    r->rsp, r->rax, r->rbx, r->rcx, r->rdx, r->rsi, r->rdi);
            lx_describe_addr(current->cr3, r->rip);
            /* yigindaki donus adresleri (kaba geri izleme) */
            uint64_t *sp = (uint64_t *)r->rsp; int shown = 0;
            for (int i = 0; i < 256 && shown < 8; i++) {
                uint64_t v;
                if (!vmm_is_mapped(current->cr3, (uint64_t)(sp + i))) break;
                v = sp[i];
                if (v >= 0x200000000000ULL && v < 0x300000000000ULL) { lx_describe_addr(current->cr3, v); shown++; }
            }
        }
        wm_app_crashed(current->name, exception_names[r->int_no]);
        if (current->is_linux) task_exit_group(139);
        task_exit(139);
    }
    vga_set_color(VGA_WHITE, VGA_RED);
    kprintf("\n!!! CPU ISTISNASI %u: %s\n", (unsigned)r->int_no, exception_names[r->int_no]);
    dump_regs(r);
    panic("islenmeyen kernel istisnasi");
}

extern void linux_syscall_dispatch(struct regs *r);

void isr_handler(struct regs *r) {
    if (r->int_no == 0x80) {
        kernel_lock();
        syscall_dispatch(r);
        kernel_unlock();
    } else if (r->int_no == 0x81) {
        kernel_lock();
        linux_syscall_dispatch(r);
        kernel_unlock();
    } else if (r->int_no < 32) {
        kernel_lock();
        handle_exception(r);
        kernel_unlock();
    } else if (r->int_no < 48) {
        uint8_t irq = (uint8_t)(r->int_no - 32);
        if (pic_is_spurious(irq)) return;
        pic_eoi(irq);
        if (irq == 0) pit_tick_early();
        kernel_lock();
        if (irq_handlers[irq]) irq_handlers[irq](r);
        kernel_unlock();
        sched_irq_exit(r);
    } else if (r->int_no >= VEC_LAPIC_TIMER) {
        smp_handle_ipi(r);
    }
    /* kullanici moduna donerken: oldurulmus mu? */
    if ((r->cs & 3) && current && current->killed) task_exit(130);
}
