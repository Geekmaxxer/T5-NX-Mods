#!/usr/bin/env python3
"""Loose GSC scripts (src/t5/t5_pluto.cpp, ported from T5Jool).

Compiles the real loader helpers with small engine stand-ins and checks:
- a script that calls a function this game does not have (Plutonium's bot
  functions) is left out, while calls to builtins, its own functions, other
  files' functions, fields and function pointers are not "missing";
- comments and strings are not read as calls;
- getFunction( "file", "name" ) literals are collected, normalized;
- the folders load in Plutonium's order for Campaign, Zombies and Multiplayer;
- folder listing (files only), folder test and folder creation work;
- the script roots come from the engine's path dvars, which Multiplayer
  registers as fs_b / fs_h (a lookup by name found nothing there);
- replaceFunc routing, disableDetourOnce and removing a replacement;
- the API exposes no Plutonium bot functions, and SP bots never reach the
  multiplayer bot AI.
"""
import argparse, os, re, shutil, subprocess, tempfile
from pathlib import Path

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--compiler', default='C:/msys64/ucrt64/bin/g++.exe')
a = p.parse_args()
root = Path(__file__).resolve().parents[3]
loader = (root / 'src/t5/t5_pluto.cpp').read_text(encoding='utf-8')
api = (root / 'src/t5/t5_pluto_api.cpp').read_text(encoding='utf-8')
svmain = (root / 'src/server_mp/sv_main_mp.cpp').read_text(encoding='utf-8', errors='replace')

# --- source checks -----------------------------------------------------------
methods = api[api.index('const MethodEntry kMethods[] = {'):]
methods = methods[:methods.index('};')]
functions = api[api.index('const FuncEntry kFunctions[] = {'):]
functions = functions[:functions.index('};')]
names = re.findall(r'\{\s*"([a-z_0-9]+)"', methods + functions)
bots = [n for n in names if n.startswith('bot')]
assert not bots, f'bot functions exposed: {bots}'
assert 'isbot' in names and 'generatepath' in names and 'fs_fopen' in names and 'notifyonplayercommand' in names
update = svmain[svmain.index('void __cdecl SV_UpdateBots()'):]
update = update[:update.index('\nvoid __cdecl SV_InitThreadVariables()')]
sp = update[update.index('#ifdef KISAK_SP'):update.index('#else')]
assert 'SV_BotThink' not in sp and 'SV_ClientThink(bot, &botcmd);' in update, 'SP bots reach the MP bot AI'
print('PASS: no Plutonium bot functions exposed; isBot, pathfinding, files and player commands are; SP bots stand still')

# --- compiled checks ---------------------------------------------------------
start = loader.index('int g_t5PlutoDetours;')
end = loader.index('const char *FuncPos(unsigned index)')
helpers = loader[start:end]
detour = loader[loader.index('const char *T5_Pluto_Detour(const char *pos)'):]
detour = detour[:detour.index('\n}\n') + 3]

code = r'''
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
enum scriptInstance_t { SCRIPTINSTANCE_SERVER, SCRIPTINSTANCE_CLIENT };
struct scr_entref_t {};
static const std::set<std::string> kBuiltins = { "iprintlnbold", "getplayers", "isdefined", "setdvar", "spawnstruct" };
static const std::set<std::string> kMethods = { "waittill", "setclientdvar", "giveweapon" };
void (*GetFunction(scriptInstance_t, const char **name, int *))()
{ static void (*f)() = [] {}; return kBuiltins.count(*name) ? f : nullptr; }
void (*GetMethod(scriptInstance_t, const char **name, int *))(scr_entref_t)
{ static void (*m)(scr_entref_t) = [](scr_entref_t) {}; return kMethods.count(*name) ? m : nullptr; }
enum { ASSET_TYPE_RAWFILE };
struct RawFile { int len; const char *buffer; };
union XAssetHeader { RawFile *rawfile; };
bool DB_IsXAssetDefault(int, const char *) { return true; }
XAssetHeader DB_FindXAssetHeader(int, char *, bool, int) { return XAssetHeader{ nullptr }; }
typedef unsigned long uLongf; typedef unsigned char Bytef; enum { Z_OK };
int uncompress(Bytef *, uLongf *, const Bytef *, unsigned long) { return -1; }
static std::map<std::string, std::string> dvars;
const char *Dvar_GetString(const char *n) { return dvars[n].c_str(); }
int Dvar_GetInt(const char *n) { return atoi(dvars[n].c_str()); }
struct dvar_t { struct { const char *string; } current; };
const dvar_t *fs_basepath, *fs_homepath;   // the engine's (fs_b / fs_h in Multiplayer: never looked up by name)
''' + helpers + '''
} // namespace
''' + detour + r'''
static std::vector<std::string> Folders_(const char *map, const char *zombies)
{ dvars["mapname"] = map; dvars["zombiemode"] = zombies; return Folders(); }
int main(int, char **argv)
{
    // what a level cannot run
    // (no game #include here: the stand-in fastfiles have none, and an unreadable #include leaves it to the compiler)
    const std::string bot =
        "init() { level thread drive(); }\n"
        "drive() { for (;;) { self botMovement( 1, 0 ); self botAction( \"+fire\" ); wait 0.05; } }\n";
    std::vector<std::string> m = Missing(bot);
    assert(m.size() == 2 && m[0] == "botaction" && m[1] == "botmovement");
    // what it can: builtins, methods, its own functions, other files' functions, fields, pointers, keywords
    const std::string ok =
        "init()\n{\n  level thread hello();\n  if ( isDefined( level.x ) ) wait 1;\n"
        "  maps\\_zombiemode_utility::get_enemy_count();\n  level.callback( 1 );\n  self [[ level.fn ]]( 2 );\n"
        "  p = getPlayers(); p[0] giveWeapon( \"m16\" ); self waittill( \"spawned_player\" );\n"
        "  // botmovement( 1 ) in a comment\n  /* botaction( \"x\" ) */\n  iPrintLnBold( \"botstop( )\" );\n"
        "  foreach ( q in p ) helper2 ( q );\n}\nhello() { setDvar( \"a\", 1 ); }\nhelper2( q ) { s = spawnStruct(); }\n";
    m = Missing(ok);
    for (auto &x : m) fprintf(stderr, "unexpected missing: %s\n", x.c_str());
    assert(m.empty());
    // an unreadable #include: the compiler decides, nothing is left out here
    assert(Missing("#include maps\\_nothere;\nf() { nothere_func(); }\n").empty());
    // an #include of another loose script supplies its functions
    s_paths["scripts/zm/lib.gsc"] = argv[1] + std::string("/lib.gsc");
    if (FILE *f = fopen(s_paths["scripts/zm/lib.gsc"].c_str(), "wb")) { fputs("shared() { }\n", f); fclose(f); }
    assert(Missing("#include scripts\\zm\\lib;\nf() { shared(); }\n").empty());
    puts("PASS: scripts calling Plutonium's bot functions are left out; builtins, own/other files' functions, fields, pointers, comments and strings are not missing");

    ScanGetFunction("main() { f = getFunction( \"maps\\\\_ZombieMode\", \"Round_Start\" ); g = getfunction(\"maps/_utility.gsc\",\"is_coop\"); h = getFunction( file, name ); }");
    assert(s_wanted.size() == 2 && s_wanted.count("maps/_zombiemode::round_start") && s_wanted.count("maps/_utility::is_coop"));
    puts("PASS: getFunction literals collected, case, slashes and .gsc normalized; built names are not");

#ifdef KISAK_SP
    const std::vector<std::string> zm = Folders_("Zombie_Theater", "1");
    const std::vector<std::string> zmWant = { "scripts", "scripts/sp", "scripts/sp/zom", "scripts/zm", "scripts/zombie_theater",
        "scripts/sp/zombie_theater", "scripts/sp/zom/zombie_theater", "scripts/zm/zombie_theater" };
    assert(zm == zmWant);
    const std::vector<std::string> cp = Folders_("cuba", "0");
    assert((cp == std::vector<std::string>{ "scripts", "scripts/sp", "scripts/cuba", "scripts/sp/cuba" }));
    puts("PASS: Campaign and Zombies folders in Plutonium's order (all modes, mode, map)");
#else
    assert((Folders_("mp_nuked", "0") == std::vector<std::string>{ "scripts", "scripts/mp", "scripts/mp/mp_nuked" }));
    puts("PASS: Multiplayer folders in Plutonium's order");
#endif

    const std::string base = argv[1];
    T5_Pluto_MakeDirs(base + "/scripts/sp/zom/x.gsc");
    assert(T5_Pluto_IsDir(base + "/scripts/sp/zom") && !T5_Pluto_IsDir(base + "/lib.gsc"));
    T5_Pluto_MakeDirs(base + "/scripts/sp/zom/zombie_theater/y.gsc");
    for (const char *n : { "/scripts/sp/zom/b.gsc", "/scripts/sp/zom/A.GSC", "/scripts/sp/zom/readme.txt" })
        if (FILE *f = fopen((base + n).c_str(), "wb")) { fputs("x", f); fclose(f); }
    std::vector<std::string> files = T5_Pluto_ListDir(base + "/scripts/sp/zom", true);
    std::sort(files.begin(), files.end());
    assert((files == std::vector<std::string>{ "A.GSC", "b.gsc", "readme.txt" }));
    std::vector<std::string> all = T5_Pluto_ListDir(base + "/scripts/sp/zom", false);
    assert(all.size() == 4 && std::count(all.begin(), all.end(), "zombie_theater") == 1);
    assert(T5_Pluto_ListDir(base + "/nothing", false).empty());
    puts("PASS: folder listing (files only or all), folder test and nested folder creation");

    dvars["fs_basepath"] = "wrong"; dvars["fs_homepath"] = "wrong";
    assert(Roots().empty());
    const dvar_t baseDvar{ { "C:/Games/BO1" } }, homeDvar{ { "C:/Users/p/BO1" } };
    fs_basepath = &baseDvar; fs_homepath = &baseDvar;
    assert((Roots() == std::vector<std::string>{ "C:/Games/BO1", "C:/Games/BO1/storage/t5" }));
    fs_homepath = &homeDvar;
    assert((Roots() == std::vector<std::string>{ "C:/Games/BO1", "C:/Games/BO1/storage/t5", "C:/Users/p/BO1", "C:/Users/p/BO1/storage/t5" }));
    puts("PASS: script roots come from the engine's base and home paths (also in Multiplayer), with storage/t5");

    static const char a[] = "original", b[] = "replacement";
    assert(T5_Pluto_Detour(a) == a);
    s_detours[a] = b;
    assert(T5_Pluto_Detour(a) == b && T5_Pluto_Detour(b) == b);
    s_skipOnce.insert(a);
    assert(T5_Pluto_Detour(a) == a && T5_Pluto_Detour(a) == b);
    s_detours.erase(a);
    assert(T5_Pluto_Detour(a) == a);
    puts("PASS: replaceFunc routes calls; disableDetourOnce skips one call; removing it restores the original");
}
'''
out = root / 'build-nx' / 'loose-scripts-tests'
out.mkdir(parents=True, exist_ok=True)
for mode, defs in (('sp', ['-DKISAK_SP']), ('mp', [])):
    src = out / f'{mode}.cpp'
    exe = out / f'{mode}.exe'
    src.write_text(code, encoding='utf-8')
    subprocess.run([a.compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', *defs,
                    str(src), '-o', str(exe)], check=True)
    work = Path(tempfile.mkdtemp(prefix=f'loose-{mode}-', dir=out))
    try:
        subprocess.run([str(exe), work.as_posix()], check=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)
print('loose scripts: all checks passed')
