/*
 * GPUWIN GWOS - Windows NT backend: services for the NT miniport.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWOSNT_H
#define GPUWIN_GWOSNT_H

#define GWNT_MAX_OWNED 8

void gwnt_init(int debug);
/* a PCI function the OS gave this driver, with its interrupt line */
void gwnt_own_add(unsigned bus, unsigned dev, unsigned fn, int irq);
/* called from the miniport's HwInterrupt; nonzero if a device interrupted */
int gwnt_interrupt(void);
/* firmware files read by the miniport before the core starts */
void gwnt_firmware_add(const char *name, void *data, gw_size size);
int gwnt_firmware_find(const char *name, void **data, gw_size *size);

/* log a status with a value (always written to the debug output when it is on) */
void gwnt_log_status(const char *what, unsigned long status, unsigned long value);

/* the core lock (GWNTSVC.C): every miniport entry that calls the core takes it */
void gwnt_lock(void);
void gwnt_lock_ioctl(void);                     /* a program's ioctl: may come between a front-end call's waits */
void gwnt_unlock(void);
/* the log's new lines to %SystemRoot%\\GPUWIN.LOG (passive level) */
void gwnt_log_flush(void);
void gwnt_svc_init(void);                       /* DriverEntry */
int gwnt_svc_start(void (*fn)(void));           /* once the core runs */
void gwnt_boot_picture_off(void);               /* before the first access to the hardware */
gw_u32 gwnt_poll_period(void);                  /* the poll period reached, us (0: none) */
void gwnt_set_poll_us(gw_u32 us);               /* Gpuwin.PollUs */

/* MSI and MSI-X through msi4nt (GWMSI.C) */
void gwnt_bugcheck_init(void);
/* kernel memory (nonpaged) into the calling process; NULL if it fails */
void *gwnt_map_user(void *kva, unsigned long len, void **mdl);
void gwnt_unmap_user(void *va, void *mdl);
void gwnt_msi_init(void *driver_object);        /* DriverEntry */
int gwnt_msi_connect(unsigned bus, unsigned dev, unsigned fn, int msix, gwos_kick kick, void *ctx,
		     void **handle);
void gwnt_msi_disconnect(void *handle);
void gwnt_msi_exit(void);
void gwnt_svc_exit(void);      /* DriverEntry is about to fail */

/* GWDRM's control device (GWDRMNT.C): \\.\GPUWIN<n> for user-mode drivers */
void gwnt_drm_init(void *driver_object);        /* DriverEntry */
void gwnt_drm_add(int adapter);                 /* HwFindAdapter, the adapter running */
void gwnt_drm_hook(void);                       /* after VideoPortInitialize */

/* INTx: whether the video port connects the adapter's line (HwInterrupt) */
void gwnt_intx_available(int yes);
int gwnt_build(void);                          /* 3.5 to 4.0 (the classic image): 807 ... 1381; else 0 */
/* the highest interrupt route the options allow (GW_IRQ_*) */
void gwnt_set_max_route(int route);

#endif /* GPUWIN_GWOSNT_H */
