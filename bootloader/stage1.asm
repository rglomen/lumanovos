; =============================================================================
;  LumanovOS - Stage 1 Bootloader (MBR, tam 512 byte)
;  BIOS bizi 0x7C00 adresine yukler. Tek gorevimiz: diskten Stage 2'yi
;  (sektor 1..32) 0x7E00'e okuyup oraya atlamak.
;
;  Disk duzeni (tek imaj, USB bellege / sanal makineye yazilabilir):
;    LBA 0            MBR (bu dosya) + bolum tablosu
;    LBA 1..32        stage2
;    LBA 33..         kernel           } 1. bolum (aktif, tip 0x7F)
;    LBA LUMFS_LBA..  LumFS sistem bolumu  (2. bolum, tip 0x7F)
; =============================================================================
[bits 16]
[org 0x7C00]

%ifndef LUMFS_LBA
  %error "LUMFS_LBA tanimlanmali (Makefile verir)"
%endif

STAGE2_ADDR     equ 0x7E00
STAGE2_SECTORS  equ 32
CDINFO          equ 0x600           ; 'CDBT' + imajin CD LBA'si (stage2 okur)

    jmp short start
    nop
    ; Bazi BIOS'lar USB'den acarken burayi FAT BPB sanip uzerine yazar:
    ; kodu bu alanin disinda tutuyoruz.
    times 90 - ($ - $$) db 0

start:
    jmp 0x0000:.flush           ; CS'yi 0'a sabitle (bazi BIOS'lar 0x07C0:0 kullanir)
.flush:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00              ; yigin bootloader'in hemen altinda
    sti
    cld
    mov [boot_drive], dl        ; BIOS boot surucusunu DL'de verir

    mov si, msg_boot
    call print

    ; INT 13h LBA uzantilari var mi?
    mov ah, 0x41
    mov bx, 0x55AA
    mov dl, [boot_drive]
    int 0x13
    jc .no_lba
    cmp bx, 0xAA55
    jne .no_lba

    mov dword [CDINFO], 0       ; varsayilan: sabit disk

    ; Sektor boyutu 2048 ise CD'den (El Torito, emulasyonsuz) aciliyoruz:
    ; BIOS imajin ilk 2 KB'ini yukledi; geri kalan stage2'yi CD sektorleriyle oku.
    ; Imajin CD'deki yerini mkiso.py "boot info table"a (ofset 12) yazar.
    mov word [0x500], 0x1E
    mov si, 0x500
    mov ah, 0x48
    mov dl, [boot_drive]
    int 0x13
    jc .hdd
    cmp word [0x518], 2048
    jne .hdd
    mov eax, [0x7C00 + 12]          ; imajin CD LBA'si
    mov [CDINFO + 4], eax
    mov dword [CDINFO], 'CDBT'
    inc eax
    mov [dap + 8], eax              ; CD sektor B+1 ...
    mov word [dap + 2], 8           ; 8 x 2 KB = 16 KB
    mov word [dap + 4], 0x8400      ; 0x7C00 + 2 KB'dan itibaren
.hdd:
    ; Stage 2'yi oku
    mov si, dap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    jc .disk_error

    mov dl, [boot_drive]
    jmp 0x0000:STAGE2_ADDR

.no_lba:
    mov si, msg_nolba
    jmp fatal
.disk_error:
    mov si, msg_disk
fatal:
    call print
.halt:
    cli
    hlt
    jmp .halt

; SI -> sifir sonlu metin, BIOS teletype ile yazar
print:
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

align 4
dap:                            ; Disk Address Packet
    db 0x10, 0
    dw STAGE2_SECTORS
    dw STAGE2_ADDR, 0           ; offset, segment
    dq 1                        ; baslangic LBA

boot_drive  db 0
msg_boot    db "LumanovOS boot...", 13, 10, 0
msg_nolba   db "HATA: LBA yok", 0
msg_disk    db "HATA: disk okunamadi", 0

times 440-($-$$) db 0
    dd 0x534F4D4C               ; disk imzasi "LMOS"
    dw 0
    ; --- bolum tablosu (4 x 16 byte) ---
    ; 1: aktif, LBA 1 .. LUMFS_LBA-1 (stage2 + kernel)
    db 0x80, 0x00, 0x02, 0x00, 0x7F, 0xFE, 0xFF, 0xFF
    dd 1, LUMFS_LBA - 1
    ; 2: LumFS
    db 0x00, 0x41, 0x02, 0x00, 0x7F, 0xFE, 0xFF, 0xFF
    dd LUMFS_LBA, LUMFS_SECTORS
    times 510-($-$$) db 0
dw 0xAA55                       ; boot imzasi
