/*
 * tbd FIQ handler & Exynos 5420 SMP secondary boot entry.
 *
 * Ported from m0xnu's Exynos 4412 fiq.S. Key changes:
 *   - GIC-400 (GICv2): standard banked interface, no per-CPU register shift
 *     (removed all cpu_id << 14 offsets)
 *   - SMP: secondary entry via SYSRAM_NS + 0x1C (5420 TZ mode)
 *   - DRAM offset: 0x60000000 (VIRT-PHYS) instead of 0x40000000
 *   - Cache line: 64 bytes (A15) — alignment updated
 *
 * FIQ handler: The kernel's FIQ vector does "mov pc, r9" in FIQ mode with
 * banked r8 = cpu_data, r10 = timer_base (MCT VA). r12 and sp are scratch.
 *
 * FIXME: Kernel addresses (0x800c6c4c fleh_fiq, 0x400c7010 start_cpu) are
 * iPhone4,1 iOS 9.3.5 specific and must be re-derived for the iPad target.
 */
	.syntax unified
	.arm
	.global exy_fiq
exy_fiq:
	mrc	p15, 0, r9, c0, c0, 5	@ MPIDR
	and	r9, r9, #3		@ r9 = cpu_id (0..3)

	/* GIC-400: standard banked GICC (no per-CPU shift) */
	ldr	sp, =gicc
	ldr	sp, [sp]
	ldr	r12, [sp, #0x0c]	@ GICC_IAR
	ubfx	sp, r12, #0, #10
	cmp	sp, #28			@ PPI 12 (ID 28): MCT local timer
	bne	4f
	add	sp, r10, #0x300
	add	sp, sp, r9, lsl #8	@ MCT local timer Ln
	mov	r9, #1
	str	r9, [sp, #0x30]		@ L_INT_CSTAT: clear ICNT interrupt
	mrc	p15, 0, r9, c0, c0, 5
	and	r9, r9, #3
4:
	/* EOI (standard banked GICC) */
	ldr	sp, =gicc
	ldr	sp, [sp]
	str	r12, [sp, #0x10]	@ GICC_EOIR

	/* If we acked an IPI (SGI < 16) instead of the timer, re-raise it */
	ubfx	sp, r12, #0, #10
	cmp	sp, #16
	bhs	2f
	mov	r12, #1
	lsl	r12, r12, r9
	orr	sp, sp, r12, lsl #16	@ CPUTargetList = (1 << cpu_id)
	orr	sp, sp, #0x8000		@ NSATT = 1 (group 1 IRQ)
	ldr	r12, =gicd
	ldr	r12, [r12]
	dsb
	str	sp, [r12, #0xf00]	@ GICD_SGIR
2:
	ldr	sp, =exy_fiq_sample
	add	r12, sp, r9, lsl #2
	ldr	r12, [r12, #16]
	add	r12, r12, #1
	add	sp, sp, r9, lsl #2
	str	r12, [sp, #16]
	cmp	r9, #0
	bne	3f
	ldr	sp, =exy_fiq_sample
	str	lr, [sp]
	ldr	r12, [sp, #4]
	add	r12, r12, #1
	str	r12, [sp, #4]
	ldr	r12, [r10, #0x100]	@ MCT G_CNT_L
	str	r12, [sp, #8]
	mrs	r12, spsr
	str	r12, [sp, #12]
3:
	mrs	r12, spsr
	tst	r12, #0x80		@ IRQs masked? Defer tick via self-IPI
	beq	1f
	ldr	r12, [r8, #0x30]
	tst	r12, #0x80000000
	beq	1f
	/* GIC-400: no per-CPU shift for GICD_SGIR */
	ldr	r12, =gicd
	ldr	r12, [r12]
	mov	sp, #1
	lsl	sp, sp, r9
	lsl	sp, sp, #16		@ CPUTargetList = (1 << cpu_id)
	orr	sp, sp, #0x8000		@ NSATT = 1, SGI 0
	dsb
	str	sp, [r12, #0xf00]
1:
	mvn	sp, #0
	str	sp, [r8, #0x70]		@ cpu_data decrementer = expired
	ldr	r9, =exy_fiq
	ldr	pc, =0x800c6c4c		@ FIXME: fleh_fiq (iPad kernelcache)

	.ltorg

/*
 * IRQ vector pre-dispatch (installed in ExceptionVectorsTable irq slot).
 *
 * The 5420 hands us the CPU non-secure: GIC group 0 / FIQ is unreachable, so
 * the MCT local timer (SPI 120..123 = ID 152..155) arrives as a plain IRQ.
 * Peek HPPIR (no ack): timer -> fleh_decirq (-> exy_decirq -> rtclock_intr),
 * anything else -> fleh_irq (-> AIC emulation). Only sp_irq is scratch here,
 * exactly like the kernel's own vector stub.
 */
	.global	exy_irq_entry
exy_irq_entry:
	ldr	sp, =exy_irq_pc		@ hang sampler: last interrupted pc/spsr + count -> DRAM
	str	lr, [sp, #0]
	ldr	lr, [sp, #8]
	add	lr, lr, #1
	str	lr, [sp, #8]
	mrs	lr, spsr
	str	lr, [sp, #4]
	mrc	p15, 0, lr, c13, c0, 4	@ TPIDRPRW = current thread
	str	lr, [sp, #12]
	ldr	lr, [sp, #0]
	mcr	p15, 0, sp, c7, c10, 1	@ DCCMVAC
	ldr	sp, =gicc
	ldr	sp, [sp]
	cmp	sp, #0
	ldreq	pc, =0x800c68e0		@ fleh_irq (GIC not mapped yet)
	ldr	sp, [sp, #0x18]		@ GICC_HPPIR
	ubfx	sp, sp, #0, #10
	sub	sp, sp, #152		@ MCT L0 = SPI 120 = ID 152
	cmp	sp, #4
	ldrlo	pc, =0x800c6ae0		@ fleh_decirq
	ldr	pc, =0x800c68e0		@ fleh_irq
	.ltorg

/*
 * Diagnostic exception taps (undef / prefetch abort / data abort slots of
 * ExceptionVectorsTable). Log lr, spsr, FAR, FSR and a count to one cache
 * line per type, clean it to DRAM (survives a WDT reset), then chain to the
 * kernel handler. sp is scratch at vector entry; lr is saved and reloaded.
 */
	.macro	EXC_TAP name, off, farreg, fsrreg, orig
	.global	\name
\name:
	ldr	sp, =exy_exc_log + \off
	str	lr, [sp, #0x00]
	mrs	lr, spsr
	str	lr, [sp, #0x04]
	mrc	p15, 0, lr, c6, c0, \farreg
	str	lr, [sp, #0x08]
	mrc	p15, 0, lr, c5, c0, \fsrreg
	str	lr, [sp, #0x0c]
	ldr	lr, [sp, #0x10]
	add	lr, lr, #1
	str	lr, [sp, #0x10]
	mcr	p15, 0, sp, c7, c10, 1	@ DCCMVAC
	dsb
	ldr	lr, [sp, #0x00]
	ldr	pc, =\orig
	.ltorg
	.endm

/* undef: like EXC_TAP, plus the 8 bytes before the return address when the
 * exception came from user mode (+0x14, +0x18), and the count of user undefs (+0x1c). */
	.global	exy_undef_tap
exy_undef_tap:
	ldr	sp, =exy_exc_log
	str	lr, [sp, #0x00]
	mrs	lr, spsr
	str	lr, [sp, #0x04]
	tst	lr, #0xf
	bne	1f
	ldr	lr, [sp, #0x1c]
	add	lr, lr, #1
	str	lr, [sp, #0x1c]
	ldr	lr, [sp, #0x00]
	bic	lr, lr, #3
	ldr	lr, [lr, #-4]
	str	lr, [sp, #0x14]
	ldr	lr, [sp, #0x00]
	bic	lr, lr, #3
	ldr	lr, [lr]
	str	lr, [sp, #0x18]
1:	mrc	p15, 0, lr, c6, c0, 0
	str	lr, [sp, #0x08]
	mrc	p15, 0, lr, c0, c0, 5
	str	lr, [sp, #0x0c]		@ MPIDR (which core)
	ldr	lr, [sp, #0x10]
	add	lr, lr, #1
	str	lr, [sp, #0x10]
	mcr	p15, 0, sp, c7, c10, 1
	dsb
	ldr	lr, [sp, #0x00]
	ldr	pc, =0x800c6048
	.ltorg
	EXC_TAP	exy_pabt_tap,  0x40, 2, 1, 0x800c651c	@ IFAR, IFSR

/* dabt: header at exy_exc_log+0x80 (lr, spsr, -, -, count) plus a 16-entry
 * ring at +0xc0: {lr, DFAR, DFSR, MCT G_CNT_L}. */
	.global	exy_dabt_tap
exy_dabt_tap:
	ldr	sp, =exy_exc_log + 0x80
	str	lr, [sp, #0x00]
	/* Faults inside the kernel's exception entry code (0x800c6000..0x800c7fff,
	 * i.e. a recursive abort storm) are counted in +0x08 but not logged, so the
	 * ring keeps the original fault. */
	sub	lr, lr, #0x80000000
	sub	lr, lr, #0x000c0000
	sub	lr, lr, #0x00006000
	cmp	lr, #0x2000
	ldrlo	lr, [sp, #0x08]
	addlo	lr, lr, #1
	strlo	lr, [sp, #0x08]
	ldrlo	lr, [sp, #0x00]
	ldrlo	pc, =0x800c6690
	mrs	lr, spsr
	str	lr, [sp, #0x04]
	ldr	lr, [sp, #0x10]
	add	lr, lr, #1
	str	lr, [sp, #0x10]
	and	lr, lr, #15
	add	sp, sp, lr, lsl #4
	add	sp, sp, #0x40		@ sp = ring entry
	ldr	lr, =exy_exc_log + 0x80
	ldr	lr, [lr]
	str	lr, [sp, #0x0]
	mrc	p15, 0, lr, c6, c0, 0	@ DFAR
	str	lr, [sp, #0x4]
	mrc	p15, 0, lr, c5, c0, 0	@ DFSR
	str	lr, [sp, #0x8]
	ldr	lr, =mct
	ldr	lr, [lr]
	cmp	lr, #0
	ldrne	lr, [lr, #0x100]	@ G_CNT_L
	str	lr, [sp, #0xc]
	mcr	p15, 0, sp, c7, c10, 1
	ldr	sp, =exy_exc_log + 0x80
	mcr	p15, 0, sp, c7, c10, 1
	dsb
	ldr	lr, [sp, #0x00]
	ldr	pc, =0x800c6690
	.ltorg

/*
 * tbd get_timebase/get_decrementer. Same as 4412: stackless.
 */
	.global	exy_get_timebase
exy_get_timebase:
	ldr	r12, [r3, #0x84]
1:	ldr	r1, [r12, #0x104]	@ G_CNT_U
	ldr	r0, [r12, #0x100]	@ G_CNT_L
	ldr	r2, [r12, #0x104]
	cmp	r1, r2
	bne	1b
	ldr	r2, [r3, #0x50]		@ + cpu_data timebase offset
	adds	r0, r0, r2
	ldr	r2, [r3, #0x54]
	adc	r1, r1, r2
	bx	lr

	.global	exy_get_decrementer
exy_get_decrementer:
	ldr	r12, [r3, #0x84]
1:	ldr	r1, [r12, #0x104]
	ldr	r0, [r12, #0x100]
	ldr	r2, [r12, #0x104]
	cmp	r1, r2
	bne	1b
	ldrh	r12, [r3, #0]		@ cpu_data->cpu_number
	and	r12, r12, #3
	ldr	r2, =exy_deadline
	add	r12, r2, r12, lsl #3
	ldrd	r2, r3, [r12]
	subs	r0, r2, r0
	sbcs	r1, r3, r1
	movlt	r0, #0
	bxlt	lr
	cmp	r1, #0
	cmpeq	r0, #0x80000000
	mvnhs	r0, #0x80000000
	bx	lr
	.ltorg

/*
 * Exynos 5420 SMP secondary entry for A15 cores (CPU1..CPU3).
 *
 * Called by sboot iROM via SYSRAM_NS + 0x1C with MMU & caches OFF.
 * sboot enters us in non-secure SVC mode on the 5420 (unlike 4412 which
 * enters in secure SVC from iROM directly).
 *
 * Key differences from 4412:
 *   - GIC-400: standard banked (no per-CPU register shift)
 *   - DRAM VA-PA offset: 0x60000000 (not 0x40000000)
 *   - GICD_PA: 0x10481000 (not 0x10490000)
 *   - GICC_PA: 0x10482000 (not 0x10480000)
 *
 * 0x200c7010 = start_cpu (VA 0x800c7010 - 0x60000000; __TEXT identical n94/k94).
 */
	.global	exy_smp_entry
exy_smp_entry:
	cpsid	aif, #0x13
	mrc	p15, 0, r2, c0, c0, 5	@ MPIDR
	and	r2, r2, #3		@ cpu_id (1..3)

	/* GIC-400: standard banked (same address for all CPUs) */
	ldr	r0, =0x10481000		@ GICD
	mvn	r1, #0
	str	r1, [r0, #0x180]	@ GICD_ICENABLER0
	str	r1, [r0, #0x280]	@ GICD_ICPENDR0
	@ IGROUPR is RAZ/WI non-secure (sboot hands over NS SVC): no FIQ setup
	ldr	r1, =0x80808080
	add	r3, r0, #0x400		@ IPRIORITYR0..7
	mov	r4, #8
1:	str	r1, [r3], #4
	subs	r4, r4, #1
	bne	1b
	mov	r1, #1			@ ISENABLER0: SGI 0 (IPI). The MCT local
	str	r1, [r0, #0x100]	@ timer is SPI 152+cpu, enabled by CPU0

	/* GIC-400: standard banked GICC */
	ldr	r0, =0x10482000		@ GICC
	mov	r1, #0xf0
	str	r1, [r0, #0x04]		@ GICC_PMR
	mov	r1, #0x0f
	str	r1, [r0, #0x00]		@ GICC_CTLR: Grp0|Grp1|AckCtl|FIQEn

	/* Snapshot CPU state: exy_smp_regs[cpu][0..7] (caches off -> DRAM) */
	ldr	r3, =exy_smp_regs
	sub	r3, r3, #0x60000000
	add	r3, r3, r2, lsl #5
	mrc	p15, 0, r4, c0, c0, 5
	str	r4, [r3, #0]		@ MPIDR
	mrs	r4, cpsr
	str	r4, [r3, #4]
	mrc	p15, 0, r4, c1, c0, 0
	str	r4, [r3, #8]		@ SCTLR
	mrc	p15, 0, r4, c1, c0, 1
	str	r4, [r3, #12]		@ ACTLR
	mrc	p15, 0, r4, c1, c1, 2
	str	r4, [r3, #16]		@ NSACR
	mrc	p15, 0, r4, c1, c0, 2
	str	r4, [r3, #20]		@ CPACR
	dsb

	/* Record entry */
	ldr	r3, =exy_smp_entered
	sub	r3, r3, #0x60000000	@ VA to PA (VIRT-PHYS = 0x60000000)
	ldr	r4, [r3, r2, lsl #2]
	add	r4, r4, #1
	str	r4, [r3, r2, lsl #2]

	/* Load boot_info PA and cpu_data PA, jump to start_cpu */
	ldr	r0, =exy_smp_boot_info
	sub	r0, r0, #0x60000000
	ldr	r3, =exy_smp_cpu_data_pa
	sub	r3, r3, #0x60000000
	ldr	r1, [r3, r2, lsl #2]
	dsb
	isb
	ldr	pc, =0x200c7010		@ start_cpu (PA)
	.ltorg

	.data
	.balign	64			@ one A15 cache line
	.global	exy_irq_pc
exy_irq_pc:
	.word	0, 0, 0, 0		@ lr_irq, spsr, count, thread
	.balign	64
	.global	exy_fiq_sample
exy_fiq_sample:
	.word	0, 0, 0, 0, 0, 0, 0, 0	@ lr, count0, G_CNT_L, spsr, fiq_cnt[0..3]
	.space	64			@ ring
	.space	68			@ return addresses + saved PAR
