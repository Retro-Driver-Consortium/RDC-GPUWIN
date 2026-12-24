/*
 * GPUWIN LKPI - PCI core, resources, interrupts, managed device resources,
 * DMA memory and firmware loading.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "../GWOS/GWOS.H"

static LIST_HEAD(lkpi_pci_devices);
static LIST_HEAD(lkpi_pci_drivers);
static int lkpi_pci_scanned;

/* ---- configuration space -------------------------------------------------------- */

#define PDEV_BUS(d) ((d)->bus->number)

int pci_read_config_byte(const struct pci_dev *dev, int where, u8 *val)
{
	gw_u32 v = 0xff;
	int r = gwos_pci_read(PDEV_BUS(dev), PCI_SLOT(dev->devfn), PCI_FUNC(dev->devfn), where, 1, &v);

	*val = (u8)v;
	return r ? -EIO : 0;
}

int pci_read_config_word(const struct pci_dev *dev, int where, u16 *val)
{
	gw_u32 v = 0xffff;
	int r = gwos_pci_read(PDEV_BUS(dev), PCI_SLOT(dev->devfn), PCI_FUNC(dev->devfn), where, 2, &v);

	*val = (u16)v;
	return r ? -EIO : 0;
}

int pci_read_config_dword(const struct pci_dev *dev, int where, u32 *val)
{
	gw_u32 v = 0xffffffff;
	int r = gwos_pci_read(PDEV_BUS(dev), PCI_SLOT(dev->devfn), PCI_FUNC(dev->devfn), where, 4, &v);

	*val = v;
	return r ? -EIO : 0;
}

int pci_write_config_byte(const struct pci_dev *dev, int where, u8 val)
{
	if (dev->foreign)
		return -EPERM;      /* another driver's device: read only */
	return gwos_pci_write(PDEV_BUS(dev), PCI_SLOT(dev->devfn), PCI_FUNC(dev->devfn), where, 1, val) ? -EIO : 0;
}

int pci_write_config_word(const struct pci_dev *dev, int where, u16 val)
{
	if (dev->foreign)
		return -EPERM;      /* another driver's device: read only */
	return gwos_pci_write(PDEV_BUS(dev), PCI_SLOT(dev->devfn), PCI_FUNC(dev->devfn), where, 2, val) ? -EIO : 0;
}

int pci_write_config_dword(const struct pci_dev *dev, int where, u32 val)
{
	if (dev->foreign)
		return -EPERM;      /* another driver's device: read only */
	return gwos_pci_write(PDEV_BUS(dev), PCI_SLOT(dev->devfn), PCI_FUNC(dev->devfn), where, 4, val) ? -EIO : 0;
}

/* ---- enumeration ------------------------------------------------------------------ */

static void lkpi_pci_size_bars(struct pci_dev *pd)
{
	u16 cmd;
	int i, nbars = pd->hdr_type == 0 ? 6 : 2;

	pci_read_config_word(pd, PCI_COMMAND, &cmd);
	pci_write_config_word(pd, PCI_COMMAND, cmd & ~(PCI_COMMAND_IO | PCI_COMMAND_MEMORY));
	for (i = 0; i < nbars; i++) {
		int reg = PCI_BASE_ADDRESS_0 + i * 4;
		u32 lo, szlo, hi = 0, szhi = 0xffffffff;
		u64 base, size;
		struct resource *r = &pd->resource[i];

		pci_read_config_dword(pd, reg, &lo);
		pci_write_config_dword(pd, reg, 0xffffffff);
		pci_read_config_dword(pd, reg, &szlo);
		pci_write_config_dword(pd, reg, lo);
		if (!szlo || szlo == 0xffffffff)
			continue;
		if (lo & PCI_BASE_ADDRESS_SPACE_IO) {
			base = lo & PCI_BASE_ADDRESS_IO_MASK;
			size = (u16)~(szlo & PCI_BASE_ADDRESS_IO_MASK) + 1;
			r->flags = IORESOURCE_IO;
		} else {
			base = lo & PCI_BASE_ADDRESS_MEM_MASK;
			if ((lo & PCI_BASE_ADDRESS_MEM_TYPE_MASK) == PCI_BASE_ADDRESS_MEM_TYPE_64 && i < nbars - 1) {
				pci_read_config_dword(pd, reg + 4, &hi);
				pci_write_config_dword(pd, reg + 4, 0xffffffff);
				pci_read_config_dword(pd, reg + 4, &szhi);
				pci_write_config_dword(pd, reg + 4, hi);
				base |= (u64)hi << 32;
				r->flags = IORESOURCE_MEM | IORESOURCE_MEM_64;
			} else {
				szhi = 0xffffffff;
				r->flags = IORESOURCE_MEM;
			}
			size = ~((((u64)szhi) << 32) | (szlo & PCI_BASE_ADDRESS_MEM_MASK)) + 1;
			if (lo & PCI_BASE_ADDRESS_MEM_PREFETCH)
				r->flags |= IORESOURCE_PREFETCH;
		}
		r->start = base;
		r->end = base + size - 1;
		r->name = pci_name(pd);
		if (r->flags & IORESOURCE_MEM_64)
			i++;
	}
	if (pd->hdr_type == 0) {
		u32 rom, sz;

		pci_read_config_dword(pd, PCI_ROM_ADDRESS, &rom);
		pci_write_config_dword(pd, PCI_ROM_ADDRESS, PCI_ROM_ADDRESS_MASK);
		pci_read_config_dword(pd, PCI_ROM_ADDRESS, &sz);
		pci_write_config_dword(pd, PCI_ROM_ADDRESS, rom);
		sz &= PCI_ROM_ADDRESS_MASK;
		if (sz) {
			pd->resource[PCI_ROM_RESOURCE].start = rom & PCI_ROM_ADDRESS_MASK;
			pd->resource[PCI_ROM_RESOURCE].end = (rom & PCI_ROM_ADDRESS_MASK) + (~sz + 1) - 1;
			pd->resource[PCI_ROM_RESOURCE].flags = IORESOURCE_MEM | IORESOURCE_READONLY;
		}
	}
	pci_write_config_word(pd, PCI_COMMAND, cmd);
}

static int lkpi_pci_known(unsigned bus, unsigned dev, unsigned fn)
{
	struct pci_dev *pd;

	list_for_each_entry(pd, &lkpi_pci_devices, node)
		if (pd->bus->number == bus && pd->devfn == PCI_DEVFN(dev, fn))
			return 1;
	return 0;
}

static void lkpi_pci_scan(void)
{
	unsigned bus, dev, fn;

	if (lkpi_pci_scanned)
		return;
	lkpi_pci_scanned = 1;
	for (bus = 0; bus < 256; bus++) {
		for (dev = 0; dev < 32; dev++) {
			for (fn = 0; fn < 8; fn++) {
				gw_u32 id, cls, sub, hdr, intr;
				struct pci_dev *pd;

				if (gwos_pci_read(bus, dev, fn, PCI_VENDOR_ID, 4, &id) || (id & 0xffff) == 0xffff ||
				    (id & 0xffff) == 0) {
					if (fn == 0)
						break;
					continue;
				}
				gwos_pci_read(bus, dev, fn, PCI_HEADER_TYPE, 1, &hdr);
				if (gwos_pci_owned(bus, dev, fn) && !lkpi_pci_known(bus, dev, fn)) {
					pd = kzalloc(sizeof(*pd), GFP_KERNEL);
					if (!pd)
						return;
					pd->bus = &pd->bus_storage;
					pd->bus_storage.number = bus;
					pd->devfn = PCI_DEVFN(dev, fn);
					pd->vendor = id & 0xffff;
					pd->device = id >> 16;
					gwos_pci_read(bus, dev, fn, PCI_CLASS_REVISION, 4, &cls);
					pd->class = cls >> 8;
					pd->revision = cls & 0xff;
					pd->hdr_type = hdr & 0x7f;
					if (pd->hdr_type == 0) {
						gwos_pci_read(bus, dev, fn, PCI_SUBSYSTEM_VENDOR_ID, 4, &sub);
						pd->subsystem_vendor = sub & 0xffff;
						pd->subsystem_device = sub >> 16;
					}
					gwos_pci_read(bus, dev, fn, PCI_INTERRUPT_LINE, 2, &intr);
					pd->pin = (intr >> 8) & 0xff;
					pd->irq = gwos_pci_irq(bus, dev, fn);
					if (pd->irq < 0)
						pd->irq = pd->pin ? (int)(intr & 0xff) : 0;
					pd->dma_mask = DMA_BIT_MASK(32);
					pd->dev.dma_mask = &pd->dma_mask;
					snprintf(pd->slot_name, sizeof(pd->slot_name), "0000:%02x:%02x.%u", bus, dev, fn);
					snprintf(pd->dev.name, sizeof(pd->dev.name), "%s", pd->slot_name);
					pd->dev.kobj.name = pd->dev.name;
					INIT_LIST_HEAD(&pd->dev.devres);
					lkpi_pci_size_bars(pd);
					pd->pm_cap = pci_find_capability(pd, PCI_CAP_ID_PM);
					list_add_tail(&pd->node, &lkpi_pci_devices);
				}
				if (fn == 0 && !(hdr & 0x80))
					break;
			}
		}
	}
}

const char *pci_name(const struct pci_dev *dev)
{
	return dev->slot_name;
}

static const struct pci_device_id *lkpi_pci_match(const struct pci_device_id *ids, struct pci_dev *pd)
{
	for (; ids->vendor || ids->subvendor || ids->class_mask; ids++) {
		if ((ids->vendor == PCI_ANY_ID || ids->vendor == pd->vendor) &&
		    (ids->device == PCI_ANY_ID || ids->device == pd->device) &&
		    (ids->subvendor == PCI_ANY_ID || ids->subvendor == pd->subsystem_vendor) &&
		    (ids->subdevice == PCI_ANY_ID || ids->subdevice == pd->subsystem_device) &&
		    !((ids->class ^ pd->class) & ids->class_mask))
			return ids;
	}
	return NULL;
}

/* called right before a driver's probe (GWCORE: glue save hooks); nonzero
 * keeps the driver off the device */
int (*lkpi_pci_probe_hook)(struct pci_dev *pd, struct pci_driver *drv);

int pci_register_driver(struct pci_driver *drv)
{
	struct pci_dev *pd;
	int found = 0, r;

	lkpi_pci_scan();
	if (!drv->driver.name)
		drv->driver.name = drv->name;
	list_add_tail(&drv->node, &lkpi_pci_drivers);
	list_for_each_entry(pd, &lkpi_pci_devices, node) {
		const struct pci_device_id *id;

		if (pd->driver || !drv->id_table)
			continue;
		id = lkpi_pci_match(drv->id_table, pd);
		if (!id)
			continue;
		pd->dev.driver = &drv->driver;
		pd->driver = drv;
		if (lkpi_pci_probe_hook && lkpi_pci_probe_hook(pd, drv)) {
			pd->driver = NULL;
			pd->dev.driver = NULL;
			continue;
		}
		r = drv->probe(pd, id);
		if (r)
			printk(KERN_ERR "GPUWIN: driver %s does not start on %04x:%04x (%d)\n", drv->name, pd->vendor, pd->device, r);
		if (r == 0) {
			found++;
		} else {
			pd->driver = NULL;
			pd->dev.driver = NULL;
		}
	}
	printk(KERN_INFO "GPUWIN: driver %s bound to %d device(s)\n", drv->name, found);
	return 0;
}

/* PCI functions the OS gave GPUWIN after the drivers started (Plug and Play
 * start of a second adapter): add them and offer them to every driver */
int lkpi_pci_rescan(void)
{
	struct pci_driver *drv;
	struct pci_dev *pd;
	int found = 0;

	lkpi_pci_scanned = 0;
	lkpi_pci_scan();
	list_for_each_entry(pd, &lkpi_pci_devices, node) {
		if (pd->driver)
			continue;
		list_for_each_entry(drv, &lkpi_pci_drivers, node) {
			const struct pci_device_id *id = drv->id_table ? lkpi_pci_match(drv->id_table, pd) : NULL;

			if (!id)
				continue;
			pd->dev.driver = &drv->driver;
			pd->driver = drv;
			if (lkpi_pci_probe_hook && lkpi_pci_probe_hook(pd, drv)) {
				pd->driver = NULL;
				pd->dev.driver = NULL;
				continue;
			}
			if (drv->probe(pd, id) == 0) {
				found++;
				break;
			}
			pd->driver = NULL;
			pd->dev.driver = NULL;
		}
	}
	return found;
}

void pci_unregister_driver(struct pci_driver *drv)
{
	struct pci_dev *pd;

	list_for_each_entry(pd, &lkpi_pci_devices, node) {
		if (pd->driver == drv) {
			if (drv->remove)
				drv->remove(pd);
			pd->driver = NULL;
			pd->dev.driver = NULL;
		}
	}
	list_del(&drv->node);
}

/* PCI functions the OS did not give GPUWIN (the host bridge whose
 * registers say how much memory an integrated GPU has): config space to
 * read, no driver binds them */
static LIST_HEAD(lkpi_pci_foreign);

struct pci_dev *pci_get_domain_bus_and_slot(int domain, unsigned int bus, unsigned int devfn)
{
	struct pci_dev *pd;
	gw_u32 id, cls;

	(void)domain;
	lkpi_pci_scan();
	list_for_each_entry(pd, &lkpi_pci_devices, node)
		if (pd->bus->number == bus && pd->devfn == devfn)
			return pd;
	list_for_each_entry(pd, &lkpi_pci_foreign, node)
		if (pd->bus->number == bus && pd->devfn == devfn)
			return pd;
	if (gwos_pci_read(bus, PCI_SLOT(devfn), PCI_FUNC(devfn), PCI_VENDOR_ID, 4, &id) ||
	    (id & 0xffff) == 0xffff || !(id & 0xffff))
		return NULL;
	pd = kzalloc(sizeof(*pd), GFP_KERNEL);
	if (!pd)
		return NULL;
	pd->foreign = true;
	pd->bus = &pd->bus_storage;
	pd->bus_storage.number = bus;
	pd->devfn = devfn;
	pd->vendor = id & 0xffff;
	pd->device = id >> 16;
	gwos_pci_read(bus, PCI_SLOT(devfn), PCI_FUNC(devfn), PCI_CLASS_REVISION, 4, &cls);
	pd->class = cls >> 8;
	pd->revision = cls & 0xff;
	{
		gw_u32 hdr = 0, sub = 0;

		gwos_pci_read(bus, PCI_SLOT(devfn), PCI_FUNC(devfn), PCI_HEADER_TYPE, 1, &hdr);
		pd->hdr_type = hdr & 0x7f;
		if (pd->hdr_type == 0) {        /* i915 tells a virtual PCH by these */
			gwos_pci_read(bus, PCI_SLOT(devfn), PCI_FUNC(devfn), PCI_SUBSYSTEM_VENDOR_ID, 4, &sub);
			pd->subsystem_vendor = sub & 0xffff;
			pd->subsystem_device = sub >> 16;
		}
	}
	snprintf(pd->slot_name, sizeof(pd->slot_name), "0000:%02x:%02x.%u", bus, PCI_SLOT(devfn),
		 PCI_FUNC(devfn));
	INIT_LIST_HEAD(&pd->dev.devres);
	list_add_tail(&pd->node, &lkpi_pci_foreign);
	return pd;
}

/* first the adapters the drivers get, then every other function there is: viafb
 * looks for the memory controller of its chipset */
struct pci_dev *pci_get_device(unsigned int vendor, unsigned int device, struct pci_dev *from)
{
	struct list_head *p = from ? from->node.next : lkpi_pci_devices.next;
	unsigned int bus, devfn;

	lkpi_pci_scan();
	if (!from || !from->foreign) {
		for (; p != &lkpi_pci_devices; p = p->next) {
			struct pci_dev *pd = list_entry(p, struct pci_dev, node);

			if ((vendor == PCI_ANY_ID || pd->vendor == vendor) &&
			    (device == PCI_ANY_ID || pd->device == device))
				return pd;
		}
	}
	if (vendor == PCI_ANY_ID || device == PCI_ANY_ID)       /* a list of everything is for nobody */
		return NULL;
	bus = from && from->foreign ? from->bus->number : 0;
	devfn = from && from->foreign ? from->devfn + 1 : 0;
	for (; bus < 2; bus++, devfn = 0)       /* chipsets are on bus 0, their AGP on bus 1 */
		for (; devfn < 256; devfn++) {
			gw_u32 id, hdr;

			if (gwos_pci_read(bus, PCI_SLOT(devfn), PCI_FUNC(devfn), PCI_VENDOR_ID, 4, &id) ||
			    (id & 0xffff) == 0xffff || !(id & 0xffff)) {
				if (!PCI_FUNC(devfn))
					devfn += 7;
				continue;
			}
			if ((id & 0xffff) == vendor && id >> 16 == device)
				return pci_get_domain_bus_and_slot(0, bus, devfn);
			if (!PCI_FUNC(devfn) && !gwos_pci_read(bus, PCI_SLOT(devfn), 0, PCI_HEADER_TYPE, 1, &hdr) && !(hdr & 0x80))
				devfn += 7;
		}
	return NULL;
}

int pci_enable_device(struct pci_dev *dev)
{
	u16 cmd, want = 0;
	int i;

	for (i = 0; i < PCI_ROM_RESOURCE; i++) {
		if (dev->resource[i].flags & IORESOURCE_IO)
			want |= PCI_COMMAND_IO;
		if (dev->resource[i].flags & IORESOURCE_MEM)
			want |= PCI_COMMAND_MEMORY;
	}
	pci_read_config_word(dev, PCI_COMMAND, &cmd);
	if ((cmd & want) != want)
		pci_write_config_word(dev, PCI_COMMAND, cmd | want);
	dev->enabled = true;
	return 0;
}

void pci_disable_device(struct pci_dev *dev)
{
	dev->enabled = false;
}

void pci_set_master(struct pci_dev *dev)
{
	u16 cmd;

	pci_read_config_word(dev, PCI_COMMAND, &cmd);
	pci_write_config_word(dev, PCI_COMMAND, cmd | PCI_COMMAND_MASTER);
	dev->is_busmaster = true;
}

void pci_clear_master(struct pci_dev *dev)
{
	u16 cmd;

	pci_read_config_word(dev, PCI_COMMAND, &cmd);
	pci_write_config_word(dev, PCI_COMMAND, cmd & ~PCI_COMMAND_MASTER);
	dev->is_busmaster = false;
}

int pci_request_region(struct pci_dev *dev, int bar, const char *name)
{
	(void)name;
	return dev->resource[bar].flags ? 0 : -EINVAL;
}

void pci_release_region(struct pci_dev *dev, int bar)
{
	(void)dev;
	(void)bar;
}

int pci_request_regions(struct pci_dev *dev, const char *name)
{
	(void)dev;
	(void)name;
	return 0;
}

void pci_release_regions(struct pci_dev *dev)
{
	(void)dev;
}

void *pci_iomap(struct pci_dev *dev, int bar, unsigned long max)
{
	struct resource *r = &dev->resource[bar];
	resource_size_t len = resource_size(r);

	if (!r->flags)
		return NULL;
	if (max && len > max)
		len = max;
	if (r->flags & IORESOURCE_IO)       /* a port cookie for ioread/iowrite */
		return r->start < 0x10000 ? (void *)(unsigned long)(PIO_OFFSET + r->start) : NULL;
	return ioremap(r->start, len);
}

void pci_iounmap(struct pci_dev *dev, void *addr)
{
	(void)dev;
	if (GW_IO_PORT(addr))
		return;
	iounmap(addr);
}

void *pci_map_rom(struct pci_dev *dev, size_t *size)
{
	struct resource *r = &dev->resource[PCI_ROM_RESOURCE];
	u32 rom;
	u8 *p;

	if (!r->flags || (!r->start && (dev->class >> 8) == PCI_CLASS_DISPLAY_VGA)) {
		/* the shadowed legacy video BIOS (also when the BIOS gave the
		 * ROM no address, as Linux's pci_fixup_video does) */
		*size = 0x10000;
		return gwos_map_phys(0xc0000, 0x10000, 0);
	}
	*size = 0;
	if (!r->start)
		return NULL;
	pci_read_config_dword(dev, PCI_ROM_ADDRESS, &rom);
	pci_write_config_dword(dev, PCI_ROM_ADDRESS, rom | PCI_ROM_ADDRESS_ENABLE);
	p = ioremap(r->start, resource_size(r));
	*size = p && p[0] == 0x55 && p[1] == 0xaa ? p[2] * 512 : 0;
	return p;
}

void pci_unmap_rom(struct pci_dev *dev, void *rom)
{
	u32 v;

	iounmap(rom);
	pci_read_config_dword(dev, PCI_ROM_ADDRESS, &v);
	pci_write_config_dword(dev, PCI_ROM_ADDRESS, v & ~PCI_ROM_ADDRESS_ENABLE);
}

/* the standard header (64 bytes), as amdgpu's resets restore it */
int pci_save_state(struct pci_dev *dev)
{
	int i;

	for (i = 0; i < 16; i++)
		pci_read_config_dword(dev, i * 4, &dev->saved_config_space[i]);
	dev->state_saved = true;
	return 0;
}

void pci_restore_state(struct pci_dev *dev)
{
	int i;

	if (!dev->state_saved)
		return;
	for (i = 15; i >= 0; i--) {             /* the command register last, as Linux */
		u32 v;

		pci_read_config_dword(dev, i * 4, &v);
		if (v != dev->saved_config_space[i])
			pci_write_config_dword(dev, i * 4, dev->saved_config_space[i]);
	}
}

struct pci_saved_state { u32 config_space[16]; };

struct pci_saved_state *pci_store_saved_state(struct pci_dev *dev)
{
	struct pci_saved_state *s;

	if (!dev->state_saved)
		return NULL;
	s = kmalloc(sizeof(*s), GFP_KERNEL);
	if (s)
		memcpy(s->config_space, dev->saved_config_space, sizeof(s->config_space));
	return s;
}

int pci_load_saved_state(struct pci_dev *dev, struct pci_saved_state *state)
{
	dev->state_saved = false;
	if (!state)
		return 0;
	memcpy(dev->saved_config_space, state->config_space, sizeof(state->config_space));
	dev->state_saved = true;
	return 0;
}

int pci_load_and_free_saved_state(struct pci_dev *dev, struct pci_saved_state **state)
{
	int r = pci_load_saved_state(dev, *state);

	kfree(*state);
	*state = NULL;
	return r;
}

int pci_set_power_state(struct pci_dev *dev, pci_power_t state)
{
	int pm = pci_find_capability(dev, PCI_CAP_ID_PM);
	u16 csr;

	if (!pm)
		return 0;
	pci_read_config_word(dev, pm + PCI_PM_CTRL, &csr);
	csr = (csr & ~PCI_PM_CTRL_STATE_MASK) | (state > PCI_D3hot ? PCI_D3hot : state);
	pci_write_config_word(dev, pm + PCI_PM_CTRL, csr);
	if (state == PCI_D0)
		mdelay(10);
	return 0;
}

/* the next capability cap after the one at pos (virtio has several of one ID) */
u8 pci_find_next_capability(struct pci_dev *dev, u8 pos, int cap)
{
	int ttl = 48;

	pci_read_config_byte(dev, pos + PCI_CAP_LIST_NEXT, &pos);
	while (pos >= 0x40 && ttl--) {
		u8 id, next;

		pos &= ~3;
		pci_read_config_byte(dev, pos + PCI_CAP_LIST_ID, &id);
		if (id == cap)
			return pos;
		pci_read_config_byte(dev, pos + PCI_CAP_LIST_NEXT, &next);
		pos = next;
	}
	return 0;
}

int pci_find_capability(struct pci_dev *dev, int cap)
{
	u16 status;
	u8 pos;
	int ttl = 48;

	pci_read_config_word(dev, PCI_STATUS, &status);
	if (!(status & PCI_STATUS_CAP_LIST))
		return 0;
	pci_read_config_byte(dev, PCI_CAPABILITY_LIST, &pos);
	while (pos >= 0x40 && ttl--) {
		u8 id, next;

		pos &= ~3;
		pci_read_config_byte(dev, pos + PCI_CAP_LIST_ID, &id);
		if (id == cap)
			return pos;
		pci_read_config_byte(dev, pos + PCI_CAP_LIST_NEXT, &next);
		pos = next;
	}
	return 0;
}

int pci_enable_msi(struct pci_dev *dev)
{
	(void)dev;
	return -ENOSYS;  /* INTx is used on every Windows family */
}

void pci_disable_msi(struct pci_dev *dev)
{
	(void)dev;
}

/* ---- DMA ------------------------------------------------------------------------- */

int dma_set_mask(struct device *dev, u64 mask)
{
	if (dev->dma_mask)
		*dev->dma_mask = mask;
	return 0;
}

int dma_set_coherent_mask(struct device *dev, u64 mask)
{
	dev->coherent_dma_mask = mask;
	return 0;
}

void *dma_alloc_coherent(struct device *dev, size_t size, dma_addr_t *handle, gfp_t gfp)
{
	gw_u64 phys = 0;
	void *p;

	(void)dev;
	(void)gfp;
	p = gwos_alloc_contig(size, &phys);
	*handle = phys;
	return p;
}

void dma_free_coherent(struct device *dev, size_t size, void *cpu, dma_addr_t handle)
{
	(void)dev;
	(void)handle;
	gwos_free_contig(cpu, size);
}

/* ---- resources -------------------------------------------------------------------- */

static struct resource lkpi_dummy_res;

/* nobody else is asked, but drivers go on with the range they get back (mgag200, ast) */
struct resource *request_mem_region(resource_size_t start, resource_size_t n, const char *name)
{
	static struct resource got[32];
	static unsigned int at;
	struct resource *r = &got[at++ % ARRAY_SIZE(got)];

	r->start = start;
	r->end = start + n - 1;
	r->name = name;
	r->flags = IORESOURCE_MEM;
	return r;
}

void release_mem_region(resource_size_t start, resource_size_t n)
{
	(void)start;
	(void)n;
}

struct resource *request_region(resource_size_t start, resource_size_t n, const char *name)
{
	return request_mem_region(start, n, name);
}

void release_region(resource_size_t start, resource_size_t n)
{
	release_mem_region(start, n);
}

/* ---- managed resources (released with the device by the front-end) ------------------- */

void *devm_kzalloc(struct device *dev, size_t size, gfp_t gfp)
{
	(void)dev;
	return kzalloc(size, gfp);
}

void *devm_kmalloc(struct device *dev, size_t size, gfp_t gfp)
{
	(void)dev;
	return kmalloc(size, gfp);
}

void devm_kfree(struct device *dev, const void *p)
{
	(void)dev;
	kfree(p);
}

char *devm_kasprintf(struct device *dev, gfp_t gfp, const char *fmt, ...)
{
	va_list ap;
	char *p;
	int n;

	(void)dev;
	va_start(ap, fmt);
	n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	p = kmalloc(n + 1, gfp);
	if (p) {
		va_start(ap, fmt);
		vsnprintf(p, n + 1, fmt, ap);
		va_end(ap);
	}
	return p;
}

void *devm_ioremap(struct device *dev, resource_size_t offset, resource_size_t size)
{
	(void)dev;
	return ioremap(offset, size);
}

void *devm_ioremap_resource(struct device *dev, const struct resource *res)
{
	void *p = devm_ioremap(dev, res->start, resource_size(res));

	return p ? p : ERR_PTR(-ENOMEM);
}

struct resource *devm_request_mem_region(struct device *dev, resource_size_t start, resource_size_t n,
					 const char *name)
{
	(void)dev;
	return request_mem_region(start, n, name);
}

int devm_add_action_or_reset(struct device *dev, void (*action)(void *), void *data)
{
	(void)dev;
	(void)action;
	(void)data;
	return 0;
}

/* ---- interrupts --------------------------------------------------------------------- */

struct lkpi_irq {
	unsigned int irq;
	irq_handler_t handler;
	void *dev;
	void *gw;
	int disabled;
	struct pci_dev *pd;     /* the function the line belongs to, if GPUWIN owns it */
	int route;              /* GW_IRQ_* */
	void *h;                /* GWOS handle of the route */
	volatile int pending;   /* kicked by the route, not yet serviced */
	unsigned long delivered;        /* services the route kicked */
	struct lkpi_irq *next;
};

static struct lkpi_irq *lkpi_irqs;
static const char *const lkpi_route_names[] = { "none", "polling", "INTx", "MSI", "MSI-X" };
static int lkpi_poll_routes;    /* handlers that are polled */

static void lkpi_intx_mask(struct pci_dev *pd, int off)
{
	u16 cmd;

	pci_read_config_word(pd, PCI_COMMAND, &cmd);
	cmd = off ? cmd | PCI_COMMAND_INTX_DISABLE : cmd & ~PCI_COMMAND_INTX_DISABLE;
	pci_write_config_word(pd, PCI_COMMAND, cmd);
}

/*
 * Run the handlers. Without interrupt delivery to the handlers themselves they run
 * whenever LKPI waits and in the service; each reads its own status and returns
 * IRQ_NONE when there is nothing. An INTx route is unmasked again once its handler
 * has run.
 */
void lkpi_irq_poll(void)
{
	static int busy;
	struct lkpi_irq *i;

	if (busy || !lkpi_irqs || !gwos_irq_polled())
		return;
	busy = 1;
	for (i = lkpi_irqs; i; i = i->next) {
		int kicked = i->pending;

		i->pending = 0;
		if (kicked && !i->delivered++)
			printk(KERN_INFO "GPUWIN: %s interrupt %u: first %s message\n", i->pd ? pci_name(i->pd) : "",
			       i->irq, lkpi_route_names[i->route]);
		if (!i->disabled)
			i->handler(i->irq, i->dev);
		if (kicked && i->route == GW_IRQ_INTX && !i->disabled)
			lkpi_intx_mask(i->pd, 0);
	}
	busy = 0;
}

static void lkpi_irq_kick(void *ctx)
{
	struct lkpi_irq *i = ctx;

	i->pending = 1;
	gwos_service_kick();
}

/* PCI 2.3 Interrupt Disable: the bit must hold a written 1 */
static int lkpi_has_intx_disable(struct pci_dev *pd)
{
	u16 cmd, chk;

	pci_read_config_word(pd, PCI_COMMAND, &cmd);
	pci_write_config_word(pd, PCI_COMMAND, cmd | PCI_COMMAND_INTX_DISABLE);
	pci_read_config_word(pd, PCI_COMMAND, &chk);
	pci_write_config_word(pd, PCI_COMMAND, cmd);
	return !!(chk & PCI_COMMAND_INTX_DISABLE);
}


/*
 * The interrupt route, best first: MSI-X, MSI, INTx (only with PCI 2.3 Interrupt
 * Disable, so that the line can be masked until the handler has run in task context),
 * then polling. The device's INTx stays disabled on every route but INTx.
 */
static void lkpi_irq_route(struct lkpi_irq *i)
{
	struct pci_dev *pd = i->pd;
	int max = gwos_irq_max_route();

	i->route = GW_IRQ_POLL;
	if (pd) {
		unsigned b = pd->bus->number, d = PCI_SLOT(pd->devfn), f = PCI_FUNC(pd->devfn);

		lkpi_intx_mask(pd, 1);
		if (max >= GW_IRQ_MSIX && pci_find_capability(pd, PCI_CAP_ID_MSIX) &&
		    !gwos_msi_connect(b, d, f, 1, lkpi_irq_kick, i, &i->h))
			i->route = GW_IRQ_MSIX;
		else if (max >= GW_IRQ_MSI && pci_find_capability(pd, PCI_CAP_ID_MSI) &&
			 !gwos_msi_connect(b, d, f, 0, lkpi_irq_kick, i, &i->h))
			i->route = GW_IRQ_MSI;
		else if (max >= GW_IRQ_INTX && pd->irq > 0 && pd->irq < 255 && lkpi_has_intx_disable(pd) &&
			 !gwos_intx_connect(b, d, f, pd->irq, lkpi_irq_kick, i, &i->h)) {
			i->route = GW_IRQ_INTX;
			lkpi_intx_mask(pd, 0);
		}
	}
	if (i->route == GW_IRQ_POLL && !lkpi_poll_routes++)
		gwos_service_poll(1000);
	printk(KERN_INFO "GPUWIN: %s interrupt %u: %s\n", pd ? pci_name(pd) : "", i->irq,
	       lkpi_route_names[i->route]);
}

static void lkpi_irq_unroute(struct lkpi_irq *i)
{
	if (i->route == GW_IRQ_MSI || i->route == GW_IRQ_MSIX)
		gwos_msi_disconnect(i->h);
	else if (i->route == GW_IRQ_INTX)
		gwos_intx_disconnect(i->h);
	else if (i->route == GW_IRQ_POLL && !--lkpi_poll_routes)
		gwos_service_poll(0);
	if (i->pd)
		lkpi_intx_mask(i->pd, 1);
	i->route = GW_IRQ_NONE;
}

/* connecting and disconnecting go to the system (HAL, MSI library, registry):
 * on its own thread stack, not a task's (lkpi_on_os_stack) */
static void lkpi_irq_route_os(void *ctx)
{
	lkpi_irq_route(ctx);
}

static void lkpi_irq_unroute_os(void *ctx)
{
	lkpi_irq_unroute(ctx);
}

static int lkpi_irq_isr(void *ctx)
{
	struct lkpi_irq *i = ctx;

	if (i->disabled)
		return 0;
	return i->handler(i->irq, i->dev) != IRQ_NONE;
}

int request_irq(unsigned int irq, irq_handler_t handler, unsigned long flags, const char *name, void *dev)
{
	struct lkpi_irq *i = kzalloc(sizeof(*i), GFP_KERNEL);

	(void)name;
	if (!i)
		return -ENOMEM;
	i->irq = irq;
	i->handler = handler;
	i->dev = dev;
	if (gwos_irq_polled()) {
		struct pci_dev *pd;

		/* the handler runs in task context; the route only says when */
		list_for_each_entry(pd, &lkpi_pci_devices, node)
			if (pd->irq == (int)irq && pd->driver && !pd->foreign) {
				i->pd = pd;
				break;
			}
		i->gw = i;
		lkpi_on_os_stack(lkpi_irq_route_os, i);
	} else {
		i->gw = gwos_irq_connect(irq, lkpi_irq_isr, i, !!(flags & IRQF_SHARED));
	}
	if (!i->gw) {
		kfree(i);
		return -EBUSY;
	}
	i->next = lkpi_irqs;
	lkpi_irqs = i;
	return 0;
}

void free_irq(unsigned int irq, void *dev)
{
	struct lkpi_irq **pp = &lkpi_irqs;

	for (; *pp; pp = &(*pp)->next) {
		struct lkpi_irq *i = *pp;

		if (i->irq == irq && i->dev == dev) {
			if (i->gw != i)
				gwos_irq_disconnect(i->gw);
			else
				lkpi_on_os_stack(lkpi_irq_unroute_os, i);
			*pp = i->next;
			kfree(i);
			return;
		}
	}
}

/* the OS lost a route after it was taken (NT 3.1's video port refused the line):
 * those interrupts are polled */
void lkpi_irq_route_lost(int route)
{
	struct lkpi_irq *i;

	for (i = lkpi_irqs; i; i = i->next)
		if (i->route == route) {
			lkpi_on_os_stack(lkpi_irq_unroute_os, i);
			i->route = GW_IRQ_POLL;
			if (!lkpi_poll_routes++)
				gwos_service_poll(1000);
			printk(KERN_INFO "GPUWIN: %s interrupt %u: %s lost, polling\n", i->pd ? pci_name(i->pd) : "",
			       i->irq, lkpi_route_names[route]);
		}
}

/* the route a device's interrupt took (GW_IRQ_*), for the panel */
int lkpi_irq_route_of(unsigned bus, unsigned dev, unsigned fn)
{
	struct lkpi_irq *i;

	for (i = lkpi_irqs; i; i = i->next)
		if (i->pd && i->pd->bus->number == bus && i->pd->devfn == PCI_DEVFN(dev, fn))
			return i->route;
	return GW_IRQ_NONE;
}

void disable_irq(unsigned int irq)
{
	struct lkpi_irq *i;

	for (i = lkpi_irqs; i; i = i->next)
		if (i->irq == irq)
			i->disabled = 1;
}

void enable_irq(unsigned int irq)
{
	struct lkpi_irq *i;

	for (i = lkpi_irqs; i; i = i->next)
		if (i->irq == irq)
			i->disabled = 0;
}

/* ---- firmware ------------------------------------------------------------------------ */

struct lkpi_fw_load {
	const char *name;
	void *data;
	gw_size size;
	int r;
};

static void lkpi_fw_load(void *arg)
{
	struct lkpi_fw_load *l = arg;

	l->r = gwos_load_file(l->name, &l->data, &l->size);
}

int request_firmware(const struct firmware **fw, const char *name, struct device *dev)
{
	struct firmware *f = kzalloc(sizeof(*f), GFP_KERNEL);
	struct lkpi_fw_load l = { .name = name };
	void *data;
	gw_size size;

	(void)dev;
	if (!f)
		return -ENOMEM;
	/* the file system runs on the thread's own stack (lkpi_on_os_stack) */
	lkpi_on_os_stack(lkpi_fw_load, &l);
	data = l.data;
	size = l.size;
	if (l.r) {
		printk(KERN_ERR "GPUWIN: firmware %s not found\n", name);
		kfree(f);
		*fw = NULL;
		return -ENOENT;
	}
	f->data = data;
	f->size = size;
	f->priv = data;
	*fw = f;
	return 0;
}

void release_firmware(const struct firmware *fw)
{
	if (fw) {
		gwos_free_file(fw->priv);
		kfree(fw);
	}
}

int pci_enable_rom(struct pci_dev *dev)
{
	u32 rom;

	if (!dev->resource[PCI_ROM_RESOURCE].flags)
		return -ENODEV;
	pci_read_config_dword(dev, PCI_ROM_ADDRESS, &rom);
	pci_write_config_dword(dev, PCI_ROM_ADDRESS, rom | PCI_ROM_ADDRESS_ENABLE);
	return 0;
}

void pci_disable_rom(struct pci_dev *dev)
{
	u32 rom;

	if (!dev->resource[PCI_ROM_RESOURCE].flags)
		return;
	pci_read_config_dword(dev, PCI_ROM_ADDRESS, &rom);
	pci_write_config_dword(dev, PCI_ROM_ADDRESS, rom & ~PCI_ROM_ADDRESS_ENABLE);
}

/* the bridge above the device (the root port of a PCIe GPU) */
struct pci_dev *pci_upstream_bridge(struct pci_dev *dev)
{
	return dev->bus && dev->bus->self ? dev->bus->self : NULL;
}
