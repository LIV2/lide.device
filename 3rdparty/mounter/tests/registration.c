/* Build with m68k-amigaos-gcc -Os -mcrt=nix20 and run under vamos. */
#include <assert.h>
#include <proto/exec.h>
#include <resources/filesysres.h>
#include <devices/hardblocks.h>
#include <devices/trackdisk.h>
#include <string.h>
#include <dos/doshunks.h>
static struct FileSysResource resource;
static BOOL present = TRUE;
static struct FileSysEntry fallback;
static struct FileSysHeaderBlock disk_header;

static LONG read_header(struct IORequest *request)
{
	struct IOStdReq *io = (struct IOStdReq *)request;
	if (io->io_Offset != 512 || io->io_Length != 512)
		return -1;
	memset(io->io_Data, 0, 512);
	memcpy(io->io_Data, &disk_header, sizeof(disk_header));
	io->io_Actual = 512;
	return 0;
}
#undef DoIO
#define DoIO(req) read_header(req)
#undef OpenResource
#define OpenResource(name) (present ? &resource : NULL)
#include "../mounter.c"

static struct FileSysEntry *candidate(struct MountData *md)
{
	struct FileSysHeaderBlock header = {0};
	header.fhb_DosType = 0x444f5301;
	header.fhb_Version = 2;
	struct FileSysEntry *fse = FSHDProcess(&header, header.fhb_DosType,
	                                       header.fhb_Version, TRUE, md);
	assert(fse);
	/* One code hunk and a separate data hunk. */
	ULONG file[] = {HUNK_HEADER,0,2,0,1,1,1,HUNK_CODE,1,0x4e754e71,
	                HUNK_END,HUNK_DATA,1,1234,HUNK_END};
	memcpy(md->lsegbuf->lsb_LoadData, file, sizeof(file));
	md->lsegoffset = 0;
	md->lseglongs = sizeof(file) / sizeof(file[0]);
	ULONG *seg = fsrelocate(md);
	assert(seg && seg[-1] == 12 && *seg);
	ULONG *second = BADDR(*seg);
	assert(!second[0] && second[-1] == 12 && second[1] == 1234);
	fse->fse_SegList = MKBADDR(seg);
	return fse;
}

static LONG load_fallback(ULONG id, ULONG unused, void *context)
{
	struct ExecBase *SysBase = context;
	assert(id == disk_header.fhb_DosType && !unused);
	fallback.fse_DosType = id;
	AddHead(&resource.fsr_FileSysEntries, &fallback.fse_Node);
	return 1;
}

int main(void)
{
	static struct MountData md;
	struct ExecBase *SysBase = *(struct ExecBase **)4;
	md.SysBase = SysBase;
	md.creator = (const UBYTE *)"test driver";
	md.lsegbuf = (void *)md.buf;
	W_NewList(&resource.fsr_FileSysEntries);
	struct FileSysEntry *first = candidate(&md);
	struct FileSysEntry *second = candidate(&md);
	struct FileSysEntry *third = candidate(&md);
	assert(FSHDAdd(first, &md) == first);
	assert(FSHDAdd(second, &md) == first);
	assert(resource.fsr_FileSysEntries.lh_TailPred == &first->fse_Node);
	present = FALSE;
	assert(!FSHDAdd(third, &md));
	Remove(&first->fse_Node);
	assert(!FSHDAdd(first, &md));
	present = TRUE;
	struct IOExtTD req = {0};
	md.request = &req;
	md.blocksize = 512;
	md.LoadFileSys = load_fallback;
	md.LoadFileSysCtx = SysBase;
	disk_header.fhb_ID = IDNAME_FILESYSHEADER;
	disk_header.fhb_DosType = 0x444f5301;
	disk_header.fhb_SummedLongs = sizeof(disk_header) / sizeof(ULONG);
	disk_header.fhb_SegListBlocks = 2; /* read_header only supplies block 1 */
	ULONG sum = 0;
	for (ULONG i = 0; i < disk_header.fhb_SummedLongs; i++)
		sum += ((ULONG *)(void *)&disk_header)[i];
	disk_header.fhb_ChkSum = 0 - sum;
	assert(ParseFSHD(md.buf, 1, disk_header.fhb_DosType, &md) == &fallback);
	return 0;
}
