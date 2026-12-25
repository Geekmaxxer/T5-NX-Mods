#include "directory_engine.h"
#if defined(OPENBLOPS_NO_STEAM_AUTH)
#include "directory_client.h"
#include <atomic>
#include <chrono>
#include <client/cl_main.h>
#include <cgame/cg_main.h>
#include <client/client.h>
#include <client/splitscreen.h>
#include <client_mp/cl_main_mp.h>
#include <database/db_registry.h>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <qcommon/cmd.h>
#include <qcommon/common.h>
#include <qcommon/net_chan_mp.h>
#include <server_mp/sv_init_mp.h>
#include <server_mp/sv_main_mp.h>
#include <stringed/stringed_hooks.h>
#include <ui/ui_feeders.h>
#include <ui/keycodes.h>
#include <ui/ui_main.h>
#include <ui/ui_server.h>
#include <ui/ui_shared.h>
#include <ui/ui_utils.h>
#include <ui_mp/ui_main_mp.h>
#include <universal/dvar.h>
#include <win32/win_net.h>
#ifdef KISAK_NX
#include <switch.h>
#include <ui/ui_keyboard.h>
#else
#include <wincrypt.h>
#endif
#ifndef BO1_DIRECTORY_DEFAULT
#define BO1_DIRECTORY_DEFAULT ""
#endif
namespace
{
using namespace bo1dir;
#ifdef KISAK_SP
constexpr GameMode gameMode = GameMode::Zombies;
#else
constexpr GameMode gameMode = GameMode::Multiplayer;
#endif
std::unique_ptr<Client> client;
const dvar_t *enabled, *publish, *address, *cohort, *relay, *forceRelay, *publicName;
std::string selectedAddress, selectedCohort, lastStatus;
std::string passwordJoinId;
unsigned passwordJoinGeneration = 0;
enum class PendingJoinStage { None, AwaitFrontend, Refreshing };
std::string pendingJoinId, pendingJoinMap, pendingJoinPassword, pendingDirectoryError, relayJoinError;
PendingJoinStage pendingJoinStage = PendingJoinStage::None;
bool frontendLost = false; // SP: a failed join shut down the frontend level
uint64_t pendingJoinFrontendReadyAt = 0;
uint64_t pendingJoinStartedAt = 0;
unsigned lastRevision = ~0u, lastGeneration = 0;
std::atomic<unsigned> generation{1};
std::atomic<uint64_t> pinnedDirectory{0};
uint64_t Packed(Endpoint e)
{
    return (uint64_t(e.ip[0]) << 40) | (uint64_t(e.ip[1]) << 32) | (uint64_t(e.ip[2]) << 24) |
           (uint64_t(e.ip[3]) << 16) | e.port;
}
struct Packet
{
    Endpoint from;
    std::string bytes;
    unsigned generation;
};
std::mutex inboxMutex;
std::deque<Packet> inbox;
std::deque<std::string> connectionNotices;
bool browserRequested = false;
bool frameRunning = false;
std::string lastHostSummary;
uint64_t browserRequestedAt = 0;
cmd_function_s browserCommand, cancelCommand, statusCommand, resumeJoinCommand;
uint64_t Now();
bool TryOpenBrowser();
void ShowDirectoryError(const char *message);
void OpenBrowser()
{
    browserRequested = true;
    browserRequestedAt = Now();
}
void ResumePendingJoin()
{
    if (pendingJoinId.empty())
        return;
    Dvar_SetStringByName("password", const_cast<char *>(pendingJoinPassword.c_str()));
    Dvar_SetStringByName("ui_mapname", const_cast<char *>(pendingJoinMap.c_str()));
    Dvar_SetBoolByName("bo1_directory_enabled", true);
    pendingJoinStage = PendingJoinStage::AwaitFrontend;
    pendingJoinFrontendReadyAt = 0;
    pendingJoinStartedAt = Now();
}
void Cancel()
{
    pendingJoinId.clear();
    pendingJoinPassword.clear();
    pendingJoinStage = PendingJoinStage::None;
    pendingJoinFrontendReadyAt = 0;
    Directory_CancelJoin();
    Directory_CancelRefresh();
}
void PrintStatus()
{
    Com_Printf(14, "Directory: %s\n", Directory_Status());
    Com_Printf(14, "Directory state: enabled=%d publish=%d server=%d state=%d map='%s' source=%d rows=%d\n",
               enabled ? enabled->current.enabled : 0, publish ? publish->current.enabled : 0,
               com_sv_running->current.enabled, (int)sv.state, Dvar_GetString("mapname"),
               Dvar_GetInt("ui_netSource"), client ? (int)client->Rows().size() : 0);
}
uint64_t Now()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
netadr_t Native(Endpoint e)
{
    netadr_t n{};
    n.type = NA_IP;
    std::memcpy(n.ip, e.ip.data(), 4);
    n.port = BigShort(e.port);
    n.addrHandleIndex = -1;
    return n;
}
Endpoint Portable(const netadr_t &n)
{
    Endpoint e;
    std::memcpy(e.ip.data(), n.ip, 4);
    e.port = (unsigned short)BigShort(n.port);
    return e;
}
std::string Random()
{
    unsigned char bytes[12];
#ifdef KISAK_NX
    randomGet(bytes, sizeof(bytes));
#else
    HCRYPTPROV provider = 0;
    if (!CryptAcquireContextA(&provider, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT))
        return {};
    const bool ok = CryptGenRandom(provider, sizeof(bytes), bytes) != FALSE;
    CryptReleaseContext(provider, 0);
    if (!ok)
        return {};
#endif
    static const char hex[] = "0123456789abcdef";
    std::string s;
    for (unsigned b : bytes)
    {
        s += hex[b >> 4];
        s += hex[b & 15];
    }
    return s;
}
void Send(const Endpoint &e, const std::string &s)
{
    netadr_t n = Native(e);
    NET_SendPacket(NS_CLIENT1, (unsigned)s.size(), (unsigned char *)s.data(), n);
}
std::string ModTag(const char *raw)
{
    char buf[36]{};
    Directory_SanitizeModTag(raw, buf, sizeof(buf));
    return buf;
}
std::string DisplayName(const char *s)
{
    std::string name;
    for (; *s && name.size() < 48; ++s)
        if (*s >= 32 && *s <= 126 && *s != '\\' && *s != '"' && *s != ';')
            name += *s;
    return name.empty() ? "OpenBLOPS match" : name;
}
// The directory address is the build's (BO1_DIRECTORY_DEFAULT, from
// OPENBLOPS_DIRECTORY_DEFAULT) and is not saved to the player's config. Older
// builds archived it, so their configs still hold a
// 'seta bo1_directory "..."' line, and seta archives the dvar again whenever a
// config runs. Such a value is dropped back to the build's default and the
// archive flag cleared, at registration and before each config write
// (Directory_BeforeConfigWrite), so the line is not written again. A
// '+set bo1_directory ...' override is not archived and stays.
void ForgetSavedAddress()
{
    dvar_s *dvar = const_cast<dvar_s *>(Dvar_FindVar("bo1_directory"));
    if (!dvar || !(dvar->flags & 1))
        return;
    dvar->flags &= ~1;
    Dvar_SetString(dvar, BO1_DIRECTORY_DEFAULT);
    Com_Printf(14, "Directory: dropped the directory address saved in the config\n");
}
void Initialize()
{
    if (enabled)
        return;
    enabled = _Dvar_RegisterBool("bo1_directory_enabled", true, 1,
                                 "Use the community multiplayer server directory");
    address = _Dvar_RegisterString("bo1_directory", BO1_DIRECTORY_DEFAULT, 0,
                                   "Directory numeric IPv4:UDP-port (no blocking DNS)");
    ForgetSavedAddress();
#ifdef KISAK_SP
    const char *defaultCohort = "openblops-zombies-v1";
#else
    const char *defaultCohort = "openblops-direct-v1";
#endif
    cohort = _Dvar_RegisterString("bo1_directory_compat", defaultCohort, 1,
                                  "Compatible game/content cohort");
    publish = _Dvar_RegisterBool("bo1_directory_publish", false, 0,
                                 "Opt in to publicly listing this running match");
    relay = _Dvar_RegisterBool("bo1_directory_relay", true, 1, "Fall back to the directory UDP relay");
    forceRelay =
        _Dvar_RegisterBool("bo1_directory_force_relay", false, 0, "Use relay immediately for testing");
    publicName = _Dvar_RegisterString("bo1_directory_name", "OpenBLOPS match", 1,
                                      "Public match label (not a player roster)");
    _Dvar_RegisterString("bo1_directory_status", SEH_GetPortString("OPENBLOPS_DIR_READY"), 0x40, "Community directory status");
    Cmd_AddCommandInternal("directory_browser", OpenBrowser, &browserCommand);
    Cmd_AddCommandInternal("directory_cancel", Cancel, &cancelCommand);
    Cmd_AddCommandInternal("directory_status", PrintStatus, &statusCommand);
    Cmd_AddCommandInternal("directory_resume_join", ResumePendingJoin, &resumeJoinCommand);
}
void UpdateRows()
{
    if (!client || lastRevision == client->Revision())
        return;
    lastRevision = client->Revision();
    cls.numunrankedservers = (int)client->Rows().size();
    for (int i = 0; i < cls.numunrankedservers; ++i)
    {
        const Row &r = client->Rows()[i];
        auto &s = cls.unrankedServers[i];
        s = {};
        s.adr.type = NA_BAD;
        s.adr.addrHandleIndex = -1;
        s.ping = -1;
        s.gotInfo = 1;
        s.dirty = 1;
        I_strncpyz(s.hostName, r.name.c_str(), sizeof(s.hostName));
        I_strncpyz(s.mapName, r.map.c_str(), sizeof(s.mapName));
        I_strncpyz(s.gameType, r.gametype.c_str(), sizeof(s.gameType));
        I_strncpyz(s.game, r.mod.empty() ? "" : ("mods/" + r.mod).c_str(), sizeof(s.game));
        s.clients = (unsigned char)r.players;
        s.maxClients = (unsigned char)r.capacity;
        s.bPassword = r.password;
        s.mod = !r.mod.empty();
        s.licensetype = 5;
    }
}
bool TryOpenBrowser()
{
    auto *ui = UI_GetInfo(0);
    // PC MP has a 2D frontend: mapname is empty and sv_running is false.
    // A menu map is required only when a local server is actually running.
    if (!ui || (com_sv_running->current.enabled && !Com_IsMenuLevel(nullptr)))
        return false;
#ifdef KISAK_SP
    if (!Directory_ZombiesPrepareMenus(&ui->uiDC)) return false;
#endif
    if (!Menus_FindByName(&ui->uiDC, "server_browser_unranked"))
        return false;
    for (const char *name : {"server_browser_ranked", "server_browser_wager"})
    {
        auto *menu = Menus_FindByName(&ui->uiDC, name);
        if (menu && Window_IsVisible(ui->uiDC.contextIndex, &menu->window))
            Menus_CloseByName(0, &ui->uiDC, name);
    }
    Dvar_SetIntByName("ui_netSource", 0);
    Menus_OpenByName(0, &ui->uiDC, "server_browser_unranked");
    // Its stock onOpen can already have called PopulateServers.
    if (!client->Refreshing() && client->Rows().empty())
        UI_StartServerRefresh(0, ui->uiDC.contextIndex, 1);
    Com_Printf(14, "Directory: opened community Unranked browser\n");
    return true;
}
void ShowDirectoryError(const char *message)
{
    if (!message || !*message)
        return;
    Dvar_SetStringByName("ui_errorMessage", const_cast<char *>(message));
    Com_PrintWarning(14, "Directory: %s\n", message);
    auto *ui = UI_GetInfo(0);
    if (ui && ui->uiDC.menuCount > 0 && Menus_FindByName(&ui->uiDC, "error_popmenu"))
        Menus_OpenByName(0, &ui->uiDC, "error_popmenu");
    else
        pendingDirectoryError = message;
}
} // namespace
void Directory_SanitizeModTag(const char *raw, char *out, size_t outSize)
{
    if (!out || !outSize)
        return;
    out[0] = 0;
    if (!raw || !*raw)
        return;
    std::string value = raw;
    if (value.compare(0, 5, "mods/") == 0 || value.compare(0, 5, "mods\\") == 0)
        value.erase(0, 5);
    while (!value.empty() && (value.back() == '/' || value.back() == '\\'))
        value.pop_back();
    std::string cleaned;
    cleaned.reserve(32);
    for (unsigned char ch : value)
    {
        char c = char(ch);
        if (c == ' ')
            c = '_';
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')
        {
            if (cleaned.size() < 32)
                cleaned += c;
        }
    }
    I_strncpyz(out, cleaned.c_str(), outSize);
}
void Directory_Init()
{
    Initialize();
}
void Directory_BeforeConfigWrite()
{
    ForgetSavedAddress();
}
bool Directory_Source(int source)
{
    return enabled && enabled->current.enabled && source == 0;
}

#ifdef KISAK_NX
static bool EditDirectoryText(const char *dvar, bool password, int limit)
{
    UiNxTextRequest request;
    request.header = SEH_GetPortString(password ? "OPENBLOPS_SERVER_PASSWORD" : "OPENBLOPS_SERVER_NAME", true);
    request.headerIsUtf8 = true;
    request.initialText = Dvar_GetString(dvar);
    request.maxChars = limit;
    request.password = password;
    char text[256];
    if (!UI_NX_EditText(request, text, sizeof(text)))
        return false;
    Dvar_SetStringByName(dvar, text);
    return true;
}
#endif

bool Directory_HandleControllerKey(int localClientNum, UiContext *dc, menuDef_t *menu, int key)
{
    if (localClientNum || !menu->window.name)
        return false;
#ifdef KISAK_NX
    if (Directory_UpdateControllerKey(localClientNum, dc, menu, key))
        return true;
#endif
    if (Directory_HandleZombiesControllerKey(localClientNum, dc, menu, key))
        return true;

    const char *name = menu->window.name;
    const bool browser = !I_stricmp(name, "server_browser_unranked") && Directory_Source(Dvar_GetInt("ui_netSource"));
    const bool passwordPrompt = !I_stricmp(name, "join_password_popmenu") && Directory_HasPasswordPrompt();
#ifdef KISAK_NX
    if (key == K_BUTTON_A && (passwordPrompt || !I_stricmp(name, "openblops_zombie_host") || !I_stricmp(name, "server_settings")))
    {
        const int cursor = Menu_GetCursorItem(dc->contextIndex, menu);
        if (cursor >= 0 && cursor < menu->itemCount)
        {
            auto *item = menu->items[cursor];
            const char *dvar = item->dvar;
            if (dvar && Item_IsTextField(item) && Window_HasFocus(dc->contextIndex, &item->window))
            {
                const bool password = !I_stricmp(dvar, "ui_directory_joinPassword") || !I_stricmp(dvar, "g_password");
                if (password || !I_stricmp(dvar, "bo1_directory_name"))
                {
                    // In the join prompt, confirming the keyboard joins (no need
                    // to move down to JOIN afterwards).
                    if (EditDirectoryText(dvar, password, password ? 32 : 48) && passwordPrompt
                        && !I_stricmp(dvar, "ui_directory_joinPassword") && Dvar_GetString(dvar)[0])
                        Directory_AcceptJoinPassword();
                    return true;
                }
            }
            // JOIN / CANCEL: the Zombies prompt is built in code and its buttons
            // did not react to A; run their action here.
            if (passwordPrompt && !Item_IsTextField(item)
                && Directory_HandleMenuEvent(localClientNum, dc, item, "action"))
                return true;
        }
    }
#endif
    // The Zombies host setup menu is built in code (directory_zombies.cpp):
    // with a controller nothing focused its items, so A did nothing. Up/down
    // move between them and A runs the focused one; left/right stay native
    // (MAX PLAYERS cycles its values).
    // Switch only; the PC keeps its mouse/native handling.
#ifdef KISAK_NX
    const bool zombieHost = !I_stricmp(name, "openblops_zombie_host");
#else
    const bool zombieHost = false;
#endif
    if (!browser && !passwordPrompt && !zombieHost)
        return false;
    if (zombieHost)
    {
        if (key == K_BUTTON_A)
        {
            const int cursor = Menu_GetCursorItem(dc->contextIndex, menu);
            if (cursor >= 0 && cursor < menu->itemCount
                && Directory_HandleMenuEvent(localClientNum, dc, menu->items[cursor], "action"))
                return true;
            return false;   // fields and values: native
        }
        const bool zUp = key == K_UPARROW || key == K_DPAD_UP || key == K_APAD_UP;
        const bool zDown = key == K_DOWNARROW || key == K_DPAD_DOWN || key == K_APAD_DOWN;
        if (zUp)
            Menu_SetPrevCursorItem(localClientNum, dc, menu, 1);
        else if (zDown)
            Menu_SetNextCursorItem(localClientNum, dc, menu, 0, 1);
        else
            return false;
        return true;
    }

    if (browser && key == K_BUTTON_X)
    {
        UI_StartServerRefresh(localClientNum, dc->contextIndex, 1);
        return true;
    }
    const bool up = key == K_UPARROW || key == K_DPAD_UP || key == K_APAD_UP;
    const bool down = key == K_DOWNARROW || key == K_DPAD_DOWN || key == K_APAD_DOWN;
    if (browser)
    {
        auto *item = Menu_FindItemByName(menu, "browser");
        if (item && Window_HasFocus(dc->contextIndex, &item->window))
        {
            if (up || down)
            {
                Item_ListBox_HandleKey(localClientNum, dc, item, up ? K_UPARROW : K_DOWNARROW, 1, 1);
                return true;
            }
            if (key == K_BUTTON_A)
            {
                auto *list = Item_GetListBoxDef(item);
                if (!list)
                    return true;
                const int count = UI_FeederCount(localClientNum, dc->contextIndex, list->special, list);
                const int row = list->cursorPos[dc->contextIndex];
                if (row >= 0 && row < count)
                {
                    UI_FeederSelection(localClientNum, dc->contextIndex, list->special, row);
                    UI_RunMenuScript_JoinServer(localClientNum, dc->contextIndex);
                }
                return true;
            }
        }
    }

#ifdef KISAK_NX
    if (browser && (key == K_LEFTARROW || key == K_RIGHTARROW))
        return false;
#endif
    if (up || key == K_LEFTARROW || key == K_DPAD_LEFT || key == K_APAD_LEFT)
        Menu_SetPrevCursorItem(localClientNum, dc, menu, 1);
    else if (down || key == K_RIGHTARROW || key == K_DPAD_RIGHT || key == K_APAD_RIGHT)
        Menu_SetNextCursorItem(localClientNum, dc, menu, 0, 1);
    else
        return false; // Native A on a button and B/Back continue through Menu_HandleKey.
    return true;
}

bool Directory_UpdateBrowserCounts()
{
    if (!client || !cls.uiStarted || !Directory_Source(Dvar_GetInt("ui_netSource"))) return false;
    int players = 0;
    for (const auto &row : client->Rows()) players += row.players;
    Dvar_SetStringByName("ui_browserPlayerCount", UI_ReplaceConversionInt(
        UI_SafeTranslateString("PLATFORM_PLAYERS_ONLINE"), players));
    Dvar_SetStringByName("ui_browserDedicatedServerCount", UI_ReplaceConversionInt(
        UI_SafeTranslateString("PLATFORM_ALL_SERVERS"), int(client->Rows().size())));
    return true;
}
bool Directory_IsRow(int source, int index)
{
    return Directory_Source(source) && client && index >= 0 && index < (int)client->Rows().size() &&
           index < cls.numunrankedservers;
}
const char *Directory_Status()
{
    const std::string &status = client ? client->Status() : lastStatus;
    const char *localized = SEH_LocalizePortText(status.c_str());
    if (localized != status.c_str())
        return localized;
    constexpr char hostPrefix[] = "Public host registered: ";
    if (status.starts_with(hostPrefix))
        return va(SEH_GetPortString("OPENBLOPS_DIR_HOST_LISTED"), status.c_str() + sizeof(hostPrefix) - 1);
    if (client && status.ends_with(" public multiplayer hosts"))
        return va(SEH_GetPortString("OPENBLOPS_DIR_HOST_COUNT"), static_cast<int>(client->Rows().size()));
    constexpr char responsePrefix[] = "Directory: ";
    if (status.starts_with(responsePrefix))
        return va(SEH_GetPortString("OPENBLOPS_DIR_RESPONSE"), status.c_str() + sizeof(responsePrefix) - 1);
    return localized;
}
void Directory_TransportReset()
{
    generation.fetch_add(1, std::memory_order_relaxed);
}
bool Directory_Packet(const netadr_t &from, const unsigned char *bytes, int size)
{
    const bool json = size >= 6 && !std::memcmp(bytes, "T5IX1 ", 6);
    const bool ack = size >= 6 && !std::memcmp(bytes, "T5RA1 ", 6);
    if ((size >= 4 && !std::memcmp(bytes, "T5P1", 4)) || (size >= 6 && !std::memcmp(bytes, "T5RB1 ", 6)))
        return true;
    if (!json && !ack)
        return false;
    const uint64_t pinned = pinnedDirectory.load(std::memory_order_relaxed);
    const Endpoint peer = Portable(from);
    const uint64_t packed = Packed(peer);
    if (size <= 1200 && from.type == NA_IP && pinned &&
        ((json && packed == pinned) || (ack && (packed >> 16) == (pinned >> 16))))
    {
        std::lock_guard<std::mutex> lock(inboxMutex);
        if (inbox.size() < 64)
            inbox.push_back({Portable(from), std::string((const char *)bytes, size),
                             generation.load(std::memory_order_relaxed)});
    }
    return true;
}
const char *Directory_BrowserMenu(const char *name)
{
#ifdef KISAK_NX
    // Out of date: the browser and the host menus open the update popup.
    name = Directory_UpdateGateMenu(name);
#endif
    if (!name || !Directory_Source(0))
        return name;
    for (const char *legacy : {"server_browser_ranked", "server_browser_wager", "server_browser_friends",
                               "server_browser_favorites", "server_browser_history"})
        if (!std::strcmp(name, legacy))
            return "server_browser_unranked";
    return name;
}
bool Directory_PopulateServers(int localClientNum, int contextIndex)
{
    if (!Directory_Source(0))
        return false;
    const int source = Dvar_GetInt("ui_netSource");
    if (source == 0)
    {
        // Native focus/reopen scripts also call PopulateServers. They must not
        // discard a completed directory snapshot or restart a pending request.
        if (client && client->Refreshing())
            return true;
        if (client && !client->Rows().empty())
        {
            auto *ui = UI_UIContext_GetInfo(contextIndex);
            if (!sharedUiInfo.serverStatus.numDisplayServers)
                UI_BuildServerDisplayList(localClientNum, ui, 1);
            else
                UI_UpdateDisplayServers(localClientNum, ui);
        }
        else
            UI_StartServerRefresh(localClientNum, contextIndex, 1);
    }
    else if (source == 1 || source == 2)
        OpenBrowser(); // Explicitly move legacy defaults to Unranked.
    else
        Com_Printf(14, "Community directory discovery supports Unranked only.\n");
    return true;
}
// Check session selection as well as guest admission: loading a local match
// must never briefly publish before player two has joined.
static bool Directory_IsSplitScreenHost()
{
#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
    if (CL_SplitScreenSessionRequested() || CL_IsSplitGuest(1))
        return true;
#endif
    return Dvar_GetBool("splitscreen");
}
static bool Directory_IsCompatibleHostMap()
{
#ifdef KISAK_SP
    // Campaign, Dead Ops and frontend servers never enter the co-op list.
    return Com_IsZombieMap(Dvar_GetString("mapname")) && !Dvar_GetBool("zombietron");
#else
    return true;
#endif
}

void Directory_Frame()
{
    if (frameRunning)
        return;
    frameRunning = true;
    struct FrameGuard
    {
        ~FrameGuard()
        {
            frameRunning = false;
        }
    } guard;
    Initialize();
#ifdef KISAK_NX
    Directory_UpdateFrame();
#endif
    Directory_FrontendFrame();
    const unsigned gen = generation.load(std::memory_order_relaxed);
    const bool changed = lastGeneration != gen || selectedAddress != address->current.string ||
                         selectedCohort != cohort->current.string;
    if (changed || !enabled->current.enabled)
    {
        pinnedDirectory.store(0, std::memory_order_relaxed);
        if (client)
        {
            if (lastGeneration == gen)
                client->Stop();
            client.reset();
            cls.waitdwfindsessionsresponse = 0;
            cls.numunrankedservers = 0;
        }
        selectedAddress = address->current.string;
        selectedCohort = cohort->current.string;
        lastGeneration = gen;
        lastRevision = ~0u;
    }
    if (!enabled->current.enabled)
        return;
    if (!client)
    {
        Endpoint endpoint;
        if (!Endpoint::Parse(selectedAddress, endpoint) || !Token(selectedCohort, 32))
        {
            if (lastStatus != "Invalid directory IPv4:port or compatibility tag")
            {
                lastStatus = "Invalid directory IPv4:port or compatibility tag";
                Com_PrintWarning(14, "%s\n", lastStatus.c_str());
                Dvar_SetStringByName("bo1_directory_status", const_cast<char *>(Directory_Status()));
            }
            return;
        }
#ifdef KISAK_NX
        const char *platform = "switch";
#else
        const char *platform = "pc";
#endif
        client.reset(new Client(endpoint, selectedCohort, Send, Random, platform, gameMode));
        pinnedDirectory.store(Packed(endpoint), std::memory_order_relaxed);
    }
    const uint64_t now = Now();
    if (browserRequested)
    {
        // Clear before opening: native onOpen scripts may request a refresh.
        browserRequested = false;
        if (!TryOpenBrowser())
        {
            if (now - browserRequestedAt <= 20000)
                browserRequested = true;
            else
            {
                auto *ui = UI_GetInfo(0);
                Com_PrintWarning(
                    14, "Directory: could not open Unranked browser (menus=%d server=%d map='%s')\n",
                    ui ? ui->uiDC.menuCount : 0, com_sv_running->current.enabled, Dvar_GetString("mapname"));
            }
        }
    }
    std::deque<Packet> packets;
    std::deque<std::string> notices;
    {
        std::lock_guard<std::mutex> lock(inboxMutex);
        packets.swap(inbox);
        notices.swap(connectionNotices);
    }
    for (auto &p : packets)
        if (p.generation == gen)
            client->Receive(p.from, p.bytes.data(), p.bytes.size(), now);
    for (const auto &notice : notices)
    {
        Endpoint e;
        if (notice.empty() || !Endpoint::Parse(notice, e))
            client->CancelJoin();
        else
            client->ConnectionStarted(e);
    }
    Row host;
    const bool localSplitScreen = Directory_IsSplitScreenHost();
    bool hosting = !localSplitScreen && publish->current.enabled && com_sv_running->current.enabled && sv.state == SS_GAME &&
                   svs.clients && !Com_IsMenuLevel(nullptr) && Directory_IsCompatibleHostMap();
    if (hosting)
    {
        host.name = DisplayName(publicName->current.string);
        host.map = Dvar_GetString("mapname");
#ifdef KISAK_SP
        host.gametype = "zom";
#else
        host.gametype = Dvar_GetString("g_gametype");
#endif
        host.mod = ModTag(Dvar_GetString("fs_game"));
        host.capacity = sv_maxclients->current.integer;
        host.password = Dvar_GetString("g_password")[0] != 0;
        for (int i = 0; i < host.capacity; ++i)
            if (svs.clients[i].header.state >= CS_CONNECTED)
                ++host.players;
        Json check;
        const std::string raw = HostJson(host, selectedCohort, "pc", gameMode);
        Row validated;
        hosting = Parse(raw.data(), raw.size(), check) && ReadRow(check, validated, selectedCohort, false, gameMode);
    }
    if (publish->current.enabled)
    {
        std::string summary;
        if (localSplitScreen)
            summary = "publication blocked: local split-screen match";
        else if (hosting)
            summary = "advertising " + host.map + " " + host.gametype + " (" + std::to_string(host.players) +
                      "/" + std::to_string(host.capacity) + ")";
        else if (com_sv_running->current.enabled && sv.state == SS_GAME && !Com_IsMenuLevel(nullptr))
            summary = "publication blocked: invalid metadata map='" + host.map + "' gametype='" +
                      host.gametype + "' mod='" + host.mod + "' capacity=" + std::to_string(host.capacity);
        else
            summary = "waiting for a running match";
        if (summary != lastHostSummary)
        {
            lastHostSummary = summary;
            Com_Printf(14, "Directory host: %s\n", summary.c_str());
        }
    }
    else
        lastHostSummary.clear();
    client->SetHost(hosting, host, now);
    // A frontend listen client is already CA_ACTIVE; it must not count as
    // success before the queued remote connect command actually starts.
    bool connected = false;
    if (!com_sv_running->current.enabled && CL_GetLocalClientConnectionState(0) >= CA_CONNECTED)
        connected = true;
    client->Tick(now, connected);
    UpdateRows();
    Directory_UpdateBrowserCounts();
    cls.waitdwfindsessionsresponse = client->Refreshing() ? 1 : 0;
    if (client->Status() != lastStatus)
    {
        lastStatus = client->Status();
        Dvar_SetStringByName("bo1_directory_status", const_cast<char *>(Directory_Status()));
        Com_Printf(14, "Directory: %s\n", lastStatus.c_str());
    }
    if (client->TakeJoinFailure())
        relayJoinError = Directory_Status();
    if (client->TakeDisconnect() && CL_GetLocalClientConnectionState(0) >= CA_CONNECTING)
    {
        CL_Disconnect(0, 1);
#ifdef KISAK_SP
        // SP's menus are the map "frontend", a local server that connecting
        // shut down. A plain disconnect does not bring it back (a dropped
        // connection does, through Com_Error), so a join that fails here, the
        // direct attempt or the relay, left no level: the UI reopened the main
        // menu every frame over an empty screen until the game was closed.
        frontendLost = !com_sv_running->current.enabled;
#endif
    }
#ifdef KISAK_SP
    if (frontendLost && CL_GetLocalClientConnectionState(0) >= CA_CONNECTING)
        frontendLost = false; // the relay (or a retry) is connecting
    else if (frontendLost && !client->Joining() && !com_sv_running->current.enabled)
    {
        frontendLost = false;
        Com_Printf(14, "Directory: join failed; reloading the menus\n");
        Cbuf_AddText(0, "map frontend\n");
    }
#endif
    Endpoint destination;
    if (client->TakeConnect(destination))
    {
        // Text is constructed only from validated numeric address components.
        Cbuf_AddText(0, va("set onlinegame 0; set systemlink 1; set xblive_basictraining 0; connect %s\n",
                           destination.Text().c_str()));
    }
    if (!relayJoinError.empty() && !client->Joining())
    {
#ifdef KISAK_SP
        // Wait for the reloaded menu level, or the popup opens on menus it replaces.
        auto *ui = UI_GetInfo(0);
        const int ctx = ui ? ui->uiDC.contextIndex : 0;
        const bool menusReady = !frontendLost && com_sv_running->current.enabled && Com_IsMenuLevel(nullptr)
            && (Menu_IsMenuOpenAndVisible(ctx, "main_text") || Menu_IsMenuOpenAndVisible(ctx, "main")
                || Menu_IsMenuOpenAndVisible(ctx, "main_online") || Menu_IsMenuOpenAndVisible(ctx, "menu_xboxlive")
                || Menu_IsMenuOpenAndVisible(ctx, "server_browser_unranked"));
#else
        const bool menusReady = CL_GetLocalClientConnectionState(0) < CA_CONNECTING;
#endif
        if (menusReady)
        {
            ShowDirectoryError(relayJoinError.c_str());
            relayJoinError.clear();
        }
    }
    if (!pendingDirectoryError.empty())
    {
        auto *ui = UI_GetInfo(0);
        if (ui && ui->uiDC.menuCount > 0 && Menus_FindByName(&ui->uiDC, "error_popmenu"))
        {
            Dvar_SetStringByName("ui_errorMessage", const_cast<char *>(pendingDirectoryError.c_str()));
            Menus_OpenByName(0, &ui->uiDC, "error_popmenu");
            pendingDirectoryError.clear();
        }
    }
    if (pendingJoinStage == PendingJoinStage::AwaitFrontend)
    {
        auto *ui = UI_GetInfo(0);
        const int ctx = ui ? ui->uiDC.contextIndex : 0;
#ifdef KISAK_SP
        const bool frontendReady = ui && ui->uiDC.menuCount > 0 && Menus_FindByName(&ui->uiDC, "mods_menu")
            && Com_IsMenuLevel(nullptr)
            && (Menu_IsMenuOpenAndVisible(ctx, "main_text") || Menu_IsMenuOpenAndVisible(ctx, "main")
                || Menu_IsMenuOpenAndVisible(ctx, "main_online") || Menu_IsMenuOpenAndVisible(ctx, "menu_xboxlive"));
#else
        const bool frontendReady = ui && ui->uiDC.menuCount > 0 && Menus_FindByName(&ui->uiDC, "server_browser_unranked");
#endif
        if (frontendReady)
        {
            if (pendingJoinFrontendReadyAt == 0)
                pendingJoinFrontendReadyAt = now;
            if (now - pendingJoinFrontendReadyAt >= 350 && TryOpenBrowser())
            {
                if (client && !client->Refreshing())
                    Directory_Refresh(0);
                pendingJoinStage = PendingJoinStage::Refreshing;
                pendingJoinStartedAt = now;
            }
        }
        if (pendingJoinStage == PendingJoinStage::AwaitFrontend && now - pendingJoinStartedAt > 20000)
        {
            pendingJoinStage = PendingJoinStage::None;
            pendingJoinFrontendReadyAt = 0;
            pendingJoinId.clear();
            pendingJoinPassword.clear();
            ShowDirectoryError(Directory_Status());
        }
    }
    else if (pendingJoinStage == PendingJoinStage::Refreshing)
    {
        auto *ui = UI_GetInfo(0);
        if (!ui || !Menu_IsMenuOpenAndVisible(ui->uiDC.contextIndex, "server_browser_unranked"))
        {
            pendingJoinStage = PendingJoinStage::None;
            pendingJoinFrontendReadyAt = 0;
            pendingJoinId.clear();
            pendingJoinPassword.clear();
        }
        else if (client && !client->Refreshing())
        {
            const auto &rows = client->Rows();
            bool joined = false;
            for (size_t i = 0; i < rows.size(); ++i)
            {
                if (rows[i].id == pendingJoinId && Directory_IsRow(0, int(i)))
                {
                    Dvar_SetStringByName("password", const_cast<char *>(pendingJoinPassword.c_str()));
                    CG_SetThirdPerson(0);
                    Dvar_SetStringByName("ui_mapname", const_cast<char *>(rows[i].map.c_str()));
                    client->Join(i, relay->current.enabled, forceRelay->current.enabled, now);
                    joined = true;
                    break;
                }
            }
            pendingJoinStage = PendingJoinStage::None;
            pendingJoinFrontendReadyAt = 0;
            pendingJoinId.clear();
            pendingJoinPassword.clear();
            if (!joined)
            {
                Dvar_SetStringByName("password", "");
                ShowDirectoryError(UI_SafeTranslateString("OPENBLOPS_SERVER_GONE"));
            }
        }
        else if (now - pendingJoinStartedAt > 20000)
        {
            pendingJoinStage = PendingJoinStage::None;
            pendingJoinFrontendReadyAt = 0;
            pendingJoinId.clear();
            pendingJoinPassword.clear();
            ShowDirectoryError(Directory_Status());
        }
    }
}
bool Directory_Refresh(int source)
{
    Directory_Init();
    if (!client)
        Directory_Frame();
    if (!enabled || !enabled->current.enabled)
        return false;
    cls.waitdwfindsessionsresponse = 0;
    if (source != 0)
    {
        serverInfo_t *servers = nullptr;
        int *count = nullptr;
        if (source >= 0 && source < 6 && CL_GetServerList(source, &servers, &count) && count)
            *count = 0;
        Com_Printf(14, "Community directory is available in Unranked only.\n");
        return true;
    }
    if (client)
    {
        client->Refresh(Now());
        UpdateRows();
        cls.waitdwfindsessionsresponse = 1;
        cls.pingUpdateSource = 0;
    }
    return true;
}
void Directory_CancelRefresh()
{
    if (client)
    {
        client->CancelRefresh();
        cls.waitdwfindsessionsresponse = 0;
    }
}
void Directory_CancelJoin()
{
    std::lock_guard<std::mutex> lock(inboxMutex);
    if (connectionNotices.size() < 16)
        connectionNotices.emplace_back();
}
void Directory_ConnectionStarted(const char *address)
{
    std::lock_guard<std::mutex> lock(inboxMutex);
    if (connectionNotices.size() < 16)
        connectionNotices.emplace_back(address);
}
enum class JoinModAction { Ready, SwitchMod, Error };

static JoinModAction ResolveJoinModAction(const Row &row, std::string &targetFsGame, std::string &errorMsg)
{
    targetFsGame.clear();
    errorMsg.clear();
    const std::string currentWireMod = ModTag(Dvar_GetString("fs_game"));
#ifdef KISAK_SP
    char folder[256]{};
    const bool isCustomMap = !Directory_IsStockZombieMap(row.map.c_str());
    if (isCustomMap)
    {
        if (!Directory_FindInstalledModForServer(row.map.c_str(), row.mod.c_str(), folder, sizeof(folder)))
        {
            errorMsg = va("You don't own this map (%s).\nDownload it from UGX-Mods or CallOfDutyRepo.", row.map.c_str());
            return JoinModAction::Error;
        }
        const std::string desiredFsGame = std::string("mods/") + folder;
        if (!I_stricmp(Dvar_GetString("fs_game"), desiredFsGame.c_str()))
            return JoinModAction::Ready;
        targetFsGame = desiredFsGame;
        return JoinModAction::SwitchMod;
    }
    if (!row.mod.empty())
    {
        if (!I_stricmp(currentWireMod.c_str(), row.mod.c_str()))
            return JoinModAction::Ready;
        if (!Directory_FindInstalledModForServer(row.map.c_str(), row.mod.c_str(), folder, sizeof(folder)))
        {
            errorMsg = va("You don't own this mod (%s).\nDownload it from UGX-Mods or CallOfDutyRepo.", row.mod.c_str());
            return JoinModAction::Error;
        }
        targetFsGame = std::string("mods/") + folder;
        return JoinModAction::SwitchMod;
    }
    if (currentWireMod.empty())
        return JoinModAction::Ready;
    if (!Directory_ActiveModEditsMap(row.map.c_str()))
    {
        targetFsGame.clear();
        return JoinModAction::SwitchMod;
    }
    errorMsg = "Your active mod modifies this map.\nUnload your mod (UNMODDED BLACK OPS) to join this server.";
    return JoinModAction::Error;
#else
    if (row.mod != currentWireMod)
    {
        errorMsg = UI_SafeTranslateString("OPENBLOPS_SERVER_OTHER_MOD");
        return JoinModAction::Error;
    }
    return JoinModAction::Ready;
#endif
}

// The popup owns a directory ID, never a display-list position: refresh/sort
// changes must not redirect the entered password to another game host.
bool Directory_PromptJoinPassword(int source, int index)
{
    if (!Directory_IsRow(source, index) || !client->Rows()[index].password) return false;
    std::string targetFsGame, errorMsg;
    if (ResolveJoinModAction(client->Rows()[index], targetFsGame, errorMsg) == JoinModAction::Error)
    {
        ShowDirectoryError(errorMsg.c_str());
        return true;
    }
    passwordJoinId = client->Rows()[index].id;
    passwordJoinGeneration = generation.load(std::memory_order_relaxed);
    _Dvar_RegisterString("ui_directory_joinPassword", "", 0, "Pending server password");
    Dvar_SetStringByName("ui_directory_joinPassword", "");
    Dvar_SetStringByName("password", "");
    auto *ui = UI_GetInfo(0);
    Menus_OpenByName(0, &ui->uiDC, "join_password_popmenu");
    return true;
}
bool Directory_HasPasswordPrompt() { return !passwordJoinId.empty(); }
void Directory_CancelJoinPassword()
{
    if (passwordJoinId.empty()) return;
    passwordJoinId.clear();
    Dvar_SetStringByName("ui_directory_joinPassword", "");
    Dvar_SetStringByName("password", "");
}
bool Directory_AcceptJoinPassword()
{
    if (passwordJoinId.empty()) return false;
    const std::string id = passwordJoinId, entered = Dvar_GetString("ui_directory_joinPassword");
    const unsigned selectedGeneration = passwordJoinGeneration;
    passwordJoinId.clear(); // Closing an accepted popup must not cancel its password.
    Dvar_SetStringByName("ui_directory_joinPassword", "");
    auto *ui = UI_GetInfo(0);
    Menus_CloseByName(0, &ui->uiDC, "join_password_popmenu");
    if (client && selectedGeneration == generation.load(std::memory_order_relaxed))
    {
        const auto &rows = client->Rows();
        for (size_t i = 0; i < rows.size(); ++i)
            if (rows[i].id == id && Directory_IsRow(0, int(i)))
            {
                Dvar_SetStringByName("password", const_cast<char *>(entered.c_str()));
                CG_SetThirdPerson(0);
                Dvar_SetStringByName("ui_mapname", const_cast<char *>(rows[i].map.c_str()));
                Directory_Join(0, int(i));
                return true;
            }
    }
    Dvar_SetStringByName("password", "");
    ShowDirectoryError(UI_SafeTranslateString("OPENBLOPS_SERVER_GONE"));
    return true;
}
bool Directory_Join(int source, int index)
{
    if (!Directory_IsRow(source, index))
        return false;
    const Row &row = client->Rows()[index];
    if (row.map.size() >= sizeof(cls.unrankedServers[0].mapName) ||
        row.gametype.size() >= sizeof(cls.unrankedServers[0].gameType))
    {
        Com_PrintWarning(14, "Directory row cannot fit this build's map/gametype fields\n");
        return true;
    }
    std::string targetFsGame, errorMsg;
    const JoinModAction action = ResolveJoinModAction(row, targetFsGame, errorMsg);
    if (action == JoinModAction::Error)
    {
        ShowDirectoryError(errorMsg.c_str());
        return true;
    }
    if (action == JoinModAction::SwitchMod)
    {
        pendingJoinId = row.id;
        pendingJoinMap = row.map;
        pendingJoinPassword = row.password ? Dvar_GetString("password") : "";
        pendingJoinStage = PendingJoinStage::None;
        pendingJoinFrontendReadyAt = 0;
        auto *ui = UI_GetInfo(0);
        if (ui)
            Menus_CloseAll(0, &ui->uiDC);
        if (useFastFile->current.enabled)
            DB_SyncXAssets();
        Dvar_SetStringByName("fs_game", const_cast<char *>(targetFsGame.c_str()));
        Com_QueueModLaunch("directory_resume_join\n");
        Cbuf_AddText(0, "vid_restart\n");
        Com_Printf(14, "Directory: reloading mod '%s' to join '%s' (%s)\n",
            targetFsGame.empty() ? "unmodded" : targetFsGame.c_str(), row.name.c_str(), row.map.c_str());
        return true;
    }
    if (!row.password) Dvar_SetStringByName("password", "");
    client->Join(index, relay->current.enabled, forceRelay->current.enabled, Now());
    return true;
}
#endif
