/*
 * GPUWIN GWDRM - the DRM device of an adapter for user-mode drivers.
 *
 * Mesa's drivers talk to the kernel through a DRM file: open, ioctl, mmap
 * and close (libdrm). GWDRM gives the OS front-ends the same four calls on
 * the driver's own file operations, so the front-ends only carry the
 * requests from the process (a control device on NT, DeviceIoControl to
 * the VxD on Windows 9x) and map the pages a mapping resolves to.
 *
 * Files open the render node: what Mesa uses, and it never makes the
 * process DRM master, so GWKMS keeps the display.
 *
 * Mappings: Linux maps a DRM file's pages lazily through the VMA's fault
 * handler. GWDRM runs the driver's mmap and then the fault handler for
 * every page at once; the driver inserts each page's frame number
 * (vmf_insert_pfn and relatives, LKPIMM.H), and the front-end maps those
 * frames into the process. The mapping holds what Linux's VMA holds (a
 * reference on the object) until it is unmapped or the file closes.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/fb.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <linux/pci.h>
#include "GWKMS.H"
#include "GWDRM.H"
#include "GWCORE.H"
#include "GWGLUE.H"

extern void (*lkpi_on_stuck)(void);      /* LKPISCH.C */

struct gwdrm_map {
	struct list_head link;
	struct vm_area_struct vma;
	struct mm_struct mm;
	unsigned long pfns[];
};

struct gwdrm_file {
	struct file filp;
	struct inode inode;
	struct drm_device *dev;
	struct list_head maps;
};

/* where GWDRM's VMAs start: any page-aligned address works, the driver
 * only takes offsets from it */
#define GWDRM_VA 0x10000UL

int gwdrm_open(struct fb_info *info, struct gwdrm_file **out)
{
	struct drm_device *dev = gwkms_drm(info);
	struct drm_minor *minor;
	struct gwdrm_file *f;
	int r;

	*out = NULL;
	if (!dev || !dev->driver->fops || !dev->driver->fops->open || !dev->driver->fops->unlocked_ioctl)
		return -ENODEV;
	minor = dev->render ? dev->render : dev->primary;
	if (!minor)
		return -ENODEV;
	f = kzalloc(sizeof(*f), GFP_KERNEL);
	if (!f)
		return -ENOMEM;
	INIT_LIST_HEAD(&f->maps);
	f->dev = dev;
	f->inode.i_rdev = MKDEV(DRM_MAJOR, minor->index);
	f->inode.i_mapping = &f->inode.i_data;
	f->filp.f_op = dev->driver->fops;
	f->filp.f_inode = &f->inode;
	f->filp.f_mapping = &f->inode.i_data;
	f->filp.f_flags = O_RDWR;
	f->filp.f_mode = FMODE_READ | FMODE_WRITE;
	atomic_long_set(&f->filp.f_count, 1);
	mutex_init(&f->filp.f_pos_lock);
	r = f->filp.f_op->open(&f->inode, &f->filp);
	lkpi_sched_drain();
	if (r) {
		kfree(f);
		return r;
	}
	*out = f;
	return 0;
}

long gwdrm_ioctl(struct gwdrm_file *f, unsigned int cmd, void *arg)
{
	long r = f->filp.f_op->unlocked_ioctl(&f->filp, cmd, (unsigned long)arg);

	lkpi_sched_drain();
	return r;
}

static void gwdrm_unmap_one(struct gwdrm_map *m)
{
	list_del(&m->link);
	if (m->vma.vm_ops && m->vma.vm_ops->close)
		m->vma.vm_ops->close(&m->vma);
	/* the mapping's file reference: the DRM file's, or the file the driver
	 * put in its place (vma_set_file: i915's mmap singleton) */
	fput(m->vma.vm_file);
	kfree(m);
}

/* whether a frame lies in one of the device's PCI memory apertures */
static bool gwdrm_aperture(struct drm_device *dev, unsigned long pfn)
{
	struct pci_dev *pdev = dev->dev && dev_is_pci(dev->dev) ? to_pci_dev(dev->dev) : NULL;
	resource_size_t a = (resource_size_t)pfn << PAGE_SHIFT;
	int i;

	for (i = 0; pdev && i < PCI_STD_NUM_BARS; i++)
		if ((pci_resource_flags(pdev, i) & IORESOURCE_MEM) && pci_resource_len(pdev, i) &&
		    a >= pci_resource_start(pdev, i) && a <= pci_resource_end(pdev, i))
			return true;
	return false;
}

int gwdrm_map(struct gwdrm_file *f, u64 offset, unsigned long size, struct gwdrm_map **out,
	      const unsigned long **pfns, unsigned int *flags)
{
	unsigned int io = 0;
	unsigned long n = (size + PAGE_SIZE - 1) >> PAGE_SHIFT, i;
	struct gwdrm_map *m;
	int r;

	*out = NULL;
	if (!n || (offset & (PAGE_SIZE - 1)) || n > (0x7fffffffUL - GWDRM_VA) >> PAGE_SHIFT ||
	    !f->filp.f_op->mmap)
		return -EINVAL;
	m = kzalloc(sizeof(*m) + n * sizeof(m->pfns[0]), GFP_KERNEL);
	if (!m)
		return -ENOMEM;
	for (i = 0; i < n; i++)
		m->pfns[i] = ~0UL;
	m->vma.vm_start = GWDRM_VA;
	m->vma.vm_end = GWDRM_VA + (n << PAGE_SHIFT);
	m->vma.vm_pgoff = (unsigned long)(offset >> PAGE_SHIFT);
	m->vma.vm_flags = VM_READ | VM_WRITE | VM_SHARED | VM_MAYREAD | VM_MAYWRITE;
	m->vma.vm_file = get_file(&f->filp);
	m->vma.lkpi_pfns = m->pfns;
	m->mm.lkpi_vma = &m->vma;
	m->vma.vm_mm = &m->mm;
	m->vma.lkpi_npfn = n;
	r = f->filp.f_op->mmap(&f->filp, &m->vma);
	lkpi_sched_drain();
	if (r) {
		fput(m->vma.vm_file);
		kfree(m);
		return r;
	}
	list_add(&m->link, &f->maps);
	/* the faults Linux would take as the process touches each page */
	for (i = 0; i < n; i++) {
		struct vm_fault vmf;
		vm_fault_t ret;

		if (m->pfns[i] != ~0UL)
			continue;
		if (!m->vma.vm_ops || !m->vma.vm_ops->fault) {
			r = -ENODEV;
			break;
		}
		memset(&vmf, 0, sizeof(vmf));
		vmf.vma = &m->vma;
		vmf.address = m->vma.vm_start + (i << PAGE_SHIFT);
		vmf.pgoff = m->vma.vm_pgoff + i;
		vmf.flags = FAULT_FLAG_WRITE;
		ret = m->vma.vm_ops->fault(&vmf);
		lkpi_sched_drain();
		if (m->pfns[i] == ~0UL && vmf.page && !(ret & VM_FAULT_ERROR))
			m->pfns[i] = page_to_pfn(vmf.page);
		if (m->pfns[i] == ~0UL) {
			printk("GWDRM: page %lu of %lu: fault %x\n", i, n, (unsigned int)ret);
			r = -EFAULT;
			break;
		}
	}
	if (r) {
		gwdrm_unmap_one(m);
		return r;
	}
	for (i = 0; i < n; i++)
		io |= gwdrm_aperture(f->dev, m->pfns[i]) ? 1 : 2;
	*out = m;
	if (pfns)
		*pfns = m->pfns;
	if (flags)
		*flags = io == 1 ? GW_DRM_MAP_IO : io == 3 ? GW_DRM_MAP_MIXED : 0;
	return 0;
}

void gwdrm_unmap(struct gwdrm_file *f, struct gwdrm_map *m)
{
	(void)f;
	if (m) {
		gwdrm_unmap_one(m);
		lkpi_sched_drain();
	}
}

static struct gwdrm_file *gwdrm_closing;

static void gwdrm_stuck(void)
{
	const struct gw_glue *g = gwcore_glue_find(gwdrm_closing->dev->driver->name);

	printk("GWDRM: the GPU does not finish a program's work\n");
	if (g && g->kms_report)
		g->kms_report(&gwdrm_closing->filp);
}

void gwdrm_close(struct gwdrm_file *f)
{
	if (!f)
		return;
	gwdrm_closing = f;
	lkpi_on_stuck = gwdrm_stuck;
	while (!list_empty(&f->maps))
		gwdrm_unmap_one(list_first_entry(&f->maps, struct gwdrm_map, link));
	/* as Linux's filp_close: first the driver lets the GPU finish what the
	 * program queued (amdgpu_flush; at most a second for a program that
	 * ends), or its buffers wait for ever for jobs that are gone */
	if (f->filp.f_op->flush) {
		current->flags |= PF_EXITING;
		f->filp.f_op->flush(&f->filp, NULL);
		current->flags &= ~PF_EXITING;
	}
	if (f->filp.f_op->release)
		f->filp.f_op->release(&f->inode, &f->filp);
	lkpi_sched_drain();
	lkpi_on_stuck = NULL;
	kfree(f);
}
