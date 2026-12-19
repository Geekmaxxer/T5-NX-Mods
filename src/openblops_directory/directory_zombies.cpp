#include "directory_engine.h"
#if defined(OPENBLOPS_NO_STEAM_AUTH) && defined(KISAK_SP)
#include "directory_protocol.h"
#include <client/splitscreen.h>
#include <ui/ui_splitscreen.h>
#include <client/client.h>
#include <client_mp/cl_main_mp.h>
#include <gfx_d3d/r_material.h>
#include <qcommon/cmd.h>
#include <qcommon/common.h>
#include <server_mp/sv_init_mp.h>
#include <ui/keycodes.h>
#include <ui/ui_main.h>
#include <ui/ui_server.h>
#include <ui/ui_shared.h>
#include <ui/ui_utils.h>
#include <ui_mp/ui_main_mp.h>
#include <database/db_registry.h>
#include <universal/com_files.h>
#include <win32/win_common.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <string>
#include <vector>

namespace
{
constexpr const char *browserName = "server_browser_unranked";
constexpr const char *hostName = "openblops_zombie_host";
constexpr const char *passwordName = "join_password_popmenu";
constexpr const char *customMenuName = "openblops_custom_maps_menu";   // also in directory_engine.cpp
constexpr const char *customButtonName = "openblops_custom_maps";
constexpr const char *customHighlightName = "openblops_custom_maps_hl";
constexpr int kModVisibleRows = 14;
constexpr int kCustomMapVisibleRows = 12;
bool choosingMap = false, configuringHost = false, startingHost = false, startingHostLeftMenu = false;
std::string selectedMap = "zombie_theater", runningHostMap;
char mapCaption[128] = "", hostNotice[192] = "";
char browserStatus[256] = "", browserCounts[96] = "";

bool Named(const char *a, const char *b) { return a && b && !I_stricmp(a, b); }
bool Label(const itemDef_s *item, const char *key)
{
    if (!Item_IsTextDefType(item) || !item->typeData.textDef) return false;
    const auto *text = item->typeData.textDef;
    if (Named(text->text, key)) return true;
    if (!text->textExpData) return false;
    const auto &exp = text->textExpData->textExp;
    for (int i = 0; exp.rpn && i < exp.numRpn; ++i)
        if (exp.rpn[i].type == 0 && exp.rpn[i].data.constant.dataType == VAL_STRING
            && Named(exp.rpn[i].data.constant.internals.string, key)) return true;
    return false;
}

struct Item
{
    itemDef_s item{};
    textDef_s text{};
    focusItemDef_s focus{};
    listBoxDef_s list{};
    editFieldDef_s edit{};
    multiDef_s multi{};
    GenericEventHandler events[4]{};
    GenericEventScript scripts[4]{};
};
struct Menu
{
    menuDef_t menu{};
    std::list<Item> owned;
    std::vector<itemDef_s *> items;
    GenericEventHandler events[3]{};
    GenericEventScript open{};
};
// Own all mutable windows, text caches, edit cursors and list selection. Only
// immutable SP fonts/materials are borrowed; never load ui_mp over the SP zones.
struct MenuSet { Menu browser, host, password; };
std::list<MenuSet> sets;
struct PatchedMenu { menuDef_t *menu; std::list<Item> owned; std::vector<itemDef_s *> items; };
std::list<PatchedMenu> patched;

void Ungate(itemDef_s &item)
{
    item.dvarTest = item.enableDvar = nullptr;
    item.dvarFlags = 0;
    item.visibleExp = {}; item.forecolorAExp = {};
    item.showBits = 0; item.hideBits = ~0ULL;
    item.rectExpData = nullptr; item.animInfo = nullptr;
    item.window.dynamicFlags[0] = 4;
    item.window.staticFlags &= ~0x100000;
}
void Event(Item &part, int index, const char *name, const char *action)
{
    part.events[index].name = name;
    part.events[index].eventScript = &part.scripts[index];
    part.scripts[index].action = action;
    if (index) part.events[index - 1].next = &part.events[index];
    part.item.onEvent = part.events;
}
Item &Copy(std::list<Item> &storage, const itemDef_s *source, menuDef_t *parent)
{
    storage.emplace_back(); auto &part = storage.back();
    part.item = *source;
    part.item.parent = parent;
    part.item.animInfo = nullptr; part.item.rectExpData = nullptr;
    part.item.window.dynamicFlags[0] = 4;
    if (Item_IsTextDefType(source) && source->typeData.textDef)
    {
        part.text = *source->typeData.textDef;
        part.item.typeData.textDef = &part.text;
        part.text.textRect[0] = {};
        if (source->dataType != 1 && part.text.textTypeData.focusItemDef)
        {
            part.focus = *part.text.textTypeData.focusItemDef;
            part.text.textTypeData.focusItemDef = &part.focus;
        }
    }
    return part;
}
Item &Control(Menu &menu, const itemDef_s *source, const char *name, const char *label,
    float x, float y, float width, float height, int type = 3)
{
    auto &part = Copy(menu.owned, source, &menu.menu);
    auto &item = part.item;
    Ungate(item);
    item.window.name = name; item.window.group = nullptr;
    item.window.rect = item.window.rectClient = {x, y, width, height, 1, 1};
    item.window.style = item.window.border = item.window.ownerDraw = 0;
    item.window.background = nullptr;
    item.ui3dWindowId = -1; item.type = item.dataType = type;
    item.dvar = nullptr; item.onEvent = nullptr;
    item.typeData.textDef = &part.text;
    part.text.text = label; part.text.textExpData = nullptr;
    part.text.textTypeData.focusItemDef = &part.focus;
    part.text.alignment = 0; part.text.textAlignMode = 0;
    part.text.textalignx = 0; part.text.textaligny = 18;
    part.text.textscale = 0.3f;
    for (int c = 0; c < 4; ++c) item.window.foreColor[c] = 1;
    if (type != 1)
    {
        Event(part, 0, "action", "play uin_navigation_click ;");
        Event(part, 1, "onFocus", "play uin_navigation_over ; setcolor forecolor .953 .722 .212 1 ;");
        Event(part, 2, "leaveFocus", "setcolor forecolor 1 1 1 1 ;");
    }
    menu.items.push_back(&item);
    return part;
}
void Field(Menu &menu, const itemDef_s *source, const char *name, const char *label,
    const char *dvar, float y, int maxChars)
{
    Control(menu, source, "field_label", label, 48, y, 184, 28, 1);
    auto &part = Control(menu, source, name, nullptr, 242, y, 350, 28, 5);
    part.item.dvar = dvar;
    part.item.window.border = 1; part.item.window.borderSize = 1;
    for (int i = 0; i < 4; ++i) part.item.window.borderColor[i] = .5f;
    part.focus.focusTypeData.editField = &part.edit;
    part.edit.maxChars = maxChars; part.edit.maxPaintChars = 38;
    part.text.textalignx = 4;
}
void Panel(Menu &menu, const menuDef_t *source, const char *name, const char *caption)
{
    menu.menu = *source;
    menu.menu.window.name = name;
    menu.menu.window.rect = menu.menu.window.rectClient = {0, 0, 640, 480, 4, 4};
    menu.menu.initialRectInfo = menu.menu.window.rect;
    menu.menu.window.border = 0;
    menu.menu.window.style = 0;
    menu.menu.window.dynamicFlags[0] = 0;
    menu.menu.ui3dWindowId = -1; menu.menu.fullScreen = 1;
    menu.menu.cursorItem[0] = -1; menu.menu.onKey = nullptr;
    menu.menu.visibleExp = {}; menu.menu.rectXExp = {}; menu.menu.rectYExp = {};
    menu.menu.showBits = 0; menu.menu.hideBits = ~0ULL;
    menu.menu.openFadingTime = menu.menu.closeFadingTime = 0;
    menu.menu.openSlideDirection = menu.menu.closeSlideDirection = 0;
    menu.menu.fadeTimeCounter = menu.menu.slideTimeCounter = -1;
    menu.open.action = "focusFirst ;";
    const char *events[] = {"onOpen", "onESC", "onClose"};
    for (int i = 0; i < 3; ++i)
    {
        menu.events[i].name = events[i];
        if (i < 2) menu.events[i].next = &menu.events[i + 1];
    }
    menu.events[0].eventScript = &menu.open;
    menu.menu.onEvent = menu.events;
    // Fill the viewport with the co-op background. The mods menu's other
    // layers were sized around its own header, footer and 4:3 center panel.
    auto &background = menu.owned.emplace_back().item;
    background.parent = &menu.menu;
    background.window.name = "directory_background";
    background.window.rect = background.window.rectClient = {0, 0, 640, 480, 4, 4};
    background.window.style = 1;
    background.window.staticFlags = 0x100000;
    background.window.dynamicFlags[0] = 4;
    background.window.backColor[3] = 1.0f;
    background.hideBits = ~0ULL;
    background.ui3dWindowId = -1;
    for (int i = 0; i < source->itemCount; ++i)
    {
        const auto *item = source->items[i];
        if (item->type == 0 && item->window.background
            && Named(Material_GetName(item->window.background), "menu_background_coop_blurred"))
        {
            background.window.background = item->window.background;
            background.window.backColor[0] = background.window.backColor[1] = background.window.backColor[2] = 1.0f;
            break;
        }
    }
    menu.items.push_back(&background);
    const itemDef_s *text = nullptr;
    for (int i = 0; i < source->itemCount; ++i)
        if (source->items[i]->type == 3 && source->items[i]->typeData.textDef)
            text = source->items[i];
    auto &title = Control(menu, text, "directory_title", caption, 32, 24, 576, 32, 1);
    title.text.textscale = .45f; title.text.textaligny = 28;
}
void Finish(Menu &menu)
{
    menu.menu.items = menu.items.data();
    menu.menu.itemCount = int(menu.items.size());
}
bool IsStockZombieMapName(const char *map);
bool IsActiveCustomModMap(const char *map);
void ScanActiveModCustomMaps();
const char *FormatHostMapCaption(const char *map);
bool ValidMap(const char *map)
{
    return map && bo1dir::Token(map, 31)
        && ((IsStockZombieMapName(map) && I_stricmp(map, "zombietron") != 0) || IsActiveCustomModMap(map));
}
void ResetLocalSplit()
{
#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
    CL_SplitScreenResetSession();
#endif
}
void CancelHostSelection()
{
    Dvar_SetBoolByName("bo1_directory_publish", false);
    configuringHost = choosingMap = startingHost = startingHostLeftMenu = false;
    runningHostMap.clear();
}
void UpdateHostMapCaption()
{
    std::snprintf(mapCaption, sizeof(mapCaption), "%s: %s", UI_SafeTranslateString("MENU_MAP"),
        FormatHostMapCaption(selectedMap.c_str()));
}
void OpenHost(UiContext *dc)
{
    CancelHostSelection();
    ResetLocalSplit();
    ScanActiveModCustomMaps();
    configuringHost = true; hostNotice[0] = 0;
    const char *cur = Dvar_GetString("ui_mapname");
    if (ValidMap(cur)) selectedMap = cur;
    else if (!ValidMap(selectedMap.c_str())) selectedMap = "zombie_theater";
    UpdateHostMapCaption();
    Menus_OpenByName(0, dc, hostName);
}
void Back(UiContext *dc, const char *name)
{
    if (Named(name, browserName)) { Directory_CancelJoin(); Directory_CancelRefresh(); }
    const bool wasHostOrBrowser = Named(name, hostName) || Named(name, browserName);
    if (Named(name, hostName)) { configuringHost = choosingMap = false; }
    Menus_CloseByName(0, dc, name);
    if (wasHostOrBrowser && dc && dc->openMenuCount == 0)
    {
        Menus_OpenByName(0, dc, "main");
        Menus_CloseByName(0, dc, "main_text");
        Menus_CloseByName(0, dc, "main_lockout");
        Menus_OpenByName(0, dc, "main_online");
        Menus_OpenByName(0, dc, "menu_xboxlive");
    }
}
void ReopenHostAfterMapPicker(UiContext *dc)
{
    Menus_CloseAll(0, dc);
    Menus_OpenByName(0, dc, "main");
    Menus_CloseByName(0, dc, "main_text");
    Menus_CloseByName(0, dc, "main_lockout");
    Menus_OpenByName(0, dc, "main_online");
    Menus_OpenByName(0, dc, "menu_xboxlive");
    // Open host menu cleanly: Directory_MenuOpening("main_online") clears configuringHost
    // so reopening order must set configuringHost afterwards (not before).
    configuringHost = true;
    Menus_OpenByName(0, dc, hostName);
}

void AddCustomMapsRow(menuDef_t *menu, std::list<Item> &owned, std::vector<itemDef_s *> &items);
void PatchEntry(menuDef_t *menu)
{
    const bool root = Named(menu->window.name, "main_online");
    if (!root && !Named(menu->window.name, "menu_xboxlive")) return;
    for (auto &copy : patched)
        if (copy.menu == menu && menu->items == copy.items.data()) return;
    PatchedMenu *slot = nullptr;
    for (auto &copy : patched)
        if (copy.menu == menu) { copy.owned.clear(); copy.items.clear(); slot = &copy; break; }
    if (!slot) { patched.push_back({menu, {}, {}}); slot = &patched.back(); }
    auto &copy = *slot;
    const itemDef_s *enabledStyle[2][2]{};
    for (int i = 0; i < menu->itemCount; ++i)
    {
        auto *source = menu->items[i];
        const bool online = root && Named(source->window.name, "online_button1");
        const bool browser = !root && Label(source, "@MPUI_FIND_MATCH_CAPS");
        const bool host = !root && Label(source, "@MPUI_CUSTOM_MATCH_CAPS");
        if (!online && !browser && !host) { copy.items.push_back(source); continue; }
        if (!root)
        {
            // Keep both stock visibility variants and the separate focus text.
            // Directory actions work in either variant, so use the enabled
            // colors for both. The stock focus scripts show the row backing.
            const bool button = source->type == 3;
            auto *&style = enabledStyle[host][button];
            if (!style) style = source;
            auto &part = Copy(copy.owned, source, menu);
            std::memcpy(part.item.window.foreColor, style->window.foreColor, sizeof(part.item.window.foreColor));
            if (button)
                part.item.window.name = browser ? "directory_zombie_browser" : "directory_zombie_host";
            part.text.text = browser ? "@OPENBLOPS_SERVER_BROWSER" : "@OPENBLOPS_HOST_MATCH";
            part.text.textExpData = nullptr;
            copy.items.push_back(&part.item);
            continue;
        }
        auto &part = Copy(copy.owned, source, menu);
        part.text.text = "@MENU_ONLINE";
        part.text.textExpData = nullptr;
        copy.items.push_back(&part.item);
    }
    if (root)
        AddCustomMapsRow(menu, copy.owned, copy.items);
    menu->items = copy.items.data(); menu->itemCount = int(copy.items.size());
}

// --- LinkerMod MODS popup & CUSTOM MAPS tab (Solo + Private Match) ----------
struct InstalledMod
{
    std::string folder, displayName, description;
    bool isUnload = false;
};
struct ActiveCustomMap
{
    std::string map, displayName, description, previewImage;
};
struct PatchedMapMenu
{
    menuDef_t *menu = nullptr;
    int stockItemCount = 0;
    std::list<Item> owned;
    std::vector<itemDef_s *> items;
    itemDef_s *tabStock = nullptr;
    itemDef_s *tabCustom = nullptr;
    itemDef_s *rowItems[kCustomMapVisibleRows]{};
    itemDef_s *previewTitleItem = nullptr;
    itemDef_s *previewImageItem = nullptr;
    itemDef_s *previewDescItem = nullptr;
    itemDef_s *scrollItem = nullptr;
};

std::vector<InstalledMod> installedMods;
Menu customMenu;
std::list<std::string> customNames;   // item names must outlive va()'s rotating buffers
std::string modRowLabels[kModVisibleRows];
itemDef_s *modRowItems[kModVisibleRows]{};
itemDef_s *modPreviewTitleItem = nullptr, *modPreviewIconItem = nullptr, *modPreviewDescItem = nullptr;
itemDef_s *modScrollItem = nullptr, *modLoadedBannerItem = nullptr;
char modLoadedText[320] = "";
char modPreviewTitleText[128] = "";
char modPreviewDescText[512] = "";
char modScrollText[48] = "";
char modOpenAction[64] = "setFocus custom_map_0 ;";
int modScrollOffset = 0;
int modSelectedIndex = 0;

std::vector<ActiveCustomMap> activeModCustomMaps;
std::list<PatchedMapMenu> patchedMapMenus;
std::string customMapRowLabels[kCustomMapVisibleRows];
char customMapTitleText[128] = "";
char customMapDescText[512] = "";
char customMapScrollText[48] = "";
bool customMapsTabActive = false;
int customMapScrollOffset = 0;
int customMapSelectedIndex = 0;

bool IsRealMenuItem(const menuDef_t *menu, const itemDef_s *item)
{
    if (!menu || !item || !menu->items) return false;
    for (int i = 0; i < menu->itemCount; ++i)
        if (menu->items[i] == item) return true;
    return false;
}

bool IsStockZombieMapName(const char *map)
{
    if (!map || !*map) return false;
    static const char *const kStockMaps[] = {
        "zombie_theater",
        "zombie_pentagon",
        "zombietron",
        "zombie_cosmodrome",
        "zombie_coast",
        "zombie_temple",
        "zombie_moon",
        "zombie_cod5_prototype",
        "zombie_cod5_asylum",
        "zombie_cod5_sumpf",
        "zombie_cod5_factory"
    };
    for (const char *s : kStockMaps)
        if (!I_stricmp(map, s)) return true;
    return false;
}

bool IsActiveCustomModMap(const char *map)
{
    if (!map || !*map) return false;
    for (const auto &entry : activeModCustomMaps)
        if (!I_stricmp(entry.map.c_str(), map)) return true;
    return false;
}

const char *FormatHostMapCaption(const char *map)
{
    if (map && *map)
    {
        for (const auto &entry : activeModCustomMaps)
        {
            if (!I_stricmp(entry.map.c_str(), map) && !entry.displayName.empty())
                return entry.displayName.c_str();
        }
    }
    return UI_GetMapDisplayName(map ? map : "");
}

std::string ReadWholeOsFile(const std::string &path)
{
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); return {}; }
    const long sz = std::ftell(f);
    if (sz <= 0 || sz > 262144) { std::fclose(f); return {}; }
    std::rewind(f);
    std::string out(static_cast<size_t>(sz), '\0');
    const size_t got = std::fread(&out[0], 1, static_cast<size_t>(sz), f);
    out.resize(got);
    std::fclose(f);
    return out;
}

std::string UnescapeJsonField(const std::string &raw)
{
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i)
    {
        if (raw[i] == '\\' && i + 1 < raw.size())
        {
            const char next = raw[++i];
            if (next == 'n') out += '\n';
            else if (next == 'r') {}
            else if (next == 't') out += ' ';
            else out += next;
        }
        else if (raw[i] != '\r')
        {
            out += raw[i];
        }
    }
    return out;
}

std::string ReadModDescription(const std::string &modDir)
{
    const std::string txt = ReadWholeOsFile(modDir + "\\description.txt");
    if (!txt.empty()) return txt;

    const std::string json = ReadWholeOsFile(modDir + "\\mod.json");
    if (json.empty()) return {};
    const size_t key = json.find("\"desc\"");
    if (key == std::string::npos) return {};
    const size_t colon = json.find(':', key + 6);
    if (colon == std::string::npos) return {};
    const size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return {};
    size_t q2 = q1 + 1;
    while (q2 < json.size())
    {
        if (json[q2] == '\\' && q2 + 1 < json.size()) { q2 += 2; continue; }
        if (json[q2] == '"') break;
        ++q2;
    }
    if (q2 >= json.size()) return {};
    return UnescapeJsonField(json.substr(q1 + 1, q2 - q1 - 1));
}

struct ArenaMapEntry
{
    std::string map, longname, description, loadscreen;
};

void ParseArenaBuffer(const std::string &text, std::vector<ArenaMapEntry> &out)
{
    size_t pos = 0;
    while (pos < text.size())
    {
        const size_t open = text.find('{', pos);
        if (open == std::string::npos) break;
        const size_t close = text.find('}', open + 1);
        if (close == std::string::npos) break;
        const std::string block = text.substr(open + 1, close - open - 1);
        pos = close + 1;

        ArenaMapEntry entry;
        size_t p = 0;
        auto nextTok = [&](std::string &tok) -> bool {
            tok.clear();
            while (p < block.size() && (std::isspace((unsigned char)block[p]) || block[p] == '/' ))
            {
                if (block[p] == '/' && p + 1 < block.size() && block[p + 1] == '/')
                    while (p < block.size() && block[p] != '\n') ++p;
                else if (std::isspace((unsigned char)block[p]))
                    ++p;
                else
                    break;
            }
            if (p >= block.size()) return false;
            if (block[p] == '"')
            {
                ++p;
                while (p < block.size() && block[p] != '"') tok += block[p++];
                if (p < block.size()) ++p;
                return true;
            }
            while (p < block.size() && !std::isspace((unsigned char)block[p])) tok += block[p++];
            return true;
        };
        std::string k, v;
        while (nextTok(k) && nextTok(v))
        {
            if (!I_stricmp(k.c_str(), "map")) entry.map = v;
            else if (!I_stricmp(k.c_str(), "longname")) entry.longname = v;
            else if (!I_stricmp(k.c_str(), "description")) entry.description = v;
            else if (!I_stricmp(k.c_str(), "loadscreen")) entry.loadscreen = v;
        }
        if (!entry.map.empty()) out.push_back(entry);
    }
}

std::string FormatCustomMapTitle(const std::string &rawName, const std::string &mapName)
{
    if (!rawName.empty())
    {
        const char *key = rawName[0] == '@' ? rawName.c_str() + 1 : rawName.c_str();
        const char *loc = UI_SafeTranslateString(key);
        if (loc && *loc && std::strcmp(loc, key) != 0)
            return loc;
        if (rawName[0] != '@' && rawName.find("_CAPS") == std::string::npos)
            return rawName;
    }
    std::string cleaned = mapName;
    if (!I_strnicmp(cleaned.c_str(), "zombie_", 7))
        cleaned.erase(0, 7);
    for (char &c : cleaned)
        c = (c == '_') ? ' ' : char(std::toupper((unsigned char)c));
    return cleaned.empty() ? mapName : cleaned;
}

// A MODS row under Solo (online_button2) and SPLIT SCREEN on main_online.
void AddCustomMapsRow(menuDef_t *menu, std::list<Item> &owned, std::vector<itemDef_s *> &items)
{
    const itemDef_s *solo = nullptr;
    for (int i = 0; i < menu->itemCount; ++i)
        if (menu->items[i]->type == 3 && Named(menu->items[i]->window.name, "online_button2")
            && menu->items[i]->typeData.textDef) { solo = menu->items[i]; break; }
    if (!solo) return;
    // The stock rows light up through separate items (a bar behind the text)
    // shown by a ui_highlight expression this row has no value for. Copy the bar
    // behind Solo down to this row, and show it from this row's own focus events.
    const float soloY = solo->window.rect.y, soloH = solo->window.rect.h;
    // Go under the last row built from Solo: SPLIT SCREEN (ui_splitscreen.cpp)
    // already takes the slot right under it when that feature is built in.
    float lastY = soloY;
    for (int i = 0; i < menu->itemCount; ++i)
    {
        const auto &w = menu->items[i]->window;
        if (menu->items[i]->type == 3 && w.rect.x == solo->window.rect.x && w.rect.w == solo->window.rect.w
            && w.rect.h == soloH && w.rect.y > lastY)
            lastY = w.rect.y;
    }
    const float offset = lastY + soloH - soloY;
    const itemDef_s *bar = nullptr;
    for (int i = 0; i < menu->itemCount && !bar; ++i)
    {
        const itemDef_s *it = menu->items[i];
        const auto &w = it->window;
        const bool sameRow = std::fabs(w.rect.y - soloY) < soloH * 0.5f && std::fabs(w.rect.h - soloH) < soloH;
        if (it != solo && sameRow && (w.background || w.style == 1) && !Item_IsTextDefType(it))
            bar = it;
    }
    if (bar)
    {
        auto &hl = Copy(owned, bar, menu);
        Ungate(hl.item);
        hl.item.window.name = customHighlightName;
        hl.item.window.rect.y += offset;
        hl.item.window.rectClient.y += offset;
        hl.item.onEvent = nullptr;
        // Hidden until the row has the focus. Keep 0x10000: without it the bar
        // ignores its own color (white, 0.24 alpha) and paints solid white.
        hl.item.window.dynamicFlags[0] = bar->window.dynamicFlags[0] & 0x10000;
        items.push_back(&hl.item);
    }
    auto &part = Copy(owned, solo, menu);
    auto &row = part.item;
    row.window.name = customButtonName;
    row.window.rect.y += offset;
    row.window.rectClient.y += offset;
    row.onEvent = nullptr;
    Event(part, 0, "action", "play uin_navigation_click ;");
    if (bar)
    {
        Event(part, 1, "onFocus", "play uin_navigation_over ; setLocalVarInt ui_highlight 0 ; show openblops_custom_maps_hl ;");
        Event(part, 2, "leaveFocus", "hide openblops_custom_maps_hl ;");
    }
    else
    {
        // no bar found: tint the text like the code-built menus do
        Event(part, 1, "onFocus", "play uin_navigation_over ; setLocalVarInt ui_highlight 0 ; setcolor forecolor .953 .722 .212 1 ;");
        Event(part, 2, "leaveFocus", "setcolor forecolor 1 1 1 1 ;");
    }
    part.text.text = "@MENU_MODS_CAPS";
    part.text.textExpData = nullptr;
    items.push_back(&row);
}

bool IsModZoneFile(const std::string &lowerName)
{
    if (lowerName == "mod.ff" || lowerName == "mod.kbz")
        return true;
    for (int n = 1; n <= 7; ++n)
    {
        if (lowerName == ("mod" + std::to_string(n) + ".ff") || lowerName == ("mod" + std::to_string(n) + ".kbz"))
            return true;
    }
    return false;
}

bool IsMapZone(std::string name)
{
    for (auto &c : name) c = char(std::tolower((unsigned char)c));
    if (name.size() > 3 && !name.compare(name.size() - 3, 3, ".ff"))
        name.resize(name.size() - 3);
    else if (name.size() > 4 && !name.compare(name.size() - 4, 4, ".kbz"))
        name.resize(name.size() - 4);
    else
        return false;
    if (name == "mod" || !name.compare(0, 3, "mp_") || !name.compare(0, 3, "en_") || name.find(' ') != std::string::npos)
        return false;
    if (name.size() > 5 && !name.compare(name.size() - 5, 5, "_load")) return false;
    if (name.size() == 4 && !name.compare(0, 3, "mod") && name[3] >= '1' && name[3] <= '7') return false;
    // A zone that patches a stock map (Renaissance: zombie_theater_patch_override) is not a map.
    if (name.find("_patch") != std::string::npos || name.find("_override") != std::string::npos) return false;
    return bo1dir::Token(name, 31);
}

bool CurrentMod(const std::string &mod)
{
    const char *game = Dvar_GetString("fs_game");
    if (!game || !*game) return false;
    const std::string wanted = "mods/" + mod;
    return !I_stricmp(game, wanted.c_str()) || !I_stricmp(game, mod.c_str());
}

// One entry per installed mod (plus index 0 = UNMODDED BLACK OPS).
void ScanInstalledMods()
{
    installedMods.clear();
    installedMods.push_back({"", "@MENU_UNLOAD_MODS_CAPS", "@MENU_UNLOAD_MODS_DESC", true});

    std::vector<InstalledMod> found;
    std::vector<std::string> seen;
    for (const char *root : {Dvar_GetString("fs_homepath"), Dvar_GetString("fs_basepath")})
    {
        if (!root || !*root) continue;
        const std::string modsDir = std::string(root) + "\\mods";
        int modCount = 0;
        const char **mods = (const char **)Sys_ListFiles(const_cast<char *>(modsDir.c_str()), nullptr, nullptr, &modCount, 1);
        for (int i = 0; mods && i < modCount; ++i)
        {
            const std::string mod = mods[i];
            if (mod.empty() || mod[0] == '.' || mod[0] == '_') continue;
            bool known = false;
            for (const auto &name : seen) known = known || !I_stricmp(name.c_str(), mod.c_str());
            if (known) continue;
            const std::string modDir = modsDir + "\\" + mod;
            bool hasMod = false;
            for (const char *ext : {"ff", "kbz"})
            {
                int fileCount = 0;
                const char **files = (const char **)Sys_ListFiles(const_cast<char *>(modDir.c_str()), const_cast<char *>(ext), nullptr, &fileCount, 0);
                for (int j = 0; files && j < fileCount; ++j)
                {
                    std::string lower = files[j];
                    for (auto &c : lower) c = char(std::tolower((unsigned char)c));
                    if (IsModZoneFile(lower)) hasMod = true;
                }
                FS_FreeFileList(files);
            }
            if (!hasMod)
            {
                const std::string zoneCommon = modDir + "\\zone\\Common";
                for (const char *ext : {"ff", "kbz"})
                {
                    int n = 0;
                    const char **zf = (const char **)Sys_ListFiles(const_cast<char *>(zoneCommon.c_str()), const_cast<char *>(ext), nullptr, &n, 0);
                    if (n > 0) hasMod = true;
                    FS_FreeFileList(zf);
                }
                if (!hasMod)
                {
                    const std::string mainDir = modDir + "\\main";
                    int n = 0;
                    const char **iwds = (const char **)Sys_ListFiles(const_cast<char *>(mainDir.c_str()), const_cast<char *>("iwd"), nullptr, &n, 0);
                    if (n > 0) hasMod = true;
                    FS_FreeFileList(iwds);
                }
            }
            if (!hasMod)
            {
                Com_Printf(14, "Mods: skipped '%s' in '%s' (no mod zone/IWD found)\n", mod.c_str(), modsDir.c_str());
                continue;
            }
            seen.push_back(mod);
            found.push_back({mod, mod, ReadModDescription(modDir), false});
        }
        FS_FreeFileList(mods);
        Com_Printf(14, "Mods: scanned '%s' -> %d mod(s) (%d dir entries)\n", modsDir.c_str(), int(found.size()), modCount);
    }
    std::sort(found.begin(), found.end(),
        [](const InstalledMod &a, const InstalledMod &b) { return I_stricmp(a.folder.c_str(), b.folder.c_str()) < 0; });
    for (auto &entry : found)
        installedMods.push_back(std::move(entry));
}

void ScanActiveModCustomMaps()
{
    activeModCustomMaps.clear();
    const char *fsGame = Dvar_GetString("fs_game");
    if (!fsGame || !*fsGame) return;

    std::string relMod = fsGame;
    for (char &c : relMod)
        if (c == '/') c = '\\';
    while (!relMod.empty() && relMod.back() == '\\')
        relMod.pop_back();
    if (relMod.empty()) return;

    std::vector<ArenaMapEntry> arenaEntries;
    for (const char *root : {Dvar_GetString("fs_homepath"), Dvar_GetString("fs_basepath")})
    {
        if (!root || !*root) continue;
        const std::string modDir = std::string(root) + "\\" + relMod;
        for (const char *arenaRel : {"\\mod.arena", "\\mp\\mod.arena"})
        {
            const std::string arenaText = ReadWholeOsFile(modDir + arenaRel);
            if (!arenaText.empty()) ParseArenaBuffer(arenaText, arenaEntries);
        }
    }
    {
        char *buf = nullptr;
        if (FS_ReadFile("mod.arena", (void **)&buf) > 0 && buf)
        {
            ParseArenaBuffer(buf, arenaEntries);
            FS_FreeFile(buf);
        }
    }

    auto findArena = [&](const std::string &map) -> const ArenaMapEntry * {
        for (const auto &a : arenaEntries)
            if (!I_stricmp(a.map.c_str(), map.c_str())) return &a;
        return nullptr;
    };

    std::vector<std::string> rawMaps;
    auto addUniqueNonStock = [&](const std::string &m) {
        if (IsStockZombieMapName(m.c_str())) return;
        for (const auto &existing : rawMaps)
            if (!I_stricmp(existing.c_str(), m.c_str())) return;
        rawMaps.push_back(m);
    };

    for (const char *root : {Dvar_GetString("fs_homepath"), Dvar_GetString("fs_basepath")})
    {
        if (!root || !*root) continue;
        const std::string modDir = std::string(root) + "\\" + relMod;
        for (const char *ext : {"ff", "kbz"})
        {
            int fileCount = 0;
            const char **files = (const char **)Sys_ListFiles(const_cast<char *>(modDir.c_str()), const_cast<char *>(ext), nullptr, &fileCount, 0);
            for (int j = 0; files && j < fileCount; ++j)
            {
                if (!IsMapZone(files[j])) continue;
                const size_t strip = (!std::strcmp(ext, "ff")) ? 3 : 4;
                addUniqueNonStock(std::string(files[j], std::strlen(files[j]) - strip));
            }
            FS_FreeFileList(files);
        }
    }

    for (const auto &mapName : rawMaps)
    {
        const ArenaMapEntry *arena = findArena(mapName);
        ActiveCustomMap entry;
        entry.map = mapName;
        entry.displayName = FormatCustomMapTitle(arena ? arena->longname : "", mapName);
        if (arena && !arena->description.empty())
        {
            const char *descKey = arena->description[0] == '@' ? arena->description.c_str() + 1 : arena->description.c_str();
            const char *locDesc = UI_SafeTranslateString(descKey);
            entry.description = (locDesc && *locDesc && std::strcmp(locDesc, descKey) != 0) ? locDesc : arena->description;
        }
        else
        {
            entry.description = "Custom Zombies Map";
        }
        entry.previewImage = (arena && !arena->loadscreen.empty()) ? arena->loadscreen : ("preview_" + mapName);
        activeModCustomMaps.push_back(std::move(entry));
    }

    std::sort(activeModCustomMaps.begin(), activeModCustomMaps.end(),
        [](const ActiveCustomMap &a, const ActiveCustomMap &b) {
            return I_stricmp(a.displayName.c_str(), b.displayName.c_str()) < 0;
        });
}

void ApplyRowVisualState(itemDef_s *item, bool selected)
{
    if (!item) return;
    if (selected)
    {
        item->window.backColor[0] = 1.0f; item->window.backColor[1] = 1.0f;
        item->window.backColor[2] = 1.0f; item->window.backColor[3] = 1.0f;
        item->window.foreColor[0] = 0.0f; item->window.foreColor[1] = 0.0f;
        item->window.foreColor[2] = 0.0f; item->window.foreColor[3] = 1.0f;
    }
    else
    {
        item->window.backColor[0] = 0.0f; item->window.backColor[1] = 0.0f;
        item->window.backColor[2] = 0.0f; item->window.backColor[3] = 0.35f;
        item->window.foreColor[0] = 1.0f; item->window.foreColor[1] = 1.0f;
        item->window.foreColor[2] = 1.0f; item->window.foreColor[3] = 1.0f;
    }
}

void SyncModsPopupState()
{
    if (installedMods.empty()) return;
    modSelectedIndex = std::clamp(modSelectedIndex, 0, int(installedMods.size()) - 1);
    if (modSelectedIndex < modScrollOffset)
        modScrollOffset = modSelectedIndex;
    if (modSelectedIndex >= modScrollOffset + kModVisibleRows)
        modScrollOffset = modSelectedIndex - kModVisibleRows + 1;
    const int maxScroll = (std::max)(0, int(installedMods.size()) - kModVisibleRows);
    modScrollOffset = std::clamp(modScrollOffset, 0, maxScroll);

    for (int r = 0; r < kModVisibleRows; ++r)
    {
        const int idx = modScrollOffset + r;
        if (!modRowItems[r]) continue;
        if (idx < int(installedMods.size()))
        {
            const auto &entry = installedMods[idx];
            modRowLabels[r] = entry.isUnload ? UI_SafeTranslateString("MENU_UNLOAD_MODS_CAPS") : entry.displayName;
            if (modRowItems[r]->typeData.textDef)
            {
                modRowItems[r]->typeData.textDef->text = modRowLabels[r].c_str();
                modRowItems[r]->typeData.textDef->textRect[0].w = 0.0f;
            }
            ApplyRowVisualState(modRowItems[r], idx == modSelectedIndex);
        }
    }

    const auto &sel = installedMods[modSelectedIndex];
    const std::string title = sel.isUnload ? UI_SafeTranslateString("MENU_UNLOAD_MODS_CAPS") : sel.displayName;
    I_strncpyz(modPreviewTitleText, title.c_str(), sizeof(modPreviewTitleText));
    if (modPreviewTitleItem && modPreviewTitleItem->typeData.textDef)
        modPreviewTitleItem->typeData.textDef->textRect[0].w = 0.0f;

    if (!sel.description.empty())
    {
        const char *descText = (sel.description[0] == '@')
            ? UI_SafeTranslateString(sel.description.c_str() + 1)
            : sel.description.c_str();
        I_strncpyz(modPreviewDescText, descText ? descText : "", sizeof(modPreviewDescText));
    }
    else
    {
        modPreviewDescText[0] = 0;
    }
    if (modPreviewDescItem && modPreviewDescItem->typeData.textDef)
        modPreviewDescItem->typeData.textDef->textRect[0].w = 0.0f;

    if (int(installedMods.size()) > kModVisibleRows)
    {
        std::snprintf(modScrollText, sizeof(modScrollText), "%d / %d", modSelectedIndex + 1, int(installedMods.size()));
    }
    else
    {
        modScrollText[0] = 0;
    }
    if (modScrollItem && modScrollItem->typeData.textDef)
        modScrollItem->typeData.textDef->textRect[0].w = 0.0f;
}

void ActivateSelectedMod(UiContext *dc, const InstalledMod &entry)
{
    if (entry.isUnload)
    {
        const char *activeGame = Dvar_GetString("fs_game");
        if (!activeGame || !*activeGame)
        {
            Back(dc, customMenuName);
            return;
        }
        Com_Printf(14, "Mods: unloading active mod back to unmodded Black Ops\n");
        Menus_CloseAll(0, dc);
        Com_QueueModLaunch(nullptr);
        if (useFastFile->current.enabled)
            DB_SyncXAssets();
        Dvar_SetStringByName("fs_game", "");
        Cbuf_AddText(0, "vid_restart\n");
        return;
    }

    if (CurrentMod(entry.folder))
    {
        Back(dc, customMenuName);
        return;
    }

    Com_Printf(14, "Mods: loading mod '%s' into main menu\n", entry.folder.c_str());
    Menus_CloseAll(0, dc);
    Com_QueueModLaunch(nullptr);
    if (useFastFile->current.enabled)
        DB_SyncXAssets();
    Dvar_SetStringByName("fs_game", va("mods/%s", entry.folder.c_str()));
    Cbuf_AddText(0, "vid_restart\n");
}

Material *ResolveCustomMapPreviewMaterial(const ActiveCustomMap &entry)
{
    Material *m = Material_RegisterModIwi(entry.previewImage.c_str(), "playlist_coop_zombie");
    if (m) return m;
    const std::string alt1 = "preview_" + entry.map;
    if (alt1 != entry.previewImage)
    {
        m = Material_RegisterModIwi(alt1.c_str(), "playlist_coop_zombie");
        if (m) return m;
    }
    const std::string alt2 = "loadscreen_" + entry.map;
    if (alt2 != entry.previewImage)
    {
        m = Material_RegisterModIwi(alt2.c_str(), "playlist_coop_zombie");
        if (m) return m;
    }
    Material *fallback = Material_RegisterModIwi("playlist_custom", "playlist_coop_zombie");
    if (fallback) return fallback;
    return Material_RegisterHandle("playlist_coop_zombie", 7);
}

void ApplyTabVisualState(itemDef_s *tabItem, bool active)
{
    if (!tabItem) return;
    if (active)
    {
        tabItem->window.backColor[0] = 1.0f; tabItem->window.backColor[1] = 1.0f;
        tabItem->window.backColor[2] = 1.0f; tabItem->window.backColor[3] = 0.95f;
        tabItem->window.foreColor[0] = 0.0f; tabItem->window.foreColor[1] = 0.0f;
        tabItem->window.foreColor[2] = 0.0f; tabItem->window.foreColor[3] = 1.0f;
    }
    else
    {
        tabItem->window.backColor[0] = 0.08f; tabItem->window.backColor[1] = 0.11f;
        tabItem->window.backColor[2] = 0.15f; tabItem->window.backColor[3] = 0.72f;
        tabItem->window.foreColor[0] = 0.85f; tabItem->window.foreColor[1] = 0.85f;
        tabItem->window.foreColor[2] = 0.85f; tabItem->window.foreColor[3] = 1.0f;
    }
}

void SyncCustomMapTab(PatchedMapMenu &pm)
{
    ApplyTabVisualState(pm.tabStock, !customMapsTabActive);
    ApplyTabVisualState(pm.tabCustom, customMapsTabActive);
    if (activeModCustomMaps.empty()) return;

    customMapSelectedIndex = std::clamp(customMapSelectedIndex, 0, int(activeModCustomMaps.size()) - 1);
    if (customMapSelectedIndex < customMapScrollOffset)
        customMapScrollOffset = customMapSelectedIndex;
    if (customMapSelectedIndex >= customMapScrollOffset + kCustomMapVisibleRows)
        customMapScrollOffset = customMapSelectedIndex - kCustomMapVisibleRows + 1;
    const int maxScroll = (std::max)(0, int(activeModCustomMaps.size()) - kCustomMapVisibleRows);
    customMapScrollOffset = std::clamp(customMapScrollOffset, 0, maxScroll);

    for (int r = 0; r < kCustomMapVisibleRows; ++r)
    {
        const int idx = customMapScrollOffset + r;
        if (!pm.rowItems[r]) continue;
        if (idx < int(activeModCustomMaps.size()))
        {
            customMapRowLabels[r] = activeModCustomMaps[idx].displayName;
            if (pm.rowItems[r]->typeData.textDef)
            {
                pm.rowItems[r]->typeData.textDef->text = customMapRowLabels[r].c_str();
                pm.rowItems[r]->typeData.textDef->textRect[0].w = 0.0f;
            }
            ApplyRowVisualState(pm.rowItems[r], idx == customMapSelectedIndex);
        }
    }

    const auto &sel = activeModCustomMaps[customMapSelectedIndex];
    I_strncpyz(customMapTitleText, sel.displayName.c_str(), sizeof(customMapTitleText));
    if (pm.previewTitleItem && pm.previewTitleItem->typeData.textDef)
        pm.previewTitleItem->typeData.textDef->textRect[0] = {};
    I_strncpyz(customMapDescText, sel.description.c_str(), sizeof(customMapDescText));
    if (pm.previewDescItem && pm.previewDescItem->typeData.textDef)
        pm.previewDescItem->typeData.textDef->textRect[0] = {};
    if (pm.previewImageItem)
        pm.previewImageItem->window.background = ResolveCustomMapPreviewMaterial(sel);

    if (int(activeModCustomMaps.size()) > kCustomMapVisibleRows)
        std::snprintf(customMapScrollText, sizeof(customMapScrollText), "%d / %d",
            customMapSelectedIndex + 1, int(activeModCustomMaps.size()));
    else
        customMapScrollText[0] = 0;
    if (pm.scrollItem && pm.scrollItem->typeData.textDef)
        pm.scrollItem->typeData.textDef->textRect[0].w = 0.0f;
}

PatchedMapMenu *FindPatchedMapMenu(const menuDef_t *menu)
{
    for (auto &pm : patchedMapMenus)
        if (pm.menu == menu && menu->items == pm.items.data())
            return &pm;
    return nullptr;
}

const itemDef_s *FindTemplateBackItem(UiContext *dc, menuDef_t *preferred)
{
    auto searchMenu = [](menuDef_t *m) -> const itemDef_s * {
        if (!m) return nullptr;
        for (int i = 0; i < m->itemCount; ++i)
        {
            const itemDef_s *it = m->items[i];
            if (it->type == 3 && it->typeData.textDef && (Label(it, "@PLATFORM_BACK") || Label(it, "@MENU_BACK")))
                return it;
        }
        return nullptr;
    };
    if (const auto *b = searchMenu(preferred)) return b;
    if (const auto *b = searchMenu(Menus_FindByName(dc, "levels"))) return b;
    if (const auto *b = searchMenu(Menus_FindByName(dc, "levels_zombie"))) return b;
    return nullptr;
}

void PatchMapSelectMenu(UiContext *, menuDef_t *menu)
{
    if (!menu || (!Named(menu->window.name, "levels_zombie") && !Named(menu->window.name, "settings")))
        return;

    ScanActiveModCustomMaps();
    customMapsTabActive = false;
    if (Named(menu->window.name, "settings") && !activeModCustomMaps.empty())
    {
        const char *curMap = Dvar_GetString("ui_mapname");
        for (int i = 0; i < int(activeModCustomMaps.size()); ++i)
        {
            if (!I_stricmp(activeModCustomMaps[i].map.c_str(), curMap))
            {
                customMapsTabActive = true;
                customMapSelectedIndex = i;
                break;
            }
        }
    }

    PatchedMapMenu *existing = FindPatchedMapMenu(menu);
    if (existing)
    {
        SyncCustomMapTab(*existing);
        return;
    }
    if (activeModCustomMaps.empty())
        return;

    // Clear stale entry if menu reloaded at same pointer after vid_restart.
    patchedMapMenus.remove_if([menu](const PatchedMapMenu &pm) { return pm.menu == menu; });
    patchedMapMenus.emplace_back();
    PatchedMapMenu &pm = patchedMapMenus.back();
    pm.menu = menu;
    pm.stockItemCount = menu->itemCount;
    for (int i = 0; i < menu->itemCount; ++i)
        pm.items.push_back(menu->items[i]);

    const itemDef_s *titleTpl = nullptr;
    const itemDef_s *rowTpl = nullptr;
    const itemDef_s *rightTitleTpl = nullptr;
    const itemDef_s *rightPreviewTpl = nullptr;
    const itemDef_s *rightDescTpl = nullptr;
    for (int i = 0; i < menu->itemCount; ++i)
    {
        const itemDef_s *it = menu->items[i];
        const auto &r = it->window.rect;
        if (!titleTpl && it->type == 1 && r.y < -160.0f && r.x < -100.0f) titleTpl = it;
        if (!rowTpl && it->type == 3 && it->typeData.textDef && r.x < -200.0f && r.y >= -135.0f && r.y <= 90.0f) rowTpl = it;
        if (!rightTitleTpl && it->type == 1 && r.x >= -30.0f && r.y < -95.0f && r.w >= 200.0f) rightTitleTpl = it;
        if (!rightPreviewTpl && r.x >= -30.0f && r.y >= -105.0f && r.y < 100.0f && r.h >= 120.0f) rightPreviewTpl = it;
        if (!rightDescTpl && it->type == 1 && r.x >= -30.0f && r.y >= 95.0f) rightDescTpl = it;
    }
    if (!rowTpl)
    {
        for (int i = 0; i < menu->itemCount; ++i)
            if (menu->items[i]->type == 3 && menu->items[i]->typeData.textDef) { rowTpl = menu->items[i]; break; }
    }
    if (!rowTpl) return;

    float listX = -264.0f;
    float listY = -124.0f;
    float listW = 200.0f;
    float rowH = 17.0f;
    float rowStep = 19.0f;
    int listHAlign = 2;
    int listVAlign = 2;
    bool foundListY = false;
    float secondY = 0.0f;
    for (int i = 0; i < pm.stockItemCount; ++i)
    {
        const itemDef_s *it = menu->items[i];
        const auto &r = it->window.rect;
        if (it->type == 3 && it->typeData.textDef && r.x < -100.0f && r.y >= -145.0f && r.y <= 90.0f
            && (it->window.staticFlags & 0x100000) == 0)
        {
            if (!foundListY || r.y < listY)
            {
                if (foundListY)
                    secondY = listY;
                listX = r.x;
                listY = r.y;
                listW = std::clamp(r.w, 180.0f, 230.0f);
                rowH = std::clamp(r.h, 15.0f, 20.0f);
                listHAlign = r.horzAlign;
                listVAlign = r.vertAlign;
                foundListY = true;
            }
            else if (r.y > listY && (secondY == 0.0f || r.y < secondY))
            {
                secondY = r.y;
            }
        }
    }
    if (foundListY && secondY > listY && secondY - listY <= 26.0f)
        rowStep = secondY - listY;

    auto makeTab = [&](const char *name, const char *label, float x, float w) -> itemDef_s * {
        auto &part = Copy(pm.owned, rowTpl, menu);
        Ungate(part.item);
        part.item.window.name = name;
        part.item.window.rect = part.item.window.rectClient = {x, listY - 22.0f, w, 16.0f, listHAlign, listVAlign};
        part.item.window.style = 1;
        part.item.window.background = nullptr;
        part.item.window.border = 1;
        part.item.window.borderSize = 1.0f;
        part.item.window.borderColor[0] = 0.55f; part.item.window.borderColor[1] = 0.65f;
        part.item.window.borderColor[2] = 0.72f; part.item.window.borderColor[3] = 0.55f;
        part.item.window.dynamicFlags[0] = 4 | 0x10000;
        part.item.type = part.item.dataType = 3;
        part.item.typeData.textDef = &part.text;
        part.text.text = label;
        part.text.textExpData = nullptr;
        part.text.alignment = 1;
        part.text.textAlignMode = 9;
        part.text.textalignx = 0.0f;
        part.text.textaligny = 0.0f;
        part.text.textscale = 0.25f;
        part.text.textStyle = 0;
        part.item.onEvent = nullptr;
        Event(part, 0, "action", "play uin_navigation_click ;");
        Event(part, 1, "onFocus", "play uin_navigation_over ; setcolor bordercolor .953 .722 .212 1 ;");
        Event(part, 2, "leaveFocus", "setcolor bordercolor .55 .65 .72 .55 ;");
        pm.items.push_back(&part.item);
        return &part.item;
    };

    pm.tabStock = makeTab("ob_map_tab_stock", "MAPS", listX, 96.0f);
    pm.tabCustom = makeTab("ob_map_tab_custom", "CUSTOM MAPS", listX + 100.0f, 124.0f);

    static const char *const kRowNames[kCustomMapVisibleRows] = {
        "ob_cmap_row_0", "ob_cmap_row_1", "ob_cmap_row_2", "ob_cmap_row_3",
        "ob_cmap_row_4", "ob_cmap_row_5", "ob_cmap_row_6", "ob_cmap_row_7",
        "ob_cmap_row_8", "ob_cmap_row_9", "ob_cmap_row_10", "ob_cmap_row_11"
    };
    for (int r = 0; r < kCustomMapVisibleRows; ++r)
    {
        auto &part = Copy(pm.owned, rowTpl, menu);
        Ungate(part.item);
        part.item.window.name = kRowNames[r];
        part.item.window.rect = part.item.window.rectClient = {listX, listY + float(r) * rowStep, listW, rowH, listHAlign, listVAlign};
        part.item.window.style = 1;
        part.item.window.background = nullptr;
        part.item.window.border = 0;
        part.item.window.dynamicFlags[0] = 4 | 0x10000;
        part.item.type = part.item.dataType = 3;
        part.item.typeData.textDef = &part.text;
        part.text.text = customMapRowLabels[r].c_str();
        part.text.textExpData = nullptr;
        part.text.alignment = 0;
        part.text.textAlignMode = 8;
        part.text.textalignx = 8.0f;
        part.text.textaligny = 0.0f;
        part.text.textscale = 0.28f;
        part.text.textStyle = 0;
        part.item.onEvent = nullptr;
        Event(part, 0, "action", "play uin_navigation_click ;");
        Event(part, 1, "onFocus", "play uin_navigation_over ; setcolor backcolor 1 1 1 1 ; setcolor forecolor 0 0 0 1 ;");
        Event(part, 2, "leaveFocus", "setcolor backcolor 0 0 0 .35 ; setcolor forecolor 1 1 1 1 ;");
        pm.items.push_back(&part.item);
        pm.rowItems[r] = &part.item;
    }

    // Scroll counter (shown only when > 12 custom maps)
    {
        const itemDef_s *baseText = titleTpl ? titleTpl : rowTpl;
        auto &part = Copy(pm.owned, baseText, menu);
        Ungate(part.item);
        part.item.window.name = "ob_cmap_scroll";
        part.item.window.rect = part.item.window.rectClient = {listX, listY + float(kCustomMapVisibleRows) * rowStep + 4.0f, listW, 16.0f, listHAlign, listVAlign};
        part.item.type = part.item.dataType = 1;
        part.item.typeData.textDef = &part.text;
        part.item.onEvent = nullptr;
        part.text.text = customMapScrollText;
        part.text.textExpData = nullptr;
        part.text.textscale = 0.25f;
        part.text.alignment = 0;
        part.text.textAlignMode = 8;
        part.text.textalignx = 8.0f;
        part.text.textaligny = 0.0f;
        part.text.textStyle = 3;
        part.item.window.foreColor[0] = 0.8f; part.item.window.foreColor[1] = 0.8f;
        part.item.window.foreColor[2] = 0.8f; part.item.window.foreColor[3] = 1.0f;
        pm.items.push_back(&part.item);
        pm.scrollItem = &part.item;
    }

    const rectDef_s previewRect = rightPreviewTpl
        ? rightPreviewTpl->window.rectClient
        : rectDef_s{-12.0f, listY + 32.0f, 276.0f, 196.0f, 2, 2};

    // Right panel title
    {
        const itemDef_s *tpl = rightTitleTpl ? rightTitleTpl : (titleTpl ? titleTpl : rowTpl);
        auto &part = Copy(pm.owned, tpl, menu);
        Ungate(part.item);
        part.item.window.name = "ob_cmap_title";
        if (rightTitleTpl && rightTitleTpl->window.rectClient.y < previewRect.y)
            part.item.window.rect = part.item.window.rectClient = rightTitleTpl->window.rectClient;
        else
            part.item.window.rect = part.item.window.rectClient = {previewRect.x, previewRect.y - 26.0f, previewRect.w, 24.0f, previewRect.horzAlign, previewRect.vertAlign};
        part.item.type = part.item.dataType = 1;
        part.item.typeData.textDef = &part.text;
        part.item.onEvent = nullptr;
        part.text.text = customMapTitleText;
        part.text.textExpData = nullptr;
        part.text.textscale = 0.42f;
        part.text.alignment = 0;
        part.text.textAlignMode = 8;
        part.text.textalignx = 0.0f;
        part.text.textaligny = 0.0f;
        part.text.textStyle = 3;
        for (float &c : part.item.window.foreColor) c = 1.0f;
        pm.items.push_back(&part.item);
        pm.previewTitleItem = &part.item;
    }

    // Right panel preview image
    {
        const itemDef_s *tpl = rightPreviewTpl ? rightPreviewTpl : rowTpl;
        auto &part = Copy(pm.owned, tpl, menu);
        Ungate(part.item);
        part.item.window.name = "ob_cmap_preview";
        part.item.window.rect = part.item.window.rectClient = previewRect;
        part.item.type = part.item.dataType = 0;
        part.item.typeData.textDef = nullptr;
        part.item.window.style = 3;
        part.item.window.dynamicFlags[0] = 4;
        part.item.onEvent = nullptr;
        for (float &c : part.item.window.foreColor) c = 1.0f;
        pm.items.push_back(&part.item);
        pm.previewImageItem = &part.item;
    }

    // Right panel description anchored directly beneath the preview image
    {
        const itemDef_s *tpl = rightDescTpl ? rightDescTpl : (titleTpl ? titleTpl : rowTpl);
        auto &part = Copy(pm.owned, tpl, menu);
        Ungate(part.item);
        part.item.window.name = "ob_cmap_desc";
        const rectDef_s descRect = {
            previewRect.x,
            previewRect.y + previewRect.h + 8.0f,
            previewRect.w,
            75.0f,
            previewRect.horzAlign,
            previewRect.vertAlign
        };
        part.item.window.rect = part.item.window.rectClient = descRect;
        part.item.window.staticFlags |= 0x800000;
        part.item.type = part.item.dataType = 1;
        part.item.typeData.textDef = &part.text;
        part.item.onEvent = nullptr;
        part.text.text = customMapDescText;
        part.text.textExpData = nullptr;
        part.text.alignment = 1;
        part.text.textAlignMode = 1;
        part.text.textalignx = 0.0f;
        part.text.textaligny = 14.0f;
        part.text.textscale = 0.28f;
        part.text.textStyle = 3;
        for (float &c : part.item.window.foreColor) c = 1.0f;
        pm.items.push_back(&part.item);
        pm.previewDescItem = &part.item;
    }

    menu->items = pm.items.data();
    menu->itemCount = int(pm.items.size());
    SyncCustomMapTab(pm);
    Com_Printf(14, "Mods: enabled CUSTOM MAPS tab on '%s' (%d custom map(s))\n",
        menu->window.name, int(activeModCustomMaps.size()));
}

void LaunchCustomMapFromMapMenu(UiContext *dc, menuDef_t *menu, const ActiveCustomMap &entry)
{
    Dvar_SetStringByName("ui_load_level", const_cast<char *>(entry.map.c_str()));
    Dvar_SetStringByName("ui_mapname", const_cast<char *>(entry.map.c_str()));
    if (Named(menu->window.name, "settings"))
    {
        Cbuf_AddText(0, "xupdatepartystate\n");
        Menus_CloseByName(0, dc, "settings");
        return;
    }
    if (choosingMap && Directory_StartZombieMapNotify(0, "startlevel 0"))
        return;
#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
    if (UI_SplitScreenStartZombieMap(0, "startlevel 0"))
        return;
#endif
    Menus_CloseAll(0, dc);
    ResetLocalSplit();
    CancelHostSelection();
    Dvar_SetBoolByName("onlinegame", false);
    Dvar_SetBoolByName("systemlink", false);
    Dvar_SetBoolByName("zombiemode", true);
    Dvar_SetBoolByName("arcademode", false);
    Dvar_SetBoolByName("zombietron", false);
    Dvar_SetStringByName("g_gametype", "zom");
    Cbuf_AddText(0, va("setclientbeingusedandprimaryandactive\nwait; wait; map %s\n", entry.map.c_str()));
}

itemDef_s *FindFirstStockMapItem(const PatchedMapMenu &pm)
{
    if (!pm.menu) return nullptr;
    for (int i = 0; i < pm.stockItemCount && i < pm.menu->itemCount; ++i)
    {
        itemDef_s *it = pm.menu->items[i];
        const auto &r = it->window.rect;
        if (it->type == 3 && it->typeData.textDef && r.x < -100.0f && r.y >= -145.0f && r.y <= 90.0f
            && (it->window.staticFlags & 0x100000) == 0)
            return it;
    }
    return nullptr;
}

void SwitchMapSelectTab(UiContext *dc, menuDef_t *menu, bool customTab)
{
    auto *pm = FindPatchedMapMenu(menu);
    if (!pm || activeModCustomMaps.empty()) return;
    customMapsTabActive = customTab;
    SyncCustomMapTab(*pm);
    if (customMapsTabActive)
    {
        const int targetRow = std::clamp(customMapSelectedIndex - customMapScrollOffset, 0,
            (std::min)(kCustomMapVisibleRows, int(activeModCustomMaps.size())) - 1);
        if (pm->rowItems[targetRow])
            Item_RunScript(0, dc, pm->rowItems[targetRow], va("play uin_navigation_over ; setFocus ob_cmap_row_%d ;", targetRow));
    }
    else if (itemDef_s *firstStock = FindFirstStockMapItem(*pm))
    {
        Item_SetFocus(0, dc, firstStock, firstStock->window.rect.x, firstStock->window.rect.y);
    }
}

void OpenCustomMaps(UiContext *dc, bool rescan = true)
{
    auto *source = Menus_FindByName(dc, "mods_menu");
    auto *levelsMenu = Menus_FindByName(dc, "levels");
    auto *levelsZombieMenu = Menus_FindByName(dc, "levels_zombie");
    auto *optGraphicsMenu = Menus_FindByName(dc, "options_graphics");
    menuDef_t *baseSource = levelsMenu ? levelsMenu : (optGraphicsMenu ? optGraphicsMenu : (source ? source : levelsZombieMenu));
    if (!baseSource) return;

    const itemDef_s *textTpl = nullptr;
    auto pickText = [&](menuDef_t *m) {
        if (!m || textTpl) return;
        for (int i = 0; i < m->itemCount; ++i)
            if (m->items[i]->type == 3 && m->items[i]->typeData.textDef) { textTpl = m->items[i]; return; }
    };
    pickText(levelsMenu);
    pickText(levelsZombieMenu);
    pickText(source);
    if (!textTpl) return;

    const itemDef_s *frameTpl = nullptr;
    auto pickMicrofiche = [&](menuDef_t *m) {
        if (!m || frameTpl) return;
        for (int i = 0; i < m->itemCount; ++i)
        {
            const auto *it = m->items[i];
            if (it->type == 0 && it->window.background && it->window.rect.w > 500.0f
                && Named(Material_GetName(it->window.background), "menu_sp_lobby_frame_outer_ingame"))
            {
                frameTpl = it;
                return;
            }
        }
    };
    pickMicrofiche(levelsMenu);
    pickMicrofiche(optGraphicsMenu);
    if (!frameTpl && levelsZombieMenu)
    {
        for (int i = 0; i < levelsZombieMenu->itemCount; ++i)
            if (levelsZombieMenu->items[i]->type == 0 && levelsZombieMenu->items[i]->window.background
                && levelsZombieMenu->items[i]->window.rect.w > 500.0f) { frameTpl = levelsZombieMenu->items[i]; break; }
    }

    const bool registered = Menus_FindByName(dc, customMenuName) == &customMenu.menu;
    if (!registered && dc->menuCount + 1 > int(sizeof(dc->Menus) / sizeof(dc->Menus[0]))) return;

    if (rescan)
    {
        ScanInstalledMods();
        modScrollOffset = 0;
        modSelectedIndex = 0;
        for (int i = 1; i < int(installedMods.size()); ++i)
        {
            if (CurrentMod(installedMods[i].folder))
            {
                modSelectedIndex = i;
                break;
            }
        }
    }

    customMenu.owned.clear();
    customMenu.items.clear();
    customNames.clear();
    std::memset(modRowItems, 0, sizeof(modRowItems));
    modPreviewTitleItem = modPreviewIconItem = modPreviewDescItem = modScrollItem = modLoadedBannerItem = nullptr;

    customMenu.menu = *baseSource;
    customMenu.menu.window.name = customMenuName;
    customMenu.menu.window.rect = customMenu.menu.window.rectClient = {0, 0, 640, 480, 4, 4};
    customMenu.menu.initialRectInfo = customMenu.menu.window.rect;
    customMenu.menu.window.border = 0;
    customMenu.menu.window.style = 0;
    customMenu.menu.window.dynamicFlags[0] = 0;
    customMenu.menu.ui3dWindowId = -1;
    customMenu.menu.fullScreen = 0;
    customMenu.menu.cursorItem[0] = -1;
    customMenu.menu.onKey = nullptr;
    customMenu.menu.visibleExp = {};
    customMenu.menu.rectXExp = {};
    customMenu.menu.rectYExp = {};
    customMenu.menu.showBits = 0;
    customMenu.menu.hideBits = ~0ULL;
    customMenu.menu.openFadingTime = customMenu.menu.closeFadingTime = 0;
    customMenu.menu.openSlideDirection = customMenu.menu.closeSlideDirection = 0;
    customMenu.menu.fadeTimeCounter = customMenu.menu.slideTimeCounter = -1;

    const char *events[] = {"onOpen", "onESC", "onClose"};
    for (int i = 0; i < 3; ++i)
    {
        customMenu.events[i].name = events[i];
        customMenu.events[i].eventScript = nullptr;
        customMenu.events[i].next = (i < 2) ? &customMenu.events[i + 1] : nullptr;
    }
    customMenu.events[0].eventScript = &customMenu.open;
    customMenu.menu.onEvent = customMenu.events;

    // 1. Centered BO1 microfiche popup frame
    if (frameTpl)
    {
        auto &frame = Copy(customMenu.owned, frameTpl, &customMenu.menu);
        Ungate(frame.item);
        frame.item.window.name = "mods_popup_frame";
        frame.item.window.rect = frame.item.window.rectClient = {-322.0f, -214.0f, 644.0f, 428.0f, 2, 2};
        frame.item.window.style = 3;
        frame.item.window.dynamicFlags[0] = 4 | 0x10000;
        for (float &c : frame.item.window.foreColor) c = 1.0f;
        frame.item.type = frame.item.dataType = 0;
        frame.item.onEvent = nullptr;
        customMenu.items.push_back(&frame.item);
    }
    else
    {
        auto &bg = customMenu.owned.emplace_back().item;
        bg.parent = &customMenu.menu;
        bg.window.name = "mods_popup_frame";
        bg.window.rect = bg.window.rectClient = {-292.0f, -194.0f, 584.0f, 388.0f, 2, 2};
        bg.window.style = 1;
        bg.window.border = 1;
        bg.window.borderSize = 1.0f;
        bg.window.borderColor[0] = 0.35f; bg.window.borderColor[1] = 0.48f;
        bg.window.borderColor[2] = 0.54f; bg.window.borderColor[3] = 0.85f;
        bg.window.dynamicFlags[0] = 4;
        bg.window.backColor[0] = 0.05f; bg.window.backColor[1] = 0.08f;
        bg.window.backColor[2] = 0.12f; bg.window.backColor[3] = 0.92f;
        bg.hideBits = ~0ULL;
        bg.ui3dWindowId = -1;
        customMenu.items.push_back(&bg);
    }

    // 2. Top-left MODS title + yellow "Mod loaded from: ..." subtitle
    {
        auto &title = Copy(customMenu.owned, textTpl, &customMenu.menu);
        Ungate(title.item);
        title.item.window.name = "mods_title";
        title.item.window.rect = title.item.window.rectClient = {-264.0f, -176.0f, 260.0f, 22.0f, 2, 2};
        title.item.window.style = 0;
        title.item.window.background = nullptr;
        title.item.type = title.item.dataType = 1;
        title.item.typeData.textDef = &title.text;
        title.item.onEvent = nullptr;
        title.text.text = "@MENU_MODS_CAPS";
        title.text.textExpData = nullptr;
        title.text.alignment = 0;
        title.text.textAlignMode = 8;
        title.text.textalignx = 0.0f;
        title.text.textaligny = 0.0f;
        title.text.textscale = 0.42f;
        title.text.textStyle = 3;
        for (float &c : title.item.window.foreColor) c = 1.0f;
        customMenu.items.push_back(&title.item);
    }
    {
        const char *activeGame = Dvar_GetString("fs_game");
        if (activeGame && *activeGame)
        {
            const char *prefix = UI_SafeTranslateString("MENU_MODS_LOADED_CAPS");
            if (!prefix || !std::strcmp(prefix, "MENU_MODS_LOADED_CAPS"))
                prefix = "Mod loaded from: ";
            std::snprintf(modLoadedText, sizeof(modLoadedText), "%s%s", prefix, activeGame);
        }
        else
        {
            modLoadedText[0] = 0;
        }
        auto &banner = Copy(customMenu.owned, textTpl, &customMenu.menu);
        Ungate(banner.item);
        banner.item.window.name = "mods_loaded_banner";
        banner.item.window.rect = banner.item.window.rectClient = {-264.0f, -151.0f, 528.0f, 16.0f, 2, 2};
        banner.item.window.style = 0;
        banner.item.window.background = nullptr;
        banner.item.type = banner.item.dataType = 1;
        banner.item.typeData.textDef = &banner.text;
        banner.item.onEvent = nullptr;
        banner.text.text = modLoadedText;
        banner.text.textExpData = nullptr;
        banner.text.alignment = 0;
        banner.text.textAlignMode = 8;
        banner.text.textalignx = 0.0f;
        banner.text.textaligny = 0.0f;
        banner.text.textscale = 0.27f;
        banner.text.textStyle = 3;
        banner.item.window.foreColor[0] = 0.953f;
        banner.item.window.foreColor[1] = 0.722f;
        banner.item.window.foreColor[2] = 0.212f;
        banner.item.window.foreColor[3] = 1.0f;
        customMenu.items.push_back(&banner.item);
        modLoadedBannerItem = &banner.item;
    }

    // 3. Scrollable left list (up to 14 visible rows, index 0 = UNMODDED BLACK OPS)
    const int visibleRows = (std::min)(kModVisibleRows, int(installedMods.size()));
    for (int r = 0; r < visibleRows; ++r)
    {
        customNames.push_back("custom_map_" + std::to_string(r));
        auto &row = Copy(customMenu.owned, textTpl, &customMenu.menu);
        Ungate(row.item);
        row.item.window.name = customNames.back().c_str();
        row.item.window.rect = row.item.window.rectClient = {-264.0f, -124.0f + float(r) * 19.0f, 214.0f, 17.0f, 2, 2};
        row.item.window.style = 1;
        row.item.window.background = nullptr;
        row.item.window.border = 0;
        row.item.window.dynamicFlags[0] = 4 | 0x10000;
        row.item.type = row.item.dataType = 3;
        row.item.typeData.textDef = &row.text;
        row.text.text = modRowLabels[r].c_str();
        row.text.textExpData = nullptr;
        row.text.alignment = 0;
        row.text.textAlignMode = 8;
        row.text.textalignx = 8.0f;
        row.text.textaligny = 0.0f;
        row.text.textscale = 0.29f;
        row.text.textStyle = 0;
        row.item.onEvent = nullptr;
        Event(row, 0, "action", "play uin_navigation_click ;");
        Event(row, 1, "onFocus", "play uin_navigation_over ; setcolor backcolor 1 1 1 1 ; setcolor forecolor 0 0 0 1 ;");
        Event(row, 2, "leaveFocus", "setcolor backcolor 0 0 0 .35 ; setcolor forecolor 1 1 1 1 ;");
        customMenu.items.push_back(&row.item);
        modRowItems[r] = &row.item;
    }

    // Scroll indicator below the 14th row when list overflows
    {
        auto &scroll = Copy(customMenu.owned, textTpl, &customMenu.menu);
        Ungate(scroll.item);
        scroll.item.window.name = "mods_scroll_indicator";
        scroll.item.window.rect = scroll.item.window.rectClient = {-264.0f, 148.0f, 214.0f, 16.0f, 2, 2};
        scroll.item.window.style = 0;
        scroll.item.window.background = nullptr;
        scroll.item.type = scroll.item.dataType = 1;
        scroll.item.typeData.textDef = &scroll.text;
        scroll.item.onEvent = nullptr;
        scroll.text.text = modScrollText;
        scroll.text.textExpData = nullptr;
        scroll.text.alignment = 0;
        scroll.text.textAlignMode = 8;
        scroll.text.textalignx = 8.0f;
        scroll.text.textaligny = 0.0f;
        scroll.text.textscale = 0.25f;
        scroll.text.textStyle = 3;
        scroll.item.window.foreColor[0] = 0.78f; scroll.item.window.foreColor[1] = 0.78f;
        scroll.item.window.foreColor[2] = 0.78f; scroll.item.window.foreColor[3] = 1.0f;
        customMenu.items.push_back(&scroll.item);
        modScrollItem = &scroll.item;
    }

    // 4. Right side preview panel: centered bold white mod name + golden crossed wrenches emblem + optional desc
    {
        auto &rtitle = Copy(customMenu.owned, textTpl, &customMenu.menu);
        Ungate(rtitle.item);
        rtitle.item.window.name = "mods_preview_title";
        rtitle.item.window.rect = rtitle.item.window.rectClient = {-12.0f, -126.0f, 276.0f, 28.0f, 2, 2};
        rtitle.item.window.style = 0;
        rtitle.item.window.background = nullptr;
        rtitle.item.type = rtitle.item.dataType = 1;
        rtitle.item.typeData.textDef = &rtitle.text;
        rtitle.item.onEvent = nullptr;
        rtitle.text.text = modPreviewTitleText;
        rtitle.text.textExpData = nullptr;
        rtitle.text.alignment = 1;
        rtitle.text.textAlignMode = 9;
        rtitle.text.textalignx = 0.0f;
        rtitle.text.textaligny = 0.0f;
        rtitle.text.textscale = 0.44f;
        rtitle.text.textStyle = 3;
        for (float &c : rtitle.item.window.foreColor) c = 1.0f;
        customMenu.items.push_back(&rtitle.item);
        modPreviewTitleItem = &rtitle.item;
    }
    {
        auto &icon = customMenu.owned.emplace_back();
        icon.item.parent = &customMenu.menu;
        icon.item.window.name = "mods_preview_icon";
        icon.item.window.rect = icon.item.window.rectClient = {51.0f, -72.0f, 150.0f, 150.0f, 2, 2};
        icon.item.window.style = 3;
        icon.item.window.dynamicFlags[0] = 4 | 0x10000;
        for (float &c : icon.item.window.foreColor) c = 1.0f;
        icon.item.hideBits = ~0ULL;
        icon.item.ui3dWindowId = -1;
        Material *wrenches = Material_RegisterModIwi("playlist_custom", "playlist_coop_zombie");
        if (!wrenches) wrenches = Material_RegisterHandle("playlist_coop_zombie", 7);
        icon.item.window.background = wrenches;
        customMenu.items.push_back(&icon.item);
        modPreviewIconItem = &icon.item;
    }
    {
        auto &desc = Copy(customMenu.owned, textTpl, &customMenu.menu);
        Ungate(desc.item);
        desc.item.window.name = "mods_preview_desc";
        desc.item.window.rect = desc.item.window.rectClient = {-12.0f, 88.0f, 276.0f, 82.0f, 2, 2};
        desc.item.window.style = 0;
        desc.item.window.background = nullptr;
        desc.item.window.staticFlags |= 0x800000;
        desc.item.type = desc.item.dataType = 1;
        desc.item.typeData.textDef = &desc.text;
        desc.item.onEvent = nullptr;
        desc.text.text = modPreviewDescText;
        desc.text.textExpData = nullptr;
        desc.text.alignment = 1;
        desc.text.textAlignMode = 1;
        desc.text.textalignx = 0.0f;
        desc.text.textaligny = 14.0f;
        desc.text.textscale = 0.27f;
        desc.text.textStyle = 3;
        for (float &c : desc.item.window.foreColor) c = 1.0f;
        customMenu.items.push_back(&desc.item);
        modPreviewDescItem = &desc.item;
    }

    // 5. Native BO1 bottom-left Back button
    {
        const itemDef_s *backTpl = FindTemplateBackItem(dc, levelsZombieMenu ? levelsZombieMenu : levelsMenu);
        auto &back = Copy(customMenu.owned, backTpl ? backTpl : textTpl, &customMenu.menu);
        Ungate(back.item);
        back.item.window.name = "directory_back";
        if (!backTpl)
        {
            back.item.window.rect = back.item.window.rectClient = {-264.0f, 198.0f, 90.0f, 20.0f, 2, 2};
            back.text.text = "@PLATFORM_BACK";
            back.text.textAlignMode = 8;
            back.text.textalignx = 0.0f;
            back.text.textaligny = 0.0f;
            back.text.textscale = 0.30f;
            back.text.textStyle = 3;
        }
        else
        {
            back.text.text = "@PLATFORM_BACK";
            back.text.textExpData = nullptr;
        }
        back.item.onEvent = nullptr;
        Event(back, 0, "action", "play uin_navigation_click ;");
        Event(back, 1, "onFocus", "play uin_navigation_over ; setcolor forecolor .953 .722 .212 1 ;");
        Event(back, 2, "leaveFocus", "setcolor forecolor 1 1 1 1 ;");
        customMenu.items.push_back(&back.item);
    }

    SyncModsPopupState();
    const int initialRow = std::clamp(modSelectedIndex - modScrollOffset, 0, (std::max)(0, visibleRows - 1));
    std::snprintf(modOpenAction, sizeof(modOpenAction), "setFocus custom_map_%d ;", initialRow);
    customMenu.open.action = modOpenAction;
    Finish(customMenu);
    Com_Printf(14, "Mods: opened MODS popup (%d entries, active='%s')\n",
        int(installedMods.size()), Dvar_GetString("fs_game"));
    if (!registered) dc->Menus[dc->menuCount++] = &customMenu.menu;
    Menus_OpenByName(0, dc, customMenuName);
}
} // namespace

bool Directory_ZombiesPrepareMenus(UiContext *dc)
{
    if (!dc) return false;
    if (Menus_FindByName(dc, browserName) && Menus_FindByName(dc, hostName)
        && Menus_FindByName(dc, passwordName)) return true;
    auto *source = Menus_FindByName(dc, "mods_menu");
    if (!source || dc->menuCount + 3 > int(sizeof(dc->Menus) / sizeof(dc->Menus[0]))) return false;
    const itemDef_s *text = nullptr, *list = nullptr;
    for (int i = 0; i < source->itemCount; ++i)
    {
        auto *item = source->items[i];
        if (item->type == 3 && item->typeData.textDef) text = item;
        if (item->type == 4 && item->typeData.textDef) list = item;
    }
    if (!text || !list) return false;
    _Dvar_RegisterString("g_password", "", 0, "Server password");
    _Dvar_RegisterString("password", "", 2, "Password for joining a server");
    _Dvar_RegisterInt("bo1_zombie_maxplayers", 4, 1, 4, 1, "Maximum Zombies co-op players");
    sets.emplace_back(); auto &set = sets.back();

    Panel(set.browser, source, browserName, "@OPENBLOPS_ZOMBIES_BROWSER");
    Control(set.browser, text, "directory_counts", browserCounts, 32, 65, 576, 24, 1);
    // Native feeder 2 supplies sorting, selection and the validated directory
    // rows, exactly as in MP. SP uses text for password/type columns.
    Control(set.browser, text, "header_password", "@MENU_PASSWORD", 32, 96, 76, 24, 1);
    auto &serverHeader = Control(set.browser, text, "header_server", "@PLATFORM_SERVER_NAME_CAPS", 114, 96, 220, 24);
    serverHeader.scripts[0].action = "uiScript ServerSort 3 ;";
    auto &mapHeader = Control(set.browser, text, "header_map", "@MENU_MAP", 338, 96, 172, 24);
    mapHeader.scripts[0].action = "uiScript ServerSort 4 ;";
    auto &playersHeader = Control(set.browser, text, "header_players", "@MENU_PLAYERS", 514, 96, 90, 24);
    playersHeader.scripts[0].action = "uiScript ServerSort 5 ;";
    auto &servers = Control(set.browser, list, "browser", nullptr, 32, 124, 576, 242, 4);
    servers.list = *list->typeData.textDef->textTypeData.focusItemDef->focusTypeData.listBox;
    servers.focus.focusTypeData.listBox = &servers.list;
    servers.list.special = 2; servers.list.numColumns = 6;
    servers.list.elementHeight = 22; servers.list.elementWidth = 576;
    servers.text.textalignx = 4.0f;
    servers.text.textaligny = -4.0f;
    servers.list.cursorPos[0] = servers.list.startPos[0] = servers.list.endPos[0] = 0;
    servers.list.rows = nullptr; servers.list.rowCount = servers.list.maxRows = 0;
    servers.list.notselectable = 0; servers.list.noScrollBars = 0;
    const float x[] = {0, 0, 0, 82, 306, 482}, width[] = {0, 0, 78, 220, 172, 90};
    for (int i = 0; i < 6; ++i)
    {
        servers.list.columnInfo[i] = {};
        servers.list.columnInfo[i].maxChars = i == 3 ? 48 : 32;
        servers.list.columnInfo[i].rect = {x[i], 0, width[i], 22, 0, 0};
    }
    Event(servers, 3, "doubleClick", "uiScript JoinServer ;");
    Control(set.browser, text, "directory_status", browserStatus, 32, 374, 576, 50, 1).item.window.staticFlags |= 0x800000;
#ifdef KISAK_NX
    Control(set.browser, text, "directory_refresh", "@OPENBLOPS_ZOMBIE_REFRESH", 32, 434, 150, 28);
    Control(set.browser, text, "directory_join", "@OPENBLOPS_ZOMBIE_JOIN", 224, 434, 170, 28);
#else
    Control(set.browser, text, "directory_refresh", "@MENU_REFRESH", 32, 434, 150, 28);
    Control(set.browser, text, "directory_join", "@MENU_JOIN_SERVER_CAPS", 224, 434, 170, 28);
#endif
    Control(set.browser, text, "directory_back", "@MENU_BACK", 500, 434, 108, 28);
    set.browser.open.action = "setDvar ui_netSource 0 ; setDvar ui_serverBrowserMenu server_browser_unranked ; "
        "setDvar ui_browserGameMode 0 ; setDvar ui_browserMap 0 ; setDvar ui_joinGametype 0 ; "
        "setDvar ui_browserShowEmpty 1 ; setDvar ui_browserShowFull 1 ; setDvar ui_browserShowPassword -1 ; "
        "uiScript PopulateServers ; setFocus browser ;";
    Finish(set.browser);

    Panel(set.host, source, hostName, "@OPENBLOPS_HOST_ZOMBIES");
    Control(set.host, text, "directory_map", mapCaption, 48, 92, 544, 28, 1);
    Control(set.host, text, "directory_change_map", "@OPENBLOPS_CHANGE_MAP", 48, 130, 544, 28);
    Field(set.host, text, "directory_server_name", "@PLATFORM_SERVER_NAME_CAPS", "bo1_directory_name", 186, 48);
    Field(set.host, text, "directory_host_password", "@MENU_PASSWORD", "g_password", 226, 32);
    Control(set.host, text, "limit_label", "@MENU_MAXIMUM_PLAYERS", 48, 266, 184, 28, 1);
    auto &limit = Control(set.host, text, "directory_maxplayers", nullptr, 242, 266, 350, 28, 10);
    limit.item.dvar = "bo1_zombie_maxplayers"; limit.focus.focusTypeData.multi = &limit.multi;
    limit.multi.count = 4;
    static const char *values[] = {"1", "2", "3", "4"};
    for (int i = 0; i < 4; ++i) { limit.multi.dvarList[i] = values[i]; limit.multi.dvarValue[i] = float(i + 1); }
    Control(set.host, text, "directory_host_notice", hostNotice, 48, 322, 544, 56, 1).item.window.staticFlags |= 0x800000;
    Control(set.host, text, "directory_start", "@MPUI_START_MATCH_CAPS", 48, 434, 200, 28);
    Control(set.host, text, "directory_back", "@MENU_BACK", 500, 434, 108, 28);
#ifdef KISAK_NX
    // A controller needs a focused item to act on (Directory_HandleControllerKey).
    set.host.open.action = "setFocus directory_change_map ;";
#endif
    Finish(set.host);

    Panel(set.password, source, passwordName, "@OPENBLOPS_SERVER_PASSWORD");
    set.password.menu.fullScreen = 0;
    Field(set.password, text, "directory_join_password", "@MENU_PASSWORD", "ui_directory_joinPassword", 200, 32);
    Event(set.password.owned.back(), 3, "onAccept", "uiScript JoinServer ;");
    Control(set.password, text, "directory_password_accept", "@MENU_JOIN_SERVER_CAPS", 242, 270, 150, 28);
    Control(set.password, text, "directory_password_cancel", "@MENU_CANCEL_CAPS", 442, 270, 150, 28);
    set.password.open.action = "setFocus directory_join_password ;";
    Finish(set.password);
    for (auto *menu : {&set.browser.menu, &set.host.menu, &set.password.menu}) dc->Menus[dc->menuCount++] = menu;
    return true;
}

void Directory_MenuOpening(int localClientNum, UiContext *dc, menuDef_t *menu)
{
    if (localClientNum || !menu) return;
    PatchEntry(menu);
    PatchMapSelectMenu(dc, menu);
    if (Named(menu->window.name, "main_online") || Named(menu->window.name, "menu_xboxlive"))
    {
        Directory_ZombiesPrepareMenus(dc);
        ScanActiveModCustomMaps();
    }
    if (Named(menu->window.name, hostName))
    {
        ScanActiveModCustomMaps();
        configuringHost = true;
        choosingMap = false;
        startingHost = false;
        startingHostLeftMenu = false;
        if (!ValidMap(selectedMap.c_str()))
            selectedMap = "zombie_theater";
        UpdateHostMapCaption();
    }
    if (Named(menu->window.name, "error_popmenu") && startingHost)
    {
        startingHost = false;
        startingHostLeftMenu = false;
        runningHostMap.clear();
        Dvar_SetBoolByName("bo1_directory_publish", false);
    }
    if (Named(menu->window.name, "main_online") && !startingHost)
    {
        configuringHost = choosingMap = false;
        Dvar_SetBoolByName("bo1_directory_publish", false);
    }
}

void Directory_PostOpenMenu(int localClientNum, UiContext *dc, menuDef_t *menu)
{
    if (localClientNum || !dc || !menu || !menu->window.name) return;
    if ((!Named(menu->window.name, "levels_zombie") && !Named(menu->window.name, "settings"))
        || activeModCustomMaps.empty())
        return;
    auto *pm = FindPatchedMapMenu(menu);
    if (!pm) return;
    if (customMapsTabActive)
    {
        const int targetRow = std::clamp(customMapSelectedIndex - customMapScrollOffset, 0,
            (std::min)(kCustomMapVisibleRows, int(activeModCustomMaps.size())) - 1);
        if (pm->rowItems[targetRow])
            Item_SetFocus(localClientNum, dc, pm->rowItems[targetRow],
                pm->rowItems[targetRow]->window.rect.x, pm->rowItems[targetRow]->window.rect.y);
    }
    else if (itemDef_s *firstStock = FindFirstStockMapItem(*pm))
    {
        Item_SetFocus(localClientNum, dc, firstStock, firstStock->window.rect.x, firstStock->window.rect.y);
    }
}

bool Directory_HandleMenuEvent(int localClientNum, UiContext *dc, itemDef_s *item, const char *event)
{
    if (localClientNum || !item || !item->parent) return false;
    const char *menu = item->parent->window.name;
    const bool action = Named(event, "action");
    const bool onFocus = Named(event, "onFocus") && IsRealMenuItem(item->parent, item);
    // Native lifecycle events use a temporary item with only parent/onEvent
    // initialized. Its window and control fields must not be inspected.
    const char *name = (action || onFocus) ? item->window.name : nullptr;
    if (Named(menu, passwordName))
    {
        if ((action && Named(name, "directory_password_accept"))
            || (Named(event, "onAccept") && Named(item->dvar, "ui_directory_joinPassword")))
            return Directory_AcceptJoinPassword();
        if (Named(event, "onClose")) Directory_CancelJoinPassword();
        if (Named(event, "onESC") || (action && Named(name, "directory_password_cancel")))
        {
            Directory_CancelJoinPassword(); Menus_CloseByName(0, dc, passwordName); return true;
        }
    }
    if (Named(menu, "levels_zombie") && choosingMap && Named(event, "onESC"))
    {
        choosingMap = false;
        ReopenHostAfterMapPicker(dc);
        return true;
    }
    if ((Named(menu, browserName) || Named(menu, hostName) || Named(menu, customMenuName))
        && (Named(event, "onESC") || (action && Named(name, "directory_back"))))
    {
        Back(dc, menu); return true;
    }
    if (onFocus)
    {
        if (Named(menu, customMenuName) && name && !std::strncmp(name, "custom_map_", 11))
        {
            const int row = std::atoi(name + 11);
            const int idx = modScrollOffset + row;
            if (row >= 0 && idx >= 0 && idx < int(installedMods.size()))
            {
                modSelectedIndex = idx;
                SyncModsPopupState();
            }
            return false;
        }
        if ((Named(menu, "levels_zombie") || Named(menu, "settings"))
            && name && !std::strncmp(name, "ob_cmap_row_", 12))
        {
            const int row = std::atoi(name + 12);
            const int idx = customMapScrollOffset + row;
            if (row >= 0 && idx >= 0 && idx < int(activeModCustomMaps.size()))
            {
                customMapSelectedIndex = idx;
                if (auto *pm = FindPatchedMapMenu(item->parent))
                    SyncCustomMapTab(*pm);
            }
            return false;
        }
        return false;
    }
    if (!action) return false;
    if (Named(menu, "main_online") && Named(name, customButtonName))
    {
        CancelHostSelection();
        OpenCustomMaps(dc);
        return true;
    }
    if (Named(menu, customMenuName))
    {
        if (name && !std::strncmp(name, "custom_map_", 11))
        {
            const int row = std::atoi(name + 11);
            const int idx = modScrollOffset + row;
            if (row >= 0 && idx >= 0 && idx < int(installedMods.size()))
                ActivateSelectedMod(dc, installedMods[idx]);
            return true;
        }
    }
    if (Named(menu, "levels_zombie") || Named(menu, "settings"))
    {
        if (Named(name, "ob_map_tab_stock"))
        {
            SwitchMapSelectTab(dc, item->parent, false);
            return true;
        }
        if (Named(name, "ob_map_tab_custom"))
        {
            SwitchMapSelectTab(dc, item->parent, true);
            return true;
        }
        if (name && !std::strncmp(name, "ob_cmap_row_", 12))
        {
            const int row = std::atoi(name + 12);
            const int idx = customMapScrollOffset + row;
            if (row >= 0 && idx >= 0 && idx < int(activeModCustomMaps.size()))
                LaunchCustomMapFromMapMenu(dc, item->parent, activeModCustomMaps[idx]);
            return true;
        }
    }
    if (Named(menu, "main_online")) CancelHostSelection();
    if (Named(menu, "main_online") && Named(name, "online_button1"))
    {
        ResetLocalSplit();
        Dvar_SetBoolByName("bo1_directory_publish", false);
        Dvar_SetBoolByName("onlinegame", false); Dvar_SetBoolByName("systemlink", false);
        Dvar_SetStringByName("ui_gametype", "zom");
        Item_RunScript(0, dc, item, "play uin_navigation_click ; setDvar menu_parent_3d_tv_name main_online ; setDvar next_menu_name menu_xboxlive ; open blackout_3d_tv ;");
        return true;
    }
    if (Named(name, "directory_zombie_browser"))
    {
        ResetLocalSplit(); CancelHostSelection();
        Dvar_SetBoolByName("bo1_directory_enabled", true);
        if (Directory_ZombiesPrepareMenus(dc)) Menus_OpenByName(0, dc, browserName);
        return true;
    }
    if (Named(name, "directory_zombie_host")) { OpenHost(dc); return true; }
    if (Named(menu, browserName))
    {
        if (Named(name, "directory_refresh")) { UI_StartServerRefresh(0, dc->contextIndex, 1); return true; }
        if (Named(name, "directory_join")) { UI_RunMenuScript_JoinServer(0, dc->contextIndex); return true; }
    }
    if (Named(menu, hostName))
    {
        if (Named(name, "directory_start")) return Directory_StartHostMatch();
        if (Named(name, "directory_change_map"))
        {
            choosingMap = true;
            Dvar_SetBoolByName("onlinegame", false); Dvar_SetBoolByName("systemlink", false);
            Item_RunScript(0, dc, item, "setDvar menu_parent_3d_tv_name main_online ; setDvar next_menu_name levels_zombie ; open blackout_3d_tv ;");
            return true;
        }
    }
    return false;
}

// A player in someone else's Zombies game (joined through the directory or
// direct connect) has onlinegame 0 and systemlink 1, and systemlinkparty is not
// a dvar here. The pause menu reads that as a solo game: it shows RESTART LEVEL,
// and its QUIT button, whose branches all want either a running server or
// onlinegame with systemlinkparty, opens nothing. The pause menu alone reads
// both as set, as it would for a co-op client in the retail game: RESTART LEVEL
// shows greyed and QUIT opens popup_coop_client_quit, which disconnects.
bool Directory_ZombiesGuestMenuDvar(const itemDef_s *item, const char *dvarName)
{
    if (!item || !item->parent || !Named(item->parent->window.name, "pausedmenu"))
        return false;
    if (!Named(dvarName, "onlinegame") && !Named(dvarName, "systemlinkparty"))
        return false;
    return Dvar_GetBool("zombiemode") && !com_sv_running->current.enabled
        && CL_GetLocalClientConnectionState(0) >= CA_CONNECTED;
}

bool Directory_IsHiddenMapTabItem(int, const itemDef_s *item)
{
    if (!item || !item->parent || !item->parent->window.name)
        return false;
    const char *menuName = item->parent->window.name;
    if (!Named(menuName, "levels_zombie") && !Named(menuName, "settings"))
        return false;

    const char *name = item->window.name;
    if (name && !std::strncmp(name, "ob_map_tab_", 11))
        return activeModCustomMaps.empty();

    if (name && !std::strncmp(name, "ob_cmap_", 8))
    {
        if (activeModCustomMaps.empty() || !customMapsTabActive)
            return true;
        if (!std::strncmp(name, "ob_cmap_row_", 12))
        {
            const int row = std::atoi(name + 12);
            const int visibleCount = (std::max)(0, (std::min)(kCustomMapVisibleRows, int(activeModCustomMaps.size()) - customMapScrollOffset));
            return row < 0 || row >= visibleCount;
        }
        if (Named(name, "ob_cmap_scroll"))
            return int(activeModCustomMaps.size()) <= kCustomMapVisibleRows;
        return false;
    }

    if (activeModCustomMaps.empty() || !customMapsTabActive)
        return false;

    // On CUSTOM MAPS tab, keep outer frames, header title, and Back button; hide stock map rows & right panel.
    const auto &r = item->window.rect;
    if (r.w >= 500.0f) return false;
    if (r.y < -150.0f) return false;
    if (r.y >= 175.0f || Label(item, "@PLATFORM_BACK") || Label(item, "@MENU_BACK")) return false;
    return true;
}

bool Directory_HandleZombiesControllerKey(int localClientNum, UiContext *dc, menuDef_t *menu, int key)
{
    if (localClientNum || !dc || !menu || !menu->window.name) return false;
    const char *name = menu->window.name;
    const bool up = key == K_UPARROW || key == K_DPAD_UP || key == K_APAD_UP;
    const bool down = key == K_DOWNARROW || key == K_DPAD_DOWN || key == K_APAD_DOWN;
    const bool left = key == K_LEFTARROW || key == K_DPAD_LEFT || key == K_APAD_LEFT;
    const bool right = key == K_RIGHTARROW || key == K_DPAD_RIGHT || key == K_APAD_RIGHT;

    if (Named(name, customMenuName))
    {
        const int cursor = Menu_GetCursorItem(dc->contextIndex, menu);
        const char *focusedName = (cursor >= 0 && cursor < menu->itemCount) ? menu->items[cursor]->window.name : nullptr;
        if (key == K_BUTTON_B || key == K_ESCAPE)
        {
            Back(dc, customMenuName);
            return true;
        }
        if (key == K_BUTTON_A)
        {
            if (Named(focusedName, "directory_back"))
            {
                Back(dc, customMenuName);
                return true;
            }
            if (modSelectedIndex >= 0 && modSelectedIndex < int(installedMods.size()))
            {
                ActivateSelectedMod(dc, installedMods[modSelectedIndex]);
                return true;
            }
            return false;
        }
        if ((up || down) && !installedMods.empty())
        {
            const int prevIdx = modSelectedIndex;
            const int maxIdx = int(installedMods.size()) - 1;
            if (up)
                modSelectedIndex = (modSelectedIndex > 0) ? (modSelectedIndex - 1) : maxIdx;
            else
                modSelectedIndex = (modSelectedIndex < maxIdx) ? (modSelectedIndex + 1) : 0;

            if (modSelectedIndex != prevIdx)
            {
                const int oldScroll = modScrollOffset;
                SyncModsPopupState();
                const int targetRow = std::clamp(modSelectedIndex - modScrollOffset, 0, (std::min)(kModVisibleRows, int(installedMods.size())) - 1);
                if (modRowItems[targetRow])
                {
                    if (oldScroll != modScrollOffset)
                        Item_RunScript(0, dc, modRowItems[targetRow], va("play uin_navigation_over ; setFocus custom_map_%d ;", targetRow));
                    else
                        Item_RunScript(0, dc, modRowItems[targetRow], va("setFocus custom_map_%d ;", targetRow));
                }
            }
            return true;
        }
        return false;
    }

    if ((Named(name, "levels_zombie") || Named(name, "settings")) && !activeModCustomMaps.empty())
    {
        if (key == K_BUTTON_LSHLDR)
        {
            if (customMapsTabActive) SwitchMapSelectTab(dc, menu, false);
            return true;
        }
        if (key == K_BUTTON_RSHLDR)
        {
            if (!customMapsTabActive) SwitchMapSelectTab(dc, menu, true);
            return true;
        }
        const int cursor = Menu_GetCursorItem(dc->contextIndex, menu);
        const char *focusedName = (cursor >= 0 && cursor < menu->itemCount) ? menu->items[cursor]->window.name : nullptr;
        const bool onTab = Named(focusedName, "ob_map_tab_stock") || Named(focusedName, "ob_map_tab_custom");
        if (onTab)
        {
            if (left)
            {
                if (customMapsTabActive) SwitchMapSelectTab(dc, menu, false);
                return true;
            }
            if (right)
            {
                if (!customMapsTabActive) SwitchMapSelectTab(dc, menu, true);
                return true;
            }
            if (down)
            {
                if (auto *pm = FindPatchedMapMenu(menu))
                {
                    itemDef_s *target = customMapsTabActive ? pm->rowItems[0] : FindFirstStockMapItem(*pm);
                    if (target)
                        Item_SetFocus(0, dc, target, target->window.rect.x, target->window.rect.y);
                }
                return true;
            }
            if (key == K_BUTTON_A)
            {
                SwitchMapSelectTab(dc, menu, Named(focusedName, "ob_map_tab_custom"));
                return true;
            }
        }
        if (!Named(name, "settings") && (left || right))
        {
            if (left && customMapsTabActive)
                SwitchMapSelectTab(dc, menu, false);
            else if (right && !customMapsTabActive)
                SwitchMapSelectTab(dc, menu, true);
            return true;
        }
        if (!customMapsTabActive)
            return false;

        if (key == K_BUTTON_A)
        {
            if (customMapSelectedIndex >= 0 && customMapSelectedIndex < int(activeModCustomMaps.size()))
            {
                LaunchCustomMapFromMapMenu(dc, menu, activeModCustomMaps[customMapSelectedIndex]);
                return true;
            }
            return false;
        }
        if (up || down)
        {
            auto *pm = FindPatchedMapMenu(menu);
            const int maxIdx = int(activeModCustomMaps.size()) - 1;
            const int prevIdx = customMapSelectedIndex;
            if (up)
                customMapSelectedIndex = (customMapSelectedIndex > 0) ? (customMapSelectedIndex - 1) : maxIdx;
            else
                customMapSelectedIndex = (customMapSelectedIndex < maxIdx) ? (customMapSelectedIndex + 1) : 0;

            if (pm && customMapSelectedIndex != prevIdx)
            {
                const int oldScroll = customMapScrollOffset;
                SyncCustomMapTab(*pm);
                const int targetRow = std::clamp(customMapSelectedIndex - customMapScrollOffset, 0,
                    (std::min)(kCustomMapVisibleRows, int(activeModCustomMaps.size())) - 1);
                if (pm->rowItems[targetRow])
                {
                    if (oldScroll != customMapScrollOffset)
                        Item_RunScript(0, dc, pm->rowItems[targetRow], va("play uin_navigation_over ; setFocus ob_cmap_row_%d ;", targetRow));
                    else
                        Item_RunScript(0, dc, pm->rowItems[targetRow], va("setFocus ob_cmap_row_%d ;", targetRow));
                }
            }
            return true;
        }
    }
    return false;
}

bool Directory_StartZombieMapNotify(int localClientNum, const char *notify)
{
    if (localClientNum || !choosingMap || !Named(notify, "startlevel 0")) return false;
    const std::string map = Dvar_GetString("ui_load_level");
    choosingMap = false;
    if (ValidMap(map.c_str()))
    {
        selectedMap = map;
        UpdateHostMapCaption();
        hostNotice[0] = 0;
    }
    else
        I_strncpyz(hostNotice, UI_SafeTranslateString("OPENBLOPS_ZOMBIES_MAP_HINT"), sizeof(hostNotice));
    // Complete native picker callbacks first; none may re-enable solo mode
    // after the co-op launch has selected its four-client memory allocation.
    auto *dc = &UI_GetInfo(0)->uiDC;
    ReopenHostAfterMapPicker(dc);
    return true;
}
void Directory_ApplyHostPlayerLimit(const char *, bool)
{
    // A player over the internet (not LAN or this machine) is sent snapshots
    // only up to sv_maxRate bytes a second, saved in config.cfg at its 5000
    // default: a few of the 20 snapshots a second, and gaps of a second after
    // big ones, so other players and the AI jump. A host raises it to the
    // client's own 25000 cap.
    if (Dvar_GetInt("sv_maxRate") < 25000)
        Dvar_SetIntByName("sv_maxRate", 25000);
    const int capacity = std::clamp(Dvar_GetInt("bo1_zombie_maxplayers"), 1, 4);
    Dvar_SetIntByName("sv_maxclients", capacity);
    Dvar_SetIntByName("party_maxplayers", capacity);
}
bool Directory_StartHostMatch()
{
    ScanActiveModCustomMaps();
    if (!configuringHost || !ValidMap(selectedMap.c_str())) return false;
    const std::string map = selectedMap, name = Dvar_GetString("bo1_directory_name"), password = Dvar_GetString("g_password");
    startingHost = true;
    startingHostLeftMenu = false;
    Menus_CloseAll(0, &UI_GetInfo(0)->uiDC);
    ResetLocalSplit();
    Dvar_SetStringByName("bo1_directory_name", const_cast<char *>(name.c_str()));
    Dvar_SetStringByName("sv_hostname", const_cast<char *>(name.empty() ? "OpenBLOPS Zombies" : name.c_str()));
    Dvar_SetStringByName("g_password", const_cast<char *>(password.c_str()));
    Dvar_SetBoolByName("onlinegame", false); Dvar_SetBoolByName("systemlink", true);
    for (const char *flag : {"splitscreen", "xblive_privatematch", "xblive_rankedmatch", "xblive_wagermatch", "xblive_basictraining", "xblive_theater", "playlist_enabled", "arcademode"})
        Dvar_SetBoolByName(flag, false);
    Directory_ApplyHostPlayerLimit("zom", true);
    Dvar_SetStringByName("g_gametype", "zom");
    Dvar_SetBoolByName("bo1_directory_enabled", true);
    Dvar_SetBoolByName("bo1_directory_publish", true);
    runningHostMap = map; configuringHost = false;
    Cbuf_AddText(0, va("setclientbeingusedandprimaryandactive\nwait; wait; map %s\n", map.c_str()));
    Com_Printf(14, "Directory host: starting public Zombies on %s\n", map.c_str());
    return true;
}
void Directory_FrontendFrame()
{
    if (startingHost)
    {
        if (!Com_IsMenuLevel(nullptr))
        {
            startingHostLeftMenu = true;
            if (!I_stricmp(runningHostMap.c_str(), Dvar_GetString("mapname")))
                startingHost = false;
        }
        else if (startingHostLeftMenu)
        {
            startingHost = false;
            startingHostLeftMenu = false;
            runningHostMap.clear();
            Dvar_SetBoolByName("bo1_directory_publish", false);
        }
    }
    if (!runningHostMap.empty() && !startingHost
        && (!com_sv_running->current.enabled || Com_IsMenuLevel(nullptr)))
    {
        Dvar_SetBoolByName("bo1_directory_publish", false); runningHostMap.clear();
    }
    std::snprintf(browserStatus, sizeof(browserStatus), "%s", Directory_Status());
    int players = 0;
    for (int i = 0; i < cls.numunrankedservers; ++i) players += cls.unrankedServers[i].clients;
    std::snprintf(browserCounts, sizeof(browserCounts), UI_SafeTranslateString("OPENBLOPS_BROWSER_COUNTS"),
        players, cls.numunrankedservers);
}
bool Directory_IsStockZombieMap(const char *map)
{
    return IsStockZombieMapName(map);
}
static std::string StripZoneExtLower(const char *filename)
{
    std::string lower = filename ? filename : "";
    for (char &c : lower) c = char(std::tolower((unsigned char)c));
    if (lower.size() > 3 && !lower.compare(lower.size() - 3, 3, ".ff"))
        lower.resize(lower.size() - 3);
    else if (lower.size() > 4 && !lower.compare(lower.size() - 4, 4, ".kbz"))
        lower.resize(lower.size() - 4);
    else
        return {};
    return lower;
}
static bool ModDirHasMapZoneFile(const std::string &modDir, const char *map)
{
    if (!map || !*map) return false;
    std::string lowerMap = map;
    for (char &c : lowerMap) c = char(std::tolower((unsigned char)c));
    for (const char *ext : {"ff", "kbz"})
    {
        int fileCount = 0;
        const char **files = (const char **)Sys_ListFiles(const_cast<char *>(modDir.c_str()), const_cast<char *>(ext), nullptr, &fileCount, 0);
        bool found = false;
        for (int j = 0; files && j < fileCount; ++j)
        {
            if (StripZoneExtLower(files[j]) == lowerMap)
            {
                found = true;
                break;
            }
        }
        FS_FreeFileList(files);
        if (found) return true;
    }
    return false;
}
static bool ModDirHasAnyPlayableAsset(const std::string &modDir)
{
    for (const char *ext : {"ff", "kbz"})
    {
        int fileCount = 0;
        const char **files = (const char **)Sys_ListFiles(const_cast<char *>(modDir.c_str()), const_cast<char *>(ext), nullptr, &fileCount, 0);
        bool found = false;
        for (int j = 0; files && j < fileCount; ++j)
        {
            std::string lower = files[j];
            for (char &c : lower) c = char(std::tolower((unsigned char)c));
            if (IsModZoneFile(lower)) { found = true; break; }
        }
        FS_FreeFileList(files);
        if (found) return true;
    }
    const std::string zoneCommon = modDir + "\\zone\\Common";
    for (const char *ext : {"ff", "kbz"})
    {
        int n = 0;
        const char **zf = (const char **)Sys_ListFiles(const_cast<char *>(zoneCommon.c_str()), const_cast<char *>(ext), nullptr, &n, 0);
        FS_FreeFileList(zf);
        if (n > 0) return true;
    }
    const std::string mainDir = modDir + "\\main";
    int n = 0;
    const char **iwds = (const char **)Sys_ListFiles(const_cast<char *>(mainDir.c_str()), const_cast<char *>("iwd"), nullptr, &n, 0);
    FS_FreeFileList(iwds);
    return n > 0;
}
bool Directory_ActiveModEditsMap(const char *map)
{
    const char *fsGame = Dvar_GetString("fs_game");
    if (!fsGame || !*fsGame || !map || !*map) return false;

    std::string relMod = fsGame;
    for (char &c : relMod)
        if (c == '/') c = '\\';
    while (!relMod.empty() && relMod.back() == '\\')
        relMod.pop_back();
    if (relMod.empty()) return false;

    std::string lowerMap = map;
    for (char &c : lowerMap) c = char(std::tolower((unsigned char)c));
    const std::string directPatch = lowerMap + "_patch";
    const std::string directOverride = lowerMap + "_patch_override";
    const std::string mapLoadBik = lowerMap + "_load.bik";

    bool hasModZone = false;
    bool hasAnyCustomMap = false;
    bool hasAnyMapPatch = false;
    bool directMapEdit = false;

    for (const char *root : {Dvar_GetString("fs_homepath"), Dvar_GetString("fs_basepath")})
    {
        if (!root || !*root) continue;
        const std::string modDir = std::string(root) + "\\" + relMod;
        for (const std::string &dir : {modDir, modDir + "\\zone\\Common"})
        {
            for (const char *ext : {"ff", "kbz"})
            {
                int fileCount = 0;
                const char **files = (const char **)Sys_ListFiles(const_cast<char *>(dir.c_str()), const_cast<char *>(ext), nullptr, &fileCount, 0);
                for (int j = 0; files && j < fileCount; ++j)
                {
                    std::string lower = files[j];
                    for (char &c : lower) c = char(std::tolower((unsigned char)c));
                    const std::string stem = StripZoneExtLower(files[j]);
                    if (IsModZoneFile(lower)) hasModZone = true;
                    if (stem == lowerMap || stem == directPatch || stem == directOverride)
                        directMapEdit = true;
                    if (stem.find("_patch") != std::string::npos || stem.find("_override") != std::string::npos)
                        hasAnyMapPatch = true;
                    if (IsMapZone(files[j]) && !IsStockZombieMapName(stem.c_str()))
                        hasAnyCustomMap = true;
                }
                FS_FreeFileList(files);
            }
        }
        int bikCount = 0;
        const char **biks = (const char **)Sys_ListFiles(const_cast<char *>(modDir.c_str()), const_cast<char *>("bik"), nullptr, &bikCount, 0);
        for (int j = 0; biks && j < bikCount; ++j)
        {
            std::string lower = biks[j];
            for (char &c : lower) c = char(std::tolower((unsigned char)c));
            if (lower == mapLoadBik)
                directMapEdit = true;
        }
        FS_FreeFileList(biks);
    }

    if (directMapEdit) return true;
    // Global overhauls (e.g. Reimagined, wds) ship only mod.kbz without per-map patch or custom map zones.
    return IsStockZombieMapName(map) && hasModZone && !hasAnyCustomMap && !hasAnyMapPatch;
}
bool Directory_FindInstalledModForServer(const char *map, const char *wireMod, char *outFolder, size_t outFolderSize)
{
    if (outFolder && outFolderSize) outFolder[0] = 0;
    if (!map || !*map) return false;
    const bool isCustomMap = !IsStockZombieMapName(map);
    std::string fallbackCustomFolder;

    for (const char *root : {Dvar_GetString("fs_homepath"), Dvar_GetString("fs_basepath")})
    {
        if (!root || !*root) continue;
        const std::string modsDir = std::string(root) + "\\mods";
        int modCount = 0;
        const char **mods = (const char **)Sys_ListFiles(const_cast<char *>(modsDir.c_str()), nullptr, nullptr, &modCount, 1);
        for (int i = 0; mods && i < modCount; ++i)
        {
            const std::string folder = mods[i];
            if (folder.empty() || folder[0] == '.' || folder[0] == '_') continue;
            const std::string modDir = modsDir + "\\" + folder;
            char tag[36]{};
            Directory_SanitizeModTag(folder.c_str(), tag, sizeof(tag));
            const bool tagMatches = wireMod && *wireMod && !I_stricmp(tag, wireMod);

            if (isCustomMap)
            {
                if (ModDirHasMapZoneFile(modDir, map))
                {
                    if (tagMatches || !wireMod || !*wireMod)
                    {
                        if (outFolder && outFolderSize) I_strncpyz(outFolder, folder.c_str(), outFolderSize);
                        FS_FreeFileList(mods);
                        return true;
                    }
                    if (fallbackCustomFolder.empty())
                        fallbackCustomFolder = folder;
                }
            }
            // A stock-map mod may ship only the map's patch zone (Nova Six:
            // zombie_pentagon_patch), which Directory_ActiveModEditsMap counts.
            else if (tagMatches && (ModDirHasAnyPlayableAsset(modDir)
                || ModDirHasMapZoneFile(modDir, (std::string(map) + "_patch").c_str())
                || ModDirHasMapZoneFile(modDir, (std::string(map) + "_patch_override").c_str())))
            {
                if (outFolder && outFolderSize) I_strncpyz(outFolder, folder.c_str(), outFolderSize);
                FS_FreeFileList(mods);
                return true;
            }
        }
        FS_FreeFileList(mods);
    }

    if (isCustomMap && !fallbackCustomFolder.empty())
    {
        if (outFolder && outFolderSize) I_strncpyz(outFolder, fallbackCustomFolder.c_str(), outFolderSize);
        return true;
    }
    return false;
}
#endif
