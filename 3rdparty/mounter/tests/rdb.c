/* Build with m68k-amigaos-gcc -Os -mcrt=nix20 and run under vamos. */
#include <assert.h>
#include <string.h>
#include <proto/exec.h>
#include <devices/hardblocks.h>
#include <devices/trackdisk.h>
#include <dos/filehandler.h>
static struct PartitionBlock part;
static ULONG reads;
static LONG read_part(struct IORequest *request)
{
	struct IOStdReq *io = (struct IOStdReq *)request;
	assert(io->io_Command == CMD_READ && io->io_Length == 512);
	assert(io->io_Offset == 512 || io->io_Offset == 1024);
	part.pb_Next = io->io_Offset == 512 ? 2 : 1;
	part.pb_ChkSum = 0;
	ULONG sum = 0;
	for (ULONG i = 0; i < part.pb_SummedLongs; i++)
		sum += ((ULONG *)(void *)&part)[i];
	part.pb_ChkSum = 0 - sum;
	memset(io->io_Data, 0, 512);
	memcpy(io->io_Data, &part, sizeof(part));
	io->io_Actual = 512;
	reads++;
	return 0;
}
#undef DoIO
#define DoIO(req) read_part(req)
#include "../mounter.c"

int main(void)
{
	static struct MountData md;
	struct IOExtTD request = {0};
	struct RigidDiskBlock *rdb = (void *)md.buf;
	md.request = &request;
	md.blocksize = 512;
	md.SysBase = *(struct ExecBase **)4;
	rdb->rdb_PartitionList = 1;
	rdb->rdb_FileSysHeaderList = 3;
	part.pb_ID = IDNAME_PARTITION;
	part.pb_SummedLongs = sizeof(part) / sizeof(ULONG);
	part.pb_Environment[DE_TABLESIZE] = DE_DOSTYPE;
	part.pb_Environment[DE_SIZEBLOCK] = 128;
	/* With no heads or tracks, neither PART should attempt an FSHD read. */
	assert(ParseRDSK(md.buf, &md) == 0);
	assert(reads == 2);
	return 0;
}
