/* SPDX-License-Identifier: GPL-3.0-only
 * Headless benchmark and picture check of partial viewport repaints: a park runs, whatever it invalidates is
 * repainted exactly as the game's main view would, and every frame's framebuffer is fingerprinted. Two runs with
 * different OPENRCT2_* drawing switches must print the same fingerprints.
 */
#include <openrct2/Context.h>
#include <openrct2/Game.h>
#include <openrct2/GameState.h>
#include <openrct2/OpenRCT2.h>
#include <openrct2/PlatformEnvironment.h>
#include <openrct2/audio/AudioContext.h>
#include <openrct2/config/Config.h>
#include <openrct2/core/DataSerialiser.h>
#include <openrct2/core/MemoryStream.h>
#include <openrct2/SpriteIds.h>
#include <openrct2/drawing/Drawing.Sprite.h>
#include <openrct2/drawing/G1Element.h>
#include <openrct2/drawing/Palette.h>
#include <openrct2/drawing/X8DrawingEngine.h>
#include <openrct2/entity/EntityList.h>
#include <openrct2/entity/Guest.h>
#include <openrct2/entity/Litter.h>
#include <openrct2/entity/Staff.h>
#include <openrct2/interface/Viewport.h>
#include <openrct2/interface/Window.h>
#include <openrct2/interface/WindowBase.h>
#include <openrct2/localisation/Language.h>
#include <openrct2/object/Object.h>
#include <openrct2/object/ObjectList.h>
#include <openrct2/object/ObjectManager.h>
#include <openrct2/paint/Paint.h>
#include <openrct2/ui/UiContext.h>
#include <openrct2/paint/PaintTileCache.h>
#include <openrct2/ride/Vehicle.h>
#include <openrct2/scenario/Scenario.h>
#include <openrct2/world/Map.h>
#include <openrct2/world/ParkData.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

#if defined(__linux__)
    #include <csignal>
    #include <sys/time.h>
    #include <ucontext.h>
#endif

using namespace OpenRCT2;
using namespace OpenRCT2::Drawing;

extern "C" {
void bench_tick_begin();
void bench_tick_end();
void bench_draw_begin();
void bench_draw_end();
// Markers for profilers: everything of interest happens between a begin and its end.
__attribute__((noinline)) void bench_tick_begin() { __asm__ volatile(""); }
__attribute__((noinline)) void bench_tick_end() { __asm__ volatile(""); }
__attribute__((noinline)) void bench_draw_begin() { __asm__ volatile(""); }
__attribute__((noinline)) void bench_draw_end() { __asm__ volatile(""); }
}

namespace
{
    struct BenchWindow final : WindowBase
    {
        void onDraw(RenderTarget& rt) override
        {
            ViewportRender(rt, viewport);
        }
    };

#if defined(__linux__)
    // BENCH_PROF=<file>: samples the program counter while drawing (or ticking, BENCH_PROF_TICKS=1, or loading the park,
    // BENCH_PROF_LOAD=1) and writes one
    // address a line; tools such as nm turn them into functions. Works under qemu-user too.
    constexpr size_t kMaxSamples = 400000;
    uintptr_t* gSamples = nullptr;
    volatile size_t gSampleCount = 0;
    volatile bool gSampling = false;

    void onSample(int, siginfo_t*, void* context)
    {
        if (!gSampling || gSampleCount >= kMaxSamples)
            return;
        const auto* uc = static_cast<const ucontext_t*>(context);
    #if defined(__m68k__)
        gSamples[gSampleCount] = static_cast<uintptr_t>(uc->uc_mcontext.gregs[R_PC]);
    #elif defined(__x86_64__)
        gSamples[gSampleCount] = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
    #else
        gSamples[gSampleCount] = 0;
    #endif
        gSampleCount = gSampleCount + 1;
    }

    void startSampler()
    {
        gSamples = new uintptr_t[kMaxSamples];
        struct sigaction action = {};
        action.sa_sigaction = onSample;
        action.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGPROF, &action, nullptr);
        const itimerval interval = { { 0, 1000 }, { 0, 1000 } };
        setitimer(ITIMER_PROF, &interval, nullptr);
    }
#endif

    struct ObjectStrings : Object
    {
        static const StringTable& Of(const Object& object)
        {
            constexpr const StringTable& (Object::*get)() const = &ObjectStrings::GetStringTable;
            return (object.*get)();
        }
    };

    // Writes what the loaded objects are and the fingerprint of every image, to compare two versions of the loader.
    void listObjects(const char* file)
    {
        FILE* out = std::fopen(file, "w");
        if (out == nullptr)
            return;
        auto& objects = GetContext()->GetObjectManager();
        for (uint8_t type = 0; type < EnumValue(ObjectType::count); type++)
        {
            for (size_t i = 0; i < getObjectEntryGroupCount(static_cast<ObjectType>(type)); i++)
            {
                auto* object = objects.GetLoadedObject(static_cast<ObjectType>(type), i);
                if (object == nullptr)
                    continue;
                std::fprintf(
                    out, "object %u %zu %s '%s'", type, i, std::string(object->GetIdentifier()).c_str(),
                    object->GetName().c_str());
                for (uint8_t id = 0; id < 8; id++)
                    for (uint8_t language = 0; language < LANGUAGE_COUNT; language++)
                        std::fprintf(
                            out, "|%s",
                            ObjectStrings::Of(*object).GetString(language, static_cast<ObjectStringID>(id)).c_str());
                std::fprintf(out, "\n");
            }
        }
        for (ImageIndex i = 0; i < SPR_IMAGE_LIST_END; i++)
        {
            const auto* g1 = GfxGetG1Element(i);
            if (g1 == nullptr || g1->offset == nullptr)
                continue;
            const size_t size = g1->flags.has(G1Flag::hasRLECompression)
                ? static_cast<size_t>(g1->height) * 2 : static_cast<size_t>(g1->width) * g1->height;
            uint32_t h = 2166136261u;
            for (size_t k = 0; k < size; k++)
                h = (h ^ g1->offset[k]) * 16777619u;
            std::fprintf(
                out, "image %u %d %d %d %d %u %d %08x\n", i, g1->width, g1->height, g1->xOffset, g1->yOffset,
                static_cast<unsigned>(g1->flags.holder), g1->zoomedOffset, h);
        }
        std::fclose(out);
    }

    // The middle of the 8x8-tile block with the most in it: guests, and things built on the ground.
    CoordsXY busiestSpot()
    {
        static int count[128][128] = {};
        for (auto* guest : EntityList<Guest>())
        {
            if (guest->x != kLocationNull && guest->x >= 0 && guest->y >= 0)
                count[(guest->x >> 8) & 127][(guest->y >> 8) & 127] += 4;
        }
        for (int x = 1; x < 255; x++)
        {
            for (int y = 1; y < 255; y++)
            {
                const auto* element = MapGetFirstElementAt(TileCoordsXY{ x, y });
                if (element == nullptr || MapIsEdge(TileCoordsXY{ x, y }.toCoordsXY()))
                    continue;
                do
                {
                    const auto type = element->getType();
                    if (type == TileElementType::track || type == TileElementType::largeScenery)
                        count[x >> 3][y >> 3] += 3;
                    else if (type != TileElementType::surface)
                        count[x >> 3][y >> 3] += 1;
                } while (!(element++)->isLastForTile());
            }
        }
        int best = 0;
        CoordsXY result = { 1024, 1024 };
        for (int x = 0; x < 128; x++)
            for (int y = 0; y < 128; y++)
                if (count[x][y] > best)
                {
                    best = count[x][y];
                    result = { x * 256 + 128, y * 256 + 128 };
                }
        std::printf("busiest block: tile %d,%d scores %d\n", result.x / 32, result.y / 32, best);
        return result;
    }

    uint32_t entitiesFingerprint()
    {
        MemoryStream buffer;
        DataSerialiser ds(true, buffer);
        for (auto* e : EntityList<Guest>())
            e->serialise(ds);
        for (auto* e : EntityList<Staff>())
            e->serialise(ds);
        for (auto* e : EntityList<Vehicle>())
            e->serialise(ds);
        for (auto* e : EntityList<Litter>())
            e->serialise(ds);
        uint32_t h = 2166136261u;
        const auto* bytes = static_cast<const uint8_t*>(buffer.GetData());
        for (size_t i = 0; i < buffer.GetLength(); i++)
            h = (h ^ bytes[i]) * 16777619u;
        return h;
    }

    int envInt(const char* name, int fallback)
    {
        const char* v = std::getenv(name);
        return v != nullptr ? std::atoi(v) : fallback;
    }
} // namespace

int main(int argc, char** argv)
{
    if (argc < 6)
    {
        std::fprintf(
            stderr,
            "Usage: openrct2-draw-bench park frames data-directory private-user-directory rct2-directory\n"
            "  BENCH_W BENCH_H (640 256), BENCH_X BENCH_Y (map tile, BENCH_X=-1 for the busiest spot, default the park's saved view), BENCH_ZOOM (0),\n"
            "  BENCH_ROT (0-3), BENCH_TICKS per frame (1), BENCH_WARMUP ticks (40), BENCH_SCROLL pixels per frame (0),\n"
            "  BENCH_HASH=1 prints a fingerprint per frame, BENCH_DUMP=<frame>:<file> writes that frame's pixels\n");
        return 2;
    }
    try
    {
        const auto dataPath = std::filesystem::absolute(argv[3]).string();
        const auto userPath = std::filesystem::absolute(argv[4]).string();
        std::filesystem::create_directories(userPath);
        gOpenRCT2Headless = true;
        gOpenRCT2SilentBreakpad = true;
        gCustomUserDataPath = userPath;
        gCustomOpenRCT2DataPath = dataPath;
        gCustomRCT2DataPath = argv[5];
        DirBaseValues paths{};
        paths[static_cast<size_t>(DirBase::openrct2)] = dataPath;
        paths[static_cast<size_t>(DirBase::rct2)] = argv[5];
        for (const auto base : { DirBase::user, DirBase::config, DirBase::cache })
            paths[static_cast<size_t>(base)] = userPath;

        auto context = CreateContext(
            CreatePlatformEnvironment(paths), Audio::CreateDummyAudioContext(), Ui::CreateDummyUiContext());
        if (!Config::SetDefaults() || !context->Initialise())
        {
            std::fprintf(stderr, "Could not initialise.\n");
            return 1;
        }
        const char* profFile = std::getenv("BENCH_PROF");
        const bool profLoad = envInt("BENCH_PROF_LOAD", 0) != 0;
#if defined(__linux__)
        if (profFile != nullptr)
            startSampler();
        gSampling = profFile != nullptr && profLoad;
#endif
        const auto loadStart = std::chrono::steady_clock::now();
        const bool loaded = context->LoadParkFromFile(argv[1]);
#if defined(__linux__)
        gSampling = false;
#endif
        if (!loaded)
        {
            std::fprintf(stderr, "Could not load the park.\n");
            return 1;
        }
        std::fprintf(
            stderr, "loaded in %.0f ms\n",
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - loadStart).count());
        if (const char* list = std::getenv("BENCH_OBJECTS"))
            listObjects(list);
        ScenarioRandSeed(0x1234567F, 0x789FABCD); // a scenario seeds itself from the clock

        Config::Get().general.multiThreading = false;
        gGamePaused = 0;
        auto& state = getGameState();
        const int width = envInt("BENCH_W", 640), height = envInt("BENCH_H", 256);
        const int ticksPerFrame = envInt("BENCH_TICKS", 1), scroll = envInt("BENCH_SCROLL", 0);
        const bool hashes = envInt("BENCH_HASH", 0) != 0;
        int dumpFrame = -1;
        std::string dumpFile;
        if (const char* d = std::getenv("BENCH_DUMP"))
        {
            dumpFrame = std::atoi(d);
            if (const char* c = std::strchr(d, ':'))
                dumpFile = c + 1;
        }

        context->InitialiseDrawingEngine();
        auto* engine = context->GetDrawingEngine();
        engine->Resize(width, height);

        auto owned = std::make_unique<BenchWindow>();
        auto* window = owned.get();
        window->classification = WindowClass::mainWindow;
        window->windowPos = { 0, 0 };
        window->width = width;
        window->height = height;
        window->isVisible = true;
        gWindowList.push_back(std::move(owned));

        const int rotation = envInt("BENCH_ROT", 0);
        ViewportCreate(*window, { 0, 0 }, width, height, Focus(CoordsXYZ(1024, 1024, 0), ZoomLevel{ 0 }));
        auto* viewport = window->viewport;
        if (viewport == nullptr)
            return 1;
        viewport->rotation = static_cast<uint8_t>(rotation);
        viewport->zoom = ZoomLevel{ static_cast<int8_t>(envInt("BENCH_ZOOM", 0)) };
        viewport->isVisible = true;
        ScreenCoordsXY centre = state.savedView;
        if (std::getenv("BENCH_X") != nullptr || rotation != state.savedViewRotation)
        {
            CoordsXY pos = { envInt("BENCH_X", 64) * 32 + 16, envInt("BENCH_Y", 64) * 32 + 16 };
            if (envInt("BENCH_X", -1) < 0)
                pos = busiestSpot();
            centre = Translate3DTo2DWithZ(viewport->rotation, { pos, TileElementHeight(pos) });
        }
        viewport->viewPos = centre - ScreenCoordsXY{ viewport->ViewWidth() / 2, viewport->ViewHeight() / 2 };
        window->savedViewPos = viewport->viewPos;

        const int warmup = envInt("BENCH_WARMUP", 40);
        for (int i = 0; i < warmup; i++)
            gameStateUpdateLogic();

        const bool profTicks = envInt("BENCH_PROF_TICKS", 0) != 0;
#if defined(__linux__)
        const auto sample = [profFile, profLoad](bool on) { gSampling = profFile != nullptr && !profLoad && on; };
#else
        const auto sample = [](bool) {};
#endif

        using Clock = std::chrono::steady_clock;
        double tickMs = 0, drawMs = 0;
        uint32_t all = 2166136261u;
        const auto* rt = engine->getRT();
        const int frames = std::atoi(argv[2]);
        engine->Invalidate(0, 0, width, height);
        for (int f = 0; f <= frames; f++)
        {
            if (f > 0)
            {
                const auto t0 = Clock::now();
                bench_tick_begin();
                sample(profTicks);
                for (int i = 0; i < ticksPerFrame; i++)
                    gameStateUpdateLogic();
                sample(false);
                bench_tick_end();
                tickMs += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
                if (scroll != 0)
                {
                    viewport->viewPos.x += (f / 64) & 1 ? -scroll : scroll;
                    engine->Invalidate(0, 0, width, height);
                }
            }
            else
            {
                PaintRecomputeMaxTileHeight();
            }
            for (auto& v : gViewportPaintStat)
                v = f == 1 ? 0 : v;
            const auto t1 = Clock::now();
            if (f > 0)
            {
                bench_draw_begin();
                sample(!profTicks);
            }
            engine->BeginDraw();
            engine->PaintWindows();
            engine->EndDraw();
            if (f > 0)
            {
                sample(false);
                bench_draw_end();
                drawMs += std::chrono::duration<double, std::milli>(Clock::now() - t1).count();
            }
            uint32_t h = 2166136261u;
            if (hashes || f == dumpFrame)
            {
                const auto* bits = reinterpret_cast<const uint8_t*>(rt->bits);
                for (int y = 0; y < height; y++)
                    for (int x = 0; x < width; x++)
                        h = (h ^ bits[y * rt->LineStride() + x]) * 16777619u;
                if (hashes)
                    std::printf("frame %d %08x\n", f, h);
                all = (all ^ h) * 16777619u;
            }
            if (f == dumpFrame && !dumpFile.empty())
            {
                if (FILE* out = std::fopen(dumpFile.c_str(), "wb"))
                {
                    const auto* bits = reinterpret_cast<const uint8_t*>(rt->bits);
                    for (int y = 0; y < height; y++)
                        std::fwrite(bits + y * rt->LineStride(), 1, static_cast<size_t>(width), out);
                    for (int i = 0; i < 256; i++) // the palette follows the pixels
                    {
                        const uint8_t rgb[3] = { gPalette[i].red, gPalette[i].green, gPalette[i].blue };
                        std::fwrite(rgb, 1, 3, out);
                    }
                    std::fclose(out);
                }
            }
        }
        // Every guest, vehicle and so on, seen or not: a faster simulation must not change any of it.
        std::printf("entities %08x\n", entitiesFingerprint());
        std::printf(
            "%d frames, %u guests: tick %.3f ms, draw %.3f ms a frame; %u viewport paints, %u columns; pictures %08x\n", frames,
            state.park.numGuestsInPark, tickMs / frames, drawMs / frames, gViewportPaintStat[0], gViewportPaintStat[4], all);
const auto& cache = PaintTileCache::GetStats();
        std::printf(
            "tile cache: %u hits, %u culled, %u recorded, %u animated, %u flushes, %u mismatches, %u KB\n", cache.hits,
            cache.culled, cache.recorded, cache.animated, cache.flushes, cache.mismatches,
            static_cast<unsigned>(cache.bytes / 1024));
#if defined(__linux__)
        if (profFile != nullptr)
        {
            if (FILE* out = std::fopen(profFile, "w"))
            {
                for (size_t i = 0; i < gSampleCount; i++)
                    std::fprintf(out, "%zx\n", static_cast<size_t>(gSamples[i]));
                std::fclose(out);
            }
        }
#endif
        std::fflush(stdout);
        std::_Exit(0); // the engine and window outlive the context in this harness
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "Drawing benchmark failed: %s\n", error.what());
        return 1;
    }
}
