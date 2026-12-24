#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "kernel/nvme.h"
#include "kernel/pci.h"
#include "kernel/pmm.h"
#include "kernel/spinlock.h"
#include "kernel/vmm.h"

#ifndef NVME_ALLOW_WRITES
#define NVME_ALLOW_WRITES 0
#endif

#ifndef NVME_POLL_MODE
#define NVME_POLL_MODE 0
#endif

#if NVME_ALLOW_WRITES != 0 && NVME_ALLOW_WRITES != 1
#error "NVME_ALLOW_WRITES must be 0 or 1"
#endif

extern void klog(const char *format, ...);

#define NVME_CLASS 0x01U
#define NVME_SUBCLASS 0x08U
#define NVME_PROG_IF 0x02U
#define NVME_VMD_VENDOR 0x8086U
#define NVME_VMD_SUBCLASS 0x04U
#define NVME_MMIO_VIRTUAL_BASE 0xFFFFA00000000000ULL
#define NVME_PAGE_SIZE 4096ULL
#define NVME_ADMIN_DEPTH 16U
#define NVME_IO_DEPTH 16U
#define NVME_IO_DATA_PAGES 16U
#define NVME_IO_DMA_PAGES (NVME_IO_DATA_PAGES + 1U)
#define NVME_IO_DMA_BYTES ((uint64_t)NVME_IO_DATA_PAGES * NVME_PAGE_SIZE)
#define NVME_TIMEOUT_LOOPS 10000000ULL
#define NVME_REG_CAP 0x0000U
#define NVME_REG_CC 0x0014U
#define NVME_REG_CSTS 0x001CU
#define NVME_REG_AQA 0x0024U
#define NVME_REG_ASQ 0x0028U
#define NVME_REG_ACQ 0x0030U
#define NVME_REG_DOORBELL 0x1000U
#define NVME_CSTS_READY 0x00000001U
#define NVME_CSTS_FATAL 0x00000002U
#define NVME_CC_ENABLE 0x00000001U
#define NVME_CC_IOSQES_64 0x00060000U
#define NVME_CC_IOCQES_16 0x00400000U
#define NVME_OPCODE_ADMIN_CREATE_SQ 0x01U
#define NVME_OPCODE_ADMIN_CREATE_CQ 0x05U
#define NVME_OPCODE_ADMIN_IDENTIFY 0x06U
#define NVME_OPCODE_NVM_READ 0x02U
#define NVME_CNS_NAMESPACE 0U
#define NVME_CNS_CONTROLLER 1U
#define NVME_IDENTIFY_BYTES 4096U
#define NVME_IDENTIFY_SERIAL_OFFSET 4U
#define NVME_IDENTIFY_SERIAL_LENGTH 20U
#define NVME_IDENTIFY_MODEL_OFFSET 24U
#define NVME_IDENTIFY_MODEL_LENGTH 40U
#define NVME_IDENTIFY_NSZE_OFFSET 0U
#define NVME_IDENTIFY_NLBAF_OFFSET 25U
#define NVME_IDENTIFY_FLBAS_OFFSET 26U
#define NVME_IDENTIFY_LBAF_OFFSET 128U
#define NVME_IDENTIFY_LBAF_SIZE 4U
#define NVME_IDENTIFY_LBADS_OFFSET 2U

typedef struct nvme_sqe {
    uint32_t cdw0;
    uint32_t nsid;
    uint64_t reserved2;
    uint64_t mptr;
    uint64_t prp1;
    uint64_t prp2;
    uint32_t cdw10;
    uint32_t cdw11;
    uint32_t cdw12;
    uint32_t cdw13;
    uint32_t cdw14;
    uint32_t cdw15;
} nvme_sqe_t;

typedef struct nvme_cqe {
    uint32_t result;
    uint32_t reserved;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t command_id;
    uint16_t status;
} nvme_cqe_t;

_Static_assert(sizeof(nvme_sqe_t) == 64U, "NVMe SQE must be 64 bytes");
_Static_assert(sizeof(nvme_cqe_t) == 16U, "NVMe CQE must be 16 bytes");

typedef struct nvme_queue {
    nvme_sqe_t *sq;
    volatile nvme_cqe_t *cq;
    uint64_t sq_physical;
    uint64_t cq_physical;
    uint16_t depth;
    uint16_t qid;
    uint16_t sq_tail;
    uint16_t cq_head;
    uint16_t next_command_id;
    uint8_t cq_phase;
} nvme_queue_t;

static volatile uint8_t *nvme_registers;
static uint64_t nvme_doorbell_stride;
static uint64_t nvme_namespace_blocks;
static uint32_t nvme_namespace_block_size;
static uint64_t nvme_dma_physical;
static uint8_t *nvme_dma_virtual;
static uint64_t nvme_bar_size;
static nvme_queue_t nvme_admin_queue;
static nvme_queue_t nvme_io_queue;
static bool nvme_ready;
static spinlock_t nvme_read_lock = SPINLOCK_INITIALIZER;

static void nvme_zero(void *buffer, uint64_t length) {
    volatile uint8_t *bytes = (volatile uint8_t *)buffer;
    for (uint64_t i = 0; i < length; ++i) {
        bytes[i] = 0;
    }
}

static void nvme_copy(void *destination, const void *source,
                      uint64_t length) {
    volatile uint8_t *out = (volatile uint8_t *)destination;
    const volatile uint8_t *in = (const volatile uint8_t *)source;
    for (uint64_t i = 0; i < length; ++i) {
        out[i] = in[i];
    }
}

static uint32_t nvme_read32(uint32_t offset) {
    return *(volatile uint32_t *)(uintptr_t)
           ((uint64_t)(uintptr_t)nvme_registers + offset);
}

static void nvme_write32(uint32_t offset, uint32_t value) {
    *(volatile uint32_t *)(uintptr_t)
        ((uint64_t)(uintptr_t)nvme_registers + offset) = value;
}

static void nvme_write64(uint32_t offset, uint64_t value) {
    *(volatile uint64_t *)(uintptr_t)
        ((uint64_t)(uintptr_t)nvme_registers + offset) = value;
}

static bool nvme_wait_ready(bool ready) {
    for (uint64_t i = 0; i < NVME_TIMEOUT_LOOPS; ++i) {
        uint32_t status = nvme_read32(NVME_REG_CSTS);
        if ((status & NVME_CSTS_FATAL) != 0U) {
            return false;
        }
        if (((status & NVME_CSTS_READY) != 0U) == ready) {
            return true;
        }
#if NVME_POLL_MODE
        __asm__ volatile ("pause" : : : "memory");
#endif
    }
    return false;
}

static uint32_t nvme_doorbell_offset(uint16_t qid, bool completion) {
    uint64_t index = (uint64_t)qid * 2U + (completion ? 1U : 0U);
    return (uint32_t)(NVME_REG_DOORBELL + index * nvme_doorbell_stride);
}

static bool nvme_wait_completion(nvme_queue_t *queue, uint16_t command_id,
                                 uint32_t *result) {
    for (uint64_t i = 0; i < NVME_TIMEOUT_LOOPS; ++i) {
        volatile nvme_cqe_t *completion = &queue->cq[queue->cq_head];
        uint16_t status = completion->status;
        if ((status & 1U) == queue->cq_phase) {
            if (completion->command_id != command_id ||
                ((status >> 1U) & 0x7FFFU) != 0U) {
                klog("[M10] NVMe command failed: qid=%u cid=%u status=%x\n",
                     queue->qid, command_id, (uint32_t)(status >> 1U));
                return false;
            }
            if (result != NULL) {
                *result = completion->result;
            }
            ++queue->cq_head;
            if (queue->cq_head == queue->depth) {
                queue->cq_head = 0;
                queue->cq_phase ^= 1U;
            }
            __asm__ volatile ("" : : : "memory");
            nvme_write32(nvme_doorbell_offset(queue->qid, true),
                         queue->cq_head);
            return true;
        }
#if NVME_POLL_MODE
        __asm__ volatile ("pause" : : : "memory");
#endif
    }
    klog("[M10] NVMe command timed out: qid=%u cid=%u\n",
         queue->qid, command_id);
    return false;
}

static bool nvme_submit(nvme_queue_t *queue, const nvme_sqe_t *command,
                        uint32_t *result) {
#if NVME_ALLOW_WRITES == 0
    uint8_t opcode = (uint8_t)command->cdw0;
    bool allowed = queue->qid == 0U ?
                   opcode == NVME_OPCODE_ADMIN_CREATE_SQ ||
                   opcode == NVME_OPCODE_ADMIN_CREATE_CQ ||
                   opcode == NVME_OPCODE_ADMIN_IDENTIFY :
                   opcode == NVME_OPCODE_NVM_READ;
    if (!allowed) {
        klog("[M10] Refusing mutating or unsupported NVMe opcode %x\n",
             (uint32_t)opcode);
        return false;
    }
#endif
    uint16_t command_id = queue->next_command_id++;
    nvme_sqe_t submitted = *command;
    submitted.cdw0 = (submitted.cdw0 & 0x0000FFFFU) |
                     ((uint32_t)command_id << 16U);
    queue->sq[queue->sq_tail] = submitted;
    __asm__ volatile ("" : : : "memory");
    ++queue->sq_tail;
    if (queue->sq_tail == queue->depth) {
        queue->sq_tail = 0;
    }
    nvme_write32(nvme_doorbell_offset(queue->qid, false), queue->sq_tail);
    return nvme_wait_completion(queue, command_id, result);
}

static bool nvme_alloc_queue(nvme_queue_t *queue, uint16_t qid,
                             uint16_t depth) {
    uint64_t sq_physical = pmm_alloc_frame();
    uint64_t cq_physical = pmm_alloc_frame();
    if (sq_physical == 0 || cq_physical == 0) {
        if (sq_physical != 0) {
            (void)pmm_free_frame(sq_physical);
        }
        if (cq_physical != 0) {
            (void)pmm_free_frame(cq_physical);
        }
        return false;
    }
    queue->sq_physical = sq_physical;
    queue->cq_physical = cq_physical;
    queue->sq = (nvme_sqe_t *)(uintptr_t)vmm_phys_to_hhdm(sq_physical);
    queue->cq = (volatile nvme_cqe_t *)(uintptr_t)
                vmm_phys_to_hhdm(cq_physical);
    queue->depth = depth;
    queue->qid = qid;
    queue->sq_tail = 0;
    queue->cq_head = 0;
    queue->next_command_id = 1;
    queue->cq_phase = 1;
    if (queue->sq == NULL || queue->cq == NULL) {
        (void)pmm_free_frame(sq_physical);
        (void)pmm_free_frame(cq_physical);
        return false;
    }
    nvme_zero(queue->sq, NVME_PAGE_SIZE);
    nvme_zero((void *)(uintptr_t)queue->cq, NVME_PAGE_SIZE);
    return true;
}

static bool nvme_identify(uint32_t nsid, uint32_t cns) {
    nvme_sqe_t command = {0};
    command.cdw0 = NVME_OPCODE_ADMIN_IDENTIFY;
    command.nsid = nsid;
    command.prp1 = nvme_dma_physical;
    command.cdw10 = cns;
    return nvme_submit(&nvme_admin_queue, &command, NULL);
}

static void nvme_log_field(const char *label, uint32_t offset,
                           uint32_t length) {
    char field[41];
    uint32_t end = length;
    if (length >= sizeof(field)) {
        end = (uint32_t)sizeof(field) - 1U;
    }
    for (uint32_t i = 0; i < end; ++i) {
        field[i] = (char)nvme_dma_virtual[offset + i];
    }
    while (end != 0U && field[end - 1U] == ' ') {
        --end;
    }
    field[end] = '\0';
    klog("[M10] NVMe %s: %s\n", label, field);
}

static bool nvme_create_io_queues(void) {
    if (!nvme_alloc_queue(&nvme_io_queue, 1U, NVME_IO_DEPTH)) {
        klog("[M10] Failed to allocate I/O queues\n");
        return false;
    }

    nvme_sqe_t command = {0};
    command.cdw0 = NVME_OPCODE_ADMIN_CREATE_CQ;
    command.prp1 = nvme_io_queue.cq_physical;
    command.cdw10 = 1U | ((uint32_t)(NVME_IO_DEPTH - 1U) << 16U);
    command.cdw11 = 1U;
    if (!nvme_submit(&nvme_admin_queue, &command, NULL)) {
        return false;
    }

    command = (nvme_sqe_t){0};
    command.cdw0 = NVME_OPCODE_ADMIN_CREATE_SQ;
    command.prp1 = nvme_io_queue.sq_physical;
    command.cdw10 = 1U | ((uint32_t)(NVME_IO_DEPTH - 1U) << 16U);
    command.cdw11 = 1U | (1U << 16U);
    return nvme_submit(&nvme_admin_queue, &command, NULL);
}

static bool nvme_submit_read(uint32_t nsid, uint64_t lba,
                             uint32_t block_count, uint64_t byte_count) {
    uint32_t page_count =
        (uint32_t)((byte_count + NVME_PAGE_SIZE - 1U) / NVME_PAGE_SIZE);
    if (page_count == 0U || page_count > NVME_IO_DATA_PAGES) {
        return false;
    }

    nvme_sqe_t command = {0};
    command.cdw0 = NVME_OPCODE_NVM_READ;
    command.nsid = nsid;
    command.prp1 = nvme_dma_physical;
    if (page_count == 2U) {
        command.prp2 = nvme_dma_physical + NVME_PAGE_SIZE;
    } else if (page_count > 2U) {
        uint64_t list_physical =
            nvme_dma_physical + (uint64_t)NVME_IO_DATA_PAGES * NVME_PAGE_SIZE;
        uint64_t *list = (uint64_t *)(uintptr_t)
                         vmm_phys_to_hhdm(list_physical);
        if (list == NULL) {
            return false;
        }
        for (uint32_t page = 1U; page < page_count; ++page) {
            list[page - 1U] = nvme_dma_physical +
                              (uint64_t)page * NVME_PAGE_SIZE;
        }
        command.prp2 = list_physical;
    }
    command.cdw10 = (uint32_t)lba;
    command.cdw11 = (uint32_t)(lba >> 32U);
    command.cdw12 = block_count - 1U;
    return nvme_submit(&nvme_io_queue, &command, NULL);
}

bool nvme_read_blocks(uint32_t nsid, uint64_t lba, uint32_t count,
                      void *buffer) {
    if (!nvme_ready || nsid != 1U || count == 0U || buffer == NULL ||
        nvme_namespace_block_size == 0U ||
        lba > nvme_namespace_blocks ||
        (uint64_t)count > nvme_namespace_blocks - lba) {
        return false;
    }

    uint64_t flags = spin_lock_irqsave(&nvme_read_lock);
    uint64_t max_blocks = NVME_IO_DMA_BYTES / nvme_namespace_block_size;
    bool success = max_blocks != 0U;
    uint64_t current_lba = lba;
    uint32_t remaining = count;
    uint8_t *destination = (uint8_t *)buffer;
    while (success && remaining != 0U) {
        uint32_t blocks = remaining;
        if ((uint64_t)blocks > max_blocks) {
            blocks = (uint32_t)max_blocks;
        }
        uint64_t bytes = (uint64_t)blocks * nvme_namespace_block_size;
        if (!nvme_submit_read(nsid, current_lba, blocks, bytes)) {
            success = false;
            break;
        }
        nvme_copy(destination, nvme_dma_virtual, bytes);
        destination += bytes;
        current_lba += blocks;
        remaining -= blocks;
    }
    spin_unlock_irqrestore(&nvme_read_lock, flags);
    return success;
}

bool nvme_write_blocks(uint32_t nsid, uint64_t lba, uint32_t count,
                       const void *buffer) {
#if NVME_ALLOW_WRITES == 0
    (void)nsid;
    (void)lba;
    (void)count;
    (void)buffer;
    klog("[M10] NVMe writes blocked (NVME_ALLOW_WRITES=0)\n");
#else
    (void)nsid;
    (void)lba;
    (void)count;
    (void)buffer;
    klog("[M10] NVMe writes are not implemented\n");
#endif
    return false;
}

bool nvme_init(void) {
    nvme_ready = false;
    const pci_device_t *found =
        pci_find_class(NVME_CLASS, NVME_SUBCLASS, NVME_PROG_IF);
    if (found == NULL) {
        const pci_device_t *devices = pci_list_devices();
        for (uint32_t i = 0; i < pci_device_count(); ++i) {
            if (devices[i].vendor_id == NVME_VMD_VENDOR &&
                devices[i].class_code == NVME_CLASS &&
                devices[i].subclass == NVME_VMD_SUBCLASS) {
                klog("[M10] Intel VMD is present, but no native NVMe controller is exposed.\n");
                klog("[M10] Enable NVMe (or AHCI for SATA) in BIOS/UEFI storage settings.\n");
                return false;
            }
        }
        klog("[M10] No native PCIe NVMe controller found\n");
        return false;
    }

    pci_device_t controller = *found;
    if (controller.bar[0].io || controller.bar[0].address == 0U) {
        klog("[M10] NVMe controller has no usable memory BAR0\n");
        return false;
    }
    if (!pci_enable_device(&controller)) {
        klog("[M10] Failed to enable NVMe PCI bus mastering and memory space\n");
        return false;
    }

    uint64_t bar_physical = controller.bar[0].address;
    nvme_bar_size = controller.bar[0].size;
    if (nvme_bar_size == 0U) {
        klog("[M10] NVMe BAR0 size could not be decoded\n");
        return false;
    }
    if (nvme_bar_size > (uint64_t)SIZE_MAX - (NVME_PAGE_SIZE - 1U)) {
        klog("[M10] NVMe BAR0 is too large to map\n");
        return false;
    }
    uint64_t map_size =
        (nvme_bar_size + NVME_PAGE_SIZE - 1U) & ~(NVME_PAGE_SIZE - 1U);
    if (!vmm_map_mmio_uc(NVME_MMIO_VIRTUAL_BASE, bar_physical,
                         (size_t)map_size)) {
        klog("[M10] Failed to map NVMe BAR0 MMIO\n");
        return false;
    }
    nvme_registers =
        (volatile uint8_t *)(uintptr_t)NVME_MMIO_VIRTUAL_BASE;

    uint64_t capabilities =
        *(volatile uint64_t *)(uintptr_t)
        ((uint64_t)(uintptr_t)nvme_registers + NVME_REG_CAP);
    if (((capabilities >> 48U) & 0x0FU) != 0U) {
        klog("[M10] NVMe controller does not support 4 KiB memory pages\n");
        return false;
    }
    uint32_t maximum_queue_entries =
        (uint32_t)(capabilities & 0xFFFFU) + 1U;
    if (maximum_queue_entries < NVME_ADMIN_DEPTH) {
        klog("[M10] NVMe controller supports insufficient queue depth\n");
        return false;
    }
    nvme_doorbell_stride =
        4ULL << (uint32_t)((capabilities >> 32U) & 0x0FU);
    uint64_t io_doorbell_end = NVME_REG_DOORBELL +
                               3U * nvme_doorbell_stride + sizeof(uint32_t);
    if (io_doorbell_end > nvme_bar_size) {
        klog("[M10] NVMe BAR0 does not cover I/O queue doorbells\n");
        return false;
    }

    nvme_write32(NVME_REG_CC, 0U);
    if (!nvme_wait_ready(false)) {
        klog("[M10] NVMe controller reset timed out\n");
        return false;
    }

    nvme_dma_physical = pmm_alloc_contiguous(NVME_IO_DMA_PAGES);
    if (nvme_dma_physical == 0U) {
        klog("[M10] Failed to allocate contiguous NVMe DMA pages\n");
        return false;
    }
    nvme_dma_virtual =
        (uint8_t *)(uintptr_t)vmm_phys_to_hhdm(nvme_dma_physical);
    if (nvme_dma_virtual == NULL) {
        for (uint32_t i = 0; i < NVME_IO_DMA_PAGES; ++i) {
            (void)pmm_free_frame(nvme_dma_physical +
                                 (uint64_t)i * NVME_PAGE_SIZE);
        }
        klog("[M10] Failed to map NVMe DMA pages for CPU access\n");
        return false;
    }
    nvme_zero(nvme_dma_virtual, NVME_IO_DMA_BYTES + NVME_PAGE_SIZE);

    if (!nvme_alloc_queue(&nvme_admin_queue, 0U, NVME_ADMIN_DEPTH)) {
        klog("[M10] Failed to allocate Admin queues\n");
        return false;
    }
    nvme_write32(NVME_REG_AQA,
                 (NVME_ADMIN_DEPTH - 1U) |
                 ((uint32_t)(NVME_ADMIN_DEPTH - 1U) << 16U));
    nvme_write64(NVME_REG_ASQ, nvme_admin_queue.sq_physical);
    nvme_write64(NVME_REG_ACQ, nvme_admin_queue.cq_physical);
    nvme_write32(NVME_REG_CC,
                 NVME_CC_ENABLE | NVME_CC_IOSQES_64 | NVME_CC_IOCQES_16);
    if (!nvme_wait_ready(true)) {
        klog("[M10] NVMe controller enable timed out\n");
        return false;
    }

    if (!nvme_identify(0U, NVME_CNS_CONTROLLER)) {
        return false;
    }
    nvme_log_field("serial", NVME_IDENTIFY_SERIAL_OFFSET,
                   NVME_IDENTIFY_SERIAL_LENGTH);
    nvme_log_field("model", NVME_IDENTIFY_MODEL_OFFSET,
                   NVME_IDENTIFY_MODEL_LENGTH);

    if (!nvme_identify(1U, NVME_CNS_NAMESPACE)) {
        return false;
    }
    uint64_t *namespace_size =
        (uint64_t *)(uintptr_t)(nvme_dma_virtual + NVME_IDENTIFY_NSZE_OFFSET);
    uint8_t lba_format_count =
        (uint8_t)(nvme_dma_virtual[NVME_IDENTIFY_NLBAF_OFFSET] + 1U);
    uint8_t format_index =
        (uint8_t)(nvme_dma_virtual[NVME_IDENTIFY_FLBAS_OFFSET] & 0x0FU);
    if (format_index >= lba_format_count ||
        NVME_IDENTIFY_LBAF_OFFSET +
            (uint32_t)(format_index + 1U) * NVME_IDENTIFY_LBAF_SIZE >
                NVME_IDENTIFY_BYTES) {
        klog("[M10] NVMe namespace has an invalid LBA format\n");
        return false;
    }
    uint32_t lba_format_offset =
        NVME_IDENTIFY_LBAF_OFFSET +
        (uint32_t)format_index * NVME_IDENTIFY_LBAF_SIZE;
    uint8_t lba_data_size_log2 =
        nvme_dma_virtual[lba_format_offset + NVME_IDENTIFY_LBADS_OFFSET];
    if (lba_data_size_log2 >= 32U) {
        klog("[M10] NVMe namespace block size is unsupported\n");
        return false;
    }
    nvme_namespace_blocks = *namespace_size;
    nvme_namespace_block_size = 1U << lba_data_size_log2;
    if (nvme_namespace_blocks == 0U ||
        nvme_namespace_block_size < 512U ||
        nvme_namespace_block_size > NVME_IO_DMA_BYTES) {
        klog("[M10] NVMe namespace geometry is unsupported\n");
        return false;
    }
    klog("[M10] NVMe LBA block size: %u bytes\n",
         nvme_namespace_block_size);
    klog("[M10] NVMe total sectors: %llu\n", nvme_namespace_blocks);

    if (!nvme_create_io_queues()) {
        return false;
    }

    nvme_ready = true;
    static uint8_t self_test_buffer[4096];
    if (nvme_namespace_block_size > sizeof(self_test_buffer) ||
        !nvme_read_blocks(1U, 0U, 1U, self_test_buffer)) {
        klog("[M10] NVMe LBA 0 read self-test failed\n");
        nvme_ready = false;
        return false;
    }
    if (!nvme_read_blocks(1U, 1U, 1U, self_test_buffer)) {
        klog("[M10] NVMe GPT header read self-test failed\n");
        nvme_ready = false;
        return false;
    }
    static const char gpt_signature[8] = {
        'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'
    };
    for (uint32_t i = 0; i < sizeof(gpt_signature); ++i) {
        if (self_test_buffer[i] != (uint8_t)gpt_signature[i]) {
            klog("[M10] NVMe LBA 1 does not contain a GPT header\n");
            nvme_ready = false;
            return false;
        }
    }
#if NVME_ALLOW_WRITES == 0
    if (nvme_write_blocks(1U, 0U, 1U, self_test_buffer)) {
        klog("[M10] NVMe write safety self-test failed\n");
        nvme_ready = false;
        return false;
    }
#endif
    klog("[PASS] M10\n");
    return true;
}
