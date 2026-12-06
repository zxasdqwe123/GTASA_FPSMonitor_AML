#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>

#include <cstdint>
#include <cstdio>
#include <ctime>

MYMODCFG(net.gtasa.fpsmonitor, GTA SA FPS Monitor, 1.1, Custom)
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

// Render-surface width in the same pixel space CFont::PrintString uses.
// On the 2.10 arm64 build the font coordinates are plain screen pixels
// (verified on-device: PosX/PosY = 25 put the text ~25 px from the corner).
static int* g_pScreenWidth = nullptr;

// Configurable settings (saved to net.gtasa.fpsmonitor.ini)
static bool  g_Enabled       = true;
static bool  g_ShowFrameTime = true;
static bool  g_Background    = true;   // black box behind the text
static float g_PosX          = -1.0f;  // < 0 => horizontally centred
static float g_PosY          = 35.0f;
static float g_Scale         = 2.8f;
static int   g_RefreshMs     = 250;

static const int kConfigVersion = 2;
static const float kFallbackScreenWidth = 1280.0f; // half of a 2560 px surface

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

static int GetScreenWidth()
{
    if (g_pScreenWidth)
    {
        const int w = *g_pScreenWidth;
        if (w > 100 && w < 20000) return w;
    }
    return 0;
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

    const int screenW = GetScreenWidth();
    const bool centre = (g_PosX < 0.0f);
    const float posX = centre ? ((screenW > 0) ? screenW * 0.5f : kFallbackScreenWidth)
                              : g_PosX;

    if (FontSetBackground)         FontSetBackground(g_Background ? 1 : 0, 1);
    if (FontSetProportional)       FontSetProportional(1);
    if (FontSetStyle)              FontSetStyle(1);
    // 1 = left aligned, 2 = centred (classic SA font alignment enum)
    if (FontSetOrientation)        FontSetOrientation(centre ? 2 : 1);
    if (FontSetWrapx)              FontSetWrapx(screenW > 0 ? static_cast<float>(screenW) : 4000.0f);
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
    ConfigEntry* eBackground = cfg->Bind("Background",       true,  "Settings");
    ConfigEntry* ePosX       = cfg->Bind("PosX",             -1.0f, "Settings");
    ConfigEntry* ePosY       = cfg->Bind("PosY",             35.0f, "Settings");
    ConfigEntry* eScale      = cfg->Bind("Scale",            2.8f,  "Settings");
    ConfigEntry* eRefresh    = cfg->Bind("RefreshIntervalMs", 250,  "Settings");

    if (eVersion->GetInt() < kConfigVersion)
    {
        eScale->SetFloat(2.8f);
        ePosX->SetFloat(-1.0f);
        ePosY->SetFloat(35.0f);
        eBackground->SetBool(true);
        eVersion->SetInt(kConfigVersion);
        logger->Info("Config migrated to v%d (bigger font, centred, background box)", kConfigVersion);
    }

    g_Enabled       = eEnabled->GetBool();
    g_ShowFrameTime = eFrameTime->GetBool();
    g_Background    = eBackground->GetBool();
    g_PosX          = ePosX->GetFloat();
    g_PosY          = ePosY->GetFloat();
    g_Scale         = eScale->GetFloat();
    g_RefreshMs     = eRefresh->GetInt();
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

    // Optional: used only to centre the text; a fallback is used if absent.
    g_pScreenWidth = (int*)aml->GetSym(hGTASA, "_ZN8RsGlobal13maximumWidthE");
    logger->Info("Screen width source: %s", g_pScreenWidth ? "RsGlobal.maximumWidth" : "fallback 1280");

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
