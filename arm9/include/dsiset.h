/* Language and touch calibration of a DSi, see dsiset.c */
#ifndef DSISET_H
#define DSISET_H

struct touchPosition;

extern void DSiSet_init(void);						/* start of main(), before the language of the GUI is set */
extern int  DSiSet_language(void);					/* language code for GUI_setLanguage() */
extern void DSiSet_touch(struct touchPosition *t);	/* after XYReadScrPosUser(): px/py from the raw values */

#endif
