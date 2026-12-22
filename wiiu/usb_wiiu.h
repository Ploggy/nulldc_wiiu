// FAT32 USB drives: raw access through libmocha, the filesystem through libfat.
#pragma once

#define NULLDC_USB_HOME "usb:/wiiu/nulldc"

bool wiiu_usb_mount();     // true when a FAT32 volume is mounted as usb:
void wiiu_usb_unmount();   // only after every thread that reads files has stopped
