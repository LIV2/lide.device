#!/usr/bin/env python3
"""Check motherboard IDE discovery and drive probing on the host.

Production helpers are extracted verbatim except that register accesses are
routed to a simple bus model. This is not a timing or hardware test.
Run: python3 tests/run_mbide.py
"""
from pathlib import Path
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "mbide.c").read_text()
header = re.sub(r"^#include.*\n", "", (ROOT / "mbide.h").read_text(), flags=re.M)
body = source[source.index("/**\n * is_a4000"):source.rindex("#endif")]


def sub(pattern, replacement, count):
    global body
    body, found = re.subn(pattern, replacement, body)
    assert found == count, (pattern, found)


sub(r"\*gayle_id = 0;", "gayle_reset();", 1)
sub(r"\*gayle_id & 0x80", "gayle_shift() & 0x80", 1)
sub(r"volatile struct Custom \*(custom|mirror) = [^;]+;\n", "", 3)
sub(r"custom->intena = ([^;]+);", r"intena_write(\1);", 3)
sub(r"custom->intenar", "intenar", 3)
sub(r"mirror->intenar", "mirror_read()", 2)
sub(r"custom->deniseid", "deniseid", 1)
sub(r"\*\(volatile UWORD \*\)CUSTOM_NOOP = ([^;]+);", r"last = \1;", 1)
sub(r"\*\(volatile UBYTE \*\)RAMSEY_VERSION", "ramsey_read()", 1)
sub(r"\*\(volatile UBYTE \*\)GAYLE_INTENA", "gayle_intena", 1)
sub(r"base\[CHANNEL_1 \+ ata_reg_altStatus\] = nIEN;",
    "control_write((ULONG)base + CHANNEL_1 + ata_reg_altStatus, nIEN);", 1)
sub(r"\*unit->drive->(sectorCount|lbaLow) = ([^;]+);", r"bus_write(\1,\2);", 2)
sub(r"\*unit->drive->(sectorCount|lbaLow|status_command)", r"bus_read(\1)", 4)

preamble = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
typedef uint8_t UBYTE;
typedef uint16_t UWORD;
typedef uintptr_t ULONG;
typedef void *APTR;
#define Info(...) ((void)0)
#define CHANNEL_1 0x1000
#define ata_reg_altStatus 0x18
#define ata_flag_busy 128
#define ata_flag_index 2
#define INTF_SETCLR 0x8000
#define INTF_EXTER 0x2000
#define nIEN 2
struct ExecBase { int unused; };
struct IOTask { void *tr; };
struct IDEUnit { struct IOTask *itask; };
'''

mocks = r'''
static int disabled;
static void Disable(void) { ++disabled; }
static void Enable(void) { assert(disabled>0); --disabled; }

static UBYTE gayle, ramsey_version, gayle_intena, control_value;
static UWORD deniseid, intenar;
static bool mirrored;
static UBYTE last; /* The last value on the bus */
static int residue; /* Ramsey read that sees the expected version by chance, -1 for none */
static unsigned shift, id_writes;
static ULONG control_address;
static void intena_write(UWORD value) {
    assert(disabled);
    if (value & INTF_SETCLR) intenar |= value & 0x7fff;
    else intenar &= ~value;
}
static UWORD mirror_read(void) { return mirrored ? intenar : 0xffff; }
static void gayle_reset(void) { assert(!mirrored); shift=0; ++id_writes; }
static UBYTE gayle_shift(void) { assert(disabled && shift<8); return gayle << shift++; }
static void control_write(ULONG address, UBYTE value) { control_address=address; control_value=value; }

static UBYTE ramsey_read(void) {
    if (ramsey_version) return ramsey_version;
    return (residue-- == 0) ? RAMSEY_04 : last;
}

enum reg { sectorCount, lbaLow, status_command };
static enum { FLOATING, FIXED, DRIVE, READONLY } bus;
static UBYTE status, regs[2];
static bool toggleIndex;
static unsigned sleeps, readyAfter, goneAfter;
static void sleep_us(void *tr, ULONG us) { (void)tr; assert(us>0); ++sleeps; }
static void bus_write(enum reg reg, UBYTE value) {
    last=value;
    if (bus==DRIVE && !(status & ata_flag_busy)) regs[reg]=value;
}
static UBYTE bus_read(enum reg reg) {
    if (goneAfter && !--goneAfter) bus=FLOATING;
    if (bus==FLOATING) return last;
    if (bus==FIXED) return status;
    if (toggleIndex) status^=ata_flag_index;
    if (bus==DRIVE && readyAfter && !--readyAfter) status=0x50;
    /* Not all drives return the status from the other registers while busy */
    return (reg==status_command) ? status : regs[reg];
}
static void machine(UBYTE id, UBYTE lisa, UBYTE ramsey, bool mirror) {
    gayle=id; deniseid=0xff00|lisa; ramsey_version=ramsey; mirrored=mirror;
    gayle_intena=0xff; control_address=0; control_value=0; id_writes=0;
}
static bool probe(int type, UBYTE value) {
    struct IOTask task={0};
    struct IDEUnit unit={&task};
    bus=type; status=value; sleeps=0; regs[0]=regs[1]=0; last=0;
    return mb_ide_probe(&unit);
}
'''

tests = r'''
int main(void) {
    const UWORD enables[]={0x0000,0x2008}; /* INTENA has to be left as it was found */
    for (unsigned i=0;i<4;i++) {
        intenar=enables[i>>1];
        machine((i&1)?0xd1:0xd0,(i&1)?0xf8:0xfc,0xff,false);
        assert(mb_ide_init(NULL)==(APTR)0xDA2000);
        assert(gayle_intena==0x7f && !disabled && intenar==enables[i>>1]);
        assert(control_address==0xDA3018 && control_value==nIEN);
    }
    for (residue=-1;residue<RAMSEY_TRIES;residue++) { /* A1200 with nothing at the Ramsey address */
        int start=residue;
        machine(0xd1,0xf8,0,false);
        assert(mb_ide_init(NULL)==(APTR)0xDA2000 && gayle_intena==0x7f);
        residue=start;
    }
    residue=-1;
    const UBYTE ramseys[]={0x0d,0x0f};
    for (unsigned i=0;i<2;i++) {
        machine(0xff,0xf8,ramseys[i],false);
        assert(mb_ide_init(NULL)==(APTR)0xDD2020);
        assert(gayle_intena==0xff && !id_writes);
        assert(control_address==0xDD3038 && control_value==nIEN);
    }
    puts("PASS: A600/A1200 and A4000 port addresses and interrupt masking");

    const struct { UBYTE id, lisa, ramsey; bool mirror; } others[]={
        {0xff,0xff,0xff,false}, {0xd0,0xfc,0x00,true}, /* A500/A2000 */
        {0xff,0xfc,0x0d,false}, {0xff,0xfc,0x0f,false}, /* A3000, regardless of the Agnus */
        {0xff,0xf8,0xff,false}, {0xd1,0xf8,0x00,true}, /* CD32 */
    };
    for (unsigned i=0;i<sizeof(others)/sizeof(others[0]);i++) {
        machine(others[i].id,others[i].lisa,others[i].ramsey,others[i].mirror);
        assert(!mb_ide_init(NULL));
        assert(gayle_intena==0xff && !control_address && !disabled && intenar==enables[1]);
    }
    puts("PASS: other machines are left alone");

    assert(!probe(FLOATING,0) && sleeps==MB_PROBE_TRIES);
    const UBYTE fixed[]={0x00,0x7f,0xff};
    for (unsigned i=0;i<sizeof(fixed);i++) assert(!probe(FIXED,fixed[i]) && sleeps==MB_PROBE_TRIES);
    assert(!probe(READONLY,0x50) && sleeps==MB_PROBE_TRIES);
    const UBYTE stuck[]={0x80,0xc0,0xf7}; /* Looks just like a busy drive, but the wait is limited */
    for (unsigned i=0;i<sizeof(stuck);i++) assert(!probe(FIXED,stuck[i]) && sleeps==MB_PROBE_BUSY_COUNT);
    goneAfter=20;
    assert(!probe(DRIVE,0x80) && sleeps<20); /* Stops waiting when it no longer looks like one */
    puts("PASS: floating and fixed buses are not detected as drives");

    assert(probe(DRIVE,0x50) && sleeps==1);
    assert(probe(DRIVE,0x00)); /* ATAPI, or drive 0 answering for drive 1 */
    const UBYTE busy[]={0x80,0x90,0xc0,0xd0};
    for (unsigned i=0;i<2*sizeof(busy);i++) {
        toggleIndex=(i&1);
        for (unsigned start=290;start<300;start++) { /* Spinning up, BSY clears at any point in the probe */
            readyAfter=start;
            assert(probe(DRIVE,busy[i>>1]) && sleeps>MB_PROBE_TRIES);
        }
    }
    readyAfter=0; toggleIndex=false;
    puts("PASS: ready, ATAPI and busy drives are detected");
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="lide-mbide-") as directory:
    path = Path(directory)
    (path / "test.c").write_text(preamble + header + mocks + body + tests)
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-std=gnu11", "-O2", "-g",
                    "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                    str(path / "test.c"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)
