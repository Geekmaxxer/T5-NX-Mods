// Pins engine and runtime symbols required by Atmosphere subsdk0..9 modules
// (AnimatedCamos-NSO, ZMSaver-NSO) so -Wl,--gc-sections cannot discard them
// from main's .dynsym table.
#include "nx_mod_hooks.h"
#include "nx_mod_interop.h"
#include "nx_mod_loader.h"
#include "nx_profile.h"
#include "nx_vfs.h"
#include <t5/t5_pluto.h>

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <pthread.h>
#include <cstdlib>
#include <unistd.h>

#include <d3d9.h>
#include <game_mp/g_utils_mp.h>

#ifdef KISAK_SP
#include <bgame/bg_pmove.h>
#include <cgame/cg_weapons.h>
#include <clientscript/cscr_checkpoint_identity.h>
#include <clientscript/cscr_main.h>
#include <clientscript/cscr_vm.h>
#include <game/g_scr_mover.h>
#include <game_mp/g_scr_main_mp.h>
#include <physics/phys_gjk_collision_detection.h>
#endif

struct itemDef_s;
struct menuDef_t;

extern "C" {
extern const char *nx_get_install_dir(void);
extern void nx_normalize_path(const char *in, char *out, size_t outSize);
extern bool NX_UiIsSettingsMenu(const menuDef_t *menu);
extern itemDef_s *NX_UiFindItem(menuDef_t *menu, const char *name, int *index);
extern itemDef_s *NX_UiFindItemByDvar(menuDef_t *menu, const char *dvar);
extern itemDef_s *NX_UiCloneItem(menuDef_t *menu, const itemDef_s *src, const char *name, float dy, bool isChoice);
extern void *NX_UiMenuAlloc(const menuDef_t *menu, size_t size);
extern void NX_UiFreeMenuAllocations(const menuDef_t *menu);
extern const char *NX_UiMenuTextReference(const void *label);
extern itemDef_s *NX_UiFindItemByText(menuDef_t *menu, const char *text);
extern void NX_UiMoveItem(itemDef_s *item, float dy);
extern itemDef_s *NX_UiMoveMenuFocus(int localClientNum, void *dc, menuDef_t *menu, int step);
extern bool NX_UiHandleTitleKey(int localClientNum, void *dc, menuDef_t *menu, int key, int down);
extern bool NX_UiItemHasActionCommand(const itemDef_s *item, const char *command);
extern bool _ZNSt19_Sp_make_shared_tag5_S_eqERKSt9type_info(const void *);
}

// Force-instantiate standard library stream/math/charconv helpers used by ZMSaver-NSO
// without executing them at runtime (called only when impossible volatile flag is true).
static volatile int s_nxPinNeverRun = 0;

static void nxPinStdlibForSubsdks()
{
    if (!s_nxPinNeverRun)
        return;
    std::istringstream iss("1 2.0");
    bool b = false;
    float f = 0.0f;
    unsigned u = 0;
    long l = 0;
    unsigned long ul = 0;
    int i = 0;
    iss >> b >> f >> u >> l >> ul >> i;
    (void)iss.get();
    (void)iss.peek();
    iss.unget();

    std::ostringstream oss;
    double d = 1.0;
    oss << b << d << l << ul << i;
    oss.put('x');

    std::ifstream ifs;
    char buf[4] = {};
    ifs.read(buf, sizeof(buf));

    const char *s = "1.5";
    float parsedF = 0.0f;
    (void)std::from_chars(s, s + 3, parsedF, std::chars_format::general);

    auto sp = std::make_shared<int>(1);
    (void)sp;

    (void)fsync(-1);
    (void)nextafterf(1.0f, 2.0f);
    (void)remainderf(3.0f, 2.0f);

    kisak_d3d9::IDirect3DSwapChain9 *sc = nullptr;
    kisak_d3d9::IDirect3DSurface9 *surf = nullptr;
    if (sc)
        sc->GetBackBuffer(0, kisak_d3d9::D3DBACKBUFFER_TYPE_MONO, &surf);

#ifdef KISAK_SP
    pmove_t *pm = nullptr;
    gjkcc_input_t *gi = nullptr;
    if (pm && gi)
        setup_gjkcc_input(pm, gi);
    float vec[3] = {};
    ScriptMover_Move(nullptr, vec, 0.0f, 0.0f, 0.0f);
    ScriptMover_Rotate(nullptr, vec, 0.0f, 0.0f, 0.0f);
    (void)G_HasEntitySlots_SP(1);
    (void)G_GetRandomSeed();
    G_SetPlayerLastStandVision_SP(nullptr, "", 0);
    (void)Scr_GetNextFunctionOffset(SCRIPTINSTANCE_SERVER, 0);
    (void)Scr_CountNotifyWaiters(SCRIPTINSTANCE_SERVER, 0, 0);
    (void)Scr_FindRootNotifyWaiter(SCRIPTINSTANCE_SERVER, 0, 0, 0, 0, 0, false, nullptr);
    (void)Scr_MatchesNotifyWaitFrame(SCRIPTINSTANCE_SERVER, 0, 0, 0, 0, 0, 0, 0);
    (void)Scr_ExecObjectThread(SCRIPTINSTANCE_SERVER, 0, 0, 0);
    CG_QueueZMSaverWeaponPhaseView_SP(0, 0, 0, 0);
    (void)Scr_ZMSaverSourceIdentity_SP(SCRIPTINSTANCE_SERVER);
#else
    (void)G_GetRandomSeed();
#endif
}

extern "C" __attribute__((used)) const void * const g_nxModExportPinTable[] = {
    reinterpret_cast<const void *>(&g_nxModHost),
    reinterpret_cast<const void *>(&NX_Mod_AcActive),
    reinterpret_cast<const void *>(&NX_Mod_ZmsActive),
    reinterpret_cast<const void *>(&NX_ModInterop_IsZMSaverAllowed),
    reinterpret_cast<const void *>(&NX_ModInterop_IsAnimatedCamosAllowed),
    reinterpret_cast<const void *>(&NX_ModInterop_GetAnimatedCamosReason),
    reinterpret_cast<const void *>(&T5_Pluto_HasActiveScripts),
    reinterpret_cast<const void *>(&NX_ModLoader_GetMainBuildId),
    reinterpret_cast<const void *>(&NX_ModLoader_FormatBuildId),
    reinterpret_cast<const void *>(&NX_GetPlayersDir),
    reinterpret_cast<const void *>(&NX_GetAccountProfileName),
    reinterpret_cast<const void *>(&NX_GetAccountSaveRoot),
    reinterpret_cast<const void *>(&NX_VfsHasRomfs),
    reinterpret_cast<const void *>(&NX_VfsHasAssets),
    reinterpret_cast<const void *>(&NX_VfsResolveReadPath),
    reinterpret_cast<const void *>(&NX_VfsFindInRomfsIndex),
    reinterpret_cast<const void *>(&nx_get_install_dir),
    reinterpret_cast<const void *>(&nx_normalize_path),
    reinterpret_cast<const void *>(&NX_UiIsSettingsMenu),
    reinterpret_cast<const void *>(&NX_UiFindItem),
    reinterpret_cast<const void *>(&NX_UiFindItemByDvar),
    reinterpret_cast<const void *>(&NX_UiCloneItem),
    reinterpret_cast<const void *>(&NX_UiMenuAlloc),
    reinterpret_cast<const void *>(&NX_UiFreeMenuAllocations),
    reinterpret_cast<const void *>(&NX_UiMenuTextReference),
    reinterpret_cast<const void *>(&NX_UiFindItemByText),
    reinterpret_cast<const void *>(&NX_UiMoveItem),
    reinterpret_cast<const void *>(&NX_UiMoveMenuFocus),
    reinterpret_cast<const void *>(&NX_UiHandleTitleKey),
    reinterpret_cast<const void *>(&NX_UiItemHasActionCommand),
    reinterpret_cast<const void *>(&puts),
    reinterpret_cast<const void *>(&abort),
    reinterpret_cast<const void *>(&pthread_once),
    reinterpret_cast<const void *>(static_cast<float (*)(float, float)>(&nextafterf)),
    reinterpret_cast<const void *>(static_cast<float (*)(float, float)>(&remainderf)),
    reinterpret_cast<const void *>(&_ZNSt19_Sp_make_shared_tag5_S_eqERKSt9type_info),
    reinterpret_cast<const void *>(&nxPinStdlibForSubsdks),
};

extern "C" size_t NX_ModExports_Keep(void)
{
    nxPinStdlibForSubsdks();
    return sizeof(g_nxModExportPinTable) / sizeof(g_nxModExportPinTable[0]);
}
