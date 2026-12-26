/* Build with m68k-amigaos-gcc -Os -mcrt=nix20 and run under vamos. */
#include <assert.h>
#include <string.h>
#include <proto/exec.h>
#include <devices/trackdisk.h>
#include <devices/hardblocks.h>
#include <dos/doshunks.h>

static ULONG sectors[2][1024];
static LONG read_sector(struct IORequest *ior)
{
	struct IOStdReq *io = (struct IOStdReq *)ior;
	ULONG block = io->io_Offset / io->io_Length;
	if (io->io_Command != CMD_READ || block < 1 || block > 2)
		return -1;
	memcpy(io->io_Data, sectors[block - 1], io->io_Length);
	io->io_Actual = io->io_Length;
	return 0;
}
#undef DoIO
#define DoIO(req) read_sector(req)
#include "../mounter.c"

static struct MountData md;
static struct IOExtTD request;

static void sector(unsigned index, ULONG next, const ULONG *data, ULONG count)
{
	ULONG *p = sectors[index];
	p[0] = IDNAME_LOADSEG;
	p[1] = 5 + count;
	p[2] = 0;
	p[4] = next;
	memcpy(p + 5, data, count * sizeof(*p));
	ULONG sum = 0;
	for (ULONG i = 0; i < p[1]; i++)
		sum += p[i];
	p[2] = 0 - sum;
}

static void check(ULONG blocksize, ULONG words, ULONG type, ULONG split)
{
	ULONG file[256] = {HUNK_HEADER, 0, 1, 0, 0, words, HUNK_DATA, words};
	ULONG n = 8 + words;
	file[n - 1] = 1234;
	/* Two offsets give five words including the terminator, then padding. */
	file[n++] = type;
	file[n++] = 0x00020000;
	file[n++] = 0x00000004;
	file[n++] = 0;
	file[n++] = HUNK_END;
	if (split) {
		sector(0, 2, file, split);
		sector(1, 0xffffffff, file + split, n - split);
	} else {
		sector(0, 0xffffffff, file, n);
	}

	md.blocksize = blocksize;
	md.lsegblock = 1;
	md.lseglongs = 0;
	md.lsegbuf = (void *)md.buf;
	ULONG *seg = fsrelocate(&md);
	assert(seg && seg[1] == (ULONG)(seg + 1) && seg[2] == seg[1]);
	assert(seg[words] == 1234);
	struct ExecBase *SysBase = md.SysBase;
	FreeMem(seg - 1, (words + 2) * sizeof(ULONG));
}

int main(void)
{
	md.SysBase = *(struct ExecBase **)4;
	md.request = &request;
	check(512, 5, HUNK_RELOC32SHORT, 0);
	check(512, 5, HUNK_DREL32, 15);
	check(4096, 150, HUNK_RELOC32SHORT, 0);
	return 0;
}
