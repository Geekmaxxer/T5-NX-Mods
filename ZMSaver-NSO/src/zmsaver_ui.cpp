#include "zmsaver_ui.h"

#if defined(KISAK_NX) && defined(KISAK_SP)
#include "game_mp/g_zmsaver_sp.h"
#include "zmsaver_thumbnail.h"
#include <nx/nx_mod_interop.h>
#include <t5/t5_pluto.h>

#include <ui/ui_shared.h>
#include <ui/ui_shared_obj.h>
#include <ui/ui_localvars.h>
#include <ui/ui_utils.h>
#include <ui/ui_feeders.h>
#include <ui/keycodes.h>
#include <ui/ui_atoms.h>
#include <ui_mp/ui_main_mp.h>
#include <client_mp/client_mp.h>
#include <client_mp/cl_cgame_mp.h>
#include <client_mp/cl_scrn_mp.h>
#include <client_mp/cl_input_mp.h>
#include <client/cl_keys.h>
#include <client/cl_main.h>
#include <cgame_mp/cg_main_mp.h>
#include <gfx_d3d/r_material.h>
#include <gfx_d3d/r_rendercmds.h>
#include <qcommon/cmd.h>
#include <qcommon/common.h>
#include <qcommon/com_bsp.h>
#include <stringed/stringed_hooks.h>
#include <universal/com_shared.h>
#include <universal/com_expressions_eval.h>
#include <universal/dvar.h>
#include <universal/q_shared.h>
#include <win32/win_shared.h>
#include <win32/win_local.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

extern "C" {
bool NX_UiIsSettingsMenu(const menuDef_t *menu);
itemDef_s *NX_UiFindItem(menuDef_t *menu, const char *name, int *index);
itemDef_s *NX_UiFindItemByDvar(menuDef_t *menu, const char *dvar);
itemDef_s *NX_UiFindItemByText(menuDef_t *menu, const char *text);
itemDef_s *NX_UiCloneItem(menuDef_t *menu, const itemDef_s *src, const char *name, float dy, bool isChoice);
void *NX_UiMenuAlloc(const menuDef_t *menu, size_t size);
void NX_UiFreeMenuAllocations(const menuDef_t *menu);
const char *NX_UiMenuTextReference(const textDef_s *label);
void NX_UiMoveItem(itemDef_s *item, float dy);
itemDef_s *NX_UiMoveMenuFocus(int localClientNum, UiContext *dc, menuDef_t *menu, int step);
bool NX_UiHandleTitleKey(int localClientNum, UiContext *dc, menuDef_t *menu, int key, int down);
bool NX_UiItemHasActionCommand(const itemDef_s *item, const char *command);
}

static constexpr const char *settingsZMSaverItem = "nx_settings_zmsaver";

static unsigned UI_NX_ZMSaverSoloMap(const itemDef_s *item);

namespace {
constexpr const char *zmsaverMenuName = "zmsaver_slots_nx";
constexpr const char *zmsaverSaveEntry = "zmsaver_save_nx";
constexpr const char *zmsaverLoadEntry = "zmsaver_load_nx";
constexpr const char *zmsaverPromptName = "zmsaver_load_prompt_nx";
constexpr const char *zmsaverMapRow = "zmsaver_map_nx";
constexpr const char *zmsaverBackRow = "zmsaver_back_nx";
constexpr const char *zmsaverStatusRow = "zmsaver_status_nx";
constexpr const char *zmsaverSettingsMenu = "options_zmsaver";
constexpr const char *zmsaverSavedMatchesItem = "zmsaver_saved_matches";
constexpr const char *zmsaverSavedMatchesHighlight = "zmsaver_saved_matches_hl";
constexpr const char *zmsaverSavedMatchesDescription = "Browse and delete saved matches for all Zombies maps.";
enum class ZMSaverPopupMode : unsigned char { Save, Load, SavedGames };
enum class ZMSaverConfirm : unsigned char { None, Action, Delete };
struct ZMSaverOption { const char *dvar; const char *label; const char *highlight; const char *description; };
constexpr ZMSaverOption zmsaverOptions[]{
    {"zmsaver_autocapture", "Autosave", "zmsaver_auto_hl", "Automatically save each round to the loaded slot, or reserve a new slot for a fresh match."},
    {"zmsaver_reset_box_hits", "Reset Mystery Box Hits", "zmsaver_box_hl", "Reset the Mystery Box hit counter when loading a saved match."},
    {"zmsaver_load_countdown", "Save Load Countdown", "zmsaver_countdown_hl", "Show a five-second countdown before a saved match resumes."},
};
enum ZMSaverSlotRow : unsigned { SlotFrame, SlotFrameTint, SlotTitle, SlotMap, firstSaveRow };
constexpr unsigned zmsaverRowCount = firstSaveRow + zmsaver::kSlots + 2;
constexpr std::array zmsaverMaps{
    "zombie_theater", "zombie_pentagon", "zombie_cosmodrome", "zombie_coast", "zombie_temple",
    "zombie_moon", "zombie_cod5_prototype", "zombie_cod5_asylum", "zombie_cod5_sumpf", "zombie_cod5_factory"
};
constexpr std::array zmsaverMapTitles{
    "Kino der Toten", "Five", "Ascension", "Call of the Dead", "Shangri-La",
    "Moon", "Nacht der Untoten", "Verruckt", "Shi No Numa", "Der Riese"
};

struct ZMSaverUiRow {
    itemDef_s item{};
    textDef_s text{};
    focusItemDef_s focus{};
    GenericEventHandler events[3]{};
    GenericEventScript scripts[3]{};
    char label[160]{};
    char name[32]{};
};
ZMSaverUiRow zmsaverSettingDescription;

struct ZMSaverSlotBoxStyle {
    Material *bgMaterial = nullptr;
    float bgColor[4]{0.0f, 0.0f, 0.0f, 0.52f};
    float borderColor[4]{1.0f, 1.0f, 1.0f, 0.08f};
    Material *hlMaterial = nullptr;
    float hlColor[4]{1.0f, 1.0f, 1.0f, 0.96f};
    bool darkFocusText = true;
    bool hasBorder = true;
};

struct ZMSaverPauseBoxStyle {
    Material *bgMaterial = nullptr;
    float bgColor[4]{0.22f, 0.22f, 0.22f, 0.52f};
    float borderColor[4]{1.0f, 1.0f, 1.0f, 0.10f};
    float w = 0.0f;
    float h = 0.0f;
    bool hasBorder = false;
};
ZMSaverPauseBoxStyle zmsaverPauseBoxStyle;

bool IsZMSaverPauseEntry(const itemDef_s *item)
{
    return item && item->window.name && item->parent && item->parent->window.name
        && !I_stricmp(item->parent->window.name, "pausedmenu")
        && (!I_stricmp(item->window.name, zmsaverSaveEntry) || !I_stricmp(item->window.name, zmsaverLoadEntry));
}

struct ZMSaverMenu {
    menuDef_t menu{};
    std::array<ZMSaverUiRow, zmsaverRowCount> rows;
    std::array<itemDef_s *, zmsaverRowCount> items{};
    std::array<zmsaver::Slot, zmsaver::kSlots> slots;
    ZMSaverSlotBoxStyle boxStyle{};
    rectDef_s previewRect{};
    unsigned map = 0;
    ZMSaverConfirm confirmKind = ZMSaverConfirm::None;
    unsigned confirmSlot = 0;
    unsigned previewMap = 0;
    unsigned previewSlot = 0;
    unsigned previewDevice = 0;
    zmsaver::SlotRevision previewRevision;
    bool previewReady = false;
    bool inMatch = false;
    ZMSaverPopupMode mode = ZMSaverPopupMode::Load;
    bool saving = false;
};
ZMSaverMenu zmsaverUi;
struct ZMSaverPrompt {
    menuDef_t menu{};
    std::array<ZMSaverUiRow, 4> rows{};
    std::array<itemDef_s *, 4> items{};
    std::array<itemDef_s *, 64> layers{};
    itemDef_s *yes = nullptr;
    itemDef_s *no = nullptr;
    itemDef_s *stockAction = nullptr;
    unsigned map = 0;
};
ZMSaverPrompt zmsaverPrompt;
bool zmsaverRunStockAction;

std::optional<zmsaver::RestoreMode> ZMSaverBestRestoreMode(const zmsaver::Slot &slot)
{
    if (!slot.capture)
        return std::nullopt;
    constexpr zmsaver::RestoreMode kOrder[]{
        zmsaver::RestoreMode::RemainingWave,
        zmsaver::RestoreMode::Wave,
        zmsaver::RestoreMode::World,
        zmsaver::RestoreMode::Player,
        zmsaver::RestoreMode::Loadout
    };
    for (const auto mode : kOrder)
        if (zmsaver::CanLoadCapture(*slot.capture, mode))
            return mode;
    return std::nullopt;
}

bool ZMSaverAllowsLoad(const zmsaver::Slot &slot)
{
    return ZMSaverBestRestoreMode(slot).has_value();
}

void ZMSaverStatus(std::string_view status)
{
    auto &row = zmsaverUi.rows[zmsaverRowCount - 2];
    I_strncpyz(row.label, std::string(status).c_str(), sizeof(row.label));
    row.text.textRect[0] = {};
    row.text.textscale = status.size() > 80 ? .24f : .28f;
}

const char *ZMSaverDefaultHelp()
{
    if (zmsaverUi.mode == ZMSaverPopupMode::Save)
        return "Choose a slot to save  |  Press X to Delete Save";
    if (zmsaverUi.mode == ZMSaverPopupMode::SavedGames
        && Menu_GetCursorItem(0, &zmsaverUi.menu) == static_cast<int>(SlotMap))
        return "Left/Right to switch map  |  Press X to Delete Save";
    return "Choose a slot  |  Press X to Delete Save";
}

bool IsZMSaverSlotItem(const itemDef_s *item)
{
    return item && item->parent == &zmsaverUi.menu && item->window.name
        && !strncmp(item->window.name, "zmsaver_slot_", 13);
}

bool IsZMSaverMapSwitcher(const itemDef_s *item)
{
    return item == &zmsaverUi.rows[SlotMap].item && zmsaverUi.mode == ZMSaverPopupMode::SavedGames;
}

void ZMSaverLabel(ZMSaverUiRow &row, const char *label, bool interactive)
{
    if (label != row.label)
        I_strncpyz(row.label, label, sizeof(row.label));
    row.text.textRect[0] = {};
    if (interactive)
        row.item.window.staticFlags &= ~0x100000;
    else
        row.item.window.staticFlags |= 0x100000;
    const bool slotBox = IsZMSaverSlotItem(&row.item);
    const bool brightHeading = &row == &zmsaverUi.rows[SlotTitle] || &row == &zmsaverUi.rows[SlotMap]
        || &row == &zmsaverUi.rows[zmsaverRowCount - 2];
    const float value = interactive ? 1.0f : (brightHeading ? 0.98f : (slotBox ? 0.74f : 0.72f));
    const bool focused = !slotBox && interactive && Window_HasFocus(0, &row.item.window);
    row.item.window.foreColor[0] = focused ? .95f : value;
    row.item.window.foreColor[1] = focused ? .72f : value;
    row.item.window.foreColor[2] = focused ? .21f : value;
}

void ZMSaverRefresh(bool readSlots)
{
    auto &ui = zmsaverUi;
    auto &title = ui.rows[SlotTitle];
    auto &map = ui.rows[SlotMap];
    const char *heading = ui.mode == ZMSaverPopupMode::Save ? "Save Game"
        : ui.mode == ZMSaverPopupMode::SavedGames ? "Saved Games" : "Load Game";
    std::snprintf(map.label, sizeof(map.label), "%s", zmsaverMapTitles[ui.map]);
    ZMSaverLabel(title, heading, false);
    ZMSaverLabel(map, map.label, ui.mode == ZMSaverPopupMode::SavedGames);
    for (unsigned i = 0; i < ui.slots.size(); ++i)
    {
        auto &row = ui.rows[firstSaveRow + i];
        if (readSlots)
            ui.slots[i] = G_ZMSaverReadSlot_SP(zmsaverMaps[ui.map], i + 1, false);
        const auto &entry = ui.slots[i];
        if (entry.capture)
        {
            const auto time = static_cast<std::time_t>(entry.capture->timestamp);
            std::tm date{};
            char caption[32] = "";
            if (gmtime_r(&time, &date))
                std::strftime(caption, sizeof(caption), "%Y-%m-%d %H:%M UTC", &date);
            std::snprintf(row.label, sizeof(row.label), "%02u   Round %d   %s%s", i + 1, entry.capture->round, caption,
                entry.recovered ? "   Recovered" : "");
        }
        else
            std::snprintf(row.label, sizeof(row.label), "%02u   %s", i + 1,
                entry.state == zmsaver::SlotState::Empty ? "Empty" : "Unreadable");
        const bool interactive = ui.mode == ZMSaverPopupMode::Save
            ? true : (entry.state != zmsaver::SlotState::Empty);
        ZMSaverLabel(row, row.label, interactive);
    }
}

void ZMSaverRowEvents(ZMSaverUiRow &row, bool slotBox = false)
{
    row.events[0] = {"action", &row.scripts[0], &row.events[1]};
    row.events[1] = {"onFocus", &row.scripts[1], &row.events[2]};
    row.events[2] = {"leaveFocus", &row.scripts[2], nullptr};
    row.scripts[0].action = "play uin_navigation_click ;";
    row.scripts[1].action = slotBox ? "play uin_navigation_over ;" : "setcolor forecolor .95 .72 .21 1 ;";
    row.scripts[2].action = slotBox ? "" : "setcolor forecolor 1 1 1 1 ;";
    row.item.onEvent = row.events;
}

void ZMSaverTextRow(ZMSaverUiRow &row, menuDef_t *parent, const char *name, const char *label, int font,
    float x, float y, float width, float height, bool interactive, int horzAlign = 1, int vertAlign = 1)
{
    auto &item = row.item;
    item.parent = parent;
    item.window.name = name;
    item.window.rect = item.window.rectClient = {x, y, width, height, horzAlign, vertAlign};
    item.window.dynamicFlags[0] = 4;
    item.ui3dWindowId = -1;
    item.hideBits = ~0ULL;
    item.type = item.dataType = interactive ? 3 : 1;
    item.typeData.textDef = &row.text;
    row.text.textTypeData.focusItemDef = interactive ? &row.focus : nullptr;
    row.text.text = row.label;
    row.text.fontEnum = font;
    row.text.textaligny = height - 4;
    row.text.textscale = .30f;
    item.window.foreColor[3] = 1;
    ZMSaverLabel(row, label, interactive);
    if (interactive)
        ZMSaverRowEvents(row, IsZMSaverSlotItem(&item));
}

bool ZMSaverAvailable(const char *menu)
{
    if (!menu || !Dvar_GetBool("zmsaver_enabled") || !NX_ModInterop_IsZMSaverAllowed())
        return false;
    if (!I_stricmp(menu, zmsaverSettingsMenu))
        return true;
    if (Dvar_GetBool("onlinegame") || Dvar_GetBool("systemlink") || Dvar_GetBool("splitscreen"))
        return false;
    if (!I_stricmp(menu, "levels_zombie"))
        return true;
    return !I_stricmp(menu, "pausedmenu") && !T5_Pluto_HasActiveScripts()
        && zmsaver::IsMapSupported(Dvar_GetString("mapname"));
}

bool OpenZMSaver(int localClientNum, UiContext *dc, menuDef_t *source, int font, ZMSaverPopupMode mode,
    unsigned selectedMap = zmsaverMaps.size())
{
    if (localClientNum || !source || !ZMSaverAvailable(source->window.name))
        return false;
    auto &ui = zmsaverUi;
    auto *existing = Menus_FindByName(dc, zmsaverMenuName);
    if ((!existing && dc->menuCount >= static_cast<int>(std::size(dc->Menus))) || (existing && existing != &ui.menu))
        return false;
    ui = {};
    ui.mode = mode;
    ui.inMatch = !I_stricmp(source->window.name, "pausedmenu")
        || (mode == ZMSaverPopupMode::SavedGames && com_sv_running && com_sv_running->current.enabled
            && !Com_IsMenuLevel(Dvar_GetString("mapname")));
    if (ui.mode == ZMSaverPopupMode::Save && G_ZMSaverSaveBlocked_SP())
        return false;
    if (selectedMap < zmsaverMaps.size())
        ui.map = selectedMap;
    else
    {
        const auto map = std::find(zmsaverMaps.begin(), zmsaverMaps.end(), std::string_view(Dvar_GetString("mapname")));
        if (map != zmsaverMaps.end())
            ui.map = static_cast<unsigned>(map - zmsaverMaps.begin());
        else if (ui.mode == ZMSaverPopupMode::SavedGames)
            ui.map = 0;
        else if (ui.inMatch)
            return false;
    }
    auto &menu = ui.menu;
    menu.window.name = zmsaverMenuName;
    menu.window.rect = menu.window.rectClient = {0, 0, 640, 480, 4, 4};
    menu.initialRectInfo = menu.window.rect;
    menu.window.style = 1;
    menu.window.backColor[0] = .04f;
    menu.window.backColor[1] = .06f;
    menu.window.backColor[2] = .09f;
    menu.window.backColor[3] = 1;
    const auto *stock = Menus_FindByName(dc, "levels_zombie");
    std::copy_n((stock ? stock : source)->focusColor, 4, menu.focusColor);
    menu.fadeTimeCounter = menu.slideTimeCounter = -1;
    menu.ui3dWindowId = -1;
    menu.fullScreen = 1;
    menu.cursorItem[0] = -1;
    menu.hideBits = ~0ULL;
    for (unsigned i = 0; i < ui.rows.size(); ++i)
        ui.items[i] = &ui.rows[i].item;
    menu.items = ui.items.data();
    menu.itemCount = static_cast<int>(ui.items.size());
    auto &background = ui.rows[SlotFrame].item;
    background.parent = &menu;
    background.window.name = "zmsaver_backdrop";
    background.window.rect = background.window.rectClient = menu.window.rect;
    background.window.style = 1;
    background.window.staticFlags = 0x100000;
    background.window.dynamicFlags[0] = 4;
    std::copy_n(menu.window.backColor, 4, background.window.backColor);
    background.hideBits = ~0ULL;
    background.ui3dWindowId = -1;
    ui.rows[SlotFrameTint].item.parent = &menu;
    ui.rows[SlotFrameTint].item.window.staticFlags = 0x100000;
    ui.rows[SlotFrameTint].item.hideBits = ~0ULL;
    ui.rows[SlotFrameTint].item.ui3dWindowId = -1;
    bool hasStockFrame = false;
    if (stock)
        for (int i = 0; i < stock->itemCount; ++i)
        {
            const auto *item = stock->items[i];
            if (!item || !item->window.background || !item->window.background->info.name)
                continue;
            const auto sourceName = std::string_view(item->window.background->info.name);
            const auto index = sourceName == "menu_zombie_lobby_frame_outer_ingame" ? SlotFrame
                : sourceName == "menu_zom_lobby_blood_big01" ? SlotFrameTint : firstSaveRow;
            if (index == firstSaveRow)
                continue;
            auto &layer = ui.rows[index].item;
            layer = *item;
            layer.parent = &menu;
            layer.onEvent = nullptr;
            layer.animInfo = nullptr;
            layer.window.dynamicFlags[0] = 4;
            if (index == SlotFrame)
                hasStockFrame = true;
            else if (index == SlotFrameTint)
            {
                const float tintAlpha = layer.window.foreColor[3] > 0.01f ? layer.window.foreColor[3] : 0.35f;
                layer.window.foreColor[0] = 0.42f;
                layer.window.foreColor[1] = 0.04f;
                layer.window.foreColor[2] = 0.04f;
                layer.window.foreColor[3] = std::min(tintAlpha, 0.35f);
            }
        }
    float boxX = -290.0f;
    float boxY = -165.0f;
    float boxW = 580.0f;
    float boxH = 345.0f;
    if (hasStockFrame)
    {
        auto &frameItem = ui.rows[SlotFrame].item;
        rectDef_s frame = frameItem.window.rectClient;
        if (frameItem.rectExpData)
        {
            if (frameItem.rectExpData->rectXExp.filename)
                frame.x = GetExpressionFloat(localClientNum, &frameItem, &frameItem.rectExpData->rectXExp) + menu.window.rect.x;
            if (frameItem.rectExpData->rectYExp.filename)
                frame.y = GetExpressionFloat(localClientNum, &frameItem, &frameItem.rectExpData->rectYExp) + menu.window.rect.y;
            if (frameItem.rectExpData->rectWExp.filename)
                frame.w = GetExpressionFloat(localClientNum, &frameItem, &frameItem.rectExpData->rectWExp);
            if (frameItem.rectExpData->rectHExp.filename)
                frame.h = GetExpressionFloat(localClientNum, &frameItem, &frameItem.rectExpData->rectHExp);
        }
        const auto &sp = scrPlaceView[dc->contextIndex];
        const float sx = sp.scaleVirtualToReal[0];
        const float sy = sp.scaleVirtualToReal[1];
        if (sx > 0.0f && sy > 0.0f)
        {
            float fx = frame.x, fy = frame.y, fw = frame.w, fh = frame.h;
            ScrPlace_ApplyRect(&sp, &fx, &fy, &fw, &fh, frame.horzAlign, frame.vertAlign);
            const float measuredX = (fx - sp.realViewportBase[0] - sp.realViewportSize[0] * 0.5f) / sx;
            const float measuredY = (fy - sp.realViewportBase[1] - sp.realViewportSize[1] * 0.5f) / sy;
            const float measuredW = fw / sx;
            const float measuredH = fh / sy;
            if (measuredW >= 340.0f && measuredW <= 760.0f && measuredH >= 240.0f && measuredH <= 430.0f)
            {
                boxX = measuredX;
                boxY = measuredY;
                boxW = measuredW;
                boxH = measuredH;
            }
        }
    }
    else
    {
        background.window.rect = background.window.rectClient = {boxX, boxY, boxW, boxH, 2, 2};
        background.window.style = 1;
        background.window.border = 1;
        background.window.borderSize = 1;
        const float bg[4]{.035f, .05f, .065f, .94f};
        const float border[4]{.30f, .44f, .48f, .90f};
        std::copy_n(bg, 4, background.window.backColor);
        std::copy_n(border, 4, background.window.borderColor);
    }
    const float padX = 24.0f;
    const float padTop = 18.0f;
    const float padBottom = 18.0f;
    const float innerX = boxX + padX;
    const float innerY = boxY + padTop;
    const float innerW = std::max(boxW - 2.0f * padX, 420.0f);
    const float innerH = std::max(boxH - padTop - padBottom, 250.0f);
    const float titleH = 30.0f;
    const float titleY = std::max(-232.0f, boxY - titleH - 6.0f);
    const char *initialHeading = mode == ZMSaverPopupMode::Save ? "Save Game"
        : mode == ZMSaverPopupMode::SavedGames ? "Saved Games" : "Load Game";
    ZMSaverTextRow(ui.rows[SlotTitle], &menu, "zmsaver_title", initialHeading, 6,
        boxX + 4.0f, titleY, boxW - 8.0f, titleH, false, 2, 2);
    ui.rows[SlotTitle].text.textscale = .44f;
    ui.rows[SlotTitle].text.textStyle = 6;
    ui.rows[SlotTitle].text.textAlignMode = 8;
    ui.rows[SlotTitle].text.textalignx = 0.0f;
    ui.rows[SlotTitle].text.textaligny = 0.0f;
    const float mapH = 30.0f;
    ZMSaverTextRow(ui.rows[SlotMap], &menu, zmsaverMapRow, "", 6, innerX, innerY, innerW, mapH,
        mode == ZMSaverPopupMode::SavedGames, 2, 2);
    ui.rows[SlotMap].text.textscale = .42f;
    ui.rows[SlotMap].text.textStyle = 6;
    ui.rows[SlotMap].text.textAlignMode = 8;
    ui.rows[SlotMap].text.textalignx = 2.0f;
    ui.rows[SlotMap].text.textaligny = 0.0f;
    const float slotsTop = innerY + mapH + 8.0f;
    const float slotsAvailH = std::max(200.0f, (boxY + boxH - padBottom) - slotsTop);
    const float slotGapY = 2.0f;
    const float slotStep = std::clamp((slotsAvailH + slotGapY) / static_cast<float>(zmsaver::kSlots), 20.0f, 26.0f);
    const float slotH = std::max(18.0f, slotStep - slotGapY);
    const float gapCols = 18.0f;
    const float slotX = innerX;
    float slotW = std::clamp(innerW * 0.50f, 210.0f, 260.0f);
    float slotPadX = 10.0f;
    int slotFont = font;
    float slotTextScale = .29f;
    if (stock)
    {
        const itemDef_s *map0 = nullptr;
        for (int i = 0; i < stock->itemCount; ++i)
        {
            const itemDef_s *item = stock->items[i];
            if (item && item->type == 3 && UI_NX_ZMSaverSoloMap(item) < zmsaverMaps.size())
            {
                map0 = item;
                break;
            }
        }
        if (map0)
        {
            const rectDef_s &r0 = map0->window.rectClient;
            if (const textDef_s *td = Item_GetTextDef(const_cast<itemDef_s *>(map0)))
            {
                slotFont = td->fontEnum;
                slotTextScale = std::clamp(td->textscale, .26f, .32f);
                slotPadX = std::clamp(td->textalignx, 8.0f, 14.0f);
            }
            for (int i = 0; i < stock->itemCount; ++i)
            {
                const itemDef_s *layer = stock->items[i];
                if (!layer || layer == map0 || layer->type > 1)
                    continue;
                const rectDef_s &lr = layer->window.rectClient;
                if (lr.x != r0.x || lr.y != r0.y || lr.horzAlign != r0.horzAlign || lr.vertAlign != r0.vertAlign)
                    continue;
                const bool useFore = layer->window.style == 3 && layer->window.background != nullptr;
                const float *c = useFore ? layer->window.foreColor : layer->window.backColor;
                const bool hasColor = c[3] > 0.05f && (useFore || layer->window.style == 1 || layer->window.background != nullptr);
                if (layer->visibleExp.numRpn > 0 && layer->visibleExp.numRpn != map0->visibleExp.numRpn)
                {
                    // Keep our bright white highlight bar instead of levels_zombie's black brush stroke.
                }
                else
                {
                    if (hasColor)
                    {
                        ui.boxStyle.bgMaterial = layer->window.background;
                        std::copy_n(c, 4, ui.boxStyle.bgColor);
                    }
                    if (layer->window.border && layer->window.borderColor[3] > 0.01f)
                        std::copy_n(layer->window.borderColor, 4, ui.boxStyle.borderColor);
                }
            }
        }
    }
    ui.boxStyle.hlMaterial = nullptr;
    ui.boxStyle.hlColor[0] = 1.0f;
    ui.boxStyle.hlColor[1] = 1.0f;
    ui.boxStyle.hlColor[2] = 1.0f;
    ui.boxStyle.hlColor[3] = 0.96f;
    ui.boxStyle.darkFocusText = true;
    for (unsigned i = 0; i < ui.slots.size(); ++i)
    {
        auto &row = ui.rows[firstSaveRow + i];
        std::snprintf(row.name, sizeof(row.name), "zmsaver_slot_%u", i + 1);
        ZMSaverTextRow(row, &menu, row.name, "", slotFont, slotX, slotsTop + i * slotStep, slotW, slotH, true, 2, 2);
        row.text.textAlignMode = 8; // ITEM_ALIGN_MIDDLE_LEFT
        row.text.textalignx = slotPadX;
        row.text.textaligny = 0.0f;
        row.text.textscale = slotTextScale;
        row.text.textStyle = 3;
    }
    const float thumbX = slotX + slotW + gapCols;
    float thumbW = std::max(120.0f, (innerX + innerW) - thumbX);
    float thumbH = thumbW * static_cast<float>(zmsaver::kThumbnailHeight) / static_cast<float>(zmsaver::kThumbnailWidth);
    if (thumbH > slotsAvailH)
    {
        thumbH = slotsAvailH;
        thumbW = thumbH * static_cast<float>(zmsaver::kThumbnailWidth) / static_cast<float>(zmsaver::kThumbnailHeight);
    }
    ui.previewRect = {thumbX, slotsTop, thumbW, thumbH, 2, 2};
    const float boxBottom = boxY + boxH;
    rectDef_s statusRect{};
    rectDef_s backRect{};
    if (boxBottom + 56.0f <= 234.0f)
    {
        statusRect = {boxX + 4.0f, boxBottom + 8.0f, boxW - 8.0f, 22.0f, 2, 2};
        backRect = {boxX + 4.0f, boxBottom + 32.0f, 120.0f, 24.0f, 2, 2};
    }
    else
    {
        const float footerY = std::min(boxBottom + 6.0f, 210.0f);
        backRect = {boxX + 4.0f, footerY, 104.0f, 24.0f, 2, 2};
        statusRect = {boxX + 114.0f, footerY, std::max(160.0f, boxW - 118.0f), 24.0f, 2, 2};
    }
    ZMSaverTextRow(ui.rows[zmsaverRowCount - 2], &menu, zmsaverStatusRow, "", font,
        statusRect.x, statusRect.y, statusRect.w, statusRect.h, false, statusRect.horzAlign, statusRect.vertAlign);
    ui.rows[zmsaverRowCount - 2].text.textAlignMode = 8;
    ui.rows[zmsaverRowCount - 2].text.textalignx = 8.0f;
    ui.rows[zmsaverRowCount - 2].text.textaligny = 0.0f;
    ui.rows[zmsaverRowCount - 2].text.textStyle = 6;
    ZMSaverTextRow(ui.rows.back(), &menu, zmsaverBackRow, "Back", font,
        backRect.x, backRect.y, backRect.w, backRect.h, true, backRect.horzAlign, backRect.vertAlign);
    ui.rows.back().text.textAlignMode = 8;
    ui.rows.back().text.textalignx = 4.0f;
    ui.rows.back().text.textaligny = 0.0f;
    ui.rows.back().text.textscale = .36f;
    ui.rows.back().text.textStyle = 6;
    ZMSaverRefresh(true);
    if (!existing)
        dc->Menus[dc->menuCount++] = &menu;
    if (!Menus_OpenByName(localClientNum, dc, zmsaverMenuName))
        return false;
    if (Menu_GetCursorItem(dc->contextIndex, &menu) < 0)
        NX_UiMoveMenuFocus(localClientNum, dc, &menu, 1);
    const auto notice = G_ZMSaverRestoreNotice_SP();
    ZMSaverStatus(notice.empty() ? ZMSaverDefaultHelp() : notice.c_str());
    return true;
}
} // namespace

static void UI_NX_AddZMSaverEntry(UiContext *dc, menuDef_t *menu)
{
    if (!dc || dc->contextIndex || !menu || !menu->window.name
        || I_stricmp(menu->window.name, "pausedmenu"))
        return;
    const bool available = ZMSaverAvailable(menu->window.name);
    itemDef_s *restart = nullptr;
    itemDef_s *quit = nullptr;
    itemDef_s *installedSave = nullptr;
    itemDef_s *installedLoad = nullptr;
    for (int i = 0; i < menu->itemCount; ++i)
    {
        auto *item = menu->items[i];
        if (!item)
            continue;
        if (item->window.name && !I_stricmp(item->window.name, zmsaverSaveEntry))
        {
            installedSave = menu->items[i];
            continue;
        }
        if (item->window.name && !I_stricmp(item->window.name, zmsaverLoadEntry))
        {
            installedLoad = menu->items[i];
            continue;
        }
        const auto *text = item->type == 3 ? NX_UiMenuTextReference(Item_GetTextDef(menu->items[i])) : nullptr;
        if (!text)
            continue;
        if (!I_stricmp(text, "@MENU_RESTART_LEVEL_CAPS")
            && (!restart || Item_IsVisible(0, dc->contextIndex, item)))
            restart = item;
        if (!I_stricmp(text, "@PLATFORM_QUIT_CAPS")
            && (!quit || Item_IsVisible(0, dc->contextIndex, item)))
            quit = item;
    }
    const auto shiftQuit = [&](const rectDef_s &from, float shift, const itemDef_s *save, const itemDef_s *load) {
        for (int i = 0; i < menu->itemCount; ++i)
        {
            auto *item = menu->items[i];
            if (!item)
                continue;
            const auto &rect = item->window.rectClient;
            if (item != save && item != load && rect.y == from.y && rect.x == from.x
                && rect.vertAlign == from.vertAlign && rect.horzAlign == from.horzAlign)
                NX_UiMoveItem(item, shift);
        }
    };
    if (installedSave && installedLoad)
    {
        const bool wasAvailable = (installedLoad->window.dynamicFlags[0] & 4) != 0;
        if (available != wasAvailable)
        {
            const auto original = installedSave->window.rectClient;
            auto from = original;
            const auto shift = 2 * (installedLoad->window.rectClient.y - original.y);
            if (wasAvailable)
                from.y += shift;
            shiftQuit(from, available ? shift : -shift, installedSave, installedLoad);
        }
        Window_SetDynamicFlags(dc->contextIndex, &installedSave->window, available ? 4 : 0);
        Window_SetDynamicFlags(dc->contextIndex, &installedLoad->window, available ? 4 : 0);
        if (available)
        {
            const bool blocked = G_ZMSaverSaveBlocked_SP() != nullptr;
            if (blocked)
                installedSave->window.staticFlags |= 0x100000;
            else
                installedSave->window.staticFlags &= ~0x100000;
            installedSave->window.foreColor[3] = blocked ? .45f : 1.0f;
        }
        return;
    }
    if (!available || !restart || !quit)
        return;
    const auto quitBounds = quit->window.rectClient;
    const auto restartBounds = restart->window.rectClient;
    const float gap = restartBounds.h + 2.0f;
    auto *save = NX_UiCloneItem(menu, quit, zmsaverSaveEntry, 0, true);
    auto *load = NX_UiCloneItem(menu, quit, zmsaverLoadEntry, gap, true);
    auto **items = static_cast<itemDef_s **>(NX_UiMenuAlloc(menu, (menu->itemCount + 2) * sizeof(itemDef_s *)));
    if (!save || !load || !items)
        return;
    zmsaverPauseBoxStyle = {};
    for (const auto *refItem : {quit, restart})
    {
        const auto &refBounds = refItem->window.rectClient;
        bool foundStyle = false;
        for (int i = 0; i < menu->itemCount; ++i)
        {
            const auto *layer = menu->items[i];
            if (!layer || layer == quit || layer == restart || layer == save || layer == load || layer->type > 1)
                continue;
            const auto &lr = layer->window.rectClient;
            if (lr.x != refBounds.x || lr.y != refBounds.y
                || lr.horzAlign != refBounds.horzAlign || lr.vertAlign != refBounds.vertAlign)
                continue;
            if (layer->visibleExp.numRpn > 0 && layer->visibleExp.numRpn != refItem->visibleExp.numRpn)
                continue;
            const bool useFore = layer->window.style == 3 && layer->window.background != nullptr;
            const float *c = useFore ? layer->window.foreColor : layer->window.backColor;
            if (c[3] > 0.05f && (useFore || layer->window.style == 1 || layer->window.background != nullptr))
            {
                zmsaverPauseBoxStyle.bgMaterial = layer->window.background;
                std::copy_n(c, 4, zmsaverPauseBoxStyle.bgColor);
                zmsaverPauseBoxStyle.w = lr.w;
                zmsaverPauseBoxStyle.h = lr.h;
                zmsaverPauseBoxStyle.hasBorder = layer->window.border && layer->window.borderColor[3] > 0.01f;
                if (zmsaverPauseBoxStyle.hasBorder)
                    std::copy_n(layer->window.borderColor, 4, zmsaverPauseBoxStyle.borderColor);
                foundStyle = true;
                break;
            }
        }
        if (foundStyle)
            break;
    }
    for (auto *row : {save, load})
    {
        static GenericEventScript playClick{.action = "play uin_navigation_click ;"};
        static GenericEventScript playFocus{.action = "play uin_navigation_over ;"};
        static GenericEventHandler onFocus{"onFocus", &playFocus, nullptr};
        static GenericEventHandler action{"action", &playClick, &onFocus};
        row->onEvent = &action;
        row->visibleExp = {};
        row->forecolorAExp = {};
        row->showBits = 0;
        row->hideBits = ~0ULL;
        row->dvarFlags = 0;
        row->dvarTest = nullptr;
        row->enableDvar = nullptr;
        row->window.dynamicFlags[0] = 4;
        if (row == save)
        {
            const bool blocked = G_ZMSaverSaveBlocked_SP() != nullptr;
            if (blocked)
                row->window.staticFlags |= 0x100000;
            else
                row->window.staticFlags &= ~0x100000;
            row->window.foreColor[3] = blocked ? .45f : 1.0f;
        }
        row->typeData.textDef->textExpData = nullptr;
        row->typeData.textDef->text = row == save ? "Save Game" : "Load Game";
    }
    unsigned count = 0;
    for (int i = 0; i < menu->itemCount; ++i)
    {
        auto *item = menu->items[i];
        if (item == quit)
        {
            items[count++] = save;
            items[count++] = load;
        }
        items[count++] = item;
    }
    shiftQuit(quitBounds, 2 * gap, save, load);
    menu->itemCount = count;
    menu->items = items;
}

static unsigned UI_NX_ZMSaverSoloMap(const itemDef_s *item)
{
    for (auto *event = item->onEvent; event; event = event->next)
    {
        if (!event->name || I_stricmp(event->name, "action"))
            continue;
        for (auto *script = event->eventScript; script; script = script->next)
        {
            const char *cursor = script->action;
            char word[128];
            while (cursor && String_Parse(&cursor, word, sizeof(word)))
            {
                if (I_stricmp(word, "setDvar") || !String_Parse(&cursor, word, sizeof(word))
                    || I_stricmp(word, "ui_load_level") || !String_Parse(&cursor, word, sizeof(word)))
                    continue;
                const auto map = std::ranges::find(zmsaverMaps, std::string_view(word));
                if (map != zmsaverMaps.end())
                    return static_cast<unsigned>(map - zmsaverMaps.begin());
            }
        }
    }
    return zmsaverMaps.size();
}

static void UI_NX_ZMSaverClosePrompt(int localClientNum, UiContext *dc, bool load, bool cancel)
{
    auto *action = zmsaverPrompt.stockAction;
    zmsaverPrompt.stockAction = nullptr;
    Menus_CloseByName(localClientNum, dc, zmsaverPromptName);
    if (!action || cancel)
        return;
    if (load)
        OpenZMSaver(localClientNum, dc, action->parent, action->typeData.textDef->fontEnum, ZMSaverPopupMode::Load, zmsaverPrompt.map);
    else
    {
        zmsaverRunStockAction = true;
        Item_RunEventScript(localClientNum, dc, action, "action");
        zmsaverRunStockAction = false;
    }
}

static bool UI_NX_ZMSaverAskToLoad(int localClientNum, UiContext *dc, itemDef_s *action, unsigned map)
{
    bool hasSave = false;
    for (unsigned slot = 1; slot <= zmsaver::kSlots && !hasSave; ++slot)
        hasSave = ZMSaverAllowsLoad(G_ZMSaverReadSlot_SP(zmsaverMaps[map], slot, false));
    if (!hasSave)
        return false;

    auto &prompt = zmsaverPrompt;
    const auto *existing = Menus_FindByName(dc, zmsaverPromptName);
    if ((!existing && dc->menuCount >= static_cast<int>(std::size(dc->Menus))) || (existing && existing != &prompt.menu))
        return false;
    NX_UiFreeMenuAllocations(&prompt.menu);
    prompt = {};
    prompt.map = map;
    prompt.stockAction = action;
    auto &menu = prompt.menu;
    // Build from the retail Yes/No options dialog when the stock menu bank is loaded.
    const auto *stock = Menus_FindByName(dc, "mature_content_pc_disable_warning");
    if (stock && stock->itemCount <= static_cast<int>(prompt.layers.size()))
    {
        for (int i = 0; i < stock->itemCount; ++i)
        {
            const auto *part = stock->items[i];
            auto *copy = NX_UiCloneItem(&menu, part, part->window.name, 0, false);
            if (!copy)
                break;
            copy->onEvent = part->onEvent;
            prompt.layers[i] = copy;
            auto *text = Item_GetTextDef(copy);
            const auto *label = NX_UiMenuTextReference(text);
            if (!label)
                continue;
            if (copy->type == 3 && !I_stricmp(label, "@MENU_YES"))
                prompt.yes = copy;
            else if (copy->type == 3 && !I_stricmp(label, "@MENU_NO"))
                prompt.no = copy;
            else if (!I_stricmp(label, "@MENU_WARNING_CAPS"))
            {
                text->text = "Load Game";
                text->textExpData = nullptr;
            }
            else if (!I_stricmp(label, "@MENU_WARNING_DISABLE_MATURE_CONTENT"))
            {
                text->text = "Would you like to load a saved game?";
                text->textExpData = nullptr;
            }
        }
        if (prompt.yes && prompt.no && std::all_of(prompt.layers.begin(), prompt.layers.begin() + stock->itemCount,
                [](auto *item) { return item != nullptr; }))
        {
            menu = *stock;
            menu.window.name = zmsaverPromptName;
            menu.onEvent = nullptr;
            menu.onKey = nullptr;
            menu.cursorItem[0] = -1;
            menu.items = prompt.layers.data();
            if (!existing)
                dc->Menus[dc->menuCount++] = &menu;
            if (Menus_OpenByName(localClientNum, dc, zmsaverPromptName))
            {
                NX_UiMoveMenuFocus(localClientNum, dc, &menu, 1);
                return true;
            }
            return false;
        }
    }
    menu.window.name = zmsaverPromptName;
    menu.window.rect = menu.window.rectClient = {0, 0, 640, 480, 4, 4};
    menu.initialRectInfo = menu.window.rect;
    menu.fadeTimeCounter = menu.slideTimeCounter = -1;
    menu.ui3dWindowId = -1;
    menu.cursorItem[0] = -1;
    menu.hideBits = ~0ULL;
    std::copy_n(action->parent->focusColor, 4, menu.focusColor);
    const int font = action->typeData.textDef->fontEnum;
    ZMSaverTextRow(prompt.rows[0], &menu, "zmsaver_prompt_background", "", font, 155, 152, 330, 161, false);
    auto &panel = prompt.rows[0].item.window;
    panel.style = 1;
    panel.border = 1;
    panel.borderSize = 1;
    const float bg[4]{.035f, .045f, .05f, .96f};
    const float border[4]{.31f, .34f, .35f, 1};
    std::copy_n(bg, 4, panel.backColor);
    std::copy_n(border, 4, panel.borderColor);
    ZMSaverTextRow(prompt.rows[1], &menu, "zmsaver_prompt_title", "Load a saved game?", font, 180, 169, 280, 28, false);
    ZMSaverTextRow(prompt.rows[2], &menu, "zmsaver_prompt_yes", "Yes", font, 180, 209, 280, 28, true);
    ZMSaverTextRow(prompt.rows[3], &menu, "zmsaver_prompt_no", "No", font, 180, 248, 280, 28, true);
    for (unsigned i = 0; i < prompt.items.size(); ++i)
        prompt.items[i] = &prompt.rows[i].item;
    prompt.yes = &prompt.rows[2].item;
    prompt.no = &prompt.rows[3].item;
    menu.items = prompt.items.data();
    menu.itemCount = static_cast<int>(prompt.items.size());
    if (!existing)
        dc->Menus[dc->menuCount++] = &menu;
    if (!Menus_OpenByName(localClientNum, dc, zmsaverPromptName))
        return false;
    NX_UiMoveMenuFocus(localClientNum, dc, &menu, 1);
    return true;
}

static void ZMSaverCycleMap(int localClientNum, UiContext *dc, int delta)
{
    auto &ui = zmsaverUi;
    const unsigned count = static_cast<unsigned>(zmsaverMaps.size());
    ui.map = static_cast<unsigned>((static_cast<int>(ui.map) + delta + static_cast<int>(count)) % static_cast<int>(count));
    ui.confirmKind = ZMSaverConfirm::None;
    ui.confirmSlot = 0;
    ui.previewReady = false;
    ui.previewSlot = 0;
    UI_PlaySound(static_cast<char>(dc->contextIndex), const_cast<char *>("uin_navigation_over"));
    ZMSaverRefresh(true);
    ZMSaverStatus(ZMSaverDefaultHelp());
}

static bool UI_NX_ZMSaverAction(int localClientNum, UiContext *dc, itemDef_s *item, const char *event)
{
    if (localClientNum || !item || !event || I_stricmp(event, "action"))
        return false;
    if (item->window.name && !I_stricmp(item->window.name, zmsaverSaveEntry))
    {
        if (!G_ZMSaverSaveBlocked_SP())
            OpenZMSaver(localClientNum, dc, item->parent, item->typeData.textDef->fontEnum, ZMSaverPopupMode::Save);
        return true;
    }
    if (item->window.name && !I_stricmp(item->window.name, zmsaverLoadEntry))
        return OpenZMSaver(localClientNum, dc, item->parent, item->typeData.textDef->fontEnum, ZMSaverPopupMode::Load);
    if (item->window.name && !I_stricmp(item->window.name, zmsaverSavedMatchesItem))
        return OpenZMSaver(localClientNum, dc, item->parent,
            item->typeData.textDef ? item->typeData.textDef->fontEnum : 0, ZMSaverPopupMode::SavedGames);
    if (item->parent == &zmsaverPrompt.menu)
    {
        if (item == zmsaverPrompt.yes || item == zmsaverPrompt.no)
            UI_NX_ZMSaverClosePrompt(localClientNum, dc, item == zmsaverPrompt.yes, false);
        return true;
    }
    if (!zmsaverRunStockAction && item->parent && item->parent->window.name && item->type == 3 && item->typeData.textDef
        && !I_stricmp(item->parent->window.name, "levels_zombie") && ZMSaverAvailable(item->parent->window.name))
    {
        const auto map = UI_NX_ZMSaverSoloMap(item);
        if (map < zmsaverMaps.size() && UI_NX_ZMSaverAskToLoad(localClientNum, dc, item, map))
            return true;
    }
    auto &ui = zmsaverUi;
    if (item->parent != &ui.menu)
        return false;
    if (ui.saving)
        return true;
    if (item == &ui.rows[SlotMap].item && ui.mode == ZMSaverPopupMode::SavedGames)
    {
        ZMSaverCycleMap(localClientNum, dc, 1);
        return true;
    }
    if (item == &ui.rows.back().item)
    {
        ui.confirmKind = ZMSaverConfirm::None;
        ui.confirmSlot = 0;
        Menus_CloseByName(localClientNum, dc, zmsaverMenuName);
        return true;
    }
    for (unsigned i = 0; i < ui.slots.size(); ++i)
    {
        if (item != &ui.rows[firstSaveRow + i].item)
            continue;
        if (ui.confirmKind == ZMSaverConfirm::Delete)
        {
            ui.confirmKind = ZMSaverConfirm::None;
            ui.confirmSlot = 0;
        }
        const auto &slot = ui.slots[i];
        if (slot.state == zmsaver::SlotState::Unreadable)
        {
            ZMSaverStatus("Slot is unreadable. Press X twice to delete it.");
            return true;
        }
        const bool isSave = ui.mode == ZMSaverPopupMode::Save;
        if (!isSave && (Dvar_GetBool("onlinegame") || Dvar_GetBool("systemlink") || Dvar_GetBool("splitscreen")))
        {
            ZMSaverStatus("Loading is only available in solo Zombies.");
            return true;
        }
        const auto restoreMode = isSave ? std::nullopt : ZMSaverBestRestoreMode(slot);
        if (!isSave && !restoreMode)
            return true;
        const bool confirm = isSave ? slot.capture.has_value() : ui.inMatch;
        if (confirm && !(ui.confirmKind == ZMSaverConfirm::Action && ui.confirmSlot == i + 1))
        {
            ui.confirmKind = ZMSaverConfirm::Action;
            ui.confirmSlot = i + 1;
            ZMSaverStatus(isSave ? "Press A again to overwrite this slot." : "Press A again to leave this match and load.");
            return true;
        }
        ui.confirmKind = ZMSaverConfirm::None;
        ui.confirmSlot = 0;
        if (isSave)
        {
            const auto expected = slot.capture ? std::optional(slot.revision) : std::nullopt;
            ui.saving = G_ZMSaverQueueUiSave_SP(i + 1, expected);
            ZMSaverStatus(ui.saving ? "Saving match" : "Save unavailable");
        }
        else if (G_ZMSaverQueueUiRestore_SP(zmsaverMaps[ui.map], i + 1, *restoreMode, slot.revision, false))
        {
            Menus_CloseByName(localClientNum, dc, zmsaverMenuName);
            Menus_CloseByName(localClientNum, dc, zmsaverSettingsMenu);
            Menus_CloseByName(localClientNum, dc, "options_new_pc");
        }
        else
        {
            ZMSaverRefresh(true);
            ZMSaverStatus("Slot changed or restore unavailable");
        }
        return true;
    }
    return true;
}

static bool UI_NX_ZMSaverKey(int localClientNum, UiContext *dc, menuDef_t *menu, int key, int down)
{
    if (down && !localClientNum && menu == &zmsaverPrompt.menu)
    {
        if (key == K_BUTTON_B || key == K_ESCAPE)
        {
            UI_NX_ZMSaverClosePrompt(localClientNum, dc, false, true);
            return true;
        }
        if (key == K_BUTTON_A || key == K_ENTER)
        {
            const auto row = Menu_GetCursorItem(dc->contextIndex, menu);
            if (row >= 0 && row < menu->itemCount)
                UI_NX_ZMSaverAction(localClientNum, dc, menu->items[row], "action");
            return true;
        }
    }
    if (!down || localClientNum || menu != &zmsaverUi.menu)
        return false;
    if (zmsaverUi.saving)
        return true;
    auto &ui = zmsaverUi;
    if (key == K_ESCAPE || key == K_BUTTON_B)
    {
        if (ui.confirmKind != ZMSaverConfirm::None)
        {
            ui.confirmKind = ZMSaverConfirm::None;
            ui.confirmSlot = 0;
            ZMSaverStatus("Cancelled");
        }
        else
            Menus_CloseByName(localClientNum, dc, zmsaverMenuName);
        return true;
    }
    if (key == K_DPAD_UP || key == K_UPARROW || key == K_APAD_UP
        || key == K_DPAD_DOWN || key == K_DOWNARROW || key == K_APAD_DOWN)
    {
        ui.confirmKind = ZMSaverConfirm::None;
        ui.confirmSlot = 0;
        NX_UiMoveMenuFocus(localClientNum, dc, menu, key == K_DPAD_UP || key == K_UPARROW || key == K_APAD_UP ? -1 : 1);
        ZMSaverStatus(ZMSaverDefaultHelp());
        return true;
    }
    const int row = Menu_GetCursorItem(dc->contextIndex, menu);
    if (ui.mode == ZMSaverPopupMode::SavedGames && row == static_cast<int>(SlotMap)
        && (key == K_DPAD_LEFT || key == K_LEFTARROW || key == K_APAD_LEFT
            || key == K_DPAD_RIGHT || key == K_RIGHTARROW || key == K_APAD_RIGHT))
    {
        const bool left = key == K_DPAD_LEFT || key == K_LEFTARROW || key == K_APAD_LEFT;
        ZMSaverCycleMap(localClientNum, dc, left ? -1 : 1);
        return true;
    }
    // On Switch, nx_xinput.cpp maps physical X (top) -> XINPUT_GAMEPAD_Y (K_BUTTON_Y)
    // and physical Y (left) -> XINPUT_GAMEPAD_X (K_BUTTON_X), matching UI_NX_RunXShortcut.
    if (key == K_BUTTON_Y || key == 'x')
    {
        if (row < static_cast<int>(firstSaveRow) || row >= static_cast<int>(firstSaveRow + ui.slots.size()))
            return true;
        const unsigned slotNum = static_cast<unsigned>(row - firstSaveRow + 1);
        const auto &slot = ui.slots[slotNum - 1];
        if (slot.state == zmsaver::SlotState::Empty)
        {
            ui.confirmKind = ZMSaverConfirm::None;
            ui.confirmSlot = 0;
            ZMSaverStatus("Slot is already empty.");
            return true;
        }
        if (ui.confirmKind != ZMSaverConfirm::Delete || ui.confirmSlot != slotNum)
        {
            ui.confirmKind = ZMSaverConfirm::Delete;
            ui.confirmSlot = slotNum;
            ZMSaverStatus(va("Press X again to delete slot %02u.", slotNum));
            return true;
        }
        ui.confirmKind = ZMSaverConfirm::None;
        ui.confirmSlot = 0;
        std::string error;
        if (G_ZMSaverDeleteSlot_SP(zmsaverMaps[ui.map], slotNum, error))
        {
            ui.previewReady = false;
            ui.previewSlot = 0;
            ZMSaverRefresh(true);
            ZMSaverStatus(va("Deleted slot %02u", slotNum));
            if ((ui.rows[row].item.window.staticFlags & 0x100000) != 0)
            {
                Menu_ClearFocus(localClientNum, dc, menu);
                Menu_SetCursorItem(dc->contextIndex, menu, -1);
                NX_UiMoveMenuFocus(localClientNum, dc, menu, 1);
            }
        }
        else
            ZMSaverStatus(error.empty() ? "Could not delete slot" : error);
        return true;
    }
    if (row < 0 || row >= menu->itemCount)
        return false;
    if (key == K_BUTTON_A || key == K_ENTER)
        return UI_NX_ZMSaverAction(localClientNum, dc, menu->items[row], "action");
    return false;
}

static void UI_NX_ZMSaverDrawPreview(UiContext *dc, menuDef_t *menu)
{
    auto &ui = zmsaverUi;
    if (menu != &ui.menu || dc->contextIndex != 0 || r_glob.remoteScreenUpdateNesting)
        return;
    const int row = Menu_GetCursorItem(dc->contextIndex, menu);
    if (row < static_cast<int>(firstSaveRow) || row >= static_cast<int>(firstSaveRow + ui.slots.size()))
        return;
    const unsigned slot = row - firstSaveRow + 1;
    const auto &entry = ui.slots[slot - 1];
    if (!entry.capture)
        return;
    const auto device = R_ZMSaverThumbnailDeviceGeneration();
    if (ui.previewSlot != slot || ui.previewMap != ui.map || ui.previewRevision != entry.revision || ui.previewDevice != device)
    {
        ui.previewReady = false;
        ui.previewSlot = slot;
        ui.previewMap = ui.map;
        ui.previewRevision = entry.revision;
        ui.previewDevice = device;
        try
        {
            if (const auto pixels = G_ZMSaverReadThumbnail_SP(zmsaverMaps[ui.map], slot, entry.revision))
                ui.previewReady = R_UploadZMSaverThumbnail(*pixels);
        }
        catch (const std::exception &)
        {
            // The slot stays usable when its preview is unavailable.
        }
    }
    if (ui.previewReady && ui.previewRect.w > 0.0f && ui.previewRect.h > 0.0f)
    {
        constexpr float panelBg[]{0.02f, 0.03f, 0.04f, 0.85f};
        constexpr float panelBorder[]{1.0f, 1.0f, 1.0f, 0.25f};
        UI_FillRect(&scrPlaceView[dc->contextIndex], ui.previewRect.x - 2.0f, ui.previewRect.y - 2.0f,
            ui.previewRect.w + 4.0f, ui.previewRect.h + 4.0f,
            ui.previewRect.horzAlign, ui.previewRect.vertAlign, panelBg);
        UI_DrawRect(&scrPlaceView[dc->contextIndex], ui.previewRect.x - 2.0f, ui.previewRect.y - 2.0f,
            ui.previewRect.w + 4.0f, ui.previewRect.h + 4.0f,
            ui.previewRect.horzAlign, ui.previewRect.vertAlign, 1.0f, panelBorder);
        float x = ui.previewRect.x, y = ui.previewRect.y, w = ui.previewRect.w, h = ui.previewRect.h;
        ScrPlace_ApplyRect(&scrPlaceView[dc->contextIndex], &x, &y, &w, &h,
            ui.previewRect.horzAlign, ui.previewRect.vertAlign);
        constexpr float white[]{1, 1, 1, 1};
        R_AddCmdDrawStretchComposite(x, y, w, h, 0, 0, 1, 1, white, R_ZMSaverThumbnailImage());
    }
}

static void UI_NX_ZMSaverPaint(menuDef_t *menu)
{
    const char *menuName = menu->window.name;
    const char c0 = menuName ? menuName[0] : '\0';
    if ((c0 == 'o' || c0 == 'O') && !I_stricmp(menuName, zmsaverSettingsMenu))
    {
        const char *description = "";
        for (int i = 0; i < menu->itemCount; ++i)
        {
            const auto *item = menu->items[i];
            if (!Window_HasFocus(0, &item->window))
                continue;
            if (item->window.name && !I_stricmp(item->window.name, zmsaverSavedMatchesItem))
            {
                description = zmsaverSavedMatchesDescription;
                break;
            }
            if (!item->dvar)
                continue;
            for (const auto &option : zmsaverOptions)
                if (!I_stricmp(item->dvar, option.dvar))
                    description = option.description;
        }
        if (std::strcmp(zmsaverSettingDescription.label, description))
            ZMSaverLabel(zmsaverSettingDescription, description, false);
    }
    if ((c0 == 'p' || c0 == 'P') && !I_stricmp(menuName, "pausedmenu"))
    {
        for (int i = 0; i < menu->itemCount; ++i)
        {
            auto *item = menu->items[i];
            if (!item->window.name || I_stricmp(item->window.name, zmsaverSaveEntry))
                continue;
            const bool blocked = G_ZMSaverSaveBlocked_SP() != nullptr;
            if (blocked)
                item->window.staticFlags |= 0x100000;
            else
                item->window.staticFlags &= ~0x100000;
            item->window.foreColor[3] = blocked ? .45f : 1.0f;
            break;
        }
    }
    if (menu != &zmsaverUi.menu || !zmsaverUi.saving)
        return;
    bool busy;
    const auto status = G_ZMSaverSaveStatus_SP(busy);
    if (!busy)
    {
        zmsaverUi.saving = false;
        ZMSaverRefresh(true);
        ZMSaverStatus(status);
    }
}

static bool UI_NX_IsMenuOpenOnStack(const UiContext *dc, const char *name)
{
    if (!dc || !name)
        return false;
    for (int i = 0; i < dc->openMenuCount; ++i)
        if (dc->menuStack[i].menu && dc->menuStack[i].menu->window.name
            && !I_stricmp(dc->menuStack[i].menu->window.name, name))
            return true;
    return false;
}

static itemDef_s *UI_NX_FindItemByName(menuDef_t *menu, const char *name)
{
    if (!menu || !name)
        return nullptr;
    for (int i = 0; i < menu->itemCount; ++i)
        if (menu->items[i] && menu->items[i]->window.name && !I_stricmp(menu->items[i]->window.name, name))
            return menu->items[i];
    return nullptr;
}

static itemDef_s *UI_NX_FindLevelsZombieButton(menuDef_t *menu, unsigned targetMapIdx)
{
    if (!menu)
        return nullptr;
    for (int i = 0; i < menu->itemCount; ++i)
    {
        auto *item = menu->items[i];
        if (item && item->type == 3 && item->typeData.textDef && UI_NX_ZMSaverSoloMap(item) == targetMapIdx)
            return item;
    }
    return nullptr;
}

int __cdecl UI_SetActiveMenu(int localClientNum, uiMenuCommand_t menu);

static void UI_NX_ZMSaverAcceptTick(UiContext *dc, bool isUiDc)
{
    if (!dc || dc->contextIndex != 0 || !G_ZMSaverUiAuditActive_SP())
        return;
    static int lastStage = -1;
    static int subStep = 0;
    static int settleFrames = 0;
    static int postShotFrames = 0;
    static bool waitingShot = false;
    static int shotNextStage = 0;
    static int shotNextSubStep = 0;
    static const char *shotAdvanceDetail = nullptr;
    static unsigned stageEnteredAt = 0;

    const int stage = G_ZMSaverUiAuditStage_SP();
    if (stage <= 0)
        return;
    if (stage != lastStage)
    {
        lastStage = stage;
        subStep = 0;
        settleFrames = 0;
        postShotFrames = 0;
        waitingShot = false;
        shotNextStage = 0;
        shotNextSubStep = 0;
        shotAdvanceDetail = nullptr;
        stageEnteredAt = static_cast<unsigned>(Sys_Milliseconds());
    }
    const unsigned now = static_cast<unsigned>(Sys_Milliseconds());
    if (now - stageEnteredAt > 45000u)
    {
        G_ZMSaverUiAuditFail_SP(va("ui_audit_stage_%d_timeout", stage));
        return;
    }

    if (!isUiDc)
    {
        if (stage == 8 && G_ZMSaverUiAuditCountdownDone_SP() && !Key_IsCatcherActive(0, 16))
        {
            if (++settleFrames < 3)
                return;
            UI_SetActiveMenu(0, UIMENU_INGAME);
            G_ZMSaverUiAuditAdvance_SP(9, "ui_audit_stage8_countdown_complete");
        }
        else if (stage == 11 && subStep == 3 && G_ZMSaverUiAuditCountdownDone_SP() && !Key_IsCatcherActive(0, 16))
        {
            if (++settleFrames < 3)
                return;
            Dvar_SetBoolByName("zmsaver_load_countdown", false);
            UI_SetActiveMenu(0, UIMENU_INGAME);
            G_ZMSaverUiAuditAdvance_SP(12, "ui_audit_stage11_ingame_reload");
        }
        else if (stage == 12 && subStep == 0 && !Key_IsCatcherActive(0, 16))
        {
            if (++settleFrames < 3)
                return;
            Dvar_SetBoolByName("zmsaver_load_countdown", false);
            UI_SetActiveMenu(0, UIMENU_INGAME);
            settleFrames = 0;
        }
        else if (stage == 12 && subStep == 2 && G_ZMSaverUiAuditCountdownDone_SP() && !Key_IsCatcherActive(0, 16))
        {
            if (++settleFrames < 3)
                return;
            Dvar_SetBoolByName("zmsaver_load_countdown", true);
            G_ZMSaverUiAuditAdvance_SP(99, "ui_audit_complete");
        }
        return;
    }

    if (waitingShot)
    {
        if (R_ZMSaverAuditShotPending())
            return;
        if (++postShotFrames < 2)
            return;
        waitingShot = false;
        settleFrames = 0;
        postShotFrames = 0;
        if (shotNextStage > 0)
            G_ZMSaverUiAuditAdvance_SP(shotNextStage, shotAdvanceDetail);
        else
            subStep = shotNextSubStep;
        return;
    }

    const auto requestShotAndAdvance = [&](const char *filename, int nextStage, int nextSub, const char *detail) {
        const auto path = G_ZMSaverAuditShotPath_SP(filename);
        if (path.empty())
        {
            G_ZMSaverUiAuditFail_SP("ui_audit_empty_shot_path");
            return;
        }
        R_RequestZMSaverAuditShot(path.c_str());
        waitingShot = true;
        postShotFrames = 0;
        shotNextStage = nextStage;
        shotNextSubStep = nextSub;
        shotAdvanceDetail = detail;
    };

    const auto targetMap = G_ZMSaverUiAuditMap_SP();
    const auto mapIt = std::find(zmsaverMaps.begin(), zmsaverMaps.end(), targetMap);
    const unsigned targetMapIdx = mapIt != zmsaverMaps.end() ? static_cast<unsigned>(mapIt - zmsaverMaps.begin()) : 0u;

    switch (stage)
    {
    case 1:
    {
        if (!Com_IsMenuLevel(nullptr) || dc->openMenuCount <= 0)
            return;
        if (UI_NX_IsMenuOpenOnStack(dc, "main_lockout"))
        {
            if (auto *lockout = Menus_FindByName(dc, "main_lockout"))
                NX_UiHandleTitleKey(0, dc, lockout, K_BUTTON_A, 1);
            settleFrames = 0;
            return;
        }
        if (!UI_NX_IsMenuOpenOnStack(dc, "main_text"))
        {
            Menus_OpenByName(0, dc, "main_text");
            settleFrames = 0;
            return;
        }
        if (!UI_NX_IsMenuOpenOnStack(dc, "options_new_pc"))
        {
            if (++settleFrames < 15)
                return;
            Menus_OpenByName(0, dc, "options_new_pc");
            settleFrames = 0;
            return;
        }
        auto *menu = Menus_FindByName(dc, "options_new_pc");
        auto *tab = UI_NX_FindItemByName(menu, settingsZMSaverItem);
        if (!tab)
        {
            G_ZMSaverUiAuditFail_SP("missing_nx_settings_zmsaver");
            return;
        }
        if (!Window_HasFocus(0, &tab->window))
        {
            Item_SetFocus(0, dc, tab, tab->window.rectClient.x + 1.0f, tab->window.rectClient.y + 1.0f);
            settleFrames = 0;
            return;
        }
        if (++settleFrames < 8)
            return;
        requestShotAndAdvance("01_settings_tab.tga", 2, 0, "ui_audit_stage1_options_tab");
        return;
    }
    case 2:
    {
        if (subStep == 0)
        {
            if (!UI_NX_IsMenuOpenOnStack(dc, zmsaverSettingsMenu))
            {
                Menus_CloseByName(0, dc, "options_new_pc");
                Menus_OpenByName(0, dc, zmsaverSettingsMenu);
                settleFrames = 0;
                return;
            }
            auto *menu = Menus_FindByName(dc, zmsaverSettingsMenu);
            if (++settleFrames == 2)
            {
                for (const auto &opt : zmsaverOptions)
                {
                    const bool orig = Dvar_GetBool(opt.dvar);
                    Dvar_SetBoolByName(opt.dvar, !orig);
                    Dvar_SetBoolByName(opt.dvar, orig);
                }
                Dvar_SetBoolByName("zmsaver_autocapture", false);
                Dvar_SetBoolByName("zmsaver_reset_box_hits", false);
                Dvar_SetBoolByName("zmsaver_load_countdown", true);
                auto *savedMatches = UI_NX_FindItemByName(menu, zmsaverSavedMatchesItem);
                if (!savedMatches || savedMatches->type != 3 || savedMatches->dvar != nullptr
                    || !savedMatches->typeData.textDef || !savedMatches->typeData.textDef->text
                    || savedMatches->typeData.textDef->text[0] != '\0')
                {
                    G_ZMSaverUiAuditFail_SP("stage2_saved_matches_option_invalid");
                    return;
                }
                if (auto *optItem = NX_UiFindItemByDvar(menu, "zmsaver_autocapture"))
                    Item_SetFocus(0, dc, optItem, optItem->window.rectClient.x + 1.0f, optItem->window.rectClient.y + 1.0f);
                return;
            }
            if (settleFrames < 6)
                return;
            requestShotAndAdvance("02_options_zmsaver.tga", 0, 1, nullptr);
            return;
        }
        if (subStep == 1)
        {
            auto *menu = Menus_FindByName(dc, zmsaverSettingsMenu);
            auto *savedMatches = UI_NX_FindItemByName(menu, zmsaverSavedMatchesItem);
            if (!savedMatches)
            {
                G_ZMSaverUiAuditFail_SP("stage2_missing_saved_matches");
                return;
            }
            if (!Window_HasFocus(0, &savedMatches->window))
            {
                Item_SetFocus(0, dc, savedMatches, savedMatches->window.rectClient.x + 1.0f, savedMatches->window.rectClient.y + 1.0f);
                settleFrames = 0;
                return;
            }
            if (++settleFrames < 5)
                return;
            requestShotAndAdvance("02b_options_zmsaver_saved_matches.tga", 0, 2, nullptr);
            return;
        }
        if (subStep == 2)
        {
            auto *menu = Menus_FindByName(dc, zmsaverSettingsMenu);
            auto *savedMatches = UI_NX_FindItemByName(menu, zmsaverSavedMatchesItem);
            if (!savedMatches || !UI_NX_ZMSaverAction(0, dc, savedMatches, "action")
                || !UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName)
                || zmsaverUi.mode != ZMSaverPopupMode::SavedGames
                || std::strcmp(zmsaverUi.rows[SlotTitle].label, "Saved Games") != 0
                || Menu_GetCursorItem(0, &zmsaverUi.menu) != static_cast<int>(SlotMap))
            {
                G_ZMSaverUiAuditFail_SP("stage2_saved_games_open_failed");
                return;
            }
            subStep = 3;
            settleFrames = 0;
            return;
        }
        if (subStep == 3)
        {
            if (++settleFrames < 5)
                return;
            requestShotAndAdvance("02c_saved_games_map_focus.tga", 0, 4, nullptr);
            return;
        }
        if (subStep == 4)
        {
            const unsigned expectedCycleMap = targetMapIdx == 0u ? 1u : targetMapIdx;
            const unsigned steps = targetMapIdx == 0u ? 1u : targetMapIdx;
            for (unsigned s = 0; s < steps; ++s)
                UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_DPAD_RIGHT, 1);
            if (zmsaverUi.map != expectedCycleMap)
            {
                G_ZMSaverUiAuditFail_SP("stage2_saved_games_map_cycle_failed");
                return;
            }
            subStep = 5;
            settleFrames = 0;
            return;
        }
        if (subStep == 5)
        {
            if (++settleFrames < 5)
                return;
            requestShotAndAdvance("02d_saved_games_cycled.tga", 0, 6, nullptr);
            return;
        }
        if (subStep == 6)
        {
            if (zmsaverUi.map != targetMapIdx)
                UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_DPAD_LEFT, 1);
            if (zmsaverUi.map != targetMapIdx || zmsaverUi.slots[2].state != zmsaver::SlotState::Unreadable)
            {
                G_ZMSaverUiAuditFail_SP("stage2_saved_games_target_or_unreadable_missing");
                return;
            }
            auto *slot3 = &zmsaverUi.rows[firstSaveRow + 2].item;
            Item_SetFocus(0, dc, slot3, slot3->window.rectClient.x + 1.0f, slot3->window.rectClient.y + 1.0f);
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_X, 1);
            if (zmsaverUi.confirmKind != ZMSaverConfirm::None)
            {
                G_ZMSaverUiAuditFail_SP("stage2_y_button_must_not_delete");
                return;
            }
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_Y, 1);
            if (zmsaverUi.confirmKind != ZMSaverConfirm::Delete || zmsaverUi.confirmSlot != 3u)
            {
                G_ZMSaverUiAuditFail_SP("stage2_delete_confirm_did_not_arm");
                return;
            }
            subStep = 7;
            settleFrames = 0;
            return;
        }
        if (subStep == 7)
        {
            if (++settleFrames < 5)
                return;
            requestShotAndAdvance("02e_saved_games_delete_confirm.tga", 0, 8, nullptr);
            return;
        }
        if (subStep == 8)
        {
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_B, 1);
            if (zmsaverUi.confirmKind != ZMSaverConfirm::None || !UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName))
            {
                G_ZMSaverUiAuditFail_SP("stage2_delete_cancel_failed");
                return;
            }
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_Y, 1);
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_Y, 1);
            if (zmsaverUi.slots[2].state != zmsaver::SlotState::Empty
                || Menu_GetCursorItem(0, &zmsaverUi.menu) == static_cast<int>(firstSaveRow + 2))
            {
                G_ZMSaverUiAuditFail_SP("stage2_delete_slot3_failed");
                return;
            }
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_B, 1);
            if (UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName))
            {
                G_ZMSaverUiAuditFail_SP("stage2_saved_games_close_failed");
                return;
            }
            G_ZMSaverUiAuditAdvance_SP(3, "ui_audit_stage2_options_zmsaver");
            return;
        }
        return;
    }
    case 3:
    {
        Menus_CloseByName(0, dc, zmsaverSettingsMenu);
        if (!UI_NX_IsMenuOpenOnStack(dc, zmsaverPromptName))
        {
            if (!UI_NX_IsMenuOpenOnStack(dc, "levels_zombie"))
            {
                Menus_OpenByName(0, dc, "levels_zombie");
                settleFrames = 0;
                return;
            }
            if (++settleFrames < 3)
                return;
            auto *levelsMenu = Menus_FindByName(dc, "levels_zombie");
            auto *btn = UI_NX_FindLevelsZombieButton(levelsMenu, targetMapIdx);
            if (!btn)
            {
                G_ZMSaverUiAuditFail_SP("missing_levels_zombie_map_btn");
                return;
            }
            UI_NX_ZMSaverAction(0, dc, btn, "action");
            if (!UI_NX_IsMenuOpenOnStack(dc, zmsaverPromptName))
            {
                G_ZMSaverUiAuditFail_SP("load_prompt_did_not_open");
                return;
            }
            settleFrames = 0;
            return;
        }
        if (++settleFrames < 4)
            return;
        requestShotAndAdvance("03_load_prompt.tga", 4, 0, "ui_audit_stage3_load_prompt");
        return;
    }
    case 4:
    {
        if (subStep == 0)
        {
            UI_NX_ZMSaverKey(0, dc, &zmsaverPrompt.menu, K_BUTTON_B, 1);
            if (UI_NX_IsMenuOpenOnStack(dc, zmsaverPromptName) || zmsaverPrompt.stockAction != nullptr)
            {
                G_ZMSaverUiAuditFail_SP("prompt_b_did_not_close");
                return;
            }
            subStep = 1;
            return;
        }
        if (subStep == 1)
        {
            auto *levelsMenu = Menus_FindByName(dc, "levels_zombie");
            auto *btn = UI_NX_FindLevelsZombieButton(levelsMenu, targetMapIdx);
            if (!btn || !UI_NX_ZMSaverAction(0, dc, btn, "action") || !zmsaverPrompt.yes)
            {
                G_ZMSaverUiAuditFail_SP("prompt_reopen_failed");
                return;
            }
            subStep = 2;
            return;
        }
        if (subStep == 2)
        {
            UI_NX_ZMSaverAction(0, dc, zmsaverPrompt.yes, "action");
            if (!UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName) || zmsaverUi.mode != ZMSaverPopupMode::Load)
            {
                G_ZMSaverUiAuditFail_SP("prompt_yes_did_not_open_slots");
                return;
            }
            G_ZMSaverUiAuditAdvance_SP(5, "ui_audit_stage4_prompt_yes");
            return;
        }
        return;
    }
    case 5:
    {
        if (!UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName) || zmsaverUi.mode != ZMSaverPopupMode::Load)
        {
            G_ZMSaverUiAuditFail_SP("stage5_slots_menu_missing");
            return;
        }
        auto *slot1 = &zmsaverUi.rows[firstSaveRow].item;
        if (Menu_GetCursorItem(0, &zmsaverUi.menu) != static_cast<int>(firstSaveRow))
        {
            Item_SetFocus(0, dc, slot1, slot1->window.rectClient.x + 1.0f, slot1->window.rectClient.y + 1.0f);
            settleFrames = 0;
            return;
        }
        if (++settleFrames < 6)
            return;
        if (!zmsaverUi.slots[1].recovered || zmsaverUi.slots[1].state != zmsaver::SlotState::Valid
            || zmsaverUi.slots[2].state != zmsaver::SlotState::Empty || !zmsaverUi.previewReady)
        {
            G_ZMSaverUiAuditFail_SP("stage5_slot_states_or_preview_invalid");
            return;
        }
        requestShotAndAdvance("04_mainmenu_load_slots.tga", 6, 0, "ui_audit_stage5_mainmenu_slots");
        return;
    }
    case 6:
    {
        if (subStep == 0)
        {
            auto *slot2 = &zmsaverUi.rows[firstSaveRow + 1].item;
            Item_SetFocus(0, dc, slot2, slot2->window.rectClient.x + 1.0f, slot2->window.rectClient.y + 1.0f);
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_Y, 1);
            if (zmsaverUi.confirmKind != ZMSaverConfirm::Delete || zmsaverUi.confirmSlot != 2u)
            {
                G_ZMSaverUiAuditFail_SP("stage6_load_delete_confirm_invalid");
                return;
            }
            subStep = 1;
            settleFrames = 0;
            return;
        }
        if (++settleFrames < 6)
            return;
        requestShotAndAdvance("05_load_delete_confirm.tga", 7, 0, "ui_audit_stage6_load_delete_confirm");
        return;
    }
    case 7:
    {
        UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_B, 1);
        if (zmsaverUi.confirmKind != ZMSaverConfirm::None || zmsaverUi.slots[1].state != zmsaver::SlotState::Valid)
        {
            G_ZMSaverUiAuditFail_SP("stage7_delete_cancel_failed");
            return;
        }
        auto *slot1 = &zmsaverUi.rows[firstSaveRow].item;
        Item_SetFocus(0, dc, slot1, slot1->window.rectClient.x + 1.0f, slot1->window.rectClient.y + 1.0f);
        UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_A, 1);
        G_ZMSaverUiAuditAdvance_SP(8, "ui_audit_stage7_load_queued");
        return;
    }
    case 8:
    {
        if (!G_ZMSaverUiAuditCountdownDone_SP())
            return;
        if (++settleFrames < 3)
            return;
        UI_SetActiveMenu(0, UIMENU_INGAME);
        G_ZMSaverUiAuditAdvance_SP(9, "ui_audit_stage8_countdown_complete");
        return;
    }
    case 9:
    {
        if (subStep <= 1)
        {
            if (!UI_NX_IsMenuOpenOnStack(dc, "pausedmenu"))
            {
                if (++settleFrames > 30)
                {
                    UI_SetActiveMenu(0, UIMENU_INGAME);
                    settleFrames = 0;
                }
                return;
            }
            auto *paused = Menus_FindByName(dc, "pausedmenu");
            if (subStep == 0)
            {
                auto *saveBtn = UI_NX_FindItemByName(paused, zmsaverSaveEntry);
                if (!saveBtn)
                {
                    G_ZMSaverUiAuditFail_SP("stage9_missing_pause_save_btn");
                    return;
                }
                if (!Window_HasFocus(0, &saveBtn->window))
                {
                    Item_SetFocus(0, dc, saveBtn, saveBtn->window.rectClient.x + 1.0f, saveBtn->window.rectClient.y + 1.0f);
                    settleFrames = 0;
                    return;
                }
                if (++settleFrames < 4)
                    return;
                requestShotAndAdvance("07_pause_save_focus.tga", 0, 1, nullptr);
                return;
            }
            auto *loadBtn = UI_NX_FindItemByName(paused, zmsaverLoadEntry);
            if (!loadBtn)
            {
                G_ZMSaverUiAuditFail_SP("stage9_missing_pause_load_btn");
                return;
            }
            if (!Window_HasFocus(0, &loadBtn->window))
            {
                Item_SetFocus(0, dc, loadBtn, loadBtn->window.rectClient.x + 1.0f, loadBtn->window.rectClient.y + 1.0f);
                settleFrames = 0;
                return;
            }
            if (++settleFrames < 4)
                return;
            requestShotAndAdvance("08_pause_load_focus.tga", 0, 2, nullptr);
            return;
        }
        if (subStep == 2)
        {
            auto *paused = Menus_FindByName(dc, "pausedmenu");
            itemDef_s *settingsBtn = nullptr;
            for (int i = 0; paused && i < paused->itemCount; ++i)
            {
                if (NX_UiItemHasActionCommand(paused->items[i], "options_new_pc"))
                {
                    settingsBtn = paused->items[i];
                    break;
                }
            }
            if (!settingsBtn)
            {
                G_ZMSaverUiAuditFail_SP("stage9_missing_pause_settings_btn");
                return;
            }
            Item_Action(0, dc, settingsBtn);
            subStep = 3;
            settleFrames = 0;
            return;
        }
        if (subStep == 3)
        {
            if (!UI_NX_IsMenuOpenOnStack(dc, "options_new_pc"))
            {
                if (++settleFrames > 60)
                    G_ZMSaverUiAuditFail_SP("stage9_ingame_options_new_pc_did_not_open");
                return;
            }
            auto *optionsRoot = Menus_FindByName(dc, "options_new_pc");
            auto *zmTab = optionsRoot ? UI_NX_FindItemByName(optionsRoot, settingsZMSaverItem) : nullptr;
            if (!zmTab)
            {
                G_ZMSaverUiAuditFail_SP("stage9_ingame_missing_zmsaver_tab");
                return;
            }
            if (!Window_HasFocus(0, &zmTab->window))
            {
                Item_SetFocus(0, dc, zmTab, zmTab->window.rectClient.x + 1.0f, zmTab->window.rectClient.y + 1.0f);
                settleFrames = 0;
                return;
            }
            if (++settleFrames < 4)
                return;
            requestShotAndAdvance("08a_ingame_options_new_pc.tga", 0, 4, nullptr);
            return;
        }
        if (subStep == 4)
        {
            auto *optionsRoot = Menus_FindByName(dc, "options_new_pc");
            if (!optionsRoot)
            {
                G_ZMSaverUiAuditFail_SP("stage9_ingame_options_new_pc_lost");
                return;
            }
            Menu_HandleKey(0, dc, optionsRoot, K_BUTTON_A, 1);
            subStep = 5;
            settleFrames = 0;
            return;
        }
        if (subStep == 5)
        {
            if (++settleFrames < 5)
                return;
            if (!UI_NX_IsMenuOpenOnStack(dc, zmsaverSettingsMenu))
            {
                G_ZMSaverUiAuditFail_SP("stage9_ingame_options_zmsaver_did_not_open");
                return;
            }
            auto *bg = Menus_FindByName(dc, "pausedbkgnd");
            if (!bg || !Window_IsVisible(0, &bg->window))
            {
                G_ZMSaverUiAuditFail_SP("stage9_ingame_zmsaver_missing_pausedbkgnd");
                return;
            }
            requestShotAndAdvance("08b_ingame_options_zmsaver.tga", 0, 6, nullptr);
            return;
        }
        if (subStep == 6)
        {
            auto *zmMenu = Menus_FindByName(dc, zmsaverSettingsMenu);
            if (!zmMenu)
            {
                G_ZMSaverUiAuditFail_SP("stage9_ingame_zmsaver_menu_lost");
                return;
            }
            Menu_HandleKey(0, dc, zmMenu, K_ESCAPE, 1);
            subStep = 7;
            settleFrames = 0;
            return;
        }
        if (subStep == 7)
        {
            if (++settleFrames < 5)
                return;
            if (!UI_NX_IsMenuOpenOnStack(dc, "pausedmenu"))
            {
                G_ZMSaverUiAuditFail_SP("stage9_ingame_zmsaver_esc_did_not_reopen_pause");
                return;
            }
            auto *bg = Menus_FindByName(dc, "pausedbkgnd");
            if (!bg || !Window_IsVisible(0, &bg->window))
            {
                G_ZMSaverUiAuditFail_SP("stage9_ingame_pause_after_zmsaver_missing_pausedbkgnd");
                return;
            }
            requestShotAndAdvance("08c_ingame_pause_after_zmsaver.tga", 10, 0, "ui_audit_stage9_pause_focus");
            return;
        }
        return;
    }
    case 10:
    {
        auto *paused = Menus_FindByName(dc, "pausedmenu");
        if (subStep == 0)
        {
            if (!UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName))
            {
                auto *saveBtn = UI_NX_FindItemByName(paused, zmsaverSaveEntry);
                if (!saveBtn || !UI_NX_ZMSaverAction(0, dc, saveBtn, "action") || zmsaverUi.mode != ZMSaverPopupMode::Save)
                {
                    G_ZMSaverUiAuditFail_SP("stage10_open_save_menu_failed");
                    return;
                }
                settleFrames = 0;
                return;
            }
            auto *slot1 = &zmsaverUi.rows[firstSaveRow].item;
            if (Menu_GetCursorItem(0, &zmsaverUi.menu) != static_cast<int>(firstSaveRow))
            {
                Item_SetFocus(0, dc, slot1, slot1->window.rectClient.x + 1.0f, slot1->window.rectClient.y + 1.0f);
                settleFrames = 0;
                return;
            }
            if (++settleFrames < 6)
                return;
            requestShotAndAdvance("09_ingame_save_slots.tga", 0, 1, nullptr);
            return;
        }
        if (subStep == 1)
        {
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_Y, 1);
            if (zmsaverUi.confirmKind != ZMSaverConfirm::Delete || zmsaverUi.confirmSlot != 1u)
            {
                G_ZMSaverUiAuditFail_SP("stage10_delete_confirm_did_not_arm");
                return;
            }
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_B, 1);
            if (zmsaverUi.confirmKind != ZMSaverConfirm::None || !UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName))
            {
                G_ZMSaverUiAuditFail_SP("stage10_delete_cancel_failed");
                return;
            }
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_A, 1);
            if (zmsaverUi.confirmKind != ZMSaverConfirm::Action || zmsaverUi.confirmSlot != 1u)
            {
                G_ZMSaverUiAuditFail_SP("stage10_overwrite_confirm_did_not_arm");
                return;
            }
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_B, 1);
            if (zmsaverUi.confirmKind != ZMSaverConfirm::None || !UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName))
            {
                G_ZMSaverUiAuditFail_SP("stage10_b_cancel_failed");
                return;
            }
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_A, 1);
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_A, 1);
            subStep = 2;
            return;
        }
        if (subStep == 2)
        {
            if (zmsaverUi.saving)
                return;
            if (!zmsaverUi.slots[0].capture || zmsaverUi.slots[0].revision.generation < 3)
            {
                G_ZMSaverUiAuditFail_SP("stage10_gen3_save_not_refreshed");
                return;
            }
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_B, 1);
            G_ZMSaverUiAuditAdvance_SP(11, "ui_audit_stage10_ingame_save");
            return;
        }
        return;
    }
    case 11:
    {
        auto *paused = Menus_FindByName(dc, "pausedmenu");
        if (subStep == 0)
        {
            if (!UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName))
            {
                auto *loadBtn = UI_NX_FindItemByName(paused, zmsaverLoadEntry);
                if (!loadBtn || !UI_NX_ZMSaverAction(0, dc, loadBtn, "action") || zmsaverUi.mode != ZMSaverPopupMode::Load)
                {
                    G_ZMSaverUiAuditFail_SP("stage11_open_load_menu_failed");
                    return;
                }
                settleFrames = 0;
                return;
            }
            auto *slot1 = &zmsaverUi.rows[firstSaveRow].item;
            Item_SetFocus(0, dc, slot1, slot1->window.rectClient.x + 1.0f, slot1->window.rectClient.y + 1.0f);
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_A, 1);
            if (zmsaverUi.confirmKind != ZMSaverConfirm::Action || zmsaverUi.confirmSlot != 1u)
            {
                G_ZMSaverUiAuditFail_SP("stage11_load_confirm_did_not_arm");
                return;
            }
            settleFrames = 0;
            subStep = 1;
            return;
        }
        if (subStep == 1)
        {
            if (++settleFrames < 4)
                return;
            requestShotAndAdvance("10_ingame_load_confirm.tga", 0, 2, nullptr);
            return;
        }
        if (subStep == 2)
        {
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_A, 1);
            subStep = 3;
            return;
        }
        if (subStep == 3)
        {
            if (!G_ZMSaverUiAuditCountdownDone_SP())
                return;
            if (++settleFrames < 3)
                return;
            G_ZMSaverUiAuditAdvance_SP(12, "ui_audit_stage11_ingame_reload");
            return;
        }
        return;
    }
    case 12:
    {
        if (subStep == 0)
        {
            if (!UI_NX_IsMenuOpenOnStack(dc, "pausedmenu"))
            {
                if (++settleFrames > 30)
                {
                    UI_SetActiveMenu(0, UIMENU_INGAME);
                    settleFrames = 0;
                }
                return;
            }
            Dvar_SetBoolByName("zmsaver_load_countdown", false);
            auto *paused = Menus_FindByName(dc, "pausedmenu");
            auto *loadBtn = UI_NX_FindItemByName(paused, zmsaverLoadEntry);
            if (!loadBtn || !UI_NX_ZMSaverAction(0, dc, loadBtn, "action") || zmsaverUi.mode != ZMSaverPopupMode::Load)
            {
                G_ZMSaverUiAuditFail_SP("stage12_open_load_menu_failed");
                return;
            }
            subStep = 1;
            settleFrames = 0;
            return;
        }
        if (subStep == 1)
        {
            if (!UI_NX_IsMenuOpenOnStack(dc, zmsaverMenuName) || zmsaverUi.mode != ZMSaverPopupMode::Load)
            {
                G_ZMSaverUiAuditFail_SP("stage12_slots_menu_missing");
                return;
            }
            auto *slot1 = &zmsaverUi.rows[firstSaveRow].item;
            Item_SetFocus(0, dc, slot1, slot1->window.rectClient.x + 1.0f, slot1->window.rectClient.y + 1.0f);
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_A, 1);
            UI_NX_ZMSaverKey(0, dc, &zmsaverUi.menu, K_BUTTON_A, 1);
            subStep = 2;
            settleFrames = 0;
            return;
        }
        if (subStep == 2)
        {
            if (!G_ZMSaverUiAuditCountdownDone_SP())
                return;
            Dvar_SetBoolByName("zmsaver_load_countdown", true);
            G_ZMSaverUiAuditAdvance_SP(99, "ui_audit_complete");
            return;
        }
        return;
    }
    default:
        return;
    }
}
static void UI_NX_AddZMSaverOptions(menuDef_t *menu)
{
    itemDef_s *hud = NX_UiFindItemByDvar(menu, "hud_enable");
    if (!hud || hud->type != 10)
        return;
    constexpr int rowItems = 5;
    const int last = static_cast<int>(std::find(menu->items, menu->items + menu->itemCount, hud) - menu->items);
    if (last < rowItems - 1)
        return;

    const rectDef_s &row = hud->window.rectClient;
    for (int i = last - rowItems + 1; i < last; ++i)
    {
        const itemDef_s *layer = menu->items[i];
        const rectDef_s &rect = layer->window.rectClient;
        if (layer->type > 1 || rect.x != row.x || rect.y != row.y
            || rect.horzAlign != row.horzAlign || rect.vertAlign != row.vertAlign)
            return;
    }

    static multiDef_s values = [] {
        multiDef_s choices{};
        choices.dvarList[0] = "Off";
        choices.dvarList[1] = "On";
        choices.dvarValue[1] = 1.0f;
        choices.count = 2;
        return choices;
    }();
    itemDef_s *added[(ARRAY_COUNT(zmsaverOptions) + 1) * rowItems];
    int count = 0;
    for (const auto &setting : zmsaverOptions)
    {
        const float dy = (count / rowItems) * (row.h + 2.0f);
        for (int i = last - rowItems + 1; i <= last; ++i)
        {
            const itemDef_s *src = menu->items[i];
            const bool control = src == hud;
            const bool highlight = !control && src->visibleExp.numRpn != hud->visibleExp.numRpn;
            itemDef_s *item = NX_UiCloneItem(menu, src,
                control ? setting.dvar : highlight ? setting.highlight : "zmsaver_setting_row", dy, control);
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
                    focus->focusTypeData.multi = &values;
                    text->textTypeData.focusItemDef = focus;
                    item->dvar = setting.dvar;
                }
            }
            added[count++] = item;
        }
    }
    {
        const float dy = (count / rowItems) * (row.h + 2.0f);
        for (int i = last - rowItems + 1; i <= last; ++i)
        {
            const itemDef_s *src = menu->items[i];
            const bool control = src == hud;
            const bool highlight = !control && src->visibleExp.numRpn != hud->visibleExp.numRpn;
            itemDef_s *item = NX_UiCloneItem(menu, src,
                control ? zmsaverSavedMatchesItem : highlight ? zmsaverSavedMatchesHighlight : "zmsaver_setting_row", dy, control);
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
                text->text = control ? "" : "Saved Matches";
                if (control)
                {
                    auto *focus = static_cast<focusItemDef_s *>(NX_UiMenuAlloc(menu, sizeof(focusItemDef_s)));
                    if (!focus)
                        return;
                    memset(focus, 0, sizeof(*focus));
                    text->textTypeData.focusItemDef = focus;
                    item->type = 3;
                    item->dataType = 3;
                    item->dvar = nullptr;
                    static GenericEventScript playClick{.action = "play uin_navigation_click ;"};
                    static GenericEventScript playFocus{.action = "play uin_navigation_over ;"};
                    static GenericEventScript leaveScript{.action = ""};
                    static GenericEventHandler leave{"leavefocus", &leaveScript, nullptr};
                    static GenericEventHandler onFocus{"onFocus", &playFocus, &leave};
                    static GenericEventHandler action{"action", &playClick, &onFocus};
                    item->onEvent = &action;
                }
            }
            added[count++] = item;
        }
    }
    const int newCount = menu->itemCount + count;
    auto **items = static_cast<itemDef_s **>(NX_UiMenuAlloc(menu, newCount * sizeof(*menu->items)));
    if (!items)
        return;
    std::copy_n(menu->items, last + 1, items);
    std::copy_n(added, count, items + last + 1);
    std::copy(menu->items + last + 1, menu->items + menu->itemCount, items + last + 1 + count);
    menu->items = items;
    menu->itemCount = newCount;
}

static void UI_NX_CreateZMSaverSettings(UiContext *dc)
{
    if (!dc || dc->contextIndex || Menus_FindByName(dc, zmsaverSettingsMenu)
        || dc->menuCount >= static_cast<int>(std::size(dc->Menus)))
        return;
    auto *game = Menus_FindByName(dc, "options_game");
    auto *hud = game ? NX_UiFindItemByDvar(game, "hud_enable") : nullptr;
    if (!hud)
        return;
    const auto seed = std::find(game->items, game->items + game->itemCount, hud);
    if (seed < game->items + 4)
        return;
    static menuDef_t page;
    NX_UiFreeMenuAllocations(&page);
    page = *game;
    page.window.name = zmsaverSettingsMenu;
    static GenericEventScript zmsaverOnOpen{
        .action = "setdvar invite_visible \"0\" ; setdvar ui_showOnlineOfflineButton \"0\" ; "
                  "setLocalVarBool ui_hideBack 1 ; setLocalVarBool ui_inOverlay 1 ; "
                  "showMenu \"pausedbkgnd\" ; activateBlur ;"
    };
    static GenericEventScript zmsaverOnClose{
        .action = "setdvar invite_visible \"1\" ; setLocalVarBool ui_hideBack 0 ; "
                  "hideMenu \"pausedbkgnd\" ; deactivateBlur ; execNow \"updategamerprofile\" ;"
    };
    static GenericEventScript zmsaverOnEsc{
        .action = "setLocalVarBool ui_inOverlay 0 ; setdvar ui_showOnlineOfflineButton \"1\" ; "
                  "close blackout_3d_tv ; close self ; open \"pausedmenu\" ;"
    };
    static GenericEventHandler zmsaverEscHandler{"onESC", &zmsaverOnEsc, nullptr};
    static GenericEventHandler zmsaverCloseHandler{"onClose", &zmsaverOnClose, &zmsaverEscHandler};
    static GenericEventHandler zmsaverOpenHandler{"onOpen", &zmsaverOnOpen, &zmsaverCloseHandler};
    page.onEvent = &zmsaverOpenHandler;
    page.onKey = nullptr;
    page.cursorItem[0] = -1;
    page.itemCount = 0;
    page.items = static_cast<itemDef_s **>(NX_UiMenuAlloc(&page, (game->itemCount + 1) * sizeof(itemDef_s *)));
    if (!page.items)
        return;
    const auto bounds = hud->window.rectClient;
    for (auto **at = game->items; at != game->items + game->itemCount; ++at)
    {
        const auto &row = (*at)->window.rectClient;
        const bool sameColumn = row.x == bounds.x && row.horzAlign == bounds.horzAlign && row.vertAlign == bounds.vertAlign;
        if ((at < seed - 4 || at > seed) && sameColumn && row.y >= bounds.y)
            continue;
        auto *item = NX_UiCloneItem(&page, *at, (*at)->window.name, 0, false);
        if (!item)
            return;
        item->onEvent = (*at)->onEvent;
        item->rectExpData = (*at)->rectExpData;
        auto *label = Item_GetTextDef(item);
        const auto *text = NX_UiMenuTextReference(label);
        if (text && sameColumn && row.y < bounds.y
            && (!I_stricmp(text, "@PATCH_GAME_CAPS") || !I_stricmp(text, "@MENU_GAME_CAPS")))
        {
            label->text = "ZMSaver";
            label->textExpData = nullptr;
        }
        page.items[page.itemCount++] = item;
    }
    UI_NX_AddZMSaverOptions(&page);
    if (!NX_UiFindItemByDvar(&page, "zmsaver_autocapture"))
        return;
    const auto templateHud = std::find(page.items, page.items + page.itemCount, NX_UiFindItemByDvar(&page, "hud_enable"));
    std::copy(templateHud + 1, page.items + page.itemCount, templateHud - 4);
    page.itemCount -= 5;
    zmsaverSettingDescription = {};
    ZMSaverTextRow(zmsaverSettingDescription, &page, "zmsaver_option_description", "",
        hud->typeData.textDef->fontEnum, bounds.x, bounds.y + 94.0f, bounds.w, 36, false);
    auto &descriptionWindow = zmsaverSettingDescription.item.window;
    descriptionWindow.rect.horzAlign = descriptionWindow.rectClient.horzAlign = bounds.horzAlign;
    descriptionWindow.rect.vertAlign = descriptionWindow.rectClient.vertAlign = bounds.vertAlign;
    descriptionWindow.staticFlags |= 0x800000; // WINDOW_AUTOWRAPPED
    zmsaverSettingDescription.text.textaligny = 0.0f;
    zmsaverSettingDescription.text.textscale = .22f;
    auto **extended = static_cast<itemDef_s **>(NX_UiMenuAlloc(&page, (page.itemCount + 1) * sizeof(itemDef_s *)));
    if (!extended)
        return;
    std::copy_n(page.items, page.itemCount, extended);
    extended[page.itemCount++] = &zmsaverSettingDescription.item;
    page.items = extended;
    dc->Menus[dc->menuCount++] = &page;
}


bool ZMSaverUi_IsHiddenHighlight(const itemDef_s *item, const char **outChoiceName)
{
    if (!item || !item->window.name || !item->parent)
        return false;
    const char *name = item->window.name;
    if ((name[0] | 32) != 'z')
        return false;
    for (const auto &option : zmsaverOptions)
    {
        if (!I_stricmp(name, option.highlight))
        {
            if (outChoiceName) *outChoiceName = option.dvar;
            return true;
        }
    }
    if (!I_stricmp(name, zmsaverSavedMatchesHighlight))
    {
        if (outChoiceName) *outChoiceName = zmsaverSavedMatchesItem;
        return true;
    }
    return false;
}

bool ZMSaverUi_IsCustomSettingsPage(const menuDef_t *menu)
{
    return menu && menu->window.name && !I_stricmp(menu->window.name, zmsaverSettingsMenu);
}

bool ZMSaverUi_IsCustomSettingsRow(const itemDef_s *item)
{
    return item && item->window.name && !I_stricmp(item->window.name, zmsaverSavedMatchesItem);
}

bool ZMSaverUi_IsSyntheticCategory(const itemDef_s *item)
{
    return item && item->window.name && !I_stricmp(item->window.name, settingsZMSaverItem);
}

void ZMSaverUi_PrepareSettingsMenu(UiContext *dc, menuDef_t *menu)
{
    (void)menu;
    UI_NX_CreateZMSaverSettings(dc);
}

void ZMSaverUi_PreparePauseMenu(UiContext *dc, menuDef_t *menu)
{
    UI_NX_AddZMSaverEntry(dc, menu);
}

bool ZMSaverUi_HandleKey(int localClientNum, UiContext *dc, menuDef_t *menu, int key, int down)
{
    return UI_NX_ZMSaverKey(localClientNum, dc, menu, key, down);
}

bool ZMSaverUi_RunEventScript(int localClientNum, UiContext *dc, itemDef_s *item, const char *eventName)
{
    return UI_NX_ZMSaverAction(localClientNum, dc, item, eventName);
}

void ZMSaverUi_BeforeMenuPaint(menuDef_t *menu)
{
    UI_NX_ZMSaverPaint(menu);
}

void ZMSaverUi_AfterMenuPaint(UiContext *dc, menuDef_t *menu)
{
    UI_NX_ZMSaverDrawPreview(dc, menu);
}

bool ZMSaverUi_PaintItemBg(UiContext *dc, itemDef_s *item)
{
    if (!dc || !item)
        return false;
    if (IsZMSaverPauseEntry(item))
    {
        const rectDef_s &bounds = item->window.rect;
        const float alpha = item->window.foreColor[3];
        const bool enabledRow = (item->window.staticFlags & 0x100000) == 0;
        const bool selected = enabledRow && Window_HasFocus(dc->contextIndex, &item->window);
        const float boxW = zmsaverPauseBoxStyle.w > 0.0f ? zmsaverPauseBoxStyle.w : bounds.w;
        const float boxH = zmsaverPauseBoxStyle.h > 0.0f ? zmsaverPauseBoxStyle.h : bounds.h;
        if (selected)
        {
            const float hlFill[4]{1.0f, 1.0f, 1.0f, alpha};
            UI_FillRect(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, boxW, boxH,
                bounds.horzAlign, bounds.vertAlign, hlFill);
        }
        else
        {
            const float bg[4]{zmsaverPauseBoxStyle.bgColor[0], zmsaverPauseBoxStyle.bgColor[1],
                zmsaverPauseBoxStyle.bgColor[2], zmsaverPauseBoxStyle.bgColor[3] * alpha};
            if (zmsaverPauseBoxStyle.bgMaterial)
                UI_DrawHandlePic(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, boxW, boxH,
                    bounds.horzAlign, bounds.vertAlign, bg, zmsaverPauseBoxStyle.bgMaterial);
            else
                UI_FillRect(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, boxW, boxH,
                    bounds.horzAlign, bounds.vertAlign, bg);
            if (zmsaverPauseBoxStyle.hasBorder)
            {
                const float border[4]{zmsaverPauseBoxStyle.borderColor[0], zmsaverPauseBoxStyle.borderColor[1],
                    zmsaverPauseBoxStyle.borderColor[2], zmsaverPauseBoxStyle.borderColor[3] * alpha};
                UI_DrawRect(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, boxW, boxH,
                    bounds.horzAlign, bounds.vertAlign, 1.0f, border);
            }
        }
        return true;
    }
    if (IsZMSaverSlotItem(item))
    {
        const rectDef_s &bounds = item->window.rect;
        const bool enabledRow = (item->window.staticFlags & 0x100000) == 0;
        const bool selected = enabledRow && Window_HasFocus(dc->contextIndex, &item->window);
        const auto &style = zmsaverUi.boxStyle;
        if (selected)
        {
            if (style.hlMaterial)
                UI_DrawHandlePic(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, bounds.w, bounds.h,
                    bounds.horzAlign, bounds.vertAlign, style.hlColor, style.hlMaterial);
            else
            {
                UI_FillRect(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, bounds.w, bounds.h,
                    bounds.horzAlign, bounds.vertAlign, style.hlColor);
                constexpr float selBorder[4]{1.0f, 1.0f, 1.0f, 1.0f};
                UI_DrawRect(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, bounds.w, bounds.h,
                    bounds.horzAlign, bounds.vertAlign, 1.0f, selBorder);
            }
        }
        else
        {
            const float charcoal[4]{0.03f, 0.04f, 0.05f, enabledRow ? 0.78f : 0.62f};
            UI_FillRect(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, bounds.w, bounds.h,
                bounds.horzAlign, bounds.vertAlign, charcoal);
            if (style.bgMaterial)
            {
                const float bg[4]{style.bgColor[0], style.bgColor[1], style.bgColor[2],
                    style.bgColor[3] * (enabledRow ? 0.90f : 0.60f)};
                UI_DrawHandlePic(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, bounds.w, bounds.h,
                    bounds.horzAlign, bounds.vertAlign, bg, style.bgMaterial);
            }
            const float border[4]{1.0f, 1.0f, 1.0f, enabledRow ? 0.16f : 0.10f};
            UI_DrawRect(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, bounds.w, bounds.h,
                bounds.horzAlign, bounds.vertAlign, 1.0f, border);
        }
        return true;
    }
    if (item == &zmsaverUi.rows[zmsaverRowCount - 2].item && zmsaverUi.rows[zmsaverRowCount - 2].label[0])
    {
        const rectDef_s &bounds = item->window.rect;
        constexpr float pillBg[4]{0.02f, 0.03f, 0.05f, 0.78f};
        constexpr float pillBorder[4]{1.0f, 1.0f, 1.0f, 0.14f};
        UI_FillRect(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, bounds.w, bounds.h,
            bounds.horzAlign, bounds.vertAlign, pillBg);
        UI_DrawRect(&scrPlaceView[dc->contextIndex], bounds.x, bounds.y, bounds.w, bounds.h,
            bounds.horzAlign, bounds.vertAlign, 1.0f, pillBorder);
        return true;
    }
    return false;
}

void ZMSaverUi_StyleItemText(UiContext *dc, itemDef_s *item, bool *fitText, float *extraPad,
                             float color[4], int *textStyle, bool *drawArrows, bool *mapSwitcherArrows)
{
    if (!dc || !item)
        return;
    const bool isSlot = IsZMSaverSlotItem(item);
    const bool isPause = IsZMSaverPauseEntry(item);
    const bool isMapSwitcher = IsZMSaverMapSwitcher(item);
    const bool fit = isSlot || item == &zmsaverUi.rows[SlotMap].item
        || item == &zmsaverUi.rows[zmsaverRowCount - 2].item;
    if (fit && fitText) *fitText = true;
    if (extraPad) *extraPad = 0.0f;

    const bool focused = Window_HasFocus(dc->contextIndex, &item->window);
    if ((isPause && (item->window.staticFlags & 0x100000) == 0 && focused)
        || (isSlot && focused && zmsaverUi.boxStyle.darkFocusText))
    {
        color[0] = color[1] = color[2] = 0.0f;
        if (textStyle) *textStyle = 0;
    }
    else if (isSlot && focused && !zmsaverUi.boxStyle.darkFocusText)
    {
        color[0] = color[1] = color[2] = 1.0f;
    }
    else if (isMapSwitcher && focused)
    {
        color[0] = 1.0f;
        color[1] = 0.85f;
        color[2] = 0.15f;
        color[3] = 1.0f;
        if (drawArrows) *drawArrows = true;
        if (mapSwitcherArrows) *mapSwitcherArrows = true;
    }
}

void ZMSaverUi_Tick(int localClientNum, UiContext *dc)
{
    (void)localClientNum;
    if (dc && dc->contextIndex == 0 && G_ZMSaverUiAuditActive_SP())
        UI_NX_ZMSaverAcceptTick(dc, dc == &UI_GetInfo(0)->uiDC);
}
#endif
