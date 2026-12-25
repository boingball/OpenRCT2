/*****************************************************************************
 * AmigaOS drawing engine: the X8 software rasteriser presented on an 8-bit
 * RTG screen. Dirty blocks are blitted straight from the paletted framebuffer
 * with WriteChunkyPixels; the palette goes to the screen's ViewPort.
 * Replaces HardwareDisplayDrawingEngine.cpp (SDL_Renderer) on AmigaOS.
 *****************************************************************************/
#ifdef __amigaos__

    #include "../../drawing/engines/DrawingEngineFactory.hpp"
    #include "AmigaWindow.h"
    #include "amiga_rain.h"
    #include "amiga_ui.h"

    #include <memory>
    #include <openrct2/config/Config.h>
    #include <openrct2/core/String.hpp>
    #include <openrct2/drawing/IDrawingEngine.h>
    #include <openrct2/drawing/WeatherDrawer.h>
    #include <openrct2/drawing/X8DrawingEngine.h>
    #include <openrct2/interface/Viewport.h>
    #include <openrct2/interface/Window.h>
    #include <openrct2/drawing/Drawing.Sprite.h>
    #include <openrct2/drawing/Drawing.h>
    #include <openrct2/paint/Paint.h>
    #include <openrct2/world/Weather.h>
    #include <openrct2/ride/TrackDesign.h>
    #include <openrct2/GameState.h>
    #include <openrct2/platform/AmigaTrace.h>
    #include <openrct2/ui/UiContext.h>

extern "C" unsigned amiga_ticks_ms(void);
using namespace OpenRCT2;
using namespace OpenRCT2::Drawing;
using namespace OpenRCT2::Ui;

// Collects the drops for the hardware sprites instead of painting them into the picture.
struct SpriteWeatherDrawer final : public IWeatherDrawer
{
    void Draw(
        RenderTarget& rt, int32_t x, int32_t y, int32_t width, int32_t height, int32_t xStart, int32_t yStart,
        const uint8_t* weatherpattern) override
    {
        amiga_rain_pattern(x, y, width, height, xStart, yStart, weatherpattern);
    }
};

class AmigaDrawingEngine final : public X8DrawingEngine
{
private:
    SpriteWeatherDrawer _spriteWeather;
    IUiContext& _uiContext;
    // Union of the dirty blocks drawn this frame; only this region is pushed to the RTG screen.
    int32_t _dbX0 = 0, _dbY0 = 0, _dbX1 = 0, _dbY1 = 0;
    // frame timing for the trace: rasterise (BeginDraw..blit), blit, pixels blitted
    unsigned _tBegin = 0, _msRaster = 0, _msBlit = 0;
    unsigned long _pxBlit = 0;

    // Per-band horizontal extent of this frame's changes, 32 rows a band. The single dirty union above spans the
    // whole screen as soon as the top toolbar and the bottom status bar change in the same frame, which is most
    // frames; presenting band by band skips the untouched middle. Used for the AGA presenter, where every pixel
    // in the presented area costs Fast-RAM reads even when unchanged. OPENRCT2_AGA_UNION=1 presents the union.
    static constexpr int32_t kBandShift = 5;
    static constexpr int32_t kMaxBands = 64;
    int32_t _bandX0[kMaxBands];
    int32_t _bandX1[kMaxBands];

    void resetDirtyBox()
    {
        _dbX0 = _dbY0 = 0x7FFFFFFF;
        _dbX1 = _dbY1 = -0x7FFFFFFF;
        for (int32_t b = 0; b < kMaxBands; b++)
        {
            _bandX0[b] = 0x7FFFFFFF;
            _bandX1[b] = -0x7FFFFFFF;
        }
    }

    // x1/y1 exclusive, already clipped to the framebuffer.
    void markDirty(int32_t x0, int32_t y0, int32_t x1, int32_t y1)
    {
        _dbX0 = std::min(_dbX0, x0);
        _dbY0 = std::min(_dbY0, y0);
        _dbX1 = std::max(_dbX1, x1);
        _dbY1 = std::max(_dbY1, y1);
        const int32_t b0 = std::min(y0 >> kBandShift, kMaxBands - 1);
        const int32_t b1 = std::min((y1 - 1) >> kBandShift, kMaxBands - 1);
        for (int32_t b = b0; b <= b1; b++)
        {
            _bandX0[b] = std::min(_bandX0[b], x0);
            _bandX1[b] = std::max(_bandX1[b], x1);
        }
    }

    void present(const uint8_t* bits, int32_t x0, int32_t y0, int32_t x1, int32_t y1)
    {
        amiga_ui_blit(bits + static_cast<size_t>(y0) * _pitch + x0, static_cast<int>(_pitch), x0, y0, x1 - x0, y1 - y0);
        _pxBlit += static_cast<unsigned long>(x1 - x0) * static_cast<unsigned long>(y1 - y0);
    }

public:
    explicit AmigaDrawingEngine(IUiContext& uiContext)
        : X8DrawingEngine(uiContext)
        , _uiContext(uiContext)
    {
        resetDirtyBox();
        AMIGA_TRACE("gfx: AmigaDrawingEngine created");
    }

    void Initialise() override
    {
    }

    void Resize(uint32_t width, uint32_t height) override
    {
        // LightFX writes 32-bit pixels; an 8-bit screen cannot show them.
        Config::Get().general.enableLightFx = false;
        AMIGA_TRACE(String::stdFormat("gfx: Resize %u x %u", width, height).c_str());
        X8DrawingEngine::Resize(width, height);
        AMIGA_TRACE("gfx: Resize done");
    }

    void SetPalette(const GamePalette& palette) override
    {
        uint8_t rgb[256 * 3];
        for (size_t i = 0; i < 256; i++)
        {
            rgb[i * 3 + 0] = palette[i].red;
            rgb[i * 3 + 1] = palette[i].green;
            rgb[i * 3 + 2] = palette[i].blue;
        }
        AMIGA_TRACE_ONCE("gfx: first SetPalette");
        amiga_ui_set_palette(rgb);
    }

    // Rain and snow are painted over the whole main viewport after the windows, and the base engine restores the
    // pixels underneath at the next BeginDraw. Neither pass marks dirty blocks, so with dirty-union blitting the
    // drops only reached the screen where something else had changed (a tester saw rain animating in the left
    // half of the view only). While weather is drawn, and for the frame that restores it, blit the whole screen.
    bool _weatherDrawn = false;

    static bool weatherIsDrawn()
    {
        if (!Config::Get().general.renderWeatherEffects || gTrackDesignSaveMode)
            return false;
        const auto* viewport = WindowGetViewport(WindowGetMain());
        if (viewport != nullptr && viewport->flags.has(ViewportFlag::highlightPathIssues))
            return false;
        return getGameState().weatherCurrent.level != Weather::Level::none;
    }

    void markWholeScreenDirty()
    {
        if (_width > 0 && _height > 0)
            markDirty(0, 0, static_cast<int32_t>(_width), static_cast<int32_t>(_height));
    }

    // A forced redraw repaints every window without going through the dirty grid; present all of it.
    void PaintWindows() override
    {
        const bool forced = gPaintForceRedraw;
        X8DrawingEngine::PaintWindows();
        if (forced)
            markWholeScreenDirty();
    }

    void PaintWeather() override
    {
        const bool drawn = weatherIsDrawn();
        if (!drawn)
        {
            amiga_ui_weather_off();
            return;
        }
        // The colour of the longest part of a drop stands for all of it: sprites have one colour here.
        static const bool noSprites = amiga_env_flag("OPENRCT2_NO_SPRITE_RAIN") != 0;
        const bool snow = Weather::isSnowing() || Weather::isTransitioningToSnow();
        if (!noSprites && amiga_ui_weather_begin(snow ? kSnowPattern[5] : kRainPattern[5]))
        {
            DrawWeather(*getRT(), &_spriteWeather);
            amiga_ui_weather_end();
            return;
        }
        X8DrawingEngine::PaintWeather();
        {
            markWholeScreenDirty();
            _weatherDrawn = true;
        }
    }

    void BeginDraw() override
    {
        AMIGA_TRACE_ONCE("gfx: first BeginDraw");
        // The main render target covers the whole screen, so its origin is 0,0 by definition and nothing in the
        // engine ever moves it. It is re-asserted here because a stray four-byte write clobbers the y field once
        // during start-up (reproducible on the emulator; it does not happen with sound switched off, and the write
        // itself is not yet found). Everything drawn straight to the screen rather than through a window reads that
        // field to decide whether it is off-target: with a garbage y, the frame-rate counter and the replay notice
        // were silently skipped for the whole session. A tester's trace now says whether it still happens.
        auto* mainRT = getRT();
        if (mainRT != nullptr && (mainRT->x != 0 || mainRT->y != 0))
        {
            AMIGA_TRACE_ONCE("gfx: main render target origin was clobbered, restored to 0,0");
            mainRT->x = 0;
            mainRT->y = 0;
        }
        resetDirtyBox();
        _tBegin = amiga_ticks_ms();
        X8DrawingEngine::BeginDraw();
        if (_weatherDrawn)
        {
            markWholeScreenDirty(); // the base class just restored the pixels under last frame's drops
            _weatherDrawn = false;
        }
    }

    void EndDraw() override
    {
        X8DrawingEngine::EndDraw();
        AMIGA_TRACE_ONCE("gfx: first EndDraw");
        // Present the union of this frame's dirty blocks as one contiguous chunky blit. This keeps the
        // picture whole (unlike per-block blitting, which left invalidation gaps) while only converting the
        // region that actually changed -- cheap on P96/uaegfx and much cheaper than a full-frame blit on
        // real Picasso96 hardware, where the chunky->native conversion is the cost.
        auto* window = static_cast<SDL_Window*>(_uiContext.GetWindow());
        if (_bits != nullptr && window != nullptr && _dbX1 > _dbX0 && _dbY1 > _dbY0)
        {
            int32_t x0 = std::max<int32_t>(0, _dbX0);
            int32_t y0 = std::max<int32_t>(0, _dbY0);
            int32_t x1 = std::min<int32_t>(std::min<int32_t>(_dbX1, static_cast<int32_t>(_width)), window->width);
            int32_t y1 = std::min<int32_t>(std::min<int32_t>(_dbY1, static_cast<int32_t>(_height)), window->height);
            if (x1 > x0 && y1 > y0)
            {
                const auto* bits = reinterpret_cast<const uint8_t*>(_bits);
                unsigned tb = amiga_ticks_ms();
                _msRaster += tb - _tBegin;
                static const bool unionOnly = amiga_env_flag("OPENRCT2_AGA_UNION") != 0;
                if (amiga_ui_blit_method() == 2 && !unionOnly)
                {
                    // Each band's own extent, clipped like the union; consecutive bands with the same extent
                    // are presented as one rectangle.
                    int32_t runY0 = -1, runX0 = 0, runX1 = 0, runY1 = 0;
                    for (int32_t b = 0; b < kMaxBands; b++)
                    {
                        const int32_t by0 = std::max(y0, b << kBandShift);
                        const int32_t by1 = b == kMaxBands - 1 ? y1 : std::min(y1, (b + 1) << kBandShift);
                        const int32_t bx0 = std::max(x0, _bandX0[b]);
                        const int32_t bx1 = std::min(x1, _bandX1[b]);
                        const bool dirty = by1 > by0 && bx1 > bx0;
                        if (runY0 >= 0 && (!dirty || bx0 != runX0 || bx1 != runX1 || by0 != runY1))
                        {
                            present(bits, runX0, runY0, runX1, runY1);
                            runY0 = -1;
                        }
                        if (!dirty)
                            continue;
                        if (runY0 < 0)
                        {
                            runY0 = by0;
                            runX0 = bx0;
                            runX1 = bx1;
                        }
                        runY1 = by1;
                    }
                    if (runY0 >= 0)
                        present(bits, runX0, runY0, runX1, runY1);
                }
                else
                {
                    present(bits, x0, y0, x1, y1);
                }
                _msBlit += amiga_ticks_ms() - tb;
            }
        }
        resetDirtyBox();
        // Frame-rate probe: report frames and average blit ms every ~100 frames.
        static unsigned frames = 0, t0 = 0;
        if (t0 == 0)
            t0 = amiga_ticks_ms();
        if (++frames >= 100)
        {
            unsigned now = amiga_ticks_ms();
            unsigned dt = now - t0;
            AMIGA_TRACE(
                String::stdFormat(
                    "gfx: %u frames in %u ms = %u.%02u fps; rasterise %u ms, blit %u ms for %lu kpx (%s, %lu KB to Chip); viewport paints %u: "
                    "generate %u, sort %u, draw %u ms, %u columns",
                    frames, dt, dt ? frames * 1000u / dt : 0u, dt ? (frames * 100000u / dt) % 100u : 0u, _msRaster, _msBlit,
                    _pxBlit / 1000ul, amiga_ui_blit_method() == 2 ? "AGA c2p8" :
                        (amiga_ui_blit_method() == 1 ? "direct" : "chunky"), amiga_ui_chip_written() / 1024, gViewportPaintStat[0],
                    gViewportPaintStat[1], gViewportPaintStat[2], gViewportPaintStat[3], gViewportPaintStat[4])
                    .c_str());
            for (auto& v : gViewportPaintStat)
                v = 0;
            // The heap walk (dlmallinfo over every chunk) only when the line can be written; OPENRCT2_NO_HEAP_STATS
            // skips it even then (bisecting a hang on Emu68 that appears a few seconds into a park).
            static const bool heapStatsOff = amiga_env_flag("OPENRCT2_NO_HEAP_STATS") != 0;
            if (amiga_trace_enabled() && !heapStatsOff)
            {
                unsigned long footprint = 0, inUse = 0;
                amiga_malloc_stats(&footprint, &inUse);
                // The two chunked stores are reported alongside: they are the largest single allocations and
                // the whole point of chunking them is that the park decides how much of each it pays for.
                const auto& gs = getGameState();
                const unsigned long entityKB = static_cast<unsigned long>(
                    gs.entities.allocatedChunks() * EntityRegistry::chunkBytes() / 1024);
                const unsigned long rideKB = static_cast<unsigned long>(
                    gs.rides.allocatedChunks() * RideStore::kChunkSlots * sizeof(Ride) / 1024);
                AMIGA_TRACE(String::stdFormat(
                                "heap: footprint %lu KB, in use %lu KB, free system memory %u KB (entity slots %lu KB, "
                                "rides %lu KB)",
                                footprint / 1024, inUse / 1024, amiga_avail_kb(), entityKB, rideKB)
                                .c_str());
            }
            if (gPaintProfEnabled)
            {
                static const char* kNames[13] = { "surface", "path",     "track",    "smallScenery", "entrance",
                                                  "wall",    "largeSc",  "banner",   "tileSetup",    "entities",
                                                  "sfNeigh", "sfSides",  "sfGround" };
                std::string line = "paint: sampled ms/calls by type:";
                for (int i = 0; i < 13; i++)
                {
                    line += std::string(" ") + kNames[i] + " " + std::to_string(gPaintProfUs[i] * 16 / 1000) + "/"
                        + std::to_string(gPaintProfN[i]);
                    gPaintProfUs[i] = gPaintProfN[i] = 0;
                }
                line += "; sprites " + std::to_string(gDrawSpriteStat[0]) + " drawn " + std::to_string(gDrawSpriteStat[1])
                    + " (" + std::to_string(gDrawSpriteStat[3]) + " remapped/blended), " + std::to_string(gDrawSpriteStat[2] / 1000)
                    + " kpx";
                for (auto& v : gDrawSpriteStat)
                    v = 0;
                line += "; surfaces " + std::to_string(gPaintSurfaceStat[0]) + " (" + std::to_string(gPaintSurfaceStat[1])
                    + " ground below target), tiles culled above target " + std::to_string(gPaintSurfaceStat[2]) + ", entries added "
                    + std::to_string(gPaintSurfaceStat[3]);
                for (auto& v : gPaintSurfaceStat)
                    v = 0;
                AMIGA_TRACE(line.c_str());
            }
            {
                // the four window classes that cost the most drawing time in this period
                std::string line = "gfx: window draw ms/calls by class:";
                for (int n = 0; n < 8; n++)
                {
                    int best = -1;
                    for (int c = 0; c < 256; c++)
                        if (gWindowDrawStat[c].calls != 0 && (best < 0 || gWindowDrawStat[c].ms > gWindowDrawStat[best].ms))
                            best = c;
                    if (best < 0)
                        break;
                    line += " " + std::to_string(best) + ":" + std::to_string(gWindowDrawStat[best].ms) + "/"
                        + std::to_string(gWindowDrawStat[best].calls) + "/"
                        + std::to_string(gWindowDrawStat[best].pixels / std::max<uint32_t>(1, gWindowDrawStat[best].calls)) + "px";
                    gWindowDrawStat[best].calls = 0;
                }
                for (auto& st : gWindowDrawStat)
                    st = {};
                AMIGA_TRACE(line.c_str());
            }
            frames = 0;
            t0 = now;
            _msRaster = _msBlit = 0;
            _pxBlit = 0;
        }
    }

    // A viewport scroll moves the already-drawn pixels inside the framebuffer and only the exposed strips are
    // drawn as dirty blocks. Since this engine pushes just the dirty union to the screen, the moved pixels have to
    // join that union or the screen scrolls in pieces (tester report: "scrollt nur so Teile vom Bildschirm").
    //
    // A zero shift copies nothing: the viewport-shift code (ShiftRedraw in Viewport.cpp) uses it to report a region
    // it repainted straight into the framebuffer, outside the dirty grid.
    void CopyRect(int32_t x, int32_t y, int32_t width, int32_t height, int32_t dx, int32_t dy) override
    {
        if (dx != 0 || dy != 0)
            X8DrawingEngine::CopyRect(x, y, width, height, dx, dy);
        int32_t x0 = std::max<int32_t>(0, std::min(x, x - dx));
        int32_t y0 = std::max<int32_t>(0, std::min(y, y - dy));
        int32_t x1 = std::min<int32_t>(static_cast<int32_t>(_width), std::max(x, x - dx) + width);
        int32_t y1 = std::min<int32_t>(static_cast<int32_t>(_height), std::max(y, y - dy) + height);
        if (x1 <= x0 || y1 <= y0)
            return;
        markDirty(x0, y0, x1, y1);
    }

protected:
    void OnDrawDirtyBlock(int32_t left, int32_t top, int32_t right, int32_t bottom) override
    {
        if (_bits == nullptr)
            return;
        auto* window = static_cast<SDL_Window*>(_uiContext.GetWindow());
        if (window == nullptr)
            return;
        // right/bottom are exclusive; clip to both the framebuffer and the screen
        int32_t x0 = std::max<int32_t>(0, left);
        int32_t y0 = std::max<int32_t>(0, top);
        int32_t x1 = std::min<int32_t>(std::min<int32_t>(right, static_cast<int32_t>(_width)), window->width);
        int32_t y1 = std::min<int32_t>(std::min<int32_t>(bottom, static_cast<int32_t>(_height)), window->height);
        if (x1 <= x0 || y1 <= y0)
            return;
        // Accumulate into the frame's dirty bounding box and bands; presented once in EndDraw.
        markDirty(x0, y0, x1, y1);
    }
};

std::unique_ptr<IDrawingEngine> OpenRCT2::Ui::CreateHardwareDisplayDrawingEngine(IUiContext& uiContext)
{
    return std::make_unique<AmigaDrawingEngine>(uiContext);
}

#endif // __amigaos__
