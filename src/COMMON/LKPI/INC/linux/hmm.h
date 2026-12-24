/*
 * GPUWIN LKPI overlay for linux/hmm.h: the range type drivers embed (amdgpu)
 * without CONFIG_HMM_MIRROR; GPUWIN mirrors no user address spaces.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LINUX_HMM_H
#define GPUWIN_LINUX_HMM_H

struct mmu_interval_notifier;

enum hmm_pfn_flags {
	HMM_PFN_VALID = 1UL << (BITS_PER_LONG - 1),
	HMM_PFN_WRITE = 1UL << (BITS_PER_LONG - 2),
	HMM_PFN_ERROR = 1UL << (BITS_PER_LONG - 3),
	HMM_PFN_REQ_FAULT = HMM_PFN_VALID,
	HMM_PFN_REQ_WRITE = HMM_PFN_WRITE,
	HMM_PFN_FLAGS = HMM_PFN_VALID | HMM_PFN_WRITE | HMM_PFN_ERROR,
};

struct hmm_range {
	struct mmu_interval_notifier *notifier;
	unsigned long notifier_seq;
	unsigned long start;
	unsigned long end;
	unsigned long *hmm_pfns;
	unsigned long default_flags;
	unsigned long pfn_flags_mask;
	void *dev_private_owner;
};

static inline struct page *hmm_pfn_to_page(unsigned long hmm_pfn)
{
	(void)hmm_pfn;
	return NULL;
}

static inline int hmm_range_fault(struct hmm_range *range)
{
	(void)range;
	return -EFAULT;
}

#endif
