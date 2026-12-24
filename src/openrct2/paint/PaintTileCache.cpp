/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#include "PaintTileCache.h"

#include "../GameState.h"
#include "../config/Config.h"
#include "../drawing/LightFX.h"
#include "../entity/PatrolArea.h"
#include "../interface/Viewport.h"
#include "../interface/WindowBase.h"
#include "../platform/AmigaTrace.h"
#include "../ride/Ride.h"
#include "../ride/TrackDesign.h"
#include "../world/Map.h"
#include "../world/MapSelection.h"
#include "../world/TileInspector.h"
#include "../world/tile_element/EntranceElement.h"
#include "../world/tile_element/TrackElement.h"
#include "VirtualFloor.h"
#include "tile_element/Paint.TileElement.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

using namespace OpenRCT2::Drawing;

namespace OpenRCT2::PaintTileCache
{
    enum class EntryState : uint8_t
    {
        extents, // skipped so far, only the height range is known
        stored,
        animated,
    };

    struct Entry
    {
        const TileElement* elements;
        PaintStruct* first;
        int32_t tileX;
        int32_t tileY;
        int32_t columnX;
        int32_t screenMinY;
        int32_t maxHeight;
        int32_t minZ;
        uint32_t rideLook;
        TileElement* lastElement;
        uint16_t numElements;
        EntryState state;
        // followed by a copy of the elements
        TileElement* copy()
        {
            return reinterpret_cast<TileElement*>(this + 1);
        }
    };

    // Everything outside the map data that tile painting looks at. A change empties the cache.
    struct View
    {
        const void* selectedElement;
        uint64_t viewFlags;
        int32_t columnWorldWidth;
        int32_t heightMarkerOffset;
        CoordsXY mapSize;
        CoordsXY clipA;
        CoordsXY clipB;
        int8_t zoom;
        uint8_t rotation;
        uint8_t clipHeight;
        uint8_t options;

        bool operator==(const View&) const = default;
    };

    static constexpr int32_t kTableBits = 7;
    static constexpr int32_t kTableSize = 1 << kTableBits; // tiles each way
    static constexpr size_t kChunkSize = 64 * 1024;
    static constexpr size_t kDefaultMaxBytes = 4 * 1024 * 1024;

    static std::unique_ptr<Entry*[]> _table;
    static std::vector<std::unique_ptr<std::byte[]>> _chunks;
    static size_t _chunkIndex = 0;
    static size_t _chunkUsed = 0;
    static size_t _maxChunks = 0;
    static bool _flushPending = true;
    static bool _verify = false;
    static View _view{};
    static Stats _stats{};

    const Stats& GetStats()
    {
        _stats.bytes = _chunks.size() * kChunkSize;
        return _stats;
    }

    static bool Initialise()
    {
        static const bool enabled = [] {
            size_t maxBytes = kDefaultMaxBytes;
            char value[16] = {};
            // Kilobytes the cache may use; 0 switches it off.
            if (amiga_getenv_str("OPENRCT2_TILE_CACHE_KB", value, static_cast<int>(sizeof(value))))
                maxBytes = static_cast<size_t>(std::max(0, std::atoi(value))) * 1024;
            _maxChunks = maxBytes / kChunkSize;
            _verify = amiga_env_flag("OPENRCT2_TILE_CACHE_VERIFY") != 0;
            if (_maxChunks == 0)
                return false;
            _table = std::make_unique<Entry*[]>(kTableSize * kTableSize * 2);
            return true;
        }();
        return enabled;
    }

    void* Allocate(size_t size)
    {
        size = (size + 15) & ~static_cast<size_t>(15);
        if (_chunkIndex < _chunks.size() && _chunkUsed + size > kChunkSize)
        {
            _chunkIndex++;
            _chunkUsed = 0;
        }
        if (_chunkIndex >= _chunks.size())
        {
            if (_chunks.size() >= _maxChunks || size > kChunkSize)
                return nullptr;
            auto* chunk = new (std::nothrow) std::byte[kChunkSize];
            if (chunk == nullptr)
            {
                _maxChunks = _chunks.size(); // no more memory: make do with what there is
                return nullptr;
            }
            _chunks.emplace_back(chunk);
        }
        void* result = _chunks[_chunkIndex].get() + _chunkUsed;
        _chunkUsed += size;
        return result;
    }

    void* AllocateForRecorder(Recorder& recorder, size_t size)
    {
        if (!recorder.useArena)
            return nullptr;
        void* memory = Allocate(size);
        if (memory == nullptr)
            recorder.overflow = true;
        return memory;
    }

    static uint32_t TableIndex(int32_t tileX, int32_t tileY, int32_t columnParity)
    {
        return (((static_cast<uint32_t>(tileY) & (kTableSize - 1)) << kTableBits
                 | (static_cast<uint32_t>(tileX) & (kTableSize - 1)))
                << 1)
            | static_cast<uint32_t>(columnParity & 1);
    }

    void InvalidateTile(const CoordsXY& pos)
    {
        if (_table == nullptr)
            return;
        const int32_t tileX = pos.x >> 5, tileY = pos.y >> 5;
        for (int32_t y = tileY - 1; y <= tileY + 1; y++)
        {
            for (int32_t x = tileX - 1; x <= tileX + 1; x++)
            {
                const auto index = TableIndex(x, y, 0);
                _table[index] = nullptr;
                _table[index + 1] = nullptr;
            }
        }
    }

    void InvalidateAll()
    {
        _flushPending = true;
    }

    bool BeginPaint(const Viewport& viewport, const RenderTarget& worldRT, int32_t columnWorldWidth)
    {
        if (!Initialise())
            return false;

        const auto& config = Config::Get().general;
        const auto* mainWindow = WindowGetMain();
        if (mainWindow == nullptr || mainWindow->viewport != &viewport || config.multiThreading || columnWorldWidth != 32
            || worldRT.zoom_level < ZoomLevel{ 0 } || gTrackDesignSaveMode || gPaintBoundingBoxes || LightFx::IsAvailable()
            || !gMapSelectFlags.isEmpty() || VirtualFloorIsEnabled())
        {
            return false;
        }

        const auto patrolArea = GetPatrolAreaToRender();
        const auto* patrolStaff = std::get_if<EntityId>(&patrolArea);
        if (patrolStaff == nullptr || !patrolStaff->IsNull())
            return false;

        View view{};
        view.selectedElement = TileInspector::GetSelectedElement();
        view.viewFlags = viewport.flags.holder;
        view.columnWorldWidth = columnWorldWidth;
        view.heightMarkerOffset = GetHeightMarkerOffset();
        view.mapSize = GetMapSizeUnits();
        view.clipA = gClipSelectionA;
        view.clipB = gClipSelectionB;
        view.zoom = static_cast<int8_t>(viewport.zoom);
        view.rotation = viewport.rotation;
        view.clipHeight = gClipHeight;
        view.options = (config.landscapeSmoothing ? 1 : 0) | (config.transparentWater ? 2 : 0)
            | (gPaintWidePathsAsGhost ? 4 : 0) | (gPaintBlockedTiles ? 8 : 0) | (gShowSupportSegmentHeights ? 16 : 0)
            | (getGameState().cheats.sandboxMode ? 32 : 0);
        if (!(view == _view))
        {
            _view = view;
            _flushPending = true;
        }
        if (_flushPending)
        {
            _flushPending = false;
            std::fill_n(_table.get(), kTableSize * kTableSize * 2, nullptr);
            _chunkIndex = 0;
            _chunkUsed = 0;
            _stats.flushes++;
        }
        return true;
    }

    // What the rides on a tile contribute to its look, reduced to a number.
    static uint32_t GetRideLook(const TileElement* element)
    {
        uint32_t look = 0;
        do
        {
            RideId rideId;
            if (const auto* track = element->asTrack(); track != nullptr)
                rideId = track->getRideIndex();
            else if (const auto* entrance = element->asEntrance(); entrance != nullptr)
                rideId = entrance->getRideIndex();
            else
                continue;
            const auto* ride = GetRide(rideId);
            if (ride == nullptr)
                continue;
            const auto mix = [&look](uint32_t value) { look = ((look << 5) | (look >> 27)) ^ value; };
            mix((static_cast<uint32_t>(ride->type) << 16) | ride->entranceStyle);
            for (const auto& colours : ride->trackColours)
            {
                mix((static_cast<uint32_t>(colours.main) << 16) | (static_cast<uint32_t>(colours.additional) << 8)
                    | static_cast<uint32_t>(colours.supports));
            }
        } while (!(element++)->isLastForTile());
        return look;
    }

    static bool ElementsMatch(Entry& entry, const TileElement* elements)
    {
        static_assert(sizeof(TileElement) == 16);
        if (entry.elements != elements)
            return false;
        const auto* a = reinterpret_cast<const uint32_t*>(elements);
        const auto* b = reinterpret_cast<const uint32_t*>(entry.copy());
        uint32_t difference = 0;
        for (uint32_t n = entry.numElements; n > 0; n--, a += 4, b += 4)
            difference |= (a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3]);
        return difference == 0;
    }

    // The early exits of PaintTileElementBase().
    static bool IsOutside(const PaintSession& session, int32_t screenMinY, int32_t maxHeight, int32_t minZ)
    {
        const int32_t top = session.rt.WorldY();
        return screenMinY + 52 <= top || screenMinY - (maxHeight + 32) >= top + session.rt.WorldHeight()
            || (minZ != INT32_MIN && screenMinY - minZ + 52 <= top);
    }

    static void Link(PaintSession& session, PaintStruct* ps)
    {
        uint32_t back = session.QuadrantBackIndex, front = session.QuadrantFrontIndex;
        for (; ps != nullptr; ps = ps->NextInTile)
        {
            const uint32_t quadrant = ps->QuadrantIndex;
            ps->SortFlags = 0;
            ps->NextQuadrantEntry = session.Quadrants[quadrant];
            session.Quadrants[quadrant] = ps;
            back = std::min(back, quadrant);
            front = std::max(front, quadrant);
        }
        session.QuadrantBackIndex = back;
        session.QuadrantFrontIndex = front;
    }

    static void RunRecorder(PaintSession& session, const CoordsXY& pos, Recorder& recorder)
    {
        auto* const entity = session.CurrentlyDrawnEntity;
        session.CurrentlyDrawnEntity = nullptr; // or the structs would name whatever was painted last
        session.LastPS = nullptr;
        session.LastAttachedPS = nullptr;
        session.WoodenSupportsPrependTo = nullptr;
        recorder.tail = &recorder.first;
        session.TileRecorder = &recorder;
        TileElementPaintSetup(session, pos);
        session.TileRecorder = nullptr;
        session.CurrentlyDrawnEntity = entity;
        session.LastPS = nullptr;
        session.LastAttachedPS = nullptr;
        session.WoodenSupportsPrependTo = nullptr;
    }

    static bool SameStructs(const PaintStruct* a, const PaintStruct* b)
    {
        for (; a != nullptr && b != nullptr; a = a->Children, b = b->Children)
        {
            if (a->image_id != b->image_id || a->ScreenPos != b->ScreenPos
                || std::memcmp(&a->Bounds, &b->Bounds, sizeof(a->Bounds)) != 0 || a->InteractionItem != b->InteractionItem
                || a->Element != b->Element)
            {
                return false;
            }
            const auto* c = a->Attached;
            const auto* d = b->Attached;
            for (; c != nullptr && d != nullptr; c = c->NextEntry, d = d->NextEntry)
            {
                if (c->image_id != d->image_id || c->RelativePos != d->RelativePos || c->IsMasked != d->IsMasked)
                    return false;
            }
            if (c != d)
                return false;
        }
        return a == b;
    }

    // Self-check (OPENRCT2_TILE_CACHE_VERIFY): paint the tile again and compare with what was stored.
    static void Verify(PaintSession& session, const CoordsXY& pos, const Entry& entry)
    {
        Recorder recorder;
        recorder.useArena = false;
        recorder.link = false;
        RunRecorder(session, pos, recorder);
        const auto* a = entry.first;
        const auto* b = recorder.first;
        while (a != nullptr && b != nullptr && a->QuadrantIndex == b->QuadrantIndex && SameStructs(a, b))
        {
            a = a->NextInTile;
            b = b->NextInTile;
        }
        if (a != b)
        {
            const auto* ps = a != nullptr ? a : b;
            if (_stats.mismatches++ < 40)
            {
                std::printf(
                    "tile cache mismatch at %d,%d: element type %d, image %u, stored %u\n", static_cast<int>(pos.x >> 5),
                    static_cast<int>(pos.y >> 5), ps->Element == nullptr ? -1 : static_cast<int>(ps->Element->getType()),
                    b == nullptr ? 0u : static_cast<unsigned>(b->image_id.GetIndex()),
                    a == nullptr ? 0u : static_cast<unsigned>(a->image_id.GetIndex()));
            }
        }
    }

    void PaintTile(PaintSession& session, const CoordsXY& pos)
    {
        auto* const elements = MapIsEdge(pos) ? nullptr : MapGetFirstElementAt(pos);
        if (elements == nullptr)
        {
            TileElementPaintSetup(session, pos);
            return;
        }

        const int32_t tileX = pos.x >> 5, tileY = pos.y >> 5;
        const int32_t columnX = session.rt.zoom_level.ApplyTo(session.rt.cullingX);
        auto& slot = _table[TableIndex(tileX, tileY, columnX >> 5)];

        Entry* entry = slot;
        if (entry != nullptr && entry->tileX == tileX && entry->tileY == tileY && entry->columnX == columnX
            && ElementsMatch(*entry, elements))
        {
            if (IsOutside(session, entry->screenMinY, entry->maxHeight, entry->minZ))
            {
                _stats.culled++;
                return;
            }
            if (entry->state == EntryState::animated)
            {
                _stats.animated++;
                TileElementPaintSetup(session, pos);
                return;
            }
            if (entry->state == EntryState::stored && entry->rideLook == GetRideLook(elements))
            {
                _stats.hits++;
                if (_verify)
                    Verify(session, pos, *entry);
                Link(session, entry->first);
                session.MapPosition = pos;
                session.CurrentlyDrawnTileElement = entry->lastElement;
                session.LastPS = nullptr;
                session.LastAttachedPS = nullptr;
                return;
            }
        }
        else
        {
            size_t numElements = 1;
            for (const auto* e = elements; !e->isLastForTile(); e++)
                numElements++;
            entry = static_cast<Entry*>(Allocate(sizeof(Entry) + numElements * sizeof(TileElement)));
            slot = nullptr;
            if (entry == nullptr)
            {
                _flushPending = true;
                TileElementPaintSetup(session, pos);
                return;
            }
            entry->elements = elements;
            entry->first = nullptr;
            entry->tileX = tileX;
            entry->tileY = tileY;
            entry->columnX = columnX;
            entry->numElements = static_cast<uint16_t>(numElements);
            entry->state = EntryState::extents;
            std::memcpy(entry->copy(), elements, numElements * sizeof(TileElement));

            Recorder extents;
            extents.extentsOnly = true;
            RunRecorder(session, pos, extents);
            if (!extents.hasExtents)
            {
                TileElementPaintSetup(session, pos); // outside the clip selection or the like
                return;
            }
            entry->screenMinY = extents.screenMinY;
            entry->maxHeight = extents.maxHeight;
            entry->minZ = extents.minZ;
            slot = entry;
            if (IsOutside(session, entry->screenMinY, entry->maxHeight, entry->minZ))
                return;
        }

        Recorder recorder;
        RunRecorder(session, pos, recorder);
        _stats.recorded++;
        entry->first = recorder.first;
        entry->rideLook = GetRideLook(elements);
        entry->lastElement = session.CurrentlyDrawnTileElement;
        entry->state = recorder.animated ? EntryState::animated : EntryState::stored;
        if (recorder.overflow)
        {
            // Some of the structs live in the session only.
            slot = nullptr;
            _flushPending = true;
        }
    }
} // namespace OpenRCT2::PaintTileCache
