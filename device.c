// SPDX-License-Identifier: GPL-2.0-only
/* This file is part of lide.device
 * Copyright (C) 2023 Matthew Harlum <matt@harlum.net>
 */
#include <devices/scsidisk.h>
#include <devices/timer.h>
#include <devices/trackdisk.h>
#include <exec/errors.h>
#include <exec/execbase.h>
#include <exec/resident.h>
#include <hardware/cia.h>
#include <proto/exec.h>
#include <proto/expansion.h>
#include <resources/filesysres.h>

#include <string.h>
#include <stdio.h>
#include <limits.h>

#include "ata.h"
#include "atapi.h"
#include "device.h"
#include "iotask.h"
#include "newstyle.h"
#include "td64.h"
#include "debug.h"
#include "lide_alib.h"
#include "3rdparty/mounter/mounter.h"

#ifdef FAKE_CONFIGDEV
extern UBYTE bootblock, bootblock_end;
#endif

extern const char device_name[];
extern const char device_id_string[];
extern int endskip;
static struct Library * init(BPTR seg_list asm("a0"), ULONG cookie asm("d0"), BPTR cdfs_seg asm("d1"));

/*-----------------------------------------------------------
A library or device with a romtag should start with moveq #-1,d0 (to
safely return an error if a user tries to execute the file), followed by a
Resident structure.
------------------------------------------------------------*/
int __attribute__((no_reorder)) _start()
{
    return -1;
}


__attribute__((used,no_reorder))
static const struct Resident romTag = {
    .rt_MatchWord = RTC_MATCHWORD,
    .rt_MatchTag  = (APTR)&romTag,
    .rt_EndSkip   = (APTR)&endskip,
    .rt_Flags     = RTF_COLDSTART,
    .rt_Version   = DEVICE_VERSION,
    .rt_Type      = NT_DEVICE,
    .rt_Pri       = DEVICE_PRIORITY,
    .rt_Name      = (APTR)&device_name,
    .rt_IdString  = (APTR)&device_id_string,
    .rt_Init      = (APTR)init
};

const char device_name[] = DEVICE_NAME;
const char device_id_string[] = DEVICE_ID_STRING;

/**
 * set_dev_name
 *
 * Try to set a unique drive name
 * will prepend 2nd/3rd/4th. etc to the beginning of device_name
*/
char * set_dev_name(struct DeviceBase *dev) {
    struct ExecBase *SysBase = dev->SysBase;

    const ULONG device_prefix[] = {' nd.', ' rd.', ' th.'};
    char * devName = (char *)device_name;

    /* Prefix the device name if a device with the same name already exists */
    for (int i=0; i<8; i++) {
        if (FindName(&SysBase->DeviceList,devName)) {
            if (i == 0) {
                devName = AllocMem(sizeof(device_name)+4,MEMF_ANY|MEMF_CLEAR);
                if (devName == NULL) return NULL;
                strcpy(devName + 4,device_name);
            }

            switch (i) {
                case 0:
                    *(ULONG *)devName = device_prefix[0];
                    break;
                case 1:
                    *(ULONG *)devName = device_prefix[1];
                    break;
                default:
                    *(ULONG *)devName = device_prefix[2];
                    break;
            }
            *(char *)devName = '2' + i;
        } else {
            Info("Device name: %s\n",devName);
            return devName;
        }
    }

    Info("Couldn't set device name.\n");
    // if devName doesn't point to the const device_name then we need to free up that memory
    if (devName != device_name) FreeMem(devName,sizeof(device_name)+4);
    return NULL;
}

#ifdef FAKE_CONFIGDEV
/**
 * CreateFakeConfigDev
 * Create fake ConfigDev and DiagArea to support autoboot without requiring real autoconfig device.
 * Adapted from mounter.c by Toni Wilen
 *
 * @param SysBase Pointer to SysBase
 * @param ExpansionBase Pointer to ExpansionBase
 * @returns Pointer to a ConfigDev struct
 */
struct ConfigDev *CreateFakeConfigDev(struct ExecBase *SysBase, struct Library *ExpansionBase)
{
    struct ConfigDev *cd;

    cd = AllocConfigDev();
    if (cd) {
        cd->cd_BoardAddr = NULL;
        cd->cd_BoardSize = 0;
        cd->cd_Rom.er_Type = ERTF_DIAGVALID;
        ULONG bbSize = &bootblock_end - &bootblock;
        ULONG daSize = sizeof(struct DiagArea) + bbSize;
        struct DiagArea *diagArea = AllocMem(daSize, MEMF_CLEAR | MEMF_PUBLIC);
        if (diagArea) {
            diagArea->da_Config     = DAC_CONFIGTIME;
            diagArea->da_BootPoint  = sizeof(struct DiagArea);
            diagArea->da_Size       = (UWORD)daSize;
            CopyMem(&bootblock, diagArea+1, bbSize);
            // cd_Rom.er_Reserved0c is used as a pointer to diagArea by strap
            ULONG *da_Pointer = (ULONG *)&cd->cd_Rom.er_Reserved0c;
            *da_Pointer = (ULONG)diagArea;
        } else {
            FreeConfigDev(cd);
            cd = NULL;
        }
    }
    return cd;
}
#endif

/**
 * sleep
 *
 * @param seconds Seconds to wait
 * @param microseconds Microseconds to wait
*/
#pragma GCC push_options
#pragma GCC diagnostic ignored "-Wunused-function"
static void sleep(ULONG seconds, ULONG microseconds) {
#pragma GCC pop_options
    struct ExecBase *SysBase = *(struct ExecBase**)4UL;

    struct timerequest *tr = NULL;
    struct MsgPort     *iomp = NULL;


    if ((iomp = L_CreatePort(NULL,0))) {
        if ((tr = (struct timerequest *)L_CreateExtIO(iomp, sizeof(struct timerequest)))) {
            if ((OpenDevice("timer.device",UNIT_VBLANK,(struct IORequest *)tr,0)) == 0) {
                tr->tr_node.io_Command = TR_ADDREQUEST;
                tr->tr_time.tv_sec = seconds;
                tr->tr_time.tv_micro = microseconds;
                DoIO((struct IORequest *)tr);
                CloseDevice((struct IORequest *)tr);
            }
            L_DeleteExtIO((struct IORequest *)tr);
        }
        L_DeletePort(iomp);
    }
}

#if CDBOOT
/**
 * FindCDFS
 *
 * Look for a CD Filesystem in FileSystem.resource
 *
 * @return BOOL True if CDFS found
*/
static BOOL FindCDFS() {
    struct ExecBase *SysBase = *(struct ExecBase **)4UL;
    struct FileSysResource *fsr = OpenResource(FSRNAME);
    struct FileSysEntry *fse;

    if (fsr == NULL) return FALSE;

    for (fse = (struct FileSysEntry *)fsr->fsr_FileSysEntries.lh_Head; fse->fse_Node.ln_Succ != NULL; fse = (struct FileSysEntry *)fse->fse_Node.ln_Succ) {
        if (fse->fse_DosType == 'CD01') return TRUE;
    }

    return FALSE;
}
#endif

/**
 * ioreq_is_valid
 *
 * Check if the supplied IOReq points to a valid unit
 *
 * @param dev Pointer to DeviceBase
 * @param ior The ioreq to test
 * @returns bool
 */
static bool ioreq_is_valid(struct DeviceBase *dev, struct IORequest *ior) {
    struct ExecBase *SysBase = dev->SysBase;
    bool found = false;

    struct IDEUnit *unit;

    ObtainSemaphoreRead(&dev->ulSem);

    for (unit = (struct IDEUnit *)dev->units.mlh_Head;
         unit->mn_Node.mln_Succ != NULL;
         unit = (struct IDEUnit *)unit->mn_Node.mln_Succ) {
            if (unit == (struct IDEUnit *)ior->io_Unit) {
                found = true;
                break;
            }
         }

    ReleaseSemaphore(&dev->ulSem);

    if (!found) return false;

    if ((struct Device *)dev != ior->io_Device) return false;

    return true;
}

/**
 * Cleanup
 *
 * Free used resources back to the system
*/
static void Cleanup(struct DeviceBase *dev) {
    Info("Cleaning up...\n");
    struct ExecBase *SysBase = *(struct ExecBase **)4UL;
    char *devName = dev->lib.lib_Node.ln_Name;

    if (dev->ExpansionBase) CloseLibrary((struct Library *)dev->ExpansionBase);

    struct IOTask *itask, *next;

    for (itask = (struct IOTask *)dev->ideTasks.mlh_Head;
         itask->mn_Node.mln_Succ != NULL;
         itask = next)
    {
        next = (struct IOTask *)itask->mn_Node.mln_Succ;
        itask->cd->cd_Flags |= CDF_CONFIGME;
        FreeMem(itask,sizeof(struct IOTask));
    }

    // if devName doesn't point to the const device_name then we need to free up that memory
    if (devName != device_name) {
        FreeMem(devName,sizeof(device_name)+4);
        devName = NULL;
    }

    FreeMem((char *)dev - dev->lib.lib_NegSize, dev->lib.lib_NegSize + dev->lib.lib_PosSize);
}

#ifndef ATA_CHANNELS
/**
 * detectChannels
 *
 * Detect how many IDE Channels this board has
 * @param cd Pointer to the ConfigDev struct for this board
 * @returns number of channels
*/
static BYTE detectChannels(struct ConfigDev *cd) {
    if ((cd->cd_Rom.er_Manufacturer == OAHR_MANUF_ID) && (cd->cd_Rom.er_Product == RIPPLE_PROD_ID))
        return 2;

    UBYTE *drvsel = cd->cd_BoardAddr + CHANNEL_0 + ata_reg_devHead;

    *drvsel = 0xE0; // Select the primary drive + poke IDE to turn off ROM

    if (cd->cd_Rom.er_Manufacturer == BSC_MANUF_ID || cd->cd_Rom.er_Manufacturer == A1K_MANUF_ID) {
        // On the AT-Bus 2008 (Clone) the ROM is selected on the lower byte when IDE_CS1 is asserted
        // Not a problem in single channel mode - the drive registers there only use the upper byte
        // If Status == Alt Status or it's an AT-Bus card then only one channel is supported.
        //
        // Check for the ROM Footer
        // On the AT-Bus 2008 clone it will still be there
        // On a Matze TK the ROM goes away and the board can do 2 channels
        ULONG signature = 0;
        char *romFooter = (char *)cd->cd_BoardAddr + 0xFFF8;

        if (cd->cd_Rom.er_InitDiagVec & 1 ||      // If the board has an odd offset then add it
            cd->cd_Rom.er_InitDiagVec == 0x100) { // WinUAE AT-Bus 2008 has DiagVec @ 0x100 but Driver is on odd offset
                romFooter++;
            }

        for (int i=0; i<4; i++) {
            signature <<= 8;
            signature |= *romFooter;
            romFooter += 2;
        }

        if (signature == 'LIDE') {
            Info("Channel detection: Saw ROM footer - assuming AT-Bus single channel mode\n");
            return 1;
        }
    }

    // Detect if there are 1 or 2 IDE channels on this board
    // 2 channel boards use the CS2 decode for the second channel
    volatile UBYTE *status     = cd->cd_BoardAddr + CHANNEL_0 + ata_reg_status;
    volatile UBYTE *alt_status = cd->cd_BoardAddr + CHANNEL_1 + ata_reg_altStatus;

    // Try a couple of times with a small delay
    // Some drives have been seen to be quite slow at resetting, and interfere with the channel detection unless there's a delay
    for (int i=0; i<4; i++) {
        sleep(0,250000); // 250ms
        if (*status != *alt_status) {
            return 2;
        }
    }

    return 1;

}
#endif

/**
 * init_device
 *
 * Scan for drives and initialize the driver if any are found
*/
struct Library * init_device(struct ExecBase *SysBase asm("a6"), BPTR seg_list asm("a0"), struct DeviceBase *dev asm("d0"))
{
    dev->SysBase = SysBase;
    Trace("Init dev, base: %08lx\n",dev);
    struct Library *ExpansionBase = NULL;

    char *devName;

    UBYTE numBoards = 0;

    if (!(devName = set_dev_name(dev))) return NULL;
    /* save pointer to our loaded code (the SegList) */
    dev->saved_seg_list       = seg_list;
    dev->lib.lib_Node.ln_Type = NT_DEVICE;
    dev->lib.lib_Node.ln_Name = devName;
    dev->lib.lib_Flags        = LIBF_SUMUSED | LIBF_CHANGED;
    dev->lib.lib_Version      = DEVICE_VERSION;
    dev->lib.lib_Revision     = DEVICE_REVISION;
    dev->lib.lib_IdString     = (APTR)device_id_string;

    dev->isOpen        = FALSE;
    dev->numUnits      = 0;
    dev->numTasks      = 0;

    L_NewList((struct List *)&dev->units);
    InitSemaphore(&dev->ulSem);

    L_NewList((struct List *)&dev->ideTasks);

    if (!(ExpansionBase = (struct Library *)OpenLibrary("expansion.library",0))) {
        Cleanup(dev);
        return NULL;
    } else {
        dev->ExpansionBase = ExpansionBase;
    }

    struct IOTask *itask;
    struct ConfigDev *cd;
    struct Task *self = FindTask(NULL);

#if !defined(BOARD_MANUF_ID) && !defined(BOARD_BASE)

    struct CurrentBinding cb;

    if (GetCurrentBinding(&cb,sizeof(struct CurrentBinding)) == 0) {
        Cleanup(dev);
        return NULL;
    }

    cd = cb.cb_ConfigDev;

    // Add an IO Task for each channel of each board
    // When loaded from Autoconfig ROM this will still only attach to one board.
    // If the driver is loaded by BindDrivers though then this should attach to multiple boards.
    for (cd = cb.cb_ConfigDev; cd != NULL; cd = cd->cd_NextCD) {

        if (!cd) {
            break;
        }

        if (!(cd->cd_Flags & CDF_CONFIGME)) {
            continue;
        }

        numBoards++;
#else
        /**
         * A ConfigDev is needed for Autoboot
         * If we are booting a non-autoconfig device we need to create a ConfigDev struct
         * This could also be done in mounter.c but that would create a new ConfigDev for each unit
         */
#ifdef TF_IDE
        struct TFController tf = {0};
        if (!tf_ide_init(ExpansionBase,&tf)) {
            Cleanup(dev);
            return NULL;
        }
#endif
        if ((cd = CreateFakeConfigDev(SysBase,ExpansionBase)) == NULL) {
            Info("Failed to create fake configdev\n");
            Cleanup(dev);
            return NULL;
        }
#ifdef BOARD_MANUF_ID
        struct ConfigDev *realcd;

        if (!(realcd = FindConfigDev(NULL,BOARD_MANUF_ID,BOARD_PROD_ID))) {
            Info("IDE interface not found\n");
            Cleanup(dev);
            return NULL;
        }
        APTR BOARD_BASE = realcd->cd_BoardAddr;
#endif
#ifdef TF_IDE
        cd->cd_BoardAddr = (APTR)tf.ide;
        cd->cd_BoardSize = 0xc000;
#else
        cd->cd_BoardAddr = (APTR)BOARD_BASE;
        cd->cd_BoardSize = 0x1000;
#endif
        numBoards = 1;
#endif
#ifndef ATA_CHANNELS
        UBYTE channels = detectChannels(cd);
#else
        UBYTE channels = ATA_CHANNELS;
#endif
        for (int c=0; c < channels; c++) {

            Info("Starting IO Task %ld\n",dev->numTasks);

            itask = AllocMem(sizeof(struct IOTask), MEMF_ANY|MEMF_CLEAR);

            if (itask == NULL) {
                Info("Couldn't allocate memory\n");
                break;
            }

            itask->SysBase       = SysBase;
            itask->dev           = dev;
            itask->cd            = cd;
            itask->channel       = c;
            itask->taskNum       = dev->numTasks;
            itask->parent        = self;
            itask->boardNum      = (numBoards - 1);
            itask->hasRemovables = false;
#ifdef TF_IDE
            itask->tf           = tf;
#endif

            SetSignal(0,SIGF_SINGLE);

            // Start the IO Task
            itask->task = L_CreateTask(ATA_TASK_NAME,TASK_PRIORITY,io_task,TASK_STACK_SIZE,itask);
            if (itask->task == NULL) {
                Info("IO Task %ld failed\n",itask->taskNum);
                FreeMem(itask,sizeof(struct IOTask));
                continue;
            } else {
                Trace("IO Task %ld created!, waiting for init\n",itask->taskNum);
            }

            // Wait for task to init
            Wait(SIGF_SINGLE);

            // If itask->active has been set to false it means the task exited
            if (itask->active == false) {
                Info("IO Task %ld exited.\n",itask->taskNum);
                FreeMem(itask,sizeof(struct IOTask));
                continue;
            }

            // Add the task to the list
            AddTail((struct List *)&dev->ideTasks,(struct Node *)&itask->mn_Node);
            dev->numTasks++;

            Trace("Claiming board %08lx\n",(ULONG)cd->cd_BoardAddr);
            cd->cd_Flags &= ~(CDF_CONFIGME);
            cd->cd_Driver = dev;
        }
#if !defined(BOARD_MANUF_ID) && !defined(BOARD_BASE)
    }
#endif
    Info("Detected %ld drives, %ld boards\n",((volatile struct DeviceBase *)dev)->numUnits, numBoards);

    if (dev->numTasks == 0) {
        Cleanup(dev);
        return NULL;
    }

    Info("Startup finished.\n");
    return (struct Library *)dev;

}

/*
 * device dependent expunge function
 * !!! CAUTION: This function runs in a forbidden state !!!
 * This call is guaranteed to be single-threaded; only one task
 * will execute your Expunge at a time.
 *
 * IMPORTANT: because Expunge is called from the memory allocator,
 * it may NEVER Wait() or otherwise take long time to complete.
*/
static BPTR expunge(struct DeviceBase *dev asm("a6"))
{
    Trace((CONST_STRPTR) "running expunge()\n");

    /**
     * Don't expunge
     *
     * If expunged the driver would be gone until reboot
    */

    dev->lib.lib_Flags |= LIBF_DELEXP;
    return 0;

}

/*
* device dependent open function
* !!! CAUTION: This function runs in a forbidden state !!!
* This call is guaranteed to be single-threaded; only one task
* will execute your Open at a time.
*/
static void open(struct DeviceBase *dev asm("a6"), struct IORequest *ioreq asm("a1"), ULONG unitnum asm("d0"), ULONG flags asm("d1"))
{
    struct ExecBase *SysBase = dev->SysBase;
    struct IDEUnit *unit = NULL;
    BYTE error = 0;
    bool found = false;

    dev->lib.lib_OpenCnt++; // Make sure we're not Expunged during open()

    Trace((CONST_STRPTR) "running open() for unitnum %ld\n",unitnum);

    /* IMPORTANT: Must return TDERR_BadUnitNum when lun > 0
     * SCSI Unit encoding places the LUN in the 10s column of the unit number
     * HDToolbox scans each LUN of a unit and stops searching if it sees an error other than TDERR_BadUnitNum
     * So if this is not returned, only one drive will ever be detected
    */
    UBYTE lun = unitnum / 10;
    unitnum = (unitnum % 10);

    if (lun != 0) {
        // No LUNs for IDE drives
        error = TDERR_BadUnitNum;
        goto exit;
    }

    if (unitnum > dev->highestUnit) {
        error = IOERR_OPENFAIL;
        goto exit;
    }

    ObtainSemaphoreRead(&dev->ulSem);

    for (unit = (struct IDEUnit *)dev->units.mlh_Head;
         unit->mn_Node.mln_Succ != NULL;
         unit = (struct IDEUnit *)unit->mn_Node.mln_Succ)
        {
            if (unit->unitNum == unitnum) {
                found = true;
                break;
            }
        }

    ReleaseSemaphore(&dev->ulSem);

    if (found == false || unit->flags.present == false) {
        error = TDERR_BadUnitNum;
        goto exit;
    }

    if (unit->itask->task == NULL || unit->itask->active == false) {
        error = IOERR_OPENFAIL;
        goto exit;
    }

    ioreq->io_Unit = (struct Unit *)unit;

    /* IMPORTANT: Mark IORequest as "complete" or otherwise CheckIO() may
     *            consider it as "in use" in spite of never having been
     *            used at all. This also avoids that WaitIO() will hang
     *            on an IORequest which has never been used.
     *
     *            Source: Olaf Barthel's Trackfile.device
     *            https://github.com/obarthel/trackfile-device
    */
    ioreq->io_Message.mn_Node.ln_Type = NT_REPLYMSG;

    unit->openCount++;
    dev->lib.lib_OpenCnt++;

    dev->lib.lib_Flags &= ~LIBF_DELEXP;

    if (!dev->isOpen)
    {
        dev->isOpen = TRUE;
    }
exit:
    if (error != 0) {
        /* IMPORTANT: Invalidate io_Device and io_Unit on open failure. */
        ioreq->io_Unit   = NULL;
        ioreq->io_Device = NULL;
    }

    ioreq->io_Error = error;

    dev->lib.lib_OpenCnt--;
}

/**
 * td_get_geometry
 *
 * Returns the cached geometry of a unit, this does not access the drive
 *
 * For ATAPI drives the geometry is updated when the media presence changes, see atapi_update_presence()
 * This does not wait for the media to become ready, use CMD_START first if that is needed (i.e for CD Boot)
 *
 * @param ioreq The IORequest
 * @returns IO Error, TDERR_DiskChanged if no media is present
 */
static BYTE td_get_geometry(struct IOStdReq *ioreq) {
    if (ioreq->io_Data == NULL || ((ULONG)ioreq->io_Data & 1))
        return IOERR_BADADDRESS;

    if (ioreq->io_Length < sizeof(struct DriveGeometry))
        return IOERR_BADLENGTH;

    struct DriveGeometry *geometry = (struct DriveGeometry *)ioreq->io_Data;
    struct IDEUnit *unit = (struct IDEUnit *)ioreq->io_Unit;

    if (!unit->flags.mediumPresent) return TDERR_DiskChanged;

    // Clear the geometry struct beforehand to make sure reserved / unused parts are zero
    memset(geometry,0,sizeof(struct DriveGeometry));

    if (unit->logicalSectors > ULONG_MAX) {
        geometry->dg_TotalSectors = ULONG_MAX;
    } else {
        geometry->dg_TotalSectors = unit->logicalSectors;
    }

    geometry->dg_SectorSize   = unit->blockSize;
    geometry->dg_Cylinders    = unit->cylinders;
    geometry->dg_CylSectors   = (unit->sectorsPerTrack * unit->heads);
    geometry->dg_Heads        = unit->heads;
    geometry->dg_TrackSectors = unit->sectorsPerTrack;
    geometry->dg_BufMemType   = MEMF_PUBLIC;
    geometry->dg_DeviceType   = unit->deviceType;
    geometry->dg_Flags        = (unit->flags.atapi) ? DGF_REMOVABLE : 0;

    ioreq->io_Actual = sizeof(struct DriveGeometry);

    return 0;
}

/*
 * device dependent close function
 * !!! CAUTION: This function runs in a forbidden state !!!
 * This call is guaranteed to be single-threaded; only one task
 * will execute your Close at a time.
 */
static BPTR close(struct DeviceBase *dev asm("a6"), struct IORequest *ioreq asm("a1"))
{
    if (ioreq_is_valid(dev,ioreq)) {
        struct IDEUnit *unit = (struct IDEUnit *)ioreq->io_Unit;
        Trace((CONST_STRPTR) "running close()\n");

        if (dev->lib.lib_OpenCnt) dev->lib.lib_OpenCnt--;

        if (unit->openCount > 0) unit->openCount--;

        if (dev->lib.lib_OpenCnt == 0 && (dev->lib.lib_Flags & LIBF_DELEXP))
            return expunge(dev);

    }

    ioreq->io_Unit   = NULL;
    ioreq->io_Device = NULL;
    return 0;
}

const UWORD supported_commands[] =
{
    CMD_CLEAR,
    CMD_UPDATE,
    CMD_READ,
    CMD_WRITE,
    CMD_START,
    CMD_STOP,
    TD_ADDCHANGEINT,
    TD_REMCHANGEINT,
    TD_REMOVE,
    TD_CHANGENUM,
    TD_CHANGESTATE,
    TD_EJECT,
    TD_GETGEOMETRY,
    TD_MOTOR,
    TD_PROTSTATUS,
    TD_READ64,
    TD_WRITE64,
    TD_FORMAT,
    TD_FORMAT64,
    ETD_READ,
    ETD_WRITE,
    ETD_FORMAT,
    NSCMD_ETD_READ64,
    NSCMD_ETD_WRITE64,
    NSCMD_ETD_FORMAT64,
    NSCMD_DEVICEQUERY,
    NSCMD_TD_READ64,
    NSCMD_TD_WRITE64,
    NSCMD_TD_FORMAT64,
    HD_SCSICMD,
    0
};

/**
 * begin_io
 *
 * Handle immediate requests and send any others to ide_task
*/
static void begin_io(struct DeviceBase *dev asm("a6"), struct IOStdReq *ioreq asm("a1"))
{
    struct ExecBase *SysBase = dev->SysBase;

    BYTE error = TDERR_NotSpecified;

    // Check that the IOReq has a sane Device / Unit pointer first
    if (ioreq_is_valid(dev,(struct IORequest *)ioreq)) {
        /* This makes sure that WaitIO() is guaranteed to work and
        * will not hang.
        *
        * Source: Olaf Barthel's Trackfile.device
        * https://github.com/obarthel/trackfile-device
        */
        ioreq->io_Message.mn_Node.ln_Type = NT_MESSAGE;

        struct IDEUnit *unit = (struct IDEUnit *)ioreq->io_Unit;

        if (ioreq == NULL || ioreq->io_Unit == 0) return;

        if (unit->itask == NULL || unit->itask->active == false) {

            // If the IO task is dead then we can only throw an error and reply now.
            ioreq->io_Error = IOERR_OPENFAIL;

            if (!(ioreq->io_Flags & IOF_QUICK)) {
                ReplyMsg(&ioreq->io_Message);
            }

            return;

        }

        switch (ioreq->io_Command) {
            case TD_MOTOR:
            case CMD_CLEAR:
            case CMD_UPDATE:
                ioreq->io_Actual = 0;
                error            = 0;
                break;

            case TD_CHANGENUM:
                ioreq->io_Actual = unit->changeCount;
                error            = 0;
                break;

            case TD_GETGEOMETRY:
                error = td_get_geometry(ioreq);
                break;

            case TD_REMOVE:
                unit->changeInt = ioreq->io_Data;
                error           = 0;
                break;


            case TD_ADDCHANGEINT:
                /**
                 * Important: We must *not* reply to this ioreq at all
                 * It will be held until TD_REMCHANGEINT is called on the same IOReq
                 * It should have been sent via SendIO() but we clear IOF_QUICK just to be sure
                 */
                Info("Addchangeint\n");

                ioreq->io_Flags &= ~IOF_QUICK;
                ioreq->io_Error = 0;
                Disable();
                AddHead((struct List *)&unit->changeInts,(struct Node *)&ioreq->io_Message.mn_Node);
                Enable();

                return; // Skip regular command termination

            case TD_REMCHANGEINT:
                error = 0;
                struct MinNode *changeint;
                // Must Disable() rather than Forbid()!
                Disable();
                for (changeint = unit->changeInts.mlh_Head; changeint->mln_Succ != NULL; changeint = changeint->mln_Succ) {
                    if (ioreq == (struct IOStdReq *)changeint) {
                        Remove(&ioreq->io_Message.mn_Node);
                        break;
                    }
                }
                Enable();
                break;

            case CMD_RESUME:
                if (unit->itask->paused) {
                    Signal(unit->itask->task,SIGBREAKF_CTRL_D);
                    error = 0;
                    unit->itask->paused = false;
                } else {
                    error = IOERR_ABORTED;
                }
                break;

            case CMD_PAUSE:
                if (unit->itask->paused) {
                    error = IOERR_UNITBUSY;
                    break;
                }
                goto sendToTask;

            // Begin IO Task commands //
            case CMD_START:
            case CMD_STOP:
                // Don't pass it to the task if it's not an atapi device
                if (!unit->flags.atapi) {
                    error = 0;
                    break;
                }
            case CMD_READ:
            case ETD_READ:
            case CMD_WRITE:
            case ETD_WRITE:
            case TD_FORMAT:
            case ETD_FORMAT:
                ioreq->io_Actual = 0; // Clear high offset for 32-bit commands
            case TD_CHANGESTATE:
            case TD_PROTSTATUS:
            case TD_EJECT:
            case TD_READ64:
            case TD_WRITE64:
            case TD_FORMAT64:
            case NSCMD_TD_READ64:
            case NSCMD_TD_WRITE64:
            case NSCMD_TD_FORMAT64:
            case NSCMD_ETD_READ64:
            case NSCMD_ETD_WRITE64:
            case NSCMD_ETD_FORMAT64:
            case CMD_XFER:
            case CMD_PIO:
            case HD_SCSICMD:
sendToTask:
                // Send all of these to ide_task
                ioreq->io_Flags &= ~IOF_QUICK;
                PutMsg(unit->itask->iomp,&ioreq->io_Message);
                return;
            // End IO Task commands //

            case NSCMD_DEVICEQUERY:
                if (ioreq->io_Data == NULL || ((ULONG)ioreq->io_Data & 1)) {
                    error = IOERR_BADADDRESS;
                    break;
                }
                if (ioreq->io_Length >= sizeof(struct NSDeviceQueryResult))
                {
                    struct NSDeviceQueryResult *result = ioreq->io_Data;

                    result->DevQueryFormat    = 0;
                    result->SizeAvailable     = sizeof(struct NSDeviceQueryResult);
                    result->DeviceType        = NSDEVTYPE_TRACKDISK;
                    result->DeviceSubType     = 0;
                    result->SupportedCommands = (UWORD *)supported_commands;

                    ioreq->io_Actual = sizeof(struct NSDeviceQueryResult);
                    error = 0;
                }
                else {
                    error = IOERR_BADLENGTH;
                }
                break;

            default:
                Warn("Unknown command %d\n", ioreq->io_Command);
                error = IOERR_NOCMD;
        }
    }

    ioreq->io_Error = error;

    if (ioreq && !(ioreq->io_Flags & IOF_QUICK)) {
        ReplyMsg(&ioreq->io_Message);
    }
}

/**
 * abort_io
 *
 * Abort io request
*/
static ULONG abort_io(struct DeviceBase *dev asm("a6"), struct IOStdReq *ioreq asm("a1"))
{
    struct ExecBase *SysBase = dev->SysBase;

    Trace((CONST_STRPTR) "running abort_io()\n");

    struct IORequest *io;

    BYTE error = 0; // 0 indicates that the IO was *NOT* aborted

    /* If the IO is still in queue then we can remove it
     * MUST be done inside a Disable()!
     *
     * Copied from Olaf Barthels Trackfile.device
     * https://github.com/obarthel/trackfile-device
     */
    if (ioreq_is_valid(dev,(struct IORequest *)ioreq)) {
        struct IDEUnit *unit = (struct IDEUnit *)ioreq->io_Unit;
        Disable();
        for (io = (struct IORequest *)unit->itask->iomp->mp_MsgList.lh_Head;
             io->io_Message.mn_Node.ln_Succ != NULL;
             io = (struct IORequest *)io->io_Message.mn_Node.ln_Succ)
        {
            if (io == (struct IORequest *)ioreq) {
                Remove(&io->io_Message.mn_Node);
                error = io->io_Error = IOERR_ABORTED;
                ReplyMsg(&io->io_Message);
                break;
            }
        }
        Enable();
    }
    return error;
}


static const ULONG device_vectors[] =
    {
        (ULONG)open,
        (ULONG)close,
        (ULONG)expunge,
        0, //extFunc not used here
        (ULONG)begin_io,
        (ULONG)abort_io,
        -1 //function table end marker
    };

/**
 * AdjustBootPriority
 *
 * Adjusts the boot priority of the first matching device in a mount list. Searches
 * for a device node with the specified name and increases its priority by the given
 * increment. Optionally checks gameport 1 button state before applying changes.
 * Re-orders the device in the priority list after modification.
 *
 * @param bootname BSTR name to match against device nodes
 * @param MountList Pointer to the mount list to traverse
 * @param checkFire If true, only modify when gameport 1 button is pressed
 * @param increment Amount to increase both device and boot node priorities
 */
void AdjustBootPriority(struct ExecBase *SysBase, char *deviceName, char *bootname, struct List *MountList, bool checkFire, int increment) {
    volatile struct CIA *ciaa = (struct CIA *)0x0bfe001;
    struct BootNode *bn;
    struct DeviceNode *dn;
    struct FileSysStartupMsg *fssm;

    for (bn = (struct BootNode *)MountList->lh_Head;
        bn->bn_Node.ln_Succ;
        bn = (struct BootNode *)bn->bn_Node.ln_Succ)
    {
        dn = bn->bn_DeviceNode;
        fssm = BADDR(dn->dn_Startup);

        if (!fssm) continue;

        char *bn_deviceName = (char *)BADDR(fssm->fssm_Device) + 1;

        // Only tweak boot nodes created by this instance
        if (strcmp(bn_deviceName,deviceName) != 0)
            continue;

        if (dn->dn_Priority != -128 && L_CompareBSTR(BADDR(dn->dn_Name),bootname)) {
            if(!checkFire || (ciaa->ciapra & CIAF_GAMEPORT1)==0) {
                dn->dn_Priority+=increment;
                bn->bn_Node.ln_Pri+=increment;
                Remove((struct Node *)bn);
                Enqueue(MountList,(struct Node *)bn);
                break;
            }
        }
    }
}

/**
 * TweakBootList
 *
 * Modifies boot device priorities in the expansion library mount list. Traverses all
 * boot nodes and increases priority (+1) for devices matching "BOOTxx" names (where xx
 * is the expansion library major version). Additionally boosts priority (+2) for
 * "BOOT00" devices when gameport 1 button is pressed. Skips devices with priority -128.
 *
 * @param SysBase Pointer to the ExecBase system library base
 */
void TweakBootList(struct ExecBase *SysBase, char *deviceName) {
    struct ExpansionBase *ExpansionBase;

    if ((ExpansionBase = (struct ExpansionBase *)OpenLibrary("expansion.library",0))) {
        char bootname[] = "\6BOOT00"; // BSTR

        UWORD major = (ExpansionBase->LibNode.lib_Version)%100;  // we assume version number is under 100, but better safe than sorry

        Forbid();

        AdjustBootPriority(SysBase,deviceName,bootname,&ExpansionBase->MountList,true,2);

        bootname[5]=0x30+(major/10);
        bootname[6]=0x30+(major%10);

        AdjustBootPriority(SysBase,deviceName,bootname,&ExpansionBase->MountList,false,1);

        Permit();

        CloseLibrary((struct Library *)ExpansionBase);
    }
}

/**
 * FindRomtag
 * Search for a Romtag and return a pointer if found.
 *
 * @param seglist Seglist to search
 * @return Pointer to Romtag if found, NULL if not
 */
static struct Resident *FindRomtag(BPTR seg_list) {
    UWORD *needle = BADDR(seg_list);
    struct Resident *rt;

    if (seg_list == 0) return NULL;

    for (int i=0; i < 8192; i++) {
        rt = (struct Resident *)needle;
        if (rt->rt_MatchWord == RTC_MATCHWORD && rt->rt_MatchTag == rt)
            return rt;

        needle++;
    }

    return NULL;
}

/**
 * FreeSegList
 * Does what the name implies
 *
 * @param SysBase
 * @param Seglist
 */
static void FreeSeglist(struct ExecBase *SysBase, BPTR seglist) {
	ULONG *seg;
	ULONG size;
	BPTR next;

	while (seglist != 0) {
		seg = (ULONG *)BADDR(seglist - 1);
		next = (BPTR)seg[1];
		size = seg[0];
		FreeMem(seg,size);
		seglist = next;
	}
}

/**
 * LoadCDFS
 * Mounter callback to load a filesystem on demand
 * In this case only CDFS is currently supported
 *
 * @param id1 DosType
 * @param id2 DosType
 * @param ctx Pointer to the LoadCDFS context
 */
static LONG LoadCDFS(ULONG id1, ULONG id2, void *ctx) {
    struct LoadFSCtx *fsctx = (struct LoadFSCtx *)ctx;
    struct ExecBase *SysBase = fsctx->SysBase;
    struct Resident *cdfs = NULL;

    if (fsctx->cdfs_active || fsctx->cdfs_seg == 0) return 0;

    if ((id1 == 'CD01' || id1 == 'CDVD') ||
        (id2 == 'CD01' || id2 == 'CDVD')) {
            if ((cdfs = FindRomtag(fsctx->cdfs_seg))) {
                InitResident(cdfs,fsctx->cdfs_seg);
                fsctx->cdfs_active = true;
                return 1;
            }
        }

    return 0;
}

/**
 * init
 *
 * Create the device and add it to the system if init_device succeeds
*/
static struct Library * init(BPTR seg_list asm("a0"), ULONG cookie asm("d0"), BPTR cdfs_seg asm("d1"))
{
    BOOL CDBoot = FALSE;
    struct ExecBase *SysBase = *(struct ExecBase **)4UL;
    Info("Init driver.\n");
    struct DeviceBase *mydev = (struct DeviceBase *)MakeLibrary((ULONG *)&device_vectors,  // Vectors
                                                                NULL,                      // InitStruct data
                                                                (APTR)init_device,         // Init function
                                                                sizeof(struct DeviceBase), // Library data size
                                                                seg_list);                 // Segment list

#if CDBOOT
    CDBoot = (cookie == 'BOOT' && cdfs_seg != 0) || FindCDFS();
#endif

    struct LoadFSCtx ctx = {
        .SysBase     = SysBase,
        .cdfs_active = false,
        .cdfs_seg    = (cookie == 'BOOT') ? cdfs_seg : 0
    };

    if (mydev != NULL) {
        Info("Add Device.\n");
        AddDevice((struct Device *)mydev);

        struct IOTask *itask = (struct IOTask *)mydev->ideTasks.mlh_Head;

        if (!itask->mn_Node.mln_Succ) goto done;

        struct IDEUnit *u;
        ULONG numUnits = itask->dev->numUnits;
        ULONG units[numUnits+1];
        ULONG idx = 1;
        units[0] = 0;

        ObtainSemaphoreRead(&itask->dev->ulSem);

        for (u = (struct IDEUnit *)itask->dev->units.mlh_Head;
             u->mn_Node.mln_Succ != NULL;
             u = (struct IDEUnit *)u->mn_Node.mln_Succ)
        {
            // If CDBoot is disabled don't even bother telling mounter about the drive
            // This avoids needlessly spooling up the disc and reading it which adds a boot delay
            if (u->deviceType == DG_CDROM && !CDBoot) continue;
            if (idx > numUnits) break;
            units[0] +=1;
            units[idx++] = u->unitNum;
        }

        ReleaseSemaphore(&itask->dev->ulSem);

        struct MountStruct ms = {
            .deviceName        = mydev->lib.lib_Node.ln_Name,
            .creatorName       = mydev->lib.lib_Node.ln_Name,
            .SysBase           = SysBase,
            .cdBoot            = CDBoot,
            .luns              = false,
            .slowSpinup        = false,
            .ignoreLast        = true,
            .configDev         = itask->cd,
            .hostId            = 255,
            .LoadFileSys       = LoadCDFS,
            .LoadFileSysCtx    = (void *)&ctx,
            .unitNum           = units
        };

        MountDrive(&ms);

        if (!seg_list) // Only tweak if we're in boot
            TweakBootList(SysBase,mydev->lib.lib_Node.ln_Name);
    }

done:
    if (!ctx.cdfs_active) {
        FreeSeglist(SysBase,ctx.cdfs_seg);
    }

    return (struct Library *)mydev;
}
