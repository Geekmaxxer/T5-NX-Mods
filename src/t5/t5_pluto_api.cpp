// Plutonium T5 script functions and methods that the game itself does not have, ported from T5Jool
// (GPL-3.0; see t5_pluto.h) without its bots. Signatures and behaviour follow Plutonium's reference
// (plutonium.pw/docs/game-features/scripting/).
//
// Pathfinding: generatePath, setIgnoredLinks, getNodeByNumber, and the pathnode methods getNodeNumber and
// getLinkedNodes.
// Scripting: typeOf, getStructKeys, structGet, structRemove, getField / setField / getFieldKeys, invokeBuiltin,
// builtinFunctionExists / builtinMethodExists, replaceBuiltinFunction / Method, getCallStack, getIdentifier.
// Dvars and players: enable / disable(All)DvarChangedNotify, getClientDvar, notifyOnPlayerCommand (and the "say"
// event), getShortVersion, getReportedMaxFps, cmdExec, say, isBot.
// Files under scriptdata/: fs_fopen, fs_fclose, fs_fcloseall, fs_read, fs_readline, fs_write, fs_writeline,
// fs_seek, fs_getseek, fs_length, fs_testfile, fs_remove, fs_listfiles.
// Random systems: registerRandomSystem, randomInt/IntRange/Float/FloatRangeSystem, randomSystemCurrent /
// Initial / Exists, randomSystems.
// No-ops, as on a server without them: cylinder, playRumbleOnPosition, playRumbleLoopOnPosition,
// stopAllRumbles.
// Plutonium's bot functions (botMovement, botAction...) are not here: a script that calls them is left out.
#include "t5_pluto.h"

#include <client_mp/sv_client_mp.h>
#include <clientscript/cscr_compiler.h>
#include <clientscript/cscr_main.h>
#include <clientscript/cscr_stringlist.h>
#include <clientscript/cscr_variable.h>
#include <clientscript/cscr_vm.h>
#include <game/g_bsp.h>
#include <game/pathnode.h>
#include <game_mp/g_cmds_mp.h>
#include <game_mp/g_main_mp.h>
#include <game_mp/g_spawn_mp.h>
#include <qcommon/cmd.h>
#include <qcommon/common.h>
#include <server/server.h>
#include <server/sv_game.h>
#include <universal/com_files.h>
#include <universal/dvar.h>
#include <win32/win_shared.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

void T5_Scr_RunReplacement(scriptInstance_t inst, const char *pos, unsigned int selfObj);
void T5_Scr_NotifyObject(scriptInstance_t inst, unsigned int id, unsigned int stringValue, unsigned int paramcount);
extern void (*g_t5DvarChanged)(const char *name, const char *newValue, const char *oldValue, int latched);
int g_t5PlutoBuiltinReplaced;

namespace {
const scriptInstance_t kInst = SCRIPTINSTANCE_SERVER;

// The game's short version ("shortversion"), for getShortVersion and getClientDvar.
const char *ShortVersion()
{
    const dvar_s *d = Dvar_FindVar("shortversion");
    return d ? Dvar_DisplayableValue(d) : "";
}

// isBot(): a test client (addTestClient), which this port does not drive.
void ScrIsBot(scr_entref_t entref)
{
    Scr_AddBool(entref.classnum == 0 && entref.entnum < (unsigned)com_maxclients->current.integer
        && SV_IsTestClient(entref.entnum), kInst);
}
// ----------------------------------------------------------------------------------------------------- pathnodes
std::map<int, std::set<int>> s_ignoredLinks;   // node -> destinations generatePath may not take

pathnode_t *Nodes() { return gameWorldCurrent ? gameWorldCurrent->path.nodes : nullptr; }
unsigned NodeCount() { return Nodes() ? g_path.actualNodeCount : 0; }

int NearestNode(const float *pos, float radius)
{
    const pathnode_t *nodes = Nodes();
    int best = -1;
    float bestD = radius * radius;
    for (unsigned i = 0; i < NodeCount(); ++i) {
        const float *o = nodes[i].constant.vOrigin;
        const float dx = o[0] - pos[0], dy = o[1] - pos[1], dz = o[2] - pos[2];
        if (std::fabs(dz) > 128.0f)              // another floor
            continue;
        const float d = dx * dx + dy * dy + dz * dz * 4.0f;
        if (d < bestD) {
            bestD = d;
            best = (int)i;
        }
    }
    return best;
}

int TeamIndex(const char *team)
{
    if (team && !I_stricmp(team, "axis")) return TEAM_AXIS;
    if (team && !I_stricmp(team, "allies")) return TEAM_ALLIES;
    return TEAM_FREE;
}

// A* over the node links: closed links (disconnectCount, doors and debris), the team's bad places and the
// ignored links are skipped.
std::vector<int> FindPath(int from, int to, int team)
{
    const pathnode_t *nodes = Nodes();
    const unsigned n = NodeCount();
    std::vector<float> g(n, 1e30f);
    std::vector<int> parent(n, -1);
    std::vector<char> closed(n, 0);
    typedef std::pair<float, int> Item;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    const float *goal = nodes[to].constant.vOrigin;
    auto h = [&](int i) {
        const float *o = nodes[i].constant.vOrigin;
        const float dx = o[0] - goal[0], dy = o[1] - goal[1], dz = o[2] - goal[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    g[from] = 0.0f;
    open.push(Item(h(from), from));
    while (!open.empty()) {
        const int cur = open.top().second;
        open.pop();
        if (closed[cur])
            continue;
        if (cur == to)
            break;
        closed[cur] = 1;
        const pathnode_t &node = nodes[cur];
        const auto ign = s_ignoredLinks.find(cur);
        const int links = node.dynamic.wLinkCount;
        for (int l = 0; l < links; ++l) {
            const pathlink_s &link = node.constant.Links[l];
            const int next = link.nodeNum;
            if (next >= (int)n || closed[next] || link.disconnectCount)
                continue;
            if (team > 0 && team < 4 && link.ubBadPlaceCount[team])
                continue;
            if (ign != s_ignoredLinks.end() && ign->second.count(next))
                continue;
            const float cost = g[cur] + link.fDist;
            if (cost < g[next]) {
                g[next] = cost;
                parent[next] = cur;
                open.push(Item(cost + h(next), next));
            }
        }
    }
    std::vector<int> path;
    if (from != to && parent[to] < 0)
        return path;
    for (int i = to; i != -1; i = parent[i])
        path.push_back(i);
    std::reverse(path.begin(), path.end());
    return path;
}

void ScrGeneratePath()
{
    if (!NodeCount()) {
        Scr_AddUndefined(kInst);
        return;
    }
    float start[3], goal[3];
    Scr_GetVector(0, start, kInst);
    Scr_GetVector(1, goal, kInst);
    const int params = Scr_GetNumParam(kInst);
    const int team = params > 2 && Scr_GetType(2, kInst) == VAR_STRING ? TeamIndex(Scr_GetString(2, kInst)) : TEAM_FREE;
    float bestEffort = -1.0f;
    if (params > 3 && (Scr_GetType(3, kInst) == VAR_FLOAT || Scr_GetType(3, kInst) == VAR_INTEGER))
        bestEffort = (float)Scr_GetFloat(3, kInst);
    int from = NearestNode(start, 192.0f), to = NearestNode(goal, 192.0f);
    if (bestEffort > 0.0f) {
        if (from < 0) from = NearestNode(start, bestEffort);
        if (to < 0) to = NearestNode(goal, bestEffort);
    }
    if (from < 0 || to < 0) {
        Scr_AddUndefined(kInst);
        return;
    }
    const std::vector<int> path = FindPath(from, to, team);
    if (path.empty()) {
        Scr_AddUndefined(kInst);
        return;
    }
    Scr_MakeArray(kInst);
    for (int i : path) {
        Scr_AddPathnode(&Nodes()[i]);
        Scr_AddArray(kInst);
    }
}

int ArrayKeyInt(unsigned id)
{
    const VariableValue key = Scr_GetArrayIndexValue(kInst, GetVariableName(kInst, id));
    if (key.type == VAR_INTEGER)
        return key.u.intValue;
    if (key.type == VAR_STRING)
        return atoi(SL_ConvertToString(key.u.stringValue, kInst));
    return -1;
}

void ScrSetIgnoredLinks()
{
    s_ignoredLinks.clear();
    if (Scr_GetNumParam(kInst) < 1 || Scr_GetPointerType(0, kInst) != VAR_ARRAY)
        Scr_ParamError(0, "setignoredlinks takes an array of node number arrays", kInst);
    const unsigned arr = Scr_GetObject(0, kInst);
    for (unsigned id = FindFirstSibling(kInst, arr); id; id = FindNextSibling(kInst, id)) {
        const int from = ArrayKeyInt(id);
        const VariableValue v = Scr_EvalVariable(kInst, id);
        if (from < 0 || v.type != VAR_POINTER || GetObjectType(kInst, v.u.pointerValue) != VAR_ARRAY) {
            RemoveRefToValue(kInst, v.type, v.u);
            continue;
        }
        for (unsigned e = FindFirstSibling(kInst, v.u.pointerValue); e; e = FindNextSibling(kInst, e)) {
            const VariableValue to = Scr_EvalVariable(kInst, e);
            if (to.type == VAR_INTEGER)
                s_ignoredLinks[from].insert(to.u.intValue);
            else if (to.type == VAR_FLOAT)
                s_ignoredLinks[from].insert((int)to.u.floatValue);
            RemoveRefToValue(kInst, to.type, to.u);
        }
        RemoveRefToValue(kInst, v.type, v.u);
    }
}

void ScrGetNodeByNumber()
{
    const int i = Scr_GetInt(0, kInst);
    if (i < 0 || i > (int)NodeCount())
        Scr_ParamError(0, va("node number %d out of range (0 to %u)", i, NodeCount()), kInst);
    if (i == (int)NodeCount())
        Scr_AddUndefined(kInst);
    else
        Scr_AddPathnode(&Nodes()[i]);
}

pathnode_t *NodeRef(scr_entref_t entref)
{
    if (entref.classnum != 2 || entref.entnum >= NodeCount())
        Scr_ObjectError("not a pathnode", kInst);
    return &Nodes()[entref.entnum];
}

void ScrGetNodeNumber(scr_entref_t entref)
{
    NodeRef(entref);
    Scr_AddInt((int)entref.entnum, kInst);
}

void ScrGetLinkedNodes(scr_entref_t entref)
{
    const pathnode_t *node = NodeRef(entref);
    Scr_MakeArray(kInst);
    for (int l = 0; l < node->dynamic.wLinkCount; ++l) {
        const unsigned next = node->constant.Links[l].nodeNum;
        if (next < NodeCount()) {
            Scr_AddPathnode(&Nodes()[next]);
            Scr_AddArray(kInst);
        }
    }
}


// ------------------------------------------------------------------------------------------------ script helpers
void PushValue(const VariableValue &v)   // the builtin's return value; the reference is the caller's
{
    IncInParam(kInst);
    gScrVmPub[kInst].top->type = v.type;
    gScrVmPub[kInst].top->u = v.u;
}

// Drops argument 0, so the rest are numbered from 0 for the builtin called next (invokeBuiltin, setField).
void PopFirstParam()
{
    VariableValue *top = gScrVmPub[kInst].top;
    RemoveRefToValue(kInst, top->type, top->u);
    top->type = VAR_UNDEFINED;
    --gScrVmPub[kInst].top;
    --gScrVmPub[kInst].outparamcount;
}

std::string LowerStr(std::string s)
{
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// Fields of script objects (level, structs) are named by canonical string, not by the plain string id.
// The canonical field names of the server scripts, taken when they finish loading. Right after that the
// engine frees their strings (SL_ShutdownSystem user 2): the numbers stay in the compiled scripts but
// canonicalStrings[] then points at whatever string reused the slot, so "round_number" was not found at all.
std::unordered_map<std::string, unsigned> s_canonByName;
std::vector<std::string> s_canonNames;   // canonical -> name

std::string LowerName(const char *name)
{
    std::string l(name ? name : "");
    for (char &c : l)
        c = (char)tolower((unsigned char)c);
    return l;
}

unsigned Canonical(const char *name)
{
    if (!s_canonByName.empty()) {
        const auto it = s_canonByName.find(LowerName(name));
        if (it != s_canonByName.end())
            return it->second;
    }
    const unsigned str = SL_FindLowercaseString(name, kInst);
    return str ? gScrCompilePub[kInst].canonicalStrings[str] : 0;
}

const char *CanonicalName(unsigned canonical)
{
    if (canonical < s_canonNames.size())   // names added after loading still come from the table below
        return s_canonNames[canonical].empty() ? nullptr : s_canonNames[canonical].c_str();
    static std::vector<unsigned> s_reverse;   // canonical -> string id
    static unsigned s_count = ~0u;
    if (s_count != gScrVarPub[kInst].canonicalStrCount) {
        s_count = gScrVarPub[kInst].canonicalStrCount;
        s_reverse.assign(s_count + 1, 0);
        for (unsigned str = 1; str < 0x10000; ++str) {
            const unsigned c = gScrCompilePub[kInst].canonicalStrings[str];
            if (c && c <= s_count)
                s_reverse[c] = str;
        }
    }
    return canonical < s_reverse.size() && s_reverse[canonical] ? SL_ConvertToString(s_reverse[canonical], kInst) : nullptr;
}

unsigned ObjectParam(unsigned index)
{
    if (Scr_GetType(index, kInst) != VAR_POINTER)
        Scr_ParamError(index, "an object (struct or array) is required", kInst);
    return Scr_GetObject(index, kInst);
}

void ScrTypeOf()
{
    static const char *const kNames[] = { "undefined", "object", "string", "localized string", "vector", "float",
        "int", "codepos", "precodepos", "function", "stack", "animation", "developer codepos", "thread", "thread",
        "thread", "thread", "struct", "removed entity", "entity", "array", "removed thread", "<free>", "thread list",
        "ent list" };
    const int t = Scr_GetType(0, kInst);
    if (t == VAR_POINTER) {
        const unsigned pt = Scr_GetPointerType(0, kInst);
        if (pt == VAR_ENTITY) {
            const scr_entref_t ref = Scr_GetEntityRef(0, kInst);
            const scr_classStruct_t *cls = gScrClassMap[kInst];
            Scr_AddString(cls && ref.classnum < 6 && cls[ref.classnum].name ? cls[ref.classnum].name : "entity", kInst);
            return;
        }
        Scr_AddString(pt < sizeof(kNames) / sizeof(kNames[0]) ? kNames[pt] : "object", kInst);
        return;
    }
    Scr_AddString(t >= 0 && t < (int)(sizeof(kNames) / sizeof(kNames[0])) ? kNames[t] : "undefined", kInst);
}

void ScrGetStructKeys()
{
    const unsigned obj = ObjectParam(0);
    Scr_MakeArray(kInst);
    for (unsigned id = FindFirstSibling(kInst, obj); id; id = FindNextSibling(kInst, id)) {
        const char *name = CanonicalName(GetVariableName(kInst, id));
        if (!name)
            continue;
        Scr_AddString(name, kInst);
        Scr_AddArray(kInst);
    }
}

unsigned MemberId(unsigned obj, unsigned nameIndex)
{
    const unsigned name = Canonical(Scr_GetString(nameIndex, kInst));
    return name ? FindVariable(kInst, obj, name) : 0;
}

void ScrStructGet()
{
    const unsigned id = MemberId(ObjectParam(0), 1);
    if (!id) {
        Scr_AddUndefined(kInst);
        return;
    }
    PushValue(Scr_EvalVariable(kInst, id));
}

void ScrStructRemove()
{
    const unsigned obj = ObjectParam(0);
    const unsigned name = Canonical(Scr_GetString(1, kInst));
    if (name && FindVariable(kInst, obj, name))
        RemoveVariable(kInst, obj, name);
}

// The engine field of an entity class (gScrClassMap): its offset, or -1.
int FieldOffset(unsigned classnum, const char *name)
{
    if (classnum >= 6 || !gScrClassMap[kInst] || !SL_FindLowercaseString(name, kInst))
        return -1;
    std::string lower = LowerStr(name);
    return Scr_GetOffset(classnum, (char *)lower.c_str(), kInst);
}

void ScrGetField(scr_entref_t entref)
{
    const char *name = Scr_GetString(0, kInst);
    const int offset = FieldOffset(entref.classnum, name);
    if (offset < 0)
        Scr_Error(va("entity has no field %s", name), false);
    Scr_GetObjectField(entref.classnum, entref.entnum, (unsigned)offset);
}

void ScrSetField(scr_entref_t entref)
{
    const char *name = Scr_GetString(0, kInst);
    const int offset = FieldOffset(entref.classnum, name);
    if (offset < 0)
        Scr_Error(va("entity has no field %s", name), false);
    PopFirstParam();   // the value becomes argument 0, as the engine's own field setter reads it
    Scr_SetObjectField(entref.classnum, entref.entnum, (unsigned)offset);
}

void ScrGetFieldKeys(scr_entref_t entref)
{
    Scr_MakeArray(kInst);
    if (entref.classnum >= 6 || !gScrClassMap[kInst])
        return;
    // each field is in the class map twice, by canonical string and by string: list the plain ones
    const unsigned map = gScrClassMap[kInst][entref.classnum].id;
    std::set<std::string> names;
    for (unsigned id = FindFirstSibling(kInst, map); id; id = FindNextSibling(kInst, id)) {
        const unsigned name = GetVariableName(kInst, id);
        if (name && name < 0x10000)
            names.insert(SL_ConvertToString(name, kInst));
    }
    for (const std::string &n : names) {
        Scr_AddString(n.c_str(), kInst);
        Scr_AddArray(kInst);
    }
}

void (*Builtin(const char *name))()
{
    std::string n = LowerStr(name);
    const char *p = n.c_str();
    int type = 0;
    return GetFunction(kInst, &p, &type);
}

void (*BuiltinMethod(const char *name))(scr_entref_t)
{
    std::string n = LowerStr(name);
    const char *p = n.c_str();
    int type = 0;
    return GetMethod(kInst, &p, &type);
}

void ScrBuiltinFunctionExists() { Scr_AddBool(Builtin(Scr_GetString(0, kInst)) != nullptr, kInst); }
void ScrBuiltinMethodExists() { Scr_AddBool(BuiltinMethod(Scr_GetString(0, kInst)) != nullptr, kInst); }

void ScrInvokeBuiltin()
{
    void (*fn)() = Builtin(Scr_GetString(0, kInst));
    if (!fn)
        Scr_Error("builtin does not exist", false);
    PopFirstParam();
    fn();
}

void ScrInvokeBuiltinMethod(scr_entref_t entref)
{
    void (*fn)(scr_entref_t) = BuiltinMethod(Scr_GetString(0, kInst));
    if (!fn)
        Scr_Error("builtin does not exist", false);
    PopFirstParam();
    fn(entref);
}

struct Replacement { const char *pos; int priority; };
std::map<const void *, Replacement> s_replaced;

void Replace(const void *fn)
{
    if (!fn)
        Scr_Error("builtin does not exist", false);
    if (Scr_GetType(1, kInst) != VAR_FUNCTION)
        Scr_ParamError(1, "the replacement must be a script function", kInst);
    const char *pos = gScrVmPub[kInst].top[-1].u.codePosValue;
    const int priority = Scr_GetNumParam(kInst) > 2 ? Scr_GetInt(2, kInst) : 0;
    const auto it = s_replaced.find(fn);
    if (it != s_replaced.end() && it->second.priority > priority)
        return;
    s_replaced[fn] = Replacement{ pos, priority };
    g_t5PlutoBuiltinReplaced = (int)s_replaced.size();
}

void ScrReplaceBuiltinFunction() { Replace((const void *)Builtin(Scr_GetString(0, kInst))); }
void ScrReplaceBuiltinMethod() { Replace((const void *)BuiltinMethod(Scr_GetString(0, kInst))); }

void ScrGetCallStack()
{
    Scr_MakeArray(kInst);
    const scrVmPub_t &vm = gScrVmPub[kInst];
    for (int i = vm.function_count; i >= 1; --i) {
        const char *pos = vm.function_frame_start[i].fs.pos;
        if (!pos || !Scr_IsInOpcodeMemory(kInst, pos))
            continue;
        const char *fn = T5_Pluto_FunctionAt(pos);
        Scr_AddString(fn ? fn : "?", kInst);
        Scr_AddArray(kInst);
    }
}

void ScrGetIdentifier()
{
    static char id[32];
    if (!id[0])
        snprintf(id, sizeof(id), "openblops-%08x", (unsigned)(Sys_Milliseconds() * 2654435761u));
    Scr_AddString(id, kInst);
}

// ------------------------------------------------------------------------------------------------------- dvars
std::set<std::string> s_dvarWatchLevel;
std::map<int, std::set<std::string>> s_dvarWatchPlayer;
struct DvarEvent { std::string name, newValue, oldValue; int latched; };
std::mutex s_eventMutex;
std::vector<DvarEvent> s_dvarEvents;
struct ClientDvarReply { int client; std::vector<std::pair<std::string, std::string>> values; };
std::vector<ClientDvarReply> s_clientDvarReplies;

bool ClientDvarAllowed(const std::string &n)
{
    static const std::set<std::string> kAllowed = { "sv_cheats", "cg_fov", "cg_fovscale", "cg_fovmin", "com_maxfps",
        "cg_debuginfocorneroffset", "cg_drawidentifier", "r_mode", "loc_language", "developer", "developer_script",
        "cg_drawvelocity", "shortversion" };
    return n.compare(0, 4, "scr_") == 0 || kAllowed.count(n);
}

void DvarChanged(const char *name, const char *newValue, const char *oldValue, int latched)
{
    std::lock_guard<std::mutex> g(s_eventMutex);
    if (s_dvarEvents.size() < 512)
        s_dvarEvents.push_back(DvarEvent{ LowerStr(name), newValue ? newValue : "", oldValue ? oldValue : "", latched });
}

void UpdateDvarHook()
{
    bool any = !s_dvarWatchLevel.empty();
    for (const auto &p : s_dvarWatchPlayer)
        any |= !p.second.empty();
    g_t5DvarChanged = any ? DvarChanged : nullptr;
}

void DvarNames(std::set<std::string> &set, bool add)
{
    const int n = Scr_GetNumParam(kInst);
    if (n < 1)
        Scr_Error("at least one dvar name is required", false);
    for (int i = 0; i < n; ++i) {
        const std::string name = LowerStr(Scr_GetString(i, kInst));
        if (add) set.insert(name); else set.erase(name);
    }
    UpdateDvarHook();
}

int PlayerNum(scr_entref_t entref)
{
    if (entref.classnum != 0 || entref.entnum >= (unsigned)com_maxclients->current.integer ||
        !g_entities[entref.entnum].client)
        Scr_ObjectError("not a player", kInst);
    return entref.entnum;
}

void ScrEnableDvarChangedNotify() { DvarNames(s_dvarWatchLevel, true); }
void ScrDisableDvarChangedNotify() { DvarNames(s_dvarWatchLevel, false); }
void ScrDisableAllDvarChangedNotify() { s_dvarWatchLevel.clear(); UpdateDvarHook(); }
void ScrEnableDvarChangedNotifyPlayer(scr_entref_t e) { DvarNames(s_dvarWatchPlayer[PlayerNum(e)], true); }
void ScrDisableDvarChangedNotifyPlayer(scr_entref_t e) { DvarNames(s_dvarWatchPlayer[PlayerNum(e)], false); }
void ScrDisableAllDvarChangedNotifyPlayer(scr_entref_t e) { s_dvarWatchPlayer[PlayerNum(e)].clear(); UpdateDvarHook(); }

// The players are on this device: their client dvars are the local ones.
void ScrGetClientDvar(scr_entref_t entref)
{
    const int client = PlayerNum(entref);
    const int n = Scr_GetNumParam(kInst);
    if (n < 1)
        Scr_Error("at least one dvar name is required", false);
    ClientDvarReply reply{ client, {} };
    for (int i = 0; i < n && reply.values.size() < 10; ++i) {
        const std::string name = LowerStr(Scr_GetString(i, kInst));
        if (!ClientDvarAllowed(name))
            continue;
        std::string value;
        if (name == "shortversion")
            value = ShortVersion();
        else if (const dvar_s *d = Dvar_FindVar(name.c_str()))
            value = Dvar_DisplayableValue(d);
        reply.values.emplace_back(name, value);
    }
    if (!reply.values.empty())
        s_clientDvarReplies.push_back(reply);
}

void ScrGetShortVersion(scr_entref_t entref) { PlayerNum(entref); Scr_AddString(ShortVersion(), kInst); }
void ScrGetReportedMaxFps(scr_entref_t entref)
{
    PlayerNum(entref);
    const dvar_s *d = Dvar_FindVar("com_maxfps");
    Scr_AddInt(d ? d->current.integer : 0, kInst);
}

void ScrCmdExec()
{
    std::string text = Scr_GetString(0, kInst);
    if (text.empty())
        return;
    if (text.back() != '\n')
        text += '\n';
    Cbuf_AddText(0, text.c_str());
}

void ScrSay()
{
    SV_GameSendServerCommand(-1, SV_CMD_CAN_IGNORE, va("%c \"%s\"", 102, Scr_GetString(0, kInst)));
}

// --------------------------------------------------------------------------------------------- player commands
struct CommandSub { std::string notify, command; };
std::map<int, std::vector<CommandSub>> s_commandSubs;
struct PlayerEvent { int client; std::string notify; std::vector<std::string> args; };
std::vector<PlayerEvent> s_playerEvents;
struct PrevInput { unsigned buttons[2]; int forward, right; bool valid; };
PrevInput s_prevInput[64];

void ScrNotifyOnPlayerCommand(scr_entref_t entref)
{
    const int client = PlayerNum(entref);
    if (Scr_GetType(0, kInst) != VAR_STRING || Scr_GetType(1, kInst) != VAR_STRING)
        Scr_Error("notifyonplayercommand( notify, command ) takes two strings", false);
    CommandSub sub{ Scr_GetString(0, kInst), LowerStr(Scr_GetString(1, kInst)) };
    for (const CommandSub &c : s_commandSubs[client])
        if (c.notify == sub.notify && c.command == sub.command)
            return;
    s_commandSubs[client].push_back(sub);
}

void Fire(int client, const std::string &command, std::vector<std::string> args = {})
{
    const auto it = s_commandSubs.find(client);
    if (it == s_commandSubs.end())
        return;
    for (const CommandSub &c : it->second)
        if (c.command == command)
            s_playerEvents.push_back(PlayerEvent{ client, c.notify, args });
}

// Buttons and stick directions as notifyOnPlayerCommand names them, with the usercmd bit they read.
struct WatchedInput { const char *name; int bit; };
const WatchedInput kWatched[] = {
    { "attack", 0 }, { "melee", 2 }, { "activate", 3 }, { "reload", 4 }, { "usereload", 5 }, { "frag", 14 },
    { "smoke", 15 }, { "gostand", 10 }, { "stance", 12 }, { "breath_sprint", 1 }, { "speed_throw", 11 },
    { "actionslot 1", 30 }, { "actionslot 2", 31 }, { "actionslot 3", 32 }, { "actionslot 4", 33 },
};

// -------------------------------------------------------------------------------------------------------- files
struct ScriptFile { bool open; bool write; std::string path, data; size_t pos; FILE *out; };
ScriptFile s_files[11];   // handles 1 to 10

void CheckFileIo()
{
    const dvar_s *d = Dvar_FindVar("scr_allowFileIo");
    if (d && !d->current.enabled)
        Scr_Error("file IO is disabled (scr_allowFileIo)", false);
}

std::string ScriptDataPath(unsigned index)
{
    std::string p = Scr_GetString(index, kInst);
    std::replace(p.begin(), p.end(), '\\', '/');
    if (p.find(':') != std::string::npos)
        Scr_ParamError(index, "invalid path", kInst);
    size_t at = 0;
    while (at <= p.size()) {
        const size_t e = p.find('/', at);
        const std::string part = p.substr(at, e == std::string::npos ? std::string::npos : e - at);
        if (part == "." || part == "..")
            Scr_ParamError(index, "invalid path", kInst);
        if (e == std::string::npos) break;
        at = e + 1;
    }
    if (LowerStr(p).compare(0, 11, "scriptdata/") != 0)
        p = "scriptdata/" + p;
    return p;
}

std::string HomeDir()
{
    const dvar_t *d = fs_homepath;   // (fs_h in Multiplayer)
    std::string h = d && d->current.string && d->current.string[0] ? d->current.string : ".";
    const dvar_t *mod = fs_gameDirVar;
    if (mod && mod->current.string && mod->current.string[0])
        h += std::string("/") + mod->current.string;
    else
        h += "/raw";
    return h;
}

std::vector<std::string> ReadDirs()
{
    std::vector<std::string> dirs = { HomeDir() };
    const dvar_t *home = fs_homepath, *base = fs_basepath;
    if (home && home->current.string) { dirs.push_back(std::string(home->current.string) + "/raw"); dirs.push_back(home->current.string); }
    if (base && base->current.string) { dirs.push_back(std::string(base->current.string) + "/raw"); dirs.push_back(base->current.string); }
    return dirs;
}

void MakeDirs(const std::string &file) { T5_Pluto_MakeDirs(file); }

ScriptFile &FileHandle(unsigned index, bool forWrite)
{
    const int h = Scr_GetInt(index, kInst);
    if (h < 1 || h > 10 || !s_files[h].open)
        Scr_ParamError(index, "invalid file handle", kInst);
    if (s_files[h].write != forWrite)
        Scr_ParamError(index, forWrite ? "file is not open for writing" : "file is not open for reading", kInst);
    return s_files[h];
}

void CloseFile(ScriptFile &f)
{
    if (f.out) fclose(f.out);
    f = ScriptFile();
}

void ScrFsFopen()
{
    CheckFileIo();
    const std::string rel = ScriptDataPath(0);
    const std::string mode = LowerStr(Scr_GetString(1, kInst));
    const bool global = Scr_GetNumParam(kInst) > 2 && Scr_GetType(2, kInst) == VAR_INTEGER && Scr_GetInt(2, kInst);
    if (mode != "read" && mode != "write" && mode != "append")
        Scr_ParamError(1, "mode must be read, write or append", kInst);
    for (int h = 1; h <= 10; ++h)
        if (s_files[h].open && s_files[h].path == rel)
            Scr_ParamError(0, "file is already open", kInst);
    int h = 1;
    while (h <= 10 && s_files[h].open) ++h;
    if (h > 10)
        Scr_ParamError(0, "too many open files", kInst);
    ScriptFile f{};
    f.path = rel;
    if (mode == "read") {
        bool found = false;
        for (const std::string &dir : ReadDirs()) {
            if (FILE *in = fopen((dir + "/" + rel).c_str(), "rb")) {
                char buf[16384];
                size_t n;
                while ((n = fread(buf, 1, sizeof(buf), in)) > 0) f.data.append(buf, n);
                fclose(in);
                found = true;
                break;
            }
        }
        if (!found) { Scr_AddInt(0, kInst); return; }
    } else {
        const dvar_t *home = fs_homepath;
        const std::string path = (global && home && home->current.string ? std::string(home->current.string) + "/raw" : HomeDir()) + "/" + rel;
        MakeDirs(path);
        f.out = fopen(path.c_str(), mode == "write" ? "wb" : "ab");
        if (!f.out) { Scr_AddInt(0, kInst); return; }
        f.write = true;
    }
    f.open = true;
    s_files[h] = f;
    Scr_AddInt(h, kInst);
}

void ScrFsFclose() { CheckFileIo(); const int h = Scr_GetInt(0, kInst); if (h >= 1 && h <= 10 && s_files[h].open) CloseFile(s_files[h]); else Scr_ParamError(0, "invalid file handle", kInst); }
void ScrFsFcloseAll() { CheckFileIo(); for (int h = 1; h <= 10; ++h) if (s_files[h].open) CloseFile(s_files[h]); }

void ScrFsRead()
{
    CheckFileIo();
    ScriptFile &f = FileHandle(0, false);
    const size_t left = f.data.size() - f.pos;
    size_t n = left;
    if (Scr_GetNumParam(kInst) > 1 && Scr_GetType(1, kInst) != VAR_UNDEFINED) {
        const int want = Scr_GetInt(1, kInst);
        n = want < 0 ? 0 : std::min<size_t>((size_t)want, left);
        if (n < 1)
            Scr_Error("Trying to read <1 bytes", false);
    }
    n = std::min<size_t>(n, 65535);
    if (!n) { Scr_AddUndefined(kInst); return; }
    Scr_AddString(f.data.substr(f.pos, n).c_str(), kInst);
    f.pos += n;
}

void ScrFsReadLine()
{
    CheckFileIo();
    ScriptFile &f = FileHandle(0, false);
    if (f.pos >= f.data.size()) { Scr_AddUndefined(kInst); return; }
    size_t e = f.data.find('\n', f.pos);
    size_t next = e == std::string::npos ? f.data.size() : e + 1;
    if (e == std::string::npos) e = f.data.size();
    if (e - f.pos > 65535) { e = f.pos + 65535; next = e; Com_PrintWarning(23, "fs_readline: line longer than 65535 bytes\n"); }
    std::string line = f.data.substr(f.pos, e - f.pos);
    line.erase(std::remove(line.begin(), line.end(), '\r'), line.end());
    f.pos = next;
    Scr_AddString(line.c_str(), kInst);
}

void ScrFsWrite() { CheckFileIo(); ScriptFile &f = FileHandle(0, true); const char *t = Scr_GetString(1, kInst); fputs(t, f.out); fflush(f.out); }
void ScrFsWriteLine() { CheckFileIo(); ScriptFile &f = FileHandle(0, true); const char *t = Scr_GetString(1, kInst); fputs(t, f.out); fputc('\n', f.out); fflush(f.out); }
void ScrFsSeek() { CheckFileIo(); ScriptFile &f = FileHandle(0, false); const int o = Scr_GetInt(1, kInst); f.pos = o < 0 ? 0 : std::min<size_t>((size_t)o, f.data.size()); Scr_AddInt(1, kInst); }
void ScrFsGetSeek() { CheckFileIo(); Scr_AddInt((int)FileHandle(0, false).pos, kInst); }
void ScrFsLength() { CheckFileIo(); ScriptFile &f = FileHandle(0, false); Scr_AddInt((int)f.data.size(), kInst); }

void ScrFsTestFile()
{
    CheckFileIo();
    const std::string rel = ScriptDataPath(0);
    for (const std::string &dir : ReadDirs())
        if (FILE *in = fopen((dir + "/" + rel).c_str(), "rb")) { fclose(in); Scr_AddBool(1, kInst); return; }
    Scr_AddBool(0, kInst);
}

void ScrFsRemove()
{
    CheckFileIo();
    const std::string rel = ScriptDataPath(0);
    const bool global = Scr_GetNumParam(kInst) > 1 && Scr_GetType(1, kInst) == VAR_INTEGER && Scr_GetInt(1, kInst);
    const dvar_t *home = fs_homepath;
    const std::string path = (global && home && home->current.string ? std::string(home->current.string) + "/raw" : HomeDir()) + "/" + rel;
    Scr_AddBool(remove(path.c_str()) == 0, kInst);
}

void ScrFsListFiles()
{
    CheckFileIo();
    const std::string rel = ScriptDataPath(0);
    std::set<std::string> names;
    for (const std::string &dir : ReadDirs())
        for (const std::string &n : T5_Pluto_ListDir(dir + "/" + rel, false))
            names.insert(n);
    Scr_MakeArray(kInst);
    for (const std::string &n : names) {
        Scr_AddString(n.c_str(), kInst);
        Scr_AddArray(kInst);
    }
}

// ---------------------------------------------------------------------------------------------- random systems
struct RandomSystem { unsigned initial, current; };
std::map<std::string, RandomSystem> s_random;

RandomSystem &RandomParam(unsigned index)
{
    const auto it = s_random.find(LowerStr(Scr_GetString(index, kInst)));
    if (it == s_random.end())
        Scr_Error("System is not registered", false);
    return it->second;
}

unsigned NextRandom(RandomSystem &r)   // the C runtime's own LCG, 15 bits a step
{
    r.current = r.current * 214013u + 2531011u;
    return (r.current >> 16) & 0x7FFF;
}

float RandomUnit(RandomSystem &r) { return (float)NextRandom(r) / 32768.0f; }

void ScrRegisterRandomSystem()
{
    const std::string name = LowerStr(Scr_GetString(0, kInst));
    unsigned seed = Scr_GetNumParam(kInst) > 1 && Scr_GetType(1, kInst) == VAR_INTEGER
        ? (unsigned)Scr_GetInt(1, kInst) : (unsigned)(Sys_Milliseconds() * 2654435761u) ^ (unsigned)s_random.size();
    s_random[name] = RandomSystem{ seed, seed };
    Scr_AddInt((int)seed, kInst);
}

void ScrRandomIntSystem()
{
    RandomSystem &r = RandomParam(0);
    const int max = Scr_GetInt(1, kInst);
    if (max <= 0) Scr_ParamError(1, "max must be above 0", kInst);
    Scr_AddInt((int)(((unsigned)NextRandom(r) << 15 | NextRandom(r)) % (unsigned)max), kInst);
}

void ScrRandomIntRangeSystem()
{
    RandomSystem &r = RandomParam(0);
    const int min = Scr_GetInt(1, kInst), max = Scr_GetInt(2, kInst);
    if (max <= min) Scr_ParamError(2, "max must be greater than min", kInst);
    Scr_AddInt(min + (int)(((unsigned)NextRandom(r) << 15 | NextRandom(r)) % (unsigned)(max - min)), kInst);
}

void ScrRandomFloatSystem() { RandomSystem &r = RandomParam(0); Scr_AddFloat(RandomUnit(r) * (float)Scr_GetFloat(1, kInst), kInst); }
void ScrRandomFloatRangeSystem()
{
    RandomSystem &r = RandomParam(0);
    const float min = (float)Scr_GetFloat(1, kInst), max = (float)Scr_GetFloat(2, kInst);
    Scr_AddFloat(min + RandomUnit(r) * (max - min), kInst);
}
void ScrRandomSystemCurrent() { Scr_AddInt((int)RandomParam(0).current, kInst); }
void ScrRandomSystemInitial() { Scr_AddInt((int)RandomParam(0).initial, kInst); }
void ScrRandomSystemExists() { Scr_AddBool(s_random.count(LowerStr(Scr_GetString(0, kInst))) != 0, kInst); }
void ScrRandomSystems()
{
    Scr_MakeArray(kInst);
    for (const auto &r : s_random) {
        Scr_AddString(r.first.c_str(), kInst);
        Scr_AddArray(kInst);
    }
}

void ScrNothing() {}

struct FuncEntry { const char *name; void (*fn)(); };
struct MethodEntry { const char *name; void (*fn)(scr_entref_t); };

const FuncEntry kFunctions[] = {
    { "generatepath", ScrGeneratePath },
    { "setignoredlinks", ScrSetIgnoredLinks },
    { "getnodebynumber", ScrGetNodeByNumber },
    { "typeof", ScrTypeOf },
    { "getstructkeys", ScrGetStructKeys },
    { "structget", ScrStructGet },
    { "structremove", ScrStructRemove },
    { "builtinfunctionexists", ScrBuiltinFunctionExists },
    { "builtinmethodexists", ScrBuiltinMethodExists },
    { "invokebuiltin", ScrInvokeBuiltin },
    { "replacebuiltinfunction", ScrReplaceBuiltinFunction },
    { "replacebuiltinmethod", ScrReplaceBuiltinMethod },
    { "getcallstack", ScrGetCallStack },
    { "getidentifier", ScrGetIdentifier },
    { "enabledvarchangednotify", ScrEnableDvarChangedNotify },
    { "disabledvarchangednotify", ScrDisableDvarChangedNotify },
    { "disablealldvarchangednotify", ScrDisableAllDvarChangedNotify },
    { "cmdexec", ScrCmdExec },
    { "say", ScrSay },
    { "fs_fopen", ScrFsFopen },
    { "fs_fclose", ScrFsFclose },
    { "fs_fcloseall", ScrFsFcloseAll },
    { "fs_read", ScrFsRead },
    { "fs_readline", ScrFsReadLine },
    { "fs_write", ScrFsWrite },
    { "fs_writeline", ScrFsWriteLine },
    { "fs_seek", ScrFsSeek },
    { "fs_getseek", ScrFsGetSeek },
    { "fs_length", ScrFsLength },
    { "fs_testfile", ScrFsTestFile },
    { "fs_remove", ScrFsRemove },
    { "fs_listfiles", ScrFsListFiles },
    { "registerrandomsystem", ScrRegisterRandomSystem },
    { "randomintsystem", ScrRandomIntSystem },
    { "randomintrangesystem", ScrRandomIntRangeSystem },
    { "randomfloatsystem", ScrRandomFloatSystem },
    { "randomfloatrangesystem", ScrRandomFloatRangeSystem },
    { "randomsystemcurrent", ScrRandomSystemCurrent },
    { "randomsysteminitial", ScrRandomSystemInitial },
    { "randomsystemexists", ScrRandomSystemExists },
    { "randomsystems", ScrRandomSystems },
    { "cylinder", ScrNothing },
    { "playrumbleonposition", ScrNothing },
    { "playrumblelooponposition", ScrNothing },
    { "stopallrumbles", ScrNothing },
};


const MethodEntry kMethods[] = {
    { "isbot", ScrIsBot },
    { "getnodenumber", ScrGetNodeNumber },
    { "getlinkednodes", ScrGetLinkedNodes },
    { "getfield", ScrGetField },
    { "setfield", ScrSetField },
    { "getfieldkeys", ScrGetFieldKeys },
    { "invokebuiltin", ScrInvokeBuiltinMethod },
    { "enabledvarchangednotify", ScrEnableDvarChangedNotifyPlayer },
    { "disabledvarchangednotify", ScrDisableDvarChangedNotifyPlayer },
    { "disablealldvarchangednotify", ScrDisableAllDvarChangedNotifyPlayer },
    { "getclientdvar", ScrGetClientDvar },
    { "getshortversion", ScrGetShortVersion },
    { "getreportedmaxfps", ScrGetReportedMaxFps },
    { "notifyonplayercommand", ScrNotifyOnPlayerCommand },
};
} // namespace

void (*T5_Pluto_ApiFunction(const char *name))()
{
    for (const FuncEntry &f : kFunctions)
        if (!strcmp(name, f.name))
            return f.fn;
    return nullptr;
}

void (*T5_Pluto_ApiMethod(const char *name))(scr_entref_t)
{
    for (const MethodEntry &m : kMethods)
        if (!strcmp(name, m.name))
            return m.fn;
    return nullptr;
}

void T5_Pluto_CallBuiltin(const void *fn)
{
    const auto it = s_replaced.find(fn);
    if (it == s_replaced.end()) {
        ((void (*)())fn)();
        return;
    }
    T5_Scr_RunReplacement(kInst, it->second.pos, 0);
}

void T5_Pluto_CallBuiltinMethod(const void *fn, scr_entref_t entref)
{
    const auto it = s_replaced.find(fn);
    if (it == s_replaced.end()) {
        ((void (*)(scr_entref_t))fn)(entref);
        return;
    }
    T5_Scr_RunReplacement(kInst, it->second.pos, Scr_GetEntityId(kInst, entref.entnum, entref.classnum, entref.client));
}

// Scripts are loaded again (a new level, a restart): what the old ones set up goes.
void T5_Pluto_ApiReset()
{
    s_replaced.clear();
    g_t5PlutoBuiltinReplaced = 0;
    s_dvarWatchLevel.clear();
    s_dvarWatchPlayer.clear();
    UpdateDvarHook();
    {
        std::lock_guard<std::mutex> g(s_eventMutex);
        s_dvarEvents.clear();
    }
    s_clientDvarReplies.clear();
    s_commandSubs.clear();
    s_playerEvents.clear();
    for (int h = 1; h <= 10; ++h)
        if (s_files[h].open) CloseFile(s_files[h]);
    s_random.clear();
    s_ignoredLinks.clear();
    for (PrevInput &p : s_prevInput) p = PrevInput();
    if (!Dvar_FindVar("scr_allowFileIo"))
        _Dvar_RegisterBool("scr_allowFileIo", true, 0, "Lets scripts read and write files under scriptdata/ (fs_ functions)");
}

void T5_Pluto_ClientCommand(int client)
{
    if (client < 0 || client >= 64)
        return;
    char cmd[1024];
    SV_Cmd_ArgvBuffer(0, cmd, sizeof(cmd));
    const std::string name = LowerStr(cmd);
    std::vector<std::string> args;
    for (int i = 1; i < SV_Cmd_Argc(); ++i) {
        char a[1024];
        SV_Cmd_ArgvBuffer(i, a, sizeof(a));
        args.push_back(a);
    }
    if (name == "say" || name == "say_team") {
        std::string message;
        for (const std::string &a : args) message += (message.empty() ? "" : " ") + a;
        s_playerEvents.push_back(PlayerEvent{ -1 - client, name, { message } });   // the level "say" event
    }
    Fire(client, name, args);
}

void T5_Pluto_PlayerCmd(int client, const usercmd_s *cmd)
{
    if (client < 0 || client >= 64 || s_commandSubs.find(client) == s_commandSubs.end())
        return;
    PrevInput &p = s_prevInput[client];
    if (p.valid) {
        for (const WatchedInput &w : kWatched) {
            const bool was = (p.buttons[w.bit >> 5] >> (w.bit & 31)) & 1;
            const bool now = (cmd->button_bits.array[w.bit >> 5] >> (w.bit & 31)) & 1;
            if (was != now)
                Fire(client, std::string(now ? "+" : "-") + w.name);
        }
        auto axis = [&](int before, int after, const char *pos, const char *neg) {
            const int b = before > 64 ? 1 : before < -64 ? -1 : 0, a = after > 64 ? 1 : after < -64 ? -1 : 0;
            if (b == a) return;
            if (b > 0) Fire(client, std::string("-") + pos);
            if (b < 0) Fire(client, std::string("-") + neg);
            if (a > 0) Fire(client, std::string("+") + pos);
            if (a < 0) Fire(client, std::string("+") + neg);
        };
        axis(p.forward, cmd->forwardmove, "forward", "back");
        axis(p.right, cmd->rightmove, "moveright", "moveleft");
    }
    p.buttons[0] = cmd->button_bits.array[0];
    p.buttons[1] = cmd->button_bits.array[1];
    p.forward = cmd->forwardmove;
    p.right = cmd->rightmove;
    p.valid = true;
}

// G_RunFrame: the events gathered since the last frame, as script notifies.
void T5_Pluto_Frame()
{
    std::vector<DvarEvent> dvars;
    {
        std::lock_guard<std::mutex> g(s_eventMutex);
        dvars.swap(s_dvarEvents);
    }
    auto notify = [](unsigned obj, const char *name, const std::vector<std::string> &args, const int *ints, int nints) {
        for (int i = nints - 1; i >= 0; --i) Scr_AddInt(ints[i], kInst);
        for (auto it = args.rbegin(); it != args.rend(); ++it) Scr_AddString(it->c_str(), kInst);
        const unsigned str = SL_GetString((char *)name, 0, kInst);
        T5_Scr_NotifyObject(kInst, obj, str, (unsigned)args.size() + nints);
        SL_RemoveRefToString(kInst, str);
    };
    for (const DvarEvent &e : dvars) {
        const int flags[2] = { 0, e.latched };
        const std::vector<std::string> args = { e.name, e.newValue, e.oldValue };
        if (s_dvarWatchLevel.count(e.name))
            notify(gScrVarPub[kInst].levelId, "dvar_changed", args, flags, 2);
        for (const auto &p : s_dvarWatchPlayer)
            if (p.second.count(e.name) && (e.name.compare(0, 4, "scr_") == 0 || ClientDvarAllowed(e.name)) &&
                g_entities[p.first].client)
                notify(Scr_GetEntityId(kInst, p.first, 0, 0), "dvar_changed", args, flags, 2);
    }
    std::vector<ClientDvarReply> replies;
    replies.swap(s_clientDvarReplies);
    for (const ClientDvarReply &r : replies) {
        if (!g_entities[r.client].client)
            continue;
        for (const auto &v : r.values)
            notify(Scr_GetEntityId(kInst, r.client, 0, 0), "get_client_dvar_response", { v.first, v.second }, nullptr, 0);
    }
    std::vector<PlayerEvent> events;
    events.swap(s_playerEvents);
    for (const PlayerEvent &e : events) {
        if (e.client < 0) {   // say: message, player, hidden, teamChat
            const int client = -1 - e.client;
            if (!g_entities[client].client)
                continue;
            const std::string &msg = e.args[0];
            const bool hidden = !msg.empty() && (msg[0] == '/' || msg[0] == '\\');
            Scr_AddInt(e.notify == "say_team", kInst);
            Scr_AddInt(hidden, kInst);
            Scr_AddEntity(&g_entities[client], kInst);
            Scr_AddString((hidden ? msg.substr(1) : msg).c_str(), kInst);
            const unsigned str = SL_GetString((char *)"say", 0, kInst);
            T5_Scr_NotifyObject(kInst, gScrVarPub[kInst].levelId, str, 4);
            SL_RemoveRefToString(kInst, str);
            continue;
        }
        if (g_entities[e.client].client)
            notify(Scr_GetEntityId(kInst, e.client, 0, 0), e.notify.c_str(), e.args, nullptr, 0);
    }
}

void T5_Pluto_SnapshotCanonicals(int inst)
{
    if (inst != (int)kInst)
        return;
    const unsigned count = gScrVarPub[kInst].canonicalStrCount;
    s_canonByName.clear();
    s_canonNames.assign(count + 1, std::string());
    for (unsigned str = 1; str < 0x10000; ++str) {
        const unsigned c = gScrCompilePub[kInst].canonicalStrings[str];
        if (!c || c > count)
            continue;
        const char *t = SL_ConvertToString(str, kInst);
        if (!t)
            continue;
        s_canonNames[c] = t;
        s_canonByName.emplace(LowerName(t), c);
    }
}
