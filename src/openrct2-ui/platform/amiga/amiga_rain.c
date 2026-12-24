/*****************************************************************************
 * Rain and snow on hardware sprites for the AGA screen (see amiga_rain.h).
 *
 * Sprite pixels are lores, two screen pixels wide. Fetching eight hires bitplanes leaves DMA time for sprites 0 to 4
 * only, so there are four beside the pointer, together 512 of the screen's 640 pixels. They are spread over the
 * width and change place a little with every frame, so no part of the view stays dry. Every drop is where the game
 * puts it, and never on a window: the game only passes the uncovered parts of the view.
 *****************************************************************************/
#ifdef __amigaos__

#define NO_INLINE_STDARG

    #include "amiga_rain.h"

    #include <exec/memory.h>
    #include <graphics/gfx.h>
    #include <graphics/sprite.h>
    #include <intuition/intuitionbase.h>
    #include <intuition/screens.h>
    #include <proto/exec.h>
    #include <proto/graphics.h>
    #include <proto/intuition.h>
    #include <stdio.h>
    #include <string.h>

extern void amiga_trace(const char* line);

enum
{
    kSprites = 4,  /* hardware sprites 1 to 4 */
    kWidth = 128,  /* of one sprite, in screen pixels */
    kPlace = 640 / kSprites,
    kRows = 256,
};

typedef struct RainSprite
{
    struct ExtSprite* data;
    int x, shownX;
    ULONG now[kRows][2];
    ULONG shown[kRows][2];
} RainSprite;

static RainSprite* s_sprites = NULL;
static int s_count = 0, s_shift = 0, s_colour = 0, s_frame = 0;
static struct Screen* s_rainScreen = NULL;

int amiga_rain_is_open(void)
{
    return s_count == kSprites;
}

int amiga_rain_colour(void)
{
    return s_colour;
}

/* The image of a 64 pixel sprite: two 64-bit control words, then per line 64 bits of plane 0 and 64 of plane 1. */
static volatile ULONG* sprite_line(const RainSprite* sprite, int row)
{
    return (volatile ULONG*)sprite->data->es_SimpleSprite.posctldata + 4 + row * 4;
}

int amiga_rain_open(struct Screen* screen, int lines, int colour)
{
    struct BitMap* blank;
    const struct TagItem dataTags[] = { { SPRITEA_Width, 64 }, { SPRITEA_OutputHeight, kRows }, { TAG_DONE, 0 } };
    if (s_sprites != NULL)
        return amiga_rain_is_open();
    s_sprites = (RainSprite*)AllocVec(sizeof(RainSprite) * kSprites, MEMF_FAST | MEMF_CLEAR);
    if (s_sprites == NULL)
        return 0;
    s_rainScreen = screen;
    s_shift = lines > kRows ? 1 : 0; /* a sprite line covers two lines of the interlaced screen */
    s_colour = colour;
    blank = AllocBitMap(64, kRows, 2, BMF_CLEAR, NULL);
    while (blank != NULL && s_count < kSprites)
    {
        const struct TagItem getTags[] = { { GSTAG_SPRITE_NUM, (ULONG)(s_count + 1) }, { TAG_DONE, 0 } };
        struct ExtSprite* data = AllocSpriteDataA(blank, (struct TagItem*)dataTags);
        LONG number;
        if (data == NULL)
            break;
        number = GetExtSpriteA(data, (struct TagItem*)getTags);
        if (number < 0)
        {
            FreeSpriteData(data);
            break;
        }
        s_sprites[s_count++].data = data;
    }
    if (blank != NULL)
        FreeBitMap(blank);
    {
        char line[80];
        snprintf(line, sizeof line, "ui: weather on hardware sprites: %ld of %ld, Chip free %lu", (long)s_count,
            (long)kSprites, (unsigned long)AvailMem(MEMF_CHIP));
        amiga_trace(line);
    }
    if (s_count == kSprites)
        return 1;
    amiga_rain_close();
    return 0;
}

void amiga_rain_begin(void)
{
    int i;
    s_frame++;
    for (i = 0; i < s_count; i++)
    {
        s_sprites[i].x = i * kPlace + (int)((unsigned)(s_frame * 13 + i * 11) % (kPlace - kWidth + 1));
        memset(s_sprites[i].now, 0, sizeof s_sprites[i].now);
    }
}

void amiga_rain_pattern(int left, int top, int width, int height, int xStart, int yStart, const unsigned char* pattern)
{
    const int xSpace = pattern[0], ySpace = pattern[1];
    const int right = left + width, bottom = top + height;
    const int xOffset = ((xStart % xSpace) + xSpace) % xSpace, yOffset = ((yStart % ySpace) + ySpace) % ySpace;
    int row, i;
    pattern += 2;
    for (row = 0; row < ySpace; row++)
    {
        const int patternX = pattern[row * 2];
        int column, firstLine;
        if (patternX == 0xFF)
            continue;
        column = left + (patternX - xOffset + xSpace) % xSpace;
        firstLine = top + (row - yOffset + ySpace) % ySpace;
        for (i = 0; i < s_count; i++)
        {
            RainSprite* sprite = &s_sprites[i];
            /* The display may show the new image at the old place for one frame: a drop has to be clear of the
             * windows in both places. */
            const int moved = sprite->x - sprite->shownX;
            int first = moved > 0 ? left + moved : left, end = moved < 0 ? right + moved : right;
            ULONG bits0 = 0, bits1 = 0;
            int x = column, line;
            if (first < sprite->x)
                first = sprite->x;
            if (end > sprite->x + kWidth)
                end = sprite->x + kWidth;
            if (x < first)
                x += (first - x + xSpace - 1) / xSpace * xSpace;
            for (; x < end; x += xSpace)
            {
                const int bit = (x - sprite->x) >> 1;
                if (bit < 32)
                    bits0 |= 0x80000000UL >> bit;
                else
                    bits1 |= 0x80000000UL >> (bit - 32);
            }
            if ((bits0 | bits1) == 0)
                continue;
            for (line = firstLine; line < bottom; line += ySpace)
            {
                ULONG* out = sprite->now[(line >> s_shift) & (kRows - 1)];
                out[0] |= bits0;
                out[1] |= bits1;
            }
        }
    }
}

unsigned long amiga_rain_end(void)
{
    unsigned long written = 0;
    int i, row;
    for (i = 0; i < s_count; i++)
    {
        RainSprite* sprite = &s_sprites[i];
        /* sprite 3 draws in its second plane, see amiga_rain.h */
        volatile ULONG* line = sprite_line(sprite, 0) + (sprite->data->es_SimpleSprite.num == 3 ? 2 : 0);
        /* sprites belong to the display, not to our screen: show nothing while another screen is in front */
        if (IntuitionBase->FirstScreen != s_rainScreen)
            memset(sprite->now, 0, sizeof sprite->now);
        for (row = 0; row < kRows; row++, line += 4)
        {
            const ULONG a = sprite->now[row][0], b = sprite->now[row][1];
            if (a != sprite->shown[row][0])
            {
                line[0] = sprite->shown[row][0] = a;
                written += 4;
            }
            if (b != sprite->shown[row][1])
            {
                line[1] = sprite->shown[row][1] = b;
                written += 4;
            }
        }
        MoveSprite(&s_rainScreen->ViewPort, &sprite->data->es_SimpleSprite, sprite->x, 0);
        sprite->shownX = sprite->x;
    }
    return written;
}

void amiga_rain_close(void)
{
    int i;
    if (s_sprites == NULL)
        return;
    if (s_count != 0)
    {
        amiga_rain_begin();
        amiga_rain_end();
        WaitTOF();
    }
    for (i = 0; i < s_count; i++)
        FreeSprite((WORD)s_sprites[i].data->es_SimpleSprite.num);
    if (s_count != 0)
        WaitTOF(); /* the display must have let go of the images */
    for (i = 0; i < s_count; i++)
        FreeSpriteData(s_sprites[i].data);
    FreeVec(s_sprites);
    s_sprites = NULL;
    s_count = 0;
}

#endif
