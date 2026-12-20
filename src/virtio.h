/* VirtIO transport interface for kernel modules */
#ifndef VIRTIO_H
#define VIRTIO_H

#include "kernel_internal.h"
#include "pci.h"
#include <stdbool.h>

/* Modern VirtIO PCI register offsets (PCI capability-based at BAR0) */
#define VIRTIO_REG_DEVICE_FEATURES    0x00
#define VIRTIO_REG_DRIVER_FEATURES    0x08
#define VIRTIO_REG_QUEUE_SEL          0x0E
#define VIRTIO_REG_QUEUE_NUM_MAX      0x10
#define VIRTIO_REG_QUEUE_NUM          0x12
#define VIRTIO_REG_QUEUE_READY        0x14
#define VIRTIO_REG_QUEUE_NOTIFY       0x16
#define VIRTIO_REG_QUEUE_DESC_LOW     0x80
#define VIRTIO_REG_QUEUE_DESC_HIGH    0x84
#define VIRTIO_REG_QUEUE_DRIVER_LOW   0x90
#define VIRTIO_REG_QUEUE_DRIVER_HIGH  0x94
#define VIRTIO_REG_QUEUE_DEVICE_LOW   0xA0
#define VIRTIO_REG_QUEUE_DEVICE_HIGH  0xA4
#define VIRTIO_REG_STATUS             0x18
#define VIRTIO_REG_CONFIG_GENERATION  0x1A
#define VIRTIO_REG_CONFIG_VECTOR      0x20
#define VIRTIO_REG_DEVICE_ID          0x00  /* for modern */

/* Standard VirtIO MMIO register offsets (for transitional devices at BAR1) */
#define VIRTIO_MMIO_MAGIC_VALUE       0x000
#define VIRTIO_MMIO_VERSION           0x004
#define VIRTIO_MMIO_DEVICE_ID         0x008
#define VIRTIO_MMIO_VENDOR_ID         0x00C
#define VIRTIO_MMIO_HOST_FEATURES     0x010
#define VIRTIO_MMIO_HOST_FEATURES_SEL 0x014
#define VIRTIO_MMIO_GUEST_FEATURES    0x020
#define VIRTIO_MMIO_GUEST_FEATURES_SEL 0x024
#define VIRTIO_MMIO_QUEUE_SEL         0x030
#define VIRTIO_MMIO_QUEUE_NUM_MAX     0x034
#define VIRTIO_MMIO_QUEUE_NUM         0x038
#define VIRTIO_MMIO_QUEUE_ALIGN       0x03C
#define VIRTIO_MMIO_QUEUE_PFN         0x040
#define VIRTIO_MMIO_QUEUE_READY       0x044
#define VIRTIO_MMIO_QUEUE_NOTIFY      0x050
#define VIRTIO_MMIO_QUEUE_DESC_LOW    0x080
#define VIRTIO_MMIO_QUEUE_DESC_HIGH   0x084
#define VIRTIO_MMIO_QUEUE_DRIVER_LOW  0x090
#define VIRTIO_MMIO_QUEUE_DRIVER_HIGH 0x094
#define VIRTIO_MMIO_QUEUE_DEVICE_LOW  0x0A0
#define VIRTIO_MMIO_QUEUE_DEVICE_HIGH 0x0A4
#define VIRTIO_MMIO_INTERRUPT_STATUS  0x060
#define VIRTIO_MMIO_INTERRUPT_ACK     0x064
#define VIRTIO_MMIO_STATUS            0x070
#define VIRTIO_MMIO_CONFIG_GENERATION 0x0FC
#define VIRTIO_MMIO_CONFIG            0x100

/* Legacy VirtIO PCI register offsets (I/O ports at BAR0) */
#define VIRTIO_LEGACY_HOST_FEATURES   0x00  /* 32-bit */
#define VIRTIO_LEGACY_GUEST_FEATURES  0x04  /* 32-bit */
#define VIRTIO_LEGACY_QUEUE_PFN       0x08  /* 32-bit */
#define VIRTIO_LEGACY_QUEUE_NUM       0x0C  /* 16-bit */
#define VIRTIO_LEGACY_QUEUE_SEL       0x0E  /* 16-bit */
#define VIRTIO_LEGACY_QUEUE_NOTIFY    0x10  /* 16-bit */
#define VIRTIO_LEGACY_STATUS          0x12  /* 8-bit */
#define VIRTIO_LEGACY_ISR             0x13  /* 8-bit */
#define VIRTIO_LEGACY_CONFIG          0x14  /* device-specific config starts here */
#define VIRTIO_LEGACY_CONFIG_MSIX     0x14  /* for MSI-X */

/* status register bits */
#define VIRTIO_STATUS_ACKNOWLEDGE  1
#define VIRTIO_STATUS_DRIVER       2
#define VIRTIO_STATUS_DRIVER_OK    4
#define VIRTIO_STATUS_FEATURES_OK  8
#define VIRTIO_STATUS_FAILED       128

/* feature bits */
#define VIRTIO_F_NOTIFY_ON_EMPTY   24
#define VIRTIO_F_ANY_LAYOUT        27
#define VIRTIO_F_RING_INDIRECT_DESC 28
#define VIRTIO_F_RING_EVENT_IDX    29
#define VIRTIO_F_VERSION_1         32

/* block feature bits */
#define VIRTIO_BLK_F_BARRIER   0
#define VIRTIO_BLK_F_SIZE_MAX  1
#define VIRTIO_BLK_F_SEG_MAX   2
#define VIRTIO_BLK_F_GEOMETRY  4
#define VIRTIO_BLK_F_RO        5
#define VIRTIO_BLK_F_BLK_SIZE  6
#define VIRTIO_BLK_F_FLUSH     9
#define VIRTIO_BLK_F_TOPOLOGY  10
#define VIRTIO_BLK_F_CONFIG_WCE 11
#define VIRTIO_BLK_F_MQ        12
#define VIRTIO_BLK_F_DISCARD   13
#define VIRTIO_BLK_F_WRITE_ZEROES 14

/* descriptor flags */
#define VIRTIO_DESC_F_NEXT      1
#define VIRTIO_DESC_F_WRITE     2
#define VIRTIO_DESC_F_INDIRECT  4

#define VIRTIO_QUEUE_SIZE 256

struct virtio_desc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
};

struct virtio_queue {
    u16 num;
    u16 ready;
    u64 desc_phys;
    u64 driver_phys;
    u64 device_phys;
    u16 last_used_idx;
    u16 avail_idx;
    void *desc;
    void *avail;
    void *used;
    int pages;  /* number of contiguous pages allocated for this queue */
};

struct virtio_device {
    struct pci_device *pci_dev;
    u64 bar0;
    u32 bar0_size;
    u16 bar0_io;      /* I/O port base (for legacy queue setup on transitional devices) */
    bool is_legacy;
    bool is_mmio;     /* standard VirtIO MMIO interface (transitional devices at BAR1) */
    bool is_modern_pci; /* modern virtio-pci capability interface (for queue notify) */
    u16 notify_off_multiplier; /* for modern virtio-pci queue notify */
    u64 modern_notify_base;    /* MMIO base for modern notify capability (transitional devices) */
    u64 modern_isr_base;       /* MMIO base for modern ISR capability (transitional devices) */
    u64 modern_device_config_base; /* MMIO base for modern device config capability (transitional devices) */
    u8 device_id;
    u64 features;
    u64 driver_features;
    struct virtio_queue queues[8];
    int num_queues;
    u8 irq;
    void *config_space;
    u32 config_size;
    u32 config_base;  /* offset within BAR for device-specific config space */
};

int virtio_init_device(struct virtio_device *vdev, struct pci_device *pci_dev, int qidx, u16 queue_size);
void virtio_device_reset(struct virtio_device *vdev);
bool virtio_has_feature(struct virtio_device *vdev, int bit);
int virtio_add_desc_chain(struct virtio_device *vdev, int qidx, struct virtio_desc *descs, int num_descs);
bool virtio_wait_used(struct virtio_device *vdev, int qidx, u16 head, int timeout_ms);

/* Legacy-aware register access */
static inline u32 virtio_read32(struct virtio_device *vdev, u32 offset) {
    if (vdev->is_legacy) {
        return inl(vdev->bar0 + offset);
    } else {
        return *(volatile u32 *)((u8 *)vdev->config_space + offset);
    }
}
static inline void virtio_write32(struct virtio_device *vdev, u32 offset, u32 value) {
    if (vdev->is_legacy) {
        outl(vdev->bar0 + offset, value);
    } else {
        *(volatile u32 *)((u8 *)vdev->config_space + offset) = value;
    }
}
static inline u16 virtio_read16(struct virtio_device *vdev, u32 offset) {
    if (vdev->is_legacy) {
        return inw(vdev->bar0 + offset);
    } else {
        return *(volatile u16 *)((u8 *)vdev->config_space + offset);
    }
}
static inline void virtio_write16(struct virtio_device *vdev, u32 offset, u16 value) {
    if (vdev->is_legacy) {
        outw(vdev->bar0 + offset, value);
    } else {
        *(volatile u16 *)((u8 *)vdev->config_space + offset) = value;
    }
}
static inline u8 virtio_read8(struct virtio_device *vdev, u32 offset) {
    if (vdev->is_legacy) {
        return inb(vdev->bar0 + offset);
    } else {
        return *(volatile u8 *)((u8 *)vdev->config_space + offset);
    }
}
static inline void virtio_write8(struct virtio_device *vdev, u32 offset, u8 value) {
    if (vdev->is_legacy) {
        outb(vdev->bar0 + offset, value);
    } else {
        *(volatile u8 *)((u8 *)vdev->config_space + offset) = value;
    }
}
static inline u64 virtio_read64(struct virtio_device *vdev, u32 offset) {
    return (u64)virtio_read32(vdev, offset) | ((u64)virtio_read32(vdev, offset + 4) << 32);
}
static inline void virtio_write64(struct virtio_device *vdev, u32 offset, u64 value) {
    virtio_write32(vdev, offset, (u32)value);
    virtio_write32(vdev, offset + 4, (u32)(value >> 32));
}

/* MMIO-specific register access (for transitional devices using standard VirtIO MMIO layout) */
static inline u32 virtio_mmio_read32(struct virtio_device *vdev, u32 offset) {
    u64 addr = (u64)vdev->config_space + offset;
    u32 val = *(volatile u32 *)addr;
    return val;
}
static inline void virtio_mmio_write32(struct virtio_device *vdev, u32 offset, u32 value) {
    u64 addr = (u64)vdev->config_space + offset;
    *(volatile u32 *)addr = value;
    asm volatile("" ::: "memory");
}
static inline u16 virtio_mmio_read16(struct virtio_device *vdev, u32 offset) {
    u64 addr = (u64)vdev->config_space + offset;
    u16 val = *(volatile u16 *)addr;
    return val;
}
static inline void virtio_mmio_write16(struct virtio_device *vdev, u32 offset, u16 value) {
    u64 addr = (u64)vdev->config_space + offset;
    *(volatile u16 *)addr = value;
    asm volatile("" ::: "memory");
}
static inline u8 virtio_mmio_read8(struct virtio_device *vdev, u32 offset) {
    u64 addr = (u64)vdev->config_space + offset;
    u8 val = *(volatile u8 *)addr;
    return val;
}
static inline void virtio_mmio_write8(struct virtio_device *vdev, u32 offset, u8 value) {
    u64 addr = (u64)vdev->config_space + offset;
    *(volatile u8 *)addr = value;
    asm volatile("" ::: "memory");
}

/* Device-specific config space access (uses vdev->config_base offset) */
static inline u32 virtio_config_read32(struct virtio_device *vdev, u32 offset) {
    return virtio_read32(vdev, vdev->config_base + offset);
}
static inline u16 virtio_config_read16(struct virtio_device *vdev, u32 offset) {
    return virtio_read16(vdev, vdev->config_base + offset);
}
static inline u8 virtio_config_read8(struct virtio_device *vdev, u32 offset) {
    return virtio_read8(vdev, vdev->config_base + offset);
}
static inline u64 virtio_config_read64(struct virtio_device *vdev, u32 offset) {
    return virtio_read64(vdev, vdev->config_base + offset);
}

#endif
