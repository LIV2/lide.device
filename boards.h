// SPDX-License-Identifier: GPL-2.0-only
/* This file is part of lide.device
 * Copyright (C) 2026 Matthew Harlum <matt@harlum.net>
 */
#ifndef _BOARDS_H
#define _BOARDS_H

#define OAHR_MANUF_ID 5194
#define BSC_MANUF_ID  2092
#define A1K_MANUF_ID  2588

#define RIPPLE_PROD_ID 7

#if AMIGAPCI
#define BOARD_BASE 0xDB0000
#define FAKE_CONFIGDEV 1
#endif

#if defined(TF_IDE)
#include "tfide.h"
#define NO_AUTOCONFIG 1
#define ATA_CHANNELS  1
// Legacy TerribleFire IDE window; TF4060 uses its configured board address.
#define BOARD_BASE 0xDA4000
#define CHANNEL_0  0x0000
#define CHANNEL_1  0x1000
#define NEXT_REG   0x4

#elif defined(MB_IDE)
#include "mbide.h"
#define NO_AUTOCONFIG 1
#define ATA_CHANNELS  1
#define LIDE_IS_SCSI  1
// Exec keeps the resident with the highest version, this needs to beat the scsi.device in Kickstart
#define RESIDENT_VERSION 100
// A600/A1200, mb_ide_init() returns the actual base address
#define BOARD_BASE GAYLE_IDE_BASE
#define CHANNEL_0  0x0000
#define CHANNEL_1  0x1000
#define NEXT_REG   0x4

#elif defined(SIMPLE_IDE)
#define NO_AUTOCONFIG 1
#define BOARD_BASE 0xEF0000
#define CHANNEL_0  0x2000
#define CHANNEL_1  0x1000
#define NEXT_REG   0x4

#else

#define CHANNEL_0  0x1000
#define CHANNEL_1  0x2000
#define NEXT_REG   0x200

#endif

#ifdef NO_AUTOCONFIG
#define FAKE_CONFIGDEV 1
#endif

#endif