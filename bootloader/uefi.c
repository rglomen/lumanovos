/* =============================================================================
 *  LumanovOS Native x86_64 UEFI Onyukleyici (BOOTX64.EFI)
 *   - UEFI Graphics Output Protocol (GOP) uzerinden yuksek cozunurluklu 32-bpp
 *     dogrusal framebuffer secer ve cozunurluk listesini 0x5E00'e yazar
 *   - UEFI ConfigurationTable icinden ACPI 2.0 / 1.0 RSDP adresini bulur
 *   - \EFI\LUMANOV\KERNEL.BIN dosyasini yukler; ISO/CD veya USB canli kip icin
 *     BlockIO uzerinden LumFS bolumunu bellege alir
 *   - GetMemoryMap + ExitBootServices cagirir, bellek haritasini E820 bicimine
 *     birlestirerek cevirir, 4 GB 1:1 sayfa tablolarini kurar ve cekirdege atlar
 * ============================================================================= */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "boot.h"
#include "vga8x16.h"

typedef uint64_t UINTN;
typedef uint64_t EFI_STATUS;
typedef void    *EFI_HANDLE;
typedef uint64_t EFI_PHYSICAL_ADDRESS;
typedef uint16_t CHAR16;

#define EFI_SUCCESS 0ULL

typedef struct {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} EFI_GUID;

typedef struct {
    uint64_t Signature;
    uint32_t Revision;
    uint32_t HeaderSize;
    uint32_t CRC32;
    uint32_t Reserved;
} EFI_TABLE_HEADER;

typedef struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    void *Reset;
    EFI_STATUS (*OutputString)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, const CHAR16 *String);
    void *TestString;
    void *QueryMode;
    void *SetMode;
    void *SetAttribute;
    EFI_STATUS (*ClearScreen)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This);
    void *SetCursorPosition;
    void *EnableCursor;
    void *Mode;
} EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;

typedef enum {
    AllocateAnyPages = 0,
    AllocateMaxAddress = 1,
    AllocateAddress = 2
} EFI_ALLOCATE_TYPE;

typedef enum {
    EfiReservedMemoryType = 0,
    EfiLoaderCode = 1,
    EfiLoaderData = 2,
    EfiBootServicesCode = 3,
    EfiBootServicesData = 4,
    EfiRuntimeServicesCode = 5,
    EfiRuntimeServicesData = 6,
    EfiConventionalMemory = 7,
    EfiUnusableMemory = 8,
    EfiACPIReclaimMemory = 9,
    EfiACPIMemoryNVS = 10,
} EFI_MEMORY_TYPE;

typedef struct {
    uint32_t Type;
    uint32_t Pad;
    EFI_PHYSICAL_ADDRESS PhysicalStart;
    uint64_t VirtualStart;
    uint64_t NumberOfPages;
    uint64_t Attribute;
} EFI_MEMORY_DESCRIPTOR;

typedef enum {
    AllHandles = 0,
    ByRegisterNotify = 1,
    ByProtocol = 2
} EFI_LOCATE_SEARCH_TYPE;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    void *RaiseTPL;
    void *RestoreTPL;
    EFI_STATUS (*AllocatePages)(EFI_ALLOCATE_TYPE Type, EFI_MEMORY_TYPE MemType, UINTN Pages, EFI_PHYSICAL_ADDRESS *Memory);
    EFI_STATUS (*FreePages)(EFI_PHYSICAL_ADDRESS Memory, UINTN Pages);
    EFI_STATUS (*GetMemoryMap)(UINTN *MemoryMapSize, EFI_MEMORY_DESCRIPTOR *MemoryMap, UINTN *MapKey, UINTN *DescriptorSize, uint32_t *DescriptorVersion);
    EFI_STATUS (*AllocatePool)(EFI_MEMORY_TYPE PoolType, UINTN Size, void **Buffer);
    EFI_STATUS (*FreePool)(void *Buffer);
    void *CreateEvent;
    void *SetTimer;
    void *WaitForEvent;
    void *SignalEvent;
    void *CloseEvent;
    void *CheckEvent;
    void *InstallProtocolInterface;
    void *ReinstallProtocolInterface;
    void *UninstallProtocolInterface;
    EFI_STATUS (*HandleProtocol)(EFI_HANDLE Handle, const EFI_GUID *Protocol, void **Interface);
    void *Reserved;
    void *RegisterProtocolNotify;
    void *LocateHandle;
    void *LocateDevicePath;
    void *InstallConfigurationTable;
    void *LoadImage;
    void *StartImage;
    void *Exit;
    void *UnloadImage;
    EFI_STATUS (*ExitBootServices)(EFI_HANDLE ImageHandle, UINTN MapKey);
    void *GetNextMonotonicCount;
    EFI_STATUS (*Stall)(UINTN Microseconds);
    EFI_STATUS (*SetWatchdogTimer)(UINTN Timeout, uint64_t WatchdogCode, UINTN DataSize, CHAR16 *WatchdogData);
    void *ConnectController;
    void *DisconnectController;
    void *OpenProtocol;
    void *CloseProtocol;
    void *OpenProtocolInformation;
    void *ProtocolsPerHandle;
    EFI_STATUS (*LocateHandleBuffer)(EFI_LOCATE_SEARCH_TYPE SearchType, const EFI_GUID *Protocol, void *SearchKey, UINTN *NoHandles, EFI_HANDLE **Buffer);
    EFI_STATUS (*LocateProtocol)(const EFI_GUID *Protocol, void *Registration, void **Interface);
    void *InstallMultipleProtocolInterfaces;
    void *UninstallMultipleProtocolInterfaces;
} EFI_BOOT_SERVICES;

typedef struct {
    EFI_GUID VendorGuid;
    void    *VendorTable;
} EFI_CONFIGURATION_TABLE;

typedef struct {
    EFI_TABLE_HEADER                 Hdr;
    CHAR16                          *FirmwareVendor;
    uint32_t                         FirmwareRevision;
    EFI_HANDLE                       ConsoleInHandle;
    void                            *ConIn;
    EFI_HANDLE                       ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE                       StandardErrorHandle;
    void                            *StdErr;
    void                            *RuntimeServices;
    EFI_BOOT_SERVICES               *BootServices;
    UINTN                            NumberOfTableEntries;
    EFI_CONFIGURATION_TABLE         *ConfigurationTable;
} EFI_SYSTEM_TABLE;

typedef struct {
    uint32_t        Revision;
    EFI_HANDLE      ParentHandle;
    EFI_SYSTEM_TABLE *SystemTable;
    EFI_HANDLE      DeviceHandle;
    void           *FilePath;
    void           *Reserved;
    uint32_t        LoadOptionsSize;
    void           *LoadOptions;
    void           *ImageBase;
    uint64_t        ImageSize;
} EFI_LOADED_IMAGE_PROTOCOL;

typedef struct EFI_FILE_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (*Open)(struct EFI_FILE_PROTOCOL *This, struct EFI_FILE_PROTOCOL **NewHandle, const CHAR16 *FileName, uint64_t OpenMode, uint64_t Attributes);
    EFI_STATUS (*Close)(struct EFI_FILE_PROTOCOL *This);
    void *Delete;
    EFI_STATUS (*Read)(struct EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer);
    void *Write;
    void *GetPosition;
    void *SetPosition;
    EFI_STATUS (*GetInfo)(struct EFI_FILE_PROTOCOL *This, const EFI_GUID *InformationType, UINTN *BufferSize, void *Buffer);
} EFI_FILE_PROTOCOL;

typedef struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (*OpenVolume)(struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **Root);
} EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

typedef struct {
    uint64_t Size;
    uint64_t FileSize;
    uint64_t PhysicalSize;
} EFI_FILE_INFO_MIN;

typedef struct {
    uint32_t Version;
    uint32_t HorizontalResolution;
    uint32_t VerticalResolution;
    uint32_t PixelFormat;   /* 0=RGBX, 1=BGRX, 2=BitMask, 3=BltOnly */
    struct { uint32_t RedMask, GreenMask, BlueMask, ReservedMask; } PixelInformation;
    uint32_t PixelsPerScanLine;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
    uint32_t                              MaxMode;
    uint32_t                              Mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
    UINTN                                 SizeOfInfo;
    EFI_PHYSICAL_ADDRESS                  FrameBufferBase;
    UINTN                                 FrameBufferSize;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

typedef struct EFI_GRAPHICS_OUTPUT_PROTOCOL {
    EFI_STATUS (*QueryMode)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL *This, uint32_t ModeNumber, UINTN *SizeOfInfo, EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **Info);
    EFI_STATUS (*SetMode)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL *This, uint32_t ModeNumber);
    void *Blt;
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

typedef struct {
    uint32_t MediaId;
    uint8_t  RemovableMedia;
    uint8_t  MediaPresent;
    uint8_t  LogicalPartition;
    uint8_t  ReadOnly;
    uint8_t  WriteCaching;
    uint8_t  Pad[3];
    uint32_t BlockSize;
    uint32_t IoAlign;
    uint64_t LastBlock;
} EFI_BLOCK_IO_MEDIA;

typedef struct EFI_BLOCK_IO_PROTOCOL {
    uint64_t Revision;
    EFI_BLOCK_IO_MEDIA *Media;
    void *Reset;
    EFI_STATUS (*ReadBlocks)(struct EFI_BLOCK_IO_PROTOCOL *This, uint32_t MediaId, uint64_t LBA, UINTN BufferSize, void *Buffer);
} EFI_BLOCK_IO_PROTOCOL;

static const EFI_GUID LoadedImageGuid = {0x5B1B31A1,0x9562,0x11D2,{0x8E,0x3F,0x00,0xA0,0xC9,0x69,0x72,0x3B}};
static const EFI_GUID SimpleFsGuid    = {0x964E5B22,0x6459,0x11D2,{0x8E,0x39,0x00,0xA0,0xC9,0x69,0x72,0x3B}};
static const EFI_GUID FileInfoGuid    = {0x09576E92,0x6D3F,0x11D2,{0x8E,0x39,0x00,0xA0,0xC9,0x69,0x72,0x3B}};
static const EFI_GUID GopGuid         = {0x9042A9DE,0x23DC,0x4A38,{0x96,0xFB,0x7A,0xDE,0xD0,0x80,0x51,0x6A}};
static const EFI_GUID BlockIoGuid     = {0x964E5B21,0x6459,0x11D2,{0x8E,0x39,0x00,0xA0,0xC9,0x69,0x72,0x3B}};
static const EFI_GUID Acpi20Guid      = {0x8868E871,0xE4F1,0x11D3,{0xBC,0x22,0x00,0x80,0xC7,0x3C,0x88,0x81}};
static const EFI_GUID Acpi10Guid      = {0xEB9D2D30,0x2D88,0x11D3,{0x9A,0x16,0x00,0x90,0x27,0x3F,0xC1,0x4D}};

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)c;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d <= s || d >= s + n) return memcpy(dst, src, n);
    for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
    return dst;
}

static bool guid_eq(const EFI_GUID *a, const EFI_GUID *b) {
    const uint64_t *pa = (const uint64_t *)a, *pb = (const uint64_t *)b;
    return pa[0] == pb[0] && pa[1] == pb[1];
}

static bool bytes_eq(const void *a, const void *b, size_t n) {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return false;
    return true;
}

static void uefi_print(EFI_SYSTEM_TABLE *ST, const char *ascii) {
    if (!ST || !ST->ConOut) return;
    CHAR16 wbuf[128];
    size_t idx = 0;
    for (; *ascii; ascii++) {
        if (*ascii == '\n') {
            wbuf[idx++] = '\r';
            if (idx >= 120) { wbuf[idx] = 0; ST->ConOut->OutputString(ST->ConOut, wbuf); idx = 0; }
        }
        wbuf[idx++] = (uint8_t)*ascii;
        if (idx >= 120) { wbuf[idx] = 0; ST->ConOut->OutputString(ST->ConOut, wbuf); idx = 0; }
    }
    if (idx) { wbuf[idx] = 0; ST->ConOut->OutputString(ST->ConOut, wbuf); }
}

static bool try_load_file(EFI_BOOT_SERVICES *BS, EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs,
                          const CHAR16 *path, uint8_t **out_buf, UINTN *out_size) {
    EFI_FILE_PROTOCOL *root = 0, *file = 0;
    if (fs->OpenVolume(fs, &root) != EFI_SUCCESS || !root) return false;
    if (root->Open(root, &file, path, 1ULL /* Read */, 0) != EFI_SUCCESS || !file) {
        root->Close(root);
        return false;
    }
    uint8_t info_buf[256];
    UINTN info_sz = sizeof info_buf;
    if (file->GetInfo(file, &FileInfoGuid, &info_sz, info_buf) != EFI_SUCCESS) {
        file->Close(file); root->Close(root); return false;
    }
    uint64_t fsize = ((EFI_FILE_INFO_MIN *)info_buf)->FileSize;
    if (fsize == 0 || fsize > (16ULL << 20)) {
        file->Close(file); root->Close(root); return false;
    }
    EFI_PHYSICAL_ADDRESS phys = 0xFFFFFFFFULL;
    UINTN pages = (UINTN)((fsize + 4095) / 4096);
    if (BS->AllocatePages(AllocateMaxAddress, EfiLoaderData, pages, &phys) != EFI_SUCCESS) {
        file->Close(file); root->Close(root); return false;
    }
    UINTN rsz = (UINTN)fsize;
    if (file->Read(file, &rsz, (void *)phys) != EFI_SUCCESS || rsz != fsize) {
        BS->FreePages(phys, pages);
        file->Close(file); root->Close(root); return false;
    }
    file->Close(file);
    root->Close(root);
    *out_buf  = (uint8_t *)phys;
    *out_size = rsz;
    return true;
}

static void find_lumfs_ramdisk(EFI_BOOT_SERVICES *BS, struct boot_info *bi) {
    EFI_HANDLE *handles = 0;
    UINTN count = 0;
    if (BS->LocateHandleBuffer(ByProtocol, &BlockIoGuid, 0, &count, &handles) != EFI_SUCCESS) return;

    static uint8_t sec[4096];
    /* 1. Oncelik: ISO 9660 CD-ROM uzerinde LUMANOV.IMG -> LBA 4096 LumFS bolumu */
    for (UINTN i = 0; i < count; i++) {
        EFI_BLOCK_IO_PROTOCOL *bio = 0;
        if (BS->HandleProtocol(handles[i], &BlockIoGuid, (void **)&bio) != EFI_SUCCESS || !bio || !bio->Media)
            continue;
        if (!bio->Media->MediaPresent || bio->Media->BlockSize != 2048) continue;
        if (bio->ReadBlocks(bio, bio->Media->MediaId, 16, 2048, sec) != EFI_SUCCESS) continue;
        if (!bytes_eq(sec, "\001CD001", 6)) continue;
        if (bio->ReadBlocks(bio, bio->Media->MediaId, 22, 2048, sec) != EFI_SUCCESS) continue;

        size_t off = 0;
        while (off < 2048 && sec[off] > 0) {
            uint8_t rlen = sec[off];
            if (off + rlen > 2048) break;
            uint32_t flba  = *(uint32_t *)(sec + off + 2);
            uint8_t  nlen  = sec[off + 32];
            const uint8_t *nm = sec + off + 33;
            if (nlen >= 11 && bytes_eq(nm, "LUMANOV.IMG", 11)) {
                /* LUMFS_LBA = 4096 (512B sektor) = 1024 (2048B CD sektoru) */
                uint64_t fs_cd_lba = (uint64_t)flba + 1024ULL;
                if (bio->ReadBlocks(bio, bio->Media->MediaId, fs_cd_lba, 2048, sec) == EFI_SUCCESS &&
                    bytes_eq(sec, "LUMFS01", 7)) {
                    uint32_t total_blks = *(uint32_t *)(sec + 16);
                    uint64_t total_bytes = (uint64_t)total_blks * 4096ULL;
                    if (total_bytes > 0 && total_bytes <= (1024ULL << 20)) {
                        EFI_PHYSICAL_ADDRESS rd_phys = 0xFFFFFFFFULL;
                        UINTN pages = (UINTN)((total_bytes + 4095) / 4096);
                        if (BS->AllocatePages(AllocateMaxAddress, EfiLoaderData, pages, &rd_phys) == EFI_SUCCESS) {
                            /* 64 KB parcalar halinde hizli oku */
                            uint64_t rem = total_bytes, cur_lba = fs_cd_lba;
                            uint8_t *dst = (uint8_t *)rd_phys;
                            bool ok = true;
                            while (rem > 0) {
                                UINTN chunk = rem > 65536 ? 65536 : (UINTN)rem;
                                chunk = (chunk + 2047) & ~(UINTN)2047;
                                if (bio->ReadBlocks(bio, bio->Media->MediaId, cur_lba, chunk, dst) != EFI_SUCCESS) {
                                    ok = false; break;
                                }
                                dst += chunk;
                                cur_lba += chunk / 2048;
                                rem = rem > chunk ? rem - chunk : 0;
                            }
                            if (ok) {
                                bi->ramdisk_addr = rd_phys;
                                bi->ramdisk_size = total_bytes;
                                bi->flags |= BOOT_FLAG_CD;
                                BS->FreePool(handles);
                                return;
                            }
                            BS->FreePages(rd_phys, pages);
                        }
                    }
                }
            }
            off += rlen;
        }
    }

    /* 2. Yedek: 512-baytlik disk veya USB bolumu (cekirdek gercek diski bulursa bunu serbest birakir) */
    for (UINTN i = 0; i < count; i++) {
        EFI_BLOCK_IO_PROTOCOL *bio = 0;
        if (BS->HandleProtocol(handles[i], &BlockIoGuid, (void **)&bio) != EFI_SUCCESS || !bio || !bio->Media)
            continue;
        if (!bio->Media->MediaPresent || bio->Media->BlockSize != 512) continue;
        uint64_t cand_lbas[2] = { 0, 4096 };
        for (int c = 0; c < 2; c++) {
            uint64_t lba = cand_lbas[c];
            if (lba + 8 > bio->Media->LastBlock) continue;
            if (bio->ReadBlocks(bio, bio->Media->MediaId, lba, 512, sec) != EFI_SUCCESS) continue;
            if (!bytes_eq(sec, "LUMFS01", 7)) continue;
            uint32_t total_blks = *(uint32_t *)(sec + 16);
            uint64_t total_bytes = (uint64_t)total_blks * 4096ULL;
            if (total_bytes == 0 || total_bytes > (1024ULL << 20)) continue;
            EFI_PHYSICAL_ADDRESS rd_phys = 0xFFFFFFFFULL;
            UINTN pages = (UINTN)((total_bytes + 4095) / 4096);
            if (BS->AllocatePages(AllocateMaxAddress, EfiLoaderData, pages, &rd_phys) == EFI_SUCCESS) {
                uint64_t rem = total_bytes, cur_lba = lba;
                uint8_t *dst = (uint8_t *)rd_phys;
                bool ok = true;
                while (rem > 0) {
                    UINTN chunk = rem > 65536 ? 65536 : (UINTN)rem;
                    if (bio->ReadBlocks(bio, bio->Media->MediaId, cur_lba, chunk, dst) != EFI_SUCCESS) {
                        ok = false; break;
                    }
                    dst += chunk;
                    cur_lba += chunk / 512;
                    rem -= chunk;
                }
                if (ok) {
                    bi->ramdisk_addr = rd_phys;
                    bi->ramdisk_size = total_bytes;
                    BS->FreePool(handles);
                    return;
                }
                BS->FreePages(rd_phys, pages);
            }
        }
    }
    BS->FreePool(handles);
}

static void setup_gop(EFI_BOOT_SERVICES *BS, struct boot_info *bi, uint8_t *modes_blob) {
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = 0;
    if (BS->LocateProtocol(&GopGuid, 0, (void **)&gop) != EFI_SUCCESS || !gop || !gop->Mode)
        return;

    uint32_t best_mode = gop->Mode->Mode;
    int best_score = -1;
    uint32_t mcount = 0;
    uint16_t *mlist = (uint16_t *)(modes_blob + 4);

    for (uint32_t m = 0; m < gop->Mode->MaxMode; m++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = 0;
        UINTN isz = 0;
        if (gop->QueryMode(gop, m, &isz, &info) != EFI_SUCCESS || !info) continue;
        /* PixelBlueGreenRedReserved8BitPerColor (1) veya 32-bit BitMask (2) */
        if (info->PixelFormat != 1 && info->PixelFormat != 0 && info->PixelFormat != 2) continue;
        uint32_t w = info->HorizontalResolution, h = info->VerticalResolution;
        if (w < 800 || h < 600) continue;

        if (mcount < 32) {
            bool dup = false;
            for (uint32_t k = 0; k < mcount; k++)
                if (mlist[k * 2] == w && mlist[k * 2 + 1] == h) dup = true;
            if (!dup) {
                mlist[mcount * 2]     = (uint16_t)w;
                mlist[mcount * 2 + 1] = (uint16_t)h;
                mcount++;
            }
        }

        int score = 10;
        if (w == 1280 && h == 800) score = 100;
        else if (w == 1280 && h == 720) score = 95;
        else if (w == 1440 && h == 900) score = 90;
        else if (w == 1366 && h == 768) score = 85;
        else if (w == 1024 && h == 768) score = 80;
        else if (w == 1920 && h == 1080) score = 75;
        if (info->PixelFormat == 1) score += 2;     /* dogrudan BGRX */
        if (score > best_score) { best_score = score; best_mode = m; }
    }
    *(uint32_t *)modes_blob = mcount;

    if (best_mode != gop->Mode->Mode)
        gop->SetMode(gop, best_mode);

    if (gop->Mode->FrameBufferBase && gop->Mode->FrameBufferBase < 0x100000000ULL && gop->Mode->Info) {
        bi->fb_addr   = gop->Mode->FrameBufferBase;
        bi->fb_width  = gop->Mode->Info->HorizontalResolution;
        bi->fb_height = gop->Mode->Info->VerticalResolution;
        bi->fb_pitch  = gop->Mode->Info->PixelsPerScanLine * 4;
        bi->fb_bpp    = 32;
    }
}

struct boot_gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static uint64_t boot_gdt[4] = {
    0x0000000000000000ULL,
    0x00AF9A000000FFFFULL,  /* 0x08 64-bit kod */
    0x00CF92000000FFFFULL,  /* 0x10 veri */
    0x0000000000000000ULL,
};

EFI_STATUS EfiMain(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
    EFI_BOOT_SERVICES *BS = SystemTable->BootServices;
    BS->SetWatchdogTimer(0, 0, 0, 0);
    if (SystemTable->ConOut) SystemTable->ConOut->ClearScreen(SystemTable->ConOut);
    uefi_print(SystemTable, "LumanovOS UEFI x86_64 Onyukleyici v0.9\n");

    static struct boot_info bi_tmp;
    static uint8_t modes_tmp[256];
    memset(&bi_tmp, 0, sizeof bi_tmp);
    memset(modes_tmp, 0, sizeof modes_tmp);
    bi_tmp.magic = BOOT_MAGIC;
    bi_tmp.flags = BOOT_FLAG_UEFI;

    /* 1. ACPI 2.0 / 1.0 RSDP adresini bul */
    for (UINTN i = 0; i < SystemTable->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE *ct = &SystemTable->ConfigurationTable[i];
        if (guid_eq(&ct->VendorGuid, &Acpi20Guid)) {
            bi_tmp.rsdp_addr = (uint64_t)ct->VendorTable;
            break;
        }
        if (guid_eq(&ct->VendorGuid, &Acpi10Guid) && !bi_tmp.rsdp_addr)
            bi_tmp.rsdp_addr = (uint64_t)ct->VendorTable;
    }

    /* 2. KERNEL.BIN dosyasini yukle */
    static const CHAR16 kpath1[] = {'\\','E','F','I','\\','L','U','M','A','N','O','V','\\','K','E','R','N','E','L','.','B','I','N',0};
    static const CHAR16 kpath2[] = {'\\','K','E','R','N','E','L','.','B','I','N',0};
    uint8_t *kbuf = 0;
    UINTN ksize = 0;

    EFI_LOADED_IMAGE_PROTOCOL *li = 0;
    if (BS->HandleProtocol(ImageHandle, &LoadedImageGuid, (void **)&li) == EFI_SUCCESS && li && li->DeviceHandle) {
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = 0;
        if (BS->HandleProtocol(li->DeviceHandle, &SimpleFsGuid, (void **)&fs) == EFI_SUCCESS && fs) {
            if (!try_load_file(BS, fs, kpath1, &kbuf, &ksize))
                try_load_file(BS, fs, kpath2, &kbuf, &ksize);
        }
    }
    if (!kbuf) {
        EFI_HANDLE *fsh = 0;
        UINTN fsn = 0;
        if (BS->LocateHandleBuffer(ByProtocol, &SimpleFsGuid, 0, &fsn, &fsh) == EFI_SUCCESS) {
            for (UINTN i = 0; i < fsn && !kbuf; i++) {
                EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = 0;
                if (BS->HandleProtocol(fsh[i], &SimpleFsGuid, (void **)&fs) == EFI_SUCCESS && fs) {
                    if (!try_load_file(BS, fs, kpath1, &kbuf, &ksize))
                        try_load_file(BS, fs, kpath2, &kbuf, &ksize);
                }
            }
            BS->FreePool(fsh);
        }
    }
    if (!kbuf) {
        uefi_print(SystemTable, "HATA: \\EFI\\LUMANOV\\KERNEL.BIN bulunamadi!\n");
        for (;;) __asm__ volatile("hlt");
    }
    bi_tmp.kernel_sectors = (uint32_t)((ksize + 511) / 512);
    uefi_print(SystemTable, "  [OK] Cekirdek yuklendi\n");

    /* 3. LumFS bolumunu ara (ISO CD veya canli yedek) */
    find_lumfs_ramdisk(BS, &bi_tmp);
    if (bi_tmp.ramdisk_addr)
        uefi_print(SystemTable, "  [OK] LumFS bolumu bellege alindi\n");

    /* 4. Geecis sayfa tablolari icin 6 sayfa (< 4 GB, EfiRuntimeServicesData ile korunmus) */
    EFI_PHYSICAL_ADDRESS pt_phys = 0xFFFFFFFFULL;
    if (BS->AllocatePages(AllocateMaxAddress, EfiRuntimeServicesData, 6, &pt_phys) != EFI_SUCCESS) {
        uefi_print(SystemTable, "HATA: Sayfa tablosu ayrilamadi!\n");
        for (;;) __asm__ volatile("hlt");
    }
    memset((void *)pt_phys, 0, 6 * 4096);
    uint64_t *pml4 = (uint64_t *)pt_phys;
    uint64_t *pdpt = (uint64_t *)(pt_phys + 0x1000);
    pml4[0] = (uint64_t)pdpt | 3ULL;
    for (uint64_t g = 0; g < 4; g++) {
        uint64_t *pd = (uint64_t *)(pt_phys + 0x2000 + g * 0x1000);
        pdpt[g] = (uint64_t)pd | 3ULL;
        for (uint64_t i = 0; i < 512; i++)
            pd[i] = ((g << 30) | (i << 21)) | 0x83ULL;
    }

    /* 5. Grafik (GOP) kurulumu */
    setup_gop(BS, &bi_tmp, modes_tmp);

    /* 6. Bellek haritasini al ve ExitBootServices cagir */
    static uint8_t mmap_buf[32768];
    UINTN mmap_size = sizeof mmap_buf, map_key = 0, desc_size = 0;
    uint32_t desc_ver = 0;
    for (int tries = 0; tries < 4; tries++) {
        mmap_size = sizeof mmap_buf;
        if (BS->GetMemoryMap(&mmap_size, (EFI_MEMORY_DESCRIPTOR *)mmap_buf, &map_key, &desc_size, &desc_ver) != EFI_SUCCESS)
            continue;
        if (BS->ExitBootServices(ImageHandle, map_key) == EFI_SUCCESS)
            break;
    }

    __asm__ volatile("cli");

    /* CR0.WP kapat (UEFI bazi alt sayfalari salt-okunur isaretlemis olabilir), 4 GB 1:1 CR3 ve GDT yukle */
    uint64_t cr0;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1ULL << 16);
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0) : "memory");
    __asm__ volatile("mov %0, %%cr3" :: "r"(pt_phys) : "memory");

    struct boot_gdt_ptr gp = { sizeof(boot_gdt) - 1, (uint64_t)boot_gdt };
    __asm__ volatile(
        "lgdt %0\n\t"
        "mov $0x10, %%ax\n\t"
        "mov %%ax, %%ds\n\t"
        "mov %%ax, %%es\n\t"
        "mov %%ax, %%ss\n\t"
        :: "m"(gp) : "rax", "memory"
    );

    /* UEFI bellek haritasini E820 bicimine cevir ve ardisik bolgeleri birlestir */
    UINTN ndesc = desc_size ? mmap_size / desc_size : 0;
    uint32_t e_cnt = 0;
    for (UINTN i = 0; i < ndesc; i++) {
        EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)(mmap_buf + i * desc_size);
        if (d->NumberOfPages == 0) continue;
        uint32_t etype = E820_RESERVED;
        switch (d->Type) {
        case EfiLoaderCode:
        case EfiLoaderData:
        case EfiBootServicesCode:
        case EfiBootServicesData:
        case EfiConventionalMemory:
            etype = E820_USABLE;
            break;
        case EfiACPIReclaimMemory:
            etype = E820_ACPI;
            break;
        case EfiACPIMemoryNVS:
            etype = E820_NVS;
            break;
        default:
            etype = E820_RESERVED;
            break;
        }
        uint64_t base = d->PhysicalStart;
        uint64_t len  = d->NumberOfPages * 4096ULL;
        if (e_cnt > 0 && bi_tmp.mmap[e_cnt - 1].type == etype &&
            bi_tmp.mmap[e_cnt - 1].base + bi_tmp.mmap[e_cnt - 1].length == base) {
            bi_tmp.mmap[e_cnt - 1].length += len;
        } else if (e_cnt < E820_MAX) {
            bi_tmp.mmap[e_cnt].base   = base;
            bi_tmp.mmap[e_cnt].length = len;
            bi_tmp.mmap[e_cnt].type   = etype;
            bi_tmp.mmap[e_cnt].acpi   = 1;
            e_cnt++;
        }
    }
    bi_tmp.mmap_count = e_cnt;

    /* 0x6000 font, 0x5E00 cozunurluk tablosu, 0x5000 boot_info ve 0x100000 kernel kopyasi */
    memcpy((void *)0x6000ULL, uefi_font_8x16, 4096);
    bi_tmp.font_addr = 0x6000ULL;
    memcpy((void *)BOOT_MODES_ADDR, modes_tmp, sizeof modes_tmp);
    memcpy((void *)0x5000ULL, &bi_tmp, sizeof bi_tmp);
    memmove((void *)0x100000ULL, kbuf, ksize);

    /* Cekirdek _start (0x100000) noktasina CS=0x08 ve SysV RDI=0x5000 ile atla */
    __asm__ volatile(
        "mov $0x90000, %%rsp\n\t"
        "mov $0x5000, %%rdi\n\t"
        "pushq $0x08\n\t"
        "pushq $0x100000\n\t"
        "lretq\n\t"
        ::: "memory"
    );
    __builtin_unreachable();
}
