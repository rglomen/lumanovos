@echo off
rem LumanovOS'u QEMU ile baslatir (Windows).
rem QEMU kurulumu: https://qemu.weilnetz.de/w64/  (varsayilan klasore kurun)
cd /d "%~dp0"
set "QEMU="
where qemu-system-x86_64.exe >nul 2>nul && set "QEMU=qemu-system-x86_64.exe"
if not defined QEMU if exist "C:\Program Files\qemu\qemu-system-x86_64.exe" set "QEMU=C:\Program Files\qemu\qemu-system-x86_64.exe"
if not defined QEMU (
    echo qemu-system-x86_64 bulunamadi. QEMU'yu kurun: https://qemu.weilnetz.de/w64/
    pause
    exit /b 1
)
"%QEMU%" -accel whpx -accel tcg -m 2048M -smp 4 -device qemu-xhci -device usb-tablet -nic user,model=e1000,hostfwd=tcp::5900-:5900 -audiodev dsound,id=snd -device intel-hda -device hda-output,audiodev=snd -device ahci,id=sata -drive id=d0,file=lumanov.img,format=raw,if=none -device ide-hd,drive=d0,bus=sata.0 -vga std -serial stdio -name LumanovOS
