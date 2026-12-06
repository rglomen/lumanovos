# LumanovOS derleme sistemi
#   make           -> build/lumanov.img (tek parca, bolumlu disk imaji)
#   make run       -> QEMU penceresi + bu terminalde seri konsol
#   make run-nogui -> sadece terminal
#   make run-ahci  -> disk SATA/AHCI denetleyicisinde (gercek PC'ler gibi)
#   make run-usb   -> USB bellekten acilis, PS/2 yok: klavye/fare/disk tamamen USB
#   make iso       -> build/LumanovOS-<surum>.iso + surumler/ arsivi (CD/DVD, sanal makine)
#   make run-iso   -> ISO'dan acilis (QEMU CD-ROM)
#   make dist      -> build/dist: baska makinelerde denemek icin paket (ISO dahil)
#   make clean
# Disk duzeni: [MBR][stage2][kernel] ... LBA 4096: LumFS bolumu
# Not: kullanici programlari degisince LumFS bolumu bastan olusturulur (icindeki
#      degisiklikler silinir); sadece kernel degisirse dosyalar korunur.

ROOT  := $(abspath .)
# Yerel araclar yoksa PATH'tekiler kullanilir (baska makinede derlemek icin)
ZIG   ?= $(firstword $(wildcard $(ROOT)/tools/zig/ziglang/zig) zig)
NASM  ?= $(firstword $(wildcard $(ROOT)/tools/bin/nasm) nasm)
QEMU  ?= $(firstword $(wildcard /opt/local/bin/qemu-system-x86_64) qemu-system-x86_64)
QEMU_IMG ?= $(firstword $(wildcard /opt/local/bin/qemu-img) qemu-img)
VERSION  := 0.10
export ZIG_GLOBAL_CACHE_DIR := $(ROOT)/tools/.zig-cache
export ZIG_LOCAL_CACHE_DIR  := $(ROOT)/tools/.zig-cache

BUILD := build
IMG   := $(BUILD)/lumanov.img
DISK  := $(BUILD)/disk.img
DISK_MB := 384
LUMFS_LBA := 4096
LUMFS_SECTORS := $(shell echo $$(( $(DISK_MB) * 2048 )))
IMG_SECTORS := $(shell echo $$(( $(LUMFS_LBA) + $(LUMFS_SECTORS) )))

COMMON_CFLAGS := -target x86_64-freestanding-none -std=c11 -O2 -g -Wall -Wextra -DLUM_VERSION='"$(VERSION)"' \
          -ffreestanding -fno-stack-protector -fno-stack-check -fno-sanitize=all \
          -fno-pic -fno-pie -fno-omit-frame-pointer \
          -fno-asynchronous-unwind-tables -fno-unwind-tables

# ---------------------------------------------------------------- kernel
CFLAGS := $(COMMON_CFLAGS) -mno-mmx -mno-sse -mno-sse2 -mgeneral-regs-only -mno-red-zone \
          -IKernel/include -Isystem/include -Isystem/gfx

C_SRC   := $(wildcard Kernel/*.c driver/*.c) system/gfx/gfx.c
ASM_SRC := Kernel/entry.asm Kernel/interrupts.asm Kernel/switch.asm Kernel/trampoline.asm
OBJS    := $(patsubst %.asm,$(BUILD)/obj/%.o,$(ASM_SRC)) \
           $(patsubst %.c,$(BUILD)/obj/%.o,$(C_SRC))
KHDRS   := $(wildcard Kernel/include/*.h system/include/*.h system/gfx/*.h)

# ---------------------------------------------------------------- kullanici
UCFLAGS := $(COMMON_CFLAGS) -mcmodel=large -ffunction-sections -fdata-sections \
           -Isystem/include -Isystem/libc/include -Isystem/gfx -Isystem/codec
LIBC_SRC := $(wildcard system/libc/*.c) system/gfx/gfx.c $(wildcard system/codec/*.c)
LIBC_OBJ := $(BUILD)/uobj/system/libc/crt0.o $(patsubst %.c,$(BUILD)/uobj/%.o,$(LIBC_SRC))
UHDRS    := $(wildcard system/include/*.h system/libc/include/*.h system/gfx/*.h system/codec/*.h)
PROGS    := $(wildcard systemapp/*.c app/*.c system/windowserver/*.c)
BINS     := $(addprefix $(BUILD)/bin/,$(basename $(notdir $(PROGS))))
ROOTFS   := $(shell find rootfs -type f)

.PHONY: dil
# ceviri: kaynaklardan sablon uret, dil dosyalarini denetle (docs/DIL.md)
dil:
	@python3 -I tools/dil.py cikar && python3 -I tools/dil.py kontrol && python3 -I tools/dil.py durum

.PHONY: all uefi run run-uefi run-nogui run-ahci run-usb run-iso iso dist clean linux hazirla lnx run-lnx run-lnx-kabuk lnx-iso run-lnx-iso
.SECONDARY:
all: $(BUILD)/.boot-stamp $(BUILD)/.fs-stamp $(BUILD)/efiboot.img

$(BUILD)/obj/%.o: %.c $(KHDRS)
	@mkdir -p $(dir $@)
	@echo "  CC   $<"
	@$(ZIG) cc $(CFLAGS) -c $< -o $@

$(BUILD)/obj/%.o: %.asm
	@mkdir -p $(dir $@)
	@echo "  ASM  $<"
	@$(NASM) -f elf64 $< -o $@

$(BUILD)/kernel.elf: $(OBJS) Kernel/linker.ld
	@echo "  LD   $@"
	@$(ZIG) ld.lld -T Kernel/linker.ld -nostdlib -static -z max-page-size=0x1000 -o $@ $(OBJS)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	@$(ZIG) objcopy -O binary $< $@

# Native x86_64 UEFI onyukleyici (PE32+ EFI uygulamasi) + FAT16 ESP imaji
$(BUILD)/BOOTX64.EFI: bootloader/uefi.c bootloader/vga8x16.h Kernel/include/boot.h
	@mkdir -p $(BUILD)
	@echo "  UEFI $<"
	@$(ZIG) cc -target x86_64-uefi-msvc -std=c11 -O2 -Wall -Wextra -ffreestanding -fno-builtin \
	  -fno-stack-protector -mno-red-zone -nostdlib -IKernel/include -Ibootloader $< -o $@

$(BUILD)/efiboot.img: $(BUILD)/BOOTX64.EFI $(BUILD)/kernel.bin tools/mkefiboot.py
	@python3 -I tools/mkefiboot.py $@ $(BUILD)/BOOTX64.EFI $(BUILD)/kernel.bin

uefi: $(BUILD)/efiboot.img

$(BUILD)/stage1.bin: bootloader/stage1.asm Makefile
	@mkdir -p $(BUILD)
	@echo "  ASM  $<"
	@$(NASM) -f bin -DLUMFS_LBA=$(LUMFS_LBA) -DLUMFS_SECTORS=$(LUMFS_SECTORS) $< -o $@

# Stage 2, kernel'in kac sektor oldugunu derleme aninda ogrenir
$(BUILD)/stage2.bin: bootloader/stage2.asm $(BUILD)/kernel.bin
	@echo "  ASM  $<"
	@KSECT=$$(( ($$(wc -c < $(BUILD)/kernel.bin) + 511) / 512 )); \
	 $(NASM) -f bin -DKERNEL_SECTORS=$$KSECT -DLUM_VERSION='"$(VERSION)"' $< -o $@

# Onyukleme alani: [0] stage1 | [1..32] stage2 | [33..] kernel  (LUMFS_LBA'ya kadar)
$(BUILD)/boot.bin: $(BUILD)/stage1.bin $(BUILD)/stage2.bin $(BUILD)/kernel.bin
	@test $$(( ($$(wc -c < $(BUILD)/kernel.bin) + 511) / 512 + 33 )) -le $(LUMFS_LBA) || \
	  { echo "kernel onyukleme bolumune sigmiyor"; exit 1; }
	@dd if=/dev/zero of=$@ bs=512 count=$(LUMFS_LBA) 2>/dev/null
	@dd if=$(BUILD)/stage1.bin of=$@ conv=notrunc 2>/dev/null
	@dd if=$(BUILD)/stage2.bin of=$@ bs=512 seek=1 conv=notrunc 2>/dev/null
	@dd if=$(BUILD)/kernel.bin of=$@ bs=512 seek=33 conv=notrunc 2>/dev/null

# imaj silindiyse iki parca da yeniden yazilsin
ifeq ($(wildcard $(IMG)),)
  $(shell rm -f $(BUILD)/.boot-stamp $(BUILD)/.fs-stamp)
endif
define ensure_img
	@test -f $(IMG) || dd if=/dev/zero of=$(IMG) bs=512 count=0 seek=$(IMG_SECTORS) 2>/dev/null
endef

$(BUILD)/.boot-stamp: $(BUILD)/boot.bin
	$(ensure_img)
	@dd if=$< of=$(IMG) bs=512 conv=notrunc 2>/dev/null
	@touch $@
	@echo "  IMG  $(IMG) onyukleme alani (kernel: $$(wc -c < $(BUILD)/kernel.bin | tr -d ' ') byte)"

$(BUILD)/.fs-stamp: $(DISK)
	$(ensure_img)
	@dd if=$(DISK) of=$(IMG) bs=512 seek=$(LUMFS_LBA) conv=notrunc 2>/dev/null
	@touch $@
	@echo "  IMG  $(IMG) LumFS bolumu yazildi"

# ---- kullanici programlari
$(BUILD)/uobj/system/libc/crt0.o: system/libc/crt0.asm
	@mkdir -p $(dir $@)
	@$(NASM) -f elf64 $< -o $@

$(BUILD)/uobj/%.o: %.c $(UHDRS)
	@mkdir -p $(dir $@)
	@echo "  UCC  $<"
	@$(ZIG) cc $(UCFLAGS) -c $< -o $@

$(BUILD)/bin/%: $(BUILD)/uobj/systemapp/%.o $(LIBC_OBJ) system/libc/user.ld
	@mkdir -p $(dir $@)
	@$(ZIG) ld.lld -T system/libc/user.ld -nostdlib -static --gc-sections --strip-all -z max-page-size=0x1000 -o $@ $(LIBC_OBJ) $<

$(BUILD)/bin/%: $(BUILD)/uobj/system/windowserver/%.o $(LIBC_OBJ) system/libc/user.ld
	@mkdir -p $(dir $@)
	@$(ZIG) ld.lld -T system/libc/user.ld -nostdlib -static --gc-sections --strip-all -z max-page-size=0x1000 -o $@ $(LIBC_OBJ) $<

$(BUILD)/bin/%: $(BUILD)/uobj/app/%.o $(LIBC_OBJ) system/libc/user.ld
	@mkdir -p $(dir $@)
	@$(ZIG) ld.lld -T system/libc/user.ld -nostdlib -static --gc-sections --strip-all -z max-page-size=0x1000 -o $@ $(LIBC_OBJ) $<

# yazi tipi atlasi macOS CoreText ile uretilir; diger sistemlerde depodaki hazir dosya kullanilir
rootfs/etc/sistem.luf: tools/mkfont.py
ifeq ($(shell uname),Darwin)
	@python3 -I tools/mkfont.py $@
else
	@test -f $@ && touch $@ || { echo "sistem.luf yok: macOS'ta 'make' ile uretilir ya da depodan alinir"; exit 1; }
endif

rootfs/etc/sertifikalar.lca: tools/mkca.py
	@python3 -I tools/mkca.py $@ rootfs/etc/ssl/certs/ca-certificates.crt

rootfs/usr/lib/lumx11/libX11.so.6: system/linux_x11/libx11_lum.c system/include/abi.h system/include/ws.h
	@mkdir -p $(dir $@)
	@echo "  LX11 $@"
	@$(ZIG) cc -target x86_64-linux-musl -std=c11 -O2 -Wall -Wextra -Wno-deprecated-declarations \
	  -fPIC -shared -Wl,-soname,libX11.so.6 -Isystem/linux_x11/include -Isystem/include $< -o $@

$(DISK): $(BINS) $(BUILD)/boot.bin tools/mkfs.py rootfs/etc/sistem.luf rootfs/etc/sertifikalar.lca rootfs/usr/lib/lumx11/libX11.so.6 $(ROOTFS)
	@test -f rootfs/usr/lib/firefox-esr/libxul.so || echo "  UYARI: Firefox ve Linux kutuphaneleri yok - 'make linux' ile indir"
	@LUM_VERSION=$(VERSION) LUM_BOOTAREA=$(BUILD)/boot.bin python3 -I tools/mkfs.py $@ $(DISK_MB) $(BUILD)/bin rootfs

# usb-tablet: imlec QEMU penceresine takilmaz, host fareyle birebir hareket eder
# -accel hvf -accel tcg: macOS x86_64'te donanim sanallastirma (HVF) varsa kullanir, yoksa TCG'ye duser
ACCEL := $(if $(filter Darwin,$(shell uname)),-accel hvf -accel tcg,-accel kvm -accel tcg)
QEMU_ARGS := $(ACCEL) -smp 4 -vga std -m 2048M -no-reboot \
             -device ahci,id=sata -drive id=d0,file=$(IMG),format=raw,if=none -device ide-hd,drive=d0,bus=sata.0 \
             -nic user,model=e1000,hostfwd=tcp::5900-:5900 -device qemu-xhci -device usb-tablet

# ses: macOS'ta coreaudio, Linux'ta pa (PulseAudio)
AUDIO := $(if $(filter Darwin,$(shell uname)),coreaudio,pa)
run: all
	$(QEMU) $(QEMU_ARGS) -audiodev $(AUDIO),id=snd -device intel-hda -device hda-output,audiodev=snd -serial stdio

run-nogui: all
	$(QEMU) $(QEMU_ARGS) -display none -serial mon:stdio

run-ahci: all
	$(QEMU) $(ACCEL) -smp 4 -m 2048M -no-reboot -device ahci,id=sata \
	  -drive id=d0,file=$(IMG),format=raw,if=none -device ide-hd,drive=d0,bus=sata.0 -serial stdio

run-usb: all
	$(QEMU) $(ACCEL) -smp 4 -m 2048M -no-reboot -machine pc,i8042=off -device qemu-xhci -device usb-kbd -device usb-tablet \
	  -drive id=u0,file=$(IMG),format=raw,if=none -device usb-storage,drive=u0,bootindex=0 -serial stdio

# ---- temiz imaj: build/lumanov.img'deki test degisiklikleri pakete/ISO'ya girmesin
CLEAN_IMG := $(BUILD)/clean.img
$(CLEAN_IMG): $(BUILD)/boot.bin $(DISK)
	@dd if=/dev/zero of=$@ bs=512 count=0 seek=$(IMG_SECTORS) 2>/dev/null
	@dd if=$(BUILD)/boot.bin of=$@ conv=notrunc 2>/dev/null
	@dd if=$(DISK) of=$@ bs=512 seek=$(LUMFS_LBA) conv=notrunc 2>/dev/null

# ---- ISO: CD/DVD, VirtualBox, VMware, gercek PC (canli sistem). Her surum
#      surumler/ klasorunde saklanir: surumler/LumanovOS-0.9.iso ...
ISO := $(BUILD)/LumanovOS-$(VERSION).iso
iso: $(ISO)
	@mkdir -p surumler
	@cp $(ISO) surumler/
	@echo "  SURUM surumler/LumanovOS-$(VERSION).iso"

OVMF ?= $(firstword $(wildcard /opt/local/share/qemu/edk2-x86_64-code.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/edk2/x64/OVMF_CODE.fd))

run-uefi: all
	$(QEMU) $(ACCEL) -smp 4 -m 2048M -no-reboot \
	  -drive if=pflash,format=raw,readonly=on,file=$(OVMF) \
	  -drive file=$(BUILD)/efiboot.img,format=raw,index=0,media=disk \
	  -drive file=$(IMG),format=raw,index=1,media=disk \
	  -nic user,model=e1000,hostfwd=tcp::5900-:5900 -device qemu-xhci -device usb-tablet -serial stdio

$(ISO): $(CLEAN_IMG) $(BUILD)/efiboot.img tools/mkiso.py dist/OKUBENI.txt
	@python3 -I tools/mkiso.py $@ $(CLEAN_IMG) $(VERSION) --efi $(BUILD)/efiboot.img dist/OKUBENI.txt

run-iso: iso
	$(QEMU) $(ACCEL) -smp 4 -m 2048M -no-reboot -cdrom $(ISO) -boot d -nic user,model=e1000,hostfwd=tcp::5900-:5900 -serial stdio

# ---- dagitim paketi: ISO + ham imaj + VirtualBox (VDI) + VMware (VMDK) + baslaticilar
DIST := $(BUILD)/dist/LumanovOS-$(VERSION)
dist: iso
	@rm -rf $(BUILD)/dist && mkdir -p $(DIST)
	@cp $(CLEAN_IMG) $(DIST)/lumanov.img
	@cp $(ISO) $(DIST)/
	@if command -v $(QEMU_IMG) >/dev/null 2>&1; then \
	   $(QEMU_IMG) convert -f raw -O vdi $(DIST)/lumanov.img $(DIST)/lumanov.vdi && \
	   $(QEMU_IMG) convert -f raw -O vmdk $(DIST)/lumanov.img $(DIST)/lumanov.vmdk && \
	   echo "  DIST VDI + VMDK"; \
	 else echo "  (qemu-img yok: VDI/VMDK atlandi)"; fi
	@cp dist/* $(DIST)/
	@chmod +x $(DIST)/*.sh
	@cd $(BUILD)/dist && rm -f LumanovOS-$(VERSION).zip && zip -qr LumanovOS-$(VERSION).zip LumanovOS-$(VERSION)
	@echo "  DIST $(BUILD)/dist/LumanovOS-$(VERSION).zip"

# ---- Linux tabani: Debian cekirdegi + busybox + bizim kullanici alanimiz (lnx/)
#      libc ayni, yalnizca sistem cagrisi katmani Linux'a gore (system/libc/linux/)
LNX_SRC      := $(filter-out system/libc/syscall.c,$(LIBC_SRC)) $(wildcard system/libc/linux/*.c)
LNX_LIBC_OBJ := $(BUILD)/lnxobj/crt0_linux.o $(patsubst %.c,$(BUILD)/lnxobj/%.o,$(LNX_SRC))
LNX_BINS     := $(addprefix $(BUILD)/lnx/ek/bin/,$(basename $(notdir $(PROGS))))

$(BUILD)/lnxobj/crt0_linux.o: system/libc/linux/crt0_linux.asm
	@mkdir -p $(dir $@)
	@$(NASM) -f elf64 $< -o $@

$(BUILD)/lnxobj/%.o: %.c $(UHDRS)
	@mkdir -p $(dir $@)
	@echo "  LCC  $<"
	@$(ZIG) cc $(UCFLAGS) -DLUM_LINUX $(LNX_EXTRA) -c $< -o $@

define lnx_link
$(BUILD)/lnx/ek/bin/%: $(BUILD)/lnxobj/$(1)/%.o $(LNX_LIBC_OBJ) system/libc/linux/lnx.ld
	@mkdir -p $$(dir $$@)
	@$(ZIG) ld.lld -T system/libc/linux/lnx.ld -nostdlib -static --gc-sections --strip-all -z max-page-size=0x1000 -o $$@ $(LNX_LIBC_OBJ) $$<
endef
$(eval $(call lnx_link,app))
$(eval $(call lnx_link,systemapp))
$(eval $(call lnx_link,system/windowserver))

lnx: $(LNX_BINS) rootfs/etc/sistem.luf lnx/hazirla.py lnx/init
	@python3 -I lnx/hazirla.py $(BUILD)/lnx/ek

# BIOS + UEFI melez ISO (CD, USB bellek, VirtualBox): Limine + Debian cekirdegi + Debian kok sistemi
# (apt, Brave, VSCodium; paketler tools/debian-paketler.txt kilidiyle indirilir, QEMU'da kurulur: lnx/kokfs.py)
lnx-iso: $(LNX_BINS) rootfs/etc/sistem.luf lnx/hazirla.py lnx/init lnx/init2 lnx/iso.py lnx/limine.py lnx/kokfs.py lnx/debian.py
	@python3 -I lnx/hazirla.py --iso $(BUILD)/lnx/ek
run-lnx-iso:
	$(QEMU) $(ACCEL) -smp 4 -m 3072M -cdrom $(BUILD)/LumanovOS-linux.iso -boot d -vga std \
	  -device qemu-xhci -device usb-tablet -nic user,model=e1000 -device intel-hda -device hda-output -serial stdio

# hizli gelistirme: yeni initrd (masaustu, uygulamalar) + mevcut ISO'daki Debian kok sistemi (bir kez make lnx-iso)
LNX_QEMU = $(QEMU) $(ACCEL) -smp 4 -m 3072M -no-reboot -kernel $(BUILD)/lnx/vmlinuz -initrd $(BUILD)/lnx/initrd.img \
           -cdrom $(BUILD)/LumanovOS-linux.iso -vga std -device qemu-xhci -device usb-tablet -device usb-kbd -nic user,model=e1000
run-lnx: lnx
	$(LNX_QEMU) -append "quiet lumanov.ortam=canli" -serial stdio
run-lnx-kabuk: lnx
	$(LNX_QEMU) -append "console=ttyS0 lumanov.kabuk lumanov.ortam=canli" -nographic

# Lumanov Kernel (yerli cekirdek) icin: Firefox ESR + Linux kutuphaneleri (Alpine Linux, ~270 MB, SHA-256 dogrulamali)
linux:
	@python3 -I tools/linux-indir.py

# derleyici (Zig 0.13) ve NASM'yi tools/ altina indir
hazirla:
	@sh tools/hazirla.sh

clean:
	rm -rf $(BUILD)
