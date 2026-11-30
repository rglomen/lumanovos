@echo off
rem LumanovOS icin VirtualBox sanal makinesi olusturur ve ISO'dan baslatir (Windows).
rem Acilista "LumanovOS Kurulum" sihirbazi gelir: Kur > disk sec > Sil ve Kur.
setlocal
cd /d "%~dp0"
set "VM=LumanovOS"
set "VBM=C:\Program Files\Oracle\VirtualBox\VBoxManage.exe"
if not exist "%VBM%" (
    echo VirtualBox bulunamadi: https://www.virtualbox.org adresinden kurun.
    pause
    exit /b 1
)
for %%f in (LumanovOS-*.iso) do set "ISO=%~dp0%%f"
"%VBM%" showvminfo "%VM%" >nul 2>nul && ( "%VBM%" startvm "%VM%" & exit /b 0 )
"%VBM%" createvm --name "%VM%" --ostype Other_64 --register || goto hata
for /f "tokens=2 delims==" %%d in ('call "%VBM%" showvminfo "%VM%" --machinereadable ^| findstr /b CfgFile') do set "CFG=%%~d"
for %%q in ("%CFG%") do set "DIR=%%~dpq"
"%VBM%" modifyvm "%VM%" --memory 2048 --cpus 4 --ioapic on --firmware bios --rtcuseutc on --graphicscontroller vboxvga --vram 32 --nic1 nat --nictype1 82540EM --usbxhci on --mouse usbtablet --keyboard ps2 --boot1 dvd --boot2 disk --boot3 none --boot4 none || goto hata
"%VBM%" modifyvm "%VM%" --audio-driver default --audio-enabled on --audio-controller hda 2>nul || "%VBM%" modifyvm "%VM%" --audiocontroller hda 2>nul
"%VBM%" createmedium disk --filename "%DIR%%VM%.vdi" --size 8192 || goto hata
"%VBM%" storagectl "%VM%" --name SATA --add sata --controller IntelAhci --portcount 2 || goto hata
"%VBM%" storageattach "%VM%" --storagectl SATA --port 0 --device 0 --type hdd --medium "%DIR%%VM%.vdi" || goto hata
"%VBM%" storageattach "%VM%" --storagectl SATA --port 1 --device 0 --type dvddrive --medium "%ISO%" || goto hata
"%VBM%" startvm "%VM%"
exit /b 0
:hata
echo Sanal makine olusturulamadi.
pause
exit /b 1
