/* VirtIO transport layer */
#include "virtio.h"

/* Legacy register offset mapping */
static inline u32 legacy_offset(u32 modern_offset) {
    switch (modern_offset) {
        case VIRTIO_REG_DEVICE_FEATURES:   return VIRTIO_LEGACY_HOST_FEATURES;
        case VIRTIO_REG_DRIVER_FEATURES:   return VIRTIO_LEGACY_GUEST_FEATURES;
        case VIRTIO_REG_QUEUE_SEL:         return VIRTIO_LEGACY_QUEUE_SEL;
        case VIRTIO_REG_QUEUE_NUM_MAX:     return VIRTIO_LEGACY_QUEUE_NUM;  /* same register for max and actual */
        case VIRTIO_REG_QUEUE_NUM:         return VIRTIO_LEGACY_QUEUE_NUM;
        case VIRTIO_REG_QUEUE_READY:       return VIRTIO_LEGACY_QUEUE_PFN;  /* queue ready = PFN != 0 */
        case VIRTIO_REG_QUEUE_NOTIFY:      return VIRTIO_LEGACY_QUEUE_NOTIFY;
        case VIRTIO_REG_QUEUE_DESC_LOW:    return VIRTIO_LEGACY_QUEUE_PFN;  /* PFN = phys >> 12 */
        case VIRTIO_REG_QUEUE_DRIVER_LOW:  return 0; /* not used in legacy */
        case VIRTIO_REG_QUEUE_DEVICE_LOW:  return 0; /* not used in legacy */
        case VIRTIO_REG_STATUS:            return VIRTIO_LEGACY_STATUS;
        default:                           return modern_offset;
    }
}

/* Queue setup */
int virtio_queue_setup(struct virtio_device *vdev, int qidx, u16 num) {
    struct virtio_queue *q = &vdev->queues[qidx];

    if (num == 0 || num > VIRTIO_QUEUE_SIZE) return -1;
    if (num & (num - 1)) return -1;  /* must be power of 2 */

    if (vdev->is_legacy) {
        /* Legacy: select queue, then write PFN (physical page number).
         * QEMU's vring_init lays out desc/avail/used contiguously starting at
         * the QUEUE_PFN address (alignment 1 for legacy devices):
         *   desc at offset 0            (num * 16 bytes)
         *   avail at offset num*16      (4 + num*2 bytes)
         *   used at offset avail+4+num*2 (4 + num*8 bytes)
         * All must fit in one page for legacy (num <= 128, total ~3.3KB). */
        virtio_write16(vdev, VIRTIO_LEGACY_QUEUE_SEL, qidx);
        u16 max_num = virtio_read16(vdev, VIRTIO_LEGACY_QUEUE_NUM);
        if (num > max_num) num = max_num;

        u64 page = frame_alloc();
        if (!page) return -1;
        q->desc_phys = page;
        q->desc = (void *)page;
        /* Legacy uses queue PFN register (physical page frame number) */
        virtio_write32(vdev, VIRTIO_LEGACY_QUEUE_PFN, (u32)(page >> 12));

        /* vring layout: desc first, then avail, then used (no extra alignment) */
        u64 desc_size = (u64)num * 16;
        u64 avail_size = 4 + (u64)num * 2;     /* flags + idx + ring entries */
        u64 avail_offset = desc_size;           /* alignment 1 */
        u64 used_offset = avail_offset + avail_size; /* alignment 1 */

        q->avail = (void *)(page + avail_offset);
        q->used = (void *)(page + used_offset);

        q->num = num;
        q->ready = 1;
        q->last_used_idx = 0;
        q->avail_idx = 0;

        /* Set queue size */
        virtio_write16(vdev, VIRTIO_LEGACY_QUEUE_NUM, num);

#ifdef SAND_DEBUG
        kputs("[virtio] legacy queue "); kdec(qidx); kputs(" setup: num="); kdec(num);
        kputs(" desc="); khex(page);
        kputs(" avail="); khex((u64)q->avail);
        kputs(" used="); khex((u64)q->used);
        kputc('\n');
#endif
    } else {
        /* Modern: use standard register layout */
        virtio_write16(vdev, VIRTIO_REG_QUEUE_SEL, qidx);
        u16 max_num = virtio_read16(vdev, VIRTIO_REG_QUEUE_NUM_MAX);
        if (num > max_num) num = max_num;

        u64 desc_phys = frame_alloc();
        if (!desc_phys) return -1;
        q->desc_phys = desc_phys;
        q->desc = (void *)desc_phys;
        virtio_write64(vdev, VIRTIO_REG_QUEUE_DESC_LOW, desc_phys);

        u64 driver_phys = frame_alloc();
        if (!driver_phys) return -1;
        q->driver_phys = driver_phys;
        q->avail = (void *)driver_phys;
        virtio_write64(vdev, VIRTIO_REG_QUEUE_DRIVER_LOW, driver_phys);

        u64 device_phys = frame_alloc();
        if (!device_phys) return -1;
        q->device_phys = device_phys;
        q->used = (void *)device_phys;
        virtio_write64(vdev, VIRTIO_REG_QUEUE_DEVICE_LOW, device_phys);

        q->num = num;
        q->ready = 1;
        q->last_used_idx = 0;
        q->avail_idx = 0;

        virtio_write16(vdev, VIRTIO_REG_QUEUE_NUM, num);
        virtio_write16(vdev, VIRTIO_REG_QUEUE_READY, 1);

#ifdef SAND_DEBUG
        kputs("[virtio] queue "); kdec(qidx); kputs(" setup: num="); kdec(num); kputc('\n');
#endif
    }
    return 0;
}

void virtio_queue_notify(struct virtio_device *vdev, int qidx) {
    if (vdev->is_mmio) {
        /* Standard VirtIO MMIO interface (transitional devices at BAR1) */
        virtio_mmio_write16(vdev, VIRTIO_MMIO_QUEUE_NOTIFY, qidx);
#ifdef SAND_DEBUG
        kputs("[virtio] MMIO queue notify: qidx="); kdec(qidx); kputc('\n');
#endif
    } else if (vdev->is_legacy && vdev->modern_notify_base) {
        /* Hybrid/transitional device: legacy device ID with modern capabilities.
         * Queue setup went through the legacy PFN register, so QEMU expects the
         * queue doorbell on the legacy I/O notify port as well (the modern notify
         * capability region is not wired for doorbells on transitional devices). */
        u16 port = vdev->bar0 + VIRTIO_LEGACY_QUEUE_NOTIFY;
        outw(port, qidx);
        /* Read legacy ISR to acknowledge any pending interrupt and make sure
         * QEMU has seen the doorbell. */
        u8 isr = inb(vdev->bar0 + VIRTIO_LEGACY_ISR);
#ifdef SAND_DEBUG
        kputs("[virtio] queue notify (transitional legacy port): port=");
        khex(port); kputs(" qidx="); kdec(qidx); kputs(" isr="); khex(isr); kputc('\n');
#endif
        u8 status = inb(vdev->bar0 + VIRTIO_LEGACY_STATUS);
#ifdef SAND_DEBUG
        kputs("[virtio] device status after notify: "); khex(status); kputc('\n');
#endif
    } else if (vdev->is_modern_pci && vdev->modern_notify_base) {
        /* Modern virtio-pci capability interface (pure modern devices with modern queue setup) */
        volatile u16 *notify = (volatile u16 *)vdev->modern_notify_base;
        u16 off = vdev->notify_off_multiplier * qidx;
        notify[off] = qidx;
#ifdef SAND_DEBUG
        kputs("[virtio] modern-pci queue notify: qidx="); kdec(qidx); kputs(" off="); kdec(off); kputs(" base="); khex(vdev->modern_notify_base); kputc('\n');
        kputs("[virtio] DEBUG: modern_isr_base="); khex(vdev->modern_isr_base); kputc('\n');
#endif
        /* Read modern ISR if available */
        if (vdev->modern_isr_base) {
            u32 isr = *(volatile u32 *)vdev->modern_isr_base;
#ifdef SAND_DEBUG
            kputs("[virtio] modern ISR: "); khex(isr); kputc('\n');
#endif
        }
    } else if (vdev->is_legacy) {
        /* Legacy queue notify (for pure legacy devices without modern capabilities) */
        u16 port = vdev->bar0 + VIRTIO_LEGACY_QUEUE_NOTIFY;
        outw(port, qidx);
        /* Read legacy ISR to acknowledge any pending interrupt and ensure device processes queue.
         * For pure legacy devices, this is required after queue notify. */
        u8 isr = inb(vdev->bar0 + VIRTIO_LEGACY_ISR);
#ifdef SAND_DEBUG
        kputs("[virtio] queue notify: port="); khex(port); kputs(" qidx="); kdec(qidx); kputs(" isr="); khex(isr); kputc('\n');
#endif
        /* Read device status after notify */
        u8 status = inb(vdev->bar0 + VIRTIO_LEGACY_STATUS);
#ifdef SAND_DEBUG
        kputs("[virtio] device status after notify: "); khex(status); kputc('\n');
#endif
    } else if (vdev->modern_notify_base) {
        /* Modern virtio-pci capability interface (pure modern devices with modern queue setup) */
        volatile u16 *notify = (volatile u16 *)vdev->modern_notify_base;
        u16 off = vdev->notify_off_multiplier * qidx;
        notify[off] = qidx;
#ifdef SAND_DEBUG
        kputs("[virtio] modern-pci queue notify: qidx="); kdec(qidx); kputs(" off="); kdec(off); kputs(" base="); khex(vdev->modern_notify_base); kputc('\n');
        kputs("[virtio] DEBUG: modern_isr_base="); khex(vdev->modern_isr_base); kputc('\n');
#endif
        /* Read modern ISR if available */
        if (vdev->modern_isr_base) {
            u32 isr = *(volatile u32 *)vdev->modern_isr_base;
#ifdef SAND_DEBUG
            kputs("[virtio] modern ISR: "); khex(isr); kputc('\n');
#endif
        }
    } else {
        virtio_write16(vdev, VIRTIO_REG_QUEUE_NOTIFY, qidx);
    }
}

/* Descriptor chain management */
int virtio_add_desc_chain(struct virtio_device *vdev, int qidx,
                          struct virtio_desc *descs, int num_descs) {
    struct virtio_queue *q = &vdev->queues[qidx];
    if (qidx >= vdev->num_queues || !q->ready) return -1;

#ifdef SAND_DEBUG
    kputs("[virtio] add_desc_chain: q->desc="); khex((u64)q->desc);
    kputs(" q->avail="); khex((u64)q->avail); kputs(" q->num="); kdec(q->num); kputc('\n');
#endif

    u16 head = q->avail_idx % q->num;     /* avail ring slot for this request */
    u16 *avail_ring = (u16 *)((u8 *)q->avail + 4);  /* skip flags (2) and idx (2) */

    /* One request in flight at a time: the submitter waits for completion
     * before the next submit, so we reuse fixed descriptor slots 0,1,2,... on
     * every submit. The avail ring slot still rolls with avail_idx so the
     * device sees each new request. The descriptor chain always starts at
     * slot 0 (desc_head = 0), which is what wait_used matches against. */
    u16 desc_head = 0;
    struct virtio_desc *desc_table = (struct virtio_desc *)q->desc;

    for (int i = 0; i < num_descs; i++) {
        u16 idx = (u16)i;                 /* fixed descriptor slots 0,1,2,... */
        desc_table[idx] = descs[i];
        /* Caller's 'next' is an absolute descriptor slot (0,1,2,...), so copy
         * it directly; no head offset and no wraparound needed. */
        if (descs[i].flags & VIRTIO_DESC_F_NEXT) {
            desc_table[idx].next = descs[i].next;
        }
    }

    avail_ring[head] = desc_head;         /* device follows the desc_head chain */
    q->avail_idx++;
    *(volatile u16 *)((u8 *)q->avail + 2) = q->avail_idx;  /* update avail idx */
    /* Ensure the descriptor chain and avail_idx are visible to the device before notify */
    __asm__ volatile("mfence" ::: "memory");

    virtio_queue_notify(vdev, qidx);
    return desc_head;                     /* desc chain head for wait_used */
}

/* Wait for completion */
bool virtio_wait_used(struct virtio_device *vdev, int qidx, u16 head, int timeout_ms) {
    struct virtio_queue *q = &vdev->queues[qidx];
    if (qidx >= vdev->num_queues || !q->ready) return false;

    volatile u16 *used_idx = (volatile u16 *)((u8 *)q->used + 2);
    struct virtio_used_elem {
        u32 id;
        u32 len;
    } *used_ring = (struct virtio_used_elem *)((u8 *)q->used + 4);

#ifdef SAND_DEBUG
    kputs("[virtio] wait_used: head="); kdec(head); kputs(" used_idx_ptr="); khex((u64)used_idx); kputs(" used_ring_ptr="); khex((u64)used_ring); kputc('\n');
#endif

    /* Enable interrupts so the device IRQ (and timer tick) can fire while we
     * wait, and yield to QEMU with `hlt` so it gets CPU time to process the
     * queue. A tight busy loop never exits the vCPU, so QEMU would never
     * complete the request (or raise IRQ 11) during the wait. The `sti; hlt`
     * ordering matches schedule() and avoids a lost wakeup. */
    __asm__ volatile("sti" ::: "memory");

    /* Each hlt returns within ~10 ms (100 Hz timer tick), so this bounds the
     * wait to roughly timeout_ms without busy-waiting the host. */
    for (int i = 0; i < timeout_ms / 10 + 1; i++) {
        u16 current_used_idx = *used_idx;
        if (current_used_idx != q->last_used_idx) {
            u16 idx = q->last_used_idx % q->num;
            if (used_ring[idx].id == head) {
                q->last_used_idx++;
                return true;
            }
            q->last_used_idx++;
        }
        /* For transitional/modern devices, acknowledge a pending IRQ. */
        if (vdev->modern_isr_base) {
            u32 isr = *(volatile u32 *)vdev->modern_isr_base;
            if (isr & 1) {
                /* Acknowledge modern ISR by reading it */
                (void)*(volatile u32 *)vdev->modern_isr_base;
            }
        }
        __asm__ volatile("hlt" ::: "memory");
        /* Flush all dirty cache lines so QEMU's DMA writes through its
         * cacheable host mapping are visible to our UC guest reads. */
        __asm__ volatile("wbinvd" ::: "memory");
    }
#ifdef SAND_DEBUG
    kputs("[virtio] wait_used timeout: final used_idx="); kdec(*used_idx);
    kputs(" last_used_idx="); kdec(q->last_used_idx);
    kputc('\n');
    /* Debug: check avail_idx and data buffer to see if QEMU saw our writes */
    volatile u16 *avail_idx_check = (volatile u16 *)((u8 *)q->avail + 2);
    kputs("[virtio] DEBUG avail_idx="); kdec(*avail_idx_check);
    kputs(" data_buf[0]="); khex(*(volatile u8 *)0x922000);
    kputs(" data_buf[1]="); khex(*(volatile u8 *)0x922001);
    kputc('\n');
#endif
    return false;
}

/* Device initialization */
int virtio_init_device(struct virtio_device *vdev, struct pci_device *pci_dev, int qidx, u16 queue_size) {
    vdev->pci_dev = pci_dev;
    vdev->is_legacy = false;
    vdev->num_queues = 0;

    pci_enable_device(pci_dev);
    vdev->irq = pci_get_irq(pci_dev);

    /* Check if legacy or modern - use struct fields directly */
    u16 vendor = pci_dev->vendor_id;
    u16 device = pci_dev->device_id;

    if (vendor == PCI_VENDOR_VIRTIO &&
        (device == PCI_DEVICE_VIRTIO_NET_LEGACY || device == PCI_DEVICE_VIRTIO_BLK_LEGACY ||
         device == 0x1002 || device == 0x1003 || device == 0x1004 || device == 0x1005 ||
         device == 0x1006 || device == 0x1007 || device == 0x1008 || device == 0x1009 ||
         device == 0x100A || device == 0x100B || device == 0x100C || device == 0x100D ||
         device == 0x100E || device == 0x100F || device == PCI_DEVICE_VIRTIO_GPU_LEGACY)) {
        vdev->is_legacy = true;
    } else {
        vdev->is_legacy = false;
    }

    vdev->bar0 = pci_get_bar(pci_dev, 0);
    vdev->bar0_size = pci_get_bar_size(pci_dev, 0);

    /* For modern devices, map BAR0 (kernel has identity mapping) */
    vdev->config_space = (void *)vdev->bar0;

    /* Config space base offset */
    if (vdev->is_legacy) {
        vdev->config_base = VIRTIO_LEGACY_CONFIG;
    } else {
        vdev->config_base = 0x100;  /* VirtIO 1.0 spec */
    }

    /* Device ID from PCI device ID */
    vdev->device_id = device;

    /* Reset device */
    if (vdev->is_legacy) {
        virtio_write8(vdev, VIRTIO_LEGACY_STATUS, 0);
    } else {
        virtio_write8(vdev, VIRTIO_REG_STATUS, 0);
    }

    /* Acknowledge */
    if (vdev->is_legacy) {
        virtio_write8(vdev, VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);
    } else {
        virtio_write8(vdev, VIRTIO_REG_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);
    }

    /* Driver */
    if (vdev->is_legacy) {
        virtio_write8(vdev, VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);
    } else {
        virtio_write8(vdev, VIRTIO_REG_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);
    }

    /* Read features */
    if (vdev->is_legacy) {
        vdev->features = virtio_read32(vdev, VIRTIO_LEGACY_HOST_FEATURES);
    } else {
        vdev->features = virtio_read64(vdev, VIRTIO_REG_DEVICE_FEATURES);
    }
#ifdef SAND_DEBUG
    kputs("[virtio] device features: "); khex(vdev->features); kputc('\n');
#endif

    /* Set driver features */
    vdev->driver_features = vdev->features & ~((1ULL << VIRTIO_F_ANY_LAYOUT) | (1ULL << VIRTIO_F_RING_INDIRECT_DESC));
    if (vdev->is_legacy) {
        virtio_write32(vdev, VIRTIO_LEGACY_GUEST_FEATURES, (u32)vdev->driver_features);
    } else {
        virtio_write64(vdev, VIRTIO_REG_DRIVER_FEATURES, vdev->driver_features);
    }

    /* Features OK */
    if (vdev->is_legacy) {
        virtio_write8(vdev, VIRTIO_LEGACY_STATUS,
                      VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);
    } else {
        virtio_write8(vdev, VIRTIO_REG_STATUS,
                      VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);
    }

    /* Setup queue */
    if (virtio_queue_setup(vdev, qidx, queue_size) < 0) {
        return -1;
    }
    vdev->num_queues = qidx + 1;

    /* Driver OK */
    if (vdev->is_legacy) {
        virtio_write8(vdev, VIRTIO_LEGACY_STATUS,
                      VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                      VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);
    } else {
        virtio_write8(vdev, VIRTIO_REG_STATUS,
                      VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                      VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);
    }

#ifdef SAND_DEBUG
    kputs("[virtio] device initialized, id="); kdec(vdev->device_id); kputc('\n');
#endif
    return 0;
}

void virtio_device_reset(struct virtio_device *vdev) {
    if (vdev->is_legacy) {
        virtio_write8(vdev, VIRTIO_LEGACY_STATUS, VIRTIO_STATUS_FAILED);
    } else {
        virtio_write8(vdev, VIRTIO_REG_STATUS, VIRTIO_STATUS_FAILED);
    }
}

bool virtio_has_feature(struct virtio_device *vdev, int bit) {
    return (vdev->features & (1ULL << bit)) != 0;
}