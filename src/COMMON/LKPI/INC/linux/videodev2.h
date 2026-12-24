/* SPDX-License-Identifier: GPL-2.0-only
 * GPUWIN: the part of V4L2's control interface that matroxfb's outputs use
 * (values and layouts of Linux's uapi/linux/videodev2.h and v4l2-controls.h) */
#ifndef GPUWIN_VIDEODEV2_H
#define GPUWIN_VIDEODEV2_H

#define V4L2_CTRL_TYPE_INTEGER 1
#define V4L2_CTRL_TYPE_BOOLEAN 2
#define V4L2_CTRL_FLAG_DISABLED 0x0001
#define V4L2_CID_BASE 0x00980900
#define V4L2_CID_BRIGHTNESS (V4L2_CID_BASE + 0)
#define V4L2_CID_CONTRAST (V4L2_CID_BASE + 1)
#define V4L2_CID_SATURATION (V4L2_CID_BASE + 2)
#define V4L2_CID_HUE (V4L2_CID_BASE + 3)
#define V4L2_CID_GAMMA (V4L2_CID_BASE + 16)
#define V4L2_CID_PRIVATE_BASE 0x08000000
#define V4L2_CAP_VIDEO_OUTPUT 0x00000002

struct v4l2_capability {
	__u8 driver[16];
	__u8 card[32];
	__u8 bus_info[32];
	__u32 version;
	__u32 capabilities;
	__u32 device_caps;
	__u32 reserved[3];
};

struct v4l2_control {
	__u32 id;
	__s32 value;
};

struct v4l2_queryctrl {
	__u32 id;
	__u32 type;
	__u8 name[32];
	__s32 minimum;
	__s32 maximum;
	__s32 step;
	__s32 default_value;
	__u32 flags;
	__u32 reserved[2];
};

#define VIDIOC_QUERYCAP _IOR('V', 0, struct v4l2_capability)
#define VIDIOC_G_CTRL _IOWR('V', 27, struct v4l2_control)
#define VIDIOC_S_CTRL _IOWR('V', 28, struct v4l2_control)
#define VIDIOC_QUERYCTRL _IOWR('V', 36, struct v4l2_queryctrl)

#endif
