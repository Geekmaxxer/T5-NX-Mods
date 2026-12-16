#pragma once

#include <cstddef>
#include <cstdint>

struct cg_s;
struct centity_s;
struct DObj;
struct gentity_s;
struct GfxImage;
struct GfxWorldDpvsStatic;
struct GfxViewInfo;
struct itemDef_s;
struct menuDef_t;
struct searchpath_s;
struct UiContext;
struct XAnimTree_s;

// ABI version for Atmosphere subsdk0..9 engine mods (AnimatedCamos-NSO, ZMSaver-NSO).
inline constexpr uint32_t T5_NX_MOD_ABI_VERSION = 1u;

enum T5NxTargetMode : uint32_t
{
    T5_NX_TARGET_SP = 1u,
    T5_NX_TARGET_MP = 2u,
};

// Descriptor embedded in every subsdk NSO immediately after MOD0 header.
struct T5NxModHeader
{
    char     magic[8];          // "T5NXMOD1"
    uint32_t abiVersion;        // T5_NX_MOD_ABI_VERSION
    uint32_t targetMode;        // T5_NX_TARGET_SP or T5_NX_TARGET_MP
    uint8_t  targetBuildId[20]; // Exact 20-byte SHA-1 .note.gnu.build-id of target main NSO
    char     modName[32];       // e.g. "animated-camos" or "zmsaver"
    uint64_t dynamicOffset;     // offset of .dynamic from subsdk base
    uint64_t initArrayStart;    // offset of .init_array start from subsdk base
    uint64_t initArrayEnd;      // offset of .init_array end from subsdk base
    uint64_t registerFnOffset;  // offset of T5NxMod_Register(T5NxModHost*) from subsdk base
};

// Hook table for Animated Camos (subsdk0, SP & MP).
struct T5NxAnimatedCamosHooks
{
    bool registered;

    // Lifecycle & config
    void (*onRegisterDvars)(void);
    void (*onLoadSettings)(void);
    void (*onModSessionChanged)(void);

    // FOV & FOV Scale
    bool  (*fovEnabled)(void);
    float (*adjustFirstPersonFov)(const cg_s *cg, float scriptFov);

    // Zone / IWD / World
    bool        (*skipZone)(const char *zoneName);
    const char *(*zoneProfile)(const char *zoneName);
    bool        (*allowSearchPath)(const searchpath_s *search);
    void        (*onWorldLoaded)(const char *worldName, GfxWorldDpvsStatic *dpvs);

    // Zombies intermission lock (SP)
    void (*markZombiesIntermission)(void);
    bool (*isZombiesIntermission)(void);
    void (*resetZombiesIntermission)(void);

    // UI (Options > Game FOV / FOV Scale + 5 texture toggles; removes Graphics FOV)
    bool (*isHiddenHighlight)(const itemDef_s *item, const char **outChoiceName);
    void (*prepareSettingsMenu)(UiContext *dc, menuDef_t *menu);
};

// Hook table for ZMSaver (subsdk1, SP only).
struct T5NxZMSaverHooks
{
    bool registered;

    // Lifecycle & per-frame
    void (*onRegister)(void);
    void (*onInitGame)(void);
    void (*onShutdown)(void);
    void (*onFrame)(bool paused);
    bool (*onAcceptanceStartup)(void);
    void (*onBeforeHostQuit)(void);

    // Script / VM hooks
    void (*cacheScriptFields)(void);
    void (*cacheRadioFields)(void);
    void (*tickRadio)(void);
    void (*updateSumpfPeter)(void);
    char *(*adjustScriptSource)(int inst, const char *filename, char *source, int *length);
    void (*onServerCommand)(int localClientNum, const char *cmd);
    void (*observeClientScriptWait)(unsigned thread, const char *resume, unsigned wakeTime);
    int  (*adjustServerScriptWait)(unsigned localId, const char *resume, int ticks);
    void (*observeServerScriptWait)(unsigned thread, unsigned leaf, const char *resume, unsigned wakeTime, int originalTicks);
    void (*notifyRoundStart)(void);
    void (*notifyRoundEnd)(void);
    void (*notifyBeforeFirstWave)(void);
    void (*notifyWorldChanged)(void);
    void (*observeNotify)(unsigned owner, unsigned event);
    bool (*observePlaySound)(const gentity_s *entity, unsigned alias, unsigned event);
    bool (*waterfallHoldsTrigger)(unsigned owner);
    bool (*holdSpawnSignal)(void);
    bool (*skipRoundOpeningThread)(const char *caller, const char *target, unsigned receiver, int parameters);
    bool (*needsActorActionScripts)(void);
    bool (*needsKinoTeleportScript)(void);
    bool (*needsFiveThiefScript)(void);

    // Entity / Actor / Player hooks
    bool (*suppressClientFlag)(const gentity_s *entity, int flag);
    void (*observeFadingBlur)(int client, int durationMs, float radius);
    int  (*nachtBarrelHazardDuration)(int durationMs, const float *origin3);
    bool (*suppressPlayerDamage)(const gentity_s *target);
    bool (*holdsPlayerControls)(void);
    bool (*hidesFlytrapFloaters)(void);
    void (*observeHiddenFlytrapFloater)(void);
    bool (*hideFlytrapFloater)(const centity_s *entity, bool clientOnly);
    void (*actorAllocated)(gentity_s *actor, const gentity_s *spawner);
    bool (*holdsActor)(const gentity_s *actor);
    bool (*freezesClientEntity)(int entNum);
    void (*ensureClientActorPosed)(int entNum, DObj *obj);
    bool (*startingActorPain)(gentity_s *actor);
    void (*onActorGait)(gentity_s *actor, XAnimTree_s *tree, unsigned index, unsigned notifyName);

    // Audio / Screen / HUD / Thumbnail hooks
    bool (*isRestoringScreen)(void);
    bool (*isAudioMuted)(void);
    bool (*countdownState)(int *remainingMs, float *alpha);
    bool (*autoSaveIndicator)(unsigned *elapsedMs);
    bool (*getRestoreNotice)(bool banner, char *out, size_t outSize);
    void (*onDrawHud)(int localClientNum);
    bool (*thumbnailPending)(void);
    bool (*auditShotPending)(void);
    bool (*isThumbnailImage)(const GfxImage *img);
    void (*onReleaseGraphics)(void);
    void (*captureThumbnail)(void *sceneSurface, const void *viewport);
    void (*captureAuditShot)(void);
    void (*onCaptureThumbnailPostFx)(const GfxViewInfo *viewInfo);
    void (*onSwapBuffers)(void);
    bool (*acceptFastIntro)(void);

    // UI hooks (Pause menu Save/Load, Map select resume prompt, Options > ZMSaver, Saved Games)
    bool (*uiIsHiddenHighlight)(const itemDef_s *item, const char **outChoiceName);
    bool (*uiIsCustomSettingsPage)(const menuDef_t *menu);
    bool (*uiIsCustomSettingsRow)(const itemDef_s *item);
    bool (*uiIsSyntheticCategory)(const itemDef_s *item);
    void (*uiPrepareSettingsMenu)(UiContext *dc, menuDef_t *menu);
    void (*uiPreparePauseMenu)(UiContext *dc, menuDef_t *menu);
    bool (*uiHandleKey)(int localClientNum, UiContext *dc, menuDef_t *menu, int key, int down);
    bool (*uiHandleAction)(int localClientNum, UiContext *dc, const char *action);
    bool (*uiRunEventScript)(int localClientNum, UiContext *dc, itemDef_s *item, const char *eventName);
    void (*uiBeforeMenuPaint)(menuDef_t *menu);
    void (*uiAfterMenuPaint)(UiContext *dc, menuDef_t *menu);
    bool (*uiPaintItemBg)(UiContext *dc, itemDef_s *item);
    void (*uiStyleItemText)(UiContext *dc, itemDef_s *item, bool *fitText, float *extraPad,
                            float color[4], int *textStyle, bool *drawArrows, bool *mapSwitcherArrows);
    void (*uiPaintOverlay)(int localClientNum, UiContext *dc);
    bool (*uiDrawOwnerDraw)(int localClientNum, UiContext *dc, itemDef_s *item);
    bool (*uiOnSoloMapSelect)(int localClientNum, UiContext *dc, const char *mapName);
    void (*uiOnCloseMenus)(void);
    void (*uiTick)(int localClientNum, UiContext *dc);
};

struct T5NxModHost
{
    uint32_t abiVersion;
    uint32_t targetMode;
    uint8_t  mainBuildId[20];
    T5NxAnimatedCamosHooks ac;
    T5NxZMSaverHooks       zms;
};

#ifdef __cplusplus
extern "C" {
#endif

// Global hook host exported from main NSO for subsdk registration.
extern T5NxModHost g_nxModHost;

// Host-side convenience dispatchers (automatically enforce NX_ModInterop rules!).
bool NX_Mod_AcActive(void);
bool NX_Mod_ZmsActive(void);

void NX_Mod_OnRegisterDvars(void);
void NX_Mod_OnLoadSettings(void);
void NX_Mod_OnModSessionChanged(void);

// Animated Camos host dispatchers
bool        NX_Mod_AcSkipZone(const char *zoneName);
const char *NX_Mod_AcZoneProfile(const char *zoneName);
bool        NX_Mod_AcAllowSearchPath(const searchpath_s *search);
void        NX_Mod_AcOnWorldLoaded(const char *worldName, GfxWorldDpvsStatic *dpvs);
bool        NX_Mod_AcFovEnabled(void);
float       NX_Mod_AcAdjustFirstPersonFov(const cg_s *cg, float scriptFov);
void        NX_Mod_AcMarkZombiesIntermission(void);
bool        NX_Mod_AcIsZombiesIntermission(void);
void        NX_Mod_AcResetZombiesIntermission(void);

// UI combined dispatchers (safe with 0, 1, or both subsdks loaded simultaneously)
bool NX_Mod_UiIsHiddenHighlight(const itemDef_s *item, const char **outChoiceName);
bool NX_Mod_UiIsCustomSettingsPage(const menuDef_t *menu);
bool NX_Mod_UiIsCustomSettingsRow(const itemDef_s *item);
bool NX_Mod_UiIsSyntheticCategory(const itemDef_s *item);
void NX_Mod_UiPrepareSettingsMenu(UiContext *dc, menuDef_t *menu);
void NX_Mod_UiPreparePauseMenu(UiContext *dc, menuDef_t *menu);
bool NX_Mod_UiHandleKey(int localClientNum, UiContext *dc, menuDef_t *menu, int key, int down);
bool NX_Mod_UiHandleAction(int localClientNum, UiContext *dc, const char *action);
bool NX_Mod_UiRunEventScript(int localClientNum, UiContext *dc, itemDef_s *item, const char *eventName);
void NX_Mod_UiBeforeMenuPaint(menuDef_t *menu);
void NX_Mod_UiAfterMenuPaint(UiContext *dc, menuDef_t *menu);
bool NX_Mod_UiPaintItemBg(UiContext *dc, itemDef_s *item);
void NX_Mod_UiStyleItemText(UiContext *dc, itemDef_s *item, bool *fitText, float *extraPad,
                            float color[4], int *textStyle, bool *drawArrows, bool *mapSwitcherArrows);
void NX_Mod_UiPaintOverlay(int localClientNum, UiContext *dc);
bool NX_Mod_UiDrawOwnerDraw(int localClientNum, UiContext *dc, itemDef_s *item);
bool NX_Mod_UiOnSoloMapSelect(int localClientNum, UiContext *dc, const char *mapName);
void NX_Mod_UiOnCloseMenus(void);
void NX_Mod_UiTick(int localClientNum, UiContext *dc);

#ifdef __cplusplus
}
#endif
