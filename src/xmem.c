/* SPDX-License-Identifier: MIT */
/*
 * Shared instruction sequences (32/16-bit XDATA loads/stores, 32-bit moves between r4..r7
 * and the dpl/dph/b/a return/argument registers). tools/xmem_subst.py (see there) reads these
 * bodies and replaces each identical inline copy in SDCC's .asm output with an lcall.
 * Each is exactly the inline sequence + ret. Load: 3 x (movx a,@dptr; mov rN,a;
 * inc dptr) + movx a,@dptr (the caller moves the last byte itself); store: rA..rD to
 * @dptr..@dptr+3. DPTR ends at +3 in both. xd_st_a000 / xd_st_a00: A then zeros (a zero-
 * extended store), xd_fill*: A to 4 / 3 bytes, xd_sub16_6745: r7:r6 - r5:r4 (C = borrow,
 * for compares). Add a body here to cover another sequence.
 */

void xd_ld32_012(void) __naked {
    __asm
	movx	a,@dptr
	mov	r0,a
	inc	dptr
	movx	a,@dptr
	mov	r1,a
	inc	dptr
	movx	a,@dptr
	mov	r2,a
	inc	dptr
	movx	a,@dptr
	ret
    __endasm;
}

void xd_ld32_456(void) __naked {
    __asm
	movx	a,@dptr
	mov	r4,a
	inc	dptr
	movx	a,@dptr
	mov	r5,a
	inc	dptr
	movx	a,@dptr
	mov	r6,a
	inc	dptr
	movx	a,@dptr
	ret
    __endasm;
}

void xd_ld32_234(void) __naked {
    __asm
	movx	a,@dptr
	mov	r2,a
	inc	dptr
	movx	a,@dptr
	mov	r3,a
	inc	dptr
	movx	a,@dptr
	mov	r4,a
	inc	dptr
	movx	a,@dptr
	ret
    __endasm;
}

void xd_ld32_345(void) __naked {
    __asm
	movx	a,@dptr
	mov	r3,a
	inc	dptr
	movx	a,@dptr
	mov	r4,a
	inc	dptr
	movx	a,@dptr
	mov	r5,a
	inc	dptr
	movx	a,@dptr
	ret
    __endasm;
}

void xd_ld32_014(void) __naked {
    __asm
	movx	a,@dptr
	mov	r0,a
	inc	dptr
	movx	a,@dptr
	mov	r1,a
	inc	dptr
	movx	a,@dptr
	mov	r4,a
	inc	dptr
	movx	a,@dptr
	ret
    __endasm;
}

void xd_st32_4567(void) __naked {
    __asm
	mov	a,r4
	movx	@dptr,a
	mov	a,r5
	inc	dptr
	movx	@dptr,a
	mov	a,r6
	inc	dptr
	movx	@dptr,a
	mov	a,r7
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_st32_0123(void) __naked {
    __asm
	mov	a,r0
	movx	@dptr,a
	mov	a,r1
	inc	dptr
	movx	@dptr,a
	mov	a,r2
	inc	dptr
	movx	@dptr,a
	mov	a,r3
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_st32_7654(void) __naked {
    __asm
	mov	a,r7
	movx	@dptr,a
	mov	a,r6
	inc	dptr
	movx	@dptr,a
	mov	a,r5
	inc	dptr
	movx	@dptr,a
	mov	a,r4
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_st32_3456(void) __naked {
    __asm
	mov	a,r3
	movx	@dptr,a
	mov	a,r4
	inc	dptr
	movx	@dptr,a
	mov	a,r5
	inc	dptr
	movx	@dptr,a
	mov	a,r6
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_st32_2345(void) __naked {
    __asm
	mov	a,r2
	movx	@dptr,a
	mov	a,r3
	inc	dptr
	movx	@dptr,a
	mov	a,r4
	inc	dptr
	movx	@dptr,a
	mov	a,r5
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_ld16_67(void) __naked {
    __asm
	movx	a,@dptr
	mov	r6,a
	inc	dptr
	movx	a,@dptr
	mov	r7,a
	ret
    __endasm;
}

void xd_ld16_45(void) __naked {
    __asm
	movx	a,@dptr
	mov	r4,a
	inc	dptr
	movx	a,@dptr
	mov	r5,a
	ret
    __endasm;
}

void xd_st16_67(void) __naked {
    __asm
	mov	a,r6
	movx	@dptr,a
	mov	a,r7
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_st16_45(void) __naked {
    __asm
	mov	a,r4
	movx	@dptr,a
	mov	a,r5
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_st_a000(void) __naked {
    __asm
	movx	@dptr,a
	clr	a
	inc	dptr
	movx	@dptr,a
	inc	dptr
	movx	@dptr,a
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_st_a00(void) __naked {
    __asm
	movx	@dptr,a
	clr	a
	inc	dptr
	movx	@dptr,a
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_fill4(void) __naked {
    __asm
	movx	@dptr,a
	inc	dptr
	movx	@dptr,a
	inc	dptr
	movx	@dptr,a
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_fill3(void) __naked {
    __asm
	movx	@dptr,a
	inc	dptr
	movx	@dptr,a
	inc	dptr
	movx	@dptr,a
	ret
    __endasm;
}

void xd_ret_4567(void) __naked {
    __asm
	mov	r4,dpl
	mov	r5,dph
	mov	r6,b
	mov	r7,a
	ret
    __endasm;
}

void xd_arg_4567(void) __naked {
    __asm
	mov	dpl,r4
	mov	dph,r5
	mov	b,r6
	mov	a,r7
	ret
    __endasm;
}

void xd_ld16_23(void) __naked {
    __asm
	movx	a,@dptr
	mov	r2,a
	inc	dptr
	movx	a,@dptr
	mov	r3,a
	ret
    __endasm;
}

void xd_ld16_01z(void) __naked {
    __asm
	movx	a,@dptr
	mov	r0,a
	inc	dptr
	movx	a,@dptr
	mov	r1,a
	mov	r2,#0x00
	mov	r3,#0x00
	ret
    __endasm;
}

void xd_ret_0123(void) __naked {
    __asm
	mov	r0,dpl
	mov	r1,dph
	mov	r2,b
	mov	r3,a
	ret
    __endasm;
}

void xd_sub16_6745(void) __naked {
    __asm
	clr	c
	mov	a,r6
	subb	a,r4
	mov	a,r7
	subb	a,r5
	ret
    __endasm;
}
