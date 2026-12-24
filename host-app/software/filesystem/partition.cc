
#include <stdio.h>
#include "blockdev.h"
#include "partition.h"
#include "file_system.h"

#include <stdio.h>

Partition::Partition(BlockDevice *blk, uint32_t offset, uint32_t size, uint8_t t)
{
	next_partition = NULL;

	dev    = blk;
    start  = offset;
    length = size;
    type   = t;

    if (!size) {
        blk->ioctl(GET_SECTOR_COUNT, &length);
    }
    //printf("Created partition at offset %d, size = %d, type = %d.\n", offset, size, t);
}
    
Partition::~Partition()
{
	// printf("*** PARTITION NOW GONE.. ***\n");
	//    dev = 0;
}

void Partition :: print_info(void)
{
    printf("Device: %p\nOffset: %d\nLength: %d\nType:%d\n", dev, start, length, type);
}

DSTATUS Partition::status(void)
{
    if(!dev)
        return STA_NOINIT;
    return dev->status();
}

FileSystem *Partition :: attach_filesystem(void)
{
	FileSystem *fs = FileSystem :: getFileSystemFactory() -> create(this);
	if(fs) {
		if (fs->init()) {
			return fs;
		}
		delete fs;
	}
	return NULL;
}
    
/* T322: the sectors of a call lie inside the partition and, added to its start, inside the 32 bits of a sector address: the sum is made in 64 bits and a
   wrap is refused (the SD driver takes the sectors it is given and the card's own address space ends at 2^32). */
static bool span_ok(uint32_t start, uint32_t length, uint32_t sector, int count)
{
	if (count < 0 || sector >= length)
		return false;
	uint64_t end = (uint64_t)sector + (uint64_t)count;
	return end <= (uint64_t)length && (uint64_t)start + end <= 0x100000000ull;
}

DRESULT Partition::read(uint8_t *buffer, uint32_t sector, int count)
{
	if(!dev)
        return RES_NOTRDY;
	if (!span_ok(start, length, sector, count))
	    return RES_PARERR;
	return dev->read(buffer,start + sector,count);
}

#if	_READONLY == 0
DRESULT Partition::write(const uint8_t *buffer, uint32_t sector, int count)
{
    if(!dev)
        return RES_NOTRDY;
    if (!span_ok(start, length, sector, count))
        return RES_PARERR;
    return dev->write(buffer,start + sector,count);
}
#endif

DRESULT Partition::ioctl(uint8_t command, void *data)
{
    /*
     // Let's just forward the sync command, as we do not yet implement caches.
     if(command == CTRL_SYNC) {
     return RES_OK;
     }
     */
    if (command == GET_SECTOR_COUNT) {
        *((uint32_t *)data) = length;
        return RES_OK;
    }
    if (!dev)
        return RES_NOTRDY;
    return dev->ioctl(command, data);
}
