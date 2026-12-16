// AnimatedCamos-NSO (subsdk0) for OpenBLOPS-NX (SP & MP).
// Registers into main.nso's g_nxModHost via T5NxMod_Register().
// Respects per-account config profiles (players/<AccountName>/config*.cfg),
// 3-tier VFS (romfs:/ > assets:/ > sdmc:/), and strict Mod-Launcher interop.

#include <nx/nx_mod_hooks.h>
#include <nx/nx_mod_interop.h>
#include <nx/nx_vfs.h>

#include <cgame_mp/cg_local_mp.h>
#include <cgame_mp/cg_main_mp.h>
#include <database/db_registry.h>
#include <gfx_d3d/r_bsp.h>
#include <gfx_d3d/r_material.h>
#include <qcommon/threads.h>
#include <ui/ui_shared.h>
#include <ui/ui_utils.h>
#include <universal/com_files.h>
#include <universal/dvar.h>
#include <universal/q_shared.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

extern "C" {
extern bool NX_UiIsSettingsMenu(const menuDef_t *menu);
extern itemDef_s *NX_UiFindItem(menuDef_t *menu, const char *name, int *index);
extern itemDef_s *NX_UiFindItemByDvar(menuDef_t *menu, const char *dvar);
extern itemDef_s *NX_UiCloneItem(menuDef_t *menu, const itemDef_s *src, const char *name, float dy, bool isChoice);
extern void *NX_UiMenuAlloc(const menuDef_t *menu, size_t size);
extern void NX_UiMoveItem(itemDef_s *item, float dy);
}

namespace {

constexpr float kStockFov = 65.0f;

enum AcOption : unsigned
{
    AC_MASTER = 1u << 0,
    AC_TVS    = 1u << 1,
    AC_BOX    = 1u << 2,
    AC_GEORGE = 1u << 3,
    AC_TRAPS  = 1u << 4,
    AC_INSTALLED = 1u << 5,
};

struct AcSetting
{
    AcOption    option;
    const char *dvar;
    const char *label;
    const char *highlight;
};

constexpr AcSetting kAcSettings[] = {
    {AC_MASTER, "ac_visual_master", "Animated Textures (restart)", "ac_visual_master_hl"},
    {AC_TVS,    "ac_visual_tvs",    "Main Menu TVs (restart)",      "ac_visual_tvs_hl"},
    {AC_BOX,    "ac_visual_box",    "Mystery Box (restart)",        "ac_visual_box_hl"},
    {AC_GEORGE, "ac_visual_george", "George Romero (restart)",      "ac_visual_george_hl"},
    {AC_TRAPS,  "ac_visual_traps",  "Trap Switches (restart)",      "ac_visual_traps_hl"},
};

static std::atomic<unsigned> s_camoSettings{0};
static std::atomic<bool> s_zombiesIntermission{false};

static bool acHasSettings()
{
    return (s_camoSettings.load() & AC_INSTALLED) != 0;
}

static bool acEnabled(AcOption opt)
{
    if (!NX_ModInterop_IsAnimatedCamosAllowed())
        return false;
    return (s_camoSettings.load() & (AC_MASTER | opt)) == 0;
}

static void acOnRegisterDvars(void)
{
    std::printf("[animated-camos-subsdk] T5-NX-MOD/animated-camos/1 (subsdk0)\n");
    for (const auto &s : kAcSettings)
        _Dvar_RegisterBool(s.dvar, true, 1u, s.label);
}

static void acOnLoadSettings(void)
{
    char resolved[512];
    unsigned settings = 0;
    if (NX_VfsResolveReadPath("kbz/animatedcamos/settings-v1", resolved, sizeof(resolved)))
    {
        settings = AC_INSTALLED;
        for (const auto &s : kAcSettings)
        {
            if (!Dvar_GetBool(s.dvar))
                settings |= s.option;
        }
    }
    s_camoSettings.store(settings);
    std::printf("[animated-camos-subsdk] settings loaded: installed=%d flags=0x%x interop=%d\n",
                (settings & AC_INSTALLED) ? 1 : 0, settings,
                NX_ModInterop_IsAnimatedCamosAllowed() ? 1 : 0);
}

static void acOnModSessionChanged(void)
{
    acOnLoadSettings();
}

static bool acFovEnabled(void)
{
    return true;
}

static float acAdjustFirstPersonFov(const cg_s *cg, float scriptFov)
{
    if (!cg || !cg_thirdPerson || !cg_fov_default)
        return scriptFov;
    if (cg->renderingThirdPerson == TP_FOR_MODEL || cg_thirdPerson->current.integer)
        return scriptFov;
    return std::clamp(scriptFov * (cg_fov_default->current.value / kStockFov), 1.0f, 160.0f);
}

static bool acSkipZone(const char *zoneName)
{
    if (!zoneName)
        return false;
    if (std::strcmp(zoneName, "patch_ui") == 0)
        return !acEnabled(AC_TVS);
    if (!acEnabled(AC_MASTER))
        return std::strcmp(zoneName, "mod") == 0 || std::strcmp(zoneName, "mp_animatedcamos") == 0;
    return false;
}

static const char *acZoneProfile(const char *zoneName)
{
    if (!zoneName)
        return nullptr;
    static constexpr struct {
        const char *name;
        unsigned optionalProps;
    } kMaps[] = {
        {"zombie_coast_patch",          AC_GEORGE},
        {"zombie_cod5_asylum_patch",    AC_TRAPS},
        {"zombie_cod5_factory_patch",   AC_TRAPS},
        {"zombie_cod5_prototype_patch", 0},
        {"zombie_cod5_sumpf_patch",     AC_TRAPS},
        {"zombie_cosmodrome_patch",     AC_TRAPS},
        {"zombie_moon_patch",           0},
        {"zombie_pentagon_patch",       AC_TRAPS},
        {"zombie_temple_patch",         0},
        {"zombie_theater_patch",        AC_TRAPS},
    };
    const unsigned settings = s_camoSettings.load();
    if (!NX_ModInterop_IsAnimatedCamosAllowed())
    {
        for (const auto &m : kMaps)
            if (std::strcmp(zoneName, m.name) == 0)
                return "stock";
        return nullptr;
    }
    if ((settings & (AC_MASTER | AC_BOX | AC_GEORGE | AC_TRAPS)) == 0)
        return nullptr;
    for (const auto &m : kMaps)
    {
        if (std::strcmp(zoneName, m.name) != 0)
            continue;
        if (settings & AC_MASTER)
            return "stock";
        switch (settings & (m.optionalProps | AC_BOX))
        {
        case AC_BOX:             return "box";
        case AC_GEORGE:          return "george";
        case AC_TRAPS:           return "traps";
        case AC_BOX | AC_GEORGE: return "box+george";
        case AC_BOX | AC_TRAPS:  return "box+traps";
        default:                 return nullptr;
        }
    }
    return nullptr;
}

static bool acAllowSearchPath(const searchpath_s *search)
{
    if (!search || !search->iwd)
        return true;
    if (!I_stricmp(search->iwd->iwdBasename, "iw_animatedcamos"))
        return acEnabled(AC_MASTER);
    return true;
}

static Material *findTrapMaterial(const char *name)
{
    Sys_EnterCriticalSection(CRITSECT_DBHASH);
    const auto *entry = DB_FindXAssetEntry(ASSET_TYPE_MATERIAL, name);
    Material *material = entry && entry->entry.zoneIndex ? entry->entry.asset.header.material : nullptr;
    Sys_LeaveCriticalSection(CRITSECT_DBHASH);
    return material;
}

static void acOnWorldLoaded(const char *worldName, GfxWorldDpvsStatic *dpvs)
{
    if (!worldName || !dpvs || !dpvs->smodelDrawInsts)
        return;
    if (!I_stristr(worldName, "/zombie_") || !acEnabled(AC_TRAPS))
        return;

    const char *stockZapper = "mc/mtl_zombie_zapper";
    const char *stockSwitch = "mc/mat_zombie_trap_switch";
    Material *zapper = findTrapMaterial("mc/ac_prop_traps_mtl_zombie_zapper");
    Material *trapSwitch = findTrapMaterial("mc/ac_prop_traps_mat_zombie_trap_switch");
    for (unsigned i = 0; i < dpvs->smodelCount; ++i)
    {
        XModel *model = dpvs->smodelDrawInsts[i].model;
        if (!model || !model->name || !model->materialHandles)
            continue;

        Material *animated = nullptr;
        const char *stock = nullptr;
        if (!I_stricmp(model->name, "zombie_trap_switch"))
        {
            animated = trapSwitch;
            stock = stockSwitch;
        }
        else if (!I_stricmp(model->name, "zombie_sumpf_power_switch")
            || !I_stricmp(model->name, "zombie_zapper_wall_control")
            || !I_stricmp(model->name, "zombie_zapper_power_box")
            || !I_stricmp(model->name, "zombie_zapper_power_box_on"))
        {
            animated = zapper;
            stock = stockZapper;
        }
        if (!animated)
            continue;

        for (unsigned surface = 0; surface < model->numsurfs; ++surface)
        {
            Material *&mat = model->materialHandles[surface];
            if (mat && !I_stricmp(mat->info.name, stock))
                mat = animated;
        }
    }
}

static void acMarkZombiesIntermission(void) { s_zombiesIntermission.store(true); }
static bool acIsZombiesIntermission(void) { return s_zombiesIntermission.load(); }
static void acResetZombiesIntermission(void) { s_zombiesIntermission.store(false); }

static bool acIsHiddenHighlight(const itemDef_s *item, const char **outChoiceName)
{
    if (!item || !item->window.name || !outChoiceName)
        return false;
    if (!I_stricmp(item->window.name, "options_game_fov_hl"))
    {
        *outChoiceName = "options_game_fov";
        return true;
    }
    if (!I_stricmp(item->window.name, "options_game_fov_scale_hl"))
    {
        *outChoiceName = "options_game_fov_scale";
        return true;
    }
    for (const auto &row : kAcSettings)
    {
        if (!I_stricmp(item->window.name, row.highlight))
        {
            *outChoiceName = row.dvar;
            return true;
        }
    }
    return false;
}

static bool isAcVisualItem(const itemDef_s *item)
{
    if (!item || !item->window.name)
        return false;
    if (!I_stricmp(item->window.name, "ac_visual_row"))
        return true;
    for (const auto &s : kAcSettings)
    {
        if (!I_stricmp(item->window.name, s.dvar) || !I_stricmp(item->window.name, s.highlight))
            return true;
    }
    return false;
}

static void moveFovOptionsToGame(UiContext *dc, menuDef_t *menu)
{
    if (!dc || !menu || !menu->window.name)
        return;
    const bool isGraphics = !I_stricmp(menu->window.name, "options_graphics");
    const bool isGame = !I_stricmp(menu->window.name, "options_game");
    if (!isGraphics && !isGame)
        return;

    menuDef_t *graphics = isGraphics ? menu : Menus_FindByName(dc, "options_graphics");
    menuDef_t *game = isGame ? menu : Menus_FindByName(dc, "options_game");
    if (!graphics || !game)
        return;

    itemDef_s *source = NX_UiFindItemByDvar(graphics, "cg_fov_default");
    auto *originalEdit = source && source->type == 8 ? Item_GetEditFieldDef(source) : nullptr;
    if (!originalEdit)
        return;

    constexpr int kRowItems = 5;
    int slider = -1;
    for (int i = 0; i < graphics->itemCount; ++i)
    {
        if (graphics->items[i] == source) { slider = i; break; }
    }
    if (slider < kRowItems - 1)
        return;
    const rectDef_s &srcRow = source->window.rectClient;
    for (int i = slider - (kRowItems - 1); i < slider; ++i)
    {
        const itemDef_s *layer = graphics->items[i];
        const rectDef_s &bounds = layer->window.rectClient;
        if (layer->type > 1 || bounds.x != srcRow.x || bounds.y != srcRow.y
            || bounds.horzAlign != srcRow.horzAlign || bounds.vertAlign != srcRow.vertAlign)
            return;
    }

    if (!NX_UiFindItemByDvar(game, "cg_fov_default"))
    {
        itemDef_s *hud = NX_UiFindItemByDvar(game, "hud_enable");
        if (!hud || hud->type != 10)
            return;
        int hudLast = -1;
        for (int i = 0; i < game->itemCount; ++i)
        {
            if (game->items[i] == hud) { hudLast = i; break; }
        }
        if (hudLast < 0)
            return;

        const GenericEventHandler *hudLeave = nullptr;
        for (const GenericEventHandler *h = hud->onEvent; h; h = h->next)
        {
            if (h->name && !I_stricmp(h->name, "leavefocus"))
            {
                hudLeave = h;
                break;
            }
        }

        const rectDef_s &hudRow = hud->window.rectClient;
        const float dx = hudRow.x - srcRow.x;
        const float rowStep = hudRow.h + 2.0f;

        struct SliderSpec
        {
            const char *controlName;
            const char *highlightName;
            const char *rowName;
            const char *labelText; // nullptr => preserve source label (@PLATFORM_FOV_CAPS)
            const char *dvar;
            float       minVal;
            float       maxVal;
            float       defVal;
            float       rowOffset;
        };
        static constexpr SliderSpec kSliders[2] = {
            {"options_game_fov",       "options_game_fov_hl",       "options_game_fov_row",
             nullptr,     "cg_fov_default", 55.0f, 130.0f, 65.0f, 1.0f},
            {"options_game_fov_scale", "options_game_fov_scale_hl", "options_game_fov_scale_row",
             "FOV Scale", "cg_fovScale",     0.8f,   2.0f,  1.0f, 2.0f},
        };

        itemDef_s *added[2 * kRowItems] = {};
        int outIdx = 0;
        for (const auto &spec : kSliders)
        {
            const float dy = (hudRow.y + spec.rowOffset * rowStep) - srcRow.y;
            for (int i = 0; i < kRowItems; ++i)
            {
                const itemDef_s *entry = graphics->items[slider - (kRowItems - 1) + i];
                const bool control = entry == source;
                const bool highlight = !control && entry->visibleExp.numRpn != source->visibleExp.numRpn;
                const char *name = control ? spec.controlName
                    : highlight ? spec.highlightName : spec.rowName;
                itemDef_s *copy = NX_UiCloneItem(game, entry, name, dy, control);
                if (!copy)
                    return;

                if (dx != 0.0f)
                {
                    copy->window.rect.x += dx;
                    copy->window.rectClient.x += dx;
                    if (Item_IsTextDefType(copy) && copy->typeData.textDef)
                        copy->typeData.textDef->textRect[0].x += dx;
                }
                copy->window.rect.horzAlign = hudRow.horzAlign;
                copy->window.rect.vertAlign = hudRow.vertAlign;
                copy->window.rectClient.horzAlign = hudRow.horzAlign;
                copy->window.rectClient.vertAlign = hudRow.vertAlign;

                copy->visibleExp = {};
                copy->showBits = 0;
                copy->hideBits = ~0ULL;
                copy->dvarFlags = 0;
                copy->dvarTest = nullptr;
                copy->enableDvar = nullptr;

                if (Item_IsTextDefType(copy) && copy->typeData.textDef)
                {
                    copy->typeData.textDef->textExpData = nullptr;
                    if (control)
                        copy->typeData.textDef->text = nullptr;
                    else if (spec.labelText)
                        copy->typeData.textDef->text = spec.labelText;
                    else
                        copy->typeData.textDef->text = (entry->typeData.textDef && entry->typeData.textDef->text)
                            ? entry->typeData.textDef->text : "@PLATFORM_FOV_CAPS";
                }

                if (control)
                {
                    auto *focus = static_cast<focusItemDef_s *>(NX_UiMenuAlloc(game, sizeof(focusItemDef_s)));
                    auto *edit = static_cast<editFieldDef_s *>(NX_UiMenuAlloc(game, sizeof(editFieldDef_s)));
                    if (!focus || !edit)
                        return;
                    *edit = *originalEdit;
                    edit->minVal = spec.minVal;
                    edit->maxVal = spec.maxVal;
                    edit->defVal = spec.defVal;
                    edit->range = edit->maxVal - edit->minVal;
                    focus->focusTypeData.editField = edit;
                    copy->typeData.textDef->textTypeData.focusItemDef = focus;
                    copy->dvar = spec.dvar;

                    if (hudLeave)
                    {
                        auto *leave = static_cast<GenericEventHandler *>(
                            NX_UiMenuAlloc(game, sizeof(GenericEventHandler)));
                        if (leave)
                        {
                            *leave = *hudLeave;
                            leave->next = nullptr;
                            copy->onEvent = leave;
                        }
                    }
                }
                added[outIdx++] = copy;
            }
        }

        const int newGameCount = game->itemCount + outIdx;
        auto **gameItems = static_cast<itemDef_s **>(
            NX_UiMenuAlloc(game, static_cast<size_t>(newGameCount) * sizeof(itemDef_s *)));
        if (!gameItems)
            return;

        if (NX_UiFindItemByDvar(game, kAcSettings[0].dvar))
        {
            for (int i = 0; i < game->itemCount; ++i)
            {
                if (isAcVisualItem(game->items[i]))
                    NX_UiMoveItem(game->items[i], 2.0f * rowStep);
            }
        }

        std::memcpy(gameItems, game->items, static_cast<size_t>(hudLast + 1) * sizeof(*gameItems));
        std::memcpy(gameItems + hudLast + 1, added, static_cast<size_t>(outIdx) * sizeof(*gameItems));
        std::memcpy(gameItems + hudLast + 1 + outIdx, game->items + hudLast + 1,
                    static_cast<size_t>(game->itemCount - (hudLast + 1)) * sizeof(*gameItems));
        game->items = gameItems;
        game->itemCount = newGameCount;
    }

    if (NX_UiFindItemByDvar(game, "cg_fov_default"))
    {
        const int firstRemove = slider - (kRowItems - 1);
        const int reducedCount = graphics->itemCount - kRowItems;
        auto **reduced = static_cast<itemDef_s **>(
            NX_UiMenuAlloc(graphics, static_cast<size_t>(reducedCount) * sizeof(itemDef_s *)));
        if (!reduced)
            return;
        if (firstRemove > 0)
            std::memcpy(reduced, graphics->items, static_cast<size_t>(firstRemove) * sizeof(*reduced));
        const int tailCount = graphics->itemCount - (slider + 1);
        if (tailCount > 0)
            std::memcpy(reduced + firstRemove, graphics->items + slider + 1,
                        static_cast<size_t>(tailCount) * sizeof(*reduced));
        graphics->items = reduced;
        graphics->itemCount = reducedCount;
    }
}

static multiDef_s s_onOffChoices = [] {
    multiDef_s choices{};
    choices.dvarList[0] = "Off";
    choices.dvarList[1] = "On";
    choices.dvarValue[1] = 1.0f;
    choices.count = 2;
    return choices;
}();

static void addCamoOptions(menuDef_t *menu)
{
    if (I_stricmp(menu->window.name, "options_game") || !acHasSettings()
        || !NX_ModInterop_IsAnimatedCamosAllowed()
        || NX_UiFindItemByDvar(menu, kAcSettings[0].dvar))
        return;

    itemDef_s *hud = NX_UiFindItemByDvar(menu, "hud_enable");
    if (!hud || hud->type != 10)
        return;
    constexpr int kRowItems = 5;
    int hudLast = -1;
    for (int i = 0; i < menu->itemCount; ++i)
    {
        if (menu->items[i] == hud) { hudLast = i; break; }
    }
    if (hudLast < kRowItems - 1)
        return;

    const rectDef_s &row = hud->window.rectClient;
    for (int i = hudLast - kRowItems + 1; i < hudLast; ++i)
    {
        const itemDef_s *layer = menu->items[i];
        const rectDef_s &rect = layer->window.rectClient;
        if (layer->type > 1 || rect.x != row.x || rect.y != row.y
            || rect.horzAlign != row.horzAlign || rect.vertAlign != row.vertAlign)
            return;
    }

    itemDef_s *anchor = NX_UiFindItemByDvar(menu, "cg_fovScale");
    if (!anchor)
        anchor = NX_UiFindItemByDvar(menu, "cg_fov_default");
    if (!anchor)
        anchor = hud;

    int anchorLast = -1;
    for (int i = 0; i < menu->itemCount; ++i)
    {
        if (menu->items[i] == anchor) { anchorLast = i; break; }
    }
    if (anchorLast < 0)
        return;

    const float anchorY = anchor->window.rectClient.y;
    const float rowStep = row.h + 2.0f;
    itemDef_s *added[5 * kRowItems];
    int count = 0;
    for (const auto &setting : kAcSettings)
    {
        const float targetY = anchorY + static_cast<float>(count / kRowItems + 1) * rowStep;
        const float dy = targetY - row.y;
        for (int i = hudLast - kRowItems + 1; i <= hudLast; ++i)
        {
            const itemDef_s *src = menu->items[i];
            const bool control = src == hud;
            const bool highlight = !control && src->visibleExp.numRpn != hud->visibleExp.numRpn;
            itemDef_s *item = NX_UiCloneItem(menu, src,
                control ? setting.dvar : highlight ? setting.highlight : "ac_visual_row", dy, control);
            if (!item)
                return;
            item->visibleExp = {};
            item->showBits = 0;
            item->hideBits = ~0ULL;
            item->dvarFlags = 0;
            item->dvarTest = nullptr;
            item->enableDvar = nullptr;
            if (textDef_s *text = Item_GetTextDef(item))
            {
                text->textExpData = nullptr;
                text->text = control ? nullptr : setting.label;
                if (control)
                {
                    auto *focus = static_cast<focusItemDef_s *>(NX_UiMenuAlloc(menu, sizeof(focusItemDef_s)));
                    if (!focus)
                        return;
                    focus->focusTypeData.multi = &s_onOffChoices;
                    text->textTypeData.focusItemDef = focus;
                    item->dvar = setting.dvar;
                }
            }
            added[count++] = item;
        }
    }
    const int newCount = menu->itemCount + count;
    auto **items = static_cast<itemDef_s **>(NX_UiMenuAlloc(menu, static_cast<size_t>(newCount) * sizeof(itemDef_s *)));
    if (!items)
        return;
    std::memcpy(items, menu->items, static_cast<size_t>(anchorLast + 1) * sizeof(*items));
    std::memcpy(items + anchorLast + 1, added, static_cast<size_t>(count) * sizeof(*items));
    std::memcpy(items + anchorLast + 1 + count, menu->items + anchorLast + 1,
                static_cast<size_t>(menu->itemCount - (anchorLast + 1)) * sizeof(*items));
    menu->items = items;
    menu->itemCount = newCount;
}

static void acPrepareSettingsMenu(UiContext *dc, menuDef_t *menu)
{
    if (!menu)
        return;
    moveFovOptionsToGame(dc, menu);
    addCamoOptions(menu);
}

} // namespace

extern "C" bool T5NxMod_Register(T5NxModHost *host)
{
    if (!host || host->abiVersion != T5_NX_MOD_ABI_VERSION)
        return false;

    host->ac.registered = true;
    host->ac.onRegisterDvars = acOnRegisterDvars;
    host->ac.onLoadSettings = acOnLoadSettings;
    host->ac.onModSessionChanged = acOnModSessionChanged;
    host->ac.fovEnabled = acFovEnabled;
    host->ac.adjustFirstPersonFov = acAdjustFirstPersonFov;
    host->ac.skipZone = acSkipZone;
    host->ac.zoneProfile = acZoneProfile;
    host->ac.allowSearchPath = acAllowSearchPath;
    host->ac.onWorldLoaded = acOnWorldLoaded;
    host->ac.markZombiesIntermission = acMarkZombiesIntermission;
    host->ac.isZombiesIntermission = acIsZombiesIntermission;
    host->ac.resetZombiesIntermission = acResetZombiesIntermission;
    host->ac.isHiddenHighlight = acIsHiddenHighlight;
    host->ac.prepareSettingsMenu = acPrepareSettingsMenu;
    return true;
}
