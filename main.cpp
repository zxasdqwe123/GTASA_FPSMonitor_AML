#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>

#include <cstdint>
#include <cstdio>
#include <ctime>

MYMODCFG(net.gtasa.fpsmonitor, GTA SA FPS Monitor, 1.2, Custom)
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

// NOTE on coordinates: CFont::PrintString uses plain screen pixels on this
// build, but RsGlobal.maximumWidth reports the (lower) 3D render width, e.g.
// 2034 on a 2560 px screen. Using it for centring put the text left of centre,
// so the HUD width is a config value instead.
// Configurable settings (saved to net.gtasa.fpsmonitor.ini)
static bool  g_Enabled       = true;
static bool  g_ShowFrameTime = true;
static bool  g_Background    = false;  // CFont's box spans the whole wrap width
static float g_PosX          = -1.0f;  // < 0 => horizontally centred
static float g_PosY          = 35.0f;
static float g_Scale         = 2.8f;
static int   g_RefreshMs     = 250;
static float g_ScreenWidth   = 2560.0f; // HUD pixel width used for centring

static const int kConfigVersion = 3;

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

    const float screenW = (g_ScreenWidth > 100.0f) ? g_ScreenWidth : 2560.0f;
    const bool centre = (g_PosX < 0.0f);
    const float posX = centre ? (screenW * 0.5f) : g_PosX;

    // CFont's background box is stretched to the wrap width, i.e. it becomes a
    // full-width grey bar rather than a tight label box - off by default.
    if (FontSetBackground)         FontSetBackground(g_Background ? 1 : 0, 1);
    if (FontSetProportional)       FontSetProportional(1);
    if (FontSetStyle)              FontSetStyle(1);
    // 1 = left aligned, 2 = centred (classic SA font alignment enum)
    if (FontSetOrientation)        FontSetOrientation(centre ? 2 : 1);
    if (FontSetWrapx)              FontSetWrapx(screenW);
    if (FontSetEdge)               FontSetEdge(1);
    if (FontSetDropShadowPosition) FontSetDropShadowPosition(1);
    if (FontSetDropColor)          FontSetDropColor(CRGBA(0, 0, 0, 220));
    if (FontSetColor)              FontSetColor(GetFPSColor(g_CurrentFPS));

    if (FontSetScale1)             FontSetScale1(g_Scale);
    else if (FontSetScale2)        FontSetScale2(g_Scale, g_Scale * 1.4f);

    FontPrintString(posX, g_PosY, gxtText);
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

    // ---- configuration -------------------------------------------------
    // v1 shipped Scale=0.55 at PosX/PosY=25, which is ~8 px tall on a modern
    // high-DPI screen (font coordinates are pixels on this build) and sits on
    // top of the radar. Migrate existing installs once to the readable layout.
    ConfigEntry* eVersion    = cfg->Bind("ConfigVersion",    0,     "Meta");
    ConfigEntry* eEnabled    = cfg->Bind("Enabled",          true,  "Settings");
    ConfigEntry* eFrameTime  = cfg->Bind("ShowFrameTime",    true,  "Settings");
    ConfigEntry* eBackground = cfg->Bind("Background",       false, "Settings");
    ConfigEntry* ePosX       = cfg->Bind("PosX",             -1.0f, "Settings");
    ConfigEntry* ePosY       = cfg->Bind("PosY",             35.0f, "Settings");
    ConfigEntry* eScale      = cfg->Bind("Scale",            2.8f,  "Settings");
    ConfigEntry* eRefresh    = cfg->Bind("RefreshIntervalMs", 250,  "Settings");
    ConfigEntry* eScreenW    = cfg->Bind("ScreenWidth",      2560.0f, "Settings");

    const int ver = eVersion->GetInt();
    if (ver < 2)
    {
        // v1: Scale=0.55 / PosX=PosY=25 => ~8 px tall text on top of the radar.
        eScale->SetFloat(2.8f);
        ePosX->SetFloat(-1.0f);
        ePosY->SetFloat(35.0f);
    }
    if (ver < 3)
    {
        // v2: background box turned into a full-width grey bar, and centring used
        // the 3D render width instead of the HUD width.
        eBackground->SetBool(false);
        eScreenW->SetFloat(2560.0f);
    }
    if (ver < kConfigVersion)
    {
        eVersion->SetInt(kConfigVersion);
        logger->Info("Config migrated to v%d (no background bar, HUD-width centring)", kConfigVersion);
    }

    g_Enabled       = eEnabled->GetBool();
    g_ShowFrameTime = eFrameTime->GetBool();
    g_Background    = eBackground->GetBool();
    g_PosX          = ePosX->GetFloat();
    g_PosY          = ePosY->GetFloat();
    g_Scale         = eScale->GetFloat();
    g_RefreshMs     = eRefresh->GetInt();
    g_ScreenWidth   = eScreenW->GetFloat();
    if (g_RefreshMs < 50) g_RefreshMs = 50;
    if (g_Scale <= 0.0f) g_Scale = 2.8f;
    cfg->Save();

    // ---- game symbols --------------------------------------------------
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

    logger->Info("Overlay: scale=%.2f posX=%.0f posY=%.0f hudWidth=%.0f bg=%d",
                 g_Scale, g_PosX, g_PosY, g_ScreenWidth, g_Background ? 1 : 0);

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
