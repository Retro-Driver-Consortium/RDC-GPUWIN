/*
 * gw-hda: the HD Audio function of graphics cards (QEMU's intel-hda with the PCI IDs of
 * AMD, NVIDIA and Intel Arc) and gw-hdmi-codec, a codec with an HDMI and a DisplayPort
 * output as those cards have it. What a program plays goes to a file (property "file"),
 * samples as they come over the link; a second file, <file>.txt, lists what the driver
 * set: format, stream, channels, infoframe, pin.
 *
 *   -device virtio-vga,addr=3.0,multifunction=on
 *   -device gw-hda-amd,addr=3.1,id=snd -device gw-hdmi-codec,bus=snd.0,file=/tmp/out.raw
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "qemu/osdep.h"
#include "hw/pci/pci.h"
#include "hw/pci/pci_device.h"
#include "hw/core/qdev-properties.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "../audio/intel-hda.h"

#define NIDS 6          /* 0 root, 1 audio group, 2 + 4 converters, 3 HDMI pin, 5 DisplayPort pin */

struct GwCodec {
    HDACodecDevice hda;
    char *file;
    uint32_t vid;
    bool connected;
    FILE *f, *t;
    QEMUTimer *tm;
    int64_t t0;
    uint64_t sent;
    uint32_t stream[NIDS], fmt[NIDS], dig[NIDS], chans[NIDS], pin[NIDS], sel[NIDS], power[NIDS], dipx[NIDS], dipsend[NIDS];
    uint8_t dip[NIDS][32];
    bool run[16];
};
#define TYPE_GW_CODEC "gw-hdmi-codec"
OBJECT_DECLARE_SIMPLE_TYPE(GwCodec, GW_CODEC)

static void gw_note(GwCodec *s, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void gw_note(GwCodec *s, const char *fmt, ...)
{
    va_list ap;

    if (!s->t) {
        return;
    }
    va_start(ap, fmt);
    vfprintf(s->t, fmt, ap);
    va_end(ap);
    fflush(s->t);
}

static uint32_t gw_param(GwCodec *s, uint32_t nid, uint32_t p)
{
    bool conv = nid == 2 || nid == 4, pin = nid == 3 || nid == 5;

    switch (p) {
    case 0x00: return nid ? 0 : s->vid;
    case 0x02: return nid ? 0 : 0x100000;
    case 0x04: return nid == 0 ? 1 << 16 | 1 : nid == 1 ? 2 << 16 | 4 : 0;
    case 0x05: return nid == 1 ? 1 : 0;
    case 0x09: return conv ? 3u << 13 | 1 << 9 | 1 << 4 | 1 : pin ? 4u << 20 | 1 << 9 | 1 << 8 | 1 << 2 | 1 : 0;
    case 0x0A: return conv ? 7u << 17 | 0x7f << 4 : 0;      /* 16, 20, 24 bits; 32 to 192 kHz */
    case 0x0B: return conv ? 5 : 0;
    case 0x0C: return nid == 3 ? 1 << 7 | 1 << 4 | 1 << 2 : nid == 5 ? 1 << 24 | 1 << 4 | 1 << 2 : 0;
    case 0x0E: return pin ? 2 : 0;
    case 0x0F: return 9;
    case 0x12: return pin ? 1u << 31 : 0;
    }
    return 0;
}

static void gw_command(HDACodecDevice *hda, uint32_t nid, uint32_t data)
{
    GwCodec *s = GW_CODEC(hda);
    uint32_t verb = data >> 8 & 0xfff, par = data & 0xff, r = 0;

    if (nid >= NIDS) {
        hda_codec_response(hda, true, 0);
        return;
    }
    if ((data >> 16 & 0xf) == 2) {
        s->fmt[nid] = data & 0xffff;
        gw_note(s, "node %u format %04x\n", nid, s->fmt[nid]);
        hda_codec_response(hda, true, 0);
        return;
    }
    if ((data >> 16 & 0xf) == 3) {
        gw_note(s, "node %u amplifier %04x\n", nid, data & 0xffff);
        hda_codec_response(hda, true, 0);
        return;
    }
    switch (verb) {
    case 0xF00: r = gw_param(s, nid, par); break;
    case 0xF01: r = s->sel[nid]; break;
    case 0x701: s->sel[nid] = par; gw_note(s, "pin %u takes converter %u\n", nid, par); break;
    case 0xF02: r = 0x0402; break;
    case 0xF05: r = s->power[nid] | s->power[nid] << 4; break;
    case 0x705: s->power[nid] = par; break;
    case 0xF06: r = s->stream[nid]; break;
    case 0x706: s->stream[nid] = par; gw_note(s, "node %u stream %u channel %u\n", nid, par >> 4, par & 15); break;
    case 0xF07: r = s->pin[nid]; break;
    case 0x707: s->pin[nid] = par; gw_note(s, "pin %u control %02x\n", nid, par); break;
    case 0xF09: r = (nid == 3 || nid == 5) && s->connected ? 3u << 30 : 0; break;
    case 0xF0D: r = s->dig[nid]; break;
    case 0x70D: s->dig[nid] = par; gw_note(s, "node %u digital %02x\n", nid, par); break;
    case 0xF1C: r = nid == 3 || nid == 5 ? 0x185600F0 : 0; break;
    case 0xF2D: r = s->chans[nid]; break;
    case 0x72D: s->chans[nid] = par; gw_note(s, "node %u channels %u\n", nid, par + 1); break;
    case 0x730: s->dipx[nid] = par & 31; break;
    case 0x731: s->dip[nid][s->dipx[nid]] = par; s->dipx[nid] = (s->dipx[nid] + 1) & 31; break;
    case 0x732:
        s->dipsend[nid] = par;
        if (par == 0xC0) {
            int i;

            gw_note(s, "pin %u infoframe", nid);
            for (i = 0; i < 14; i++) {
                gw_note(s, " %02x", s->dip[nid][i]);
            }
            gw_note(s, "\n");
        }
        break;
    case 0x771: gw_note(s, "pin %u channel allocation %02x\n", nid, par); break;
    }
    hda_codec_response(hda, true, r);
}

static uint32_t gw_bytes_per_s(uint32_t fmt)
{
    static const uint8_t bits[8] = { 1, 2, 4, 4, 4, 0, 0, 0 };
    uint32_t rate = fmt & 1 << 14 ? 44100 : 48000;

    rate = rate * ((fmt >> 11 & 7) + 1) / ((fmt >> 8 & 7) + 1);
    return rate * bits[fmt >> 4 & 7] * ((fmt & 15) + 1);
}

static void gw_timer(void *opaque)
{
    GwCodec *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint8_t buf[256];
    int n;

    for (n = 2; n <= 4; n += 2) {
        uint32_t st = s->stream[n] >> 4;
        uint64_t want;

        if (!st || !s->run[st]) {
            continue;
        }
        want = (uint64_t)(now - s->t0) / 1000 * gw_bytes_per_s(s->fmt[n]) / 1000000;
        while (s->sent + sizeof(buf) <= want) {
            if (!hda_codec_xfer(&s->hda, st, true, buf, sizeof(buf))) {
                break;
            }
            s->sent += sizeof(buf);
            /* silence unless the way to the pin is open */
            if (s->f && s->dig[n] & 1 && s->pin[3 + 2 * 0] & 0x40 && s->sel[3] == (n == 4)) {
                fwrite(buf, 1, sizeof(buf), s->f);
            }
        }
        if (s->f) {
            fflush(s->f);
        }
    }
    timer_mod(s->tm, now + 5 * SCALE_MS);
}

static void gw_stream(HDACodecDevice *hda, uint32_t st, bool running, bool output)
{
    GwCodec *s = GW_CODEC(hda);

    if (!output || st >= 16) {
        return;
    }
    gw_note(s, "stream %u %s\n", st, running ? "runs" : "stops");
    s->run[st] = running;
    s->t0 = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->sent = 0;
    if (running) {
        timer_mod(s->tm, s->t0 + 5 * SCALE_MS);
    } else {
        timer_del(s->tm);
    }
}

static void gw_codec_init(HDACodecDevice *hda, Error **errp)
{
    GwCodec *s = GW_CODEC(hda);

    if (s->file) {
        g_autofree char *t = g_strdup_printf("%s.txt", s->file);

        s->f = fopen(s->file, "wb");
        s->t = fopen(t, "w");
    }
    s->tm = timer_new_ns(QEMU_CLOCK_VIRTUAL, gw_timer, s);
}

static void gw_codec_exit(HDACodecDevice *hda)
{
    GwCodec *s = GW_CODEC(hda);

    timer_free(s->tm);
    if (s->f) {
        fclose(s->f);
    }
    if (s->t) {
        fclose(s->t);
    }
}

static const Property gw_codec_props[] = {
    DEFINE_PROP_STRING("file", GwCodec, file),
    DEFINE_PROP_UINT32("vid", GwCodec, vid, 0x1002AA01),
    DEFINE_PROP_BOOL("connected", GwCodec, connected, true),
};

static void gw_codec_class(ObjectClass *c, const void *data)
{
    HDACodecDeviceClass *k = HDA_CODEC_DEVICE_CLASS(c);

    k->init = gw_codec_init;
    k->exit = gw_codec_exit;
    k->command = gw_command;
    k->stream = gw_stream;
    device_class_set_props(DEVICE_CLASS(c), gw_codec_props);
}

static void gw_hda_class(ObjectClass *c, const void *data)
{
    PCIDeviceClass *k = PCI_DEVICE_CLASS(c);
    uint32_t id = (uint32_t)(uintptr_t)data;

    k->vendor_id = id & 0xffff;
    k->device_id = id >> 16;
}

static const TypeInfo gw_types[] = {
    { .name = TYPE_GW_CODEC, .parent = TYPE_HDA_CODEC_DEVICE, .instance_size = sizeof(GwCodec), .class_init = gw_codec_class },
    { .name = "gw-hda-amd", .parent = "intel-hda", .class_init = gw_hda_class, .class_data = (void *)(uintptr_t)0xAAF01002 },
    { .name = "gw-hda-nv", .parent = "intel-hda", .class_init = gw_hda_class, .class_data = (void *)(uintptr_t)0x10F010DE },
    { .name = "gw-hda-arc", .parent = "intel-hda", .class_init = gw_hda_class, .class_data = (void *)(uintptr_t)0x4F908086 },
};
DEFINE_TYPES(gw_types)
