/* PCI enumeration for VirtIO and other devices */
#include "kernel_internal.h"
#include "pci.h"

#define PCI_CONFIG_ADDRESS  0xCF8
#define PCI_CONFIG_DATA     0xCFC

#define PCI_VENDOR_ID       0x00
#define PCI_DEVICE_ID       0x02
#define PCI_COMMAND         0x04
#define PCI_STATUS          0x06
#define PCI_CLASS_CODE      0x08
#define PCI_SUBCLASS        0x0A
#define PCI_PROG_IF         0x09
#define PCI_REVISION_ID     0x08
#define PCI_HEADER_TYPE     0x0E
#define PCI_BAR0            0x10
#define PCI_BAR1            0x14
#define PCI_BAR2            0x18
#define PCI_BAR3            0x1C
#define PCI_BAR4            0x20
#define PCI_BAR5            0x24
#define PCI_INTERRUPT_LINE  0x3C
#define PCI_INTERRUPT_PIN   0x3D

#define PCI_COMMAND_IO      0x1
#define PCI_COMMAND_MEMORY  0x2
#define PCI_COMMAND_BUS_MASTER 0x4

#define PCI_CLASS_NETWORK   0x02
#define PCI_CLASS_STORAGE   0x01
#define PCI_SUBCLASS_SCSI   0x00

#define PCI_HEADER_TYPE_NORMAL 0x00
#define PCI_HEADER_TYPE_BRIDGE 0x01

static inline u32 pci_read_config(u8 bus, u8 dev, u8 func, u8 offset) {
    u32 address = (1u << 31) | ((u32)bus << 16) | ((u32)dev << 11) | ((u32)func << 8) | (offset & 0xFC);
    outl(PCI_CONFIG_ADDRESS, address);
    return inl(PCI_CONFIG_DATA);
}

static inline void pci_write_config(u8 bus, u8 dev, u8 func, u8 offset, u32 value) {
    u32 address = (1u << 31) | ((u32)bus << 16) | ((u32)dev << 11) | ((u32)func << 8) | (offset & 0xFC);
    outl(PCI_CONFIG_ADDRESS, address);
    outl(PCI_CONFIG_DATA, value);
}

static inline void pci_write_config16(u8 bus, u8 dev, u8 func, u8 offset, u16 value) {
    u32 v = pci_read_config(bus, dev, func, offset & ~3);
    if (offset & 2) {
        v = (v & 0xFFFF) | ((u32)value << 16);
    } else {
        v = (v & 0xFFFF0000) | value;
    }
    pci_write_config(bus, dev, func, offset & ~3, v);
}

static u16 pci_read_config16(u8 bus, u8 dev, u8 func, u8 offset) {
    u32 v = pci_read_config(bus, dev, func, offset);
    return (v >> ((offset & 2) * 8)) & 0xFFFF;
}

static u8 pci_read_config8(u8 bus, u8 dev, u8 func, u8 offset) {
    u32 v = pci_read_config(bus, dev, func, offset);
    return (v >> ((offset & 3) * 8)) & 0xFF;
}

static struct pci_device *pci_devices = NULL;

static u32 pci_bar_size(u32 bar_val, bool is_io) {
    if (is_io) {
        return (~(bar_val & 0xFFFFFFFC)) + 1;
    } else {
        u32 masked = bar_val & 0xFFFFFFF0;
        return (~masked) + 1;
    }
}

static void pci_log_device(u8 bus, u8 dev, u8 func, u16 vendor, u16 device,
                           u8 class_code, u8 subclass, u8 prog_if, u8 irq) {
    kputs("[pci] "); kputs("PCI: "); khex(bus); kputc(':'); khex(dev); kputc('.');
    khex(func); kputs(" vendor="); khex(vendor); kputs(" device="); khex(device);
    kputs(" class="); khex(class_code); kputc('/'); khex(subclass); kputc('/'); khex(prog_if);
    kputs(" irq="); kdec(irq); kputc('\n');
}

static void pci_log_bar(int idx, bool is_io, u64 addr, u32 size) {
    kputs("[pci] "); kputs("  BAR"); kdec(idx); kputs(": ");
    if (is_io) kputs("IO "); else kputs("MEM ");
    khex(addr); kputs(" size "); kdec(size); kputc('\n');
}

static void pci_log_bridge(u8 sec_bus) {
    kputs("[pci] "); kputs("PCI: bridge to bus "); kdec(sec_bus); kputc('\n');
}

static void pci_log_init(const char *msg) {
    kputs("[pci] "); kputs(msg); kputc('\n');
}

static void pci_scan_bus(u8 bus) {
    for (u8 dev = 0; dev < 32; dev++) {
        for (u8 func = 0; func < 8; func++) {
            u16 vendor = pci_read_config16(bus, dev, func, PCI_VENDOR_ID);
            if (vendor == 0xFFFF) {
                if (func == 0) break;
                continue;
            }

            u16 device = pci_read_config16(bus, dev, func, PCI_DEVICE_ID);
            u8 class_code = pci_read_config8(bus, dev, func, PCI_CLASS_CODE);
            u8 subclass = pci_read_config8(bus, dev, func, PCI_SUBCLASS);
            u8 prog_if = pci_read_config8(bus, dev, func, PCI_PROG_IF);
            u8 header_type = pci_read_config8(bus, dev, func, PCI_HEADER_TYPE);
            u8 irq = pci_read_config8(bus, dev, func, PCI_INTERRUPT_LINE);

            u64 f = frame_alloc();
            if (!f) {
                pci_log_init("PCI: out of memory for device");
                continue;
            }
            struct pci_device *d = (struct pci_device *)f;
            d->bus = bus;
            d->dev = dev;
            d->func = func;
            d->vendor_id = vendor;
            d->device_id = device;
            d->class_code = class_code;
            d->subclass = subclass;
            d->prog_if = prog_if;
            d->header_type = header_type & 0x7F;
            d->irq = irq;
            d->next = pci_devices;
            pci_devices = d;

            pci_log_device(bus, dev, func, vendor, device, class_code, subclass, prog_if, irq);

            if (header_type & 0x80) {
                if (func == 0) break;
            }

            /* Debug: print all BARs for virtio devices */
            if (vendor == PCI_VENDOR_VIRTIO) {
                for (int i = 0; i < 6; i++) {
                    u32 bar_val = pci_read_config(bus, dev, func, PCI_BAR0 + i * 4);
                    kputs("[pci]   raw BAR"); kdec(i); kputs(" = "); khex(bar_val); kputc('\n');
                }
                /* Debug: print interrupt line and pin */
                u8 irq_line = pci_read_config8(bus, dev, func, 0x3C);
                u8 irq_pin = pci_read_config8(bus, dev, func, 0x3D);
                kputs("[pci]   interrupt line="); kdec(irq_line); kputs(" pin="); kdec(irq_pin); kputc('\n');
            }

            for (int i = 0; i < 6; i++) {
                u32 bar_val = pci_read_config(bus, dev, func, PCI_BAR0 + i * 4);
                if (bar_val == 0) {
                    d->bar[i] = 0;
                    d->bar_size[i] = 0;
                    d->bar_is_io[i] = false;
                    continue;
                }

                bool is_io = bar_val & 1;
                d->bar_is_io[i] = is_io;

                if (is_io) {
                    d->bar[i] = bar_val & 0xFFFFFFFC;
                    d->bar_size[i] = pci_bar_size(bar_val, true);
                    pci_log_bar(i, true, d->bar[i], d->bar_size[i]);
                } else {
                    bool is_64bit = (bar_val & 6) == 4;
                    u64 addr = bar_val & 0xFFFFFFF0;
                    if (is_64bit && i < 5) {
                        u32 upper = pci_read_config(bus, dev, func, PCI_BAR0 + (i + 1) * 4);
                        addr |= (u64)upper << 32;
                        d->bar[i] = addr;
                        d->bar_size[i] = pci_bar_size(bar_val, false) + ((u64)pci_bar_size(upper, false) << 32);
                        pci_log_bar(i, false, d->bar[i], d->bar_size[i]);
                        i++;
                    } else {
                        d->bar[i] = addr;
                        d->bar_size[i] = pci_bar_size(bar_val, false);
                        pci_log_bar(i, false, d->bar[i], d->bar_size[i]);
                    }
                }

                pci_write_config(bus, dev, func, PCI_BAR0 + i * 4, 0xFFFFFFFF);
                u32 size_val = pci_read_config(bus, dev, func, PCI_BAR0 + i * 4);
                pci_write_config(bus, dev, func, PCI_BAR0 + i * 4, bar_val);
            }

            if (d->header_type == PCI_HEADER_TYPE_BRIDGE) {
                u8 sec_bus = pci_read_config8(bus, dev, func, 0x19);
                u8 sub_bus = pci_read_config8(bus, dev, func, 0x1A);
                if (sec_bus > bus) {
                    pci_log_bridge(sec_bus);
                    pci_scan_bus(sec_bus);
                }
            }
        }
    }
}

/* Disable INTx interrupt for a device (set Interrupt Disable bit) */
void pci_disable_intx(struct pci_device *d) {
    u16 cmd = pci_read_config16(d->bus, d->dev, d->func, PCI_COMMAND);
    kputs("[pci] INTx disable: before cmd="); khex(cmd); kputc('\n');
    cmd |= (1 << 10);  /* Set Interrupt Disable bit (bit 10) to disable INTx */
    pci_write_config(d->bus, d->dev, d->func, PCI_COMMAND, cmd);
    u16 cmd_after = pci_read_config16(d->bus, d->dev, d->func, PCI_COMMAND);
    kputs("[pci] disabled INTx for "); khex(d->vendor_id); kputc(':'); khex(d->device_id); kputs(" cmd_after="); khex(cmd_after); kputc('\n');
}

void pci_init(void) {
    pci_log_init("PCI: scanning bus 0");
    pci_scan_bus(0);
    pci_log_init("PCI: enumeration complete");

    /* Disable INTx for e1000 (both Intel 0x8086:0x100e and QEMU 0x1234:0x1111)
     * to avoid shared IRQ 11 conflicts with VirtIO block */
    struct pci_device *e1000 = pci_find_device(0x8086, 0x100e);
    if (!e1000) e1000 = pci_find_device(0x1234, 0x1111);
    if (e1000) {
        pci_disable_intx(e1000);
    }
}

struct pci_device *pci_find_device(u16 vendor, u16 device) {
    for (struct pci_device *d = pci_devices; d; d = d->next) {
        if (d->vendor_id == vendor && d->device_id == device) {
            return d;
        }
    }
    return NULL;
}

struct pci_device *pci_find_class(u8 class_code, u8 subclass) {
    for (struct pci_device *d = pci_devices; d; d = d->next) {
        if (d->class_code == class_code && d->subclass == subclass) {
            return d;
        }
    }
    return NULL;
}

void pci_enable_device(struct pci_device *d) {
    u16 cmd = pci_read_config16(d->bus, d->dev, d->func, PCI_COMMAND);
    kputs("[pci] enable_device: before cmd="); khex(cmd); kputs(" bit10="); kdec(cmd & (1<<10)); kputc('\n');
    cmd |= PCI_COMMAND_IO | PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER;
    cmd &= ~(1 << 10);  /* Clear Interrupt Disable bit (bit 10) to enable INTx */
    kputs("[pci] enable_device: writing cmd="); khex(cmd); kputs(" bit10="); kdec(cmd & (1<<10)); kputc('\n');
    pci_write_config16(d->bus, d->dev, d->func, PCI_COMMAND, cmd);
    u16 cmd_after = pci_read_config16(d->bus, d->dev, d->func, PCI_COMMAND);
    kputs("[pci] enable_device: after cmd="); khex(cmd_after); kputs(" bit10="); kdec(cmd_after & (1<<10)); kputc('\n');
    if (cmd_after & (1 << 10)) {
        kputs("[pci] WARNING: Interrupt Disable bit still SET after enable!\n");
        /* Try writing full 32-bit command+status register */
        u32 cmd32 = pci_read_config(d->bus, d->dev, d->func, PCI_COMMAND);
        kputs("[pci] trying 32-bit write: full reg="); khex(cmd32); kputc('\n');
        cmd32 &= 0xFFFF0000;  /* keep status */
        cmd32 |= (u32)cmd;    /* new command */
        kputs("[pci] writing 32-bit: "); khex(cmd32); kputc('\n');
        pci_write_config(d->bus, d->dev, d->func, PCI_COMMAND, cmd32);
        cmd_after = pci_read_config16(d->bus, d->dev, d->func, PCI_COMMAND);
        kputs("[pci] after 32-bit write cmd="); khex(cmd_after); kputs(" bit10="); kdec(cmd_after & (1<<10)); kputc('\n');
    }
}

/* Disable MSI-X to force legacy INTx interrupts */
void pci_disable_msix(struct pci_device *d) {
    u8 cap_ptr = pci_read_config8(d->bus, d->dev, d->func, 0x34);
    kputs("[pci] pci_disable_msix: searching for MSI-X cap, start="); khex(cap_ptr); kputc('\n');
    while (cap_ptr != 0) {
        u32 cap_hdr = pci_read_config(d->bus, d->dev, d->func, cap_ptr);
        u8 cap_id = cap_hdr & 0xFF;
        u8 next_ptr = (cap_hdr >> 8) & 0xFF;
        kputs("[pci]   checking cap at "); khex(cap_ptr); kputs(" id="); khex(cap_id); kputs(" next="); khex(next_ptr); kputc('\n');
        if (cap_id == 0x11) {  /* PCI_CAP_ID_MSIX */
            /* MSI-X Message Control register is at cap_ptr + 2 */
            u16 msg_ctrl = pci_read_config16(d->bus, d->dev, d->func, cap_ptr + 2);
            kputs("[pci]   found MSI-X at "); khex(cap_ptr); kputs(" msg_ctrl="); khex(msg_ctrl); kputc('\n');
            if (msg_ctrl & 1) {  /* MSI-X Enable bit (bit 0) */
                kputs("[pci] disabling MSI-X for device "); khex(d->vendor_id); kputc(':'); khex(d->device_id); kputc('\n');
                msg_ctrl &= ~1;  /* Clear enable bit */
                pci_write_config16(d->bus, d->dev, d->func, cap_ptr + 2, msg_ctrl);
                kputs("[pci] MSI-X disabled\n");
            } else {
                kputs("[pci] MSI-X already disabled\n");
            }
            break;
        }
        cap_ptr = next_ptr;
    }
}

u8 pci_get_irq(struct pci_device *d) {
    return d->irq;
}

u64 pci_get_bar(struct pci_device *d, int idx) {
    if (idx >= 0 && idx < 6) return d->bar[idx];
    return 0;
}

u32 pci_get_bar_size(struct pci_device *d, int idx) {
    if (idx >= 0 && idx < 6) return d->bar_size[idx];
    return 0;
}

bool pci_bar_is_io(struct pci_device *d, int idx) {
    if (idx >= 0 && idx < 6) return d->bar_is_io[idx];
    return false;
}

u16 pci_get_command(struct pci_device *d) {
    return pci_read_config16(d->bus, d->dev, d->func, PCI_COMMAND);
}

/* Parse virtio-pci vendor-specific capabilities (modern interface) */
int pci_parse_virtio_caps(struct pci_device *d) {
    u8 cap_ptr = pci_read_config8(d->bus, d->dev, d->func, 0x34);  /* Capabilities pointer */
    int count = 0;

    kputs("[pci] parsing capabilities for "); khex(d->vendor_id); kputc(':'); khex(d->device_id); kputc('\n');

    while (cap_ptr != 0) {
        u32 cap_hdr = pci_read_config(d->bus, d->dev, d->func, cap_ptr);
        u8 cap_id = cap_hdr & 0xFF;
        u8 next_ptr = (cap_hdr >> 8) & 0xFF;

        kputs("[pci]   cap at "); khex(cap_ptr); kputs(" id="); khex(cap_id); kputs(" next="); khex(next_ptr); kputc('\n');

        if (cap_id == PCI_CAP_ID_VNDR) {
            /* Read the vendor-specific capability (virtio-pci modern).
             * Base header is 16 bytes (4 u32s). Notify capability (cfg_type=1) may have
             * an additional u32 notify_off_multiplier at offset 0x10 if cap_len >= 20. */
            u32 cap_data[5];
            for (int i = 0; i < 4; i++) {
                cap_data[i] = pci_read_config(d->bus, d->dev, d->func, cap_ptr + i * 4);
            }

            struct pci_cap_vndr *cap = (struct pci_cap_vndr *)cap_data;
            u32 cap_len = cap->len;

            /* For notify capability (cfg_type=2 per virtio-pci spec), read
             * notify_off_multiplier if present (cap_len >= 20). */
            u32 notify_off_multiplier = 1;  /* default */
            if (cap->cfg_type == 2 && cap_len >= 20) {
                cap_data[4] = pci_read_config(d->bus, d->dev, d->func, cap_ptr + 16);
                notify_off_multiplier = cap_data[4];
            }

            /* Debug: print raw capability data */
            kputs("[pci]   raw cap data: "); khex(cap_data[0]); kputc(' '); khex(cap_data[1]); kputc(' '); khex(cap_data[2]); kputc(' '); khex(cap_data[3]);
            if (cap->cfg_type == 1 && cap_len >= 20) {
                kputc(' '); khex(cap_data[4]);
            }
            kputc('\n');

            kputs("[pci]   virtio cap: cfg_type="); kdec(cap->cfg_type);
            kputs(" bar="); kdec(cap->bar);
            kputs(" offset="); khex(cap->offset);
            kputs(" length="); kdec(cap->length);
            if (cap->cfg_type == 1) {
                kputs(" notify_off_multiplier="); kdec(notify_off_multiplier);
            }
            kputc('\n');

            /* Store notify_off_multiplier in the cap structure */
            cap->notify_off_multiplier = notify_off_multiplier;

            /* Allocate and link capability */
            u64 f = frame_alloc();
            if (!f) {
                kputs("[pci] out of memory for virtio cap\n");
                return count;
            }
            struct pci_virtio_cap *new_cap = (struct pci_virtio_cap *)f;
            new_cap->cap = *cap;
            new_cap->next = d->virtio_caps;
            d->virtio_caps = new_cap;
            count++;
        }

        cap_ptr = next_ptr;
    }

    d->num_virtio_caps = count;
    kputs("[pci] found "); kdec(count); kputs(" virtio-pci modern capabilities\n");
    return count;
}