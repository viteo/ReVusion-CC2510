#ifndef FLASH_LAYOUT_H
#define FLASH_LAYOUT_H

#include <stdint.h>

// Two flash maps: the CC2510's internal flash (the resident bootloader and
// the app it starts) and the SPI flash (image store + OTA staging).

// CC2510 internal flash: 2 KB bootloader at 0x0000 (pages 0..1), the app
// after it (pages 2..30; page 31 holds the lock bits).
#define BOOT_APP_ADDR 0x0800
#define BOOT_MAX_SIZE 0x7400 // 29,696 B max app

// Header of an OTA image staged in the SPI flash OTA region (written by
// xfer.c, read by bootloader.c).
typedef struct
{
    uint32_t magic;
    uint16_t length;
    uint16_t crc16;
} ota_hdr_t;

// The SPI flash on both known tags is a 1 Mbit part.
#define FLASH_SIZE 0x20000UL

// SPI flash map:
//
//   0x00000 .. OTA_FLASH_BASE-1   image-store ring (wear-levelled)
//   OTA_FLASH_BASE .. 0x1FFFF    OTA staging: header + app image
//
// OTA used to share the first image slot. Separating the two means an image
// upload never eats a history slot, and a staged OTA is never overwritten by
// a new image before the reboot that applies it.
//
// The OTA region must hold OTA_DATA_OFFSET + BOOT_MAX_SIZE (0x7500), so one
// 32 KB slot is enough for every current tag.
#define OTA_REGION_SIZE 0x8000UL
#define OTA_FLASH_BASE (FLASH_SIZE - OTA_REGION_SIZE)

#define OTA_DATA_OFFSET 0x100U
#define OTA_MAGIC 0x57463347UL // "G3FW"

#define IMG_REGION_SIZE (FLASH_SIZE - OTA_REGION_SIZE)

#endif
