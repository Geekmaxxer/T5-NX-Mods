// Plutonium T5 script compatibility, ported from T5Jool (GPL-3.0). See t5_pluto.h.
#include "t5_pluto.h"
#include <clientscript/cscr_compiler.h>
#include <clientscript/cscr_animtree.h>
#include <clientscript/cscr_main.h>
#include <clientscript/cscr_parser.h>
#include <clientscript/cscr_stringlist.h>
#include <database/db_registry.h>
#include <zlib/zlib.h>
#include <clientscript/cscr_variable.h>
#include <clientscript/cscr_vm.h>
#include <game_mp/g_scr_main_mp.h>
#include <qcommon/common.h>
#include <universal/com_files.h>
#include <universal/dvar.h>
#ifdef KISAK_NX
#include <nx/nx_vfs.h>
#endif

#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <cctype>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#else
#include <dirent.h>
#endif

int g_t5PlutoDetours;

bool T5_Pluto_IsDir(const std::string &p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR;
}

std::vector<std::string> T5_Pluto_ListDir(const std::string &dir, bool filesOnly)
{
    std::vector<std::string> out;
#ifdef _WIN32
    _finddata_t found;
    const intptr_t h = _findfirst((dir + "/*").c_str(), &found);
    if (h == -1)
        return out;
    do {
        if (found.name[0] != '.' && (!filesOnly || !(found.attrib & _A_SUBDIR)))
            out.push_back(found.name);
    } while (_findnext(h, &found) == 0);
    _findclose(h);
#else
    if (DIR *d = opendir(dir.c_str())) {
        while (dirent *e = readdir(d))
            if (e->d_name[0] != '.' && (!filesOnly || !T5_Pluto_IsDir(dir + "/" + e->d_name)))
                out.push_back(e->d_name);
        closedir(d);
    }
#endif
    return out;
}

void T5_Pluto_MakeDirs(const std::string &file)
{
    for (size_t at = file.find('/', 1); at != std::string::npos; at = file.find('/', at + 1)) {
        const std::string dir = file.substr(0, at);
        if (dir.empty() || dir.back() == ':' || T5_Pluto_IsDir(dir))   // a drive ("C:", "sdmc:")
            continue;
#ifdef _WIN32
        _mkdir(dir.c_str());
#else
        mkdir(dir.c_str(), 0755);
#endif
    }
}

namespace {
const scriptInstance_t kInst = SCRIPTINSTANCE_SERVER;

struct Script { std::string name, path; int main = 0, init = 0; };
std::vector<Script> s_scripts;
std::map<std::string, std::string> s_paths;          // "scripts/zm/x.gsc" -> file on disk
std::set<std::string> s_wanted;                      // "maps/_utility::name" named by getFunction in the scripts
std::unordered_map<std::string, int> s_handles;      // the same keys, resolved
std::unordered_map<const char *, const char *> s_detours;
std::unordered_set<const char *> s_skipOnce;
std::unordered_map<const char *, std::string> s_funcNames;   // code position -> function name, for getFunctionName

std::string Lower(std::string s)
{
    for (char &c : s)
        c = c == '\\' ? '/' : (char)tolower((unsigned char)c);
    return s;
}

std::string Key(const std::string &file, const std::string &name)
{
    // "maps\\_utility" written GSC-style reads as two slashes in the source text and as one at run time
    std::string f = Lower(file);
    f.erase(std::unique(f.begin(), f.end(), [](char x, char y) { return x == '/' && y == '/'; }), f.end());
    if (f.size() > 4 && f.compare(f.size() - 4, 4, ".gsc") == 0)
        f.resize(f.size() - 4);
    return f + "::" + Lower(name);
}

std::string ReadText(const std::string &path)
{
    std::string out;
    if (FILE *f = fopen(path.c_str(), "rb")) {
        char buf[16384];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
            out.append(buf, n);
        fclose(f);
    }
    return out;
}

// getFunction( "maps/_utility", "is_coop" ): the literal pairs, so they can be resolved while the
// script positions are still known (they are freed once the level's scripts are loaded).
void ScanGetFunction(const std::string &text)
{
    const std::string low = Lower(text);
    for (size_t at = low.find("getfunction"); at != std::string::npos; at = low.find("getfunction", at + 11)) {
        size_t p = low.find_first_not_of(" \t\r\n", at + 11);
        if (p == std::string::npos || low[p] != '(')
            continue;
        std::string parts[2];
        bool ok = true;
        for (int i = 0; i < 2 && ok; ++i) {
            p = low.find_first_not_of(" \t\r\n", p + 1);
            if (p == std::string::npos || low[p] != '"') {
                ok = false;
                break;
            }
            const size_t e = low.find('"', p + 1);
            if (e == std::string::npos) {
                ok = false;
                break;
            }
            parts[i] = text.substr(p + 1, e - p - 1);
            p = low.find_first_not_of(" \t\r\n", e + 1);
            if (p == std::string::npos || low[p] != (i == 0 ? ',' : ')'))
                ok = false;
        }
        if (ok)
            s_wanted.insert(Key(parts[0], parts[1]));
    }
}

// GSC source without comments and strings (kept as spaces), lower case.
std::string Code(const std::string &t)
{
    std::string o(t.size(), ' ');
    for (size_t i = 0; i < t.size();) {
        if (t.compare(i, 2, "//") == 0) {
            while (i < t.size() && t[i] != '\n') ++i;
        } else if (t.compare(i, 2, "/*") == 0) {
            const size_t e = t.find("*/", i + 2);
            i = e == std::string::npos ? t.size() : e + 2;
        } else if (t[i] == '"') {
            for (++i; i < t.size() && t[i] != '"'; ++i)
                if (t[i] == '\\') ++i;
            ++i;
        } else {
            o[i] = (char)tolower((unsigned char)t[i]);
            ++i;
        }
    }
    return o;
}

bool IdChar(char c) { return isalnum((unsigned char)c) || c == '_'; }

// The text of an #include'd file: a loose script, or the game's own from the fastfiles.
std::string IncludeText(std::string path)
{
    std::replace(path.begin(), path.end(), '\\', '/');
    path += ".gsc";
    const auto it = s_paths.find(Lower(path));
    if (it != s_paths.end())
        return ReadText(it->second);
    if (DB_IsXAssetDefault(ASSET_TYPE_RAWFILE, path.c_str()))
        return std::string();
    const RawFile *raw = DB_FindXAssetHeader(ASSET_TYPE_RAWFILE, (char *)path.c_str(), false, 0).rawfile;
    if (!raw || !raw->buffer || raw->len < 8)
        return std::string();
    // a .gsc in a fastfile is zlib-compressed: its size, the compressed size, the data (Scr_ReadFile_FastFile)
    const unsigned int len = *(const unsigned int *)raw->buffer, inlen = *((const unsigned int *)raw->buffer + 1);
    if (len == 0 || len > (64u << 20) || inlen > (unsigned)raw->len - 8)
        return std::string();
    std::string out(len, '\0');
    uLongf outlen = len;
    if (uncompress((Bytef *)&out[0], &outlen, (const Bytef *)raw->buffer + 8, inlen) != Z_OK)
        return std::string();
    out.resize(outlen);
    return out;
}

// Functions defined at the top level of a GSC source (code from Code()).
void Defined(const std::string &c, std::set<std::string> &out)
{
    int depth = 0;
    for (size_t i = 0; i < c.size(); ++i) {
        if (c[i] == '{') ++depth;
        else if (c[i] == '}') --depth;
        else if (depth == 0 && IdChar(c[i]) && (i == 0 || !IdChar(c[i - 1]))) {
            size_t e = i;
            while (e < c.size() && IdChar(c[e])) ++e;
            size_t k = e;
            while (k < c.size() && isspace((unsigned char)c[k])) ++k;
            if (k < c.size() && c[k] == '(' && (i == 0 || c[i - 1] != '#'))
                out.insert(c.substr(i, e - i));
            i = e - 1;
        }
    }
}

// The plain calls in a loose script that nothing defines: not a builtin of this game, not in the file, not in
// the files it #includes. Plutonium has builtins this port leaves out (its bot functions: botmovement,
// botaction...); a script that calls them would stop the whole level with "unknown function". Such a script is
// left out, with its missing names in the log.
std::vector<std::string> Missing(const std::string &text)
{
    const std::string c = Code(text);
    std::set<std::string> defined;
    Defined(c, defined);
    for (size_t at = c.find("#include"); at != std::string::npos; at = c.find("#include", at + 8)) {
        size_t b = at + 8, e = c.find(';', b);
        if (e == std::string::npos) break;
        std::string inc = c.substr(b, e - b);
        inc.erase(std::remove_if(inc.begin(), inc.end(), [](char ch) { return isspace((unsigned char)ch); }), inc.end());
        const std::string incText = IncludeText(inc);
        if (incText.empty())
            return {};   // an #include it cannot read: no way to tell, the compiler decides
        Defined(Code(incText), defined);
    }
    static const std::set<std::string> kWords = { "if", "while", "for", "foreach", "switch", "return", "wait",
        "waittill", "waittillmatch", "waittillframeend", "notify", "endon", "thread", "childthread", "case", "else",
        "in", "size", "using_animtree", "include", "breakpoint", "prof_begin", "prof_end" };
    std::set<std::string> missing;
    int depth = 0;
    for (size_t i = 0; i < c.size(); ++i) {
        if (c[i] == '{') { ++depth; continue; }
        if (c[i] == '}') { --depth; continue; }
        if (depth <= 0 || !IdChar(c[i]) || (i > 0 && IdChar(c[i - 1])))
            continue;
        size_t e = i;
        while (e < c.size() && IdChar(c[e])) ++e;
        size_t k = e;
        while (k < c.size() && isspace((unsigned char)c[k])) ++k;
        const std::string name = c.substr(i, e - i);
        size_t p = i;
        while (p > 0 && isspace((unsigned char)c[p - 1])) --p;
        const bool qualified = p >= 2 && c[p - 1] == ':' && c[p - 2] == ':';
        const bool field = p >= 1 && (c[p - 1] == '.' || c[p - 1] == '#' || c[p - 1] == '%');
        if (k < c.size() && c[k] == '(' && !qualified && !field && !isdigit((unsigned char)name[0]) &&
            !kWords.count(name) && !defined.count(name)) {
            const char *n = name.c_str();
            int type = 0;
            if (!GetFunction(kInst, &n, &type)) {
                n = name.c_str();
                type = 0;
                if (!GetMethod(kInst, &n, &type))
                    missing.insert(name);
            }
        }
        i = e - 1;
    }
    return std::vector<std::string>(missing.begin(), missing.end());
}

// The script folders of this level, in the order Plutonium loads them: all modes, then the mode, then the map.
std::vector<std::string> Folders()
{
    const std::string map = Lower(Dvar_GetString("mapname"));
    std::vector<std::string> out;
#ifdef KISAK_SP
    const bool zombies = Dvar_GetInt("zombiemode") != 0;
    out = { "scripts", "scripts/sp" };
    if (zombies)
        out.insert(out.end(), { "scripts/sp/zom", "scripts/zm" });
    const size_t modes = out.size();
    for (size_t i = 0; i < modes; ++i)
        out.push_back(out[i] + "/" + map);
#else
    out = { "scripts", "scripts/mp", "scripts/mp/" + map };
#endif
    return out;
}

std::vector<std::string> Roots()
{
    std::vector<std::string> roots;
#ifdef KISAK_NX
    if (NX_VfsHasRomfs()) {
        roots.push_back("romfs:");
        roots.push_back("romfs:/storage/t5");
    }
#endif
    // the engine's own path dvars: Multiplayer registers them as fs_b and fs_h, not by these names
    for (const dvar_t *dvar : { fs_basepath, fs_homepath }) {
        const char *base = dvar ? dvar->current.string : nullptr;
        if (!base || !*base)
            continue;
        for (const std::string &r : { std::string(base), std::string(base) + "/storage/t5" })
            if (std::find(roots.begin(), roots.end(), r) == roots.end())
                roots.push_back(r);
    }
    return roots;
}

const char *FuncPos(unsigned index)
{
    if (Scr_GetType(index, kInst) != VAR_FUNCTION) {
        Scr_ParamError(index, "not a function pointer", kInst);
        return 0;
    }
    return gScrVmPub[kInst].top[-(int)index].u.codePosValue;
}

void AddFunc(const char *pos)
{
    IncInParam(kInst);
    gScrVmPub[kInst].top->type = VAR_FUNCTION;
    gScrVmPub[kInst].top->u.codePosValue = pos;
}

// getFunction( file, name ): the function, or undefined when that level does not have it.
void GScr_GetFunction()
{
    const std::string file = Scr_GetString(0, kInst), name = Scr_GetString(1, kInst);
    const auto it = s_handles.find(Key(file, name));
    if (it == s_handles.end() || !it->second) {
        if (s_wanted.count(Key(file, name)) == 0)
            Com_PrintWarning(23, "getFunction: %s::%s is only found when both names are written as text\n",
                file.c_str(), name.c_str());
        Scr_AddUndefined(kInst);
        return;
    }
    AddFunc(gScrVarPub[kInst].programBuffer + it->second);
}

// replaceFunc( old, new [, priority] ): every later call of old runs new instead.
void GScr_ReplaceFunc()
{
    const char *from = FuncPos(0), *to = FuncPos(1);
    if (!from || !to)
        return;
    if (from == to)
        s_detours.erase(from);
    else
        s_detours[from] = to;
    g_t5PlutoDetours = (int)s_detours.size();
}

// disableDetourOnce( func ): the next call of func runs the original, from inside its replacement.
void GScr_DisableDetourOnce()
{
    if (const char *pos = FuncPos(0))
        s_skipOnce.insert(pos);
}

} // namespace

// The function whose code holds pos ("file::name"), or 0: script errors and getCallStack, without the debug
// line tables (they exist only with developer).
const char *T5_Pluto_FunctionAt(const char *pos)
{
    const char *best = nullptr;
    const std::string *name = nullptr;
    for (const auto &f : s_funcNames)
        if (f.first <= pos && (!best || f.first > best)) {
            best = f.first;
            name = &f.second;
        }
    return name ? name->c_str() : nullptr;
}

namespace {
// getDetour( original ): the function replaceFunc put in its place, or undefined.
void GScr_GetDetour()
{
    const char *pos = FuncPos(0);
    const auto it = pos ? s_detours.find(pos) : s_detours.end();
    if (it == s_detours.end())
        Scr_AddUndefined(kInst);
    else
        AddFunc(it->second);
}

// removeDetour( original ): calls of original run it again.
void GScr_RemoveDetour()
{
    const char *pos = FuncPos(0);
    if (!pos || !s_detours.erase(pos))
        Scr_Error("function not replaced", false);
    g_t5PlutoDetours = (int)s_detours.size();
}

// getFunctionName( func ): "file::name", or undefined.
void GScr_GetFunctionName()
{
    const char *pos = FuncPos(0);
    const auto it = pos ? s_funcNames.find(pos) : s_funcNames.end();
    if (it == s_funcNames.end()) {
        Scr_AddUndefined(kInst);
        return;
    }
    Scr_AddString(it->second.c_str(), kInst);
}

void GScr_IsDedicated()
{
    Scr_AddBool(Dvar_GetInt("dedicated") != 0, kInst);
}

void RunAll(bool init)
{
    for (const Script &s : s_scripts) {
        const int handle = init ? s.init : s.main;
        if (!handle)
            continue;
        const unsigned short t = Scr_ExecThread(kInst, handle, 0);
        Scr_FreeThread(t, kInst);
    }
}
} // namespace

const char *T5_Pluto_Detour(const char *pos)
{
    const auto it = s_detours.find(pos);
    if (it == s_detours.end())
        return pos;
    if (s_skipOnce.erase(pos))
        return pos;
    return it->second;
}

const char *T5_Pluto_ScriptPath(const char *extFilename)
{
    if (s_paths.empty() || !extFilename)
        return 0;
    const auto it = s_paths.find(Lower(extFilename));
    return it == s_paths.end() ? 0 : it->second.c_str();
}

void (*T5_Pluto_GetFunction(const char *name))()
{
    if (!strcmp(name, "getfunction"))
        return GScr_GetFunction;
    if (!strcmp(name, "replacefunc"))
        return GScr_ReplaceFunc;
    if (!strcmp(name, "disabledetouronce"))
        return GScr_DisableDetourOnce;
    if (!strcmp(name, "isdedicated"))
        return GScr_IsDedicated;
    if (!strcmp(name, "getdetour"))
        return GScr_GetDetour;
    if (!strcmp(name, "removedetour"))
        return GScr_RemoveDetour;
    if (!strcmp(name, "getfunctionname"))
        return GScr_GetFunctionName;
    return T5_Pluto_ApiFunction(name);
}

static bool s_anyScriptLoaded = false;

void T5_Pluto_LoadScripts(int inst)
{
    if (inst != kInst)
        return;
    s_scripts.clear();
    s_paths.clear();
    s_wanted.clear();
    s_handles.clear();
    s_detours.clear();
    s_skipOnce.clear();
    s_anyScriptLoaded = false;
    g_t5PlutoDetours = 0;
    T5_Pluto_ApiReset();

    const std::vector<std::string> roots = Roots();
    for (const std::string &folder : Folders()) {
        std::vector<std::string> names;
        for (const std::string &root : roots) {
            const std::string dir = root + "/" + folder;
            if (!T5_Pluto_IsDir(dir))
                continue;
            for (const std::string &n : T5_Pluto_ListDir(dir, true)) {
                if (n.size() <= 4 || Lower(n.substr(n.size() - 4)) != ".gsc")
                    continue;
                const std::string virt = folder + "/" + Lower(n);
                if (!s_paths.count(virt)) {
                    s_paths[virt] = dir + "/" + n;
                    names.push_back(virt.substr(0, virt.size() - 4));
                }
            }
        }
        std::sort(names.begin(), names.end());
        for (const std::string &name : names)
            s_scripts.push_back({ name, s_paths[name + ".gsc"] });
    }

    for (Script &s : s_scripts) {
        const std::string text = ReadText(s.path);
        const std::vector<std::string> missing = Missing(text);
        if (!missing.empty()) {
            std::string list;
            for (const std::string &m : missing)
                list += (list.empty() ? "" : ", ") + m;
            Com_PrintWarning(23, "Scripts: %s left out: it calls %s, which this game does not have (Plutonium's "
                                 "bot functions, or a missing #include)\n", s.path.c_str(), list.c_str());
            continue;
        }
        ScanGetFunction(text);
        s.main = GScr_LoadScriptAndLabel(kInst, s.name.c_str(), "main", 0);
        s.init = GScr_LoadScriptAndLabel(kInst, s.name.c_str(), "init", 0);
        s_anyScriptLoaded = true;
        Com_Printf(23, "Scripts: loaded %s (%s%s)\n", s.path.c_str(), s.main ? "main" : "",
                   s.init ? (s.main ? ", init" : "init") : "");
    }
}

void T5_Pluto_ScriptsLoaded(int inst)
{
    if (inst != kInst)
        return;
    // every function of every script of this level, by code position (getFunctionName)
    s_funcNames.clear();
    if (const unsigned files = gScrCompilePub[kInst].scriptsPos) {
        for (unsigned f = FindFirstSibling(kInst, files); f; f = FindNextSibling(kInst, f)) {
            const unsigned funcs = FindObject(kInst, f);
            if (!funcs)
                continue;
            const unsigned fileStr = GetVariableName(kInst, f);   // a string id (Scr_CreateCanonicalFilename)
            const char *fileName = fileStr && fileStr < 0x10000 ? SL_ConvertToString(fileStr, kInst) : nullptr;
            const std::string prefix = std::string(fileName ? fileName : "?") + "::";
            for (unsigned fn = FindFirstSibling(kInst, funcs); fn; fn = FindNextSibling(kInst, fn)) {
                const unsigned name = GetVariableName(kInst, fn);
                if (!name || name >= 0x10000)
                    continue;
                const VariableValue v = Scr_EvalVariable(kInst, fn);
                if ((v.type == VAR_CODEPOS || v.type == VAR_DEVELOPER_CODEPOS) && Scr_IsInOpcodeMemory(kInst, v.u.codePosValue))
                    s_funcNames[v.u.codePosValue] = prefix + SL_ConvertToString(name, kInst);
            }
        }
    }
    if (s_wanted.empty())
        return;
    for (const std::string &key : s_wanted) {
        const size_t sep = key.find("::");
        s_handles[key] = Scr_GetFunctionHandle(kInst, key.substr(0, sep).c_str(), key.substr(sep + 2).c_str());
    }
}

void T5_Pluto_RunMain()
{
    RunAll(false);
}

void T5_Pluto_RunInit()
{
    RunAll(true);
}

extern "C" bool T5_Pluto_HasActiveScripts(void)
{
    return s_anyScriptLoaded;
}
