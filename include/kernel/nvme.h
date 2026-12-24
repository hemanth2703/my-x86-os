#ifndef KERNEL_NVME_H
#define KERNEL_NVME_H

#include <stdbool.h>
#include <stdint.h>

bool nvme_init(void);
bool nvme_read_blocks(uint32_t nsid, uint64_t lba, uint32_t count,
                     void *buffer);
bool nvme_write_blocks(uint32_t nsid, uint64_t lba, uint32_t count,
                      const void *buffer);

#endif
