/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#include "CarEntry.h"

#include "../drawing/Drawing.Sprite.h"
#include "../drawing/RenderTarget.h"
#include "../entity/Yaw.hpp"

#include <algorithm>
#include <cstdint>

uint32_t CarEntry::numRotationSprites(SpriteGroupType spriteGroup) const
{
    return NumSpritesPrecision(spriteGroups[EnumValue(spriteGroup)].spritePrecision);
}

int32_t CarEntry::spriteByYaw(int32_t yaw, SpriteGroupType spriteGroup) const
{
    return YawToPrecision(yaw, spriteGroups[EnumValue(spriteGroup)].spritePrecision);
}

bool CarEntry::groupEnabled(SpriteGroupType spriteGroup) const
{
    return spriteGroups[EnumValue(spriteGroup)].isEnabled();
}

uint32_t CarEntry::groupImageId(SpriteGroupType spriteGroup) const
{
    return spriteGroups[EnumValue(spriteGroup)].imageId;
}

uint32_t CarEntry::getSpriteOffset(SpriteGroupType spriteGroup, int32_t imageDirection, uint8_t rankIndex) const
{
    return ((spriteByYaw(imageDirection, spriteGroup) + numRotationSprites(spriteGroup) * rankIndex) * baseNumFrames)
        + groupImageId(spriteGroup);
}

#ifdef __amigaos__
namespace
{
    // How far from the middle anything is drawn, by the same rules as the drawing below: the numbers it looks for
    // are 1 to 99, and column and row -100 are looked at only for the other direction.
    struct Extents
    {
        int32_t side = 0, up = 0, down = 0;

        void add(int32_t x0, int32_t x1, int32_t y)
        {
            // x0 to x1 inclusive, within -100 to 99
            const int32_t left = std::min<int32_t>(x0 == -100 ? (x1 > -100 ? 99 : 0) : -x0, 99);
            side = std::max(side, std::max(left, x1));
            if (y > 0)
                down = std::max(down, y);
            else if (y > -100)
                up = std::max(up, -y);
        }
    };

    // From the sprite's own list of runs. False: not such a sprite, and it has to be drawn.
    bool AddSpriteExtents(const OpenRCT2::G1Element& g1, Extents& e)
    {
        if (!g1.flags.has(OpenRCT2::G1Flag::hasRLECompression) || g1.offset == nullptr)
            return false;
        const auto* data = reinterpret_cast<const uint8_t*>(g1.offset);
        for (int32_t row = 0; row < g1.height; row++)
        {
            const int32_t y = g1.yOffset + row;
            if (y < -100)
                continue;
            if (y > 99)
                break;
            const auto* run = data + (data[row * 2] | (data[row * 2 + 1] << 8));
            const int32_t lowest = std::max<int32_t>(0, -100 - g1.xOffset);
            const int32_t highest = std::min<int32_t>(g1.width, 100 - g1.xOffset) - 1;
            int32_t first = INT32_MAX, last = -1;
            bool more = true;
            while (more)
            {
                more = !(run[0] & 0x80);
                int32_t begin = run[1], finish = begin + (run[0] & 0x7F) - 1;
                const auto* pixels = run + 2 - begin;
                run += 2 + (run[0] & 0x7F);
                begin = std::max(begin, lowest);
                finish = std::min(finish, highest);
                if (begin < first)
                {
                    while (begin <= finish && pixels[begin] == 0)
                        begin++;
                    if (begin <= finish)
                        first = begin;
                }
                while (finish >= begin && finish > last && pixels[finish] == 0)
                    finish--;
                if (finish >= begin)
                    last = std::max(last, finish);
            }
            if (last >= 0)
                e.add(g1.xOffset + first, g1.xOffset + last, y);
        }
        return true;
    }
} // namespace
#endif

/**
 *
 *  rct2: 0x006847BA
 */
void CarEntrySetImageMaxSizes(CarEntry& carEntry, int32_t numImages)
{
#ifdef __amigaos__
    // Drawing them all just to measure them takes many seconds in a park with many rides.
    Extents extents;
    bool known = true;
    for (int32_t i = 0; known && i < numImages; ++i)
    {
        const auto* g1 = GfxGetG1Element(carEntry.baseImageId + i);
        known = g1 == nullptr || AddSpriteExtents(*g1, extents);
    }
    if (known)
    {
        carEntry.spriteWidth = extents.side != 0 ? extents.side + 1 : 0;
        carEntry.spriteHeightNegative = (extents.up != 0 ? extents.up + 1 : 0)
            + (carEntry.flags.has(CarEntryFlag::spriteBoundsIncludeInvertedSet) ? 16 : 0);
        carEntry.spriteHeightPositive = extents.down != 0 ? extents.down + 1 : 0;
        return;
    }
#endif
    constexpr uint8_t kWidth = 200;
    constexpr uint8_t kHeight = 200;
    constexpr uint8_t kCentreX = kWidth / 2;
    constexpr uint8_t kCentreY = kHeight / 2;

    OpenRCT2::Drawing::PaletteIndex bitmap[kHeight][kWidth]{};

    OpenRCT2::Drawing::RenderTarget rt = {
        .bits = reinterpret_cast<OpenRCT2::Drawing::PaletteIndex*>(bitmap),
        .x = -(kWidth / 2),
        .y = -(kHeight / 2),
        .width = kWidth,
        .height = kHeight,
        .pitch = 0,
        .zoom_level = ZoomLevel{ 0 },
    };

    for (int32_t i = 0; i < numImages; ++i)
    {
        GfxDrawSpriteSoftware(rt, ImageId(carEntry.baseImageId + i), { 0, 0 });
    }

    int32_t spriteWidth = -1;
    for (int32_t i = kCentreX - 1; i != 0; --i)
    {
        for (int32_t j = 0; j < kWidth; j++)
        {
            if (bitmap[j][kCentreX - i] != OpenRCT2::Drawing::PaletteIndex::transparent)
            {
                spriteWidth = i;
                break;
            }
        }

        if (spriteWidth != -1)
            break;

        for (int32_t j = 0; j < kWidth; j++)
        {
            if (bitmap[j][kCentreX + i] != OpenRCT2::Drawing::PaletteIndex::transparent)
            {
                spriteWidth = i;
                break;
            }
        }

        if (spriteWidth != -1)
            break;
    }
    spriteWidth++;

    int32_t spriteHeightNegative = -1;
    for (int32_t i = kCentreY - 1; i != 0; --i)
    {
        for (int32_t j = 0; j < kWidth; j++)
        {
            if (bitmap[kCentreY - i][j] != OpenRCT2::Drawing::PaletteIndex::transparent)
            {
                spriteHeightNegative = i;
                break;
            }
        }

        if (spriteHeightNegative != -1)
            break;
    }
    spriteHeightNegative++;

    int32_t spriteHeightPositive = -1;
    for (int32_t i = kCentreY - 1; i != 0; --i)
    {
        for (int32_t j = 0; j < kWidth; j++)
        {
            if (bitmap[kCentreY + i][j] != OpenRCT2::Drawing::PaletteIndex::transparent)
            {
                spriteHeightPositive = i;
                break;
            }
        }

        if (spriteHeightPositive != -1)
            break;
    }
    spriteHeightPositive++;

    // Moved from object paint

    if (carEntry.flags.has(CarEntryFlag::spriteBoundsIncludeInvertedSet))
    {
        spriteHeightNegative += 16;
    }

    carEntry.spriteWidth = spriteWidth;
    carEntry.spriteHeightNegative = spriteHeightNegative;
    carEntry.spriteHeightPositive = spriteHeightPositive;
}

bool CarEntry::isVisible() const
{
    return tabRotationMask != 0;
}
