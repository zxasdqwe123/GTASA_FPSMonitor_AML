#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>

#include <cstdint>
#include <cstdio>
#include <ctime>

MYMODCFG(net.gtasa.fpsmonitor, GTA SA FPS Monitor, 1.0, Custom)
BEGIN_DEPLIST()
    ADD_DEPENDENCY_VER(net.rusjj.aml, 1.0.0.6)
END_DEPLIST()

// CRGBA must match libGTASA's (GTA SA 2.10 arm64) calling convention.
//
// Crash evidence (SetDropColor +4, fault 0xDC000000 == CRGBA(0,0,0,220) as a
// 32-bit word): the game dereferences the first argument register as a pointer.
// So CRGBA is "non-trivial for the purposes of calls" in the game's headers and
// is passed by *invisible reference* (pointer to a caller-allocated copy), per
// the Itanium C++ ABI. With a trivially-copyable struct we would pass the raw
// 4-byte value instead and the game would dereference the colour as an address.
//
// A user-provided copy constructor makes our type non-trivial for calls too, so
// clang emits the same "pass a pointer" sequence. Memory layout stays 4 bytes.
struct CRGBA
{
    uint8_t r, g, b, a;

    CRGBA() : r(255), g(255), b(255), a(255) {}
    CRGBA(uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha = 255)
        : r(red), g(green), b(blue), a(alpha) {}

    // Deliberately user-provided (not "= default"): this is what forces the
    // by-invisible-reference parameter ABI. Do not "simplify" it away.
    CRGBA(const CRGBA& o) : r(o.r), g(o.g), b(o.b), a(o.a) {}
};

static_assert(sizeof(CRGBA) == 4, "CRGBA must stay 4 bytes (r,g,b,a)");

// GTA:SA CFont function pointers
static void (*FontSetOrientation)(uint8_t) = nullptr;
static void (*FontSetColor)(CRGBA) = nullptr;
static void (*FontSetBackground)(uint8_t, uint8_t) = nullptr;
static void (*FontSetWrapx)(float) = nullptr;
static void (*FontSetStyle)(uint8_t) = nullptr;
static void (*FontSetScale1)(float) = nullptr;
static void (*FontSetScale2)(float, float) = nullptr;
static void (*FontSetEdge)(int8_t) = nullptr;
static void (*FontSetProportional)(uint8_t) = nullptr;
static void (*FontSetDropShadowPosition)(int8_t) = nullptr;
static void (*FontSetDropColor)(CRGBA) = nullptr;
static void (*FontPrintString)(float, float, uint16_t*) = nullptr;
static void (*AsciiToGxtChar)(const char*, uint16_t*) = nullptr;
static void (*RenderFontBuffer)() = nullptr;

// Configurable settings (saved to net.gtasa.fpsmonitor.ini)
static bool  g_Enabled       = true;
static bool  g_ShowFrameTime = true;
static float g_PosX          = 25.0f;
static float g_PosY          = 25.0f;
static float g_Scale         = 0.55f;
static int   g_RefreshMs     = 250;

// FPS measurement state
static double   g_LastSampleTime = 0.0;
static uint32_t g_FrameCount     = 0;
static float    g_CurrentFPS     = 0.0f;
static float    g_FrameTimeMs    = 0.0f;
static char     g_DisplayText[64] = "FPS: --";

static double GetMonotonicSeconds()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

static void UpdateFPS()
{
    const double now = GetMonotonicSeconds();
    if (g_LastSampleTime <= 0.0)
    {
        g_LastSampleTime = now;
        g_FrameCount = 0;
        return;
    }

    ++g_FrameCount;
    const double elapsed = now - g_LastSampleTime;
    const double intervalSec = (g_RefreshMs > 50 ? g_RefreshMs : 50) * 0.001;

    if (elapsed >= intervalSec)
    {
        g_CurrentFPS = static_cast<float>(g_FrameCount / elapsed);
        g_FrameTimeMs = (g_CurrentFPS > 0.01f) ? (1000.0f / g_CurrentFPS) : 0.0f;

        if (g_ShowFrameTime)
        {
            std::snprintf(g_DisplayText, sizeof(g_DisplayText),
                          "FPS: %.0f (%.1fms)", g_CurrentFPS, g_FrameTimeMs);
        }
        else
        {
            std::snprintf(g_DisplayText, sizeof(g_DisplayText),
                          "FPS: %.0f", g_CurrentFPS);
        }

        g_FrameCount = 0;
        g_LastSampleTime = now;
    }
}

static CRGBA GetFPSColor(float fps)
{
    if (fps >= 50.0f) return CRGBA(80, 255, 100, 255);  // Smooth: Green
    if (fps >= 30.0f) return CRGBA(255, 220, 60, 255);  // Playable: Yellow
    return CRGBA(255, 75, 75, 255);                     // Low: Red
}

static void DrawFPSOverlay()
{
    if (!g_Enabled || !FontPrintString || !AsciiToGxtChar || !RenderFontBuffer)
    {
        return;
    }

    uint16_t gxtText[64] = {0};
    AsciiToGxtChar(g_DisplayText, gxtText);

    if (FontSetBackground)         FontSetBackground(0, 0);
    if (FontSetProportional)       FontSetProportional(1);
    if (FontSetStyle)              FontSetStyle(1);
    if (FontSetOrientation)        FontSetOrientation(1); // Left align
    if (FontSetWrapx)              FontSetWrapx(1200.0f);
    if (FontSetEdge)               FontSetEdge(1);
    if (FontSetDropShadowPosition) FontSetDropShadowPosition(1);
    if (FontSetDropColor)          FontSetDropColor(CRGBA(0, 0, 0, 220));
    if (FontSetColor)              FontSetColor(GetFPSColor(g_CurrentFPS));

    if (FontSetScale1)             FontSetScale1(g_Scale);
    else if (FontSetScale2)        FontSetScale2(g_Scale, g_Scale * 1.4f);

    FontPrintString(g_PosX, g_PosY, gxtText);
    RenderFontBuffer();
}

DECL_HOOKv(CHud_Draw)
{
    CHud_Draw();
    UpdateFPS();
    DrawFPSOverlay();
}

// NOTE: must use ON_MOD_LOAD() (adds JNIEXPORT / default visibility).
// A plain `extern "C" void OnModLoad()` becomes hidden under -fvisibility=hidden,
// and AML resolves the entry point with dlsym(handle, "OnModLoad").
ON_MOD_LOAD()
{
    logger->SetTag("FPSMonitor");

    // Load or create INI configuration
    g_Enabled       = cfg->GetBool("Enabled", true, "Settings");
    g_ShowFrameTime = cfg->GetBool("ShowFrameTime", true, "Settings");
    g_PosX          = cfg->GetFloat("PosX", 25.0f, "Settings");
    g_PosY          = cfg->GetFloat("PosY", 25.0f, "Settings");
    g_Scale         = cfg->GetFloat("Scale", 0.55f, "Settings");
    g_RefreshMs     = cfg->GetInt("RefreshIntervalMs", 250, "Settings");
    cfg->Save();

    void* hGTASA = aml->GetLibHandle("libGTASA.so");
    if (!hGTASA)
    {
        logger->Error("Failed to get libGTASA.so handle!");
        return;
    }

    SET_TO(FontSetOrientation,        aml->GetSym(hGTASA, "_ZN5CFont14SetOrientationEh"));
    SET_TO(FontSetColor,              aml->GetSym(hGTASA, "_ZN5CFont8SetColorE5CRGBA"));
    SET_TO(FontSetBackground,         aml->GetSym(hGTASA, "_ZN5CFont13SetBackgroundEhh"));
    SET_TO(FontSetWrapx,              aml->GetSym(hGTASA, "_ZN5CFont8SetWrapxEf"));
    SET_TO(FontSetStyle,              aml->GetSym(hGTASA, "_ZN5CFont12SetFontStyleEh"));
    SET_TO(FontSetScale1,             aml->GetSym(hGTASA, "_ZN5CFont8SetScaleEf"));
    SET_TO(FontSetScale2,             aml->GetSym(hGTASA, "_ZN5CFont8SetScaleEff"));
    SET_TO(FontSetEdge,               aml->GetSym(hGTASA, "_ZN5CFont7SetEdgeEa"));
    SET_TO(FontSetProportional,       aml->GetSym(hGTASA, "_ZN5CFont15SetProportionalEh"));
    SET_TO(FontSetDropShadowPosition, aml->GetSym(hGTASA, "_ZN5CFont21SetDropShadowPositionEa"));
    SET_TO(FontSetDropColor,          aml->GetSym(hGTASA, "_ZN5CFont12SetDropColorE5CRGBA"));
    SET_TO(FontPrintString,           aml->GetSym(hGTASA, "_ZN5CFont11PrintStringEffPt"));
    SET_TO(AsciiToGxtChar,            aml->GetSym(hGTASA, "_Z14AsciiToGxtCharPKcPt"));
    SET_TO(RenderFontBuffer,          aml->GetSym(hGTASA, "_ZN5CFont16RenderFontBufferEv"));

    if (!FontPrintString || !AsciiToGxtChar || !RenderFontBuffer)
    {
        logger->Error("Required CFont symbols were not found in libGTASA.so!");
        return;
    }

    if (aml->GetSym(hGTASA, "_ZN4CHud4DrawEv"))
    {
        HOOKSYM(CHud_Draw, hGTASA, "_ZN4CHud4DrawEv");
        logger->Info("Hooked CHud::Draw successfully.");
    }
    else if (aml->GetSym(hGTASA, "_ZN4CHud13DrawAfterFadeEv"))
    {
        HOOKSYM(CHud_Draw, hGTASA, "_ZN4CHud13DrawAfterFadeEv");
        logger->Info("Hooked CHud::DrawAfterFade successfully.");
    }
    else
    {
        logger->Error("Failed to find CHud::Draw symbol!");
    }
}
