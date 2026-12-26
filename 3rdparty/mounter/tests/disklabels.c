/* Build with -I/path/to/a4091-software for the driver's legacy.h. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <proto/exec.h>
#include <proto/expansion.h>
#include <resources/filesysres.h>
#include <devices/trackdisk.h>
#include <dos/filehandler.h>

static ULONG sectors[12][1024];
static ULONG sector_size, nodes;
static ULONG first[4], last[4];
static struct FileSysResource resource;
static struct FileSysEntry fat;
static struct DeviceNode node;
static struct DeviceNode *capture(void *packet);
static LONG read_sector(struct IORequest *request)
{
	struct IOStdReq *io = (struct IOStdReq *)request;
	ULONG lba = io->io_Offset / sector_size;
	if (io->io_Command != CMD_READ || io->io_Length != sector_size || lba >= 12)
		return -1;
	memcpy(io->io_Data, sectors[lba], sector_size);
	io->io_Actual = sector_size;
	return 0;
}

#undef DoIO
#define DoIO(req) read_sector(req)
#undef OpenResource
#define OpenResource(name) (&resource)
#undef MakeDosNode
#define MakeDosNode(packet) capture(packet)
#undef AddBootNode
#define AddBootNode(pri,flags,dn,cd) TRUE
#define DISKLABELS
#include "../mounter.c"

static struct DeviceNode *capture(void *packet)
{
	struct ParameterPacket *pp = packet;
	assert(nodes < 4);
	assert(pp->de.de_SizeBlock == sector_size / 4);
	assert(pp->de.de_TableSize == DE_DOSTYPE);
	assert(pp->de.de_Surfaces == 1 && pp->de.de_BlocksPerTrack == 1);
	first[nodes] = pp->de.de_LowCyl;
	last[nodes++] = pp->de.de_HighCyl;
	return &node;
}

static void put_slot(unsigned sector, unsigned slot, UBYTE type, ULONG start, ULONG length)
{
	struct mbr *m = (void *)sectors[sector];
	m->sig[0] = 0x55;
	m->sig[1] = 0xaa;
	m->part[slot].type = type;
	m->part[slot].f_lba = __bswap32(start);
	m->part[slot].num_sect = __bswap32(length);
}

int main(void)
{
	static struct MountData md;
	struct IOExtTD request = {0};
	md.SysBase = *(struct ExecBase **)4;
	md.request = &request;
	W_NewList(&resource.fsr_FileSysEntries);
	fat.fse_DosType = 0x46415401;
	/* A one-entry Exec list terminated by its standard tail sentinel. */
	fat.fse_Node.ln_Succ = (struct Node *)&resource.fsr_FileSysEntries.lh_Tail;
	resource.fsr_FileSysEntries.lh_Head = &fat.fse_Node;

	md.blocksize = sector_size = 512;
	put_slot(0, 0, 0x0f, 2, 100);
	put_slot(2, 0, 0x06, 1, 1); put_slot(2, 1, 0x0f, 4, 96);
	put_slot(6, 0, 0x06, 1, 1); put_slot(6, 1, 0x0f, 8, 92);
	put_slot(10, 0, 0x06, 1, 13);
	assert(ScanMBR(&md) == 3 && nodes == 3);
	assert(first[0] == 3 && first[1] == 7 && first[2] == 11 && last[2] == 23);

	nodes = md.ret = 0;
	md.blocksize = sector_size = 4096;
	memset(sectors, 0, sizeof(sectors));
	put_slot(0, 0, 0xee, 1, 4000);
	struct gpt *g = (void *)sectors[1];
	memcpy(g->signature, "EFI PART", 8);
	g->number_of_entries = __bswap32(128);
	g->size_of_entry = __bswap32(128);
	g->first_usable_lba = __bswap64(6);
	g->last_usable_lba = __bswap64(3995);
	g->entries_lba = __bswap64(2);
	/* Entry 32 starts the second 4 KiB sector of the entry array. */
	struct gpt_partition *p = (void *)sectors[3];
	const UBYTE guid[16] = {0xa2,0xa0,0xd0,0xeb,0xe5,0xb9,0x33,0x44,
	                        0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7};
	memcpy(&p->partition_type, guid, sizeof(guid));
	p->first_lba = __bswap64(63);
	p->last_lba = __bswap64(409);
	assert(ScanMBR(&md) == 1 && nodes == 1 && first[0] == 63 && last[0] == 409);
	return 0;
}
