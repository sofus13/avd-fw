// SPDX-License-Identifier: MIT

#include "avd.h"

#include "irq.h"
#include "util.h"

#include "hw/reg/reg.h"
#include "hw/tunables/tunables.h"

/* offset to vp for codec x */
const static int vp_tlb[4] = {
	[AVD_CODEC_HEVC] = 0,
#if AVD_VER == 2
	[AVD_CODEC_H264] = 2,
	[AVD_CODEC_VP9] = 3,
#else
	[AVD_CODEC_H264] = 4,
	[AVD_CODEC_VP9] = 8,
	[AVD_CODEC_AV1] = 9,
#endif
};

extern void _start(void);

__attribute__((section(".vectors"), used))
static void (*const vector_table[])(void) = {
	(void *)SP,
	_start,
	irq_nmi,
	irq_hardfault,
	irq_memmanage,
	irq_busfault,
	irq_usagefault,
	0,
	0,
	0,
	0,
	irq_svcall,
	0,
	0,
	irq_pendsv,
	irq_systick,

	irq0, irq1, irq2, irq3, irq4, irq5, irq6, irq7, irq8, irq9, irq10, irq11,
	irq12, irq13, irq14, irq15, irq16, irq17, irq18, irq19, irq20, irq21,
	irq22, irq23, irq24, irq25, irq26, irq27, irq28, irq29, irq30, irq31,
	irq32, irq33, irq34, irq35, irq36, irq37, irq38, irq39, irq40, irq41,
	irq42, irq43, irq44, irq45, irq46, irq47, irq48, irq49, irq50, irq51,
	irq52, irq53, irq54, irq55, irq56, irq57, irq58, irq59, irq60, irq61,
	irq62, irq63, irq64, irq65, irq66, irq67, irq68, irq69, irq70, irq71,
	irq72, irq73, irq74, irq75, irq76, irq77, irq78, irq79, irq80, irq81,
	irq82, irq83, irq84, irq85, irq86, irq87, irq88, irq89, irq90, irq91,
	irq92, irq93, irq94, irq95, irq96, irq97, irq98, irq99, irq100, irq101,
	irq102, irq103, irq104, irq105, irq106, irq107, irq108, irq109, irq110,
	irq111, irq112, irq113, irq114, irq115, irq116, irq117, irq118, irq119,
	irq120, irq121, irq122, irq123, irq124, irq125, irq126, irq127, irq128,
	irq129, irq130, irq131, irq132, irq133, irq134, irq135, irq136, irq137,
	irq138, irq139, irq140
};

void apply_tunables()
{
	int n_tunables, i = 0;

	n_tunables = sizeof(avd_tunables) / sizeof(struct tunable);

	for (i = 0; i < n_tunables; i++) {
		u32 val, old_val;

		u32 *reg = REG(DECODE_CTRL_BASE + avd_tunables[i].off);

		old_val = reg_read(reg);
		val = old_val & ~avd_tunables[i].mask;
		val |= avd_tunables[i].val;
		/* always write */
		reg_write(reg, val);
	}
}

static void configure(u64 iova, int vp, int fifo)
{
#if AVD_VER > 2
	if (iova >> 32)
		reg_write(AVD_VP_INSN_FIFO_IOVA_HI(fifo), iova >> 32);
#endif
	reg_write(AVD_VP_INSN_FIFO_IOVA_LO(fifo), iova & 0xffffffff);

	reg_write(AVD_VP_INSN_FIFO_MASK(fifo), 0);
	reg_write(AVD_VP_INSN_FIFO_CACH(fifo), 0);
	reg_write(AVD_VP_INSN_FIFO_XFER(fifo), 0);
#if AVD_VER == 2
	reg_write(AVD_CTRL_CM3_IRQ_MASK,
		  AVD_VP_CM3_MASK << (vp * 5) | (AVD_PP_CM3_MASK << 20) |
		  reg_read(AVD_CTRL_CM3_IRQ_MASK));
#else
	reg_write(AVD_VP_CTRL_CM3_IRQ_MASK(vp), AVD_VP_CM3_MASK |
		  reg_read(AVD_VP_CTRL_CM3_IRQ_MASK(vp)));
	reg_write(AVD_PP_CTRL_CM3_IRQ_MASK, AVD_PP_CM3_MASK |
		  reg_read(AVD_PP_CTRL_CM3_IRQ_MASK));
#endif
}

static void piodma_transfer(u64 iova, int size)
{
	reg_write(CM3_PIODMA_SRC_ADDR_LO, iova & 0xffffffff);
	reg_write(CM3_PIODMA_SRC_ADDR_HI, iova >> 32);
	reg_write(CM3_PIODMA_COMMAND, BIT(0) | BIT(4) |
		 (size + 4) << 6);

	while (!(reg_read(CM3_PIODMA_IRQ_STATUS) & PIODMA_DONE));
	reg_write(CM3_PIODMA_IRQ_STATUS, PIODMA_DONE);
}

static int avd_queue_wait(int vp)
{
	u32 max = reg_read(DECODE_VP_QUEUE_MAX(vp));

	/*
	 * There should be a way to catch the full queue without loosing
	 * instructions, i.e. this is called before the first write when the
	 * queue is full.
	 * The 'vp_not_full' interrupt would be enabled and we could wfi
	 */

	if (reg_read(DECODE_VP_QUEUE(vp)) == max)
		/* no reason to keep going */
		return 1;

	if (reg_read(DECODE_VP_QUEUE(vp)) > max >> 1)
		while(reg_read(DECODE_VP_QUEUE(vp)));

	return 0;
}

static int submit(unsigned int sram_off)
{
	volatile struct avd_job *job =
		(struct avd_job*)(CM3_SRAM_BASE + sram_off);
	volatile struct avd_segment *seg =
		(struct avd_segment*)(CM3_SRAM_BASE + job->dest);
	int i, idx = 0, vp;
	int mask, num, fifo;
	u32 *reg;
	u64 iova = job->iova;

	fifo = 0;
	mask = job->codec == AVD_CODEC_VP9 ? AVD_OP_EXEC_VP9_MASK : 0;
	num = job->num_submit;
	vp = vp_tlb[job->codec];

	reg = DECODE_VP_OFF(vp);

	/*
	 * maybe its quicker if we only transfer what we need?
	 * do we want quicker?
	 */
	piodma_transfer(iova, sizeof(struct avd_segment));
	iova += sizeof(struct avd_segment) + sizeof(int);

	configure(job->insn, vp, fifo);
	reg_write(reg, AVD_OP_EXEC | mask | AVD_OP_EXEC_REV | fifo);

	for (i = 0; i < seg->num; i++)
		reg_write(reg, seg->instructions[i]);

	for (idx = 1; idx < job->num; idx++) {
		piodma_transfer(iova, sizeof(struct avd_segment));
		iova += sizeof(struct avd_segment) + sizeof(int);

		for (i = 0; i < seg->num; i++)
			reg_write(reg, seg->instructions[i]);

		if (avd_queue_wait(vp))
			break;

		reg_write(reg, AVD_OP_EXEC | mask |
			  AVD_OP_EXEC_FLAG_END(idx == job->num - 1));
	}

	reg_write(DECODE_PP_OFF, AVD_OP_EXEC |
			AVD_OP_EXEC_REV |
			AVD_OP_EXEC_FIFO_IDX(fifo) |
			AVD_OP_EXEC_FIFO_MASK |
			mask);

	for (i = 0; i < num - 1; i++)
		reg_write(DECODE_PP_OFF, AVD_OP_EXEC |
				AVD_OP_EXEC_FIFO_IDX(fifo) |
				AVD_OP_EXEC_FIFO_MASK |
				mask);

	return 0;
}

void irq3(void)
{
	submit(reg_read(CM3_MBOX1_RX));
	reg_write(CM3_MBOX_IRQCLR_0, CM3_MBOX1_NOT_EMPTY);
}

void _start(void)
{
	apply_tunables();

	for (int i = 0; i < 7; i++)
		CM3_NVIC_ISER[i] = 0xffffffff;

	__asm volatile("cpsie i");

	reg_write(CM3_MBOX_IRQEN_0, CM3_MBOX1_NOT_EMPTY);
	reg_write(CM3_BOOT, 1);

	while (1)
		__asm volatile("wfi");
}
