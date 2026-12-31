/*
 * Language and touch calibration on a DSi.
 *
 * TGDS reads both from the DS-style user settings of the SPI flash
 * (LoadFirmwareSettingsFromFlash). A DSi keeps its settings in its NAND
 * (TWLCFG0.dat) and its flash has none: the language read as code 0
 * (Japanese) and, with a calibration of zeros, touchReadXY() of TGDS gave
 * pixel (0,0) for every touch.
 *
 * The launcher of a DSi leaves a copy of TWLCFG for the program at
 * 0x02000400: language at +0x06, touch calibration at +0x30, in the layout
 * of the DS settings. The ARM9 image keeps 0x02000000-0x020007FF as filler
 * (0xE7FFDEFF): where a launcher wrote the copy, something else is there.
 *
 * In TWL mode, with that copy: the language comes from it, and the pixel of
 * a touch is computed here from the raw values of the ARM7 (the codec path
 * of TGDS fills them) with its calibration. Without the copy: the flash
 * settings as before when they are usable, else English and a calibration
 * that takes the 12 bits of the codec as the whole panel.
 */
#include "typedefsTGDS.h"
#include "dsregs.h"
#include "ipcfifoTGDS.h"
#include "usrsettingsTGDS.h"
#include "spitscTGDS.h"
#include "utilsTGDS.h"
#include "dsiset.h"

#define TWLCFG_COPY		((const uint8 *)0x02000400)
#define TWLCFG_LANGUAGE	0x06
#define TWLCFG_TOUCH	0x30
#define IMAGE_FILLER	0xE7FFDEFF

/* DS user settings (struct sDSFWSETTINGS) */
#define FW_VERSION		0x00	/* always 5 */
#define FW_TOUCH		0x58
#define FW_LANGUAGE		0x64

#define LANGUAGE_ENGLISH	1

struct cal { int ax1, ay1, sx1, sy1, ax2, ay2, sx2, sy2; };

/* no calibration anywhere: raw 0..4095 over 256 x 192 pixels; not tried on a console */
static const struct cal cal_default = { 0x200, 0x2AB, 32, 32, 0xE00, 0xD55, 224, 160 };

static int	own_touch;				/* px/py are computed here */
static int	language = LANGUAGE_ENGLISH;
static int	xscale, yscale, xoff, yoff;

/* raw x1, y1 (16 bits), pixel x1, y1 (8 bits), then the second point */
static void cal_get(const uint8 *p, struct cal *c)
{
	c->ax1 = p[0] | p[1] << 8;	c->ay1 = p[2] | p[3] << 8;
	c->sx1 = p[4];				c->sy1 = p[5];
	c->ax2 = p[6] | p[7] << 8;	c->ay2 = p[8] | p[9] << 8;
	c->sx2 = p[10];				c->sy2 = p[11];
}

/* two points far enough apart, raw values of 12 bits, pixels on the screen */
static int cal_ok(const struct cal *c)
{
	return c->ax2 < 0x1000 && c->ay2 < 0x1000
		&& c->ax2 - c->ax1 >= 0x400 && c->ay2 - c->ay1 >= 0x400
		&& c->sx2 - c->sx1 >= 64 && c->sy2 - c->sy1 >= 48 && c->sy2 < 192;
}

void DSiSet_init(void)
{
	struct sIPCSharedTGDS *ipc = TGDSIPCStartAddress;
	const uint8 *fw = (const uint8 *)&ipc->DSFWSETTINGSInst;
	const uint8 *t = TWLCFG_COPY + TWLCFG_TOUCH;
	struct cal c;

	/* settings not read (both copies of the flash wrong): English, not code 0 */
	language = (fw[FW_VERSION] == 5) ? (fw[FW_LANGUAGE] & language_mask) : LANGUAGE_ENGLISH;
	own_touch = 0;
	if (__dsimode != true)
		return;

	cal_get(t, &c);
	if ((t[0] | t[1] << 8 | t[2] << 16 | (uint32)t[3] << 24) != IMAGE_FILLER && cal_ok(&c))
	{
		/* 0-5 as the DS; 6 and 7 are Chinese and Korean, not in the DS list */
		int l = TWLCFG_COPY[TWLCFG_LANGUAGE];

		language = (l <= 5) ? l : LANGUAGE_ENGLISH;
	}
	else
	{
		cal_get(fw + FW_TOUCH, &c);
		if (cal_ok(&c))
			return;				/* TGDS has what it needs */
		c = cal_default;
	}
	/* as touchReadXY() of TGDS */
	xscale = ((c.sx2 - c.sx1) << 19) / (c.ax2 - c.ax1);
	yscale = ((c.sy2 - c.sy1) << 19) / (c.ay2 - c.ay1);
	xoff = ((c.ax1 + c.ax2) * xscale - ((c.sx1 + c.sx2) << 19)) / 2;
	yoff = ((c.ay1 + c.ay2) * yscale - ((c.sy1 + c.sy2) << 19)) / 2;
	own_touch = 1;
}

int DSiSet_language(void)
{
	return language;
}

void DSiSet_touch(struct touchPosition *t)
{
	int px, py;

	if (!own_touch)
		return;
	px = (t->rawx * xscale - xoff + xscale / 2) >> 19;
	py = (t->rawy * yscale - yoff + yscale / 2) >> 19;
	if (px < 0) px = 0;
	if (py < 0) py = 0;
	if (px > 255) px = 255;
	if (py > 191) py = 191;
	t->px = px;
	t->py = py;
}
