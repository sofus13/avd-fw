// SPDX-License-Identifier: MIT

#ifndef __AVD_H__
#define __AVD_H__

#include "util.h"

#define AVD_MAX_INST	512

#if AVD_VER == 2 || (AVD_VER == 5 && AVD_TIER == 0)
#define AVD_OP_EXEC_FIFO_MASK	7
#else
#define AVD_OP_EXEC_FIFO_MASK	15
#endif

#define AVD_CAPABILITY_HEVC BIT(0)
#define AVD_CAPABILITY_H264 BIT(1)
#define AVD_CAPABILITY_VP9  BIT(2)
#define AVD_CAPABILITY_AV1  BIT(3)

#define AVD_CONFIG_MAGIC    ((u32)'A' | ((u32)'V' << 8) | ((u32)'D' << 16) | ((u32)'c' << 24))

struct avd_config {
    u32 magic;
    u32 codecs;
    u32 _pad[62];
};

#define MSG_VAL(t)	((t) & 0xffff)
#define MSG_STATUS(t)	((t) << 28)

enum status {
	STS_OK = 1,
	STS_ERR_DEC = 2,
	STS_ERR_IRQ = 3,
	STS_ERR_SYSIRQ = 4,
};

enum avd_codec {
	AVD_CODEC_HEVC = 0,
	AVD_CODEC_H264 = 1,
	AVD_CODEC_VP9 = 2,
	AVD_CODEC_AV1 = 3
};

struct avd_segment {
	u32 num;
	u32 instructions[AVD_MAX_INST];
};

struct avd_job {
	enum avd_codec codec;
	u32 dest;
	u32 num;
	u32 num_submit;
	u64 iova;
	u64 insn;
};

#endif /* __AVD_H__ */
