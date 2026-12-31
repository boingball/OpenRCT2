/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

/* memcpy for the 68040 and 68060.
 *
 * The C library's hands every copy to exec's CopyMem, which goes byte by byte
 * unless source and destination are aligned alike: most copies in this game
 * (parts of sprites, packed object data) are not. These processors read long
 * words from any address, so only the destination is aligned here. */

#define GLUE2(a, b) a##b
#define GLUE(a, b) GLUE2(a, b)
#define MEMCPY GLUE(__USER_LABEL_PREFIX__, memcpy)

	.text
	.even
	.globl  MEMCPY
MEMCPY:
	move.l  4(%sp),%a1
	move.l  8(%sp),%a0
	move.l  12(%sp),%d1
	moveq   #16,%d0
	cmp.l   %d0,%d1
	jcs     .Ltail

	move.l  %a1,%d0
	neg.l   %d0
	and.l   #3,%d0
	jeq     .Laligned
	sub.l   %d0,%d1
.Lhead: move.b  (%a0)+,(%a1)+
	subq.l  #1,%d0
	jne     .Lhead

.Laligned:
	move.l  %d1,%d0
	lsr.l   #5,%d0
	jeq     .Lunder32
.Lblock:
	move.l  (%a0)+,(%a1)+
	move.l  (%a0)+,(%a1)+
	move.l  (%a0)+,(%a1)+
	move.l  (%a0)+,(%a1)+
	move.l  (%a0)+,(%a1)+
	move.l  (%a0)+,(%a1)+
	move.l  (%a0)+,(%a1)+
	move.l  (%a0)+,(%a1)+
	subq.l  #1,%d0
	jne     .Lblock
.Lunder32:
	and.l   #31,%d1
.Ltail:
	move.l  %d1,%d0
	lsr.l   #2,%d0
	jeq     .Lbytes
.Llong: move.l  (%a0)+,(%a1)+
	subq.l  #1,%d0
	jne     .Llong
.Lbytes:
	and.l   #3,%d1
	jeq     .Ldone
.Lbyte: move.b  (%a0)+,(%a1)+
	subq.l  #1,%d1
	jne     .Lbyte
.Ldone: move.l  4(%sp),%d0
	rts
