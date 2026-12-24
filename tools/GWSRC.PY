#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# GWSRC.PY - source lists of the GPUWIN core and of each ported Linux driver
# set, shared by every build script (bare-metal tests, NT, 9x, 3.x, WDDM).

import os
import shutil
import subprocess
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

# fbdev core files every fbdev driver needs
FBCORE = ["drivers/video/fbdev/core/" + f for f in
          ("modedb.c", "fbmon.c", "fbcvt.c", "fbcmap.c",
           "cfbfillrect.c", "cfbcopyarea.c", "cfbimgblt.c", "fb_ddc.c")]

# GPUWIN code only DRM driver sets build (it includes kept DRM-only headers):
# LKPI's DRM-only parts and GWKMS, GPUWIN's DRM client (drm_client_setup)
DRMLKPI = ["src/COMMON/LKPI/LKPIDRM.C", "src/COMMON/CORE/GWKMS.C", "src/COMMON/CORE/GWDRM.C"]

# DRM core every DRM driver needs (drm.ko, drm_kms_helper.ko, the GEM shmem
# helpers and the in-kernel clients of Linux 7.3), for sets with "drm"
DRMCORE = ["drivers/gpu/drm/" + f for f in (
    # drm
    "drm_atomic.c", "drm_atomic_uapi.c", "drm_auth.c", "drm_blend.c", "drm_bridge.c",
    "drm_cache.c", "drm_color_mgmt.c", "drm_colorop.c", "drm_connector.c", "drm_crtc.c",
    "drm_displayid.c", "drm_drv.c", "drm_dumb_buffers.c", "drm_edid.c", "drm_eld.c",
    "drm_encoder.c", "drm_file.c", "drm_fourcc.c", "drm_framebuffer.c", "drm_gem.c",
    "drm_ioctl.c", "drm_lease.c", "drm_managed.c", "drm_mm.c", "drm_mode_config.c",
    "drm_mode_object.c", "drm_modes.c", "drm_modeset_lock.c", "drm_plane.c", "drm_prime.c",
    "drm_print.c", "drm_property.c", "drm_rect.c", "drm_syncobj.c", "drm_sysfs.c",
    "drm_vblank.c", "drm_vblank_work.c", "drm_vma_manager.c", "drm_writeback.c",
    "drm_pci.c",
    "drm_client.c", "drm_client_event.c", "drm_client_modeset.c",
    "clients/drm_fbdev_client.c",
    # drm_kms_helper
    "drm_atomic_helper.c", "drm_atomic_state_helper.c", "drm_bridge_helper.c",
    "drm_crtc_helper.c", "drm_damage_helper.c", "drm_format_helper.c",
    "drm_gem_atomic_helper.c", "drm_gem_framebuffer_helper.c", "drm_kms_helper_common.c",
    "drm_modeset_helper.c", "drm_plane_helper.c", "drm_probe_helper.c",
    "drm_self_refresh_helper.c", "drm_simple_kms_helper.c", "drm_vblank_helper.c",
    "drm_fb_helper.c",
    # drm_shmem_helper
    "drm_gem_shmem_helper.c", "drm_fbdev_shmem.c")]
# upstream library code the DRM core needs, built unchanged
DRMLIB = ["lib/rbtree.c", "lib/interval_tree.c", "lib/seq_buf.c",
          "drivers/video/hdmi.c", "drivers/gpu/drm/drm_panel_orientation_quirks.c",
          "drivers/video/fbdev/core/sysfillrect.c", "drivers/video/fbdev/core/syscopyarea.c",
          "drivers/video/fbdev/core/sysimgblt.c", "drivers/video/fbdev/core/fb_sys_fops.c",
          "drivers/dma-buf/dma-fence.c", "drivers/dma-buf/dma-resv.c",
          "drivers/dma-buf/dma-fence-chain.c", "drivers/dma-buf/dma-fence-unwrap.c",
          "drivers/dma-buf/dma-fence-array.c"]
# kernel headers kept real for the DRM core (the rest are LKPI's)
DRMKEEP = ["drm/", "uapi/drm/", "linux/hdmi.h", "linux/rbtree.h", "linux/rbtree_types.h",
           "linux/rbtree_augmented.h", "linux/interval_tree.h", "linux/interval_tree_generic.h",
           "linux/media-bus-format.h", "linux/dma-fence.h",
           "linux/dma-fence-chain.h", "linux/dma-fence-unwrap.h", "linux/dma-fence-array.h",
           "linux/dma-resv.h", "linux/iosys-map.h", "linux/kmsg_dump.h", "linux/dma-buf.h",
           "linux/sync_file.h", "linux/scatterlist.h", "linux/average.h", "trace/events/", "linux/seq_buf.h",
           "linux/hashtable.h", "linux/hash.h", "linux/gpu_buddy.h"]
DRMDEFS = ["CONFIG_DRM=1", "CONFIG_DRM_KMS_HELPER=1", "CONFIG_DRM_FBDEV_EMULATION=1",
           "CONFIG_DRM_FBDEV_OVERALLOC=100", "CONFIG_DRM_CLIENT=1", "CONFIG_DRM_CLIENT_SETUP=1",
           "CONFIG_DRM_CLIENT_SELECTION=1", "CONFIG_DRM_CLIENT_DEFAULT_FBDEV=1",
           "CONFIG_DRM_CLIENT_DEFAULT=\"fbdev\"", "CONFIG_DRM_GEM_SHMEM_HELPER=1"]

# i915 (Intel G33 and later): the files kbuild builds with CONFIG_DRM_I915 and
# no debugfs, PMU, hwmon, PXP, GVT or selftests (drivers/gpu/drm/i915/Makefile)
I915_FILES = ["drivers/gpu/drm/i915/" + f for f in (
        "i915_config.c",
        "i915_driver.c",
        "i915_drm_client.c",
        "i915_edram.c",
        "i915_freq.c",
        "i915_getparam.c",
        "i915_gmch.c",
        "i915_ioctl.c",
        "i915_irq.c",
        "i915_mitigations.c",
        "i915_mmio_range.c",
        "i915_module.c",
        "i915_params.c",
        "i915_pci.c",
        "i915_scatterlist.c",
        "i915_switcheroo.c",
        "i915_sysfs.c",
        "i915_timer_util.c",
        "i915_utils.c",
        "intel_clock_gating.c",
        "intel_cpu_info.c",
        "intel_device_info.c",
        "intel_memory_region.c",
        "intel_pcode.c",
        "intel_region_ttm.c",
        "intel_runtime_pm.c",
        "intel_step.c",
        "intel_uncore.c",
        "intel_uncore_trace.c",
        "intel_wakeref.c",
        "vlv_iosf_sb.c",
        "vlv_suspend.c",
        "i915_memcpy.c",
        "i915_mm.c",
        "i915_sw_fence.c",
        "i915_sw_fence_work.c",
        "i915_syncmap.c",
        "i915_user_extensions.c",
        "i915_bo.c",
        "i915_display_pc8.c",
        "i915_dpt.c",
        "i915_dsb_buffer.c",
        "i915_fb_pin.c",
        "i915_hdcp_gsc.c",
        "i915_initial_plane.c",
        "i915_overlay.c",
        "gt/gen2_engine_cs.c",
        "gt/gen6_engine_cs.c",
        "gt/gen6_ppgtt.c",
        "gt/gen7_renderclear.c",
        "gt/gen8_engine_cs.c",
        "gt/gen8_ppgtt.c",
        "gt/intel_breadcrumbs.c",
        "gt/intel_context.c",
        "gt/intel_context_sseu.c",
        "gt/intel_engine_cs.c",
        "gt/intel_engine_heartbeat.c",
        "gt/intel_engine_pm.c",
        "gt/intel_engine_user.c",
        "gt/intel_execlists_submission.c",
        "gt/intel_ggtt.c",
        "gt/intel_ggtt_fencing.c",
        "gt/intel_gt.c",
        "gt/intel_gt_buffer_pool.c",
        "gt/intel_gt_ccs_mode.c",
        "gt/intel_gt_clock_utils.c",
        "gt/intel_gt_debugfs.c",
        "gt/intel_gt_engines_debugfs.c",
        "gt/intel_gt_irq.c",
        "gt/intel_gt_mcr.c",
        "gt/intel_gt_pm.c",
        "gt/intel_gt_pm_debugfs.c",
        "gt/intel_gt_pm_irq.c",
        "gt/intel_gt_requests.c",
        "gt/intel_gt_sysfs.c",
        "gt/intel_gt_sysfs_pm.c",
        "gt/intel_gtt.c",
        "gt/intel_llc.c",
        "gt/intel_lrc.c",
        "gt/intel_migrate.c",
        "gt/intel_mocs.c",
        "gt/intel_ppgtt.c",
        "gt/intel_rc6.c",
        "gt/intel_region_lmem.c",
        "gt/intel_renderstate.c",
        "gt/intel_reset.c",
        "gt/intel_ring.c",
        "gt/intel_ring_submission.c",
        "gt/intel_rps.c",
        "gt/intel_sa_media.c",
        "gt/intel_sseu.c",
        "gt/intel_sseu_debugfs.c",
        "gt/intel_timeline.c",
        "gt/intel_tlb.c",
        "gt/intel_wopcm.c",
        "gt/intel_workarounds.c",
        "gt/shmem_utils.c",
        "gt/sysfs_engines.c",
        "gt/intel_ggtt_gmch.c",
        "gt/gen6_renderstate.c",
        "gt/gen7_renderstate.c",
        "gt/gen8_renderstate.c",
        "gt/gen9_renderstate.c",
        "gem/i915_gem_busy.c",
        "gem/i915_gem_clflush.c",
        "gem/i915_gem_context.c",
        "gem/i915_gem_create.c",
        "gem/i915_gem_dmabuf.c",
        "gem/i915_gem_domain.c",
        "gem/i915_gem_execbuffer.c",
        "gem/i915_gem_internal.c",
        "gem/i915_gem_lmem.c",
        "gem/i915_gem_mman.c",
        "gem/i915_gem_object.c",
        "gem/i915_gem_object_frontbuffer.c",
        "gem/i915_gem_pages.c",
        "gem/i915_gem_panic.c",
        "gem/i915_gem_phys.c",
        "gem/i915_gem_pm.c",
        "gem/i915_gem_region.c",
        "gem/i915_gem_shmem.c",
        "gem/i915_gem_shrinker.c",
        "gem/i915_gem_stolen.c",
        "gem/i915_gem_throttle.c",
        "gem/i915_gem_tiling.c",
        "gem/i915_gem_ttm.c",
        "gem/i915_gem_ttm_move.c",
        "gem/i915_gem_ttm_pm.c",
        "gem/i915_gem_userptr.c",
        "gem/i915_gem_wait.c",
        "i915_active.c",
        "i915_cmd_parser.c",
        "i915_deps.c",
        "i915_gem.c",
        "i915_gem_evict.c",
        "i915_gem_gtt.c",
        "i915_gem_ww.c",
        "i915_query.c",
        "i915_request.c",
        "i915_scheduler.c",
        "i915_trace_points.c",
        "i915_ttm_buddy_manager.c",
        "i915_vma.c",
        "i915_vma_resource.c",
        "gt/uc/intel_gsc_fw.c",
        "gt/uc/intel_gsc_proxy.c",
        "gt/uc/intel_gsc_uc.c",
        "gt/uc/intel_gsc_uc_debugfs.c",
        "gt/uc/intel_gsc_uc_heci_cmd_submit.c",
        "gt/uc/intel_guc.c",
        "gt/uc/intel_guc_ads.c",
        "gt/uc/intel_guc_capture.c",
        "gt/uc/intel_guc_ct.c",
        "gt/uc/intel_guc_debugfs.c",
        "gt/uc/intel_guc_fw.c",
        "gt/uc/intel_guc_hwconfig.c",
        "gt/uc/intel_guc_log.c",
        "gt/uc/intel_guc_log_debugfs.c",
        "gt/uc/intel_guc_rc.c",
        "gt/uc/intel_guc_slpc.c",
        "gt/uc/intel_guc_submission.c",
        "gt/uc/intel_huc.c",
        "gt/uc/intel_huc_debugfs.c",
        "gt/uc/intel_huc_fw.c",
        "gt/uc/intel_uc.c",
        "gt/uc/intel_uc_debugfs.c",
        "gt/uc/intel_uc_fw.c",
        "gt/intel_gsc.c",
        "display/hsw_ips.c",
        "display/i9xx_display_sr.c",
        "display/i9xx_plane.c",
        "display/i9xx_wm.c",
        "display/intel_alpm.c",
        "display/intel_atomic.c",
        "display/intel_audio.c",
        "display/intel_bios.c",
        "display/intel_bo.c",
        "display/intel_bw.c",
        "display/intel_casf.c",
        "display/intel_cdclk.c",
        "display/intel_cmtg.c",
        "display/intel_color.c",
        "display/intel_colorop.c",
        "display/intel_color_pipeline.c",
        "display/intel_combo_phy.c",
        "display/intel_connector.c",
        "display/intel_crtc.c",
        "display/intel_crtc_state_dump.c",
        "display/intel_cursor.c",
        "display/intel_dbuf_bw.c",
        "display/intel_de.c",
        "display/intel_display_clock_gating.c",
        "display/intel_display.c",
        "display/intel_display_conversion.c",
        "display/intel_display_driver.c",
        "display/intel_display_irq.c",
        "display/intel_display_params.c",
        "display/intel_display_power.c",
        "display/intel_display_power_map.c",
        "display/intel_display_power_well.c",
        "display/intel_display_reset.c",
        "display/intel_display_rpm.c",
        "display/intel_display_rps.c",
        "display/intel_display_snapshot.c",
        "display/intel_display_utils.c",
        "display/intel_display_wa.c",
        "display/intel_dmc.c",
        "display/intel_dmc_wl.c",
        "display/intel_dpio_phy.c",
        "display/intel_dpll.c",
        "display/intel_dpll_mgr.c",
        "display/intel_dpt.c",
        "display/intel_dram.c",
        "display/intel_drrs.c",
        "display/intel_dsb.c",
        "display/intel_fb.c",
        "display/intel_fbc.c",
        "display/intel_fdi.c",
        "display/intel_fifo_underrun.c",
        "display/intel_flipq.c",
        "display/intel_frontbuffer.c",
        "display/intel_global_state.c",
        "display/intel_hdcp.c",
        "display/intel_hdcp_gsc_message.c",
        "display/intel_hotplug.c",
        "display/intel_hotplug_irq.c",
        "display/intel_hti.c",
        "display/intel_initial_plane.c",
        "display/intel_link_bw.c",
        "display/intel_load_detect.c",
        "display/intel_lpe_audio.c",
        "display/intel_mchbar.c",
        "display/intel_modeset_lock.c",
        "display/intel_modeset_setup.c",
        "display/intel_modeset_verify.c",
        "display/intel_overlay.c",
        "display/intel_parent.c",
        "display/intel_pch.c",
        "display/intel_pch_display.c",
        "display/intel_pch_refclk.c",
        "display/intel_plane.c",
        "display/intel_pmdemand.c",
        "display/intel_psr.c",
        "display/intel_quirks.c",
        "display/intel_rom.c",
        "display/intel_sbi.c",
        "display/intel_sprite.c",
        "display/intel_sprite_uapi.c",
        "display/intel_tc.c",
        "display/intel_vblank.c",
        "display/intel_vga.c",
        "display/intel_wm.c",
        "display/skl_prefill.c",
        "display/skl_scaler.c",
        "display/skl_universal_plane.c",
        "display/skl_watermark.c",
        "display/vlv_clock.c",
        "display/vlv_sideband.c",
        "display/intel_fbdev.c",
        "display/dvo_ch7017.c",
        "display/dvo_ch7xxx.c",
        "display/dvo_ivch.c",
        "display/dvo_ns2501.c",
        "display/dvo_sil164.c",
        "display/dvo_tfp410.c",
        "display/g4x_dp.c",
        "display/g4x_hdmi.c",
        "display/icl_dsi.c",
        "display/intel_backlight.c",
        "display/intel_crt.c",
        "display/intel_cx0_phy.c",
        "display/intel_ddi.c",
        "display/intel_ddi_buf_trans.c",
        "display/intel_display_device.c",
        "display/intel_display_trace.c",
        "display/intel_dkl_phy.c",
        "display/intel_dp.c",
        "display/intel_dp_aux.c",
        "display/intel_dp_aux_backlight.c",
        "display/intel_dp_hdcp.c",
        "display/intel_dp_link_caps.c",
        "display/intel_dp_link_training.c",
        "display/intel_dp_mst.c",
        "display/intel_dp_test.c",
        "display/intel_dsi.c",
        "display/intel_dsi_dcs_backlight.c",
        "display/intel_dsi_vbt.c",
        "display/intel_dvo.c",
        "display/intel_encoder.c",
        "display/intel_gmbus.c",
        "display/intel_hdmi.c",
        "display/intel_lspcon.c",
        "display/intel_lt_phy.c",
        "display/intel_lvds.c",
        "display/intel_panel.c",
        "display/intel_pfit.c",
        "display/intel_pps.c",
        "display/intel_qp_tables.c",
        "display/intel_sdvo.c",
        "display/intel_snps_hdmi_pll.c",
        "display/intel_snps_phy.c",
        "display/intel_tv.c",
        "display/intel_vdsc.c",
        "display/intel_vrr.c",
        "display/vlv_dsi.c",
        "display/vlv_dsi_pll.c",
        "i915_perf.c",
        "pxp/intel_pxp.c",
        "pxp/intel_pxp_huc.c",
        "pxp/intel_pxp_tee.c",
        "i915_vgpu.c",
)]
# shared DRM parts i915 selects in Kconfig; TTM and the buddy allocator are
# also radeon's, amdgpu's and nouveau's
DRMDISP = ["drivers/gpu/drm/display/" + f for f in (
    "drm_display_helper_mod.c", "drm_dp_dual_mode_helper.c", "drm_dp_helper.c",
    "drm_dp_mst_topology.c", "drm_dsc_helper.c", "drm_hdcp_helper.c", "drm_hdmi_helper.c",
    "drm_scdc_helper.c")]
DRMTTM = ["drivers/gpu/drm/ttm/" + f for f in (
    "ttm_backup.c", "ttm_bo.c", "ttm_bo_util.c", "ttm_bo_vm.c", "ttm_device.c",
    "ttm_execbuf_util.c", "ttm_module.c", "ttm_pool.c", "ttm_range_manager.c",
    "ttm_resource.c", "ttm_sys_manager.c", "ttm_tt.c")] + ["drivers/gpu/drm/drm_buddy.c",
                                                           "drivers/gpu/buddy.c"]

# radeon KMS (R100 to Sea Islands): drivers/gpu/drm/radeon's Makefile
# without ACPI, vga_switcheroo and MMU notifiers
RADEON_FILES = ["drivers/gpu/drm/radeon/" + f for f in (
    "radeon_drv.c", "radeon_device.c", "radeon_asic.c", "radeon_kms.c", "radeon_atombios.c",
    "radeon_agp.c", "atombios_crtc.c", "radeon_combios.c", "atom.c", "radeon_fence.c",
    "radeon_ttm.c", "radeon_object.c", "radeon_gart.c", "radeon_legacy_crtc.c",
    "radeon_legacy_encoders.c", "radeon_connectors.c", "radeon_encoders.c", "radeon_display.c",
    "radeon_cursor.c", "radeon_i2c.c", "radeon_clocks.c", "radeon_gem.c", "radeon_ring.c",
    "radeon_irq_kms.c", "radeon_cs.c", "radeon_bios.c", "radeon_benchmark.c", "r100.c", "r300.c",
    "r420.c", "rs400.c", "rs600.c", "rs690.c", "rv515.c", "r520.c", "r600.c", "rv770.c",
    "radeon_test.c", "r200.c", "radeon_legacy_tv.c", "r600_cs.c", "radeon_pm.c", "atombios_dp.c",
    "r600_hdmi.c", "dce3_1_afmt.c", "evergreen.c", "evergreen_cs.c", "evergreen_hdmi.c",
    "radeon_trace_points.c", "ni.c", "atombios_encoders.c", "radeon_semaphore.c", "radeon_sa.c",
    "atombios_i2c.c", "si.c", "radeon_prime.c", "cik.c", "r600_dpm.c", "rs780_dpm.c",
    "rv6xx_dpm.c", "rv770_dpm.c", "rv730_dpm.c", "rv740_dpm.c", "rv770_smc.c", "cypress_dpm.c",
    "btc_dpm.c", "sumo_dpm.c", "sumo_smc.c", "trinity_dpm.c", "trinity_smc.c", "ni_dpm.c",
    "si_smc.c", "si_dpm.c", "kv_smc.c", "kv_dpm.c", "ci_smc.c", "ci_dpm.c", "dce6_afmt.c",
    "radeon_vm.c", "radeon_ucode.c", "radeon_ib.c", "radeon_sync.c", "radeon_audio.c",
    "radeon_dp_auxch.c", "r600_dma.c", "rv770_dma.c", "evergreen_dma.c", "ni_dma.c", "si_dma.c",
    "cik_sdma.c", "radeon_uvd.c", "uvd_v1_0.c", "uvd_v2_2.c", "uvd_v3_1.c", "uvd_v4_2.c",
    "radeon_vce.c", "vce_v1_0.c", "vce_v2_0.c", "radeon_fbdev.c")]
# nouveau (NV04 to Blackwell): the "y" objects of its Kbuild files, kept in
# AMDGPU.LST next to this file (tools/KMAKE.PY over amdgpu's Makefiles)
AMDGPU_FILES = ["drivers/gpu/drm/amd/" + l.strip() for l in
                open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "AMDGPU.LST"))
                if l.strip() and not l.startswith("#")]
# xe (Intel's Arc B, Lunar Lake and later): its Makefile's objects without
# debugfs, SR-IOV's host side, GPU SVM, hwmon and perf events, with i915's
# display code built for xe
XE_FILES = [l.strip() for l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "XE.LST"))
            if l.strip() and not l.startswith("#")]
# amdgpu's include directories (its Makefiles' ccflags-y and subdir-ccflags-y)
AMDGPU_INCLUDES = [
    "drivers/gpu/drm/amd/include/asic_reg",
    "drivers/gpu/drm/amd/include",
    "drivers/gpu/drm/amd/amdgpu",
    "drivers/gpu/drm/amd/pm/inc",
    "drivers/gpu/drm/amd/acp/include",
    "drivers/gpu/drm/amd/display",
    "drivers/gpu/drm/amd/display/include",
    "drivers/gpu/drm/amd/display/modules/inc",
    "drivers/gpu/drm/amd/display/dc",
    "drivers/gpu/drm/amd/display/amdgpu_dm",
    "drivers/gpu/drm/amd/amdkfd",
    "drivers/gpu/drm/amd/ras/ras_mgr",
    "drivers/gpu/drm/amd/pm/swsmu",
    "drivers/gpu/drm/amd/pm/swsmu/inc",
    "drivers/gpu/drm/amd/pm/swsmu/inc/pmfw_if",
    "drivers/gpu/drm/amd/pm/swsmu/smu11",
    "drivers/gpu/drm/amd/pm/swsmu/smu12",
    "drivers/gpu/drm/amd/pm/swsmu/smu13",
    "drivers/gpu/drm/amd/pm/swsmu/smu14",
    "drivers/gpu/drm/amd/pm/swsmu/smu15",
    "drivers/gpu/drm/amd/pm/powerplay/inc",
    "drivers/gpu/drm/amd/pm/powerplay/smumgr",
    "drivers/gpu/drm/amd/pm/powerplay/hwmgr",
    "drivers/gpu/drm/amd/pm/legacy-dpm",
    "drivers/gpu/drm/amd/display/dc/inc",
    "drivers/gpu/drm/amd/display/dc/inc/hw",
    "drivers/gpu/drm/amd/display/dc/clk_mgr",
    "drivers/gpu/drm/amd/display/dc/hwss",
    "drivers/gpu/drm/amd/display/dc/resource",
    "drivers/gpu/drm/amd/display/dc/dsc",
    "drivers/gpu/drm/amd/display/dc/optc",
    "drivers/gpu/drm/amd/display/dc/dpp",
    "drivers/gpu/drm/amd/display/dc/hubbub",
    "drivers/gpu/drm/amd/display/dc/dccg",
    "drivers/gpu/drm/amd/display/dc/hubp",
    "drivers/gpu/drm/amd/display/dc/dio",
    "drivers/gpu/drm/amd/display/dc/dwb",
    "drivers/gpu/drm/amd/display/dc/hpo",
    "drivers/gpu/drm/amd/display/dc/mmhubbub",
    "drivers/gpu/drm/amd/display/dc/mpc",
    "drivers/gpu/drm/amd/display/dc/opp",
    "drivers/gpu/drm/amd/display/dc/pg",
    "drivers/gpu/drm/amd/display/dc/soc_and_ip_translator",
    "drivers/gpu/drm/amd/display/modules/freesync",
    "drivers/gpu/drm/amd/display/modules/color",
    "drivers/gpu/drm/amd/display/modules/info_packet",
    "drivers/gpu/drm/amd/display/modules/power",
    "drivers/gpu/drm/amd/display/dmub/inc",
    "drivers/gpu/drm/amd/display/modules/hdcp",
    "drivers/gpu/drm/amd/display/dc/dml2_0",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/src/dml2_core",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/src/dml2_mcg",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/src/dml2_dpmm",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/src/dml2_pmo",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/src/dml2_standalone_libraries",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/src/inc",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/inc",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/inc/bounding_boxes",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/src/dml2_utm_soc_bb",
    "drivers/gpu/drm/amd/display/dc/dml2_0/dml21/src/dml2_cga",
    "drivers/gpu/drm/amd/ras/core",
    "drivers/gpu/drm/amd/ras",
]

# NOUVEAU.LST next to this file
NOUVEAU_FILES = ["drivers/gpu/drm/nouveau/" + l.strip() for l in
                 open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "NOUVEAU.LST"))
                 if l.strip() and not l.startswith("#")]
DRMSCHED = ["drivers/gpu/drm/scheduler/" + f for f in (
    "sched_main.c", "sched_entity.c", "sched_fence.c", "sched_rq.c")]
# headers generated at build time: the command checker's register tables
# (mkregtable, a host program, over reg_srcs/)
GEN = {
    "xe": [("drivers/gpu/drm/xe/xe_gen_wa_oob.c", "drivers/gpu/drm/xe/xe_wa_oob.rules",
            ("generated/xe_wa_oob.c", "generated/xe_wa_oob.h")),
           ("drivers/gpu/drm/xe/xe_gen_wa_oob.c", "drivers/gpu/drm/xe/xe_device_wa_oob.rules",
            ("generated/xe_device_wa_oob.c", "generated/xe_device_wa_oob.h"))],
    "radeonkms": [("drivers/gpu/drm/radeon/mkregtable.c", "drivers/gpu/drm/radeon/reg_srcs/" + n,
                   n + "_reg_safe.h") for n in ("rn50", "r100", "r200", "rv515", "r300", "r420", "rs600",
                                                 "r600", "evergreen", "cayman")],
}

# files: upstream sources; glue: GPUWIN files compiled instead of an
# upstream file (they include it); keep: real upstream headers; ids_skip:
# PCI IDs of the driver's table that it rejects (left out of the INFs)
SVGALIB = ["drivers/video/fbdev/core/svgalib.c", "drivers/video/fbdev/core/fb_ddc.c", "drivers/video/vgastate.c"]

DRIVERS = {
    # DRMTTM first: the buddy allocator starts before i915 looks for its cards (DG1, DG2)
    "i915": {
        "files": DRMTTM + I915_FILES + DRMDISP +
                 ["drivers/gpu/drm/drm_panel.c", "drivers/gpu/drm/drm_mipi_dsi.c",
                  "drivers/char/agp/intel-gtt.c", "drivers/video/vgastate.c"],
        "defines": ["CONFIG_DRM_I915=1", "I915=1", "CONFIG_DRM_I915_REQUEST_TIMEOUT=20000",
                    "CONFIG_DRM_I915_FENCE_TIMEOUT=10000", "CONFIG_DRM_I915_USERFAULT_AUTOSUSPEND=250",
                    "CONFIG_DRM_I915_HEARTBEAT_INTERVAL=2500", "CONFIG_DRM_I915_PREEMPT_TIMEOUT=640",
                    "CONFIG_DRM_I915_PREEMPT_TIMEOUT_COMPUTE=7500",
                    "CONFIG_DRM_I915_MAX_REQUEST_BUSYWAIT=8000", "CONFIG_DRM_I915_STOP_TIMEOUT=100",
                    "CONFIG_DRM_I915_TIMESLICE_DURATION=1", "CONFIG_DRM_I915_FORCE_PROBE=\"\"",
                    "CONFIG_INTEL_GTT=1", "CONFIG_DRM_DISPLAY_HELPER=1",
                    "CONFIG_DRM_DISPLAY_DP_HELPER=1", "CONFIG_DRM_DISPLAY_DSC_HELPER=1",
                    "CONFIG_DRM_DISPLAY_HDCP_HELPER=1", "CONFIG_DRM_DISPLAY_HDMI_HELPER=1",
                    "CONFIG_DRM_PANEL=1", "CONFIG_DRM_MIPI_DSI=1", "CONFIG_DRM_TTM=1",
                    "CONFIG_DRM_BUDDY=1", "CONFIG_SHMEM=1", "CONFIG_TMPFS=1", "CONFIG_I2C=1",
                    "CONFIG_I2C_ALGOBIT=1", "CONFIG_IRQ_WORK=1", "CONFIG_SYNC_FILE=1"],
        "includes": ["drivers/gpu/drm/i915"],
        "keep": ["video/vga.h", "video/mipi_display.h"],
        # GPUWIN files built with the set
        "glue": {"drivers/gpu/drm/i915/gem/i915_gem_create.c": "src/INTEL/DRV/I915/GWI915M.C"},
        "gw": ["src/INTEL/DRV/I915/GWI915.C"],
        "drm": True,
    },
    "radeonkms": {
        "files": RADEON_FILES + DRMDISP + DRMTTM +
                 ["drivers/gpu/drm/drm_gem_ttm_helper.c", "drivers/gpu/drm/drm_exec.c",
                  "drivers/gpu/drm/drm_suballoc.c",
                  "drivers/video/vgastate.c"],
        "defines": ["CONFIG_DRM_RADEON=1", "CONFIG_DRM_DISPLAY_HELPER=1",
                    "CONFIG_DRM_DISPLAY_DP_HELPER=1", "CONFIG_DRM_DISPLAY_HDMI_HELPER=1",
                    "CONFIG_DRM_TTM=1", "CONFIG_DRM_TTM_HELPER=1", "CONFIG_DRM_BUDDY=1",
                    "CONFIG_SHMEM=1", "CONFIG_TMPFS=1", "CONFIG_I2C=1", "CONFIG_I2C_ALGOBIT=1",
                    "CONFIG_IRQ_WORK=1", "CONFIG_SYNC_FILE=1"],
        "includes": ["drivers/gpu/drm/radeon"],
        "keep": ["video/vga.h"],
        "gw": ["src/AMD/DRV/RADEONKMS/GWRADEONKMS.C"],
        "drm": True,
    },
    "nouveau": {
        "files": NOUVEAU_FILES + DRMDISP + DRMTTM + DRMSCHED +
                 ["drivers/gpu/drm/drm_gem_ttm_helper.c", "drivers/gpu/drm/drm_exec.c",
                  "drivers/gpu/drm/drm_gpuvm.c", "drivers/gpu/drm/drm_fbdev_ttm.c",
                  "drivers/video/vgastate.c"],
        "defines": ["CONFIG_DRM_NOUVEAU=1", "CONFIG_NOUVEAU_DEBUG=5",
                    "CONFIG_NOUVEAU_DEBUG_DEFAULT=3", "CONFIG_DRM_DISPLAY_HELPER=1",
                    "CONFIG_DRM_DISPLAY_DP_HELPER=1", "CONFIG_DRM_DISPLAY_HDMI_HELPER=1",
                    "CONFIG_DRM_TTM=1", "CONFIG_DRM_TTM_HELPER=1", "CONFIG_DRM_BUDDY=1",
                    "CONFIG_DRM_EXEC=1", "CONFIG_DRM_GPUVM=1", "CONFIG_DRM_SCHED=1",
                    "CONFIG_SHMEM=1", "CONFIG_TMPFS=1", "CONFIG_I2C=1", "CONFIG_I2C_ALGOBIT=1",
                    "CONFIG_IRQ_WORK=1", "CONFIG_SYNC_FILE=1"],
        "includes": ["drivers/gpu/drm/nouveau/include", "drivers/gpu/drm/nouveau/include/nvkm",
                     "drivers/gpu/drm/nouveau/nvkm", "drivers/gpu/drm/nouveau/nvkm/subdev/gsp",
                     "drivers/gpu/drm/nouveau"],
        "keep": ["video/vga.h", "uapi/linux/elf.h", "linux/elf-em.h"],
        "gw": ["src/NVIDIA/DRV/NOUVEAU/GWNOUVEAU.C"],
        "force": ["linux/rbtree.h", "linux/scatterlist.h", "linux/elf.h"],
        # included as "uapi/drm/nouveau_drm.h"
        "extra": ["uapi/drm/nouveau_drm.h"],
        # nouveau matches every NVIDIA display device; the INF lists the
        # pci.ids devices of the families verified on the gw-nv50 model
        # (device ID ranges of 16: G84, G86, G92, G94, G96, G98, GT200,
        # GT215, GT216, GT218; Fermi GF100, GF104, GF106, GF108, GF110,
        # GF114, GF116; GF119, Kepler GK104, GK106, GK107, GK110, GK208,
        # Maxwell GM107, GM200, GM204, GM206; Pascal GP100, GP102, GP104,
        # GP106, GP107, GP108; Volta GV100; Turing TU102, TU104, TU106,
        # TU116, TU117; Ampere GA102, GA103, GA104, GA106, GA107)
        "ids_pciids": {"vendor": "10DE", "families": [
            0x0400, 0x0420, 0x0600, 0x0610, 0x0620, 0x0630, 0x0640, 0x0650, 0x06E0, 0x06F0,
            0x05E0, 0x05F0, 0x0CA0, 0x0A20, 0x0A30, 0x0A60, 0x0A70,
            0x06C0, 0x06D0, 0x0E20, 0x0E30, 0x0DC0, 0x0DD0, 0x0DE0, 0x0DF0, 0x1080, 0x1090,
            0x1200, 0x1210, 0x1240, 0x1250,
            0x1040, 0x1050, 0x1180, 0x1190, 0x11A0, 0x11B0, 0x11C0, 0x11D0, 0x11E0, 0x11F0,
            0x0FC0, 0x0FD0, 0x0FE0, 0x0FF0, 0x1000, 0x1010, 0x1020, 0x1030,
            0x1280, 0x1290, 0x12A0, 0x12B0, 0x1380, 0x1390, 0x13A0, 0x13B0,
            0x13C0, 0x13D0, 0x13E0, 0x13F0, 0x1610, 0x1660, 0x1670, 0x1400, 0x1420, 0x1430, 0x17C0, 0x17F0,
            0x15C0, 0x15F0, 0x1720, 0x1B00, 0x1B30, 0x1B70, 0x1B80, 0x1BA0, 0x1BB0, 0x1BC0, 0x1BE0,
            0x1C00, 0x1C20, 0x1C30, 0x1C60, 0x1C70, 0x1C80, 0x1C90, 0x1CA0, 0x1CB0, 0x1CC0, 0x1CF0,
            0x1D00, 0x1D10, 0x1D30, 0x1D50, 0x1D80, 0x1DB0, 0x1DC0, 0x1DF0,
            0x1E00, 0x1E20, 0x1E30, 0x1E70, 0x1E80, 0x1E90, 0x1EA0, 0x1EB0, 0x1EC0, 0x1ED0, 0x1EF0,
            0x1F00, 0x1F10, 0x1F20, 0x1F30, 0x1F40, 0x1F50, 0x1F70, 0x1F80, 0x1F90, 0x1FA0, 0x1FB0, 0x1FD0, 0x1FF0,
            0x2180, 0x2190, 0x21A0, 0x21B0, 0x21C0, 0x21D0,
            0x2200, 0x2210, 0x2220, 0x2230, 0x2410, 0x2420, 0x2430, 0x2460,
            0x2480, 0x2490, 0x24A0, 0x24B0, 0x24C0, 0x24D0, 0x24E0, 0x24F0,
            0x2500, 0x2520, 0x2530, 0x2540, 0x2560, 0x2570, 0x2580, 0x25A0, 0x25B0, 0x25E0, 0x25F0]},
        "drm": True,
    },
    "xe": {
        "files": DRMTTM + DRMDISP + DRMSCHED +
                 ["drivers/gpu/drm/drm_gem_ttm_helper.c", "drivers/gpu/drm/drm_exec.c", "drivers/gpu/drm/drm_gpuvm.c",
                  "drivers/gpu/drm/drm_suballoc.c", "drivers/gpu/drm/drm_panel.c", "drivers/gpu/drm/drm_mipi_dsi.c",
                  "drivers/video/vgastate.c"] + XE_FILES,
        "defines": ["CONFIG_DRM_XE=1", "CONFIG_DRM_XE_DISPLAY=1", "CONFIG_DRM_XE_FORCE_PROBE=\"\"",
                    "CONFIG_DRM_XE_JOB_TIMEOUT_MAX=10000", "CONFIG_DRM_XE_JOB_TIMEOUT_MIN=1",
                    "CONFIG_DRM_XE_TIMESLICE_MAX=10000000", "CONFIG_DRM_XE_TIMESLICE_MIN=1",
                    "CONFIG_DRM_XE_PREEMPT_TIMEOUT=640000", "CONFIG_DRM_XE_PREEMPT_TIMEOUT_MAX=10000000",
                    "CONFIG_DRM_XE_PREEMPT_TIMEOUT_MIN=1", "CONFIG_DRM_XE_ENABLE_SCHEDTIMEOUT_LIMIT=1",
                    "CONFIG_DRM_DISPLAY_HELPER=1", "CONFIG_DRM_DISPLAY_DP_HELPER=1", "CONFIG_DRM_DISPLAY_DSC_HELPER=1",
                    "CONFIG_DRM_DISPLAY_HDCP_HELPER=1", "CONFIG_DRM_DISPLAY_HDMI_HELPER=1", "CONFIG_DRM_PANEL=1",
                    "CONFIG_DRM_MIPI_DSI=1", "CONFIG_DRM_TTM=1", "CONFIG_DRM_BUDDY=1", "CONFIG_DRM_EXEC=1",
                    "CONFIG_DRM_GPUVM=1", "CONFIG_DRM_SCHED=1", "CONFIG_SHMEM=1", "CONFIG_TMPFS=1", "CONFIG_I2C=1",
                    "CONFIG_I2C_ALGOBIT=1", "CONFIG_IRQ_WORK=1", "CONFIG_SYNC_FILE=1"],
        "includes": ["drivers/gpu/drm/xe", "drivers/gpu/drm/xe/compat-i915-headers", "drivers/gpu/drm/i915/display"],
        "keep": ["video/vga.h", "video/mipi_display.h", "linux/args.h"],
        "force": ["gw/lkpixe.h"],
        "glue": {"drivers/gpu/drm/xe/xe_bo.c": "src/INTEL/DRV/XE/GWXEBO.C"},
        "gw": ["src/INTEL/DRV/XE/GWXESTUB.C", "src/INTEL/DRV/XE/GWXE.C"],
        "drm": True,
    },
    "amdgpu": {
        # the shared parts first, as Linux links them: their module_init
        # (the buddy allocator's slab) runs before amdgpu probes
        "files": DRMDISP + DRMTTM + DRMSCHED +
                 ["drivers/gpu/drm/drm_gem_ttm_helper.c", "drivers/gpu/drm/drm_exec.c",
                  "drivers/gpu/drm/drm_suballoc.c", "drivers/gpu/drm/drm_fbdev_ttm.c",
                  "drivers/gpu/drm/drm_panel_backlight_quirks.c",
                  "drivers/gpu/drm/amd/amdxcp/amdgpu_xcp_drv.c", "drivers/video/vgastate.c"] + AMDGPU_FILES,
        "defines": ["CONFIG_DRM_AMDGPU=1", "CONFIG_DRM_AMDGPU_SI=1", "CONFIG_DRM_AMDGPU_CIK=1",
                    "CONFIG_DRM_AMD_DC=1", "CONFIG_DRM_AMD_DC_FP=1", "CONFIG_DRM_AMD_DC_SI=1",
                    "CONFIG_DRM_DISPLAY_HELPER=1", "CONFIG_DRM_DISPLAY_DP_HELPER=1",
                    "CONFIG_DRM_DISPLAY_HDMI_HELPER=1", "CONFIG_DRM_DISPLAY_DSC_HELPER=1",
                    "CONFIG_DRM_TTM=1", "CONFIG_DRM_TTM_HELPER=1", "CONFIG_DRM_BUDDY=1",
                    "CONFIG_DRM_EXEC=1", "CONFIG_DRM_SCHED=1", "CONFIG_DRM_SUBALLOC_HELPER=1",
                    "CONFIG_SHMEM=1", "CONFIG_TMPFS=1", "CONFIG_I2C=1", "CONFIG_I2C_ALGOBIT=1",
                    "CONFIG_IRQ_WORK=1", "CONFIG_SYNC_FILE=1", "BUILD_FEATURE_TIMING_SYNC=0"],
        "includes": AMDGPU_INCLUDES,
        "keep": ["video/vga.h", "linux/acpi_amd_wbrf.h"],
        "gw": ["src/AMD/DRV/AMDGPU/GWAMDGPU.C", "src/AMD/DRV/AMDGPU/GWAMDGPA.C"],
        "force": ["linux/rbtree.h", "linux/scatterlist.h", "linux/semaphore.h"],
        # included as <uapi/linux/kfd_ioctl.h> (the HDP flush remap offsets)
        "extra": ["uapi/linux/kfd_ioctl.h"],
        "drm": True,
    },
    "bochs": {
        # QEMU/Bochs std VGA: the vehicle that brings the DRM core up
        "files": ["drivers/gpu/drm/tiny/bochs.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/gpu/drm/tiny/bochs.c": "src/VIRTUAL/DRV/BOCHS/GWBOCHS.C"},
        "defines": ["CONFIG_DRM_BOCHS=1"],
        "keep": ["video/vga.h"],
        "drm": True,
        # the INF's devices (a short table, not the family list)
        "inf_ids": [("1234", "1111", "Standard VGA"), ("4321", "1111", "VGA")],
    },
    "cirrus": {
        # QEMU's Cirrus Logic GD5446 (the driver binds only the emulated chip)
        "files": ["drivers/gpu/drm/tiny/cirrus-qemu.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/gpu/drm/tiny/cirrus-qemu.c": "src/VIRTUAL/DRV/CIRRUS/GWCIRRUS.C"},
        "defines": ["CONFIG_DRM_CIRRUS_QEMU=1"],
        "keep": ["video/vga.h", "video/cirrus.h"],
        "drm": True,
        "inf_ids": [("1013", "00B8&SUBSYS_11001AF4", "GD5446 (QEMU)"),
                    ("1013", "00B8&SUBSYS_00015853", "GD5446 (Xen)")],
    },
    "qxl": {
        # QEMU's QXL (SPICE) adapter
        "files": ["drivers/gpu/drm/qxl/" + f for f in
                  ("qxl_drv.c", "qxl_kms.c", "qxl_display.c", "qxl_ttm.c", "qxl_object.c", "qxl_gem.c",
                   "qxl_cmd.c", "qxl_image.c", "qxl_draw.c", "qxl_irq.c", "qxl_dumb.c", "qxl_ioctl.c",
                   "qxl_release.c", "qxl_prime.c")] + DRMTTM +
                 ["drivers/gpu/drm/drm_gem_ttm_helper.c", "drivers/gpu/drm/drm_fbdev_ttm.c",
                  "drivers/gpu/drm/drm_exec.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/gpu/drm/qxl/qxl_drv.c": "src/VIRTUAL/DRV/QXL/GWQXL.C"},
        "defines": ["CONFIG_DRM_QXL=1", "CONFIG_DRM_EXEC=1", "CONFIG_DRM_TTM=1", "CONFIG_DRM_TTM_HELPER=1",
                    "CONFIG_SHMEM=1", "CONFIG_TMPFS=1", "CONFIG_IRQ_WORK=1", "CONFIG_SYNC_FILE=1"],
        "includes": ["drivers/gpu/drm/qxl"],
        "keep": ["video/vga.h"],
        "drm": True,
        "inf_ids": [("1B36", "0100", "QXL")],
    },
    "virtio": {
        # virtio-gpu (QEMU's virtio-vga and virtio-gpu-pci) with the virtio core and
        # its PCI transport
        "files": ["drivers/gpu/drm/virtio/" + f for f in
                  ("virtgpu_drv.c", "virtgpu_kms.c", "virtgpu_gem.c", "virtgpu_vram.c", "virtgpu_display.c",
                   "virtgpu_vq.c", "virtgpu_fence.c", "virtgpu_object.c", "virtgpu_plane.c", "virtgpu_ioctl.c",
                   "virtgpu_prime.c", "virtgpu_submit.c")] +
                 ["drivers/virtio/" + f for f in
                  ("virtio.c", "virtio_anchor.c", "virtio_ring.c", "virtio_pci_common.c", "virtio_pci_modern.c",
                   "virtio_pci_modern_dev.c", "virtio_pci_legacy.c", "virtio_pci_legacy_dev.c",
                   "virtio_dma_buf.c")] +
                 ["drivers/video/vgastate.c"],
        "glue": {"drivers/gpu/drm/virtio/virtgpu_drv.c": "src/VIRTUAL/DRV/VIRTIO/GWVIRTIO.C"},
        "defines": ["CONFIG_DRM_VIRTIO_GPU=1", "CONFIG_DRM_VIRTIO_GPU_KMS=1", "CONFIG_VIRTIO=1", "CONFIG_VIRTIO_PCI=1",
                    "CONFIG_VIRTIO_PCI_LEGACY=1", "CONFIG_VIRTIO_PCI_LIB=1", "CONFIG_VIRTIO_PCI_LIB_LEGACY=1",
                    "CONFIG_VIRTIO_DMA_SHARED_BUFFER=1", "CONFIG_VIRTIO_ANCHOR=1", "CONFIG_SHMEM=1", "CONFIG_SYNC_FILE=1"],
        "includes": ["drivers/gpu/drm/virtio", "drivers/virtio"],
        "keep": ["video/vga.h", "linux/virtio.h", "linux/virtio_config.h", "linux/virtio_ring.h",
                 "linux/virtio_byteorder.h", "linux/virtio_features.h", "linux/virtio_dma_buf.h",
                 "linux/virtio_anchor.h", "linux/virtio_pci_legacy.h", "linux/virtio_pci_modern.h",
                 "linux/virtio_pci_admin.h", "uapi/linux/virtio_config.h", "uapi/linux/virtio_ring.h",
                 "uapi/linux/virtio_types.h", "uapi/linux/virtio_ids.h", "uapi/linux/virtio_pci.h",
                 "uapi/linux/virtio_gpu.h", "uapi/linux/virtio_pcidev.h", "linux/virtio_gpu.h",
                 "linux/virtio_ids.h", "linux/virtio_pci.h", "linux/virtio_types.h"],
        "drm": True,
        "inf_ids": [("1AF4", "1050", "virtio-gpu")],
    },
    "vmwgfx": {
        # VMware SVGA II (VMware's own machines, QEMU's vmware-svga)
        "files": DRMTTM + ["drivers/gpu/drm/vmwgfx/" + f for f in
                  ("vmwgfx_execbuf.c", "vmwgfx_gmr.c", "vmwgfx_kms.c", "vmwgfx_drv.c", "vmwgfx_ioctl.c",
                   "vmwgfx_resource.c", "vmwgfx_ttm_buffer.c", "vmwgfx_cmd.c", "vmwgfx_irq.c", "vmwgfx_ldu.c",
                   "vmwgfx_overlay.c", "vmwgfx_gmrid_manager.c", "vmwgfx_fence.c", "vmwgfx_bo.c", "vmwgfx_scrn.c",
                   "vmwgfx_context.c", "vmwgfx_surface.c", "vmwgfx_prime.c", "vmwgfx_mob.c", "vmwgfx_shader.c",
                   "vmwgfx_cmdbuf_res.c", "vmwgfx_cmdbuf.c", "vmwgfx_stdu.c", "vmwgfx_cotable.c", "vmwgfx_so.c",
                   "vmwgfx_binding.c", "vmwgfx_msg.c", "vmwgfx_simple_resource.c", "vmwgfx_va.c", "vmwgfx_blit.c",
                   "vmwgfx_validation.c", "vmwgfx_page_dirty.c", "vmwgfx_streamoutput.c", "vmwgfx_devcaps.c",
                   "ttm_object.c", "vmwgfx_system_manager.c", "vmwgfx_gem.c", "vmwgfx_vkms.c",
                   "vmwgfx_cursor_plane.c")] +
                 ["drivers/gpu/drm/drm_gem_ttm_helper.c", "drivers/gpu/drm/drm_fbdev_ttm.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/gpu/drm/vmwgfx/vmwgfx_drv.c": "src/VIRTUAL/DRV/VMWGFX/GWVMWGFX.C",
                 "drivers/gpu/drm/vmwgfx/vmwgfx_kms.c": "src/VIRTUAL/DRV/VMWGFX/GWVMKMS.C",
                 "drivers/gpu/drm/vmwgfx/vmwgfx_msg.c": "src/VIRTUAL/DRV/VMWGFX/GWVMMSG.C"},
        "defines": ["CONFIG_DRM_VMWGFX=1", "CONFIG_DRM_TTM=1", "CONFIG_DRM_TTM_HELPER=1", "CONFIG_SHMEM=1",
                    "CONFIG_TMPFS=1", "CONFIG_IRQ_WORK=1", "CONFIG_SYNC_FILE=1", "CONFIG_MAPPING_DIRTY_HELPERS=1"],
        "includes": ["drivers/gpu/drm/vmwgfx"],
        "keep": ["video/vga.h"],
        "drm": True,
        "inf_ids": [("15AD", "0405", "SVGA II"), ("15AD", "0406", "SVGA III")],
    },
    "vmsvga1": {
        # the first VMware SVGA (15AD:0710), which vmwgfx does not know: a driver of our own
        "files": ["drivers/video/vgastate.c"],
        "gw": ["src/VIRTUAL/DRV/SVGA1/GWSVGA1.C"],
        "defines": [],
        "includes": ["drivers/gpu/drm/vmwgfx/device_include"],
        "keep": ["video/vga.h"],
        "drm": True,
        "inf_ids": [("15AD", "0710", "SVGA")],
    },
    "vboxvideo": {
        # VirtualBox's own adapter (VBoxVGA, VBoxSVGA in its HGSMI mode)
        "files": ["drivers/gpu/drm/vboxvideo/" + f for f in
                  ("hgsmi_base.c", "modesetting.c", "vbox_drv.c", "vbox_hgsmi.c", "vbox_irq.c", "vbox_main.c",
                   "vbox_mode.c", "vbox_ttm.c", "vbva_base.c")] + DRMTTM +
                 ["drivers/gpu/drm/drm_gem_ttm_helper.c", "drivers/gpu/drm/drm_gem_vram_helper.c",
                  "drivers/gpu/drm/drm_fbdev_ttm.c",
                  "lib/genalloc.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/gpu/drm/vboxvideo/vbox_drv.c": "src/VIRTUAL/DRV/VBOX/GWVBOX.C",
                 "drivers/gpu/drm/vboxvideo/vbox_main.c": "src/VIRTUAL/DRV/VBOX/GWVBMAIN.C"},
        "defines": ["CONFIG_DRM_VBOXVIDEO=1", "CONFIG_DRM_VRAM_HELPER=1", "CONFIG_DRM_TTM=1", "CONFIG_DRM_TTM_HELPER=1",
                    "CONFIG_GENERIC_ALLOCATOR=1", "CONFIG_SHMEM=1", "CONFIG_TMPFS=1"],
        "includes": ["drivers/gpu/drm/vboxvideo"],
        "keep": ["video/vga.h", "linux/genalloc.h", "linux/vbox_err.h"],
        "drm": True,
        "inf_ids": [("80EE", "BEEF", "Graphics Adapter")],
    },
    # ---- the other vendors ----------------------------------------------------------
    "s3": {
        # Trio, Vision, ViRGE, Trio3D
        "files": ["drivers/video/fbdev/s3fb.c"] + SVGALIB,
        "glue": {"drivers/video/fbdev/s3fb.c": "src/OTHER/DRV/S3/GWS3.C"},
        "defines": ["CONFIG_FB_S3=1", "CONFIG_FB_S3_DDC=1"],
        "keep": ["video/vga.h", "linux/svga.h"],
    },
    "matrox": {
        # Millennium, Millennium II, Mystique, G100 to G550
        "files": ["drivers/video/fbdev/matrox/" + f for f in
                  ("matroxfb_base.c", "matroxfb_accel.c", "matroxfb_DAC1064.c", "matroxfb_Ti3026.c", "matroxfb_misc.c",
                   "g450_pll.c", "matroxfb_g450.c", "matroxfb_crtc2.c", "i2c-matroxfb.c")] +
                 ["drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/matrox/matroxfb_base.c": "src/OTHER/DRV/MATROX/GWMATROX.C"},
        # G200 and later: no model of them yet
        "ids_skip": [(0x102B, 0x0525), (0x102B, 0x2527)],
        "defines": ["CONFIG_FB_MATROX=1", "CONFIG_FB_MATROX_MILLENIUM=1", "CONFIG_FB_MATROX_MYSTIQUE=1",
                    "CONFIG_FB_MATROX_G=1", "CONFIG_FB_MATROX_I2C=1"],
        "keep": ["video/vga.h", "uapi/linux/matroxfb.h"],
    },
    "tdfx": {
        # 3dfx Banshee, Voodoo3, Voodoo4 and 5
        "files": ["drivers/video/fbdev/tdfxfb.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/tdfxfb.c": "src/OTHER/DRV/TDFX/GWTDFX.C"},
        # Voodoo4 and 5: no model of them yet
        "ids_skip": [(0x121A, 0x0009)],
        "defines": ["CONFIG_FB_3DFX=1", "CONFIG_FB_3DFX_ACCEL=1", "CONFIG_FB_3DFX_I2C=1"],
        "keep": ["video/vga.h", "video/tdfx.h"],
    },
    "trident": {
        # TGUI 9440 to 9680, ProVidia, Cyber, CyberBlade, Image, Blade
        "files": ["drivers/video/fbdev/tridentfb.c", "drivers/video/fbdev/core/fb_ddc.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/tridentfb.c": "src/OTHER/DRV/TRIDENT/GWTRIDNT.C"},
        # the Cybers, 3D Image, Blade: no model of them yet
        "ids_skip": [(0x1023, 0x9880), (0x1023, 0x8400), (0x1023, 0x8420), (0x1023, 0x8500), (0x1023, 0x8520), (0x1023, 0x8600), (0x1023, 0x8620), (0x1023, 0x9540), (0x1023, 0x9750),
                     (0x1023, 0x9850), (0x1023, 0x9320), (0x1023, 0x9388), (0x1023, 0x9520), (0x1023, 0x9525), (0x1023, 0x9397), (0x1023, 0x939A), (0x1023, 0x8820), (0x1023, 0x9910), (0x1023, 0x9930)],
        "defines": ["CONFIG_FB_TRIDENT=1"],
        "keep": ["video/vga.h", "video/trident.h"],
    },
    "cirrusl": {
        # Cirrus Logic GD543x to GD5480, GD5462 and GD5465 (Laguna)
        "files": ["drivers/video/fbdev/cirrusfb.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/cirrusfb.c": "src/OTHER/DRV/CIRRUS/GWCIRFB.C"},
        # the laptops' chips and Laguna: no model of them yet
        "ids_skip": [(0x1013, 0x1202), (0x1013, 0x0038), (0x1013, 0x00D0), (0x1013, 0x00D4), (0x1013, 0x00D6)],
        "defines": ["CONFIG_FB_CIRRUS=1"],
        "keep": ["video/vga.h", "video/cirrus.h"],
    },
    "chips": {
        # Chips & Technologies 65550
        "files": ["drivers/video/fbdev/chipsfb.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/chipsfb.c": "src/OTHER/DRV/CHIPS/GWCHIPS.C"},
        "defines": ["CONFIG_FB_CT65550=1"],
        "keep": ["video/vga.h"],
    },
    "asiliant": {
        # Asiliant (Chips & Technologies) 69000
        "files": ["drivers/video/fbdev/asiliantfb.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/asiliantfb.c": "src/OTHER/DRV/CHIPS/GWASIL.C"},
        "defines": ["CONFIG_FB_ASILIANT=1"],
        "keep": ["video/vga.h"],
    },
    "neo": {
        # NeoMagic MagicGraph and MagicMedia
        "files": ["drivers/video/fbdev/neofb.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/neofb.c": "src/OTHER/DRV/NEO/GWNEO.C"},
        "defines": ["CONFIG_FB_NEOMAGIC=1"],
        "keep": ["video/vga.h", "video/neomagic.h"],
    },
    "savage": {
        "files": ["drivers/video/fbdev/savage/" + f for f in
                  ("savagefb_driver.c", "savagefb_accel.c", "savagefb-i2c.c")] +
                 ["drivers/video/fbdev/core/fb_ddc.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/savage/savagefb_driver.c": "src/OTHER/DRV/SAVAGE/GWSAVAGE.C"},
        "defines": ["CONFIG_FB_SAVAGE=1", "CONFIG_FB_SAVAGE_I2C=1", "CONFIG_FB_SAVAGE_ACCEL=1"],
        "keep": ["video/vga.h"],
    },
    "sis": {
        # SiS 300 to 340, 540, 630, 650 to 760, XGI Volari
        "files": ["drivers/video/fbdev/sis/" + f for f in
                  ("sis_main.c", "sis_accel.c", "init.c", "init301.c", "initextlfb.c")] + ["drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/sis/sis_main.c": "src/OTHER/DRV/SIS/GWSIS.C"},
        "defines": ["CONFIG_FB_SIS=1", "CONFIG_FB_SIS_300=1", "CONFIG_FB_SIS_315=1"],
        "keep": ["video/vga.h", "video/sisfb.h", "uapi/video/sisfb.h"],
    },
    "vt8623": {
        # VIA CLE266
        "files": ["drivers/video/fbdev/vt8623fb.c"] + SVGALIB,
        "glue": {"drivers/video/fbdev/vt8623fb.c": "src/OTHER/DRV/VIA/GWVT8623.C"},
        "defines": ["CONFIG_FB_VT8623=1"],
        "keep": ["video/vga.h", "linux/svga.h"],
    },
    "via": {
        # VIA UniChrome and Chrome9
        "files": ["drivers/video/fbdev/via/" + f for f in
                  ("viafbdev.c", "hw.c", "via_i2c.c", "dvi.c", "lcd.c", "ioctl.c", "accel.c", "via_utility.c",
                   "vt1636.c", "global.c", "tblDPASetting.c", "viamode.c", "via-core.c",
                   "via_modesetting.c", "via_clock.c", "via_aux.c", "via_aux_edid.c", "via_aux_vt1636.c",
                   "via_aux_vt1632.c", "via_aux_vt1631.c", "via_aux_vt1625.c", "via_aux_vt1622.c", "via_aux_vt1621.c",
                   "via_aux_sii164.c", "via_aux_ch7301.c")] + ["drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/via/via-core.c": "src/OTHER/DRV/VIA/GWVIACOR.C"},
        "defines": ["CONFIG_FB_VIA=1", "CONFIG_FB_VIA_X_COMPATIBILITY=1"],
        "keep": ["video/vga.h", "linux/via-core.h", "linux/via_i2c.h", "linux/via-gpio.h"],
    },
    "ark": {
        # ARK Logic 2000PV and MT
        "files": ["drivers/video/fbdev/arkfb.c"] + SVGALIB,
        "glue": {"drivers/video/fbdev/arkfb.c": "src/OTHER/DRV/ARK/GWARK.C"},
        "defines": ["CONFIG_FB_ARK=1"],
        "keep": ["video/vga.h", "linux/svga.h"],
    },
    "kyro": {
        # STMicroelectronics Kyro (PowerVR 3)
        "files": ["drivers/video/fbdev/kyro/" + f for f in
                  ("fbdev.c", "STG4000InitDevice.c", "STG4000VTG.c", "STG4000Ramdac.c", "STG4000OverlayDevice.c")] +
                 ["drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/kyro/fbdev.c": "src/OTHER/DRV/KYRO/GWKYRO.C"},
        "defines": ["CONFIG_FB_KYRO=1"],
        "keep": ["video/vga.h", "video/kyro.h"],
    },
    "pm2": {
        # 3Dlabs Permedia 2, 2V, 4
        "files": ["drivers/video/fbdev/pm2fb.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/pm2fb.c": "src/OTHER/DRV/PERMEDIA/GWPM2.C"},
        "defines": ["CONFIG_FB_PM2=1"],
        "keep": ["video/vga.h", "video/permedia2.h", "video/cvisionppc.h"],
    },
    "pm3": {
        # 3Dlabs Permedia 3
        "files": ["drivers/video/fbdev/pm3fb.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/pm3fb.c": "src/OTHER/DRV/PERMEDIA/GWPM3.C"},
        "defines": ["CONFIG_FB_PM3=1"],
        "keep": ["video/vga.h", "video/pm3fb.h"],
    },
    "sm712": {
        # Silicon Motion Lynx EM and 3DM
        "files": ["drivers/video/fbdev/sm712fb.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/sm712fb.c": "src/OTHER/DRV/SMI/GWSM712.C"},
        "defines": ["CONFIG_FB_SM712=1"],
        "keep": ["video/vga.h"],
    },
    "mgag200": {
        # Matrox G200 of PCI cards and servers
        "files": ["drivers/gpu/drm/mgag200/" + f for f in
                  ("mgag200_bmc.c", "mgag200_ddc.c", "mgag200_drv.c", "mgag200_g200.c", "mgag200_g200eh.c",
                   "mgag200_g200eh3.c", "mgag200_g200eh5.c", "mgag200_g200er.c", "mgag200_g200ev.c", "mgag200_g200ew3.c",
                   "mgag200_g200se.c", "mgag200_g200wb.c", "mgag200_mode.c", "mgag200_vga.c", "mgag200_vga_bmc.c")] +
                 ["drivers/video/vgastate.c"],
        "glue": {"drivers/gpu/drm/mgag200/mgag200_drv.c": "src/OTHER/DRV/MATROX/GWMGAG2.C"},
        "defines": ["CONFIG_DRM_MGAG200=1", "CONFIG_SHMEM=1", "CONFIG_I2C=1", "CONFIG_I2C_ALGOBIT=1"],
        "includes": ["drivers/gpu/drm/mgag200"],
        "keep": ["video/vga.h"],
        "drm": True,
    },
    "ast": {
        # ASPEED AST2000 to AST2700 (servers)
        "files": ["drivers/gpu/drm/ast/" + f for f in
                  ("ast_2000.c", "ast_2100.c", "ast_2200.c", "ast_2300.c", "ast_2400.c", "ast_2500.c", "ast_2600.c",
                   "ast_cursor.c", "ast_ddc.c", "ast_dp501.c", "ast_dp.c", "ast_drv.c", "ast_mm.c", "ast_mode.c",
                   "ast_post.c", "ast_sil164.c", "ast_vbios.c", "ast_vga.c")] + ["drivers/video/vgastate.c"],
        "glue": {"drivers/gpu/drm/ast/ast_drv.c": "src/OTHER/DRV/ASPEED/GWAST.C"},
        "defines": ["CONFIG_DRM_AST=1", "CONFIG_SHMEM=1", "CONFIG_I2C=1", "CONFIG_I2C_ALGOBIT=1"],
        "includes": ["drivers/gpu/drm/ast"],
        "keep": ["video/vga.h"],
        "drm": True,
    },
    "aty": {
        "files": ["drivers/video/fbdev/aty/" + f for f in
                  ("atyfb_base.c", "mach64_ct.c", "mach64_accel.c", "mach64_cursor.c", "mach64_gx.c")],
        "glue": {"drivers/video/fbdev/aty/atyfb_base.c": "src/AMD/DRV/ATY/GWATY.C"},
        "defines": ["CONFIG_FB_ATY=1", "CONFIG_FB_ATY_CT=1", "CONFIG_FB_ATY_GX=1",
                    "CONFIG_FB_ATY_GENERIC_LCD=1"],
        "keep": ["video/mach64.h"],
    },
    "riva": {
        "files": ["drivers/video/fbdev/riva/" + f for f in ("fbdev.c", "riva_hw.c", "nv_driver.c")] +
                 ["drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/riva/fbdev.c": "src/NVIDIA/DRV/RIVA/GWRIVA.C"},
        "defines": ["CONFIG_FB_RIVA=1"],
        "keep": ["video/vga.h"],
        # in rivafb's table, but riva_get_arch knows no architecture for it
        "ids_skip": [(0x10DE, 0x00A0)],
    },
    "nvidia": {
        "files": ["drivers/video/fbdev/nvidia/" + f for f in
                  ("nvidia.c", "nv_hw.c", "nv_setup.c", "nv_accel.c", "nv_i2c.c", "nv_of.c")] +
                 ["drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/nvidia/nvidia.c": "src/NVIDIA/DRV/NVIDIAFB/GWNVIDIA.C"},
        "defines": ["CONFIG_FB_NVIDIA=1", "CONFIG_FB_NVIDIA_I2C=1"],
        "keep": ["video/vga.h"],
        # nvidiafb binds every NVIDIA display device and picks by chip
        # family (nvidia_get_arch); the TNT family (0x0020) stays with rivafb
        "ids_pciids": {"vendor": "10DE", "families": [
            0x0100, 0x0110, 0x0150, 0x0170, 0x0180, 0x01A0, 0x01F0,
            0x0200, 0x0250, 0x0280,
            0x0300, 0x0310, 0x0320, 0x0330, 0x0340,
            0x0040, 0x00C0, 0x0120, 0x0140, 0x0160, 0x01D0, 0x0090, 0x0210, 0x0220, 0x0240,
            0x0290, 0x0390, 0x03D0]},
    },
    "intelfb": {
        # intelfb left Linux in 6.8: FETCH.PY puts the 6.7 version back
        "files": ["drivers/video/fbdev/intelfb/" + f for f in
                  ("intelfbdrv.c", "intelfbhw.c", "intelfb_i2c.c")] + ["drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/intelfb/intelfbdrv.c": "src/INTEL/DRV/INTELFB/GWINTELF.C"},
        "defines": ["CONFIG_FB_INTEL=1", "CONFIG_FB_INTEL_I2C=1"],
        "keep": ["video/vga.h"],
    },
    "i740": {
        "files": ["drivers/video/fbdev/i740fb.c", "drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/i740fb.c": "src/INTEL/DRV/I740/GWI740.C"},
        "defines": ["CONFIG_FB_I740=1"],
        "keep": ["video/vga.h"],
    },
    "i810": {
        "files": ["drivers/video/fbdev/i810/" + f for f in
                  ("i810_main.c", "i810_accel.c", "i810_gtf.c", "i810-i2c.c")] + ["drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/i810/i810_main.c": "src/INTEL/DRV/I810/GWI810.C"},
        "defines": ["CONFIG_FB_I810=1", "CONFIG_FB_I810_GTF=1", "CONFIG_FB_I810_I2C=1"],
        "keep": ["video/vga.h"],
    },
    "radeon": {
        "files": ["drivers/video/fbdev/aty/" + f for f in
                  ("radeon_base.c", "radeon_pm.c", "radeon_monitor.c", "radeon_accel.c", "radeon_i2c.c")] +
                 ["drivers/video/vgastate.c"],
        "glue": {"drivers/video/fbdev/aty/radeon_base.c": "src/AMD/DRV/RADEON/GWRADEON.C"},
        "defines": ["CONFIG_FB_RADEON=1", "CONFIG_FB_RADEON_I2C=1"],
        "keep": ["video/radeon.h", "video/vga.h"],
    },
    "aty128": {
        "files": ["drivers/video/fbdev/aty/aty128fb.c"],
        "glue": {"drivers/video/fbdev/aty/aty128fb.c": "src/AMD/DRV/ATY128/GWAT128.C"},
        "defines": ["CONFIG_FB_ATY128=1"],
        "keep": ["video/aty128.h"],
    },
}

KEEP = ["linux/fb.h", "uapi/linux/fb.h", "linux/vesa.h", "linux/agp_backend.h"]
EXTRA = ["linux/pci_ids.h", "uapi/linux/pci_regs.h"]

# GPUWIN code built with the Linux headers (LKPI.H forced in)
CORE = ["src/COMMON/LKPI/LKPILIB.C", "src/COMMON/LKPI/LKPIPCI.C", "src/COMMON/LKPI/LKPIFB.C", "src/COMMON/LKPI/LKPII2C.C",
        "src/COMMON/LKPI/LKPIAGP.C", "src/COMMON/LKPI/LKPIKRN.C", "src/COMMON/LKPI/LKPIMM.C", "src/COMMON/LKPI/LKPIEXT.C",
        "src/COMMON/LKPI/LKPISCH.C", "src/COMMON/LKPI/LKPIOTH.C",
        "src/COMMON/CORE/GWMODE.C", "src/COMMON/CORE/GWCORE.C", "src/COMMON/SND/GWSND.C"]


def run(cmd, cwd=None):
    r = subprocess.run(cmd, capture_output=True, text=True, cwd=cwd)
    if r.returncode:
        sys.stdout.write(r.stdout + r.stderr)
        sys.exit("command failed: " + " ".join(cmd[:6]) + " ...")
    return r


# GPUWIN's vendor packages: the Linux drivers in each and the 8.3 base name of
# its files (GWAMD.SYS, GWAMD.DLL, GWAMD.386, GWAMD.INF, ...)
VENDORS = {
    "AMD": (["aty", "aty128", "radeon", "radeonkms", "amdgpu"], "GWAMD"),
    "INTEL": (["i740", "i810", "intelfb", "i915", "xe"], "GWINTEL"),
    "NVIDIA": (["riva", "nvidia", "nouveau"], "GWNV"),
    "VIRTUAL": (["bochs", "cirrus", "qxl", "virtio", "vmwgfx", "vmsvga1", "vboxvideo"], "GWVIRT"),
    # S3, Matrox, 3dfx, Trident, Cirrus Logic, Chips & Technologies, NeoMagic, ARK, ST, 3Dlabs, Silicon
    # Motion, VIA, SiS, XGI, ASPEED: what the bench has seen. viafb takes the CLE266 (1106:3122) with
    # fills, copies and the pointer; vt8623fb, which has neither, stays on the bench alone
    "OTHER": (["s3", "matrox", "tdfx", "trident", "cirrusl", "asiliant", "savage", "neo", "ark", "kyro", "pm2", "pm3",
               "sm712", "via", "sis", "chips", "mgag200", "ast"], "GWOTHER"),
}


# Windows 3.x/9x and MS-DOS: the GPU drivers of a package in one file per
# generation (GWAMD1.BIN, GWAMD2.BIN, ...), of which only the one with the
# computer's adapter is loaded - amdgpu alone is 10 MB
PARTS = {
    "AMD": [["aty", "aty128", "radeon"], ["radeonkms"], ["amdgpu"]],
    "INTEL": [["i740", "i810", "intelfb"], ["i915"], ["xe"]],
    "NVIDIA": [["riva", "nvidia"], ["nouveau"]],
}


def vendor_parts():
    """[(driver sets, file name without .BIN)] of the build's driver files"""
    v = os.environ.get("GW_VENDOR")
    sets, name = vendor_build()
    if v not in PARTS or os.environ.get("GW_DSETS"):
        return [(sets, name)]
    return [(p, "%s%d" % (name, i + 1)) for i, p in enumerate(PARTS[v])]


def vendor_build():
    """GW_VENDOR (AMD, INTEL, NVIDIA, VIRTUAL) for one vendor's package:
    (its driver sets, its lower-case base name); otherwise None"""
    v = os.environ.get("GW_VENDOR")
    if not v:
        return None
    if v not in VENDORS:
        sys.exit("GW_VENDOR: one of " + ", ".join(VENDORS))
    if os.environ.get("GW_DSETS"):      # test builds: other driver sets under the vendor's names
        return os.environ["GW_DSETS"].split(","), VENDORS[v][1].lower()
    return VENDORS[v][0], VENDORS[v][1].lower()

STUB = {"dir": None, "same": False, "names": None}


def _tree_hash(top):
    import hashlib
    h = hashlib.sha1()
    for d, dirs, files in sorted(os.walk(top)):
        dirs.sort()
        for f in sorted(files):
            p = os.path.join(d, f)
            h.update(os.path.relpath(p, top).encode() + b"\0")
            with open(p, "rb") as g:
                h.update(g.read())
    return h.hexdigest()


def cc_all(jobs):
    """cc() for many (cmd, obj) pairs at once, on every processor (GW_JOBS
    to choose); a list of whether each was compiled"""
    import concurrent.futures
    n = int(os.environ.get("GW_JOBS", "0")) or os.cpu_count() or 1
    with concurrent.futures.ThreadPoolExecutor(max_workers=n) as ex:
        return list(ex.map(lambda j: cc(j[0], j[1]), jobs))


def cc(cmd, obj):
    """compile unless obj is newer than every file it was made from with the same command
    line (gcc -MMD); the stub header tree, made again by every build, counts as unchanged
    when its content is"""
    dep, key = obj + ".d", obj + ".cmd"
    line = "\0".join(cmd)
    if os.path.exists(obj) and os.path.exists(dep) and os.path.exists(key):
        with open(key) as f:
            same = f.read() == line
        if same:
            with open(dep) as f:
                text = f.read().replace("\\\n", " ")
            deps = text.split(":", 1)[1].split() if ":" in text else []
            om = os.path.getmtime(obj)
            stubd = STUB["dir"]
            fresh = True
            for d in deps:
                if STUB["same"] and stubd and os.path.abspath(d).startswith(stubd + os.sep):
                    continue
                if not os.path.exists(d) or os.path.getmtime(d) > om:
                    fresh = False
                    break
            if fresh:
                return False
    run(cmd + ["-MMD", "-MF", dep])
    with open(key, "w") as f:
        f.write(line)
    return True


def stubs(up, stub, dsets):
    """Linux header tree for the driver sets: empty stubs, real headers kept."""
    linux = os.path.join(up, "linux")
    # a stub left from a build with other driver sets could hide a real header
    if os.path.isdir(stub):
        shutil.rmtree(stub)
    srcs, keep = [], list(KEEP)
    for ds in dsets:
        d = DRIVERS[ds]
        srcs += [os.path.join(linux, f) for f in d["files"]]
        keep += d["keep"]
        srcs += [os.path.join(ROOT, f) for f in d.get("gw", [])]
    srcs += [os.path.join(linux, f) for f in FBCORE]
    if any(DRIVERS[ds].get("drm") for ds in dsets):
        srcs += [os.path.join(linux, f) for f in DRMCORE + DRMLIB]
        keep += DRMKEEP
        srcs += [os.path.join(ROOT, f) for f in DRMLKPI]
    # LKPI's own sources include upstream headers too (LKPIAGP.C: linux/agp_backend.h)
    srcs += [os.path.join(ROOT, f) for f in CORE if f.upper().endswith(".C")]
    # headers a driver set gets before its own (-include): the kernel pulls
    # them in through headers LKPI does not have
    force = stub.rstrip(os.sep) + ".force.h"
    with open(force, "w") as f:
        for ds in dsets:
            for h in DRIVERS[ds].get("force", []):
                f.write("#include <%s>\n" % h)
    srcs.append(force)
    cmd = [sys.executable, "-I", os.path.join(ROOT, "tools", "MKSTUBS.PY"), linux, stub]
    for k in keep:
        cmd += ["--keep", k]
    for ds in dsets:
        for x in DRIVERS[ds].get("includes", []):
            cmd += ["--inc", os.path.join(linux, x)]
    cmd += ["--overlay", os.path.join(ROOT, "src", "COMMON", "LKPI", "INC")]
    run(cmd + ["--"] + srcs)
    for e in EXTRA + [x for ds in dsets for x in DRIVERS[ds].get("extra", [])]:
        dst = os.path.join(stub, e)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(os.path.join(linux, "include", e), "rb") as f, open(dst, "wb") as g:
            g.write(f.read())
    # generated headers (host programs over upstream data) at the stub root
    for ds in dsets:
        for prog, data, hdr in GEN.get(ds, []):
            exe = os.path.join(stub, ".gen-" + os.path.basename(prog)[:-2])
            if not os.path.exists(exe):
                run(["gcc", "-O1", "-o", exe, os.path.join(linux, prog)])
            if isinstance(hdr, tuple):          # a program that takes the names of its two output files
                os.makedirs(os.path.dirname(os.path.join(stub, hdr[0])), exist_ok=True)
                run([exe, os.path.join(linux, data)] + [os.path.join(stub, h) for h in hdr])
                continue
            out = run([exe, os.path.join(linux, data)]).stdout
            with open(os.path.join(stub, hdr), "w") as g:
                g.write(out)
    # the adapters' names (tools/MKNAMES.PY) for the devices of these driver sets
    from importlib import machinery, util
    ldr = machinery.SourceFileLoader("mknames", os.path.join(ROOT, "tools", "MKNAMES.PY"))
    mk = util.module_from_spec(util.spec_from_loader("mknames", ldr))
    ldr.exec_module(mk)
    STUB["names"] = os.path.abspath(stub).rstrip(os.sep) + ".names.c"
    text = mk.names_c(up, dsets)
    if not os.path.exists(STUB["names"]) or open(STUB["names"]).read() != text:
        with open(STUB["names"], "w") as f:
            f.write(text)
    # the objects of the last build stay valid if the tree did not change (cc)
    h = _tree_hash(stub)
    hf = stub.rstrip(os.sep) + ".sha1"
    old = open(hf).read() if os.path.exists(hf) else ""
    STUB["dir"] = os.path.abspath(stub)
    STUB["same"] = old == h
    with open(hf, "w") as f:
        f.write(h)


def linux_units(up, dsets):
    """(source, extra compiler flags) of everything built with LKPI.H."""
    linux = os.path.join(up, "linux")
    units, seen = [], set()
    # the DRM core first: LKPI runs initcalls in link order (drm_core_init
    # before the drivers' module_init)
    if any(DRIVERS[ds].get("drm") for ds in dsets):
        for f in DRMCORE:
            units.append((os.path.join(linux, f), ["-D" + x for x in DRMDEFS] +
                          ["-I" + os.path.join(linux, "drivers", "gpu", "drm")]))
        for f in DRMLIB:
            units.append((os.path.join(linux, f), ["-D" + x for x in DRMDEFS]))
        units += [(os.path.join(ROOT, f), ["-D" + x for x in DRMDEFS]) for f in DRMLKPI]
    else:
        units.append((os.path.join(ROOT, "src", "COMMON", "CORE", "GWKMSNO.C"), []))
    for ds in dsets:
        d = DRIVERS[ds]
        dflags = ["-D" + x for x in d["defines"] + (DRMDEFS if d.get("drm") else [])]
        dflags += ["-I" + os.path.join(linux, x) for x in d.get("includes", [])]
        for h in d.get("force", []):
            dflags += ["-include", h]
        for g in d.get("gw", []):
            # GWXESTUB.C has what i915's glue has too, where that is built as well
            units.append((os.path.join(ROOT, g), dflags + (["-DGW_WITH_I915"] if ds == "xe" and "i915" in dsets else [])))
        for f in d["files"]:
            if f in seen:
                continue            # shared by two driver sets (vgastate.c)
            seen.add(f)
            g = d.get("glue", {}).get(f)
            if g:
                units.append((os.path.join(ROOT, g), dflags + ["-I" + os.path.dirname(os.path.join(linux, f))]))
            else:
                units.append((os.path.join(linux, f), dflags))
    if any(DRIVERS[ds].get("drm") for ds in dsets) and not any(f.endswith("ttm/ttm_device.c") for f in seen):
        # (GWKMS.C's weak reference to it does not work in 64-bit Windows files)
        units.append((os.path.join(ROOT, "src", "COMMON", "CORE", "GWNOTTM.C"), ["-D" + x for x in DRMDEFS]))
    for f in FBCORE:
        if f not in seen:
            seen.add(f)
            # LKPIFB.C's fb_edid_to_monspecs keeps the EDID bytes, then calls this one
            units.append((os.path.join(linux, f), ["-Dfb_edid_to_monspecs=lkpi_fbmon_edid"]
                          if f.endswith("/fbmon.c") else []))
    units += [(os.path.join(ROOT, f), []) for f in CORE]
    units.append((STUB["names"], ["-I" + os.path.join(ROOT, "src", "COMMON", "CORE")]))
    return units


def lkpi_flags(stub):
    return ["-ffreestanding", "-nostdinc", "-fno-builtin", "-fno-stack-protector",
            "-fno-asynchronous-unwind-tables", "-mno-sse", "-mno-mmx", "-O2", "-Wall",
            "-Wno-unused-function", "-Wno-unused-variable", "-Wno-comment",
            "-Werror=implicit-function-declaration", "-Werror=int-conversion", "-Werror=implicit-int",
            "-Werror=incompatible-pointer-types",
            "-I" + stub, "-I" + os.path.join(ROOT, "src", "COMMON", "LKPI"), "-include", "LKPI.H"]


def obj_name(src):
    """object file name: parent directory and file, so that equal names in
    different drivers (fbdev.c, ...) do not collide"""
    b = os.path.basename(src).lower()
    d = os.path.basename(os.path.dirname(src)).lower()
    return d + "_" + b[:b.rindex(".")] + ".o"
