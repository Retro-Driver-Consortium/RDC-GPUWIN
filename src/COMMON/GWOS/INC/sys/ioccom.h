/*
 * GPUWIN: <sys/ioccom.h> for DRM's headers on Windows (drm.h takes this
 * name outside Linux): the Linux ioctl number encoding, which GPUWIN's
 * kernel side decodes.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_SYS_IOCCOM_H
#define GPUWIN_SYS_IOCCOM_H
#include "../../GWDRMIO.H"
/* the uapi headers as Linux has them, not as installed (headers_install drops these) */
#ifndef __user
#define __user
#endif
#endif
