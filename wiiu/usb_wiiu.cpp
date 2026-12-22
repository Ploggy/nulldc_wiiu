// FAT32 USB drives: raw sectors through libmocha, the filesystem through libfat (third_party/libfat).
#include <coreinit/filesystem_fsa.h>
#include "../third_party/libfat/include/fat.h"
#include <mocha/disc_interface.h>
#include <mocha/fsa.h>
#include <mocha/mocha.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "usb_wiiu.h"

namespace
{
int fsa = -1, dev = -1;
const char *dev_path;
bool mocha_up, mounted;

bool disc_startup() { return dev >= 0 || FSAEx_RawOpenEx(fsa, dev_path, &dev) >= 0; }
bool disc_inserted() { return dev >= 0; }
bool disc_read(uint32_t sector, uint32_t n, void *buf) { return FSAEx_RawReadEx(fsa, buf, 512, n, sector, dev) >= 0; }
bool disc_write(uint32_t sector, uint32_t n, const void *buf) { return FSAEx_RawWriteEx(fsa, buf, 512, n, sector, dev) >= 0; }
bool disc_clear() { return true; }
bool disc_shutdown()
{
    if (dev >= 0)
        FSAEx_RawCloseEx(fsa, dev);
    dev = -1;
    return true;
}
const DISC_INTERFACE disc = { DEVICE_TYPE_WII_U_USB,
                              FEATURE_MEDIUM_CANREAD | FEATURE_MEDIUM_CANWRITE | FEATURE_WII_U_USB,
                              disc_startup, disc_inserted, disc_read, disc_write, disc_clear, disc_shutdown };

uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// libfat finds MBR partitions itself (start 0); for a GPT disk, the first "basic data" partition's start
uint32_t gpt_start()
{
    static const uint8_t basic_data[16] = { 0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
                                            0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 };
    uint8_t *buf = (uint8_t *)memalign(0x40, 512);
    uint32_t start = 0;
    if (buf && disc_read(1, 1, buf) && !memcmp(buf, "EFI PART", 8) && le32(buf + 84) == 128)
    {
        const uint32_t table = le32(buf + 72);
        for (uint32_t i = 0; i < 32 && !start && (i % 4 || disc_read(table + i / 4, 1, buf)); i++)
            if (!memcmp(buf + i % 4 * 128, basic_data, 16))
                start = le32(buf + i % 4 * 128 + 32);
    }
    free(buf);
    return start;
}
}

bool wiiu_usb_mount()
{
    if (mounted)
        return true;
    if (!mocha_up && Mocha_InitLibrary() != MOCHA_RESULT_SUCCESS)
    {
        printf("[usb] Mocha not available, SD card only\\n");
        return false;
    }
    mocha_up = true;
    if (fsa < 0)
    {
        FSAInit();
        fsa = FSAAddClient(NULL);
        if (fsa < 0 || Mocha_UnlockFSClientEx(fsa) != MOCHA_RESULT_SUCCESS)
            return false;
    }
    // try each device: the first may be a Wii U formatted drive, which libfat leaves alone
    static const char *const devices[] = { "/dev/usb01", "/dev/usb02" };
    for (int i = 0; i < 2 && !mounted; i++)
    {
        dev_path = devices[i];
        if (!disc_startup())
            continue;
        mounted = fatMount("usb", &disc, gpt_start(), 64, 64);   // 64 pages of 32 KB
        if (mounted)
            printf("[usb] %s mounted as usb:\\n", dev_path);
        else
            disc_shutdown();
    }
    return mounted;
}

void wiiu_usb_unmount()
{
    if (mounted)
        fatUnmount("usb");
    mounted = false;
    disc_shutdown();
    if (fsa >= 0)
        FSADelClient(fsa);
    fsa = -1;
    if (mocha_up)
        Mocha_DeInitLibrary();
    mocha_up = false;
}
