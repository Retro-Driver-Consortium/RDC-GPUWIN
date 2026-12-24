/*
 * GWXB.H - between GPUWIN's QEMU device gwx-86box (gwx_86box.c) and the video
 * adapters of 86Box (GWXB.C, on 86Box's own sources, unchanged).
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GWXB_H
#define GWXB_H
#include <stdint.h>

struct gwxb_host {              /* what QEMU does for the adapter */
    void (*map)(int id, uint32_t base, uint32_t size, int on);
    void (*io)(int id, uint16_t base, uint32_t size, int on);
    void (*irq)(int level);
    void (*dma)(uint32_t addr, void *buf, uint32_t len, int write);
    void (*log)(const char *s);
};

struct gwxb_frame {             /* the last picture */
    const uint32_t *line0;
    int stride;                 /* pixels */
    int w, h;
    unsigned count;
    uint64_t ns;                /* between the last two */
};

int gwxb_open(const char *card, const char *opts, const struct gwxb_host *h);
void gwxb_list(void (*f)(const char *name, const char *desc));
uint64_t gwxb_run(uint64_t ns);                 /* to this time; the next event's distance in ns */
uint32_t gwxb_mem_read(int id, uint32_t ofs, unsigned size);
void gwxb_mem_write(int id, uint32_t ofs, uint32_t v, unsigned size);
uint32_t gwxb_io_read(uint16_t port, unsigned size);
void gwxb_io_write(uint16_t port, uint32_t v, unsigned size);
uint8_t gwxb_pci_read(int reg);
void gwxb_pci_write(int reg, uint8_t v);
void gwxb_get_frame(struct gwxb_frame *f);
void gwxb_redraw(void);
void gwxb_reset(void);

#endif
