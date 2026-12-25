#pragma once
// Plutonium T5 script compatibility, ported from T5Jool
// (github.com/Joolace/T5-Jool---Black-Ops-Recomp, GPL-3.0) without its bots.
//
// Loose .gsc files under scripts/ (in the game folder, or in storage/t5/ as
// Plutonium lays them out) are loaded with every level: main() before the
// gametype and level scripts, init() after the level's main. Plutonium's own
// functions are provided (getFunction, replaceFunc, ...; t5_pluto_api.cpp for
// the rest). A script that calls a function this game does not have, such as
// Plutonium's bot functions, is left out and named in the log.
#include <string>
#include <vector>

// GScr_LoadScripts, before Scr_PostCompileScripts: compiles the loose scripts of this level.
void T5_Pluto_LoadScripts(int inst);
// GScr_LoadScripts, while script positions still exist: resolves getFunction("file", "name") targets.
void T5_Pluto_ScriptsLoaded(int inst);
// G_InitGame: every main() before the gametype, every init() after the level's main.
void T5_Pluto_RunMain();
void T5_Pluto_RunInit();

// Scr_ReadFile: the disk path of a loose script ("scripts/zm/x.gsc"), or 0 when it is not one.
const char *T5_Pluto_ScriptPath(const char *extFilename);
// Scr_GetFunction: Plutonium's builtins, or 0.
void (*T5_Pluto_GetFunction(const char *name))();

// t5_pluto_api.cpp: the rest of Plutonium's builtins, or 0.
void (*T5_Pluto_ApiFunction(const char *name))();
struct scr_entref_t;
void (*T5_Pluto_ApiMethod(const char *name))(scr_entref_t);

// T5_Pluto_LoadScripts: what the previous scripts set up (replacements, watches, files...) goes.
void T5_Pluto_ApiReset();
// ClientCommand: a player's console command, for notifyOnPlayerCommand and the level "say" event.
void T5_Pluto_ClientCommand(int clientNum);
// SV_ClientThink: a player's buttons and movement, for notifyOnPlayerCommand.
struct usercmd_s;
void T5_Pluto_PlayerCmd(int clientNum, const usercmd_s *cmd);
// G_RunFrame: the notifies gathered since the last frame (dvar_changed, get_client_dvar_response, commands).
void T5_Pluto_Frame();

// Script errors, getCallStack: "file::function" holding a code position, or 0.
const char *T5_Pluto_FunctionAt(const char *pos);
// Scr_EndLoadScripts: keeps the server scripts' canonical field names before the engine frees their strings.
void T5_Pluto_SnapshotCanonicals(int inst);

// The VM, on a builtin call while a script replaced some (replaceBuiltinFunction / Method): the replacement,
// or the builtin itself.
extern int g_t5PlutoBuiltinReplaced;
void T5_Pluto_CallBuiltin(const void *fn);
void T5_Pluto_CallBuiltinMethod(const void *fn, scr_entref_t entref);

// The VM, on every script call: the function replaceFunc put in place of pos, or pos itself.
extern int g_t5PlutoDetours;
const char *T5_Pluto_Detour(const char *pos);

// Folders and files on disk, on Windows and on the Switch.
bool T5_Pluto_IsDir(const std::string &path);
// The names in a folder (no "." entries); files only when filesOnly.
std::vector<std::string> T5_Pluto_ListDir(const std::string &path, bool filesOnly);
// Creates every folder of a file's path.
void T5_Pluto_MakeDirs(const std::string &file);
// True when at least one loose .gsc script compiled and loaded for the active level.
#ifdef __cplusplus
extern "C" bool T5_Pluto_HasActiveScripts(void);
#else
bool T5_Pluto_HasActiveScripts(void);
#endif
