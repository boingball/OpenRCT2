/*****************************************************************************
 * Rain and snow on hardware sprites for the AGA screen.
 *
 * All eight bitplanes of the AGA screen carry the game's 256 colours, so there is no spare plane for weather, and
 * drops painted into the picture make the c2p convert most of the screen twice a frame (drop on, drop off). The
 * sprites next to the mouse pointer are a layer of their own: drawing the drops costs a few kilobytes of Chip
 * writes and the picture underneath is never touched.
 *****************************************************************************/
#pragma once

struct Screen;

#ifdef __cplusplus
extern "C" {
#endif

/* Palette entries of the sprites. The colours of the even ones start at entry 0, those of the odd ones at 240, and the
 * game never draws with entries 1-9 and 246-254. Sprites 2, 3 and 4 have an entry to themselves; sprite 1 shows entry
 * 241, a grey of the game's that is next to that of the rain. Sprite 3 uses its second colour, the first is taken. */
#define AMIGA_RAIN_ODD_BASE 240
#define AMIGA_RAIN_PEN_2 5   /* sprite 2 */
#define AMIGA_RAIN_PEN_3 246 /* sprite 3 */
#define AMIGA_RAIN_PEN_4 9   /* sprite 4 */
#define AMIGA_POINTER_FILL 1 /* the body of Intuition's own arrow */
#define AMIGA_POINTER_BLACK 2
#define AMIGA_POINTER_WHITE 3

/* Gets the sprites; colour is the game palette entry of the drops. Returns 0 when they are not all to be had. */
int amiga_rain_open(struct Screen* screen, int lines, int colour);
int amiga_rain_is_open(void);
int amiga_rain_colour(void);
/* One frame: begin, any number of pattern rectangles (same meaning as IWeatherDrawer::Draw), end. */
void amiga_rain_begin(void);
void amiga_rain_pattern(int left, int top, int width, int height, int xStart, int yStart, const unsigned char* pattern);
unsigned long amiga_rain_end(void); /* returns the bytes written to Chip RAM */
/* Clears and gives back the sprites. Safe to call when they are not open. */
void amiga_rain_close(void);

#ifdef __cplusplus
}
#endif
