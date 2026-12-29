// SPDX-License-Identifier: GPL-2.0-only
#ifdef MB_IDE
#include <exec/execbase.h>
#include <hardware/custom.h>
#include <hardware/intbits.h>
#include <proto/exec.h>

#include "ata.h"
#include "mbide.h"
#include "debug.h"
#include "sleep.h"

/**
 * is_a4000
 *
 * Check for an A4000 or A4000T
 * The A3000 also has a Ramsey but no IDE, so check for AGA too.
 * This has to be done with the Lisa ID, some ECS Agnus revisions have the same ID as Alice
 *
 * @returns true if this is an A4000
*/
static bool is_a4000() {
    volatile struct Custom *custom = (volatile struct Custom *)CUSTOM_BASE;

    if ((custom->deniseid & 0xFF) != LISA_ID) return false;

    // The A1200 has nothing here and could return whatever was last on the bus
    // Leave a different value there before each read, only a real Ramsey will return the same thing every time
    UBYTE ramsey = 0;

    for (int i=0; i<RAMSEY_TRIES; i++) {
        *(volatile UWORD *)CUSTOM_NOOP = i * 0x5555;
        UBYTE version = *(volatile UBYTE *)RAMSEY_VERSION;
        if (i > 0 && version != ramsey) return false;
        ramsey = version;
    }

    return (ramsey == RAMSEY_04 || ramsey == RAMSEY_07);
}

/**
 * is_custom_mirror
 *
 * Machines without Gayle can have a mirror of the custom chips where the Gayle ID should be
 * Toggle an interrupt enable and see if the change shows up there
 *
 * Must be called with interrupts disabled
 *
 * @returns true if the custom chips are mirrored at the Gayle ID address
*/
static bool is_custom_mirror() {
    volatile struct Custom *custom = (volatile struct Custom *)CUSTOM_BASE;
    volatile struct Custom *mirror = (volatile struct Custom *)GAYLE_ID;
    UWORD old = custom->intenar;
    bool mirrored;

    custom->intena = INTF_EXTER;
    mirrored = (mirror->intenar == custom->intenar);
    custom->intena = INTF_SETCLR | INTF_EXTER;
    mirrored = mirrored && (mirror->intenar == custom->intenar);

    if (!(old & INTF_EXTER)) custom->intena = INTF_EXTER;

    return mirrored;
}

/**
 * has_gayle
 *
 * Check for the Gayle found in the A600 and A1200
 * Writing to the ID register resets it, the ID is then shifted out on D7
 *
 * @param SysBase Pointer to SysBase
 * @returns true if Gayle was found
*/
static bool has_gayle(struct ExecBase *SysBase) {
    volatile UBYTE *gayle_id = (volatile UBYTE *)GAYLE_ID;
    UBYTE id = 0;

    Disable();
    if (!is_custom_mirror()) {
        *gayle_id = 0;
        for (int i=0; i<8; i++) {
            id <<= 1;
            if (*gayle_id & 0x80) id |= 1;
        }
    }
    Enable();

    return (id & 0xF0) == 0xD0; // A600: 0xD0, A1200: 0xD1
}

/**
 * mb_ide_init
 *
 * Find the motherboard IDE port and mask its interrupts, as lide polls the drive
 *
 * @param SysBase Pointer to SysBase
 * @returns Base address of the port, NULL if this machine doesn't have one
*/
APTR mb_ide_init(struct ExecBase *SysBase) {
    volatile UBYTE *base;

    // Check for the A4000 first as this only needs reads
    if (is_a4000()) {
        base = (volatile UBYTE *)A4000_IDE_BASE;
    } else if (has_gayle(SysBase)) {
        base = (volatile UBYTE *)GAYLE_IDE_BASE;

        // This register is shared with PCMCIA so only touch the IDE bit
        Disable();
        *(volatile UBYTE *)GAYLE_INTENA &= ~GAYLE_INT_IDE;
        Enable();
    } else {
        Info("MB: No motherboard IDE found\n");
        return NULL;
    }

    // The A4000 has no interrupt enable for IDE, this is the only way to mask it
    base[CHANNEL_1 + ata_reg_altStatus] = nIEN;

    Info("MB: IDE %08lx\n",(ULONG)base);
    return (APTR)base;
}

/**
 * mb_ide_probe
 *
 * Check if there is a drive on the bus
 * There may be no pull-ups on the data lines here, so a floating bus can return anything.
 * It will tend to return whatever was last on the bus though, so put different values there
 * and check that they don't leak into the status register and do stick in the taskfile.
 *
 * A drive that is still spinning up is given up to MB_PROBE_BUSY_S to become ready.
 * The other registers can't be trusted while it's busy, so any stable busy status is taken to be a drive.
 * This means that an empty port which happens to look busy will have to wait for the timeout
 *
 * @param unit Pointer to an IDEUnit struct, the drive must already be selected
 * @returns true if a drive responds
*/
bool mb_ide_probe(struct IDEUnit *unit) {
    int tries = MB_PROBE_TRIES;
    UBYTE status;

    for (int i=0; i<MB_PROBE_BUSY_COUNT; i++) {
        // Also allows the drive time to respond to being selected
        sleep_us(unit->itask->tr,MB_PROBE_DELAY_US);

        *unit->drive->sectorCount = 0x55;
        status = *unit->drive->status_command;
        *unit->drive->lbaLow = 0xAA;

        // Ignore the index bit, it can change at any time
        if (status != 0xFF && ((status ^ *unit->drive->status_command) & ~ata_flag_index) == 0) {
            if (status & ata_flag_busy) continue;

            if (*unit->drive->sectorCount == 0x55 && *unit->drive->lbaLow == 0xAA) {
                return true;
            }
        }

        if (--tries == 0) break;
    }

    return false;
}
#endif
