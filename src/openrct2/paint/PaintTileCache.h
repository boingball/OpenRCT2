/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#pragma once

#include "Paint.h"

/**
 * Keeps the paint structs that each map tile adds to a paint column, so that repainting a region whose tiles have not
 * changed (a guest walked past) links the finished structs into the session instead of working them out again.
 *
 * This is possible because a column's horizontal culling does not depend on the region being repainted and its vertical
 * culling is unlimited (see ViewportPaint): what a tile adds is the same every time, except for the early exits that
 * skip a tile entirely above or below the region, and those are tested again from the stored extents. The structs are
 * linked in the order they were added, entities are still set up every time in between, and so the sort sees exactly the
 * list it would have seen: the pictures are identical.
 *
 * A stored tile is used only if its elements are still byte for byte what they were, and its rides still look the same.
 * What it takes from its neighbours (cliffs, water edges, smoothing) is covered by InvalidateTile(). Tiles that change
 * by the clock or with a vehicle mark themselves with PaintMarkTileAnimated() and are never stored.
 */
namespace OpenRCT2
{
    struct Viewport;
}

namespace OpenRCT2::PaintTileCache
{

    // Filled in by the painting code while a tile is being recorded.
    struct Recorder
    {
        PaintStruct* first = nullptr;
        PaintStruct** tail = nullptr;
        int32_t screenMinY = 0; // screen y of the tile at height 0
        int32_t maxHeight = 0;
        int32_t minZ = INT32_MIN; // lowest thing drawn on the tile; INT32_MIN if not known
        bool hasExtents = false;
        bool extentsOnly = false; // stop once the extents are known
        bool animated = false;
        bool useArena = true;
        bool overflow = false;
        bool link = true; // false: collect only, for the self-check
    };

    // Call before the columns of a viewport paint are generated; no session may be in use. Returns whether this paint can
    // use the cache.
    bool BeginPaint(const Viewport& viewport, const Drawing::RenderTarget& worldRT, int32_t columnWorldWidth);

    // Does the work of TileElementPaintSetup() for a session that BeginPaint() approved.
    void PaintTile(PaintSession& session, const CoordsXY& pos);

    // Memory for paint structs that outlive the session; nullptr when full.
    void* Allocate(size_t size);

    // The ground, or something else that shows on neighbouring tiles, changed here.
    void InvalidateTile(const CoordsXY& pos);
    // Forget everything (objects, park or appearance settings changed). Takes effect at the next paint.
    void InvalidateAll();

    struct Stats
    {
        uint32_t hits, culled, recorded, animated, flushes, mismatches;
        size_t bytes;
    };
    const Stats& GetStats();
} // namespace OpenRCT2::PaintTileCache

// Marks the tile being painted as one that changes with time or with a vehicle.
inline void PaintMarkTileAnimated(PaintSession& session)
{
    if (session.TileRecorder != nullptr)
        session.TileRecorder->animated = true;
}
