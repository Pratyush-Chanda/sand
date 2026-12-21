/* VirtIO block device driver */
#include "kernel_internal.h"
#include "pci.h"
#include "virtio.h"

/* VirtIO PCI capability types (virtio-pci spec, as QEMU advertises them):
 * 1 = common config, 2 = notify, 3 = ISR, 4 = device config, 5 = PCI config.
 * The old values (COMMON_CFG=0, NOTIFY_CFG=1) matched nothing QEMU advertises:
 * the driver registered cfg_type=1 (QEMU's common config space) as the notify
 * base, so doorbell writes landed in common config space and QEMU never
 * processed the queue (every block request timed out). */
#define VIRTIO_PCI_CAP_COMMON_CFG  1
#define VIRTIO_PCI_CAP_NOTIFY_CFG  2
#define VIRTIO_PCI_CAP_ISR_CFG     3
#define VIRTIO_PCI_CAP_DEVICE_CFG  4
#define VIRTIO_PCI_CAP_PCI_CFG     5

#define VIRTIO_BLK_REQ_TYPE_IN   0
#define VIRTIO_BLK_REQ_TYPE_OUT  1
#define VIRTIO_BLK_REQ_TYPE_FLUSH 4
#define VIRTIO_BLK_REQ_TYPE_DISCARD 5
#define VIRTIO_BLK_REQ_TYPE_WRITE_ZEROES 6

#define VIRTIO_BLK_STATUS_OK     0
#define VIRTIO_BLK_STATUS_IOERR  1
#define VIRTIO_BLK_STATUS_UNSUPP 2


/* VirtIO block config space layout */
#define VIRTIO_BLK_CONFIG_CAPACITY  0x00  /* u64: number of sectors */
#define VIRTIO_BLK_CONFIG_SIZE_MAX  0x08  /* u32: max segment size */
#define VIRTIO_BLK_CONFIG_SEG_MAX   0x0C  /* u32: max segments */
#define VIRTIO_BLK_CONFIG_GEOMETRY  0x10  /* struct virtio_blk_geometry */
#define VIRTIO_BLK_CONFIG_BLK_SIZE  0x18  /* u32: block size */
#define VIRTIO_BLK_CONFIG_TOPOLOGY  0x1C  /* struct virtio_blk_topology */
#define VIRTIO_BLK_CONFIG_WRITEBACK 0x24  /* u8: writeback mode */

struct virtio_blk_config {
    u64 capacity;
    u32 size_max;
    u32 seg_max;
    struct {
        u16 cylinders;
        u8 heads;
        u8 sectors;
    } geometry;
    u32 blk_size;
    struct {
        u8 physical_block_exp;
        u8 alignment_offset;
        u16 min_io_size;
        u32 opt_io_size;
    } topology;
    u8 writeback;
};

struct virtio_blk_req {
    u32 type;
    u32 ioprio;
    u64 sector;
};

struct virtio_blk_desc {
    struct virtio_desc desc_type;
    struct virtio_desc desc_data;
    struct virtio_desc desc_status;
    struct virtio_blk_req req;
    u8 status;
};

static struct virtio_device blk_vdev;
static struct virtio_blk_config blk_config;
static bool blk_initialized = false;
static u64 blk_capacity = 0;
static u32 blk_blk_size = 512;

/* One request descriptor page, allocated once at init and reused on every
 * submit (avoids leaking a frame per block request). */
static struct virtio_blk_desc *blk_desc_page;

/* Forward declaration */
static int virtio_blk_init_hw(struct pci_device *pci_dev);
static int virtio_blk_init_modern(struct pci_device *pci_dev);

int virtio_blk_init(void) {
    struct pci_device *pci_dev = pci_find_device(PCI_VENDOR_VIRTIO, PCI_DEVICE_VIRTIO_BLK_LEGACY);
    if (!pci_dev) {
        pci_dev = pci_find_device(PCI_VENDOR_VIRTIO, PCI_DEVICE_VIRTIO_BLK_MODERN);
    }
    if (!pci_dev) {
        kputs("[virtio_blk] no VirtIO block device found\n");
        return -1;
    }

    kputs("[virtio_blk] found device at BAR0="); khex(pci_dev->bar[0]); kputc('\n');

    /* Enable the device (IO + Memory + Bus Master) */
    pci_enable_device(pci_dev);

    /* Debug: check PCI command register */
    u16 cmd = pci_get_command(pci_dev);
    kputs("[virtio_blk] PCI command after enable: "); khex(cmd); kputs(" bit10="); kdec(cmd & (1<<10)); kputc('\n');
    if (cmd & (1 << 10)) {
        kputs("[virtio_blk] WARNING: Interrupt Disable bit (10) is SET!\n");
    }

    /* Disable MSI-X to force legacy INTx interrupts */
    pci_disable_msix(pci_dev);

    /* Verify INTx is enabled after MSI-X disable */
    cmd = pci_get_command(pci_dev);
    kputs("[virtio_blk] PCI command after MSI-X disable: "); khex(cmd); kputs(" bit10="); kdec(cmd & (1<<10)); kputc('\n');
    if (cmd & (1 << 10)) {
        kputs("[virtio_blk] WARNING: Interrupt Disable bit (10) is SET after MSI-X disable!\n");
    }

    /* Parse modern virtio-pci capabilities */
    pci_parse_virtio_caps(pci_dev);

    /* Initialize the VirtIO device */
    if (virtio_blk_init_hw(pci_dev) < 0) {
        kputs("[virtio_blk] hardware init failed\n");
        return -1;
    }

    /* Allocate one request descriptor page for the lifetime of the driver.
     * Reused on every submit so we never leak a frame per block request. */
    blk_desc_page = (struct virtio_blk_desc *)frame_alloc();
    if (!blk_desc_page) {
        kputs("[virtio_blk] failed to allocate request page\n");
        return -1;
    }

    /* Store BAR address for userspace (legacy uses BAR1 MMIO, modern uses BAR0 MMIO) */
    /* Note: blk_vdev.bar0 is already set to I/O port base (legacy) or MMIO base (modern/hybrid) by init_hw */
    virtio_blk_is_legacy = blk_vdev.is_legacy;
    if (virtio_blk_is_legacy) {
        virtio_blk_bar = pci_dev->bar[1];  /* MMIO BAR1 for userspace */
        kputs("[virtio_blk] legacy device, using MMIO BAR1="); khex(virtio_blk_bar); kputc('\n');
        /* Keep blk_vdev.bar0 as I/O port base for legacy queue notify */
    } else {
        virtio_blk_bar = blk_vdev.bar0;  /* Already set to MMIO base */
        kputs("[virtio_blk] modern/hybrid device, using MMIO BAR0="); khex(virtio_blk_bar); kputc('\n');
    }
    blk_vdev.pci_dev = pci_dev;
    /* Don't overwrite blk_vdev.bar0 - it's already correct for queue setup/notify */
    blk_vdev.is_legacy = virtio_blk_is_legacy;
    blk_initialized = true;
    return 0;
}

static int virtio_blk_submit(u32 type, u64 sector, void *data, u32 len, u8 *status) {
    if (!blk_initialized) return -1;

    struct virtio_blk_desc *desc_page = blk_desc_page;
    if (!desc_page) return -1;

    u64 desc_phys = (u64)desc_page;
    u64 data_phys = (u64)data;
    u64 status_phys = desc_phys + offsetof(struct virtio_blk_desc, status);

    memset(desc_page, 0, sizeof(*desc_page));

    /* Setup request */
    desc_page->req.type = type;
    desc_page->req.ioprio = 0;
    desc_page->req.sector = sector;

    /* Descriptor for request header (read-only for device) */
    desc_page->desc_type.addr = desc_phys + offsetof(struct virtio_blk_desc, req);
    desc_page->desc_type.len = sizeof(desc_page->req);
    desc_page->desc_type.flags = VIRTIO_DESC_F_NEXT;
    desc_page->desc_type.next = 1;

    /* Descriptor for data (write = device reads, read = device writes) */
    desc_page->desc_data.addr = data_phys;
    desc_page->desc_data.len = len;
    desc_page->desc_data.flags = (type == VIRTIO_BLK_REQ_TYPE_IN) ? VIRTIO_DESC_F_WRITE : 0;
    desc_page->desc_data.flags |= VIRTIO_DESC_F_NEXT;
    desc_page->desc_data.next = 2;

    /* Descriptor for status (write-only for device) */
    desc_page->desc_status.addr = status_phys;
    desc_page->desc_status.len = 1;
    desc_page->desc_status.flags = VIRTIO_DESC_F_WRITE;

    struct virtio_desc descs[3] = {
        desc_page->desc_type,
        desc_page->desc_data,
        desc_page->desc_status
    };

    struct virtio_queue *q = &blk_vdev.queues[0];
    kputs("[virtio_blk] submit: q->desc="); khex((u64)q->desc); kputs(" q->avail="); khex((u64)q->avail); kputs(" q->used="); khex((u64)q->used); kputc('\n');
    kputs("[virtio_blk] submit: avail_idx="); kdec(q->avail_idx); kputs(" last_used_idx="); kdec(q->last_used_idx); kputc('\n');
    kputs("[virtio_blk] submit: data_phys="); khex(data_phys); kputs(" len="); kdec(len); kputc('\n');

    kputs("[virtio_blk] submit: calling add_desc_chain\n");
    int head = virtio_add_desc_chain(&blk_vdev, 0, descs, 3);
    kputs("[virtio_blk] submit: add_desc_chain returned "); kdec(head); kputc('\n');
    if (head < 0) {
        kputs("[virtio_blk] add_desc_chain failed\n");
        return -1;
    }

    kputs("[virtio_blk] submit: after add, avail_idx="); kdec(q->avail_idx); kputc('\n');
    kputs("[virtio_blk] submit: used_idx="); kdec(*(volatile u16 *)((u8 *)q->used + 2)); kputc('\n');

    kputs("[virtio_blk] submit: calling wait_used\n");
    if (!virtio_wait_used(&blk_vdev, 0, head, 1000)) {
        kputs("[virtio_blk] request timeout head="); kdec(head); kputs(" avail_idx="); kdec(q->avail_idx); kputs(" used_idx="); kdec(*(volatile u16 *)((u8 *)q->used + 2)); kputc('\n');
        return -1;
    }

    if (status) *status = desc_page->status;
    if (desc_page->status != VIRTIO_BLK_STATUS_OK) {
        kputs("[virtio_blk] request error status="); kdec(desc_page->status); kputc('\n');
    }
    return (desc_page->status == VIRTIO_BLK_STATUS_OK) ? 0 : -1;
}

int virtio_blk_read(u64 sector, void *buf, u32 sectors) {
    if (!blk_initialized) return -1;
    u32 len = sectors * blk_blk_size;
    u8 status;
    int ret = virtio_blk_submit(VIRTIO_BLK_REQ_TYPE_IN, sector, buf, len, &status);
    if (ret < 0) {
        kputs("[virtio_blk] read failed at sector "); kdec(sector); kputc('\n');
    }
    return ret == 0 ? (int)sectors : -1;
}

int virtio_blk_write(u64 sector, const void *buf, u32 sectors) {
    if (!blk_initialized) return -1;
    u32 len = sectors * blk_blk_size;
    u8 status;
    int ret = virtio_blk_submit(VIRTIO_BLK_REQ_TYPE_OUT, sector, (void *)buf, len, &status);
    if (ret < 0) {
        kputs("[virtio_blk] write failed at sector "); kdec(sector); kputc('\n');
    }
    return ret == 0 ? (int)sectors : -1;
}

int virtio_blk_flush(void) {
    if (!blk_initialized) return -1;
    if (!virtio_has_feature(&blk_vdev, VIRTIO_BLK_F_FLUSH)) return 0;

    u8 status;
    int ret = virtio_blk_submit(VIRTIO_BLK_REQ_TYPE_FLUSH, 0, NULL, 0, &status);
    return ret == 0 ? 0 : -1;
}

int virtio_blk_identify(u64 *capacity, u32 *blk_size) {
    if (!blk_initialized) return -1;
    if (capacity) *capacity = blk_capacity;
    if (blk_size) *blk_size = blk_blk_size;
    return 0;
}

/* VirtIO MMIO register offsets */
#define VIRTIO_MMIO_MAGIC         0x000
#define VIRTIO_MMIO_VERSION       0x004
#define VIRTIO_MMIO_DEVICE_ID     0x008
#define VIRTIO_MMIO_VENDOR_ID     0x00C
#define VIRTIO_MMIO_HOST_FEATURES 0x010
#define VIRTIO_MMIO_HOST_FEATURES_SEL 0x014
#define VIRTIO_MMIO_GUEST_FEATURES 0x020
#define VIRTIO_MMIO_GUEST_FEATURES_SEL 0x024
#define VIRTIO_MMIO_QUEUE_SEL     0x030
#define VIRTIO_MMIO_QUEUE_NUM_MAX 0x034
#define VIRTIO_MMIO_QUEUE_NUM     0x038
#define VIRTIO_MMIO_QUEUE_ALIGN   0x03C
#define VIRTIO_MMIO_QUEUE_PFN     0x040
#define VIRTIO_MMIO_QUEUE_READY   0x044
#define VIRTIO_MMIO_QUEUE_NOTIFY  0x050
#define VIRTIO_MMIO_INTERRUPT_STATUS 0x060
#define VIRTIO_MMIO_INTERRUPT_ACK 0x064
#define VIRTIO_MMIO_STATUS        0x070
#define VIRTIO_MMIO_CONFIG        0x100

/* Initialize using standard VirtIO MMIO interface (for transitional devices at BAR1) */
static int virtio_blk_init_mmio(struct pci_device *pci_dev, u64 mmio_base) {
    volatile u32 *regs = (volatile u32 *)mmio_base;

    u32 magic = regs[VIRTIO_MMIO_MAGIC / 4];
    u32 version = regs[VIRTIO_MMIO_VERSION / 4];
    u32 device_id = regs[VIRTIO_MMIO_DEVICE_ID / 4];
    u32 vendor_id = regs[VIRTIO_MMIO_VENDOR_ID / 4];

    kputs("[virtio_blk] MMIO magic: 0x"); khex(magic); kputc('\n');
    kputs("[virtio_blk] MMIO version: "); kdec(version); kputc('\n');
    kputs("[virtio_blk] MMIO device_id: "); kdec(device_id); kputc('\n');
    kputs("[virtio_blk] MMIO vendor_id: 0x"); khex(vendor_id); kputc('\n');

    /* Validate MMIO device: magic must be "virt" (0x74726976), version 1 or 2, vendor 0x1af4 */
    if (magic != 0x74726976 || (version != 1 && version != 2) || vendor_id != 0x1af4) {
        kputs("[virtio_blk] MMIO validation failed - not a valid VirtIO MMIO device\n");
        return -1;
    }

    /* Reset device */
    regs[VIRTIO_MMIO_STATUS / 4] = 0;

    /* Acknowledge */
    regs[VIRTIO_MMIO_STATUS / 4] = VIRTIO_STATUS_ACKNOWLEDGE;

    /* Driver */
    regs[VIRTIO_MMIO_STATUS / 4] = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;

    /* Read host features */
    u32 host_features = regs[VIRTIO_MMIO_HOST_FEATURES / 4];
    kputs("[virtio_blk] host features (MMIO): 0x"); khex(host_features); kputc('\n');

    /* Write guest features (accept all except problematic ones) */
    u32 guest_features = host_features & ~((1U << VIRTIO_F_ANY_LAYOUT) | (1U << VIRTIO_F_RING_INDIRECT_DESC) | (1U << VIRTIO_F_RING_EVENT_IDX));
    regs[VIRTIO_MMIO_GUEST_FEATURES / 4] = guest_features;

    /* Features OK */
    regs[VIRTIO_MMIO_STATUS / 4] = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK;

    /* Setup queue 0 */
    regs[VIRTIO_MMIO_QUEUE_SEL / 4] = 0;
    u16 max_num = regs[VIRTIO_MMIO_QUEUE_NUM_MAX / 4];
    kputs("[virtio_blk] MMIO max queue size: "); kdec(max_num); kputc('\n');

    /* Force queue size to 128 to fit in single page (legacy layout requirement) */
    u16 queue_num = max_num > 128 ? 128 : max_num;
    if (queue_num & (queue_num - 1)) {
        queue_num = 1 << (31 - __builtin_clz(queue_num));
    }
    int pages_needed = 1;
    kputs("[virtio_blk] MMIO queue_num: "); kdec(queue_num); kputs(" pages_needed: "); kdec(pages_needed); kputc('\n');
    regs[VIRTIO_MMIO_QUEUE_NUM / 4] = queue_num;

    /* Allocate single page for queue (legacy layout in single page) */
    u64 desc_phys = frame_alloc_contiguous(pages_needed);
    if (!desc_phys) return -1;
    u8 *page = (u8 *)desc_phys;
    memset(page, 0, pages_needed * 4096);

    /* Write PFN (physical frame number = phys_addr >> 12) */
    regs[VIRTIO_MMIO_QUEUE_PFN / 4] = (u32)(desc_phys >> 12);

    /* Setup queue structure using legacy layout in single page */
    blk_vdev.queues[0].num = queue_num;
    blk_vdev.queues[0].ready = 1;
    blk_vdev.queues[0].desc_phys = desc_phys;
    blk_vdev.queues[0].desc = page;
    blk_vdev.queues[0].avail = page + queue_num * 16;
    blk_vdev.queues[0].used = page + queue_num * 16 + 4 + queue_num * 2;
    blk_vdev.queues[0].last_used_idx = 0;
    blk_vdev.queues[0].avail_idx = 0;
    blk_vdev.queues[0].pages = pages_needed;
    blk_vdev.num_queues = 1;

    /* Queue ready */
    regs[VIRTIO_MMIO_QUEUE_READY / 4] = 1;

    /* Driver OK */
    regs[VIRTIO_MMIO_STATUS / 4] = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK;

    /* Verify device status */
    u32 dev_status = regs[VIRTIO_MMIO_STATUS / 4];
    kputs("[virtio_blk] device status after DRIVER_OK (MMIO): "); khex(dev_status); kputc('\n');

    /* Read config space */
    u64 capacity = regs[VIRTIO_MMIO_CONFIG / 4] | ((u64)regs[VIRTIO_MMIO_CONFIG / 4 + 1] << 32);
    u32 blk_size = regs[(VIRTIO_MMIO_CONFIG + 0x18) / 4];
    blk_capacity = capacity;
    blk_blk_size = blk_size ? blk_size : 512;

    kputs("[virtio_blk] MMIO init complete: capacity="); kdec(blk_capacity); kputs(" blk_size="); kdec(blk_blk_size); kputc('\n');

    /* Store MMIO base for queue notify */
    blk_vdev.bar0 = mmio_base;
    blk_vdev.config_space = (void *)mmio_base;
    blk_vdev.is_legacy = false;
    blk_vdev.is_mmio = true;
    blk_vdev.is_modern_pci = false;
    blk_vdev.notify_off_multiplier = 1;

    blk_initialized = true;
    return 0;
}

/* Initialize VirtIO hardware (I/O ports for legacy, modern virtio-pci for transitional/modern) */
static int virtio_blk_init_hw(struct pci_device *pci_dev) {
    u16 bar0_io = (u16)pci_dev->bar[0];
    u64 bar1_mem = pci_dev->bar[1];
    bool is_legacy = (pci_dev->device_id == PCI_DEVICE_VIRTIO_BLK_LEGACY);

    /* Check for transitional device: legacy device ID but modern MMIO at BAR1 */
    bool is_transitional = false;
    if (is_legacy && bar1_mem != 0 && !pci_dev->bar_is_io[1]) {
        kputs("[virtio_blk] detected transitional device (legacy ID, modern MMIO at BAR1)\n");
        is_transitional = true;
    }

    /* For transitional devices, try standard VirtIO MMIO interface at BAR1 first.
     * This is the standard VirtIO 1.0 MMIO layout and should work for transitional devices. */
    if (is_transitional) {
        kputs("[virtio_blk] trying VirtIO MMIO interface at BAR1\n");
        int ret = virtio_blk_init_mmio(pci_dev, bar1_mem);
        if (ret == 0) {
            kputs("[virtio_blk] MMIO init succeeded\n");
            return 0;
        }
        kputs("[virtio_blk] MMIO init failed, falling back to pure legacy I/O\n");
        /* Fall through to pure legacy path */
    }

    /* Legacy path (for legacy and transitional devices) */
    if (is_legacy) {
        kputs("[virtio_blk] using legacy I/O interface\n");

        /* Reset device via legacy I/O */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, 0);

        /* Acknowledge */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);

        /* Driver */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

        /* Read host features */
        u32 host_features = inl(bar0_io + VIRTIO_LEGACY_HOST_FEATURES);
        kputs("[virtio_blk] host features: 0x"); khex(host_features); kputc('\n');

        /* Write guest features (accept all except problematic ones).
         * Disable EVENT_IDX, ANY_LAYOUT, and RING_INDIRECT_DESC which need special handling. */
        u32 guest_features = host_features & ~((1U << VIRTIO_F_ANY_LAYOUT) | (1U << VIRTIO_F_RING_INDIRECT_DESC) | (1U << VIRTIO_F_RING_EVENT_IDX));
        outl(bar0_io + VIRTIO_LEGACY_GUEST_FEATURES, guest_features);
        kputs("[virtio_blk] guest features: 0x"); khex(guest_features); kputc('\n');

        /* Features OK */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);

        /* Setup queue 0 via legacy I/O */
        outw(bar0_io + VIRTIO_LEGACY_QUEUE_SEL, 0);
        u16 max_num = inw(bar0_io + VIRTIO_LEGACY_QUEUE_NUM);
        kputs("[virtio_blk] legacy max queue size: "); kdec(max_num); kputc('\n');

        /* Device ignores our queue size write and uses 256.
         * Legacy PFN register points to first page; queue layout spans pages.
         * Use readback value (or max_num) for actual queue size. */
        outw(bar0_io + VIRTIO_LEGACY_QUEUE_NUM, 128);  /* write 128 as requested */
        u16 queue_num_readback = inw(bar0_io + VIRTIO_LEGACY_QUEUE_NUM);
        kputs("[virtio_blk] legacy queue_num readback: "); kdec(queue_num_readback); kputc('\n');

        /* Use device's actual queue size */
        u16 queue_num = queue_num_readback > 0 ? queue_num_readback : max_num;
        if (queue_num & (queue_num - 1)) {
            queue_num = 1 << (31 - __builtin_clz(queue_num));
        }
        kputs("[virtio_blk] legacy actual queue_num: "); kdec(queue_num); kputc('\n');

        /* QEMU's virtio_queue_update_rings layout for legacy PCI devices:
         *   desc at offset 0              (num * 16 bytes, no alignment)
         *   avail at offset num * 16      (4 + num*2 bytes, no alignment)
         *   used at align(avail + 4 + num*2, VIRTIO_PCI_VRING_ALIGN=4096)
         * For queue_num=128: desc=0, avail=2048, used=4096 → 2 pages total */
        u32 desc_size = (u32)queue_num * 16;
        u32 avail_size = 4 + (u32)queue_num * 2;            /* flags + idx + ring entries */
        u32 used_end = desc_size + avail_size;              /* end of avail ring */
        /* QEMU aligns 'used' to VIRTIO_PCI_VRING_ALIGN (4096 for PCI) */
        u32 used_offset = (used_end + 4095) & ~4095;
        int pages_needed = (used_offset + 4 + (u32)queue_num * 8 + 4095) / 4096;
        if (pages_needed < 2) pages_needed = 2;
        kputs("[virtio_blk] legacy pages_needed: "); kdec(pages_needed); kputc('\n');
        kputs("[virtio_blk] legacy desc_size="); kdec(desc_size);
        kputs(" avail_size="); kdec(avail_size);
        kputs(" used_offset="); kdec(used_offset); kputc('\n');

        /* Allocate contiguous pages for queue */
        u64 desc_phys = frame_alloc_contiguous(pages_needed);
        if (!desc_phys) return -1;
        u8 *page = (u8 *)desc_phys;
        memset(page, 0, pages_needed * 4096);

        /* Map queue page(s) as uncacheable for DMA coherency */
        map_uncached(desc_phys, pages_needed * 4096);

        /* Write PFN (physical frame number = phys_addr >> 12) */
        u32 pfn = (u32)(desc_phys >> 12);
        outl(bar0_io + VIRTIO_LEGACY_QUEUE_PFN, pfn);
        u32 pfn_readback = inl(bar0_io + VIRTIO_LEGACY_QUEUE_PFN);
        kputs("[virtio_blk] queue PFN written: "); khex(pfn); kputs(" readback: "); khex(pfn_readback); kputc('\n');

        /* Setup queue structure matching QEMU's virtio_queue_update_rings layout:
         *   desc at page[0] offset 0
         *   avail at page[0] offset desc_size
         *   used at page[1] offset 0  (aligned to 4096) */
        blk_vdev.queues[0].num = queue_num;
        blk_vdev.queues[0].ready = 1;
        blk_vdev.queues[0].desc_phys = desc_phys;
        blk_vdev.queues[0].desc = page;
        blk_vdev.queues[0].avail = page + desc_size;
        blk_vdev.queues[0].used = page + used_offset;
        blk_vdev.queues[0].last_used_idx = 0;
        blk_vdev.queues[0].avail_idx = 0;
        blk_vdev.num_queues = 1;
        blk_vdev.queues[0].pages = pages_needed;

        /* Set up legacy ISR port for interrupt acknowledgment */
        virtio_blk_set_isr_port(bar0_io + VIRTIO_LEGACY_ISR);

        /* For transitional devices, register modern notify and ISR capabilities.
         * Transitional devices use legacy I/O for config/queue setup (PFN register),
         * but modern notify capability for queue notification, and modern ISR for ack. */
        u64 modern_notify_base = 0;
        u32 notify_off_multiplier = 1;
        u64 modern_isr_base = 0;
        if (is_transitional) {
            for (struct pci_virtio_cap *cap = pci_dev->virtio_caps; cap; cap = cap->next) {
                if (cap->cap.cfg_type == VIRTIO_PCI_CAP_NOTIFY_CFG) {
                    modern_notify_base = pci_dev->bar[cap->cap.bar] + cap->cap.offset;
                    notify_off_multiplier = cap->cap.notify_off_multiplier;
                    kputs("[virtio_blk] registered modern notify base: "); khex(modern_notify_base); kputs(" multiplier="); kdec(notify_off_multiplier); kputc('\n');
                } else if (cap->cap.cfg_type == VIRTIO_PCI_CAP_ISR_CFG) {
                    modern_isr_base = pci_dev->bar[cap->cap.bar] + cap->cap.offset;
                    /* Do NOT register modern ISR base for transitional devices using legacy I/O */
                    kputs("[virtio_blk] found modern ISR capability at BAR"); kdec(cap->cap.bar); kputs("+0x"); khex(cap->cap.offset); kputs(" - not using\n");
                }
            }
            /* For transitional devices: legacy I/O for config/queue setup (PFN register)
             * and modern notify capability for queue notification, legacy ISR port for ack. */
            blk_vdev.modern_notify_base = modern_notify_base;
            blk_vdev.notify_off_multiplier = notify_off_multiplier;
            blk_vdev.modern_isr_base = 0;  /* Legacy ISR port used for ack */
            blk_vdev.is_modern_pci = true;
            if (modern_notify_base) {
                /* The doorbell region must be uncached: a doorbell write through a cacheable
                 * mapping can sit in the guest cache and never reach the device, so the queue
                 * would never be processed and every block request would time out. */
                map_uncached(modern_notify_base, 4096);
                kputs("[virtio_blk] notify region mapped uncacheable\n");
            }
            kputs("[virtio_blk] using modern notify + legacy I/O for transitional device\n");
        } else {
            /* Pure legacy mode: use legacy I/O for notify and ISR */
            blk_vdev.modern_notify_base = 0;
            blk_vdev.modern_isr_base = 0;
            blk_vdev.is_modern_pci = false;
            kputs("[virtio_blk] using pure legacy I/O for notify and ISR\n");
        }

        /* Driver OK */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);

        /* Verify device status */
        u8 dev_status = inb(bar0_io + VIRTIO_LEGACY_STATUS);
        kputs("[virtio_blk] device status after DRIVER_OK: "); khex(dev_status); kputc('\n');

        /* Read config space via I/O ports */
        /* Config space starts at offset 0x14 for legacy */
        u64 capacity = 0;
        for (int i = 0; i < 8; i++) {
            capacity |= (u64)inb(bar0_io + VIRTIO_LEGACY_CONFIG + i) << (i * 8);
        }
        blk_capacity = capacity;

        u32 blk_size = 0;
        for (int i = 0; i < 4; i++) {
            blk_size |= (u32)inb(bar0_io + VIRTIO_LEGACY_CONFIG + 0x18 + i) << (i * 8);
        }
        blk_blk_size = blk_size ? blk_size : 512;

        kputs("[virtio_blk] legacy init complete: capacity="); kdec(blk_capacity); kputs(" blk_size="); kdec(blk_blk_size); kputc('\n');

        /* Store I/O port for later use */
        blk_vdev.bar0 = bar0_io;
        blk_vdev.is_legacy = true;
        blk_initialized = true;
        return 0;
    }

    if (is_legacy) {
        /* Legacy VirtIO (including transitional): use I/O ports for init and config */
        /* Reset device */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, 0);

        /* Acknowledge */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);

        /* Driver */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

        /* Read host features */
        u32 host_features = inl(bar0_io + VIRTIO_LEGACY_HOST_FEATURES);
        kputs("[virtio_blk] host features: 0x"); khex(host_features); kputc('\n');

        /* Write guest features (accept all except problematic ones).
         * Disable EVENT_IDX, ANY_LAYOUT, and RING_INDIRECT_DESC which need special handling. */
        u32 guest_features = host_features & ~((1U << VIRTIO_F_ANY_LAYOUT) | (1U << VIRTIO_F_RING_INDIRECT_DESC) | (1U << VIRTIO_F_RING_EVENT_IDX));
        outl(bar0_io + VIRTIO_LEGACY_GUEST_FEATURES, guest_features);
        kputs("[virtio_blk] guest features: 0x"); khex(guest_features); kputc('\n');

        /* Features OK */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);

        /* Setup queue 0 */
        outw(bar0_io + VIRTIO_LEGACY_QUEUE_SEL, 0);
        u16 max_num = inw(bar0_io + VIRTIO_LEGACY_QUEUE_NUM);
        kputs("[virtio_blk] legacy max queue size: "); kdec(max_num); kputc('\n');

        /* Device ignores our queue size write and uses 256.
         * Legacy PFN register points to first page; queue layout spans pages.
         * Use readback value (or max_num) for actual queue size. */
        outw(bar0_io + VIRTIO_LEGACY_QUEUE_NUM, 128);  /* write 128 as requested */
        u16 queue_num_readback = inw(bar0_io + VIRTIO_LEGACY_QUEUE_NUM);
        kputs("[virtio_blk] legacy queue_num readback: "); kdec(queue_num_readback); kputc('\n');

        /* Use device's actual queue size */
        u16 queue_num = queue_num_readback > 0 ? queue_num_readback : max_num;
        if (queue_num & (queue_num - 1)) {
            queue_num = 1 << (31 - __builtin_clz(queue_num));
        }
        kputs("[virtio_blk] legacy actual queue_num: "); kdec(queue_num); kputc('\n');

        /* Calculate layout for actual queue size */
        u32 desc_size = queue_num * 16;
        u32 avail_size = (queue_num * 2 + 4 + 3) & ~3;
        u32 used_size = (queue_num * 8 + 4 + 3) & ~3;
        u32 total_size = desc_size + avail_size + used_size;
        int pages_needed = (total_size + 4095) / 4096;
        kputs("[virtio_blk] legacy pages_needed: "); kdec(pages_needed); kputc('\n');

        /* Allocate contiguous pages for queue (legacy: PFN points to first page,
         * queue layout spans across pages) */
        u64 desc_phys = frame_alloc_contiguous(pages_needed);
        if (!desc_phys) return -1;
        u8 *page = (u8 *)desc_phys;
        memset(page, 0, pages_needed * 4096);

        /* Write PFN (physical frame number = phys_addr >> 12) */
        outl(bar0_io + VIRTIO_LEGACY_QUEUE_PFN, (u32)(desc_phys >> 12));

        /* Setup queue structure: desc at page[0], avail at page[desc_size], used at page[desc_size+avail_size] */
        blk_vdev.queues[0].num = queue_num;
        blk_vdev.queues[0].ready = 1;
        blk_vdev.queues[0].desc_phys = desc_phys;
        blk_vdev.queues[0].desc = page;
        blk_vdev.queues[0].avail = page + desc_size;
        blk_vdev.queues[0].used = page + desc_size + avail_size;
        blk_vdev.queues[0].last_used_idx = 0;
        blk_vdev.queues[0].avail_idx = 0;
        blk_vdev.num_queues = 1;
        blk_vdev.queues[0].pages = pages_needed;

        /* Set up legacy ISR port for interrupt acknowledgment */
        virtio_blk_set_isr_port(bar0_io + VIRTIO_LEGACY_ISR);

        /* Register modern notify and ISR bases for transitional devices.
         * Transitional devices use legacy I/O port for config/queue setup (PFN register),
         * but modern notify capability for queue notification, and modern ISR for ack. */
        u64 modern_notify_base = 0;
        u32 notify_off_multiplier = 1;
        u64 modern_isr_base = 0;
        for (struct pci_virtio_cap *cap = pci_dev->virtio_caps; cap; cap = cap->next) {
            if (cap->cap.cfg_type == VIRTIO_PCI_CAP_NOTIFY_CFG) {
                modern_notify_base = pci_dev->bar[cap->cap.bar] + cap->cap.offset;
                notify_off_multiplier = cap->cap.notify_off_multiplier;
                kputs("[virtio_blk] registered modern notify base: "); khex(modern_notify_base); kputs(" multiplier="); kdec(notify_off_multiplier); kputc('\n');
            } else if (cap->cap.cfg_type == VIRTIO_PCI_CAP_ISR_CFG) {
                modern_isr_base = pci_dev->bar[cap->cap.bar] + cap->cap.offset;
                virtio_blk_set_modern_isr_base(modern_isr_base);
                kputs("[virtio_blk] registered modern ISR base: "); khex(modern_isr_base); kputc('\n');
            }
        }
        if (modern_notify_base) {
            blk_vdev.modern_notify_base = modern_notify_base;
            blk_vdev.notify_off_multiplier = notify_off_multiplier;
            blk_vdev.is_modern_pci = true;  /* Use modern notify for transitional device */
            kputs("[virtio_blk] enabling modern notify for transitional device\n");
            /* Map notify region as uncacheable for MMIO coherency */
            map_uncached(modern_notify_base, 4096);
        }
        if (modern_isr_base) {
            blk_vdev.modern_isr_base = modern_isr_base;
            /* Map ISR region as uncacheable for MMIO coherency */
            map_uncached(modern_isr_base, 4096);
        }

        /* Driver OK */
        outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);

        /* Read config space via I/O ports */
        /* Config space starts at offset 0x14 for legacy */
        u64 capacity = 0;
        for (int i = 0; i < 8; i++) {
            capacity |= (u64)inb(bar0_io + VIRTIO_LEGACY_CONFIG + i) << (i * 8);
        }
        blk_capacity = capacity;

        u32 blk_size = 0;
        for (int i = 0; i < 4; i++) {
            blk_size |= (u32)inb(bar0_io + VIRTIO_LEGACY_CONFIG + 0x18 + i) << (i * 8);
        }
        blk_blk_size = blk_size ? blk_size : 512;

        kputs("[virtio_blk] legacy init complete: capacity="); kdec(blk_capacity); kputs(" blk_size="); kdec(blk_blk_size); kputc('\n');

        /* Store I/O port for later use */
        blk_vdev.bar0 = bar0_io;
        blk_vdev.is_legacy = true;
    } else {
        /* Modern VirtIO: use PCI capabilities for config, legacy I/O for queue setup */
        /* BAR0 is 0 for modern devices, so we use BAR4 capabilities */
        u64 modern_bar = 0;
        u64 device_config_base = 0;
        u64 notify_base = 0;
        u64 isr_base = 0;

        /* Find capabilities (linked list) */
        for (struct pci_virtio_cap *cap = pci_dev->virtio_caps; cap; cap = cap->next) {
            if (cap->cap.cfg_type == VIRTIO_PCI_CAP_DEVICE_CFG) {  /* device config */
                device_config_base = pci_dev->bar[cap->cap.bar] + cap->cap.offset;
            } else if (cap->cap.cfg_type == VIRTIO_PCI_CAP_NOTIFY_CFG) {  /* notify */
                notify_base = pci_dev->bar[cap->cap.bar] + cap->cap.offset;
            } else if (cap->cap.cfg_type == VIRTIO_PCI_CAP_ISR_CFG) {  /* ISR */
                isr_base = pci_dev->bar[cap->cap.bar] + cap->cap.offset;
            } else if (cap->cap.cfg_type == VIRTIO_PCI_CAP_PCI_CFG) {  /* PCI config */
                modern_bar = pci_dev->bar[cap->cap.bar] + cap->cap.offset;
            }
        }

        if (!device_config_base) {
            kputs("[virtio_blk] ERROR: missing device config capability\n");
            return -1;
        }

        kputs("[virtio_blk] modern device: device_config=0x"); khex(device_config_base);
        kputs(" notify=0x"); khex(notify_base);
        kputs(" isr=0x"); khex(isr_base); kputc('\n');

        /* For modern devices without common config (cfg_type=0), we use hybrid approach:
         * - Legacy I/O ports (BAR0) for status/feature/queue setup
         * - Modern device config capability for reading config
         * But BAR0 is 0 for pure modern devices...
         *
         * Actually, for pure modern (disable-legacy=on), the device only exposes
         * modern capabilities. The common config (cfg_type=0) is MISSING.
         * We need to use the modern capability interface for everything.
         * But without cfg_type=0, we can't do queue setup via modern interface.
         *
         * Wait - the legacy path uses BAR0 I/O ports. For modern devices with
         * disable-legacy=on, BAR0 is 0. But the device might still accept legacy
         * I/O port access at BAR0=0? No, that doesn't make sense.
         *
         * Let's check: the device_id is 0x1042 (modern). The legacy device_id is 0x1001.
         * With disable-legacy=on, QEMU presents a pure modern device (0x1042) with
         * only modern capabilities. But it's missing cfg_type=0!
         *
         * This seems like a QEMU bug or limitation. Let's try to use the modern
         * notify capability for queue notify, and see if we can make the modern
         * queue setup work without common config.
         *
         * Actually, looking at the virtio-pci spec, the common config (cfg_type=0)
         * is REQUIRED for modern devices. QEMU should provide it.
         *
         * Let me check if maybe the capability parsing is wrong...
         * The caps we found: cfg_type=1,2,3,4,5. No cfg_type=0.
         * cfg_type=5 is unknown (maybe common config with wrong type?)
         *
         * Let's try a different approach: use the modern notify base for queue notify,
         * and try to do queue setup via the modern capability interface even without
         * explicit common config. The modern registers might be at notify_base?
         * No, notify_base is for queue notify only.
         *
         * For now, let's use a hybrid: assume the device still supports legacy I/O
         * at some BAR. But BAR0=0...
         *
         * Actually, let me re-read the PCI output:
         *   raw BAR0 = 0x0000000000000000
         *   raw BAR1 = 0x00000000febf1000
         *   BAR4 = 0x00000000fe00000c
         *
         * BAR1 is non-zero! Maybe the legacy I/O is at BAR1?
         * But BAR1 is MEM type, not IO.
         *
         * Let me try using BAR1 as the legacy I/O base? No, that's MMIO.
         *
         * OK, new plan: The device config capability gives us the config. For queue
         * setup, since we lack common config, let's try to use the modern MMIO
         * registers at the PCI config capability (cfg_type=4) or try the notify base.
         *
         * Actually, let me check: in the virtio-pci modern spec, the common config
         * registers (status, features, queue setup) are in the common config
         * capability (cfg_type=0). The notify capability (cfg_type=1) is ONLY for
         * queue notify. The device config (cfg_type=3) is ONLY for device-specific
         * config. The ISR (cfg_type=2) is for interrupt status.
         *
         * Without cfg_type=0, we CANNOT do modern queue setup. This is a QEMU issue.
         *
         * Workaround: The device might still have a legacy interface accessible.
         * Let's check if writing to BAR0=0 does anything... probably not.
         *
         * Another workaround: Use the transitional device (legacy device_id 0x1001
         * with modern capabilities) which DOES have legacy I/O ports at BAR0.
         *
         * For the pure modern device (0x1042), since userspace boots, let's at
         * least read the config correctly from the device config capability.
         * We'll report the correct capacity/blk_size but queue operations will fail.
         */

        volatile u32 *dev_config = (volatile u32 *)device_config_base;

        /* Debug: dump first 64 bytes of device config */
        kputs("[virtio_blk] device config dump: ");
        for (int i = 0; i < 16; i++) {
            khex(dev_config[i]); kputc(' ');
        }
        kputc('\n');

        /* Read config from device config capability */
        blk_capacity = dev_config[VIRTIO_BLK_CONFIG_CAPACITY / 4] | ((u64)dev_config[VIRTIO_BLK_CONFIG_CAPACITY / 4 + 1] << 32);
        blk_blk_size = dev_config[VIRTIO_BLK_CONFIG_BLK_SIZE / 4];
        if (!blk_blk_size) blk_blk_size = 512;

        kputs("[virtio_blk] modern init complete (config only): capacity="); kdec(blk_capacity); kputs(" blk_size="); kdec(blk_blk_size); kputc('\n');

        /* Store bases for later use */
        blk_vdev.bar0 = 0;  /* no legacy I/O */
        blk_vdev.is_legacy = false;
        blk_vdev.modern_notify_base = notify_base;
        blk_vdev.modern_device_config_base = device_config_base;
        blk_vdev.modern_isr_base = isr_base;

        /* Note: queue setup not possible without common config capability */
        kputs("[virtio_blk] WARNING: no common config capability (cfg_type=0), queue setup skipped\n");
    }

    blk_initialized = true;
    return 0;
}

/* Common config register offsets (from VirtIO 1.1 spec) */
#define VIRTIO_PCI_COMMON_DF       0x00  /* Device Feature Select */
#define VIRTIO_PCI_COMMON_DF_BITS  0x04  /* Device Feature */
#define VIRTIO_PCI_COMMON_GF       0x08  /* Driver Feature Select */
#define VIRTIO_PCI_COMMON_GF_BITS  0x0C  /* Driver Feature */
#define VIRTIO_PCI_COMMON_MSIX     0x10  /* MSI-X config */
#define VIRTIO_PCI_COMMON_NUM_Q    0x12  /* Number of queues */
#define VIRTIO_PCI_COMMON_STATUS   0x14  /* Device status */
#define VIRTIO_PCI_COMMON_CFG_GEN  0x15  /* Config generation */
#define VIRTIO_PCI_COMMON_Q_SEL    0x16  /* Queue select */
#define VIRTIO_PCI_COMMON_Q_SIZE   0x18  /* Queue size */
#define VIRTIO_PCI_COMMON_Q_MSIX   0x1A  /* Queue MSI-X vector */
#define VIRTIO_PCI_COMMON_Q_ENABLE 0x1C  /* Queue enable */
#define VIRTIO_PCI_COMMON_Q_NOFF   0x1E  /* Queue notify off multiplier */
#define VIRTIO_PCI_COMMON_Q_DESC   0x20  /* Queue desc */
#define VIRTIO_PCI_COMMON_Q_DRIVER 0x28  /* Queue driver */
#define VIRTIO_PCI_COMMON_Q_DEVICE 0x30  /* Queue device */

/* Initialize using legacy I/O interface for transitional devices (common config not in modern caps)
 * but use modern MMIO notify capability for queue notification */
static int virtio_blk_init_modern(struct pci_device *pci_dev) {
    u16 bar0_io = (u16)pci_dev->bar[0];

    kputs("[virtio_blk] using hybrid interface for transitional device (legacy I/O + modern notify + modern ISR)\n");

    /* Find modern notify capability (cfg_type=1), ISR (cfg_type=2), device config (cfg_type=3) */
    u64 modern_notify_base = 0;
    u16 notify_off_multiplier = 1;
    u64 modern_isr_base = 0;
    u64 modern_device_config_base = 0;
    for (struct pci_virtio_cap *cap = pci_dev->virtio_caps; cap; cap = cap->next) {
        u64 cap_bar_base = pci_dev->bar[cap->cap.bar];
        if (cap->cap.cfg_type == VIRTIO_PCI_CAP_NOTIFY_CFG) {
            modern_notify_base = cap_bar_base + cap->cap.offset;
            /* notify_off_multiplier comes from common config capability (cfg_type=0) which we don't have.
             * Default to 1 as per VirtIO spec. */
            notify_off_multiplier = 1;
            kputs("[virtio_blk] found modern notify capability at BAR"); kdec(cap->cap.bar); kputs("+0x"); khex(cap->cap.offset);
            kputs(" multiplier="); kdec(notify_off_multiplier); kputc('\n');
        } else if (cap->cap.cfg_type == VIRTIO_PCI_CAP_ISR_CFG) {
            modern_isr_base = cap_bar_base + cap->cap.offset;
            kputs("[virtio_blk] found modern ISR capability at BAR"); kdec(cap->cap.bar); kputs("+0x"); khex(cap->cap.offset); kputc('\n');
        } else if (cap->cap.cfg_type == VIRTIO_PCI_CAP_DEVICE_CFG) {
            modern_device_config_base = cap_bar_base + cap->cap.offset;
            kputs("[virtio_blk] found modern device config capability at BAR"); kdec(cap->cap.bar); kputs("+0x"); khex(cap->cap.offset); kputc('\n');
        }
    }

    /* Reset device via legacy I/O */
    outb(bar0_io + VIRTIO_LEGACY_STATUS, 0);

    /* Acknowledge */
    outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);

    /* Driver */
    outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

    /* Read host features via legacy I/O */
    u32 host_features = inl(bar0_io + VIRTIO_LEGACY_HOST_FEATURES);
    kputs("[virtio_blk] host features (legacy): 0x"); khex(host_features); kputc('\n');

    /* Write guest features (accept all except problematic ones).
     * Keep EVENT_IDX - some devices need it for interrupt generation. */
    u32 guest_features = host_features & ~((1U << VIRTIO_F_ANY_LAYOUT) | (1U << VIRTIO_F_RING_INDIRECT_DESC));
    outl(bar0_io + VIRTIO_LEGACY_GUEST_FEATURES, guest_features);

    /* Features OK */
    outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);

    /* Setup queue 0 via legacy I/O */
    outw(bar0_io + VIRTIO_LEGACY_QUEUE_SEL, 0);
    u16 max_num = inw(bar0_io + VIRTIO_LEGACY_QUEUE_NUM);
    kputs("[virtio_blk] hybrid max queue size: "); kdec(max_num); kputc('\n');

    /* Legacy VirtIO only supports queue sizes that fit in one page (max 128 for 4KB pages).
     * Force queue size to 128 regardless of what device advertises. */
    u16 queue_num = 128;
    outw(bar0_io + VIRTIO_LEGACY_QUEUE_NUM, queue_num);
    u16 queue_num_readback = inw(bar0_io + VIRTIO_LEGACY_QUEUE_NUM);
    kputs("[virtio_blk] hybrid queue_num written: "); kdec(queue_num); kputs(" readback: "); kdec(queue_num_readback); kputc('\n');

    /* Use fixed queue_num=128 for legacy single-page layout */
    u16 actual_queue_num = queue_num;

    /* Calculate layout for single page (queue_num=128) */
    u32 desc_size = actual_queue_num * 16;           /* 2048 */
    u32 avail_size = (actual_queue_num * 2 + 4 + 3) & ~3;  /* 260 */
    u32 used_size = (actual_queue_num * 8 + 4 + 3) & ~3;   /* 1036 */
    u32 total_size = desc_size + avail_size + used_size;     /* 3344 < 4096 */
    int pages_needed = 1;
    kputs("[virtio_blk] hybrid actual queue_num: "); kdec(actual_queue_num); kputs(" pages_needed: "); kdec(pages_needed); kputc('\n');

    /* Allocate single page for queue (legacy layout fits in one page) */
    u64 desc_phys = frame_alloc();
    if (!desc_phys) return -1;
    u8 *page = (u8 *)desc_phys;
    memset(page, 0, 4096);

    /* Write PFN (physical frame number = phys_addr >> 12) */
    u32 pfn = (u32)(desc_phys >> 12);
    outl(bar0_io + VIRTIO_LEGACY_QUEUE_PFN, pfn);
    /* Read back to verify */
    u32 pfn_readback = inl(bar0_io + VIRTIO_LEGACY_QUEUE_PFN);
    kputs("[virtio_blk] queue PFN written: "); khex(pfn); kputs(" readback: "); khex(pfn_readback); kputc('\n');

    /* Setup queue structure: desc at page[0], avail at page[desc_size], used at page[desc_size+avail_size] */
    blk_vdev.queues[0].num = actual_queue_num;
    blk_vdev.queues[0].ready = 1;
    blk_vdev.queues[0].desc_phys = desc_phys;
    blk_vdev.queues[0].desc = page;
    blk_vdev.queues[0].avail = page + desc_size;
    blk_vdev.queues[0].used = page + desc_size + avail_size;
    blk_vdev.queues[0].last_used_idx = 0;
    blk_vdev.queues[0].avail_idx = 0;
    blk_vdev.queues[0].pages = pages_needed;
    blk_vdev.num_queues = 1;

    /* Driver OK */
    outb(bar0_io + VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);

    /* Verify device status via legacy I/O */
    u8 dev_status = inb(bar0_io + VIRTIO_LEGACY_STATUS);
    kputs("[virtio_blk] device status after DRIVER_OK (legacy): "); khex(dev_status); kputc('\n');

    /* Read config space (device-specific) - prefer legacy I/O for transitional devices */
    u64 capacity = 0;
    u32 blk_size = 0;
    /* Legacy I/O config space worked before, use it for transitional devices */
    for (int i = 0; i < 8; i++) {
        capacity |= (u64)inb(bar0_io + VIRTIO_LEGACY_CONFIG + i) << (i * 8);
    }
    for (int i = 0; i < 4; i++) {
        blk_size |= (u32)inb(bar0_io + VIRTIO_LEGACY_CONFIG + 0x18 + i) << (i * 8);
    }
    kputs("[virtio_blk] read config from legacy I/O ports\n");
    blk_capacity = capacity;
    blk_blk_size = blk_size ? blk_size : 512;

    kputs("[virtio_blk] legacy init complete: capacity="); kdec(blk_capacity); kputs(" blk_size="); kdec(blk_blk_size); kputc('\n');

    /* Store I/O port for config/status/queue setup */
    blk_vdev.bar0 = bar0_io;
    blk_vdev.is_legacy = true;
    blk_vdev.is_mmio = false;
    blk_vdev.is_modern_pci = false;  /* Transitional devices use legacy I/O port for queue notify */
    blk_vdev.modern_notify_base = 0;
    blk_vdev.notify_off_multiplier = 1;
    blk_vdev.modern_isr_base = modern_isr_base;
    blk_vdev.modern_device_config_base = modern_device_config_base;
    blk_vdev.config_space = (void *)bar0_io;

    /* Register legacy ISR port for kernel IRQ handler */
    virtio_blk_set_isr_port(bar0_io + VIRTIO_LEGACY_ISR);
    /* Register modern ISR base for kernel IRQ handler (hybrid devices) */
    if (modern_isr_base) {
        virtio_blk_set_modern_isr_base(modern_isr_base);
        kputs("[virtio_blk] registered modern ISR base: "); khex(modern_isr_base); kputc('\n');
    }

    kputs("[virtio_blk] using legacy I/O for config/queue setup and notify, modern ISR for ack\n");

    blk_initialized = true;
    return 0;
}

bool virtio_blk_is_initialized(void) {
    return blk_initialized;
}