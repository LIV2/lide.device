/* Build with m68k-amigaos-gcc -Os -mcrt=nix20 and run under vamos. */
#include <assert.h>
#include <proto/exec.h>
#include <devices/trackdisk.h>

static ULONG high, low, attempts;
static BOOL short_read;

static LONG do_read(struct IORequest *request)
{
	struct IOStdReq *io = (struct IOStdReq *)request;
	assert(io->io_Command == (high ? TD_READ64 : CMD_READ));
	assert(io->io_Offset == low && io->io_Actual == high);
	io->io_Actual = 0;
	if (++attempts == 1)
		return -1;
	io->io_Actual = io->io_Length - short_read;
	return 0;
}
#undef DoIO
#define DoIO(io) do_read(io)
#include "../mounter.c"

static void check(ULONG block, ULONG wanted_high, ULONG wanted_low, BOOL short_io)
{
	static struct MountData md;
	struct IOExtTD req = {0};
	md.blocksize = 512;
	md.request = &req;
	high = wanted_high;
	low = wanted_low;
	attempts = 0;
	short_read = short_io;
	assert(readblock(md.buf, block, 0xffffffff, &md) == !short_io);
	assert(attempts == 2);
}

int main(void)
{
	check(0x007fffff, 0, 0xfffffe00, FALSE);
	check(0x00800000, 1, 0, FALSE);
	check(0x00800001, 1, 512, TRUE);
	return 0;
}
