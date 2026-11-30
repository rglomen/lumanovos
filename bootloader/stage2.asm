; =============================================================================
;  LumanovOS - Stage 2 Bootloader
;   1. Acilis menusu (Enter: masaustu, T: metin modu)
;   2. BIOS fontunu kopyala, A20 hattini ac, E820 ile RAM haritasini cikar
;   3. Kernel'i diskten 0x20000'e oku
;   4. LumFS bolumunu RAM'e oku (16 MB'a) - kernel diski kendi suruculeriyle
;      bulamazsa (USB bellek, CD...) "canli mod"da bu kopyayi kullanir
;   5. VESA BIOS (VBE) ile dogrusal framebuffer'li grafik moduna gec
;      (QEMU, VirtualBox, VMware ve gercek PC'lerde ortak yol)
;   6. 32-bit Protected Mode -> kernel'i 1 MB'a tasi -> sayfalama -> Long Mode
;   7. kernel'e atla (RDI = boot_info adresi)
; =============================================================================
[bits 16]
[org 0x7E00]

%ifndef KERNEL_SECTORS
  %error "KERNEL_SECTORS tanimlanmali (Makefile verir)"
%endif
%if KERNEL_SECTORS > 760
  %error "Kernel cok buyuk: gecici yukleme alani asildi"
%endif

BOOTINFO        equ 0x5000
BI_MMAP_COUNT   equ BOOTINFO + 4
BI_KSECT        equ BOOTINFO + 8
BI_DRIVE        equ BOOTINFO + 12
BI_FONT         equ BOOTINFO + 16
BI_FB_ADDR      equ BOOTINFO + 24
BI_FB_W         equ BOOTINFO + 32
BI_FB_H         equ BOOTINFO + 36
BI_FB_PITCH     equ BOOTINFO + 40
BI_FB_BPP       equ BOOTINFO + 44
BI_RD_ADDR      equ BOOTINFO + 48
BI_RD_SIZE      equ BOOTINFO + 56
BI_FLAGS        equ BOOTINFO + 64
BI_MMAP         equ BOOTINFO + 0x50
MMAP_MAX        equ 128
BOOTINFO_SIZE   equ 0x50 + MMAP_MAX * 24

FLAG_TEXT       equ 1
FLAG_NOUSB      equ 2
FLAG_CD         equ 4                   ; CD/DVD'den acildi (ISO)
CDINFO          equ 0x600               ; stage1: 'CDBT' + imajin CD LBA'si
CD_BOUNCE_SEG   equ 0x1800              ; 0x18000..0x1FFFF CD okuma tamponu

FONT_ADDR       equ 0x6000              ; 256 karakter x 16 satir = 4 KB
VBE_INFO        equ 0x3000              ; 512 byte
VBE_MODE        equ 0x3200              ; 256 byte
BOOTCFG         equ 0x3400              ; LBA 4095: tercih edilen cozunurluk
MODES           equ 0x5E00              ; u32 sayi + 32 x {w, h}
MBR_PART2       equ 0x7C00 + 446 + 16   ; stage1 hala bellekte

KERNEL_LBA      equ 33                  ; 1 (MBR) + 32 (stage2)
KERNEL_TMP_SEG  equ 0x2000              ; 0x20000
KERNEL_TMP      equ 0x20000
KERNEL_PHYS     equ 0x100000
CHUNK           equ 56                  ; tek seferde okunacak sektor (CD tamponu: 15 x 2 KB)

RD_BOUNCE_SEG   equ 0x1000              ; 0x10000..0x17FFF gecici tampon
RD_PHYS         equ 0x1000000           ; RAM disk 16 MB'dan baslar
RD_MAX_SECT     equ 2097152             ; CD'den: en fazla 1 GB (Firefox ile sistem ~300 MB)
RD_DISK_SECT    equ 65536 * 2           ; disk/USB'den: en fazla 64 MB (yedek kopya)

PML4            equ 0x10000
PDPT            equ 0x11000
PD              equ 0x12000             ; 4 adet PD: 0x12000..0x15FFF

stage2_start:
    mov [boot_drive], dl
    mov si, msg_stage2
    call print16

    ; boot_info alanini sifirla
    xor ax, ax
    mov di, BOOTINFO
    mov cx, BOOTINFO_SIZE / 2
    rep stosw
    mov dword [BOOTINFO], 0x534F4D4C        ; "LMOS"
    mov dword [BI_KSECT], KERNEL_SECTORS
    movzx eax, byte [boot_drive]
    mov [BI_DRIVE], eax
    cmp dword [CDINFO], 'CDBT'              ; stage1 CD'den acildigimizi bildirdi mi?
    jne .not_cd
    mov byte [cd_mode], 1
    mov eax, [CDINFO + 4]
    mov [cd_base], eax
    or dword [BI_FLAGS], FLAG_CD
    mov si, msg_cd
    call print16
.not_cd:

    call boot_menu
    call copy_font
    call enable_a20
    call detect_memory
    mov si, msg_mem
    call print16

    call load_kernel
    mov si, msg_kernel
    call print16

    call load_ramdisk

    test dword [BI_FLAGS], FLAG_TEXT
    jnz .text
    call setup_vbe
.text:
    cli
    lgdt [gdt_desc]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:pm_entry

; ---------------------------------------------------------------------------
; Acilis menusu: ~2 saniye bekler. T = metin modu (grafik kart sorunlarinda)
boot_menu:
    mov si, msg_menu
    call print16
    mov eax, [0x46C]                    ; BIOS tik sayaci (18.2 Hz)
    mov [menu_t0], eax
.wait:
    mov ah, 0x01
    int 0x16
    jz .nokey
    xor ah, ah
    int 0x16
    or al, 0x20                         ; kucuk harf
    cmp al, 'u'
    je .nousb
    cmp al, 't'
    jne .done
    or dword [BI_FLAGS], FLAG_TEXT
    mov si, msg_textmode
    call print16
    jmp .done
.nousb:
    or dword [BI_FLAGS], FLAG_NOUSB
    mov si, msg_nousb
    call print16
    jmp .done
.nokey:
    mov eax, [0x46C]
    sub eax, [menu_t0]
    cmp eax, 36
    jb .wait
.done:
    mov si, msg_crlf
    call print16
    ret

; ---------------------------------------------------------------------------
; VGA BIOS'un 8x16 fontunu kopyala (masaustu yazi tipi icin)
copy_font:
    push bp
    push es
    push ds
    mov ax, 0x1130
    mov bh, 6                           ; 8x16 font
    int 0x10                            ; ES:BP -> font
    mov ax, es
    mov ds, ax
    mov si, bp
    xor ax, ax
    mov es, ax
    mov di, FONT_ADDR
    mov cx, 2048
    cld
    rep movsw
    pop ds
    pop es
    pop bp
    mov dword [BI_FONT], FONT_ADDR
    ret

; ---------------------------------------------------------------------------
enable_a20:
    mov ax, 0x2401                      ; once BIOS ile dene
    int 0x15
    in al, 0x92                         ; sonra "Fast A20"
    test al, 2
    jnz .done
    or al, 2
    and al, 0xFE
    out 0x92, al
.done:
    ret

; ---------------------------------------------------------------------------
; E820: her girdi 24 byte {base u64, length u64, type u32, acpi u32}
detect_memory:
    mov di, BI_MMAP
    xor ebx, ebx
    xor bp, bp
.loop:
    mov eax, 0xE820
    mov edx, 0x534D4150                 ; "SMAP"
    mov ecx, 24
    mov dword [es:di + 20], 1
    int 0x15
    jc .done
    cmp eax, 0x534D4150
    jne .done
    inc bp
    add di, 24
    cmp bp, MMAP_MAX
    jae .done
    test ebx, ebx
    jnz .loop
.done:
    movzx eax, bp
    mov [BI_MMAP_COUNT], eax
    test bp, bp
    jnz .ok
    mov si, msg_nomem
    jmp fatal16
.ok:
    ret

; ---------------------------------------------------------------------------
load_kernel:
    mov word [k_remaining], KERNEL_SECTORS
    mov dword [kdap_lba], KERNEL_LBA
    mov word [kdap_seg], KERNEL_TMP_SEG
.next:
    mov ax, [k_remaining]
    test ax, ax
    jz .done
    cmp ax, CHUNK
    jbe .size_ok
    mov ax, CHUNK
.size_ok:
    mov [kdap_count], ax
    mov [k_chunk], ax
    call disk_read
    jc .error
    mov ax, [k_chunk]
    sub [k_remaining], ax
    movzx eax, ax
    add [kdap_lba], eax
    shl ax, 5                           ; sektor*512/16 = segment artisi
    add [kdap_seg], ax
    jmp .next
.done:
    ret
.error:
    mov si, msg_disk
    jmp fatal16

; ---------------------------------------------------------------------------
; Ilk sabit diskte (BIOS 0x80) kurulu LumanovOS var mi? (MBR imzasi "LMOS" +
; 2. bolumun ilk sektorunde "LUMFS01"). Varsa CF=1.
hd_has_lumanov:
    pushad
    push es
    mov word [hdap_count], 1
    mov dword [hdap_lba], 0
    mov si, hdap
    mov ah, 0x42
    mov dl, 0x80
    int 0x13
    jc .no
    mov ax, RD_BOUNCE_SEG
    mov es, ax
    cmp dword [es:440], 0x534F4D4C          ; "LMOS"
    jne .no
    cmp word [es:510], 0xAA55
    jne .no
    mov eax, [es:446 + 16 + 8]              ; 2. bolum baslangici
    mov [hdap_lba], eax
    mov si, hdap
    mov ah, 0x42
    mov dl, 0x80
    int 0x13
    jc .no
    cmp dword [es:0], 'LUMF'
    jne .no
    mov si, msg_hd
    call print16
    pop es
    popad
    stc
    ret
.no:
    pop es
    popad
    clc
    ret

align 4
hdap:       db 16, 0
hdap_count: dw 1
            dw 0, RD_BOUNCE_SEG
hdap_lba:   dd 0, 0

; ---------------------------------------------------------------------------
; LumFS bolumunu (MBR'deki 2. bolum) RAM_PHYS'e oku. Hata olursa sessizce
; vazgecer (kernel diski kendi bulabilir).
load_ramdisk:
    mov eax, [MBR_PART2 + 8]            ; baslangic LBA
    mov ecx, [MBR_PART2 + 12]           ; sektor sayisi
    test ecx, ecx
    jz .skip
    cmp byte [cd_mode], 1               ; CD: kernel CD okuyamaz, kopya sart (1 GB'a kadar)
    jne .notcd
    call hd_has_lumanov                 ; ...ama ilk sabit diskte kurulu LumanovOS varsa
    jc .skip                            ; kernel onu bulur: kopyalama (hizli acilis)
    jmp .cdlim
.notcd:
    cmp ecx, RD_DISK_SECT               ; disk/USB: kernel diski kendisi bulur; buyuk bolumu kopyalama
    ja .skip
.cdlim:
    cmp ecx, RD_MAX_SECT
    ja .skip
    mov [rd_lba], eax
    mov [rd_left], ecx
    ; LumFS superblogu: sadece kullanilan kisim (hwm blok x 8 sektor) okunur
    push ecx
    mov word [kdap_count], 1
    mov word [kdap_seg], RD_BOUNCE_SEG
    mov [kdap_lba], eax
    call disk_read
    pop ecx
    jc .skip
    mov ax, RD_BOUNCE_SEG
    mov fs, ax
    cmp dword [fs:0], 'LUMF'
    jne .skip
    mov eax, [fs:88]                    ; hwm
    test eax, eax
    jz .full
    shl eax, 3
    cmp eax, ecx
    jae .full
    mov [rd_left], eax
.full:
    ; E820'de [RD_PHYS, RD_PHYS + boyut) kullanilabilir mi?
    shl ecx, 9
    add ecx, RD_PHYS
    mov [rd_end], ecx
    mov si, BI_MMAP
    mov cx, [BI_MMAP_COUNT]
.find:
    test cx, cx
    jz .skip
    cmp dword [si + 16], 1              ; tip = kullanilabilir
    jne .nextent
    cmp dword [si + 4], 0               ; 4 GB alti
    jne .nextent
    mov eax, [si]
    cmp eax, RD_PHYS
    ja .nextent
    add eax, [si + 8]
    jc .fits                            ; tasma = 4 GB'a kadar
    cmp eax, [rd_end]
    jae .fits
.nextent:
    add si, 24
    dec cx
    jmp .find
.fits:
    mov si, msg_rd
    call print16
    mov dword [rd_dst], RD_PHYS
    mov word [rd_dots], 0
.chunk:
    mov ecx, [rd_left]
    test ecx, ecx
    jz .ok
    cmp ecx, CHUNK
    jbe .csize
    mov ecx, CHUNK
.csize:
    mov [kdap_count], cx
    mov word [kdap_seg], RD_BOUNCE_SEG
    mov eax, [rd_lba]
    mov [kdap_lba], eax
    call disk_read
    jc .fail
    movzx ecx, word [kdap_count]
    add [rd_lba], ecx
    sub [rd_left], ecx
    ; tampondan yuksek bellege kopyala: BIOS INT 15h/87h (korumali kipte kopya).
    ; unreal mode'daki rep movsd, donanim sanallastirmada (HVF) cok yavas taklit ediliyor.
    mov eax, [rd_dst]
    mov [gdt87 + 26], ax                ; hedef taban 0..15
    shr eax, 16
    mov [gdt87 + 28], al                ; 16..23
    mov [gdt87 + 31], ah                ; 24..31
    push es
    push ds
    pop es
    mov si, gdt87
    shl ecx, 8                          ; sektor * 256 kelime
    mov ah, 0x87
    int 0x15
    pop es
    jc .fail
    movzx eax, word [kdap_count]
    shl eax, 9
    add [rd_dst], eax
    inc word [rd_dots]
    test word [rd_dots], 31             ; her 1 MB'da bir nokta
    jnz .chunk
    mov al, '.'
    call putc16
    jmp .chunk
.ok:
    mov dword [BI_RD_ADDR], RD_PHYS
    mov eax, [rd_end]
    sub eax, RD_PHYS
    mov [BI_RD_SIZE], eax
    mov si, msg_crlf
    call print16
    ret
.fail:
    mov si, msg_rdfail
    call print16
.skip:
    ret

; DS/ES icin 4 GB sinirli tanimlayicilari onbellege al, gercek moda don
enter_unreal:
    cli
    push ds
    push es
    lgdt [gdt_desc]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp $ + 2
    mov bx, 0x10
    mov ds, bx
    mov es, bx
    and al, 0xFE
    mov cr0, eax
    pop es
    pop ds
    sti
    ret

; ---------------------------------------------------------------------------
; VESA VBE: mod listesinden en iyi dogrusal framebuffer modunu sec.
;   1024x768 > 800x600,  32 bpp > 24 bpp
setup_vbe:
    push es
    xor ax, ax
    mov es, ax
    mov dword [MODES], 0
    ; acilis ayari sektorunu oku (Ayarlar > Ekran > Cozunurluk)
    mov word [kdap_count], 1
    mov word [kdap_seg], 0
    mov word [kdap_off], BOOTCFG
    mov dword [kdap_lba], 4095
    call disk_read
    mov word [kdap_off], 0
    jc .nocfg
    cmp dword [BOOTCFG], 'LMCF'
    jne .nocfg
    mov ax, [BOOTCFG + 4]
    mov [pref_w], ax
    mov ax, [BOOTCFG + 6]
    mov [pref_h], ax
.nocfg:
    xor ax, ax
    mov es, ax
    mov di, VBE_INFO
    mov dword [di], 'VBE2'
    mov ax, 0x4F00
    int 0x10
    cmp ax, 0x004F
    jne .fail
    mov ax, [VBE_INFO + 14]
    mov [vm_off], ax
    mov ax, [VBE_INFO + 16]
    mov [vm_seg], ax
    mov word [vbest], 0
.next:
    mov ax, [vm_seg]
    mov fs, ax
    mov si, [vm_off]
    mov cx, [fs:si]
    cmp cx, 0xFFFF
    je .chosen
    add word [vm_off], 2
    mov [vcur], cx
    xor ax, ax
    mov es, ax
    mov di, VBE_MODE
    mov ax, 0x4F01
    int 0x10
    cmp ax, 0x004F
    jne .next
    mov ax, [VBE_MODE]                  ; ozellikler
    and ax, 0x0091                      ; destekli | grafik | dogrusal fb
    cmp ax, 0x0091
    jne .next
    cmp byte [VBE_MODE + 27], 6         ; bellek modeli: direct color
    jne .next
    mov al, [VBE_MODE + 25]
    cmp al, 32
    je .listit
    cmp al, 24
    jne .next
.listit:
    ; mod listesine ekle (ayni boyut yoksa, en fazla 32)
    mov ax, [VBE_MODE + 18]
    mov dx, [VBE_MODE + 20]
    cmp ax, 640
    jb .next
    mov ebx, [MODES]
    cmp ebx, 32
    jae .scored
    xor di, di
.dup:
    cmp di, bx
    jae .add
    push di
    shl di, 2
    cmp ax, [MODES + 4 + di]
    jne .nd
    cmp dx, [MODES + 6 + di]
    jne .nd
    pop di
    jmp .scored
.nd:
    pop di
    inc di
    jmp .dup
.add:
    shl bx, 2
    mov [MODES + 4 + bx], ax
    mov [MODES + 6 + bx], dx
    inc dword [MODES]
.scored:
    xor bx, bx
    mov ax, [VBE_MODE + 18]
    mov dx, [VBE_MODE + 20]
    cmp ax, [pref_w]
    jne .r0
    cmp dx, [pref_h]
    jne .r0
    mov bx, 100
    jmp .bpp
.r0:
    cmp ax, 1280
    jne .r0b
    cmp dx, 800
    jne .r0c
    mov bx, 50
    jmp .bpp
.r0c:
    cmp dx, 720
    jne .r2
    mov bx, 45
    jmp .bpp
.r0b:
    cmp ax, 1440
    jne .r0d
    cmp dx, 900
    jne .r2
    mov bx, 48
    jmp .bpp
.r0d:
    cmp ax, 1366
    jne .r0e
    cmp dx, 768
    jne .r2
    mov bx, 46
    jmp .bpp
.r0e:
    cmp ax, 1600
    jne .r0f
    cmp dx, 900
    jne .r2
    mov bx, 42
    jmp .bpp
.r0f:
    cmp ax, 1920
    jne .r1
    cmp dx, 1080
    jne .r2
    mov bx, 40
    jmp .bpp
.r1:
    cmp ax, 1024
    jne .r2
    cmp dx, 768
    jne .r2
    mov bx, 20
    jmp .bpp
.r2:
    cmp ax, 800
    jne .next
    cmp dx, 600
    jne .next
    mov bx, 10
.bpp:
    mov al, [VBE_MODE + 25]
    cmp al, 32
    jne .b24
    add bx, 2
    jmp .score
.b24:
    cmp al, 24
    jne .next
    inc bx
.score:
    cmp bx, [vbest]
    jbe .next
    mov [vbest], bx
    mov ax, [vcur]
    mov [vmode], ax
    mov eax, [VBE_MODE + 40]            ; PhysBasePtr
    mov [BI_FB_ADDR], eax
    movzx eax, word [VBE_MODE + 18]
    mov [BI_FB_W], eax
    movzx eax, word [VBE_MODE + 20]
    mov [BI_FB_H], eax
    movzx eax, word [VBE_MODE + 16]     ; BytesPerScanLine
    mov [BI_FB_PITCH], eax
    movzx eax, byte [VBE_MODE + 25]
    mov [BI_FB_BPP], eax
    jmp .next
.chosen:
    cmp word [vbest], 0
    je .fail
    mov bx, [vmode]
    or bx, 0x4000                       ; dogrusal framebuffer
    mov ax, 0x4F02
    int 0x10
    cmp ax, 0x004F
    jne .fail
    pop es
    ret
.fail:
    mov dword [BI_FB_ADDR], 0
    mov si, msg_novbe
    call print16
    pop es
    ret

; ---------------------------------------------------------------------------
; Disk okuma: kdap (512 baytlik sanal sektor, sayi <= CHUNK, hedef seg:ofs).
; Sabit disk/USB'de dogrudan int 13h. CD'de (2048 baytlik sektorler) disk imaji
; ISO icinde cd_base'den baslar: sanal LBA L -> CD sektoru cd_base + L/4.
; Ilgili CD sektorleri tampona okunur, istenen kisim hedefe kopyalanir. CF = hata.
disk_read:
    cmp byte [cd_mode], 0
    jne .cd
    mov si, kdap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    ret
.cd:
    pushad
    push es
    push ds
    mov eax, [kdap_lba]
    mov ebx, eax
    and ebx, 3                              ; ilk CD sektorunun icindeki 512'lik ofset
    shr eax, 2
    add eax, [cd_base]
    mov [cdap_lba], eax
    movzx ecx, word [kdap_count]
    add ecx, ebx
    add ecx, 3
    shr ecx, 2
    mov [cdap_count], cx
    mov si, cdap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    jc .fail
    movzx ecx, word [kdap_count]
    shl ecx, 8                              ; sektor * 256 kelime
    mov ax, [kdap_seg]
    mov es, ax
    mov di, [kdap_off]
    mov si, bx
    shl si, 9
    mov ax, CD_BOUNCE_SEG
    mov ds, ax
    cld
    rep movsw
    pop ds
    pop es
    popad
    clc
    ret
.fail:
    pop ds
    pop es
    popad
    stc
    ret

; ---------------------------------------------------------------------------
putc16:
    pusha
    mov ah, 0x0E
    xor bh, bh
    int 0x10
    popa
    ret

print16:
    pusha
    mov ah, 0x0E
    xor bh, bh
.loop:
    lodsb
    test al, al
    jz .done
    int 0x10
    jmp .loop
.done:
    popa
    ret

fatal16:
    call print16
.halt:
    cli
    hlt
    jmp .halt

; =============================================================================
[bits 32]
pm_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x90000

    ; kernel'i 1 MB'a tasi
    mov esi, KERNEL_TMP
    mov edi, KERNEL_PHYS
    mov ecx, KERNEL_SECTORS * 128
    rep movsd

    ; CPU 64-bit destekliyor mu?
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb no_long_mode
    mov eax, 0x80000001
    cpuid
    test edx, 1 << 29
    jz no_long_mode

    ; sayfa tablolarini sifirla (PML4 + PDPT + 4 PD = 6 sayfa)
    mov edi, PML4
    xor eax, eax
    mov ecx, (6 * 4096) / 4
    rep stosd

    mov dword [PML4],      PDPT | 3
    mov dword [PDPT + 0],  (PD + 0x0000) | 3
    mov dword [PDPT + 8],  (PD + 0x1000) | 3
    mov dword [PDPT + 16], (PD + 0x2000) | 3
    mov dword [PDPT + 24], (PD + 0x3000) | 3

    ; 2048 x 2 MB'lik "huge page" = 4 GB birebir esleme
    mov edi, PD
    mov eax, 0x83                       ; present | writable | page-size
    mov ecx, 2048
.map:
    mov [edi], eax
    add eax, 0x200000
    add edi, 8
    loop .map

    mov eax, PML4
    mov cr3, eax
    mov eax, cr4
    or eax, 1 << 5                      ; PAE
    mov cr4, eax
    mov ecx, 0xC0000080                 ; EFER MSR
    rdmsr
    or eax, 1 << 8                      ; Long Mode Enable
    wrmsr
    mov eax, cr0
    or eax, 1 << 31                     ; Paging
    mov cr0, eax
    jmp 0x18:lm_entry

no_long_mode:
    ; grafik moddaysak bu yazi gorunmez; seri porta da yaz
    mov esi, msg_nolm
    mov edi, 0xB8000
    mov ah, 0x4F
.loop:
    lodsb
    test al, al
    jz .halt
    stosw
    mov dx, 0x3F8
    out dx, al
    jmp .loop
.halt:
    cli
    hlt
    jmp .halt

; =============================================================================
[bits 64]
lm_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov rsp, 0x90000
    mov rdi, BOOTINFO
    mov rax, KERNEL_PHYS
    jmp rax

; =============================================================================
align 8
gdt:
    dq 0
    dq 0x00CF9A000000FFFF               ; 0x08: 32-bit kod
    dq 0x00CF92000000FFFF               ; 0x10: veri (4 GB)
    dq 0x00AF9A000000FFFF               ; 0x18: 64-bit kod
gdt_end:
gdt_desc:
    dw gdt_end - gdt - 1
    dd gdt

align 4
kdap:
    db 0x10, 0
kdap_count  dw 0
kdap_off    dw 0
kdap_seg    dw 0
kdap_lba    dd 0
            dd 0

align 4
cdap:                                       ; CD okuma paketi (2048 baytlik sektorler)
    db 0x10, 0
cdap_count  dw 0
            dw 0, CD_BOUNCE_SEG
cdap_lba    dd 0
            dd 0
cd_base     dd 0
cd_mode     db 0
k_remaining dw 0
k_chunk     dw 0
boot_drive  db 0
align 4
menu_t0     dd 0
rd_lba      dd 0
rd_left     dd 0
rd_end      dd 0
rd_dst      dd 0
; INT 15h/87h tanimlayici tablosu: 0-1 bos, 2 kaynak (tampon), 3 hedef, 4-5 BIOS'a ait
align 8
gdt87:
    dq 0, 0
    dw 0xFFFF, (RD_BOUNCE_SEG * 16) & 0xFFFF
    db (RD_BOUNCE_SEG * 16) >> 16, 0x93, 0, 0
    dw 0xFFFF, 0
    db 0, 0x93, 0, 0
    dq 0, 0
rd_dots     dw 0
vm_off      dw 0
vm_seg      dw 0
vcur        dw 0
vmode       dw 0
vbest       dw 0
pref_w      dw 0
pref_h      dw 0

msg_stage2  db "[stage2] basladi", 13, 10, 0
msg_hd      db "[stage2] diskte kurulu LumanovOS bulundu: diskten aciliyor", 13, 10, 0
msg_cd      db "[stage2] CD/DVD'den acildi (canli sistem)", 13, 10, 0
msg_menu    db 13, 10, "  LumanovOS ", LUM_VERSION, "   Enter: masaustu  T: metin modu  U: USB surucusu kapali ", 0
msg_nousb   db " -> USB surucusu kapali (BIOS oykunmesi)", 0
msg_textmode db " -> metin modu", 0
msg_crlf    db 13, 10, 0
msg_mem     db "[stage2] A20 acik, E820 bellek haritasi alindi", 13, 10, 0
msg_kernel  db "[stage2] kernel yuklendi", 13, 10, 0
msg_rd      db "[stage2] sistem bolumu RAM'e kopyalaniyor ", 0
msg_rdfail  db " okunamadi (atlandi)", 13, 10, 0
msg_novbe   db "[stage2] VESA grafik modu yok - metin modunda devam", 13, 10, 0
msg_nomem   db "HATA: E820 bellek haritasi yok", 0
msg_disk    db "HATA: kernel okunamadi", 0
msg_nolm    db "HATA: Bu CPU 64-bit (x86_64) desteklemiyor", 0

%if ($ - $$) > 32 * 512
  %error "stage2 32 sektoru asti"
%endif
times (32 * 512) - ($ - $$) db 0
