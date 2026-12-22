// SPDX-License-Identifier: GPL-2.0-only
/* This file is part of lide.device
 * Copyright (C) 2023 Matthew Harlum <matt@harlum.net>
 */
#ifndef _DEVICE_H
#define _DEVICE_H
#include <dos/filehandler.h>
#include <exec/interrupts.h>
#include <exec/semaphores.h>
#include <devices/scsidisk.h>
#include <stdbool.h>
#define OAHR_MANUF_ID 5194
#define BSC_MANUF_ID  2092
#define A1K_MANUF_ID  2588

#define RIPPLE_PROD_ID 7

#define MAX_UNITS 4

#if AMIGAPCI
#define BOARD_BASE 0xDB0000
#define FAKE_CONFIGDEV 1
#endif

#ifdef SIMPLE_IDE
#define NO_AUTOCONFIG 1
#endif

#ifdef TF_IDE
#include "tfide.h"
#define NO_AUTOCONFIG 1
#define ATA_CHANNELS  1
#endif

#ifdef NO_AUTOCONFIG
#define FAKE_CONFIGDEV 1
#endif

// VSCode C/C++ extension doesn't like the asm("<reg>") syntax
#ifdef __INTELLISENSE__
#define asm(x)
#endif

enum xfer {
    longword_movem,
    longword_move,
    word_move,
    tf_block_move
};

typedef void (*ata_xfer_func)(void * asm("a0"), void * asm("a1"));

/**
 * Drive struct
 *
*/
struct Drive {
    volatile UWORD *data;
    volatile UBYTE *error_features;
    volatile UBYTE *sectorCount;
    volatile UBYTE *lbaLow;
    volatile UBYTE *lbaMid;
    volatile UBYTE *lbaHigh;
    volatile UBYTE *devHead;
    volatile UBYTE *status_command;
    volatile UBYTE *alt_status;
};

struct IDEUnit {
    struct MinNode mn_Node;
    struct ExecBase *SysBase;
    struct IOTask *itask;
    struct Drive drive;
    BYTE  (*write_taskfile)(struct IDEUnit *, UBYTE, uint64_t, UBYTE, UBYTE);
    enum  xfer xferMethod;
    ata_xfer_func read_fast;
    ata_xfer_func write_fast;
    ata_xfer_func read_unaligned;
    ata_xfer_func write_unaligned;
    volatile UBYTE *shadowDevHead;
    volatile void  *changeInt;
    struct SCSICmd *scsiCmd;
    struct SCSICmd *senseCmd;
    UBYTE unitNum;
    UBYTE deviceType;
    UBYTE last_error[7];
    UWORD openCount;
    UWORD changeCount;
    UWORD lastChangeCount;
    UWORD heads;
    UWORD sectorsPerTrack;
    UWORD blockSize;
    UWORD blockShift;
    ULONG cylinders;
    uint64_t logicalSectors;
    struct MinList changeInts;
    UBYTE multipleCount;
    struct {
        unsigned char primary : 1;
        unsigned char present : 1;
        unsigned char atapi : 1;
        unsigned char mediumPresent : 1;
        unsigned char xferMultiple : 1;
        unsigned char lba : 1;
        unsigned char lba48 : 1;
        unsigned char scsiCmdInUse : 1;
        unsigned char senseCmdInUse : 1;
        unsigned char mediaChangePending : 1;
    } flags;
};

struct DeviceBase {
    struct Library         lib;
    struct ExecBase        *SysBase;
    struct Library         *ExpansionBase;
    BPTR                   saved_seg_list;
    bool                   isOpen;
    ULONG                  numUnits;
    ULONG                  highestUnit;
    UBYTE                  numTasks;
    struct MinList         units;
    struct SignalSemaphore ulSem;
    struct MinList         ideTasks;
};

struct IOTask {
    struct MinNode     mn_Node;
    struct Task        *task;
    struct Task        *parent;
    struct ExecBase    *SysBase;
    struct DeviceBase  *dev;
    struct ConfigDev   *cd;
    struct MsgPort     *iomp;
    struct MsgPort     *timermp;
    struct MsgPort     *dcTimerMp;
    struct timerequest *tr;
    struct timerequest *dcTimerReq;
    volatile bool      active;
    volatile bool      paused;
    bool               hasRemovables;
    bool               dcTimerArmed;
    UBYTE              shadowDevHead;
    UBYTE              boardNum;
    UBYTE              taskNum;
    UBYTE              channel;
#ifdef TF_IDE
    struct TFController tf;
#endif
};

struct LoadFSCtx {
    struct ExecBase *SysBase;
    BPTR cdfs_seg;
    bool cdfs_active;
};

#define STR(s) #s      /* Turn s into a string literal without expanding macro definitions (however, \
                          if invoked from a macro, macro arguments are expanded). */
#define XSTR(s) STR(s) /* Turn s into a string literal after macro-expanding it. */

#ifndef LIDE_IS_SCSI
#define DEVICE_NAME "lide.device"
#else
#define DEVICE_NAME "scsi.device"
#endif

#define DEVICE_ID_STRING "lide " XSTR(DEVICE_VERSION) "." XSTR(DEVICE_REVISION) " (" XSTR(BUILD_DATE) ") " XSTR(GIT_REF)

// The build process will define the version/revision based on the latest git tag
#ifndef DEVICE_VERSION
#define DEVICE_VERSION 40
#define DEVICE_REVISION 0
#endif

#define DEVICE_PRIORITY 10

/**
 * ObtainSemaphoreRead
 *
 * Obtain a semaphore for reading
 * ObtainSemaphoreShared() needs Kickstart 2.0 (V36), so fall back to an exclusive lock on older versions
 *
 * Requires SysBase to be in scope
 */
#define ObtainSemaphoreRead(sem)                    \
    do {                                            \
        if (SysBase->LibNode.lib_Version >= 36) {   \
            ObtainSemaphoreShared(sem);             \
        } else {                                    \
            ObtainSemaphore(sem);                   \
        }                                           \
    } while (0)

#endif
