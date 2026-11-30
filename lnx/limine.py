"""Limine BIOS kurulumu (limine.c'deki "bios-install"in MBR yolu, Python ile).

Limine'nin araci calistirilmaz: limine-bios-hdd.h icindeki onyukleme imaji okunur ve
ayni yazma adimlari uygulanir:
  1. ozgun zaman damgasi (218..223) ve bolum tablosu (440..509) saklanir
  2. imajin ilk 512 bayti MBR'ye, kalani 512. bayttan itibaren (MBR sonrasi bosluk) yazilir
  3. ikinci asamanin konumu (512) MBR'de 0x1a4'e 64 bit olarak yazilir
  4. zaman damgasi ve bolum tablosu geri yazilir
"""
import re
import struct


def hdd_image(header_path):
    text = open(header_path).read()
    body = text[text.index("{") + 1:text.rindex("}")]
    return bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", body))


def bios_install(dev, header_path, stage2_loc=512):
    """dev: bytearray ya da (okuma/yazma) dosya nesnesi gibi davranan bytearray. Gerekli bosluk: ilk bolumden once."""
    img = hdd_image(header_path)
    timestamp = bytes(dev[218:224])
    table = bytes(dev[440:510])
    dev[0:512] = img[0:512]
    dev[stage2_loc:stage2_loc + len(img) - 512] = img[512:]
    dev[0x1A4:0x1A4 + 8] = struct.pack("<Q", stage2_loc)
    dev[218:224] = timestamp
    dev[440:510] = table
    dev[510:512] = b"\x55\xaa"
    return len(img)
