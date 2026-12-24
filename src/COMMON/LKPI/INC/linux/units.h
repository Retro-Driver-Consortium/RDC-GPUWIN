/*
 * GPUWIN LKPI overlay for linux/units.h: the SI and conversion constants.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LINUX_UNITS_H
#define GPUWIN_LINUX_UNITS_H

#define NANO 1000000000UL
#define MICRO 1000000UL
#define MILLI 1000UL
#define CENTI 100UL
#define DECI 10UL
#define DECA 10UL
#define HECTO 100UL
#define KILO 1000UL
#define MEGA 1000000UL
#define GIGA 1000000000UL
#define HZ_PER_KHZ 1000UL
#define HZ_PER_MHZ 1000000UL
#define KHZ_PER_MHZ 1000UL
#define MILLIWATT_PER_WATT 1000UL
#define MICROWATT_PER_MILLIWATT 1000UL
#define MICROWATT_PER_WATT 1000000UL
#define MILLIDEGREE_PER_DEGREE 1000
#define MILLIDEGREE_PER_DECIDEGREE 100
#define ABSOLUTE_ZERO_MILLICELSIUS -273150

static inline long kelvin_to_millicelsius(long t) { return t * 1000 + ABSOLUTE_ZERO_MILLICELSIUS; }
static inline long millicelsius_to_kelvin(long t) { return (t - ABSOLUTE_ZERO_MILLICELSIUS) / 1000; }

#endif
