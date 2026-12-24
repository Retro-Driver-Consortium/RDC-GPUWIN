/*
 * GPUWIN glue for xe: the parts of the driver that serve other devices on
 * the card and are left out of the build (tools/XE.LST): the card
 * management controller's I2C bus (xe_i2c.c, xe_amc.c), the firmware flash
 * (xe_nvm.c), the telemetry devices (xe_vsec.c) and the devices for Linux'
 * mei driver (xe_heci_gsc.c: the graphics security controller).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "xe_device.h"
#include "xe_heci_gsc.h"
#include "xe_i2c.h"
#include "xe_nvm.h"
#include "xe_vsec.h"

int xe_i2c_probe(struct xe_device *xe) { (void)xe; return 0; }
bool xe_i2c_present(struct xe_device *xe) { (void)xe; return false; }
void xe_i2c_irq_handler(struct xe_device *xe, u32 master_ctl) { (void)xe; (void)master_ctl; }
void xe_i2c_irq_postinstall(struct xe_device *xe) { (void)xe; }
void xe_i2c_irq_reset(struct xe_device *xe) { (void)xe; }
void xe_i2c_pm_suspend(struct xe_device *xe) { (void)xe; }
void xe_i2c_pm_resume(struct xe_device *xe, bool d3cold) { (void)xe; (void)d3cold; }
int xe_heci_gsc_init(struct xe_device *xe) { (void)xe; return 0; }
void xe_heci_gsc_irq_handler(struct xe_device *xe, u32 iir) { (void)xe; (void)iir; }
void xe_heci_csc_irq_handler(struct xe_device *xe, u32 iir) { (void)xe; (void)iir; }
int xe_nvm_init(struct xe_device *xe) { (void)xe; return 0; }
void xe_vsec_init(struct xe_device *xe) { (void)xe; }

int xe_pmt_telem_read(struct device *dev, u32 guid, u64 *data, loff_t user_offset, u32 count)
{
	(void)dev; (void)guid; (void)data; (void)user_offset; (void)count;
	return -ENODEV;
}

/* Linux' early quirk finds the stolen memory of chips before Meteor Lake; those are i915's here */
#ifndef GW_WITH_I915
struct resource intel_graphics_stolen_res = DEFINE_RES_MEM(0, 0);
#endif

struct new_utsname *init_utsname(void)
{
	static struct new_utsname u = { "GPUWIN", "", "7.3", "", "" };

	return &u;
}
