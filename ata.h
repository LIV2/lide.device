// SPDX-License-Identifier: GPL-2.0-only
/* This file is part of lide.device
 * Copyright (C) 2023 Matthew Harlum <matt@harlum.net>
 */
#ifndef _ATA_H
#define _ATA_H

#include <stdbool.h>
#include "boards.h"
#include "device.h"
#include "scsi.h"
#include <exec/types.h>

#define MAX_TRANSFER_SECTORS 256 // Max amount of sectors to transfer per read/write command
#if MAX_TRANSFER_SECTORS > 256
#error "MAX_TRANSFER_SECTORS cannot be larger than 256"
#endif

// BYTE Offsets
#define ata_reg_data         0*NEXT_REG
#define ata_reg_error        1*NEXT_REG
#define ata_reg_features     1*NEXT_REG
#define ata_reg_sectorCount  2*NEXT_REG
#define ata_reg_lbaLow       3*NEXT_REG
#define ata_reg_lbaMid       4*NEXT_REG
#define ata_reg_lbaHigh      5*NEXT_REG
#define ata_reg_devHead      6*NEXT_REG
#define ata_reg_status       7*NEXT_REG
#define ata_reg_command      7*NEXT_REG
#define ata_reg_altStatus    6*NEXT_REG

#define drv_sel_secondary (1<<4)

#define ata_flag_busy  (1<<7)
#define ata_flag_ready (1<<6)
#define ata_flag_df    (1<<5)
#define ata_flag_drq   (1<<3)
#define ata_flag_index (1<<1)
#define ata_flag_error (1<<0)

#define ata_err_flag_aborted (1<<2)

#define ATA_CMD_DEVICE_RESET       0x08
#define ATA_CMD_IDENTIFY           0xEC
#define ATA_CMD_READ               0x20
#define ATA_CMD_READ_EXT           0x24
#define ATA_CMD_READ_MULTIPLE      0xC4
#define ATA_CMD_READ_MULTIPLE_EXT  0x29
#define ATA_CMD_WRITE              0x30
#define ATA_CMD_WRITE_EXT          0x34
#define ATA_CMD_WRITE_MULTIPLE     0xC5
#define ATA_CMD_WRITE_MULTIPLE_EXT 0x39
#define ATA_CMD_SET_MULTIPLE       0xC6
#define ATA_CMD_SET_FEATURES       0xEF

// Identify data word offsets
#define ata_identify_cylinders       1
#define ata_identify_heads           3
#define ata_identify_sectors         6
#define ata_identify_serial          10
#define ata_identify_fw_rev          23
#define ata_identify_model           27
#define ata_identify_multiple        47
#define ata_identify_capabilities    49
#define ata_identify_logical_sectors 60
#define ata_identify_field_valid     53
#define ata_identify_pio_modes       64
#define ata_identify_features        83
#define ata_identify_lba48_sectors   100
#define ataf_multiple (1<<8)

#define ata_capability_lba (1<<9)
#define ata_capability_dma (1<<8)
#define ata_feature_lba48  (1<<10)

#define ata_field_valid_pio (1<<1) // Words 64-70 are valid
#define ata_pio_mode_3      (1<<0)
#define ata_pio_mode_4      (1<<1)

#define nIEN 0x02

enum xfer_dir {
    READ,
    WRITE
};

/**
 * Drive struct
 *
*/
struct Drive {
    volatile UWORD data[NEXT_REG/2];
    volatile UBYTE error_features[NEXT_REG];
    volatile UBYTE sectorCount[NEXT_REG];
    volatile UBYTE lbaLow[NEXT_REG];
    volatile UBYTE lbaMid[NEXT_REG];
    volatile UBYTE lbaHigh[NEXT_REG];
    volatile UBYTE devHead[NEXT_REG];
    volatile UBYTE status_command[NEXT_REG];
};

#define ATA_DRQ_WAIT_LOOP_US 1000
#define ATA_DRQ_WAIT_S 5
#define ATA_DRQ_WAIT_COUNT (ATA_DRQ_WAIT_S * 1000 * (1000 / ATA_DRQ_WAIT_LOOP_US))

#define ATA_BSY_WAIT_LOOP_US 1000
#define ATA_BSY_WAIT_S 10
#define ATA_BSY_WAIT_COUNT (ATA_BSY_WAIT_S * 1000 * (1000 / ATA_BSY_WAIT_LOOP_US))

#define ATA_RDY_WAIT_LOOP_US 1000
#define ATA_RDY_WAIT_S 3
#define ATA_RDY_WAIT_COUNT (ATA_RDY_WAIT_S * 1000 * (1000 / ATA_RDY_WAIT_LOOP_US))


bool ata_init_unit(struct IDEUnit *unit, void *base);
bool ata_select(struct IDEUnit *unit, UBYTE select, bool wait);
bool ata_identify(struct IDEUnit *, UWORD *);
BYTE ata_set_multiple(struct IDEUnit *unit, BYTE multiple);
void ata_set_xfer(struct IDEUnit *unit, enum xfer method);

BYTE ata_readwrite(void *buffer, uint64_t lba, ULONG count, ULONG *actual, struct IDEUnit *unit, enum xfer_dir dir);
BYTE ata_set_pio(struct IDEUnit *unit, UBYTE pio);
BYTE scsi_ata_passthrough( struct IDEUnit *unit, struct SCSICmd *cmd);
void ata_sense_desc(struct IDEUnit *unit, struct SCSI_ATA_DESC_RETURN *s, bool ck_cond);

void ata_read_unaligned_long(void *source asm("a0"), void *destination asm("a1"));
void ata_write_unaligned_long(void *source asm("a0"), void *destination asm("a1"));
void ata_read_unaligned_word(void *source asm("a0"), void *destination asm("a1"));
void ata_write_unaligned_word(void *source asm("a0"), void *destination asm("a1"));

#endif
