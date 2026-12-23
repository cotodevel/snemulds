/* New shared WRAM of the DSi, see nwram.h. */

#include <stdio.h>
#include <string.h>
#include "typedefsTGDS.h"
#include "utilsTGDS.h"
#include "nds_cp15_misc.h"
#include "nwram.h"

int		NWRAM_on;
uint8	NWRAM_chunk[NWRAM_CHUNK];

/* MBK1-MBK5: owner and place of each slot of blocks A (64 KB slots), B and C
   (32 KB slots), a byte per slot. MBK6-MBK8: where the ARM9 sees each block. */
#define REG_MBK(n)	(*(vuint32 *)(0x04004040 + ((n) - 1) * 4))

/* 0x80: slot on, bits 0-1 = 0: owned by the ARM9, bits 2-4: place in the block */
#define MBK_SLOTS_LOW	0x8C888480
#define MBK_SLOTS_HIGH	0x9C989490
/* block C at 0x03700000-0x0373FFFF, block B at 0x03740000-0x0377FFFF, 256 KB each */
#define MBK_WINDOW_C	0x07403700
#define MBK_WINDOW_B	0x07803740

/* Does each 32 KB slot hold its own word? Where NWRAM does not answer, the
   old 32 KB shared WRAM is seen again and again: every slot is then the same
   word, the first one of that WRAM. It gets its value back (last write). */
static int nwram_probe(void)
{
	vuint32 *p = (vuint32 *)NWRAM_BASE;
	uint32 old[16];
	int i, ok = 1;

	for (i = 0; i < 16; i++)
		old[i] = p[i * (0x8000 / 4)];
	for (i = 0; i < 16; i++)
		p[i * (0x8000 / 4)] = 0x4E570000 + i;
	for (i = 0; i < 16; i++)
		if (p[i * (0x8000 / 4)] != (uint32)(0x4E570000 + i))
			ok = 0;
	for (i = 15; i >= 0; i--)
		p[i * (0x8000 / 4)] = old[i];
	return ok;
}

/*
 * The 65816 core pushes and pops with "add rN, rN, #snesWramBase"
 * (opc_macros.s, N = 0 or 2): the address of the SNES work RAM is in its
 * code. That code is in the ITCM, which can be written: the instructions get
 * the address of the NWRAM. Number of instructions changed.
 */
#define ADD_WRAM_MAIN(r)	(0xE28007BFu | (r) << 16 | (r) << 12)	/* add rN, rN, #0x02FC0000 */
#define ADD_WRAM_NWRAM(r)	(0xE2800637u | (r) << 16 | (r) << 12)	/* add rN, rN, #0x03700000 */

static int nwram_patch_stack(void)
{
	extern uint32 _itcm_start;
	uint32 *p = (uint32 *)&_itcm_start, *end = p + 0x8000 / 4;
	int n = 0;

	for (; p < end; p++)
	{
		if (*p == ADD_WRAM_MAIN(0))
			*p = ADD_WRAM_NWRAM(0), n++;
		else if (*p == ADD_WRAM_MAIN(2))
			*p = ADD_WRAM_NWRAM(2), n++;
	}
	return n;
}

void NWRAM_init(void)
{
	static const uint32 slots[4] = { MBK_SLOTS_LOW, MBK_SLOTS_HIGH, MBK_SLOTS_LOW, MBK_SLOTS_HIGH };
	int i;

	if (NWRAM_on || __dsimode != true)
		return;
	/* MBK2-MBK5; a write does nothing when MBK9 locks the slots */
	for (i = 0; i < 4; i++)
		if (REG_MBK(2 + i) != slots[i])
			REG_MBK(2 + i) = slots[i];
	REG_MBK(7) = MBK_WINDOW_B;
	REG_MBK(8) = MBK_WINDOW_C;
	if (nwram_probe() && nwram_patch_stack() > 0)
		NWRAM_on = 1;
}

size_t NWRAM_fread(void *buf, size_t n, FILE *f)
{
	uint8 *p = (uint8 *)buf;
	size_t done = 0;

	if (!NWRAM_has(buf))
		return fread(buf, 1, n, f);
	while (done < n)
	{
		size_t k = n - done < NWRAM_CHUNK ? n - done : NWRAM_CHUNK;
		size_t r;

		/* nothing of an older use left in the data cache */
		coherent_user_range_by_size((uint32)NWRAM_chunk, NWRAM_CHUNK);
		r = fread(NWRAM_chunk, 1, k, f);
		memcpy(p + done, NWRAM_chunk, r);
		done += r;
		if (r != k)
			break;
	}
	return done;
}

size_t NWRAM_fwrite(const void *buf, size_t n, FILE *f)
{
	const uint8 *p = (const uint8 *)buf;
	size_t done = 0;

	if (!NWRAM_has(buf))
		return fwrite(buf, 1, n, f);
	while (done < n)
	{
		size_t k = n - done < NWRAM_CHUNK ? n - done : NWRAM_CHUNK;
		size_t r;

		memcpy(NWRAM_chunk, p + done, k);
		coherent_user_range_by_size((uint32)NWRAM_chunk, NWRAM_CHUNK);
		r = fwrite(NWRAM_chunk, 1, k, f);
		done += r;
		if (r != k)
			break;
	}
	return done;
}
