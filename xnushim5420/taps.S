/*
 * Taps: kernel function entries patched to "ldr.w pc, [pc]" jump here; we look
 * at the arguments, replay the displaced bytes and continue in the original.
 *
 * All addresses verified identical between n94 (iPhone 4S) and k94 (iPad 2)
 * since they're in __TEXT which is byte-for-byte the same.
 */
	.syntax unified
	.arm

	.global	exy_tap_conslog
exy_tap_conslog:			@ conslog_putc(char): every printf character
	push	{r0-r5, r12, lr}
	bl	exy_putc
	pop	{r0-r5, r12, lr}
	push	{r4, r5, r7, lr}	@ displaced: push {r4, r5, r7, lr}
	add	r7, sp, #8		@            add r7, sp, #0x8
	movw	r5, #0xde9e		@            movw r5, #0xde9e
	ldr	pc, =0x800287c5		@ continue (Thumb)
	.ltorg

	.global	exy_cons_putc
exy_cons_putc:				@ replaces pe_serial serial_putc
	push	{r0-r3, r12, lr}
	mov	r0, r2
	bl	exy_putc
	ldr	r0, =exy_disp_log
	ldr	r0, [r0, #4]		@ exy_disp_log.started
	cmp	r0, #0
	popne	{r0-r3, r12, pc}
	pop	{r0-r3, r12, lr}
	ldr	pc, =0x800ce3c9		@ early: draw on video console
	.ltorg
