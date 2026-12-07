@ cpu1mon entry. The secure firmware releases core 1 here (SYSRAM_NS + 0x1C):
@ non-secure SVC, ARM state, MMU and caches off.
	.syntax unified
	.arm
	.section .text.start, "ax"
	.global _start
_start:
	b	reset
	.word	0x4E4F4D58		@ +4  'XMON'
	.word	0			@ +8  alive counter (main loop)
	.word	0			@ +12 state: 1 entered, 2 C, 3 MMU on, 4 USB up, 0xDEAD0000|n fault
	.word	0			@ +16 data aborts taken
	.word	0			@ +20 last DFSR
	.word	0			@ +24 last DFAR
	.word	0			@ +28 undef/pabt pc

reset:
	cpsid	aif
	adr	r0, _start
	mov	r1, #1
	str	r1, [r0, #12]
	dsb
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 0	@ ICIALLU
	mcr	p15, 0, r0, c7, c5, 6	@ BPIALL
	mcr	p15, 0, r0, c8, c7, 0	@ TLBIALL
	dsb
	isb
	mrc	p15, 0, r0, c1, c0, 0	@ SCTLR: MMU, D/I cache, alignment, high vectors off
	bic	r0, r0, #0x0007
	bic	r0, r0, #0x1000
	bic	r0, r0, #0x2000
	mcr	p15, 0, r0, c1, c0, 0
	isb
	ldr	r0, =vectors
	mcr	p15, 0, r0, c12, c0, 0	@ VBAR
	cps	#0x17			@ ABT
	ldr	sp, =0x5A0F0000
	cps	#0x1B			@ UND
	ldr	sp, =0x5A0F0000
	cps	#0x13			@ SVC
	ldr	sp, =0x5A100000
	ldr	r0, =__bss_start
	ldr	r1, =__bss_end
	mov	r2, #0
1:	cmp	r0, r1
	strlo	r2, [r0], #4
	blo	1b
	bl	mon_main
2:	wfe
	b	2b

	.align	5
vectors:
	b	.			@ reset
	b	und_handler
	b	.			@ svc
	b	pabt_handler
	b	dabt_handler
	b	.
	b	.			@ irq (masked)
	b	.			@ fiq (masked)

@ Data abort (e.g. "oem peek" of an unmapped address): count it, record DFSR/DFAR,
@ skip the faulting instruction (all C is built as ARM code).
dabt_handler:
	push	{r0, r1}
	ldr	r0, =_start
	ldr	r1, [r0, #16]
	add	r1, r1, #1
	str	r1, [r0, #16]
	mrc	p15, 0, r1, c5, c0, 0
	str	r1, [r0, #20]
	mrc	p15, 0, r1, c6, c0, 0
	str	r1, [r0, #24]
	dsb
	pop	{r0, r1}
	subs	pc, lr, #4

und_handler:
	ldr	r0, =_start
	sub	r1, lr, #4
	str	r1, [r0, #28]
	ldr	r1, =0xDEAD0001
	str	r1, [r0, #12]
	dsb
	b	.

pabt_handler:
	ldr	r0, =_start
	sub	r1, lr, #4
	str	r1, [r0, #28]
	ldr	r1, =0xDEAD0003
	str	r1, [r0, #12]
	dsb
	b	.
	.ltorg
