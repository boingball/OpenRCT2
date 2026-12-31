/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#include "PeepAnimations.h"

#include "../Context.h"
#include "../core/RandomSeed.h"
#include "../drawing/Drawing.Sprite.h"
#include "../drawing/RenderTarget.h"
#include "../entity/Peep.h"
#include "../entity/Staff.h"
#include "../object/ObjectLimits.h"
#include "../object/ObjectManager.h"
#include "../object/PeepAnimationsObject.h"

#include <algorithm>
#include <random>
#include <sstream>

namespace OpenRCT2
{
    static const EnumMap<PeepAnimationType> availableGuestAnimations(
        {
            { "walking", PeepAnimationType::walking },
            { "checkTime", PeepAnimationType::checkTime },
            { "watchRide", PeepAnimationType::watchRide },
            { "eatFood", PeepAnimationType::eatFood },
            { "shakeHead", PeepAnimationType::shakeHead },
            { "emptyPockets", PeepAnimationType::emptyPockets },
            { "holdMat", PeepAnimationType::holdMat },
            { "sittingIdle", PeepAnimationType::sittingIdle },
            { "sittingEatFood", PeepAnimationType::sittingEatFood },
            { "sittingLookAroundLeft", PeepAnimationType::sittingLookAroundLeft },
            { "sittingLookAroundRight", PeepAnimationType::sittingLookAroundRight },
            { "hanging", PeepAnimationType::hanging },
            { "wow", PeepAnimationType::wow },
            { "throwUp", PeepAnimationType::throwUp },
            { "jump", PeepAnimationType::jump },
            { "drowning", PeepAnimationType::drowning },
            { "joy", PeepAnimationType::joy },
            { "readMap", PeepAnimationType::readMap },
            { "wave", PeepAnimationType::wave },
            { "wave2", PeepAnimationType::wave2 },
            { "takePhoto", PeepAnimationType::takePhoto },
            { "clap", PeepAnimationType::clap },
            { "disgust", PeepAnimationType::disgust },
            { "drawPicture", PeepAnimationType::drawPicture },
            { "beingWatched", PeepAnimationType::beingWatched },
            { "withdrawMoney", PeepAnimationType::withdrawMoney },
        });

    static const EnumMap<PeepAnimationType> availableHandymanAnimations(
        {
            { "walking", PeepAnimationType::walking },
            { "watchRide", PeepAnimationType::watchRide },
            { "hanging", PeepAnimationType::hanging },
            { "staffMower", PeepAnimationType::staffMower },
            { "staffSweep", PeepAnimationType::staffSweep },
            { "drowning", PeepAnimationType::drowning },
            { "staffWatering", PeepAnimationType::staffWatering },
            { "staffEmptyBin", PeepAnimationType::staffEmptyBin },
        });

    static const EnumMap<PeepAnimationType> availableMechanicAnimations(
        {
            { "walking", PeepAnimationType::walking },
            { "watchRide", PeepAnimationType::watchRide },
            { "hanging", PeepAnimationType::hanging },
            { "drowning", PeepAnimationType::drowning },
            { "staffAnswerCall", PeepAnimationType::staffAnswerCall },
            { "staffAnswerCall2", PeepAnimationType::staffAnswerCall2 },
            { "staffCheckBoard", PeepAnimationType::staffCheckBoard },
            { "staffFix", PeepAnimationType::staffFix },
            { "staffFix2", PeepAnimationType::staffFix2 },
            { "staffFixGround", PeepAnimationType::staffFixGround },
            { "staffFix3", PeepAnimationType::staffFix3 },
        });

    static const EnumMap<PeepAnimationType> availableSecurityAnimations(
        {
            { "walking", PeepAnimationType::walking },
            { "watchRide", PeepAnimationType::watchRide },
            { "hanging", PeepAnimationType::hanging },
            { "drowning", PeepAnimationType::drowning },
        });

    static const EnumMap<PeepAnimationType> availableEntertainerAnimations(
        {
            { "walking", PeepAnimationType::walking },
            { "watchRide", PeepAnimationType::watchRide },
            { "hanging", PeepAnimationType::hanging },
            { "drowning", PeepAnimationType::drowning },
            { "joy", PeepAnimationType::joy },
            { "wave2", PeepAnimationType::wave2 },
        });

    const EnumMap<PeepAnimationType>& getAnimationsByPeepType(AnimationPeepType peepType)
    {
        switch (peepType)
        {
            case AnimationPeepType::guest:
                return availableGuestAnimations;
            case AnimationPeepType::handyman:
                return availableHandymanAnimations;
            case AnimationPeepType::mechanic:
                return availableMechanicAnimations;
            case AnimationPeepType::security:
                return availableSecurityAnimations;
            case AnimationPeepType::entertainer:
            default:
                return availableEntertainerAnimations;
        }
    }

    AnimationPeepType getAnimationPeepType(StaffType staffType)
    {
        switch (staffType)
        {
            case StaffType::handyman:
                return AnimationPeepType::handyman;
            case StaffType::mechanic:
                return AnimationPeepType::mechanic;
            case StaffType::security:
                return AnimationPeepType::security;
            case StaffType::entertainer:
            default:
                return AnimationPeepType::entertainer;
        }
    }

    ObjectEntryIndex findPeepAnimationsIndexForType(const AnimationPeepType type)
    {
        auto& objManager = GetContext()->GetObjectManager();
        for (auto i = 0u; i < kMaxPeepAnimationsObjects; i++)
        {
            auto* animObj = objManager.GetLoadedObject<PeepAnimationsObject>(i);
            if (animObj != nullptr && animObj->GetPeepType() == type)
                return i;
        }
        return kObjectEntryIndexNull;
    }

    PeepAnimationsObject* findPeepAnimationsObjectForType(const AnimationPeepType type)
    {
        auto& objManager = GetContext()->GetObjectManager();
        for (auto i = 0u; i < kMaxPeepAnimationsObjects; i++)
        {
            auto* animObj = objManager.GetLoadedObject<PeepAnimationsObject>(i);
            if (animObj != nullptr && animObj->GetPeepType() == type)
                return animObj;
        }
        return nullptr;
    }

    std::vector<ObjectEntryIndex> findAllPeepAnimationsIndexesForType(const AnimationPeepType type, bool randomOnly)
    {
        std::vector<ObjectEntryIndex> output{};
        auto& objManager = GetContext()->GetObjectManager();
        for (auto i = 0u; i < kMaxPeepAnimationsObjects; i++)
        {
            auto* animObj = objManager.GetLoadedObject<PeepAnimationsObject>(i);
            if (animObj == nullptr || animObj->GetPeepType() != type)
                continue;

            if (randomOnly && animObj->ShouldExcludeFromRandomPlacement())
                continue;

            output.push_back(i);
        }
        return output;
    }

    std::vector<PeepAnimationsObject*> findAllPeepAnimationsObjectForType(const AnimationPeepType type, bool randomOnly)
    {
        std::vector<PeepAnimationsObject*> output{};
        auto& objManager = GetContext()->GetObjectManager();
        for (auto i = 0u; i < kMaxPeepAnimationsObjects; i++)
        {
            auto* animObj = objManager.GetLoadedObject<PeepAnimationsObject>(i);
            if (animObj == nullptr || animObj->GetPeepType() != type)
                continue;

            if (randomOnly && animObj->ShouldExcludeFromRandomPlacement())
                continue;

            output.push_back(animObj);
        }
        return output;
    }

    ObjectEntryIndex findRandomPeepAnimationsIndexForType(const AnimationPeepType type)
    {
        // Get available costumes, excluding from random placement as requested
        auto costumes = findAllPeepAnimationsIndexesForType(type, true);

        // No costumes? Try again without respecting the random placement flag
        if (costumes.empty())
            costumes = findAllPeepAnimationsIndexesForType(type);

        // Still no costumes available? Bail out
        if (costumes.empty())
            return kObjectEntryIndexNull;

        std::vector<ObjectEntryIndex> out{};
        std::sample(costumes.begin(), costumes.end(), std::back_inserter(out), 1, std::mt19937{ RandomDeviceSeed() });
        return !out.empty() ? out[0] : kObjectEntryIndexNull;
    }

    std::vector<AnimationGroupResult> getAnimationGroupsByPeepType(const AnimationPeepType type)
    {
        std::vector<AnimationGroupResult> groups{};

        auto& objManager = GetContext()->GetObjectManager();
        for (auto i = 0u; i < kMaxPeepAnimationsObjects; i++)
        {
            auto* animObj = objManager.GetLoadedObject<PeepAnimationsObject>(i);
            if (animObj == nullptr || animObj->GetPeepType() != type)
                continue;

            for (auto j = 0u; j < animObj->GetNumAnimationGroups(); j++)
            {
                auto group = PeepAnimationGroup(j);
                auto scriptName = animObj->GetScriptName(group);
                if (scriptName.empty())
                    continue;

                groups.push_back(
                    {
                        .objectId = ObjectEntryIndex(i),
                        .group = group,
                        .legacyPosition = animObj->GetLegacyPosition(group),
                        .rawName = animObj->GetCostumeName(),
                        .scriptName = scriptName,
                    });
            }
        }

        std::sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) { return a.rawName < b.rawName; });

        return groups;
    }

    std::vector<AvailableCostume> getAvailableCostumeStrings(const AnimationPeepType type)
    {
        auto availCostumeIndexes = findAllPeepAnimationsIndexesForType(type);
        auto availCostumeObjects = findAllPeepAnimationsObjectForType(type);

        auto availableCostumes = std::vector<AvailableCostume>{};
        for (auto i = 0u; i < availCostumeObjects.size(); i++)
        {
            auto baseName = availCostumeObjects[i]->GetCostumeName();
            auto inlineImageId = availCostumeObjects[i]->GetInlineImageId();

            // std::format doesn't appear to be available on macOS <13.3
            std::stringstream out{};
            out << "{INLINE_SPRITE}";
            for (auto b = 0; b < 32; b += 8)
                out << '{' << ((inlineImageId >> b) & 0xFF) << '}';
            out << ' ';
            out << baseName;

            availableCostumes.push_back(
                {
                    .index = availCostumeIndexes[i],
                    .object = availCostumeObjects[i],
                    .rawName = baseName,
                    .friendlyName = out.str(),
                });
        }

        std::sort(availableCostumes.begin(), availableCostumes.end(), [](const auto& a, const auto& b) {
            return a.rawName < b.rawName;
        });

        return availableCostumes;
    }

    // Adapted from CarEntry.cpp
    SpriteBounds inferMaxAnimationDimensions(const PeepAnimation& anim)
    {
        constexpr int32_t kWidth = 200;
        constexpr int32_t kHeight = 200;
        constexpr int32_t kCentreX = kWidth / 2;
        constexpr int32_t kCentreY = kHeight / 2;

        const auto numImages = *(std::max_element(anim.frameOffsets.begin(), anim.frameOffsets.end())) + 1;

        // The part of the bitmap that the images can draw on. Only that is cleared and looked at: there are over a
        // thousand animations, and going through all of the bitmap takes seconds on a slow processor.
        int32_t left = kWidth, top = kHeight, right = 0, bottom = 0;
        for (int32_t i = 0; i < numImages; ++i)
        {
            const auto* g1 = GfxGetG1Element(anim.baseImage + i);
            if (g1 == nullptr)
                continue;
            left = std::min<int32_t>(left, kCentreX + g1->xOffset);
            top = std::min<int32_t>(top, kCentreY + g1->yOffset);
            right = std::max<int32_t>(right, kCentreX + g1->xOffset + g1->width);
            bottom = std::max<int32_t>(bottom, kCentreY + g1->yOffset + g1->height);
        }
        left = std::max(left, 0);
        top = std::max(top, 0);
        right = std::min(right, kWidth);
        bottom = std::min(bottom, kHeight);
        if (left >= right || top >= bottom)
            return {};

        Drawing::PaletteIndex bitmap[kHeight][kWidth];
        for (int32_t y = top; y < bottom; y++)
            std::fill(bitmap[y] + left, bitmap[y] + right, Drawing::PaletteIndex::transparent);

        Drawing::RenderTarget rt = {
            .bits = reinterpret_cast<Drawing::PaletteIndex*>(bitmap),
            .x = -(kWidth / 2),
            .y = -(kHeight / 2),
            .width = kWidth,
            .height = kHeight,
            .pitch = 0,
            .zoom_level = ZoomLevel{ 0 },
        };

        for (int32_t i = 0; i < numImages; ++i)
        {
            GfxDrawSpriteSoftware(rt, ImageId(anim.baseImage + i), { 0, 0 });
        }

        // The first and last row and column with anything in them
        int32_t firstX = kWidth, lastX = -1, firstY = kHeight, lastY = -1;
        for (int32_t y = top; y < bottom; y++)
        {
            const auto* row = bitmap[y];
            int32_t x = left;
            while (x < right && row[x] == Drawing::PaletteIndex::transparent)
                x++;
            if (x == right)
                continue;
            firstX = std::min(firstX, x);
            firstY = std::min(firstY, y);
            lastY = y;
            x = right - 1;
            while (x > lastX && row[x] == Drawing::PaletteIndex::transparent)
                x--;
            lastX = std::max(lastX, x);
        }

        // How far they are from the centre: at most 99, plus one. (An image that touches only the very centre counts
        // as nothing.)
        const auto extent = [](int32_t distance) {
            return static_cast<uint8_t>(distance <= 0 ? 0 : std::min(distance, 99) + 1);
        };
        return {
            .spriteWidth = extent(std::max(kCentreX - firstX, lastX - kCentreX)),
            .spriteHeightNegative = extent(kCentreY - firstY),
            .spriteHeightPositive = extent(lastY - kCentreY),
        };
    }
} // namespace OpenRCT2
