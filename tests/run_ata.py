#!/usr/bin/env python3
"""Exercise production ATA control flow with host-side MMIO/Exec mocks.

The functions are extracted from the driver, with only register reads and
architecture-specific delay helpers intercepted. This is not a timing or
hardware test. Run: python3 tests/run_ata.py
"""
from pathlib import Path
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def function(filename, name):
    source = (ROOT / filename).read_text()
    match = re.search(r"^(?:static )?(?:inline )?(?:bool|BYTE|void) "
                      + name + r"\([^\n]*\)\s*\{", source, re.M)
    assert match, name
    end = source.index("\n}", match.end()) + 2
    body = source[match.start():end]
    body = re.sub(r"\*unit->drive->status_command = ([^;]+);",
                  r"issue_command(\1);", body)
    body = re.sub(r"\*(unit->drive->(?:error_features|sectorCount|lbaLow|lbaMid"
                  r"|lbaHigh))\s*=(?!=)\s*([^;]+);",
                  r"write_register(\1, \2);", body)
    body = body.replace("*unit->drive->status_command", "read_status()")
    body = body.replace("*unit->alt_status", "read_status()")
    line = source.count("\n", 0, match.start()) + 1
    return f'#line {line} "{filename}"\n{body}\n'


preamble = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int8_t BYTE;
typedef uint8_t UBYTE;
typedef uint16_t UWORD;
typedef uintptr_t ULONG;
#define Trace(...) ((void)0)
#define ata_flag_busy 128
#define ata_flag_ready 64
#define ata_flag_df 32
#define ata_flag_drq 8
#define ata_flag_error 1
#define ATA_DRQ_WAIT_LOOP_US 1000
#define ATA_DRQ_WAIT_COUNT 3
#define ATA_BSY_WAIT_COUNT 3
#define ATA_BSY_WAIT_LOOP_US 1000
#define ATA_RDY_WAIT_COUNT 3
#define MAX_TRANSFER_SECTORS 256
#define ATA_CMD_READ 0x20
#define ATA_CMD_READ_EXT 0x24
#define ATA_CMD_READ_MULTIPLE 0xc4
#define ATA_CMD_READ_MULTIPLE_EXT 0x29
#define ATA_CMD_WRITE 0x30
#define ATA_CMD_WRITE_EXT 0x34
#define ATA_CMD_WRITE_MULTIPLE 0xc5
#define ATA_CMD_WRITE_MULTIPLE_EXT 0x39
#define ATA_CMD_SET_FEATURES 0xef
#define TF_CAP_READ 1
#define IOERR_BADLENGTH -4
#define IOERR_BADADDRESS -5
#define IOERR_NOCMD -3
#define IOERR_UNITBUSY -6
#define IOERR_ABORTED -2
#define HFERR_SelTimeout 44
#define HFERR_BadStatus 45
#define TDERR_NotSpecified 20
struct ExecBase { int unused; };
struct timerequest { int unused; };
struct TFController { UBYTE timing[2], maxTiming[2], caps; };
struct IOTask { struct timerequest *tr; struct TFController tf; };
typedef void (*ata_xfer_func)(void *, void *);
struct Drive {
    volatile UWORD *data;
    volatile UBYTE *devHead, *sectorCount, *lbaLow, *lbaMid, *lbaHigh;
    volatile UBYTE *error_features, *status_command;
};
struct IDEUnit {
    struct ExecBase *SysBase;
    struct IOTask *itask;
    struct Drive *drive;
    volatile UBYTE *alt_status;
    volatile UBYTE *shadowDevHead;
    struct { bool primary, lba48, xferMultiple; } flags;
    UBYTE multipleCount;
    UBYTE last_error[7];
    UWORD blockSize;
    int xferMethod;
    ata_xfer_func write_fast, write_unaligned, read_fast, read_unaligned;
    BYTE (*write_taskfile)(struct IDEUnit *, UBYTE, uint64_t, UBYTE, UBYTE);
};
enum xfer_dir { READ, WRITE };
enum xfer { longword_movem, longword_move, word_move, tf_block_move };
struct SCSICmd {
    UBYTE *scsi_Command;
    UWORD *scsi_Data;
    ULONG scsi_Length, scsi_Actual;
    UWORD scsi_CmdLength, scsi_CmdActual;
    UBYTE scsi_Flags;
    UBYTE *scsi_SenseData;
    UWORD scsi_SenseLength, scsi_SenseActual;
};
#include "scsi.h"
#define SCSIF_READ 1
#define SCSIF_AUTOSENSE 2
static UBYTE status, final_status, command, features, sector_count;
static UBYTE device_head, shadow_head, lba_low, lba_mid, lba_high, selected;
static unsigned selects, pass_blocks;
static bool ready;

static unsigned reads, transition_read, command_count, data_count, left;
static UBYTE transition_status;
static unsigned fail_command;
static bool use_mover;
static unsigned mover_calls, mover_blocks[100], restores, applies;
static BYTE taskfile_error;
/* Registers the drive loads on command: error, count, LBA low/mid/high. */
static bool has_result;
static UBYTE result[5];
static void issue_command(UBYTE value) {
    command=value; ++command_count;
    status=pass_blocks ? ata_flag_drq : final_status;
    transition_read=reads+pass_blocks+1;
    transition_status=final_status;
    if (has_result) {
        features=result[0]; sector_count=result[1];
        lba_low=result[2]; lba_mid=result[3]; lba_high=result[4];
    }
}
/* 48-bit taskfile registers are two deep; the drive keeps the previous byte. */
static UBYTE previous[5];
static void write_register(volatile UBYTE *reg, UBYTE value) {
    volatile UBYTE *const fifo[]={&features,&sector_count,&lba_low,&lba_mid,&lba_high};
    for (unsigned i=0;i<5;i++) if (reg==fifo[i]) previous[i]=*reg;
    *reg=value;
}
static UBYTE read_status(void) {
    if (++reads == transition_read) status = transition_status;
    return status;
}
static void ata_status_reg_delay(struct IDEUnit *u) { (void)u; }
static void atapi_status_reg_delay(void) {}
static void sleep_us(struct timerequest *t, ULONG us) { (void)t; (void)us; }
static bool ata_select(struct IDEUnit *u, UBYTE s, bool w) {
    (void)u; (void)w; ++selects; selected=s; return false;
}
static bool ata_wait_ready(struct IDEUnit *u, ULONG tries) {
    (void)u; (void)tries; return ready;
}
static bool ata_check_error(struct IDEUnit *u) {
    (void)u; return status & (ata_flag_error | ata_flag_df);
}
static void transfer_sector(void *, void *);
static bool tf_read_block(struct IDEUnit *u, void *p, ULONG n) {
    (void)u; (void)p;
    if (!use_mover) return false;
    assert(mover_calls<100 && n>0 && n<=8);
    mover_blocks[mover_calls++]=n;
    for (ULONG i=0;i<n;i++) transfer_sector(NULL,NULL);
    return true;
}
static void tf_restore_timing(struct TFController *tf) { (void)tf; ++restores; }
static void tf_apply_timing(struct TFController *tf) { (void)tf; ++applies; }
static BYTE write_taskfile_lba(struct IDEUnit *u, UBYTE c, uint64_t lba,
                              UBYTE count, UBYTE f) {
    (void)u; (void)lba;
    command=c; sector_count=count; features=f; ++command_count;
    left=count ? count : 256;
    status=ata_flag_drq;
    return taskfile_error;
}
static void transfer_sector(void *src, void *dst) {
    (void)src; (void)dst; ++data_count;
    if (--left == 0) status = fail_command == command_count ? final_status : 0;
}
'''

tests = r'''
#line 1 "ata-tests"
static void reset(void) {
    status=reads=transition_read=command_count=data_count=fail_command=0;
    ready=true; selects=0; pass_blocks=1; final_status=0;
    use_mover=false; mover_calls=restores=applies=0; taskfile_error=0;
    features=sector_count=lba_low=lba_mid=lba_high=0;
    memset(previous,0,sizeof previous);
    has_result=false; memset(result,0,sizeof result);
}
static void reject_passthrough(struct IDEUnit *unit, struct SCSICmd *cmd, BYTE error) {
    reset();
    cmd->scsi_Actual=cmd->scsi_CmdActual=999;
    assert(scsi_ata_passthrough(unit,cmd)==error);
    assert(!command_count && !selects && !restores && !applies);
    assert(!cmd->scsi_Actual && !cmd->scsi_CmdActual);
}
int main(void) {
    struct timerequest timer={0};
    struct IOTask task={.tr=&timer};
    UWORD mmio[256], buffer[257*256];
    struct Drive drive={.data=mmio, .devHead=&device_head, .sectorCount=&sector_count,
        .lbaLow=&lba_low, .lbaMid=&lba_mid, .lbaHigh=&lba_high,
        .error_features=&features};
    struct IDEUnit unit={.itask=&task, .drive=&drive, .shadowDevHead=&shadow_head,
        .flags.primary=true, .multipleCount=1, .blockSize=512, .xferMethod=word_move,
        .write_fast=transfer_sector, .write_unaligned=transfer_sector,
        .read_fast=transfer_sector, .read_unaligned=transfer_sector,
        .write_taskfile=write_taskfile_lba};
    /* Status bits other than BSY are undefined while BSY is set. */
    const UBYTE states[]={0x08,0x88,0x09,0x28,0x80,0x81,0xa0};
    for (unsigned i=0; i<sizeof(states); i++) {
        reset(); status=states[i];
        assert(ata_wait_drq(&unit,1,false) == (states[i]==8));
        assert(atapi_wait_drq(&unit,1) == (states[i]==8));
    }
    reset(); status=0x89; transition_read=3; transition_status=8;
    assert(ata_wait_drq(&unit,1,false) && reads==3);
    puts("PASS: ATA/ATAPI readiness rejects busy/error DRQ and waits for BSY");

    for (unsigned dir=0; dir<2; dir++) {
        reset();
        for (unsigned i=0;i<256;i++) { mmio[i]=0xa000+i; buffer[i]=0xb000+i; }
        struct SCSI_CDB_ATA cdb={.operation=SCSI_CMD_ATA_PASSTHROUGH, .protocol=(dir?ATA_PIO_OUT:ATA_PIO_IN)<<1,
            .length=ATA_BYT_BLOK|2|(dir?0:ATA_T_DIR), .sectorCount=1, .features=0x55, .command=0xec};
        struct SCSI_CDB_ATA original=cdb;
        struct SCSICmd cmd={.scsi_Command=(UBYTE *)&cdb, .scsi_Data=buffer,
            .scsi_Length=512, .scsi_CmdLength=12, .scsi_Flags=dir?0:SCSIF_READ};
        assert(scsi_ata_passthrough(&unit,&cmd)==0 && cmd.scsi_Actual==512);
        assert(sector_count==1 && features==0x55 && !memcmp(&cdb,&original,sizeof cdb));
        for (unsigned i=1;i<256;i++) assert(mmio[i]==0xa000+i);
        if (dir) assert(mmio[0]==0xb0ff);
        else for (unsigned i=0;i<256;i++) assert(buffer[i]==0xa000);
        reset(); cdb.length=2; cdb.sectorCount=3;
        assert(scsi_ata_passthrough(&unit,&cmd)==IOERR_BADLENGTH && command_count==0);
    }
    puts("PASS: passthrough uses fixed port, preserves CDB and bounds odd lengths");

    /* Both CDB layouts must reach the same low-byte taskfile, including
     * non-data commands, CHS/LBA selection and the opened master/slave.
     */
    assert(sizeof(struct SCSI_CDB_ATA)==12);
    assert(sizeof(struct SCSI_CDB_ATA_16)==16);
    for (unsigned ext=0; ext<2; ext++) for (unsigned dir=0; dir<3; dir++)
    for (unsigned slave=0; slave<2; slave++) for (unsigned lba=0; lba<2; lba++) {
        UBYTE cdb[16]={0}, original[16];
        unsigned step=ext?2:1, f=ext?4:3, len=ext?16:12;
        cdb[0]=ext?SCSI_CMD_ATA_PASSTHROUGH_16:SCSI_CMD_ATA_PASSTHROUGH;
        cdb[1]=(dir==2?ATA_NODATA:dir?ATA_PIO_OUT:ATA_PIO_IN)<<1;
        cdb[2]=dir==2?0:ATA_BYT_BLOK|2|(dir?0:ATA_T_DIR);
        cdb[f]=0x55; cdb[f+step]=dir==2?0x87:1;
        cdb[f+2*step]=0x12; cdb[f+3*step]=0x34; cdb[f+4*step]=0x56;
        cdb[ext?13:8]=5|(lba?0x40:0)|(slave?0:0x10);
        cdb[ext?14:9]=dir==2?0xe5:dir?0x30:0xec;
        if (ext) for (unsigned i=3;i<=11;i+=2) cdb[i]=0xff;
        memcpy(original,cdb,sizeof cdb);
        struct SCSICmd cmd={.scsi_Command=cdb, .scsi_CmdLength=len,
            .scsi_Data=dir==2?NULL:buffer, .scsi_Length=dir==2?0:512,
            .scsi_Flags=dir==0?SCSIF_READ:0};
        reset(); pass_blocks=dir==2?0:1; unit.flags.primary=!slave;
        assert(scsi_ata_passthrough(&unit,&cmd)==0);
        assert(cmd.scsi_Actual==(dir==2?0:512) && cmd.scsi_CmdActual==len);
        assert(command_count==1 && command==cdb[ext?14:9]);
        assert(features==0x55 && sector_count==(dir==2?0x87:1));
        assert(lba_low==0x12 && lba_mid==0x34 && lba_high==0x56);
        UBYTE expected=(slave?0xb0:0xa0)|(lba?0x40:0)|5;
        assert(device_head==expected && shadow_head==expected && selected==expected);
        assert(!memcmp(original,cdb,sizeof cdb));
        /* Without EXTEND the 0xff high bytes must never reach the drive. */
        for (unsigned i=0;i<5;i++) assert(!previous[i]);
#ifdef TF_IDE
        assert(!restores && !applies);
#endif
    }
    unit.flags.primary=true;
    puts("PASS: PASS12/PASS16 preserve taskfile fields and enforce unit selection");

    /* Exact short allocations let ASan catch even speculative CDB reads. */
    for (unsigned ext=0; ext<2; ext++) for (unsigned n=0; n<(ext?16:12); n++) {
        UBYTE *short_cdb=malloc(n?n:1);
        memset(short_cdb,0,n?n:1);
        short_cdb[0]=ext?SCSI_CMD_ATA_PASSTHROUGH_16:SCSI_CMD_ATA_PASSTHROUGH;
        struct SCSICmd cmd={.scsi_Command=short_cdb, .scsi_CmdLength=n};
        reject_passthrough(&unit,&cmd,IOERR_BADLENGTH);
        free(short_cdb);
    }
    struct SCSICmd missing={.scsi_CmdLength=12};
    reject_passthrough(&unit,&missing,IOERR_BADADDRESS);
    reset(); assert(scsi_ata_passthrough(&unit,NULL)==IOERR_BADADDRESS && !selects);

    for (unsigned ext=0; ext<2; ext++) for (unsigned bad=0; bad<12; bad++) {
        UBYTE cdb[16]={0};
        unsigned f=ext?4:3, count_pos=ext?6:4;
        cdb[0]=ext?SCSI_CMD_ATA_PASSTHROUGH_16:SCSI_CMD_ATA_PASSTHROUGH;
        cdb[1]=ATA_PIO_IN<<1; cdb[2]=ATA_T_DIR|ATA_BYT_BLOK|2;
        cdb[count_pos]=1; cdb[ext?14:9]=0xec;
        struct SCSICmd cmd={.scsi_Command=cdb, .scsi_CmdLength=ext?16:12,
            .scsi_Data=buffer, .scsi_Length=512, .scsi_Flags=SCSIF_READ};
        BYTE expected=IOERR_BADLENGTH;
        switch (bad) {
            case 0: cdb[2]=(cdb[2]|ATA_CK_COND)&~ATA_T_DIR; break;
            case 1: cdb[1]=6<<1; expected=IOERR_NOCMD; break;
            case 2: cdb[2]&=~ATA_T_DIR; break;
            case 3: cmd.scsi_Flags=0; break;
            case 4: cdb[1]=ATA_PIO_OUT<<1; cmd.scsi_Flags=0; break;
            case 5: cdb[1]=ATA_PIO_OUT<<1; cdb[2]&=~ATA_T_DIR; break;
            case 6: cdb[2]|=ATA_TLEN_MASK; break;
            case 7: cmd.scsi_Length=511; break;
            case 8: cmd.scsi_Data=NULL; expected=IOERR_BADADDRESS; break;
            case 9: cmd.scsi_Data=(UWORD *)((UBYTE *)buffer+1); expected=IOERR_BADADDRESS; break;
            case 10: cdb[2]=ATA_T_DIR|1; cdb[f]=3; break;
            case 11: cdb[1]=ATA_NODATA<<1; break;
        }
        reject_passthrough(&unit,&cmd,expected);
    }
    UBYTE unknown[16]={0xff,ATA_NODATA<<1};
    struct SCSICmd unsupported={.scsi_Command=unknown,.scsi_CmdLength=16};
    reject_passthrough(&unit,&unsupported,IOERR_NOCMD);
    puts("PASS: invalid CDBs, directions and options fail before controller access");

    /* EXTEND loads every register's high (HOB) byte before its low byte,
     * so the drive sees both, and widens the transfer length to 16 bits.
     */
    for (unsigned dir=0; dir<3; dir++) {
        struct SCSI_CDB_ATA_16 cdb={.operation=SCSI_CMD_ATA_PASSTHROUGH_16,
            .protocol=(dir==2?ATA_NODATA:dir?ATA_PIO_OUT:ATA_PIO_IN)<<1|ATA_EXTEND,
            .length=dir==2?0:ATA_BYT_BLOK|2|(dir?0:ATA_T_DIR),
            .featuresHigh=0x11, .features=0x55, .sectorCountHigh=1,
            .sectorCount=dir==2?0x87:0, .lbaLowHigh=0x33, .lbaLow=0x12,
            .lbaMidHigh=0x44, .lbaMid=0x34, .lbaHighHigh=0x66, .lbaHigh=0x56,
            .devHead=0x40, .command=dir==2?0xea:dir?0x34:0x24};
        struct SCSI_CDB_ATA_16 original=cdb;
        ULONG length=dir==2?0:256*512;
        struct SCSICmd cmd={.scsi_Command=(UBYTE *)&cdb, .scsi_CmdLength=16,
            .scsi_Data=dir==2?NULL:buffer, .scsi_Length=length,
            .scsi_Flags=dir==0?SCSIF_READ:0};
        reset(); pass_blocks=dir==2?0:256;
        assert(scsi_ata_passthrough(&unit,&cmd)==0);
        assert(cmd.scsi_Actual==length && cmd.scsi_CmdActual==16);
        assert(command_count==1 && command==cdb.command && device_head==0xe0);
        const UBYTE high[5]={0x11,1,0x33,0x44,0x66};
        assert(!memcmp(previous,high,sizeof high));
        assert(features==0x55 && sector_count==cdb.sectorCount);
        assert(lba_low==0x12 && lba_mid==0x34 && lba_high==0x56);
        assert(!memcmp(&cdb,&original,sizeof cdb));
    }

    /* A byte count in the feature field takes its high byte too. */
    struct SCSI_CDB_ATA_16 wide={.operation=SCSI_CMD_ATA_PASSTHROUGH_16,
        .protocol=ATA_PIO_IN<<1|ATA_EXTEND, .length=ATA_T_DIR|1,
        .featuresHigh=2, .command=0xec};
    struct SCSICmd widened={.scsi_Command=(UBYTE *)&wide, .scsi_CmdLength=16,
        .scsi_Data=buffer, .scsi_Length=257*512, .scsi_Flags=SCSIF_READ};
    reset();
    assert(scsi_ata_passthrough(&unit,&widened)==0 && widened.scsi_Actual==512);
    assert(previous[0]==2 && features==0);

    /* 0x101 blocks exceed the 256 block limit; without EXTEND it is one block. */
    wide.length=ATA_T_DIR|ATA_BYT_BLOK|2; wide.sectorCountHigh=1; wide.sectorCount=1;
    reject_passthrough(&unit,&widened,IOERR_BADLENGTH);
    wide.protocol&=~ATA_EXTEND; reset();
    assert(scsi_ata_passthrough(&unit,&widened)==0 && widened.scsi_Actual==512);
    assert(sector_count==1 && !previous[1]);
    puts("PASS: PASS16 EXTEND loads HOB registers first and widens transfer lengths");

    struct SCSI_CDB_ATA pass={.operation=SCSI_CMD_ATA_PASSTHROUGH,
        .protocol=ATA_PIO_IN<<1,.length=ATA_T_DIR|ATA_BYT_BLOK|2,
        .sectorCount=2,.command=0x20};
    struct SCSICmd request={.scsi_Command=(UBYTE *)&pass,.scsi_CmdLength=12,
        .scsi_Data=buffer,.scsi_Length=1024,.scsi_Flags=SCSIF_READ};
    reset(); pass_blocks=2;
    assert(scsi_ata_passthrough(&unit,&request)==0 && request.scsi_Actual==1024);
    for (unsigned i=0;i<4;i++) {
        const UBYTE failures[]={ata_flag_busy,ata_flag_error,ata_flag_df,ata_flag_drq};
        reset(); pass_blocks=2; final_status=failures[i];
        assert(scsi_ata_passthrough(&unit,&request)==HFERR_BadStatus);
        assert(request.scsi_Actual==0 && command_count==1);
    }
    reset(); ready=false;
    assert(scsi_ata_passthrough(&unit,&request)==HFERR_SelTimeout && !command_count);
    puts("PASS: pass-through waits for final completion and propagates errors");

    /* CK_COND ends a successful command with CHECK CONDITION and the result
     * taskfile in an ATA Status Return descriptor. Distinct result registers
     * pin each byte: high bytes are zero and precede each low byte, and Count
     * becomes FFh as CHECK POWER MODE reports for an active drive.
     */
    const UBYTE drive_result[5]={0x11,0xff,0x9a,0xbc,0xde};
    const UBYTE descriptor[22]={0x72,0x01,0x00,0x1d,0,0,0,0x0e,0x09,0x0c,0,
        0x11,0,0xff,0,0x9a,0,0xbc,0,0xde,0xa0,0x50};
    assert(sizeof(struct SCSI_ATA_DESC_RETURN)==sizeof descriptor);
    for (unsigned ext=0; ext<2; ext++) for (unsigned variant=0; variant<7; variant++) {
        UBYTE cdb[16]={0}, original[16], sense[32];
        cdb[0]=ext?SCSI_CMD_ATA_PASSTHROUGH_16:SCSI_CMD_ATA_PASSTHROUGH;
        cdb[1]=ATA_NODATA<<1; cdb[2]=ATA_CK_COND;
        cdb[ext?6:4]=0x55; cdb[ext?14:9]=0xe5;
        struct SCSICmd cmd={.scsi_Command=cdb, .scsi_CmdLength=ext?16:12,
            .scsi_Flags=SCSIF_AUTOSENSE, .scsi_SenseData=sense,
            .scsi_SenseLength=sizeof sense};
        BYTE expected=HFERR_BadStatus;
        UWORD sensed=sizeof descriptor;
        switch (variant) {
            case 1: cmd.scsi_SenseLength=sizeof descriptor; break;
            case 2: cmd.scsi_SenseLength=sensed=18; break;
            case 3: cmd.scsi_SenseLength=sensed=0; break;
            case 4: cmd.scsi_Flags=0; sensed=0; break;
            case 5: cmd.scsi_SenseData=NULL; sensed=0; break;
            case 6: cdb[2]=0; expected=0; sensed=0; break;
        }
        memcpy(original,cdb,sizeof cdb);
        memset(sense,0xee,sizeof sense);
        memset(unit.last_error,0,sizeof unit.last_error);
        reset(); pass_blocks=0; final_status=ata_flag_ready|0x10;
        has_result=true; memcpy(result,drive_result,sizeof result);
        assert(scsi_ata_passthrough(&unit,&cmd)==expected);
        assert(command_count==1 && !cmd.scsi_Actual && cmd.scsi_CmdActual==cmd.scsi_CmdLength);
        assert(cmd.scsi_SenseActual==sensed && !memcmp(sense,descriptor,sensed));
        for (unsigned i=sensed; i<sizeof sense; i++) assert(sense[i]==0xee);
        assert(!memcmp(original,cdb,sizeof cdb));
        /* Success saves the taskfile for a later REQUEST SENSE with DESC set. */
        UBYTE deferred[sizeof descriptor];
        struct SCSI_ATA_DESC_RETURN later;
        memcpy(deferred,descriptor,sizeof deferred);
        deferred[1]=deferred[3]=0;
        memset(&later,0xee,sizeof later);
        ata_sense_desc(&unit,&later,false);
        assert(!memcmp(&later,deferred,sizeof deferred));
    }

    /* Data still transfers; only the completion status changes. */
    UBYTE identify[12]={SCSI_CMD_ATA_PASSTHROUGH,ATA_PIO_IN<<1,
        ATA_CK_COND|ATA_T_DIR|ATA_BYT_BLOK|2,0,1,0,0,0,0,0xec};
    UBYTE checked_sense[sizeof descriptor];
    struct SCSICmd checked={.scsi_Command=identify,.scsi_CmdLength=12,
        .scsi_Data=buffer,.scsi_Length=512,.scsi_Flags=SCSIF_READ|SCSIF_AUTOSENSE,
        .scsi_SenseData=checked_sense,.scsi_SenseLength=sizeof checked_sense};
    reset(); final_status=ata_flag_ready|0x10;
    assert(scsi_ata_passthrough(&unit,&checked)==HFERR_BadStatus);
    assert(checked.scsi_Actual==512 && checked.scsi_SenseActual==sizeof descriptor);
    assert(checked_sense[1]==0x01 && checked_sense[3]==0x1d && checked_sense[21]==0x50);

    /* An ATA error is not a recovered error: no descriptor, but the failing
     * taskfile stays saved for REQUEST SENSE.
     */
    reset(); final_status=ata_flag_ready|ata_flag_error;
    has_result=true; result[0]=0x04; checked.scsi_SenseActual=0;
    assert(scsi_ata_passthrough(&unit,&checked)==HFERR_BadStatus);
    assert(!checked.scsi_Actual && !checked.scsi_SenseActual);
    assert(unit.last_error[0]==0x04 && unit.last_error[4]==(ata_flag_ready|ata_flag_error));
    puts("PASS: CK_COND returns the ATA status descriptor and saves the taskfile");
#ifdef TF_IDE
    for (unsigned ext=0; ext<2; ext++) for (unsigned slave=0; slave<2; slave++) {
        UBYTE cdb[16]={0};
        cdb[0]=ext?SCSI_CMD_ATA_PASSTHROUGH_16:SCSI_CMD_ATA_PASSTHROUGH;
        cdb[1]=ATA_NODATA<<1; cdb[ext?4:3]=3;
        cdb[ext?6:4]=12; cdb[ext?14:9]=ATA_CMD_SET_FEATURES;
        struct SCSICmd cmd={.scsi_Command=cdb,.scsi_CmdLength=ext?16:12};
        reset(); pass_blocks=0; unit.flags.primary=!slave;
        task.tf.timing[0]=task.tf.timing[1]=2;
        assert(scsi_ata_passthrough(&unit,&cmd)==0);
        assert(restores==1 && applies==0 && task.tf.timing[slave]==0);
        assert(task.tf.timing[!slave]==2 && sector_count==12);
    }
    unit.flags.primary=true;
    puts("PASS: both pass-through formats invalidate raw TF transfer-mode timing");
#endif

    /* Complete every command before counting a successful write. */
    const UBYTE endings[]={0,0x80,1,0x20,8};
    for (unsigned i=0;i<sizeof(endings);i++) {
        reset(); final_status=endings[i]; fail_command=1;
        ULONG actual=999;
        BYTE error=ata_readwrite(buffer,0,1,&actual,&unit,WRITE);
        assert((error==0)==(endings[i]==0));
        assert(actual==(endings[i]==0?512:0));
        assert(data_count==1);
    }
    reset(); final_status=1; fail_command=2;
    ULONG actual=999;
    assert(ata_readwrite(buffer,0,257,&actual,&unit,WRITE)!=0);
    assert(actual==256*512 && command_count==2);
    puts("PASS: final write BSY/ERR/DF/DRQ and partial command byte counts");

    /* Ordinary vs multiple, LBA28 vs LBA48, read vs write. */
    for (unsigned ext=0;ext<2;ext++) for (unsigned multiple=0;multiple<2;multiple++) {
        unit.flags.lba48=ext; unit.flags.xferMultiple=multiple;
        unit.multipleCount=multiple?4:1;
        for (unsigned dir=0;dir<2;dir++) {
            reset(); ULONG actual;
            assert(ata_readwrite(buffer,0,1,&actual,&unit,dir)==0 && actual==512);
            const UBYTE expected[2][2][2]={{{0x20,0x30},{0xc4,0xc5}},{{0x24,0x34},{0x29,0x39}}};
            assert(command==expected[ext][multiple][dir]);
        }
    }
    puts("PASS: LBA28/LBA48 ordinary and multiple command selection");
#ifdef TF_IDE
    reset(); use_mover=true; task.tf.caps=1; unit.xferMethod=tf_block_move;
    unit.flags.xferMultiple=true; unit.multipleCount=8;
    assert(ata_readwrite(buffer,0,17,&actual,&unit,READ)==0);
    assert(actual==17*512 && data_count==17 && mover_calls==3);
    assert(mover_blocks[0]==8 && mover_blocks[1]==8 && mover_blocks[2]==1);
    reset(); use_mover=true; unit.xferMethod=word_move;
    assert(ata_readwrite(buffer,0,17,&actual,&unit,READ)==0);
    assert(actual==17*512 && data_count==17 && !mover_calls);
    unit.xferMethod=word_move;
    puts("PASS: accelerated reads stop at DRQ boundaries and honor CPU-copy selection");

    reset(); task.tf.maxTiming[0]=2; task.tf.timing[1]=1;
    assert(ata_set_pio(&unit,4)==0 && task.tf.timing[0]==2);
    assert(sector_count==12 && restores==1 && applies==1);
    assert(ata_set_pio(&unit,3)==0 && task.tf.timing[0]==0);
    assert(sector_count==11 && restores==2 && applies==2);
    task.tf.timing[0]=2; taskfile_error=IOERR_UNITBUSY;
    assert(ata_set_pio(&unit,4)==IOERR_UNITBUSY && task.tf.timing[0]==0);
    assert(restores==3 && applies==2 && task.tf.timing[1]==1);
    puts("PASS: PIO changes restore timing before commands and keep failures conservative");
#endif
    return 0;
}
'''

names = ["ata_save_error", "ata_wait_drq", "ata_wait_complete", "ata_read", "ata_write",
         "ata_readwrite", "ata_set_pio", "ata_sense_desc", "scsi_ata_passthrough"]
with tempfile.TemporaryDirectory(prefix="lide-ata-") as directory:
    path = Path(directory)
    for tf in (False, True):
        source = preamble + "\n".join(function("ata.c", n) for n in names)
        source += function("atapi.c", "atapi_wait_drq") + tests
        (path / "test.c").write_text(source)
        command = [os.environ.get("HOSTCC", "cc"), "-std=gnu11", "-O2", "-g",
                   "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                   "-I", str(ROOT)]
        if tf:
            command.append("-DTF_IDE=1")
        subprocess.run(command + [str(path / "test.c"), "-o", str(path / "test")], check=True)
        print("TF" if tf else "Generic", flush=True)
        subprocess.run([str(path / "test")], check=True)
