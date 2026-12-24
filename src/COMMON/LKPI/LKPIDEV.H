/*
 * GPUWIN LKPI - devices, resources, PCI, interrupts, power management.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LKPIDEV_H
#define GPUWIN_LKPIDEV_H

#include <linux/pci_ids.h>
#include <uapi/linux/pci_regs.h>

/* ---- resources ------------------------------------------------------------------- */

#define IORESOURCE_IO 0x00000100
#define IORESOURCE_MEM 0x00000200
#define IORESOURCE_REG 0x00000300
#define IORESOURCE_IRQ 0x00000400
#define IORESOURCE_PREFETCH 0x00002000
#define IORESOURCE_READONLY 0x00004000
#define IORESOURCE_MEM_64 0x00100000
#define IORESOURCE_UNSET 0x20000000
#define IORESOURCE_DISABLED 0x10000000
#define IORESOURCE_ROM_SHADOW (1 << 1)
#define IORESOURCE_TYPE_BITS 0x00001f00

struct resource {
	resource_size_t start;
	resource_size_t end;
	const char *name;
	unsigned long flags;
	unsigned long desc;
	struct resource *parent, *sibling, *child;
};

static inline resource_size_t resource_size(const struct resource *r) { return r->end - r->start + 1; }
static inline unsigned long resource_type(const struct resource *r) { return r->flags & IORESOURCE_TYPE_BITS; }
struct resource *request_mem_region(resource_size_t start, resource_size_t n, const char *name);
void release_mem_region(resource_size_t start, resource_size_t n);
struct resource *request_region(resource_size_t start, resource_size_t n, const char *name);
void release_region(resource_size_t start, resource_size_t n);
#define request_mem_region_exclusive request_mem_region

/* ---- devices ---------------------------------------------------------------------- */

struct device_driver;
struct dev_pm_ops {
	int (*prepare)(struct device *dev);
	void (*complete)(struct device *dev);
	int (*suspend)(struct device *dev);
	int (*resume)(struct device *dev);
	int (*freeze)(struct device *dev);
	int (*thaw)(struct device *dev);
	int (*poweroff)(struct device *dev);
	int (*restore)(struct device *dev);
	int (*suspend_late)(struct device *dev);
	int (*resume_early)(struct device *dev);
	int (*freeze_late)(struct device *dev);
	int (*thaw_early)(struct device *dev);
	int (*poweroff_late)(struct device *dev);
	int (*restore_early)(struct device *dev);
	int (*suspend_noirq)(struct device *dev);
	int (*resume_noirq)(struct device *dev);
	int (*freeze_noirq)(struct device *dev);
	int (*thaw_noirq)(struct device *dev);
	int (*poweroff_noirq)(struct device *dev);
	int (*restore_noirq)(struct device *dev);
	int (*runtime_suspend)(struct device *dev);
	int (*runtime_resume)(struct device *dev);
	int (*runtime_idle)(struct device *dev);
};

struct bus_type;
struct device_driver {
	const char *name;
	const struct bus_type *bus;
	const struct dev_pm_ops *pm;
	struct module *owner;
	int (*probe)(struct device *dev);
	int (*remove)(struct device *dev);
	void (*shutdown)(struct device *dev);
	const void *of_match_table;
};

struct dev_pm_info { pm_message_t power_state; bool can_wakeup; bool is_suspended; bool is_prepared; };

/* sysfs: GPUWIN has no file system view of devices; the files are accepted
 * and never shown */
struct kset;
struct kobj_type;
struct kobject { const char *name; struct kobject *parent; unsigned int state_in_sysfs:1; void *sd;
		 struct kset *kset; const struct kobj_type *ktype; struct list_head entry; };
struct attribute { const char *name; umode_t mode; };
struct file;
struct bin_attribute {
	struct attribute attr;
	size_t size;
	void *private;
	ssize_t (*read)(struct file *, struct kobject *, const struct bin_attribute *, char *, loff_t, size_t);
	ssize_t (*write)(struct file *, struct kobject *, const struct bin_attribute *, char *, loff_t, size_t);
	int (*mmap)(struct file *, struct kobject *, const struct bin_attribute *, struct vm_area_struct *);
};
static inline int sysfs_create_bin_file(struct kobject *k, const struct bin_attribute *a) { (void)k; (void)a; return 0; }
static inline void sysfs_remove_bin_file(struct kobject *k, const struct bin_attribute *a) { (void)k; (void)a; }

struct class;
struct device_type;
struct attribute_group;
struct device_dma_parameters { unsigned int max_segment_size; unsigned long segment_boundary_mask; };
struct device {
	struct kobject kobj;
	struct device *parent;
	dev_t devt;
	const struct bus_type *bus;
	const struct class *class;
	const struct device_type *type;
	const struct attribute_group **groups;
	void (*release)(struct device *dev);
	struct device_dma_parameters *dma_parms;
	unsigned int registered:1;
	struct dev_pm_info power;
	const char *init_name;
	char name[32];
	void *driver_data;
	struct device_driver *driver;
	void *platform_data;
	void *of_node;
	void *fwnode;
	u64 *dma_mask;
	u64 coherent_dma_mask;
	struct list_head devres;
	void *gw;               /* GWOS device handle */
};

/* the device model: devices, classes and sysfs files are recorded and never
 * shown (GPUWIN has no file system view of devices) */
struct attribute_group {
	const char *name;
	umode_t (*is_visible)(struct kobject *, struct attribute *, int);
	umode_t (*is_bin_visible)(struct kobject *, const struct bin_attribute *, int);
	size_t (*bin_size)(struct kobject *, const struct bin_attribute *, int);
	struct attribute **attrs;
	const struct bin_attribute *const *bin_attrs;
};
struct device_attribute {
	struct attribute attr;
	ssize_t (*show)(struct device *dev, struct device_attribute *attr, char *buf);
	ssize_t (*store)(struct device *dev, struct device_attribute *attr, const char *buf, size_t count);
};
struct device_type {
	const char *name;
	const struct attribute_group **groups;
	int (*uevent)(const struct device *dev, void *env);
	char *(*devnode)(const struct device *dev, umode_t *mode, kuid_t *uid, kgid_t *gid);
	void (*release)(struct device *dev);
	const struct dev_pm_ops *pm;
};
struct class {
	const char *name;
	const struct attribute_group **class_groups;
	const struct attribute_group **dev_groups;
	int (*dev_uevent)(const struct device *dev, void *env);
	char *(*devnode)(const struct device *dev, umode_t *mode);
	void (*class_release)(const struct class *class);
	void (*dev_release)(struct device *dev);
	const struct dev_pm_ops *pm;
};
struct class_attribute {
	struct attribute attr;
	ssize_t (*show)(const struct class *class, const struct class_attribute *attr, char *buf);
	ssize_t (*store)(const struct class *class, const struct class_attribute *attr, const char *buf, size_t count);
};
struct class_attribute_string { struct class_attribute attr; char *str; };
#define __ATTR(_name, _mode, _show, _store) { .attr = { .name = __stringify(_name), .mode = (_mode) }, .show = (_show), .store = (_store) }
#define __ATTR_RO(_name) { .attr = { .name = __stringify(_name), .mode = 0444 }, .show = _name##_show }
#define __ATTR_RO_MODE(_name, _mode) { .attr = { .name = __stringify(_name), .mode = (_mode) }, .show = _name##_show }
#define __ATTR_WO(_name) { .attr = { .name = __stringify(_name), .mode = 0200 }, .store = _name##_store }
#define __ATTR_RW(_name) __ATTR(_name, 0644, _name##_show, _name##_store)
#define __ATTR_NULL { .attr = { .name = NULL } }
#define DEVICE_ATTR(_name, _mode, _show, _store) struct device_attribute dev_attr_##_name = __ATTR(_name, _mode, _show, _store)
#define DEVICE_ATTR_RO(_name) struct device_attribute dev_attr_##_name = __ATTR_RO(_name)
#define DEVICE_ATTR_RW(_name) struct device_attribute dev_attr_##_name = __ATTR_RW(_name)
#define DEVICE_ATTR_WO(_name) struct device_attribute dev_attr_##_name = __ATTR_WO(_name)
#define DEVICE_ATTR_ADMIN_RO(_name) struct device_attribute dev_attr_##_name = __ATTR_RO_MODE(_name, 0400)
#define CLASS_ATTR_STRING(_name, _mode, _str) \
	struct class_attribute_string class_attr_##_name = { __ATTR(_name, _mode, NULL, NULL), _str }
#define BIN_ATTR(_name, _mode, _read, _write, _size) struct bin_attribute bin_attr_##_name = \
	{ .attr = { .name = __stringify(_name), .mode = (_mode) }, .read = (_read), .write = (_write), .size = (_size) }
#define BIN_ATTR_RO(_name, _size) const struct bin_attribute bin_attr_##_name = \
	{ .attr = { .name = __stringify(_name), .mode = 0444 }, .read = _name##_read, .size = (_size) }
#define ATTRIBUTE_GROUPS(_name) \
	static const struct attribute_group _name##_group = { .attrs = _name##_attrs }; \
	static const struct attribute_group *_name##_groups[] = { &_name##_group, NULL }
#define BIN_ATTRIBUTE_GROUPS(_name) \
	static const struct attribute_group _name##_group = { .bin_attrs = _name##_attrs }; \
	static const struct attribute_group *_name##_groups[] = { &_name##_group, NULL }
enum kobject_action { KOBJ_ADD, KOBJ_REMOVE, KOBJ_CHANGE, KOBJ_MOVE, KOBJ_ONLINE, KOBJ_OFFLINE, KOBJ_BIND, KOBJ_UNBIND };
#define kobject_uevent_env(k, a, e) 0
#define kobject_uevent(k, a) 0
#define kobject_name(k) ((k)->name)
#define sysfs_create_group(k, g) 0
#define sysfs_remove_group(k, g) do { } while (0)
#define sysfs_create_groups(k, g) 0
#define sysfs_remove_groups(k, g) do { } while (0)
#define sysfs_create_link(k, t, n) 0
#define sysfs_remove_link(k, n) do { } while (0)
#define sysfs_create_file(k, a) 0
#define sysfs_remove_file(k, a) do { } while (0)
#define sysfs_notify(k, d, a) do { } while (0)
#define sysfs_update_group(k, g) 0
int sysfs_emit(char *buf, const char *fmt, ...) __printf(2, 3);
int sysfs_emit_at(char *buf, int at, const char *fmt, ...) __printf(3, 4);
#define device_create_file(d, a) 0
#define device_remove_file(d, a) do { } while (0)
#define device_create_bin_file(d, a) 0
#define device_remove_bin_file(d, a) do { } while (0)
#define class_create_file(c, a) 0
#define class_remove_file(c, a) do { } while (0)
#define class_register(c) 0
#define class_unregister(c) do { } while (0)
#define class_create(n) ((struct class *)lkpi_class_create(n))
#define class_destroy(c) kfree(c)
void *lkpi_class_create(const char *name);
void device_initialize(struct device *dev);
int device_add(struct device *dev);
void device_del(struct device *dev);
int device_register(struct device *dev);
void device_unregister(struct device *dev);
int dev_set_name(struct device *dev, const char *fmt, ...) __printf(2, 3);
#define device_is_registered(d) ((d)->registered)
#define device_rename(d, n) 0
#define device_create(c, p, dv, data, fmt, ...) ((struct device *)ERR_PTR(-ENOSYS))
#define device_destroy(c, dv) do { } while (0)
#define device_link_add(c, s, f) ((void *)NULL)
#define device_link_del(l) do { } while (0)
#define device_link_remove(c, s) do { } while (0)
#define device_find_child(p, d, m) ((struct device *)NULL)
#define device_for_each_child(p, d, f) 0
#define bus_for_each_dev(b, s, d, f) 0
#define dev_to_node(d) (-1)
#define set_dev_node(d, n) do { } while (0)
#define dev_fwnode(d) ((d)->fwnode)
#define device_property_present(d, p) false
#define device_property_read_u32(d, p, v) (-EINVAL)
#define device_match_of_node(d, n) 0
#define kobject_get(k) (k)
#define kobject_put(k) do { } while (0)
struct component_ops {
	int (*bind)(struct device *comp, struct device *master, void *master_data);
	void (*unbind)(struct device *comp, struct device *master, void *master_data);
};
#define component_add(d, o) 0
#define component_add_typed(d, o, t) 0
#define component_del(d, o) do { } while (0)
#define devres_open_group(d, id, g) ((void *)1)
#define devres_close_group(d, id) do { } while (0)
#define devres_release_group(d, id) 0
#define devres_remove_group(d, id) do { } while (0)
#define devm_add_action(d, a, p) devm_add_action_or_reset(d, a, p)
#define devm_remove_action(d, a, p) do { } while (0)
#define devm_release_action(d, a, p) (a)(p)
#define dev_is_platform(d) 0

#define kobj_to_dev(k) container_of(k, struct device, kobj)
struct fwnode_handle { const void *ops; struct device *dev; struct fwnode_handle *secondary; };
struct device_node;
struct of_endpoint { unsigned int port, id; const struct device_node *local_node; };
#define of_fwnode_handle(n) ((struct fwnode_handle *)NULL)
#define to_of_node(f) ((struct device_node *)NULL)
#define fwnode_handle_put(f) do { } while (0)
#define fwnode_handle_get(f) (f)
#define of_node_get(n) (n)

static inline void *dev_get_drvdata(const struct device *d) { return d->driver_data; }
static inline void dev_set_drvdata(struct device *d, void *p) { d->driver_data = p; }
void *devm_kzalloc(struct device *dev, size_t size, gfp_t gfp);
void *devm_kmalloc(struct device *dev, size_t size, gfp_t gfp);
void devm_kfree(struct device *dev, const void *p);
static inline void *devm_kmemdup(struct device *dev, const void *src, size_t len, gfp_t gfp)
{
	void *p = devm_kmalloc(dev, len, gfp);

	if (p)
		memcpy(p, src, len);
	return p;
}
#define devm_kcalloc(d, n, s, f) devm_kzalloc(d, (n) * (s), f)
#define devm_kmalloc_array(d, n, s, f) devm_kmalloc(d, (n) * (s), f)
char *devm_kasprintf(struct device *dev, gfp_t gfp, const char *fmt, ...);
void *devm_ioremap(struct device *dev, resource_size_t offset, resource_size_t size);
#define devm_ioremap_wc devm_ioremap
#define devm_ioremap_uc devm_ioremap
void *devm_ioremap_resource(struct device *dev, const struct resource *res);
struct resource *devm_request_mem_region(struct device *dev, resource_size_t start, resource_size_t n, const char *name);
#define devm_request_region devm_request_mem_region
int devm_add_action_or_reset(struct device *dev, void (*action)(void *), void *data);
#define get_device(d) (d)
#define put_device(d) do { } while (0)
#define device_set_wakeup_capable(d, v) do { } while (0)
#define device_may_wakeup(d) 0

/* ---- power management -------------------------------------------------------------- */

#define PM_EVENT_ON 0x0000
#define PM_EVENT_FREEZE 0x0001
#define PM_EVENT_SLEEP (PM_EVENT_SUSPEND | PM_EVENT_HIBERNATE)
#define PM_EVENT_SUSPEND 0x0002
#define PM_EVENT_HIBERNATE 0x0004
#define PM_EVENT_RESUME 0x0010
#define PM_EVENT_PRETHAW 0x0008
#define PMSG_ON ((pm_message_t){ .event = PM_EVENT_ON })
#define PMSG_FREEZE ((pm_message_t){ .event = PM_EVENT_FREEZE })
#define PMSG_SUSPEND ((pm_message_t){ .event = PM_EVENT_SUSPEND })
#define PMSG_HIBERNATE ((pm_message_t){ .event = PM_EVENT_HIBERNATE })
#define PMSG_RESUME ((pm_message_t){ .event = PM_EVENT_RESUME })
#define SET_SYSTEM_SLEEP_PM_OPS(s, r) .suspend = s, .resume = r, .freeze = s, .thaw = r, .poweroff = s, .restore = r,
#define SYSTEM_SLEEP_PM_OPS(s, r) SET_SYSTEM_SLEEP_PM_OPS(s, r)
#define SET_RUNTIME_PM_OPS(s, r, i) .runtime_suspend = s, .runtime_resume = r, .runtime_idle = i,
#define SIMPLE_DEV_PM_OPS(name, s, r) const struct dev_pm_ops name = { SET_SYSTEM_SLEEP_PM_OPS(s, r) }
#define DEFINE_SIMPLE_DEV_PM_OPS SIMPLE_DEV_PM_OPS
#define pm_sleep_ptr(p) (p)
#define pm_ptr(p) (p)
#define pm_runtime_enable(d) do { } while (0)
#define pm_runtime_disable(d) do { } while (0)
#define pm_runtime_get_sync(d) 0
#define pm_runtime_put(d) 0
#define pm_runtime_put_autosuspend(d) 0

/* ---- PCI --------------------------------------------------------------------------- */

#define PCI_ANY_ID (~0u)
#define DEVICE_COUNT_RESOURCE 17
#define PCI_ROM_RESOURCE 6
#define PCI_NUM_RESOURCES DEVICE_COUNT_RESOURCE
#define PCI_DEVFN(slot, func) ((((slot) & 0x1f) << 3) | ((func) & 0x07))
#define PCI_SLOT(devfn) (((devfn) >> 3) & 0x1f)
#define PCI_FUNC(devfn) ((devfn) & 0x07)

/* the virtio bus's device table (virtio-gpu) */
struct virtio_device_id {
	__u32 device;
	__u32 vendor;
};
#define VIRTIO_DEV_ANY_ID 0xffffffff

struct pci_device_id {
	u32 vendor, device;
	u32 subvendor, subdevice;
	u32 class, class_mask;
	unsigned long driver_data;
	u32 override_only;
};

#define PCI_DEVICE(vend, dev) .vendor = (vend), .device = (dev), .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID
#define PCI_DEVICE_SUB(vend, dev, sv, sd) .vendor = (vend), .device = (dev), .subvendor = (sv), .subdevice = (sd)
#define PCI_DEVICE_CLASS(cls, msk) .class = (cls), .class_mask = (msk), .vendor = PCI_ANY_ID, \
	.device = PCI_ANY_ID, .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID
#define PCI_VDEVICE(vend, dev) .vendor = PCI_VENDOR_ID_##vend, .device = (dev), \
	.subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID, 0, 0

enum pci_bus_speed {
	PCI_SPEED_33MHz = 0x00, PCI_SPEED_66MHz = 0x01,
	PCIE_SPEED_2_5GT = 0x14, PCIE_SPEED_5_0GT = 0x15, PCIE_SPEED_8_0GT = 0x16,
	PCIE_SPEED_16_0GT = 0x17, PCIE_SPEED_32_0GT = 0x18, PCIE_SPEED_64_0GT = 0x19,
	PCI_SPEED_UNKNOWN = 0xff,
};
enum pcie_link_width {
	PCIE_LNK_WIDTH_RESRV = 0x00, PCIE_LNK_X1 = 0x01, PCIE_LNK_X2 = 0x02, PCIE_LNK_X4 = 0x04, PCIE_LNK_X8 = 0x08,
	PCIE_LNK_X12 = 0x0c, PCIE_LNK_X16 = 0x10, PCIE_LNK_X32 = 0x20, PCIE_LNK_WIDTH_UNKNOWN = 0xff,
};
/* the bus speed (radeon, amdgpu: PCIe gen 2/3 when the link allows it) */
struct pci_bus { unsigned char number; struct pci_bus *parent; struct pci_dev *self;
		 unsigned char max_bus_speed, cur_bus_speed; };

struct pci_dev {
	struct pci_bus *bus;
	unsigned int devfn;
	unsigned short vendor;
	unsigned short device;
	unsigned short subsystem_vendor;
	unsigned short subsystem_device;
	unsigned int class;
	u8 revision;
	u8 hdr_type;
	u8 pin;
	u8 pm_cap;              /* power management capability, 0 if none */
	u8 msi_cap, msix_cap;   /* the MSI and MSI-X capabilities (not filled: 0) */
	int irq;
	bool msi_enabled;
	u32 saved_config_space[16];
	bool state_saved;
	bool is_busmaster;
	bool enabled;
	bool foreign;           /* not given to GPUWIN: config space read only */
	u64 dma_mask;
	struct device dev;
	struct resource resource[DEVICE_COUNT_RESOURCE];
	struct pci_driver *driver;
	char slot_name[16];
	struct pci_bus bus_storage;
	struct list_head node;
	void *gw;               /* GWOS PCI handle */
	phys_addr_t rom;        /* a ROM image the platform gave (none) */
	size_t romlen;
	u64 msi_addr_mask;
};
#define to_pci_dev(d) container_of(d, struct pci_dev, dev)
#define dev_is_pci(d) ((d) != NULL)

/* PCI error recovery (AER): the types drivers declare their handlers with;
 * GPUWIN reports no channel errors */
typedef unsigned int pci_channel_state_t;
#define PCI_ERROR_RESPONSE (~0ULL)
#define PCI_SET_ERROR_RESPONSE(val) (*(val) = ((typeof(*(val)))PCI_ERROR_RESPONSE))
#define PCI_POSSIBLE_ERROR(val) ((val) == ((typeof(val))PCI_ERROR_RESPONSE))
enum pci_channel_state { pci_channel_io_normal = 1, pci_channel_io_frozen = 2, pci_channel_io_perm_failure = 3 };
typedef unsigned int pci_ers_result_t;
enum pci_ers_result {
	PCI_ERS_RESULT_NONE = 1, PCI_ERS_RESULT_CAN_RECOVER = 2, PCI_ERS_RESULT_NEED_RESET = 3,
	PCI_ERS_RESULT_DISCONNECT = 4, PCI_ERS_RESULT_RECOVERED = 5, PCI_ERS_RESULT_NO_AER_DRIVER = 6,
};
struct pci_error_handlers {
	pci_ers_result_t (*error_detected)(struct pci_dev *dev, pci_channel_state_t error);
	pci_ers_result_t (*mmio_enabled)(struct pci_dev *dev);
	pci_ers_result_t (*slot_reset)(struct pci_dev *dev);
	void (*reset_prepare)(struct pci_dev *dev);
	void (*reset_done)(struct pci_dev *dev);
	void (*resume)(struct pci_dev *dev);
	void (*cor_error_detected)(struct pci_dev *dev);
};

struct pci_driver {
	const char *name;
	const struct pci_device_id *id_table;
	int (*probe)(struct pci_dev *dev, const struct pci_device_id *id);
	void (*remove)(struct pci_dev *dev);
	int (*suspend)(struct pci_dev *dev, pm_message_t state);
	int (*resume)(struct pci_dev *dev);
	void (*shutdown)(struct pci_dev *dev);
	const struct pci_error_handlers *err_handler;
	const struct attribute_group **dev_groups;
	int (*sriov_configure)(struct pci_dev *dev, int num_vfs);
	struct device_driver driver;
	struct list_head node;
};

int pci_register_driver(struct pci_driver *drv);
void pci_unregister_driver(struct pci_driver *drv);
int lkpi_pci_rescan(void);
/* nonzero: skip this driver for the device */
extern int (*lkpi_pci_probe_hook)(struct pci_dev *pd, struct pci_driver *drv);
#define __pci_register_driver(d, o, n) pci_register_driver(d)
#define module_pci_driver(drv) \
	static int __init drv##_init(void) { return pci_register_driver(&(drv)); } \
	module_init(drv##_init); \
	static void __exit drv##_exit(void) { pci_unregister_driver(&(drv)); } \
	module_exit(drv##_exit)
#define builtin_pci_driver module_pci_driver

int pci_read_config_byte(const struct pci_dev *dev, int where, u8 *val);
int pci_read_config_word(const struct pci_dev *dev, int where, u16 *val);
int pci_read_config_dword(const struct pci_dev *dev, int where, u32 *val);
int pci_write_config_byte(const struct pci_dev *dev, int where, u8 val);
int pci_write_config_word(const struct pci_dev *dev, int where, u16 val);
int pci_write_config_dword(const struct pci_dev *dev, int where, u32 val);
int pci_enable_device(struct pci_dev *dev);
#define pci_enable_device_mem pci_enable_device
#define pcim_enable_device pci_enable_device
void pci_disable_device(struct pci_dev *dev);
void pci_set_master(struct pci_dev *dev);
void pci_clear_master(struct pci_dev *dev);
int pci_request_region(struct pci_dev *dev, int bar, const char *name);
void pci_release_region(struct pci_dev *dev, int bar);
int pci_request_regions(struct pci_dev *dev, const char *name);
void pci_release_regions(struct pci_dev *dev);
#define pcim_request_region(d, b, n) (pci_request_region(d, b, n) == 0)
#define pcim_request_all_regions pci_request_regions
#define pci_request_selected_regions(d, bars, n) pci_request_regions(d, n)
#define pci_release_selected_regions(d, bars) do { } while (0)
void *pci_iomap(struct pci_dev *dev, int bar, unsigned long max);
#define pcim_iomap pci_iomap
#define pci_iomap_wc pci_iomap
#define pci_ioremap_bar(dev, bar) pci_iomap(dev, bar, 0)
#define pci_ioremap_wc_bar(dev, bar) pci_iomap(dev, bar, 0)
void pci_iounmap(struct pci_dev *dev, void *addr);
void *pci_map_rom(struct pci_dev *dev, size_t *size);
int pci_enable_rom(struct pci_dev *dev);
void pci_disable_rom(struct pci_dev *dev);
struct pci_dev *pci_upstream_bridge(struct pci_dev *dev);
void pci_unmap_rom(struct pci_dev *dev, void *rom);
int pci_save_state(struct pci_dev *dev);
void pci_restore_state(struct pci_dev *dev);
struct pci_saved_state;
struct pci_saved_state *pci_store_saved_state(struct pci_dev *dev);
int pci_load_saved_state(struct pci_dev *dev, struct pci_saved_state *state);
int pci_load_and_free_saved_state(struct pci_dev *dev, struct pci_saved_state **state);
#define PCI_D0 0
#define PCI_D1 1
#define PCI_D2 2
#define PCI_D3hot 3
#define PCI_D3cold 4
typedef int pci_power_t;
int pci_set_power_state(struct pci_dev *dev, pci_power_t state);
#define pci_choose_state(d, s) PCI_D3hot
#define pci_enable_wake(d, s, e) 0
struct pci_dev *pci_get_device(unsigned int vendor, unsigned int device, struct pci_dev *from);
struct pci_dev *pci_get_domain_bus_and_slot(int domain, unsigned int bus, unsigned int devfn);
#define pci_get_slot(bus, devfn) pci_get_domain_bus_and_slot(0, (bus)->number, devfn)
#define pci_dev_put(d) do { } while (0)
#define pci_dev_get(d) (d)
const char *pci_name(const struct pci_dev *dev);
int pci_find_capability(struct pci_dev *dev, int cap);
u8 pci_find_next_capability(struct pci_dev *dev, u8 pos, int cap);
int pci_enable_msi(struct pci_dev *dev);
void pci_disable_msi(struct pci_dev *dev);
#define pci_domain_nr(b) 0
#define pci_is_root_bus(b) ((b)->parent == NULL)
#define pci_resource_start(dev, bar) ((dev)->resource[(bar)].start)
#define pci_resource_end(dev, bar) ((dev)->resource[(bar)].end)
#define pci_resource_flags(dev, bar) ((dev)->resource[(bar)].flags)
#define pci_resource_len(dev, bar) \
	((pci_resource_end(dev, bar) == 0) ? 0 : (pci_resource_end(dev, bar) - pci_resource_start(dev, bar) + 1))
static inline void *pci_get_drvdata(struct pci_dev *d) { return dev_get_drvdata(&d->dev); }
static inline void pci_set_drvdata(struct pci_dev *d, void *p) { dev_set_drvdata(&d->dev, p); }
int dma_set_mask(struct device *dev, u64 mask);
int dma_set_coherent_mask(struct device *dev, u64 mask);
#define dma_set_mask_and_coherent dma_set_mask
#define DMA_BIT_MASK(n) (((n) == 64) ? ~0ULL : ((1ULL << (n)) - 1))
void *dma_alloc_coherent(struct device *dev, size_t size, dma_addr_t *handle, gfp_t gfp);
void dma_free_coherent(struct device *dev, size_t size, void *cpu, dma_addr_t handle);

/* ---- interrupts -------------------------------------------------------------------- */

typedef enum irqreturn { IRQ_NONE = 0, IRQ_HANDLED = 1, IRQ_WAKE_THREAD = 2 } irqreturn_t;
#define IRQ_RETVAL(x) ((x) ? IRQ_HANDLED : IRQ_NONE)
typedef irqreturn_t (*irq_handler_t)(int irq, void *dev);
#define IRQF_SHARED 0x00000080
#define IRQF_ONESHOT 0x00002000
int request_irq(unsigned int irq, irq_handler_t handler, unsigned long flags, const char *name, void *dev);
void free_irq(unsigned int irq, void *dev);
#define devm_request_irq(d, i, h, f, n, p) request_irq(i, h, f, n, p)
void disable_irq(unsigned int irq);
void enable_irq(unsigned int irq);
#define synchronize_irq(i) do { } while (0)

/* ---- firmware ------------------------------------------------------------------------ */

struct firmware { size_t size; const u8 *data; void *priv; };
int request_firmware(const struct firmware **fw, const char *name, struct device *dev);
#define request_firmware_direct request_firmware
#define firmware_request_nowarn request_firmware
void release_firmware(const struct firmware *fw);

/* ---- I2C (bit-banged DDC) ----------------------------------------------------------- */

struct i2c_adapter;
struct i2c_msg { u16 addr; u16 flags; u16 len; u8 *buf; };
#define I2C_M_RD 0x0001
struct i2c_algo_bit_data {
	void *data;
	void (*setsda)(void *data, int state);
	void (*setscl)(void *data, int state);
	int (*getsda)(void *data);
	int (*getscl)(void *data);
	int (*pre_xfer)(struct i2c_adapter *);
	void (*post_xfer)(struct i2c_adapter *);
	int udelay;
	int timeout;
};
#define I2C_M_TEN 0x0010
#define I2C_M_RECV_LEN 0x0400
#define I2C_M_NO_RD_ACK 0x0800
#define I2C_M_IGNORE_NAK 0x1000
#define I2C_M_REV_DIR_ADDR 0x2000
#define I2C_M_NOSTART 0x4000
#define I2C_M_STOP 0x8000
#define I2C_FUNC_I2C 0x00000001
#define I2C_FUNC_10BIT_ADDR 0x00000002
#define I2C_FUNC_PROTOCOL_MANGLING 0x00000004
#define I2C_FUNC_SMBUS_PEC 0x00000008
#define I2C_FUNC_NOSTART 0x00000010
#define I2C_FUNC_SMBUS_BLOCK_PROC_CALL 0x00008000
#define I2C_FUNC_SMBUS_QUICK 0x00010000
#define I2C_FUNC_SMBUS_READ_BLOCK_DATA 0x01000000
#define I2C_FUNC_SMBUS_EMUL 0x0eff0008
#define I2C_NAME_SIZE 20
struct i2c_algorithm {
	union {
		int (*xfer)(struct i2c_adapter *adap, struct i2c_msg *msgs, int num);
		int (*master_xfer)(struct i2c_adapter *adap, struct i2c_msg *msgs, int num);
	};
	union {
		int (*xfer_atomic)(struct i2c_adapter *adap, struct i2c_msg *msgs, int num);
		int (*master_xfer_atomic)(struct i2c_adapter *adap, struct i2c_msg *msgs, int num);
	};
	int (*smbus_xfer)(struct i2c_adapter *adap, u16 addr, unsigned short flags, char read_write, u8 command,
			  int size, void *data);
	u32 (*functionality)(struct i2c_adapter *adap);
};
struct i2c_lock_operations {
	void (*lock_bus)(struct i2c_adapter *adap, unsigned int flags);
	int (*trylock_bus)(struct i2c_adapter *adap, unsigned int flags);
	void (*unlock_bus)(struct i2c_adapter *adap, unsigned int flags);
};
#define I2C_LOCK_ROOT_ADAPTER 0x01
#define I2C_LOCK_SEGMENT 0x02
struct i2c_adapter {
	struct module *owner;
	unsigned int class;
	const struct i2c_algorithm *algo;
	void *algo_data;
	const struct i2c_lock_operations *lock_ops;
	struct mutex bus_lock;
	int timeout;
	int retries;
	struct device dev;
	int nr;
	char name[48];
	const void *quirks;
};
extern const struct i2c_algorithm i2c_bit_algo;
int i2c_add_adapter(struct i2c_adapter *adap);
#define i2c_add_numbered_adapter i2c_add_adapter
void i2c_lock_bus(struct i2c_adapter *adap, unsigned int flags);
int i2c_trylock_bus(struct i2c_adapter *adap, unsigned int flags);
void i2c_unlock_bus(struct i2c_adapter *adap, unsigned int flags);
int __i2c_transfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num);
#define i2c_get_adapter(n) ((struct i2c_adapter *)NULL)
#define i2c_put_adapter(a) do { } while (0)
#define i2c_check_functionality(a, f) (((a)->algo && (a)->algo->functionality ? \
	(a)->algo->functionality(a) : I2C_FUNC_I2C) & (f)) == (f)
#define i2c_get_functionality(a) ((a)->algo && (a)->algo->functionality ? (a)->algo->functionality(a) : I2C_FUNC_I2C)
#define i2c_mark_adapter_suspended(a) do { } while (0)
#define i2c_mark_adapter_resumed(a) do { } while (0)
#define i2c_adapter_id(a) ((a)->nr)
#define I2C_CLASS_HWMON (1 << 0)
#define I2C_CLASS_DDC (1 << 3)
static inline void *i2c_get_adapdata(const struct i2c_adapter *a) { return dev_get_drvdata(&a->dev); }
static inline void i2c_set_adapdata(struct i2c_adapter *a, void *d) { dev_set_drvdata(&a->dev, d); }
int i2c_bit_add_bus(struct i2c_adapter *adap);
void i2c_del_adapter(struct i2c_adapter *adap);
int i2c_transfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num);

#endif /* GPUWIN_LKPIDEV_H */
