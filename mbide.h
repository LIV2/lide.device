// SPDX-License-Identifier: GPL-2.0-only
#ifndef _MBIDE_H
#define _MBIDE_H

#include <exec/types.h>
#include <stdbool.h>

// A600 / A1200
#define GAYLE_IDE_BASE  0xDA2000
#define GAYLE_INTENA    0xDAA000
#define GAYLE_ID        0xDE1000
#define GAYLE_INT_IDE   (1<<7)

// A4000 / A4000T
#define A4000_IDE_BASE  0xDD2020
#define RAMSEY_VERSION  0xDE0043
#define RAMSEY_04       0x0D
#define RAMSEY_07       0x0F

#define CUSTOM_BASE     0xDFF000
#define CUSTOM_NOOP     0xDFF1FE
#define LISA_ID         0xF8

#define RAMSEY_TRIES        4
#define MB_PROBE_TRIES      3
#define MB_PROBE_DELAY_US   10000
#define MB_PROBE_BUSY_S     10
#define MB_PROBE_BUSY_COUNT (MB_PROBE_BUSY_S * (1000000 / MB_PROBE_DELAY_US))

struct ExecBase;
struct IDEUnit;

APTR mb_ide_init(struct ExecBase *SysBase);
bool mb_ide_probe(struct IDEUnit *unit);

#endif
