/*
 * GWXB.C - the part of 86Box around its video adapters, for GPUWIN's QEMU
 * device gwx-86box: devices and their settings, memory and port handlers,
 * PCI registers, timers' clock, threads, the picture. The adapters
 * themselves (S3 Trio and ViRGE, Matrox, 3dfx, Trident, Chips & Technologies,
 * ...) and the VGA core are 86Box's files, compiled unchanged against 86Box's
 * headers.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include <pthread.h>
#include <time.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/mman.h>
#define HAVE_STDARG_H
#include "cpu.h"
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/machine.h>
#include <86box/video.h>
#include <86box/plat.h>
#include <86box/vid_svga.h>
#include "GWXB.H"

static struct gwxb_host host;

/* ---- names 86Box's adapters use --------------------------------------------------- */

cpu_state_t cpu_state;
uint64_t tsc;
double cpuclock = 100000000.0;          /* the clock of the timers: 10 ns */
int agp_burst_time = 1, agp_nonburst_time = 1, pci_burst_time = 1, pci_nonburst_time = 1;
int machine;
const machine_t machines[1] = { { 0 } };
int machine_at_acera1g_init(const machine_t *m) { return 0; }
int machine_at_sb486pv_init(const machine_t *m) { return 0; }
int ibm8514_active, xga_active, enable_overscan, suppress_overscan, monitor_index_global;
monitor_t monitors[MONITORS_NUM];
char monitor_edid_path[1024];
int monitor_edid;
dbcs_font_t *fontdatksc5601, *fontdatksc5601_user;
uint8_t edatlookup[4][4];
uint32_t *video_6to8, *video_8togs, *video_8to32, *video_15to32, *video_16to32;

void ibm8514_recalctimings(svga_t *s) { }
void ibm8514_set_poll(svga_t *s) { }
void xga_recalctimings(svga_t *s) { }
void xga_set_poll(svga_t *s) { }
uint8_t xga_read_test(uint32_t a, void *p) { return 0xff; }
void xga_write_test(uint32_t a, uint8_t v, void *p) { }
void rivatimer_init(void) { }
uint64_t VGACONST1, VGACONST2;

static void outs(const char *f, va_list ap)
{
    char b[512];

    vsnprintf(b, sizeof(b), f, ap);
    if (host.log)
        host.log(b);
}

void pclog(const char *fmt, ...) { va_list ap; va_start(ap, fmt); outs(fmt, ap); va_end(ap); }
void fatal(const char *fmt, ...) { va_list ap; va_start(ap, fmt); outs(fmt, ap); va_end(ap); abort(); }
void video_clamp_vram(uint64_t bios_flags, int *vram) { }
void video_inform_monitor(int type, const video_timings_t *ptr, int mi)
{
    monitors[mi].mon_vid_type = type;
    monitors[mi].mon_vid_timings = ptr;
}
uint8_t video_force_resize_get_monitor(int mi) { return monitors[mi].mon_force_resize; }
void video_force_resize_set_monitor(uint8_t r, int mi) { monitors[mi].mon_force_resize = r; }
void video_wait_for_buffer_monitor(int mi) { }
void set_screen_size_monitor(int x, int y, int mi) { }
int ui_msgbox_header(int flags, char *h, char *m) { return 0; }
char *plat_get_string(int id) { return ""; }
FILE *nvr_fopen(char *str, char *mode) { return NULL; }
void plat_delay_ms(uint32_t n) { usleep(n * 1000); }
void *plat_mmap(size_t n, uint8_t x)
{
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE | (x ? PROT_EXEC : 0), MAP_ANON | MAP_PRIVATE, -1, 0);

    return p == MAP_FAILED ? NULL : p;
}
void plat_munmap(void *p, size_t n) { munmap(p, n); }
uint64_t plat_timer_read(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ull + t.tv_nsec;
}

/* serial EEPROMs: empty */
static void *nmc_init(const device_t *d) { static int x; return &x; }
const device_t nmc93cxx_device = { .name = "93Cxx", .internal_name = "nmc93cxx", .init = nmc_init };
bool nmc93cxx_eeprom_read(void *p) { return true; }
void nmc93cxx_eeprom_write(void *p, bool c, bool k, bool d) { }

/* ---- threads ---------------------------------------------------------------------- */

struct ev { pthread_mutex_t m; pthread_cond_t c; int set; };
struct th { pthread_t t; void (*f)(void *); void *p; };

static void *th_run(void *a) { struct th *t = a; t->f(t->p); return NULL; }
thread_t *thread_create_named(void (*f)(void *), void *p, const char *n)
{
    struct th *t = calloc(1, sizeof(*t));

    t->f = f;
    t->p = p;
    pthread_create(&t->t, NULL, th_run, t);
    return (thread_t *) t;
}
int thread_wait(thread_t *a) { struct th *t = (struct th *) a; int r = pthread_join(t->t, NULL); free(t); return r; }
event_t *thread_create_event(void)
{
    struct ev *e = calloc(1, sizeof(*e));

    pthread_mutex_init(&e->m, NULL);
    pthread_cond_init(&e->c, NULL);
    return (event_t *) e;
}
void thread_set_event(event_t *a)
{
    struct ev *e = (struct ev *) a;

    pthread_mutex_lock(&e->m);
    e->set = 1;
    pthread_cond_broadcast(&e->c);
    pthread_mutex_unlock(&e->m);
}
void thread_reset_event(event_t *a)
{
    struct ev *e = (struct ev *) a;

    pthread_mutex_lock(&e->m);
    e->set = 0;
    pthread_mutex_unlock(&e->m);
}
int thread_wait_event(event_t *a, int timeout)
{
    struct ev *e = (struct ev *) a;
    struct timespec t;
    int r = 0;

    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += (timeout % 1000) * 1000000l;
    t.tv_sec += timeout / 1000 + t.tv_nsec / 1000000000l;
    t.tv_nsec %= 1000000000l;
    pthread_mutex_lock(&e->m);
    while (!e->set && !r)
        r = timeout < 0 ? pthread_cond_wait(&e->c, &e->m) : pthread_cond_timedwait(&e->c, &e->m, &t);
    pthread_mutex_unlock(&e->m);
    return r != 0;
}
void thread_destroy_event(event_t *a) { free(a); }
mutex_t *thread_create_mutex(void)
{
    pthread_mutex_t *m = malloc(sizeof(*m));
    pthread_mutexattr_t at;

    pthread_mutexattr_init(&at);
    pthread_mutexattr_settype(&at, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &at);
    return (mutex_t *) m;
}
void thread_close_mutex(mutex_t *m) { free(m); }
int thread_wait_mutex(mutex_t *m) { return m && !pthread_mutex_lock((pthread_mutex_t *) m); }
int thread_release_mutex(mutex_t *m) { return m && !pthread_mutex_unlock((pthread_mutex_t *) m); }

/* ---- devices and their settings --------------------------------------------------- */

static const device_t *cur;
static char opts[512];

static const char *opt(const char *name)
{
    static char v[64];
    const char *p = opts;
    size_t n = strlen(name);

    while (*p) {
        if (!strncmp(p, name, n) && p[n] == '=') {
            size_t i = 0;

            for (p += n + 1; *p && *p != ';' && i < sizeof(v) - 1;)
                v[i++] = *p++;
            v[i] = 0;
            return v;
        }
        while (*p && *p != ';')
            p++;
        if (*p)
            p++;
    }
    return NULL;
}

static const device_config_t *conf(const char *name)
{
    const device_config_t *c;

    for (c = cur ? cur->config : NULL; c && c->type != -1 && c->name; c++)
        if (!strcmp(c->name, name))
            return c;
    return NULL;
}

int device_get_config_int(const char *name)
{
    const char *o = opt(name);
    const device_config_t *c = conf(name);

    if (o)
        return strtol(o, NULL, 0);
    if (!strcmp(name, "recompiler"))
        return 1;
    return c ? c->default_int : 0;
}

const char *device_get_config_string(const char *name)
{
    const char *o = opt(name);
    const device_config_t *c = conf(name);

    return o ? strdup(o) : c && c->default_string ? c->default_string : "";
}

int device_get_instance(void) { return 0; }
const char *device_get_bios_file(const device_t *d, const char *n, unsigned int i) { return "gpuwin"; }
uint32_t device_get_bios_local(const device_t *d, const char *n)
{
    const device_config_t *c = d ? d->config : NULL;
    int i;

    for (; c && c->type != -1 && c->name; c++)
        if (c->type == CONFIG_BIOS)
            for (i = 0; i < 32 && c->bios[i].name; i++)
                if (c->bios[i].internal_name && !strcmp(c->bios[i].internal_name, n))
                    return c->bios[i].local;
    return 0;
}
uint64_t device_get_bios_flags(const device_t *d, const char *n) { return 0; }

static void *add(const device_t *d, void *params)
{
    const device_t *old = cur;
    void *p;

    cur = d;
    p = params ? d->init_ext(d, params) : d->init(d);
    cur = old;
    return p;
}
void *device_add(const device_t *d) { return add(d, NULL); }
void *device_add_params(const device_t *d, void *params) { return add(d, params); }
void *device_add_inst(const device_t *d, int inst) { return add(d, NULL); }
void *device_add_inst_params(const device_t *d, int inst, void *params) { return add(d, params); }

/* ---- memory ----------------------------------------------------------------------- */

#define MAPS 64
static mem_mapping_t *maps[MAPS];
static int nmaps;

static int map_id(mem_mapping_t *m)
{
    int i;

    for (i = 0; i < nmaps; i++)
        if (maps[i] == m)
            return i;
    if (nmaps == MAPS)
        fatal("gwx-86box: too many memory mappings\n");
    maps[nmaps] = m;
    return nmaps++;
}

static void map_show(mem_mapping_t *m)
{
    int id = map_id(m);

    host.map(id, m->base, m->size, m->enable && m->size && !(m->flags & MEM_MAPPING_IS_ROM));
}

void mem_mapping_set(mem_mapping_t *m, uint32_t base, uint32_t size,
                     uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                     void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *),
                     void (*wl)(uint32_t, uint32_t, void *), uint8_t *exec, uint32_t fl, void *priv)
{
    m->enable = size != 0;
    m->base = base;
    m->size = size;
    m->mask = m->base_ignore = 0xffffffff;
    m->read_b = rb; m->read_w = rw; m->read_l = rl;
    m->write_b = wb; m->write_w = ww; m->write_l = wl;
    m->exec = exec;
    m->flags = fl;
    m->priv = priv;
    map_show(m);
}
void mem_mapping_add(mem_mapping_t *m, uint32_t base, uint32_t size,
                     uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                     void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *),
                     void (*wl)(uint32_t, uint32_t, void *), uint8_t *exec, uint32_t fl, void *priv)
{
    mem_mapping_set(m, base, size, rb, rw, rl, wb, ww, wl, exec, fl, priv);
}
void mem_mapping_set_handler(mem_mapping_t *m, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                             uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *),
                             void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{
    m->read_b = rb; m->read_w = rw; m->read_l = rl;
    m->write_b = wb; m->write_w = ww; m->write_l = wl;
}
void mem_mapping_set_p(mem_mapping_t *m, void *p) { m->priv = p; }
void mem_mapping_set_addr(mem_mapping_t *m, uint32_t base, uint32_t size)
{
    if (m->enable && m->base == base && m->size == size)
        return;
    m->enable = 1;
    m->base = base;
    m->size = size;
    map_show(m);
}
void mem_mapping_set_base_ignore(mem_mapping_t *m, uint32_t v) { m->base_ignore = v; }
void mem_mapping_set_mask(mem_mapping_t *m, uint32_t v) { m->mask = v; }
void mem_mapping_set_exec(mem_mapping_t *m, uint8_t *e) { m->exec = e; }
void mem_mapping_disable(mem_mapping_t *m) { if (m->enable) { m->enable = 0; map_show(m); } }
void mem_mapping_enable(mem_mapping_t *m) { if (!m->enable) { m->enable = 1; map_show(m); } }

uint32_t gwxb_mem_read(int id, uint32_t ofs, unsigned size)
{
    mem_mapping_t *m = maps[id];
    uint32_t a = m->base + ofs, v = 0;
    unsigned i;

    if (size == 4 && m->read_l)
        return m->read_l(a, m->priv);
    if (size == 4)
        return gwxb_mem_read(id, ofs, 2) | gwxb_mem_read(id, ofs + 2, 2) << 16;
    if (size == 2 && m->read_w)
        return m->read_w(a, m->priv);
    for (i = 0; i < size; i++)
        v |= (uint32_t) (m->read_b ? m->read_b(a + i, m->priv) : 0xff) << (i * 8);
    return v;
}

void gwxb_mem_write(int id, uint32_t ofs, uint32_t v, unsigned size)
{
    mem_mapping_t *m = maps[id];
    uint32_t a = m->base + ofs;
    unsigned i;

    if (size == 4 && m->write_l)
        m->write_l(a, v, m->priv);
    else if (size == 4) {
        gwxb_mem_write(id, ofs, v & 0xffff, 2);
        gwxb_mem_write(id, ofs + 2, v >> 16, 2);
    } else if (size == 2 && m->write_w)
        m->write_w(a, v, m->priv);
    else
        for (i = 0; i < size; i++)
            if (m->write_b)
                m->write_b(a + i, v >> (i * 8), m->priv);
}

uint32_t mem_readl_phys(uint32_t a) { uint32_t v = 0; host.dma(a, &v, 4, 0); return v; }
uint16_t mem_readw_phys(uint32_t a) { uint16_t v = 0; host.dma(a, &v, 2, 0); return v; }
uint8_t mem_readb_phys(uint32_t a) { uint8_t v = 0; host.dma(a, &v, 1, 0); return v; }
void mem_writel_phys(uint32_t a, uint32_t v) { host.dma(a, &v, 4, 1); }
void dma_bm_read(uint32_t a, uint8_t *d, uint32_t n, int t) { host.dma(a, d, n, 0); }
void dma_bm_write(uint32_t a, const uint8_t *d, uint32_t n, int t) { host.dma(a, (void *) d, n, 1); }

/* the video BIOS is GPUWIN's, a PCI option ROM of the QEMU device */
int rom_present(const char *fn) { return 1; }
int rom_init(rom_t *r, const char *fn, uint32_t a, int size, int mask, int ofs, uint32_t fl)
{
    r->rom = malloc(size);
    memset(r->rom, 0xff, size);
    r->sz = size;
    r->mask = mask;
    mem_mapping_add(&r->mapping, a, size, rom_read, rom_readw, rom_readl, NULL, NULL, NULL, r->rom,
                    MEM_MAPPING_IS_ROM, r);
    return 0;
}
int rom_init_interleaved(rom_t *r, const char *l, const char *h, uint32_t a, int size, int mask, int ofs, uint32_t fl)
{
    return rom_init(r, l, a, size, mask, ofs, fl);
}
uint8_t rom_read(uint32_t a, void *p) { rom_t *r = p; return r->rom[a & r->mask]; }
uint16_t rom_readw(uint32_t a, void *p) { return rom_read(a, p) | rom_read(a + 1, p) << 8; }
uint32_t rom_readl(uint32_t a, void *p) { return rom_readw(a, p) | (uint32_t) rom_readw(a + 2, p) << 16; }

/* ---- ports ------------------------------------------------------------------------ */

#define IOS 512
static struct io {
    int used;
    uint32_t base, size;
    uint8_t (*inb)(uint16_t, void *); uint16_t (*inw)(uint16_t, void *); uint32_t (*inl)(uint16_t, void *);
    void (*outb)(uint16_t, uint8_t, void *); void (*outw)(uint16_t, uint16_t, void *);
    void (*outl)(uint16_t, uint32_t, void *);
    void *priv;
} ios[IOS];

void io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                   uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
                   void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    int i;

    for (i = 0; i < IOS && ios[i].used; i++)
        ;
    if (i == IOS)
        fatal("gwx-86box: too many port handlers\n");
    ios[i] = (struct io) { 1, base, size, inb, inw, inl, outb, outw, outl, priv };
    host.io(i, base, size, 1);
}
void io_removehandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *),
                      uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
                      void (*outb)(uint16_t, uint8_t, void *), void (*outw)(uint16_t, uint16_t, void *),
                      void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    int i;

    for (i = 0; i < IOS; i++) {
        struct io *o = &ios[i];

        if (o->used && o->base == base && o->size == size && o->priv == priv && o->inb == inb && o->inw == inw &&
            o->inl == inl && o->outb == outb && o->outw == outw && o->outl == outl) {
            o->used = 0;
            host.io(i, base, size, 0);
        }
    }
}

static struct io *io_find(uint16_t port, int write)
{
    int i;

    for (i = 0; i < IOS; i++)
        if (ios[i].used && port >= ios[i].base && port < ios[i].base + ios[i].size &&
            (write ? ios[i].outb || ios[i].outw || ios[i].outl : ios[i].inb || ios[i].inw || ios[i].inl))
            return &ios[i];
    return NULL;
}

uint32_t gwxb_io_read(uint16_t port, unsigned size)
{
    struct io *o = io_find(port, 0);

    if (size == 4)
        return o && o->inl ? o->inl(port, o->priv) : gwxb_io_read(port, 2) | gwxb_io_read(port + 2, 2) << 16;
    if (size == 2)
        return o && o->inw ? o->inw(port, o->priv) : gwxb_io_read(port, 1) | gwxb_io_read(port + 1, 1) << 8;
    return o && o->inb ? o->inb(port, o->priv) : 0xff;
}

void gwxb_io_write(uint16_t port, uint32_t v, unsigned size)
{
    struct io *o = io_find(port, 1);

    if (size == 4) {
        if (o && o->outl) {
            o->outl(port, v, o->priv);
            return;
        }
        gwxb_io_write(port, v & 0xffff, 2);
        gwxb_io_write(port + 2, v >> 16, 2);
    } else if (size == 2) {
        if (o && o->outw) {
            o->outw(port, v, o->priv);
            return;
        }
        gwxb_io_write(port, v & 0xff, 1);
        gwxb_io_write(port + 1, v >> 8, 1);
    } else if (o && o->outb)
        o->outb(port, v, o->priv);
}

/* ---- PCI -------------------------------------------------------------------------- */

static uint8_t (*pr)(int, int, int, void *);
static void (*pw)(int, int, int, uint8_t, void *);
static void *pp;

void pci_add_card(uint8_t t, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *p,
                  uint8_t *slot)
{
    pr = r;
    pw = w;
    pp = p;
    *slot = 2;
}
void pci_irq(uint8_t slot, uint8_t n, int level, int set, uint8_t *st)
{
    if (st && *st == !!set)
        return;
    if (st)
        *st = !!set;
    host.irq(set);
}
void mca_add(uint8_t (*r)(uint16_t, void *), void (*w)(uint16_t, uint8_t, void *), uint8_t (*f)(void *),
             void (*x)(void *), void *p) { }
uint8_t gwxb_pci_read(int reg) { return pr ? pr(0, reg, 1, pp) : 0xff; }
void gwxb_pci_write(int reg, uint8_t v) { if (pw) pw(0, reg, 1, v, pp); }

/* ---- time ------------------------------------------------------------------------- */

static pc_timer_t house;                /* keeps the list of timers from being empty */
static void house_cb(void *p) { timer_advance_u64(&house, 1000000ull * TIMER_USEC); }

uint64_t gwxb_run(uint64_t ns)
{
    int32_t d;

    tsc = ns / 10;
    timer_process();
    d = (int32_t) (timer_target - (uint32_t) tsc);
    return d < 1 ? 10 : (uint64_t) d * 10;
}

/* ---- the picture ------------------------------------------------------------------ */

static struct gwxb_frame fr;
static uint64_t fr_tsc;

void video_blit_memtoscreen_monitor(int x, int y, int w, int h, int mi)
{
    bitmap_t *b = monitors[mi].target_buffer;

    if (mi || w <= 0 || h <= 0)
        return;
    fr.line0 = b->line[y & 2047] + x;
    fr.stride = b->line[1] - b->line[0];
    fr.w = w;
    fr.h = h;
    fr.count++;
    fr.ns = (tsc - fr_tsc) * 10;
    fr_tsc = tsc;
}
void video_blit_complete_monitor(int mi) { }
void gwxb_get_frame(struct gwxb_frame *f) { *f = fr; }
void gwxb_redraw(void) { monitors[0].mon_changeframecount = 2; }

static void video_start(void)
{
    bitmap_t *b;
    int c, d;

    for (c = 0; c < 4; c++)
        for (d = 0; d < 4; d++)
            edatlookup[c][d] = (c & 1 ? 1 : 0) | (d & 1 ? 2 : 0) | (c & 2 ? 0x10 : 0) | (d & 2 ? 0x20 : 0);
    video_6to8 = calloc(4, 256);
    video_8togs = calloc(4, 256);
    video_8to32 = calloc(4, 256);
    video_15to32 = calloc(4, 65536);
    video_16to32 = calloc(4, 65536);
    for (c = 0; c < 256; c++) {
        video_6to8[c] = (c & 0x3f) << 2 | (c & 0x3f) >> 4;
        video_8togs[c] = c | c << 8 | c << 16;
        video_8to32[c] = (c & 0xe0) << 16 | (c & 0x1c) << 11 | (c & 3) << 6;
    }
    for (c = 0; c < 65536; c++) {
        int r = c >> 10 & 31, g = c >> 5 & 31, bl = c & 31;

        video_15to32[c] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (bl << 3 | bl >> 2);
        r = c >> 11 & 31;
        g = c >> 5 & 63;
        video_16to32[c] = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (bl << 3 | bl >> 2);
    }
    b = calloc(1, sizeof(*b));
    b->w = b->h = 2048;
    /* half way from one mode to the next a line can be longer than the picture
     * is wide: room before and behind it, and the lines apart */
    b->dat = calloc(4, (size_t) (2112 + 512) * 4096);
    for (c = 0; c < 2112; c++)
        b->line[c] = b->dat + (size_t) (c + 256) * 4096 + 1024;
    monitors[0].mon_xsize = 640;
    monitors[0].mon_ysize = 480;
    monitors[0].mon_changeframecount = 2;
    monitors[0].target_buffer = b;
    monitors[0].mon_pal_lookup = calloc(4, 256);
    monitors[0].mon_cga_palette = calloc(1, sizeof(int));
    monitors[0].mon_force_resize = 1;
}

/* ---- the adapters ----------------------------------------------------------------- */

#define CARD(n) extern const device_t n;
#include "GWXBCARD.H"
#undef CARD
static const device_t *const cards[] = {
#define CARD(n) &n,
#include "GWXBCARD.H"
#undef CARD
};
#define NCARDS ((int) (sizeof(cards) / sizeof(cards[0])))

static const device_t *card;
static void *card_priv;

void gwxb_list(void (*f)(const char *, const char *))
{
    int i;

    for (i = 0; i < NCARDS; i++)
        f(cards[i]->internal_name, cards[i]->name);
}

/* what a card's BIOS or straps give and 86Box's model leaves out */
static void straps(void)
{
    if (!strcmp(card->internal_name, "virge357_pci"))
        svga_get_pri()->crtc[0x36] |= 1 << 6;   /* 4 MB, as Linux and XFree86 read it */
    if (!strncmp(card->internal_name, "tgui9", 5)) {    /* the memory's size, left for drivers in CR1F */
        svga_t *g = svga_get_pri();

        g->crtc[0x1f] = g->vram_max >= 4 << 20 ? 0x0f : g->vram_max >= 2 << 20 ? 0x07 : 0x03;
    }
    if (!strcmp(card->internal_name, "productiva_g100") || !strncmp(card->internal_name, "g4", 2) ||
        !strncmp(card->internal_name, "g5", 2))
        gwxb_pci_write(0x41, gwxb_pci_read(0x41) | 0x10);       /* memory 64 bits wide: the line offset's unit */
}

int gwxb_open(const char *name, const char *o, const struct gwxb_host *h)
{
    int i;

    for (i = 0; i < NCARDS && strcmp(cards[i]->internal_name, name); i++)
        ;
    if (i == NCARDS)
        return -1;
    host = *h;
    snprintf(opts, sizeof(opts), "%s", o ? o : "");
    TIMER_USEC = (uint64_t) (cpuclock / 1000000.0 * (double) (1ull << 32));
    VGACONST1 = (uint64_t) (cpuclock / 25175000.0 * (double) (1ull << 32));
    VGACONST2 = (uint64_t) (cpuclock / 28322000.0 * (double) (1ull << 32));
    timer_init();
    timer_add(&house, house_cb, NULL, 1);
    video_start();
    card = cards[i];
    card_priv = device_add(card);
    if (card_priv && card->speed_changed)
        card->speed_changed(card_priv);
    if (card_priv)
        straps();
    return card_priv ? 0 : -2;
}

void gwxb_reset(void)
{
    if (card && card->reset)
        card->reset(card_priv);
    if (card_priv)
        straps();
}
