/*
 * GPUWIN GWOS - operating-system services used by LKPI.
 *
 * One implementation per Windows driver model (W3X, W9X, NT3, NT4, XP, WDM)
 * plus BM, a bare-metal implementation for QEMU tests. LKPI and the ported
 * Linux drivers only call these functions.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWOS_H
#define GPUWIN_GWOS_H

typedef unsigned long long gw_u64;
typedef unsigned int gw_u32;
typedef unsigned short gw_u16;
typedef unsigned char gw_u8;
typedef short gw_s16;
typedef __SIZE_TYPE__ gw_size;   /* pointer sized on every target */

/* the package file names: GPUWIN, or a vendor package (GWAMD, GWINTEL, GWNV,
 * GWVIRT: its .SYS, .386, .FW, .LOG), set by the build */
#ifndef GW_BASE_NAME
#define GW_BASE_NAME "GPUWIN"
#endif

/* memory */
void *gwos_alloc(gw_size size);                 /* zero-filled, nonpaged */
void gwos_free(void *p);
void *gwos_alloc_contig(gw_size size, gw_u64 *phys); /* physically contiguous */
void gwos_free_contig(void *p, gw_size size);
void *gwos_map_phys(gw_u64 phys, gw_size size, int write_combine);
void gwos_unmap_phys(void *virt, gw_size size);
gw_u64 gwos_virt_to_phys(const void *virt);
/* pages anywhere in physical memory, one after another in the kernel's address
 * space (vmap of a buffer object's pages); NULL where the OS cannot (paging off) */
void *gwos_map_pages(const gw_u64 *phys, unsigned n, int cached);
void gwos_unmap_pages(void *virt, unsigned n);

/* PCI configuration space; returns 0 on success */
int gwos_pci_read(unsigned bus, unsigned dev, unsigned fn, unsigned off, unsigned size, gw_u32 *val);
int gwos_pci_write(unsigned bus, unsigned dev, unsigned fn, unsigned off, unsigned size, gw_u32 val);
/* GPUWIN asks the OS which PCI functions it owns (the adapters the driver was loaded for) */
int gwos_pci_owned(unsigned bus, unsigned dev, unsigned fn);
/* interrupt line as the OS assigned it, -1 if none */
int gwos_pci_irq(unsigned bus, unsigned dev, unsigned fn);

/* time */
void gwos_udelay(gw_u32 us);
void gwos_msleep(gw_u32 ms);
gw_u64 gwos_time_ns(void);

/* interrupts and locking */
typedef int (*gwos_isr)(void *ctx);
void *gwos_irq_connect(int irq, gwos_isr isr, void *ctx, int shared);
void gwos_irq_disconnect(void *handle);
/* 1: the Linux handlers never run at interrupt level: LKPI calls them whenever it
 * waits and in the service, whatever the route (below) */
int gwos_irq_polled(void);
gw_size gwos_irq_save(void);
void gwos_irq_restore(gw_size flags);

/*
 * Interrupt routes. A device's interrupt takes the first of MSI-X, MSI, INTx and fast
 * polling that works (LKPIPCI.C, lkpi_irq_route). The OS side of each route only tells
 * that the device interrupted (kick); the Linux handler itself always runs in task
 * context, in the service (gwos_service_*), with the core locked.
 */
#define GW_IRQ_NONE     0               /* no handler */
#define GW_IRQ_POLL     1               /* the handler runs every poll period */
#define GW_IRQ_INTX     2               /* PCI 2.3 INTx: masked by Interrupt Disable until serviced */
#define GW_IRQ_MSI      3
#define GW_IRQ_MSIX     4
typedef void (*gwos_kick)(void *ctx);   /* called at interrupt level */
/* connect the function's MSI-X (msix 1) or MSI (msix 0) message; 0 when connected */
int gwos_msi_connect(unsigned bus, unsigned dev, unsigned fn, int msix, gwos_kick kick, void *ctx,
		     void **handle);
void gwos_msi_disconnect(void *handle);
/* connect the function's INTx line: the OS interrupt handler reads the PCI status
 * register, and when Interrupt Status is set it sets Interrupt Disable and kicks; 0
 * when connected */
int gwos_intx_connect(unsigned bus, unsigned dev, unsigned fn, int line, gwos_kick kick, void *ctx,
		      void **handle);
void gwos_intx_disconnect(void *handle);
/* the highest route the user allows (GW_IRQ_*; options Gpuwin.IrqRoute) */
int gwos_irq_max_route(void);
/* the service: wake it now (any level) */
void gwos_service_kick(void);
/* the poll period wanted, in microseconds (0: none); the period reached is returned */
gw_u32 gwos_service_poll(gw_u32 period_us);

/* logging and files */
void gwos_log(const char *text);
int gwos_load_file(const char *name, void **data, gw_size *size);  /* from the FIRMWARE folder */
void gwos_free_file(void *data);

/* deferred work: run fn(ctx) later at passive level */
void gwos_defer(void (*fn)(void *), void *ctx, gw_u32 delay_ms);

#endif /* GPUWIN_GWOS_H */
