/* PCI interface for kernel modules */
#ifndef PCI_H
#define PCI_H

#include "abi.h"
#include <stdbool.h>

#define PCI_VENDOR_VIRTIO   0x1AF4
#define PCI_DEVICE_VIRTIO_BLK_LEGACY  0x1001
#define PCI_DEVICE_VIRTIO_NET_LEGACY  0x1000
#define PCI_DEVICE_VIRTIO_GPU_LEGACY  0x1050
#define PCI_DEVICE_VIRTIO_BLK_MODERN  0x1042
#define PCI_DEVICE_VIRTIO_NET_MODERN  0x1041
#define PCI_DEVICE_VIRTIO_GPU_MODERN  0x1052

/* PCI capability IDs */
#define PCI_CAP_ID_PM       0x01
#define PCI_CAP_ID_MSI      0x05
#define PCI_CAP_ID_MSIX     0x11
#define PCI_CAP_ID_VNDR     0x09  /* Vendor-specific (virtio-pci modern) */

struct pci_cap_vndr {
    u8 cap_id;        /* 0x09 */
    u8 next;          /* Next capability pointer */
    u8 len;           /* Length */
    u8 cfg_type;      /* Config type: 1=common, 2=notify, 3=isr, 4=device, 5=pci (virtio-pci spec) */
    u8 bar;           /* BAR index */
    u8 padding[3];
    u32 offset;       /* Offset within BAR */
    u32 length;       /* Length of region */
    u32 notify_off_multiplier; /* For cfg_type=2 (notify) */
};

/* Kernel-internal wrapper for parsed virtio capabilities */
struct pci_virtio_cap {
    struct pci_cap_vndr cap;
    struct pci_virtio_cap *next;
};

struct pci_device {
    u8 bus, dev, func;
    u16 vendor_id, device_id;
    u8 class_code, subclass, prog_if;
    u8 header_type;
    u8 irq;
    u64 bar[6];
    u32 bar_size[6];
    bool bar_is_io[6];
    struct pci_virtio_cap *virtio_caps;
    int num_virtio_caps;
    struct pci_device *next;
};

void pci_init(void);

struct pci_device *pci_find_device(u16 vendor, u16 device);
struct pci_device *pci_find_class(u8 class_code, u8 subclass);

void pci_enable_device(struct pci_device *d);
u8 pci_get_irq(struct pci_device *d);
u64 pci_get_bar(struct pci_device *d, int idx);
u32 pci_get_bar_size(struct pci_device *d, int idx);
bool pci_bar_is_io(struct pci_device *d, int idx);

u16 pci_get_command(struct pci_device *d);

/* Read PCI capability structure for virtio-pci modern interface */
int pci_parse_virtio_caps(struct pci_device *d);

/* Disable MSI-X to force legacy INTx interrupts */
void pci_disable_msix(struct pci_device *d);

#endif