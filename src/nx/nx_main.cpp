// nx_main.cpp -- Nintendo Switch entry point. Initializes libnx services,
// sets up the game directory, then hands control to the game's WinMain
// (src/win32/win_main.cpp), which never returns.
#include <switch.h>
#include "nx_install.h"
#include "nx_update.h"
#include "nx_load_boost.h"
#include "nx_display.h"
#include "nx_vfs.h"
#include "nx_profile.h"
#include "nx_mod_loader.h"
#include "nx_mod_interop.h"
#include <database/db_kbz.h>
#include <binklib/bink_audio.h>
#include "nx_saltynx.h"
#include <universal/local_player_name.h>
#include <universal/profile.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <cstring>
#include <string>
#include <utility>

#include <windows.h>

extern "C" void nx_wincompat_init_main_thread(void);
extern "C" void nx_set_command_line(const char *cmdline);
extern "C" u32 nxGetAppCoreMask(void);

#ifndef KISAK_NX2
extern "C"
{
// libnx requests this APM profile at startup for normal (handheld) mode.
// CPU 1020 MHz, GPU 460.8 MHz, EMC 1331.2 MHz. HOS selects the docked profile.
// A Switch 1 configuration: on Switch 2 the system keeps its own.
u32 __nx_applet_PerformanceConfiguration[2] = {0x92220008, 0};
}
#endif

static char s_installDir[512] = NX_GAME_DIR;

extern "C" const char *nx_get_install_dir(void)
{
    return s_installDir;
}

// Larger-than-default newlib heap; the engine allocates aggressively.
// (Only takes effect in applications with enough resource; under hbl the
// available memory is what it is.)
extern "C" u32 __nx_heap_size_mult; // not a real libnx symbol; kept for doc

// The Switch user: the user the system started the game with (a title that
// asks for one); the user the other mode handed over when it chain-loaded
// this one (SP <-> MP, so no second prompt); the system's "Select a user"
// (which picks the only user by itself when the console skips it); the last
// user who opened something. Started from the homebrew menu the first is
// never there. (After the BO2 port's host_main.cpp.)
static AccountUid s_accountUid;
#define NX_USER_HANDOFF NX_GAME_DIR "/nx_user_handoff.bin"

static bool nxTakeHandoffUser(AccountUid *uid)
{
    FILE *f = fopen(NX_USER_HANDOFF, "rb");
    if (!f)
        return false;
    const bool read = fread(uid, sizeof(*uid), 1, f) == 1;
    fclose(f);
    remove(NX_USER_HANDOFF);
    AccountProfile profile;   // still a user of this console
    if (!read || !accountUidIsValid(uid) || R_FAILED(accountGetProfile(&profile, *uid)))
        return false;
    accountProfileClose(&profile);
    return true;
}

// NX_ChainLoadSibling: the next NRO takes the same user without asking.
static void nxHandOverUser(void)
{
    if (!accountUidIsValid(&s_accountUid))
        return;
    if (FILE *f = fopen(NX_USER_HANDOFF, "wb")) {
        fwrite(&s_accountUid, sizeof(s_accountUid), 1, f);
        fclose(f);
    }
}

static void nxSwitchUserNickname(char *out, size_t size)
{
    out[0] = 0;
    if (R_FAILED(accountInitialize(AccountServiceType_Application)))
        return;
    AccountUid uid = {};
    const char *how = "the user the game was started with";
    bool found = R_SUCCEEDED(accountGetPreselectedUser(&uid)) && accountUidIsValid(&uid);
    if (!found && (found = nxTakeHandoffUser(&uid)))
        how = "the user the other mode handed over";
    if (!found) {
        PselUserSelectionSettings settings = {};
        settings.is_skip_enabled = 1;   // the console's own "skip when there is one user"
        const Result rc = pselShowUserSelector(&uid, &settings);
        found = R_SUCCEEDED(rc) && accountUidIsValid(&uid);
        how = "chosen in Select a user";
        if (!found)
            printf("[nx] Select a user: no user chosen (rc 0x%x)\n", rc);
    }
    if (!found && (found = R_SUCCEEDED(accountGetLastOpenedUser(&uid)) && accountUidIsValid(&uid)))
        how = "the last user who opened something";
    if (found) {
        s_accountUid = uid;
        printf("[nx] Switch user: %s\n", how);
    }
    AccountProfile profile;
    if (found && R_SUCCEEDED(accountGetProfile(&profile, uid))) {
        AccountProfileBase base = {};
        if (R_SUCCEEDED(accountProfileGet(&profile, nullptr, &base)))
            snprintf(out, size, "%.*s", (int)sizeof(base.nickname), base.nickname);
        accountProfileClose(&profile);
    }
    accountExit();
}

// A nickname as a player name: printable ASCII (the game fonts have no other
// glyphs) without the characters that break userinfo or the command line,
// spaces trimmed, at least 4 characters and not the "Unknown Soldier"
// placeholder -- the same rules as playername.txt. "" when unusable.
static void nxCleanPlayerName(const char *in, char (&out)[32])
{
    char name[32] = "";
    size_t n = 0;
    for (const char *p = in; *p && n + 1 < sizeof(name); ++p) {
        const unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c > 0x7e || c == '"' || c == '\\' || c == ';' || c == '+')
            continue;
        name[n++] = (char)c;
    }
    name[n] = 0;
    const char *start = name;
    while (*start == ' ')
        ++start;
    size_t length = strlen(start);
    while (length && start[length - 1] == ' ')
        --length;
    char lower[32];
    for (size_t i = 0; i < length; ++i)
        lower[i] = (char)tolower((unsigned char)start[i]);
    lower[length] = 0;
    out[0] = 0;
    if (length >= 4 && !strstr(lower, "unknown soldier"))
        snprintf(out, sizeof(out), "%.*s", (int)length, start);
}

// The player's name, applied as "+set name": the Switch user's nickname, or
// when there is no usable one (no user, an applet launch, a nickname with too
// few ASCII characters) playername.txt in the game directory (first line, up
// to 31 characters). The "name" dvar defaults to "Unknown Soldier", which the
// server's name validation rejects on purpose, so everyone was "Unknown
// Soldier 0" -- also what SP scripts read as self.playername. Without a usable
// file the first run writes "player" plus four random digits, e.g.
// player5523. cmdline.txt comes after and can still override it.
static void nxAppendPlayerName(char *cmdline, size_t size)
{
    char nickname[64], name[32];
    nxSwitchUserNickname(nickname, sizeof(nickname));
    NX_ProfileSetAccount(nickname, s_accountUid.uid[0], s_accountUid.uid[1]);
    NX_ProfileEnsureInitialized(NX_PROFILE_TRIGGER_FS_INIT);
    nxCleanPlayerName(nickname, name);
    if (name[0]) {
        printf("[nx] player name: %s (the Switch user)\n", name);
    } else {
        const bool generated = LocalPlayerName::Read(NX_GAME_DIR "/playername.txt", name,
            static_cast<unsigned int>(randomGet64() % 10000));
        printf("[nx] player name: %s (%s; Switch user '%s' unusable)\n", name,
            generated ? "new; change it in playername.txt" : "playername.txt", nickname);
    }
    const size_t len = strlen(cmdline);
    snprintf(cmdline + len, size - len, " +set name \"%s\"", name);
}

static void nxAppendCmdlineFile(char *cmdline, size_t size)
{
    // cmdline.txt lets the user tweak startup args (e.g. "+set dedicated 2
    // +set net_ip 192.168.1.50") without rebuilding.
    // Lookup priority:
    //   1. romfs:/cmdline.txt (Atmosphere LayeredFS, highest priority; also
    //      supports compressed romfs:/cmdline.txt.lz4 via romlz4:/)
    //   2. NX_GAME_DIR "/cmdline.txt" (sdmc:/switch/OpenBLOPS-NX/cmdline.txt,
    //      or OpenBLOPS-NX2/cmdline.txt on Switch 2)
    char resolved[512] = {};
    FILE *f = NULL;
    if (NX_VfsFindInRomfsIndex("cmdline.txt", resolved, sizeof(resolved))) {
        f = fopen(resolved, "rb");
    }
    if (!f && NX_VfsHasRomfs()) {
        snprintf(resolved, sizeof(resolved), "romfs:/cmdline.txt");
        f = fopen(resolved, "rb");
    }
    if (!f) {
        snprintf(resolved, sizeof(resolved), "%s/cmdline.txt", NX_GAME_DIR);
        f = fopen(resolved, "rb");
    }
    if (!f) return;
    printf("[nx] cmdline.txt: %s\n", resolved);
    size_t len = strlen(cmdline);
    if (len + 2 < size) {
        cmdline[len++] = ' ';
        size_t n = fread(cmdline + len, 1, size - len - 1, f);
        cmdline[len + n] = 0;
        // strip CR/LF
        for (char *p = cmdline; *p; ++p)
            if (*p == '\r' || *p == '\n') *p = ' ';
    }
    fclose(f);

    // The startup commands run in order, and a map command loads the level
    // there and then: a "+set" after it (cmdline.txt lines added below an
    // existing +devmap) only took effect after the textures had loaded --
    // r_picmip 2 was used for the frontend and then back to 3 for the map.
    // So the map command, with its map name, moves to the end.
    static const char *const mapCommands[] = { "+devmap ", "+map ", "+spdevmap ", "+spmap " };
    for (const char *cmd : mapCommands) {
        char *at = strstr(cmdline, cmd);
        if (!at)
            continue;
        char *name = at + strlen(cmd);
        while (*name == ' ')
            ++name;
        char *end = name;
        while (*end && *end != ' ')
            ++end;
        char moved[128];
        snprintf(moved, sizeof(moved), " %.*s", (int)(end - at), at);
        memmove(at, end, strlen(end) + 1);
        if (strlen(cmdline) + strlen(moved) + 1 < size)
            strcat(cmdline, moved);
        break;
    }
}

// Route stdout/stderr somewhere the user can read after a crash: nxlink if the
// title was launched from it, otherwise a log file on the SD card. Both are
// unbuffered so nothing is lost when the process aborts.
//
// Both streams open the file in append mode, after one truncating open. They
// used to share it through dup2, but each kept its own write position, so
// whichever wrote second overwrote the other -- and when one position ran
// past the end of the file, the gap came back as whatever the SD card held
// there: the stray binary in front of some lines, and a GL renderer string
// that never reached the log. Append mode makes newlib seek to the current
// end before every write, so the two can interleave but never overlap.
// ----- Asynchronous log -----
// Every printf used to be a write to the SD card on the thread that printed:
// the 600-frame summaries (~60 lines) made a 140-190 ms hitch each time. Now
// stdout and stderr are line-buffered FILEs whose output goes into a ring in
// memory, and a low-priority thread writes the ring to the log file. A full
// ring makes the printing thread wait, so nothing is lost. The crash handler
// writes out what the ring still holds before its own report (nxLogDrainUnlocked).
static int s_logFd = -1;
static char s_logRing[4 << 20];
static size_t s_logHead, s_logTail;   // write at head, the thread reads from tail
static Mutex s_logLock;
static CondVar s_logHasData, s_logHasRoom;
static Thread s_logThread;
static volatile bool s_logStop;
static int s_logState;          // 0 idle, 1 the thread is writing, 2 crashed: the crash handler writes
static bool s_logThreadDone;    // the thread finished its last write after a crash

static ssize_t nxLogWrite(struct _reent *, void *, const char *data, size_t length)
{
    const int size = (int)length;
    if (size <= 0)
        return 0;
    mutexLock(&s_logLock);
    for (int done = 0; done < size;) {
        size_t used = s_logHead - s_logTail;
        if (used == sizeof(s_logRing)) {
            condvarWait(&s_logHasRoom, &s_logLock);
            continue;
        }
        size_t chunk = sizeof(s_logRing) - used;
        if (chunk > (size_t)(size - done))
            chunk = (size_t)(size - done);
        size_t at = s_logHead % sizeof(s_logRing);
        if (chunk > sizeof(s_logRing) - at)
            chunk = sizeof(s_logRing) - at;
        memcpy(s_logRing + at, data + done, chunk);
        s_logHead += chunk;
        done += (int)chunk;
    }
    condvarWakeOne(&s_logHasData);
    mutexUnlock(&s_logLock);
    return size;
}

static void nxLogThread(void *)
{
    for (;;) {
        mutexLock(&s_logLock);
        while (s_logHead == s_logTail && !s_logStop)
            condvarWait(&s_logHasData, &s_logLock);
        if (s_logHead == s_logTail && s_logStop) {
            mutexUnlock(&s_logLock);
            return;
        }
        size_t at = s_logTail % sizeof(s_logRing);
        size_t chunk = s_logHead - s_logTail;
        if (chunk > sizeof(s_logRing) - at)
            chunk = sizeof(s_logRing) - at;
        int idle = 0;
        if (!__atomic_compare_exchange_n(&s_logState, &idle, 1, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            mutexUnlock(&s_logLock);   // crashed: the crash handler writes the rest
            return;
        }
        mutexUnlock(&s_logLock);
        ssize_t written = write(s_logFd, s_logRing + at, chunk);   // outside the lock
        mutexLock(&s_logLock);
        s_logTail += written > 0 ? (size_t)written : chunk;
        condvarWakeAll(&s_logHasRoom);
        mutexUnlock(&s_logLock);
        int writing = 1;
        if (!__atomic_compare_exchange_n(&s_logState, &writing, 0, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            __atomic_store_n(&s_logThreadDone, true, __ATOMIC_SEQ_CST);
            return;
        }
    }
}

// Exit: everything printed reaches the file.
static void nxExitStep(const char *step);

static void nxLogShutdown(void)
{
    nxExitStep("atexit: log shutdown, fflush(stdout/stderr)");
    fflush(stdout);
    fflush(stderr);
    nxExitStep("atexit: log shutdown, stopping the log thread");
    mutexLock(&s_logLock);
    s_logStop = true;
    condvarWakeAll(&s_logHasData);
    mutexUnlock(&s_logLock);
    threadWaitForExit(&s_logThread);
    threadClose(&s_logThread);
}

// ---------------------------------------------------------------------------
// Async coalescing config writer. Gated archived-dvar changes (e.g., mod
// scripts toggling cg_crosshairAlpha or menu bindings) used to flush 16 KB
// synchronously across ~550 FS_Printf calls on the Main thread (100-200 ms
// SD hitches every sprint/pause). Debounce 1 s, deduplicate unchanged snapshots
// (after coalescing), and write in one contiguous syscall on a low-priority
// background thread (0x3B on Core 2).
// ---------------------------------------------------------------------------
namespace {
Mutex       s_cfgLock;
CondVar     s_cfgCond;
CondVar     s_cfgDoneCond;
Thread      s_cfgThread;
bool        s_cfgSyncInited = false;
bool        s_cfgStarted = false;
bool        s_cfgStopped = false;
bool        s_cfgStop = false;
bool        s_cfgFlushNow = false;
bool        s_cfgDirty = false;
bool        s_cfgWriting = false;
uint64_t    s_cfgDeadlineTick = 0;
std::string s_cfgPendingPath;
std::string s_cfgPendingData;
std::string s_cfgLastPath;
std::string s_cfgLastData;

static std::string nxNormalizeConfigPath(const char *ospath)
{
    std::string out = ospath ? ospath : "";
    for (char &ch : out) {
        if (ch == '\\')
            ch = '/';
    }
    return out;
}

static bool nxWriteConfigPayloadSync(const std::string &path, const std::string &data)
{
    if (path.empty())
        return false;

    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path.c_str());
    char *scan = tmp;
    if (std::strncmp(scan, "sdmc:/", 6) == 0)
        scan += 6;
    else if (scan[0] == '/')
        ++scan;
    for (char *p = scan; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0777) != 0 && errno != EEXIST) {
                // Keep walking in case intermediate mounted root returned EROFS/ENOSYS.
            }
            *p = '/';
        }
    }

    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return false;

    size_t off = 0;
    const size_t total = data.size();
    bool ok = true;
    while (off < total) {
        const ssize_t w = write(fd, data.data() + off, total - off);
        if (w <= 0) {
            if (w < 0 && errno == EINTR)
                continue;
            ok = false;
            break;
        }
        off += (size_t)w;
    }
    if (close(fd) != 0)
        ok = false;
    return ok;
}

static void nxEnsureCfgSyncInit()
{
    if (s_cfgSyncInited)
        return;
    mutexInit(&s_cfgLock);
    condvarInit(&s_cfgCond);
    condvarInit(&s_cfgDoneCond);
    s_cfgSyncInited = true;
}

static void nxConfigThread(void *)
{
    for (;;) {
        mutexLock(&s_cfgLock);
        while (!s_cfgDirty && !s_cfgStop)
            condvarWait(&s_cfgCond, &s_cfgLock);
        if (!s_cfgDirty && s_cfgStop) {
            mutexUnlock(&s_cfgLock);
            return;
        }

        while (s_cfgDirty && !s_cfgFlushNow && !s_cfgStop) {
            const uint64_t now = armGetSystemTick();
            if (now >= s_cfgDeadlineTick)
                break;
            uint64_t waitNs = armTicksToNs(s_cfgDeadlineTick - now);
            if (waitNs == 0)
                waitNs = 1;
            condvarWaitTimeout(&s_cfgCond, &s_cfgLock, waitNs);
        }

        if (s_cfgPendingPath == s_cfgLastPath && s_cfgPendingData == s_cfgLastData) {
            s_cfgDirty = false;
            condvarWakeAll(&s_cfgDoneCond);
            if (s_cfgStop) {
                mutexUnlock(&s_cfgLock);
                return;
            }
            mutexUnlock(&s_cfgLock);
            continue;
        }

        std::string path = std::move(s_cfgPendingPath);
        std::string payload = std::move(s_cfgPendingData);
        s_cfgPendingPath.clear();
        s_cfgPendingData.clear();
        s_cfgDirty = false;
        s_cfgWriting = true;
        mutexUnlock(&s_cfgLock);

        const bool ok = nxWriteConfigPayloadSync(path, payload);

        mutexLock(&s_cfgLock);
        if (ok && !s_cfgDirty) {
            s_cfgLastPath = std::move(path);
            s_cfgLastData = std::move(payload);
        } else if (!ok) {
            s_cfgLastPath.clear();
            s_cfgLastData.clear();
        }
        s_cfgWriting = false;
        condvarWakeAll(&s_cfgDoneCond);
        if (s_cfgStop && !s_cfgDirty) {
            mutexUnlock(&s_cfgLock);
            return;
        }
        mutexUnlock(&s_cfgLock);
    }
}

static void nxConfigShutdown(void)
{
    if (!s_cfgSyncInited)
        return;
    mutexLock(&s_cfgLock);
    if (!s_cfgStarted || s_cfgStopped) {
        mutexUnlock(&s_cfgLock);
        return;
    }
    s_cfgFlushNow = true;
    s_cfgStop = true;
    condvarWakeAll(&s_cfgCond);
    while (s_cfgDirty || s_cfgWriting)
        condvarWait(&s_cfgDoneCond, &s_cfgLock);
    mutexUnlock(&s_cfgLock);
    threadWaitForExit(&s_cfgThread);
    threadClose(&s_cfgThread);
    mutexLock(&s_cfgLock);
    s_cfgStopped = true;
    s_cfgStarted = false;
    s_cfgFlushNow = false;
    mutexUnlock(&s_cfgLock);
}
} // namespace

extern "C" void NX_QueueConfigWrite(const char *ospath, const char *data, size_t len)
{
    if (!ospath || !*ospath)
        return;
    nxEnsureCfgSyncInit();
    std::string normPath = nxNormalizeConfigPath(ospath);

    mutexLock(&s_cfgLock);
    if (!s_cfgDirty && !s_cfgWriting
        && normPath == s_cfgLastPath
        && len == s_cfgLastData.size()
        && (len == 0 || std::memcmp(data, s_cfgLastData.data(), len) == 0)) {
        mutexUnlock(&s_cfgLock);
        return;
    }

    if (!s_cfgStarted && !s_cfgStopped) {
        if (R_SUCCEEDED(threadCreate(&s_cfgThread, nxConfigThread, nullptr, nullptr, 0x10000, 0x3B, -2))) {
#ifndef KISAK_NX2
            {
                const u32 cmask = nxGetAppCoreMask();
                svcSetThreadCoreMask(s_cfgThread.handle, 31 - __builtin_clz(cmask), cmask);
            }
#endif
            if (R_SUCCEEDED(threadStart(&s_cfgThread))) {
                s_cfgStarted = true;
                atexit(nxConfigShutdown);
            } else {
                threadClose(&s_cfgThread);
            }
        }
    }

    if (!s_cfgStarted) {
        std::string payload(data ? data : "", len);
        mutexUnlock(&s_cfgLock);
        if (nxWriteConfigPayloadSync(normPath, payload)) {
            mutexLock(&s_cfgLock);
            s_cfgLastPath = std::move(normPath);
            s_cfgLastData = std::move(payload);
            mutexUnlock(&s_cfgLock);
        }
        return;
    }

    s_cfgPendingPath = std::move(normPath);
    s_cfgPendingData.assign(data ? data : "", len);
    s_cfgDirty = true;
    s_cfgDeadlineTick = armGetSystemTick() + armGetSystemTickFreq();
    condvarWakeAll(&s_cfgCond);
    mutexUnlock(&s_cfgLock);
}

extern "C" void NX_FlushConfigWrites(void)
{
    if (!s_cfgSyncInited)
        return;
    mutexLock(&s_cfgLock);
    if (!s_cfgStarted) {
        mutexUnlock(&s_cfgLock);
        return;
    }
    s_cfgFlushNow = true;
    condvarWakeAll(&s_cfgCond);
    while (s_cfgDirty || s_cfgWriting)
        condvarWait(&s_cfgDoneCond, &s_cfgLock);
    s_cfgFlushNow = false;
    mutexUnlock(&s_cfgLock);
}

extern "C" void NX_ResetConfigWriteCache(void)
{
    if (!s_cfgSyncInited)
        return;
    mutexLock(&s_cfgLock);
    s_cfgLastPath.clear();
    s_cfgLastData.clear();
    mutexUnlock(&s_cfgLock);
}

// Crash: whatever the ring holds, without the lock (its holder may be the
// thread that faulted), then the report goes straight to the file.
//
// The writer thread may be in the middle of a write() of the same bytes. The
// drain used to write them again, then the thread moved the tail past the head
// and wrote the whole ring over and over: a crash left a log of tens of MB,
// the same lines four or five times. Now the first drain stops the thread and
// waits (up to a second) for a write it has in progress to finish.
static void nxLogDrainUnlocked(void)
{
    if (s_logFd < 0)
        return;
    if (__atomic_exchange_n(&s_logState, 2, __ATOMIC_SEQ_CST) == 1) {
        for (int ms = 0; ms < 1000 && !__atomic_load_n(&s_logThreadDone, __ATOMIC_SEQ_CST); ++ms)
            svcSleepThread(1000000);
    }
    while (s_logTail < s_logHead) {
        size_t at = s_logTail % sizeof(s_logRing);
        size_t chunk = s_logHead - s_logTail;
        if (chunk > sizeof(s_logRing) - at)
            chunk = sizeof(s_logRing) - at;
        ssize_t written = write(s_logFd, s_logRing + at, chunk);
        if (written <= 0)
            break;
        s_logTail += (size_t)written;
    }
}

static void nxSetupLogging(void)
{
    if (nxlinkStdio() >= 0) {
        setvbuf(stdout, NULL, _IONBF, 0);
        setvbuf(stderr, NULL, _IONBF, 0);
        return;
    }
    s_logFd = open(NX_GAME_DIR "/kisakblack.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (s_logFd < 0)
        return;
    mutexInit(&s_logLock);
    condvarInit(&s_logHasData);
    condvarInit(&s_logHasRoom);
    if (R_FAILED(threadCreate(&s_logThread, nxLogThread, nullptr, nullptr, 0x10000, 0x3B, -2))) {
        // No thread: write as before, synchronously.
        dup2(s_logFd, fileno(stdout));
        dup2(s_logFd, fileno(stderr));
        setvbuf(stdout, NULL, _IONBF, 0);
        setvbuf(stderr, NULL, _IONBF, 0);
        return;
    }
#ifndef KISAK_NX2
    {
        const u32 cmask = nxGetAppCoreMask();
        svcSetThreadCoreMask(s_logThread.handle, 31 - __builtin_clz(cmask), cmask);
    }
#endif
    if (R_FAILED(threadStart(&s_logThread))) {
        threadClose(&s_logThread);
        dup2(s_logFd, fileno(stdout));
        dup2(s_logFd, fileno(stderr));
        setvbuf(stdout, NULL, _IONBF, 0);
        setvbuf(stderr, NULL, _IONBF, 0);
        return;
    }
    // Every thread's stdout and stderr end on descriptors 1 and 2, whose
    // device this replaces -- the way libnx routes them to nxlink.
    static devoptab_t s_logDevice;
    static char s_stdoutBuf[4096];
    static char s_stderrBuf[4096];
    s_logDevice.name = "kblog";
    s_logDevice.write_r = nxLogWrite;
    devoptab_list[STD_OUT] = &s_logDevice;
    devoptab_list[STD_ERR] = &s_logDevice;
    setvbuf(stdout, s_stdoutBuf, _IOLBF, sizeof(s_stdoutBuf));
    setvbuf(stderr, s_stderrBuf, _IOLBF, sizeof(s_stderrBuf));
    atexit(nxLogShutdown);
}

extern "C" void nx_mem_status(uint64_t *total, uint64_t *avail); // nx_wincompat.cpp

static void nxReportMemory(void)
{
    uint64_t total = 0, freeHeap = 0;
    nx_mem_status(&total, &freeHeap);
    printf("memory: %llu MB total, %llu MB free heap\n",
           (unsigned long long)(total >> 20), (unsigned long long)(freeHeap >> 20));
    if (freeHeap < (700ull << 20)) {
#ifdef KISAK_NX2
        printf("WARNING: only %llu MB of heap. With kaiHEN running, open hbmenu by holding R\n"
               "         while opening a Switch 2 game, then run OpenBLOPS-NX2 from there.\n",
               (unsigned long long)(freeHeap >> 20));
#else
        printf("WARNING: only %llu MB of heap -- this looks like APPLET mode.\n"
               "         OpenBLOPS-NX needs application mode: launch hbmenu by holding R\n"
               "         while opening an installed game, then run OpenBLOPS-NX from there.\n",
               (unsigned long long)(freeHeap >> 20));
#endif
    }
}

// ----- Crash reporting -----
// libnx runs __libnx_exception_handler on the stack below when a thread
// faults. It logs where, as offsets into the module -- the ELF is linked at 0,
// so they go straight to addr2line against the ELF from the same build -- and
// then ends the process.
//
// It does not hand the exception back. svcReturnFromException is not among
// the syscalls this process may make -- the title it runs under does not
// grant it -- so calling it raised a bad-SVC exception, which came straight
// back here, forever: the console froze and had to be forced off.
// svcExitProcess is always allowed, and a second entry, from another thread
// or from a fault in here, goes straight to it.
//
// The build omits frame pointers (-O2), so there is no frame chain to walk.
// Instead the faulting thread's stack is scanned for words that point into the
// module's code: every live return address is among them, with some stale
// ones mixed in. Read them top down.
extern "C" {
alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
}

// printf could deadlock on a stdout lock the faulting thread holds; format
// into a local buffer and write() it instead.
static void nxCrashWrite(const char *fmt, ...)
{
    char buf[256];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (n <= 0)
        return;
    // The asynchronous log first, so the lines before the crash come first.
    nxLogDrainUnlocked();
    write(s_logFd >= 0 ? s_logFd : fileno(stdout), buf, n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1);
}

static const char *nxExceptionName(u32 desc)
{
    switch (desc) {
    case ThreadExceptionDesc_InstructionAbort: return "instruction abort";
    case ThreadExceptionDesc_MisalignedPC:     return "misaligned PC";
    case ThreadExceptionDesc_MisalignedSP:     return "misaligned SP";
    case ThreadExceptionDesc_SError:           return "SError";
    case ThreadExceptionDesc_BadSVC:           return "bad SVC";
    case ThreadExceptionDesc_Trap:             return "trap (incl. __builtin_trap / __debugbreak)";
    case ThreadExceptionDesc_Other:            return "data abort or other";
    default:                                   return "unknown";
    }
}

static void nxCrashReport(ThreadExceptionDump *ctx);

// Assert_MyHandler: the caller's code addresses, from the same stack scan as
// the crash report, printed before the assert formats its message or traps.
// An assert log used to end at its header with no clue to the caller.
extern "C" void NX_LogAssertStack(void)
{
    MemoryInfo text = {}, stack = {};
    u32 pageInfo;
    svcQueryMemory(&text, &pageInfo, (u64)&NX_LogAssertStack);
    const u64 textBase = text.addr, textEnd = text.addr + text.size;
    const u64 *word = (const u64 *)__builtin_frame_address(0);
    svcQueryMemory(&stack, &pageInfo, (u64)word);
    const u64 *stackEnd = (const u64 *)(stack.addr + stack.size);
    printf("Code addresses on the stack, innermost first (KisakBlack.elf offsets):\n");
    for (int i = 0, found = 0; i < 4096 && word + i < stackEnd && found < 24; ++i) {
        if (word[i] >= textBase && word[i] < textEnd) {
            printf("  elf+0x%llx\n", (unsigned long long)(word[i] - textBase));
            ++found;
        }
    }
    fflush(stdout);
}

// Every thread's exception runs on the one __nx_exception_stack, with its dump
// at the top. When a second thread faults while the first is reporting, its
// entry overwrites that dump and the report's frames, and the log stopped
// right after the header. So the first entry copies the dump out and reports
// from below a pad the second entry's small frame never reaches; the second
// waits for the report to finish before ending the process.
static ThreadExceptionDump s_crashDump;

extern "C" void __libnx_exception_handler(ThreadExceptionDump *ctx)
{
    static int s_entered;
    if (__atomic_fetch_add(&s_entered, 1, __ATOMIC_SEQ_CST))
    {
        svcSleepThread(3000000000ull);
        svcExitProcess();
    }
    s_crashDump = *ctx;
    volatile u8 pad[0x4000];
    pad[0] = 0;
    nxCrashReport(&s_crashDump);
    pad[1] = 0;
    svcExitProcess();
}

static __attribute__((noinline)) void nxCrashReport(ThreadExceptionDump *ctx)
{
    MemoryInfo text = {};
    u32 pageInfo;
    svcQueryMemory(&text, &pageInfo, (u64)&__libnx_exception_handler);
    const u64 textBase = text.addr, textEnd = text.addr + text.size;
    auto inText = [&](u64 a) { return a >= textBase && a < textEnd; };

    nxCrashWrite("\n[nx-crash] ===== CRASH: %s (error_desc 0x%x) =====\n",
                 nxExceptionName(ctx->error_desc), ctx->error_desc);
    nxCrashWrite("[nx-crash] module text 0x%llx..0x%llx; offsets below are KisakBlack.elf addresses\n",
                 (unsigned long long)textBase, (unsigned long long)textEnd);
    const u64 pc = ctx->pc.x, lr = ctx->lr.x;
    if (inText(pc))
        nxCrashWrite("[nx-crash] pc  elf+0x%llx\n", (unsigned long long)(pc - textBase));
    else
        nxCrashWrite("[nx-crash] pc  0x%llx (outside the module)\n", (unsigned long long)pc);
    if (inText(lr))
        nxCrashWrite("[nx-crash] lr  elf+0x%llx\n", (unsigned long long)(lr - textBase));
    else
        nxCrashWrite("[nx-crash] lr  0x%llx (outside the module)\n", (unsigned long long)lr);
    nxCrashWrite("[nx-crash] far 0x%llx  esr 0x%x  sp 0x%llx\n", (unsigned long long)ctx->far.x, ctx->esr,
                 (unsigned long long)ctx->sp.x);
    for (int i = 0; i < 29; i += 4) {
        char line[160];
        int n = 0;
        for (int j = i; j < i + 4 && j < 29; ++j)
            n += snprintf(line + n, sizeof(line) - n, " x%-2d %016llx", j, (unsigned long long)ctx->cpu_gprs[j].x);
        nxCrashWrite("[nx-crash] %s\n", line);
    }

    MemoryInfo stack = {};
    svcQueryMemory(&stack, &pageInfo, ctx->sp.x);
    const u64 *word = (const u64 *)ctx->sp.x;
    const u64 *stackEnd = (const u64 *)(stack.addr + stack.size);
    int found = 0;
    nxCrashWrite("[nx-crash] code addresses on the stack, innermost first:\n");
    for (int i = 0; i < 4096 && word + i < stackEnd && found < 32; ++i) {
        if (inText(word[i])) {
            nxCrashWrite("[nx-crash]   sp+0x%-5x elf+0x%llx\n", i * 8, (unsigned long long)(word[i] - textBase));
            ++found;
        }
    }
    nxCrashWrite("[nx-crash] resolve with: aarch64-none-elf-addr2line -f -C -e build-nx/KisakBlack.elf <elf+ offsets>\n");
    nxCrashWrite("[nx-crash] exiting\n");

    svcExitProcess();
}

// The NRO this process was started from (argv[0] from the homebrew loader or a
// forwarder), for chain-loading its sibling.
static char s_nroPath[512];

// The SP <-> MP handoff (retail: BlackOps.exe / BlackOpsMP.exe through Steam).
// Asks the homebrew loader to start <nroName> from this NRO's folder once this
// one exits; the caller then quits normally (Sys_Quit -> exit). A loader that
// cannot chain-load (envHasNextLoad false) just returns to its menu.
#ifndef KISAK_NX2
// The installed title (a forwarder) whose NACP name is <name>, or 0. Logs every
// installed title with "kisak" in its name, so a renamed forwarder shows up.
// Switch 2 has no forwarders: kaiHEN starts homebrew only from its loader.
static u64 nxFindInstalledTitle(const char *name)
{
    if (R_FAILED(nsInitialize()))
        return 0;
    NsApplicationControlData *control = (NsApplicationControlData *)malloc(sizeof(NsApplicationControlData));
    NsApplicationRecord records[32];
    s32 offset = 0, count = 0;
    u64 found = 0;
    while (control && !found && R_SUCCEEDED(nsListApplicationRecord(records, 32, offset, &count)) && count > 0) {
        for (s32 i = 0; i < count && !found; ++i) {
            u64 size = 0;
            NacpLanguageEntry *entry = nullptr;
            if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, records[i].application_id,
                                                     control, sizeof(*control), &size))
                || R_FAILED(nacpGetLanguageEntry(&control->nacp, &entry)) || !entry)
                continue;
            char lower[sizeof(entry->name)];
            size_t n = 0;
            for (; n + 1 < sizeof(lower) && entry->name[n]; ++n)
                lower[n] = (char)tolower((unsigned char)entry->name[n]);
            lower[n] = '\0';
            if (strstr(lower, "openblops"))
                printf("[nx] installed title %016lx '%s'\n", records[i].application_id, entry->name);
            if (!strcasecmp(entry->name, name))
                found = records[i].application_id;
        }
        offset += count;
    }
    free(control);
    nsExit();
    return found;
}
#endif

extern "C" bool NX_ChainLoadSibling(const char *nroName)
{
    nxHandOverUser();
    char path[512];
    const char *slash = strrchr(s_nroPath, '/');
    if (s_nroPath[0] && slash)
        snprintf(path, sizeof(path), "%.*s/%s", (int)(slash - s_nroPath), s_nroPath, nroName);
    else
        snprintf(path, sizeof(path), "%s/%s", NX_GAME_DIR, nroName);

    // The loader (hbmenu, sphaira, a forwarder) starts the NRO once this one
    // exits, as for any homebrew. That needs a clean exit (NX_PrepareExit):
    // before it, KisakBlack's threads outlived the exit and the next NRO
    // crashed (Atmosphere report: the render thread running unmapped code).
    if (envHasNextLoad()) {
        char args[600];
        snprintf(args, sizeof(args), "\"%s\"", path);
        Result rc = envSetNextLoad(path, args);
        printf("[nx] next load: %s (rc 0x%x)\n", path, rc);
        if (R_SUCCEEDED(rc))
            return true;
    }

#ifndef KISAK_NX2
    // A loader that cannot chain-load: when running as an application, launch
    // the sibling's installed forwarder title instead (a fresh process after
    // this one exits).
    const AppletType appletType = appletGetAppletType();
    if (appletType == AppletType_Application || appletType == AppletType_SystemApplication) {
        Result directRc = appletRequestLaunchApplication(NX_SIBLING_TITLE_ID, nullptr);
        printf("[nx] launch sibling NSP title %016llx after exit (rc 0x%x)\n",
               (unsigned long long)NX_SIBLING_TITLE_ID, directRc);
        if (R_SUCCEEDED(directRc))
            return true;
        char title[64];
        snprintf(title, sizeof(title), "%s", nroName);
        if (char *dot = strrchr(title, '.'))
            *dot = '\0';
        const u64 titleId = nxFindInstalledTitle(title);
        if (titleId) {
            Result rc = appletRequestLaunchApplication(titleId, nullptr);
            printf("[nx] launch title %016lx '%s' after exit (rc 0x%x)\n", titleId, title, rc);
            if (R_SUCCEEDED(rc))
                return true;
        }
    }
#endif
    printf("[nx] cannot start %s from this loader; quitting\n", path);
    return true;
}

// ---------------------------------------------------------------------------
// Clean exit back to the homebrew loader. The loader runs the next NRO (the
// SP <-> MP button, or just its menu) in this same process, so nothing of this
// one may keep running or keep memory the next one will use. Sys_Quit calls
// NX_PrepareExit right before exit():
//  - the mixer thread stops and audout closes (SD_Shutdown; idempotent);
//  - every engine thread is paused for good and its stack freed
//    (NX_FreezeEngineThreads, nx_wincompat.cpp);
// and as the very last atexit step the GPU service is closed: mesa's EGL took
// a reference to libnx's nv service, whose transfer memory comes out of the
// heap the next NRO gets, and eglTerminate never runs (the GL context belongs
// to the render thread, now frozen). Closing the session frees every GPU
// allocation in the kernel. The log thread and sockets close in their own
// atexit handlers.
// ---------------------------------------------------------------------------
void SD_Shutdown();                                 // nx_snd.cpp
extern "C" int NX_FreezeEngineThreads(int *pausedOut); // nx_wincompat.cpp
#ifdef NX_DXVK
extern "C" void NX_DxvkConfigure(const char *executable);
extern "C" void NX_DxvkRequestStop();
extern "C" bool NX_DxvkShutdown();
#else
extern "C" bool NX_GlRelease(unsigned int timeoutMs); // nx_d3d9_null.cpp
#endif
static bool s_exitPrepared;
static bool s_glReleased;

// Exit watchdog. The first clean-exit build froze in exit() after the threads
// were frozen, with the log thread already gone. Each step below records its
// name; if exit has not reached userAppExit (after every atexit handler and
// destructor) within 8 s, the watchdog writes the step straight to the log
// file and ends the process -- the title closes instead of hanging.
static const char *volatile s_exitStep = "not exiting";
static Thread s_exitWatchdog;
static UEvent s_exitDone;
static bool s_exitWatchdogRunning;

static void nxExitStep(const char *step)
{
    s_exitStep = step;
}

static void nxExitWatchdog(void *)
{
    if (R_SUCCEEDED(waitSingle(waiterForUEvent(&s_exitDone), 8000000000ull)))
        return;
    char line[160];
    int n = snprintf(line, sizeof(line), "[nx] exit stalled for 8 s at: %s; ending the process\n", (const char *)s_exitStep);
    if (s_logFd >= 0 && n > 0)
        write(s_logFd, line, (size_t)n);
    svcExitProcess();
}

// Last step before the loader takes the heap back to load the next NRO into
// it. hbl aborted with 0xD401 (invalid current memory state) on the first
// exit that got this far: the heap still had the guard pages
// (nx_wincompat.cpp: a Perm_None page after every VirtualAlloc block and
// large malloc, up to 1500, never freed at exit). Make every heap page plain
// read-write again and clear uncached marks; log what was fixed and anything
// still borrowed, IPC- or device-mapped (a service still holds it).
static void nxExitWrite(const char *line, int n)
{
    if (s_logFd >= 0 && n > 0)
        write(s_logFd, line, (size_t)n);
}

static void nxRestoreHeapForNextLoad(void)
{
    char line[200];
    int permFixed = 0, attrFixed = 0, held = 0;
    u64 permBytes = 0;
    MemoryInfo info;
    u32 pageInfo;
    for (u64 addr = 0; R_SUCCEEDED(svcQueryMemory(&info, &pageInfo, addr)) && info.size; addr = info.addr + info.size) {
        if (info.addr + info.size <= addr)
            break;   // wrapped: end of the address space
        if (info.type != MemType_Heap)
            continue;
        if (info.perm != Perm_Rw && R_SUCCEEDED(svcSetMemoryPermission((void *)info.addr, info.size, Perm_Rw))) {
            ++permFixed;
            permBytes += info.size;
        }
        if ((info.attr & MemAttr_IsUncached)
            && R_SUCCEEDED(svcSetMemoryAttribute((void *)info.addr, info.size, MemAttr_IsUncached, 0)))
            ++attrFixed;
        if (info.attr & (MemAttr_IsBorrowed | MemAttr_IsIpcMapped | MemAttr_IsDeviceMapped)) {
            if (held++ < 20)
                nxExitWrite(line, snprintf(line, sizeof(line),
                    "[nx] exit: heap %#lx +%#lx still held: attr %#x ipc %u device %u\n",
                    info.addr, info.size, info.attr, info.ipc_refcount, info.device_refcount));
        }
    }
    nxExitWrite(line, snprintf(line, sizeof(line),
        "[nx] exit: heap restored for the next NRO: %d ranges made read-write (%lu KB), %d uncached cleared, %d still held\n",
        permFixed, (unsigned long)(permBytes >> 10), attrFixed, held));
}

extern "C" void userAppExit(void)
{
    if (!s_exitWatchdogRunning)
        return;
    nxExitStep("userAppExit");
    ueventSignal(&s_exitDone);
    threadWaitForExit(&s_exitWatchdog);
    threadClose(&s_exitWatchdog);
    s_exitWatchdogRunning = false;
    // After the watchdog is gone, so its own stack is not counted as held.
    nxRestoreHeapForNextLoad();
}

// ---------------------------------------------------------------------------
// Stall detector. A freeze in Five (2026-10-04) left no trace: the main thread
// stopped, so HOME's close request went unread and the system killed the
// title, and the last seconds of log were still in the ring. This thread
// watches the main loop's heartbeat (NX_PumpAppletMessages, once a frame).
// When it has not moved for 4 s in play (30 s at boot and while a level
// loads, which block the main loop by design), it writes straight to
// the log file -- not through the ring, whose writer may be the stuck one --
// how long, whether the log writer is still draining, and every profiled
// thread's open scopes; again every 15 s while the stall lasts.
// ---------------------------------------------------------------------------
static volatile u64 s_mainHeartbeat;
static Thread s_stallThread;
static UEvent s_stallStop;
static bool s_stallRunning;
static Handle s_stallMainHandle;
int NxProf_DescribeOpenScopes(char *out, int size);   // nx_prof.cpp

static void nxStallWrite(const char *text, int n)
{
    if (s_logFd >= 0 && n > 0)
        write(s_logFd, text, (size_t)n);
}

// Capture into fixed storage while the main thread is paused, then resume it
// before formatting or writing. A stalled thread may hold libc/stdio locks.
static void nxStallCaptureMain()
{
    char line[192];
    auto emit = [&](const char *label, u64 address, u64 base, u64 end) {
        const int n = address >= base && address < end
            ? snprintf(line, sizeof(line), "[nx-stall] %s elf+0x%llx\n", label, (unsigned long long)(address - base))
            : snprintf(line, sizeof(line), "[nx-stall] %s 0x%llx (outside module)\n", label, (unsigned long long)address);
        nxStallWrite(line, n);
    };
    if (!s_stallMainHandle || !envIsSyscallHinted(0x32) || !envIsSyscallHinted(0x33))
    {
        nxStallWrite(line, snprintf(line, sizeof(line), "[nx-stall] main context capture unavailable; use scope breadcrumbs\n"));
        return;
    }
    static ThreadContext context;
    static u64 words[1024];
    size_t count = 0;
    const Result pause = svcSetThreadActivity(s_stallMainHandle, ThreadActivity_Paused);
    if (R_FAILED(pause))
    {
        nxStallWrite(line, snprintf(line, sizeof(line), "[nx-stall] pause main failed: 0x%x\n", pause));
        return;
    }
    const Result capture = svcGetThreadContext3(&context, s_stallMainHandle);
    if (R_SUCCEEDED(capture))
    {
        MemoryInfo memory = {};
        u32 page;
        if (!(context.sp & 7) && R_SUCCEEDED(svcQueryMemory(&memory, &page, context.sp))
            && (memory.perm & Perm_R) && context.sp >= memory.addr
            && context.sp - memory.addr < memory.size)
        {
            const size_t available = static_cast<size_t>(memory.size - (context.sp - memory.addr));
            count = available / sizeof(u64);
            if (count > sizeof(words) / sizeof(words[0])) count = sizeof(words) / sizeof(words[0]);
            memcpy(words, reinterpret_cast<const void *>(context.sp), count * sizeof(u64));
        }
    }
    const Result resume = svcSetThreadActivity(s_stallMainHandle, ThreadActivity_Runnable);
    nxStallWrite(line, snprintf(line, sizeof(line), "[nx-stall] main context: capture=0x%x resume=0x%x\n", capture, resume));
    if (R_FAILED(capture)) return;
    MemoryInfo text = {};
    u32 page;
    if (R_FAILED(svcQueryMemory(&text, &page, reinterpret_cast<u64>(&nxStallCaptureMain)))) return;
    const u64 base = text.addr, end = text.addr + text.size;
    emit("main pc", context.pc.x, base, end);
    emit("main lr", context.lr, base, end);
    int found = 0;
    for (size_t i = 0; i < count && found < 24; ++i)
        if (words[i] >= base && words[i] < end)
        {
            char label[48];
            snprintf(label, sizeof(label), "stack candidate sp+0x%zx", i * sizeof(u64));
            emit(label, words[i], base, end);
            ++found;
        }
}

// A stuck main loop never reads HOME's close request, and the system then
// kills the title as a crash.
static bool nxStallExitRequested()
{
    u32 message = 0;
    while (R_SUCCEEDED(appletGetMessage(&message))) {
        if (message == AppletMessage_ExitRequest)
            return true;
        appletProcessMessage(message);
    }
    return false;
}

static void nxStallThread(void *)
{
    u64 lastBeat = s_mainHeartbeat;
    size_t lastTail = s_logTail;
    int stalledFor = 0, nextReport = 0;
    while (R_FAILED(waitSingle(waiterForUEvent(&s_stallStop), 1000000000ull))) {
        const u64 beat = s_mainHeartbeat;
        // Boot (no frame yet: the menu level loads inside Com_Init) and level
        // loads block the main loop for long stretches by design, so the limit
        // there is 30 s; in play, and with zones loading behind the running menu,
        // it is 4 s.
        const int limit = (beat == 0 || (NX_LoadBoostActive() && !NX_LoadBoostBackgroundLoading())) ? 30 : 4;
        if (beat != lastBeat) {
            if (nextReport && stalledFor >= nextReport - 15) {
                char line[96];
                nxStallWrite(line, snprintf(line, sizeof(line), "[nx-stall] main loop running again after %d s\n", stalledFor));
            }
            lastBeat = beat;
            stalledFor = 0;
            nextReport = 0;
            lastTail = s_logTail;
            continue;
        }
        ++stalledFor;
        if (stalledFor >= limit && nxStallExitRequested()) {
            appletUnlockExit();
            svcSleepThread(3000000000ull);
            svcExitProcess();
        }
        if (!nextReport)
            nextReport = limit;
        if (stalledFor < nextReport)
            continue;
        nextReport += 15;
        static char report[4096];
        const size_t tail = s_logTail, head = s_logHead;
        int n = snprintf(report, sizeof(report),
            "[nx-stall] main loop stuck for %d s (heartbeat %llu, %s); log ring %zu KB pending, writer %s\n",
            stalledFor, (unsigned long long)beat, beat == 0 ? "boot" : NX_LoadBoostActive() ? "loading" : "in play",
            (head - tail) >> 10,
            tail != lastTail ? "still draining" : head != tail ? "NOT draining" : "idle");
        lastTail = tail;
        n += NxProf_DescribeOpenScopes(report + n, (int)sizeof(report) - n);
        nxStallWrite(report, n);
        nxStallCaptureMain();
    }
}

static void nxStallStart(void)
{
    s_stallMainHandle = threadGetCurHandle();
    ueventCreate(&s_stallStop, false);
    // Above every engine thread (0x2C and lower): it mostly sleeps, and a hang
    // where engine threads spin (the device spinlock, ...) starved it at 0x3B,
    // so the log just stopped without a report.
    if (R_SUCCEEDED(threadCreate(&s_stallThread, nxStallThread, nullptr, nullptr, 0x8000, 0x1E, -2))
        && R_SUCCEEDED(threadStart(&s_stallThread)))
        s_stallRunning = true;
}

static void nxStallStop(void)
{
    if (!s_stallRunning)
        return;
    ueventSignal(&s_stallStop);
    threadWaitForExit(&s_stallThread);
    threadClose(&s_stallThread);
    s_stallRunning = false;
}

extern "C" void NX_InputExit(void);   // nx_xinput.cpp

extern "C" void NX_PrepareExit(void)
{
    if (s_exitPrepared)
        return;
    NX_UpdateStop();   // the updater's worker, before the sockets close
    nxStallStop();
    ueventCreate(&s_exitDone, false);
    if (R_SUCCEEDED(threadCreate(&s_exitWatchdog, nxExitWatchdog, nullptr, nullptr, 0x4000, 0x2B, -2))
        && R_SUCCEEDED(threadStart(&s_exitWatchdog)))
        s_exitWatchdogRunning = true;
    NX_SaltyNXStop();
    NX_LoadBoostExit();
    NX_InputExit();
    nxExitStep("SD_Shutdown");
    SD_Shutdown();
    nxExitStep("stopping texture readers");
    DB_KbzStopReaders();
#ifdef NX_DXVK
    NX_DxvkRequestStop();
#else
    nxExitStep("releasing EGL on the render thread");
    s_glReleased = NX_GlRelease(2000);
#endif
    nxExitStep("stopping engine threads");
    int paused = 0;
    const int exited = NX_FreezeEngineThreads(&paused);
#ifdef NX_DXVK
    // A paused engine thread may still hold a device lock.
    nxExitStep("releasing DXVK resources, GPU and worker threads");
    if (paused == 0) s_glReleased = NX_DxvkShutdown();
    else printf("[nx-dxvk] %d engine threads paused; GPU teardown deferred to process exit\n", paused);
#endif
    s_exitPrepared = true;
    printf("[nx] exit: audio closed, renderer %s, %d engine threads exited, %d paused (did not exit)\n",
           s_glReleased ? "released" : "NOT released (render thread did not answer)", exited, paused);
    nxExitStep("exit(): atexit handlers registered after main's (mesa, libraries)");
}

static void nxReleaseGpuAtExit(void)
{
    if (!s_exitPrepared)
        return;
#ifndef KISAK_NX2
    // With EGL still up the nv session cannot give its transfer memory back and
    // nvExit would wait forever; skip it then (the next NRO may still crash).
    // On Switch 2 libounce closes the GPU device itself (__nx_gpu_exit).
    if (s_glReleased) {
        nxExitStep("atexit: nvExit");
        for (int i = 0; i < 16; ++i)   // any references mesa left; extra calls do nothing
            nvExit();
    }
#endif
    nxExitStep("after atexit: C++ destructors, libc cleanup");
}

extern "C" void nx_sbrk_flush_log(void);

// Called from Win_GetEvent on the main thread every frame. Nothing read the
// applet's messages before, so closing the title from HOME went unanswered:
// with appletLockExit held the system waited, then killed the process (shown
// as a crash), and settings were never written. True once the system asks the
// title to close; the caller then runs the normal quit, which exits through
// exit() -> atexit appletUnlockExit. Other messages get libnx's handling.
extern "C" bool NX_PumpAppletMessages(void)
{
    static bool s_exitRequested;
    ++s_mainHeartbeat;
    nx_sbrk_flush_log();
    NX_LoadBoostUpdate();
    u32 msg = 0;
    while (!s_exitRequested && R_SUCCEEDED(appletGetMessage(&msg))) {
        if (msg == AppletMessage_ExitRequest) {
            printf("[nx] the system asked the title to close (HOME); quitting\n");
            s_exitRequested = true;
        } else {
            appletProcessMessage(msg);
        }
    }
    NX_DisplayUpdate();
    return s_exitRequested;
}

int main(int argc, char **argv)
{
    // Registered first, so it runs last of the atexit handlers.
    atexit(nxReleaseGpuAtExit);

    if (argc > 0 && argv && argv[0])
        snprintf(s_nroPath, sizeof(s_nroPath), "%s", argv[0]);

    // Keep the applet alive while the game runs its own main loop.
    appletLockExit();
    NX_SaltyNXStart();

    socketInitializeDefault();

    atexit([]{ nxExitStep("atexit: socketExit (2)"); socketExit(); });
    mkdir(NX_GAME_DIR, 0777);
    socketInitializeDefault();
    atexit([]{ nxExitStep("atexit: socketExit (1)"); socketExit(); });
    atexit([]{ nxExitStep("atexit: appletUnlockExit"); appletUnlockExit(); });
    atexit(NX_SaltyNXStop);
    chdir(NX_GAME_DIR);

    nxSetupLogging();
    NX_VfsInit();
    atexit(NX_VfsShutdown);
    NX_ModLoader_Init();
    // Files an update could not replace while they were in use (nx_update.h).
    NX_UpdateApplyPending();
    nxStallStart();
    NX_DisplayInit();
#ifdef NX_DXVK
    NX_DxvkConfigure(s_nroPath[0] ? s_nroPath : NX_GAME_DIR "/" NX_GAME_NRO);
#endif
    NX_LoadBoostInit();
    Sys_BinkInitClock();
    atexit(NX_LoadBoostExit);

    nx_wincompat_init_main_thread();
    NxProf_SetThreadName("main");

    // Sys_Print writes every message twice: once via OutputDebugStringA and
    // once via Conbuf_AppendText. Both land in the same log here, so mute the
    // OutputDebugStringA copy (tlPrintf still uses it directly).
    extern int enable_OutputDebugString;
    enable_OutputDebugString = 0;

    printf("OpenBLOPS-NX starting (dir: %s)\n", NX_GAME_DIR);
    printf("nro: %s (chain-load %s)\n", s_nroPath[0] ? s_nroPath : "<no argv[0]>",
           envHasNextLoad() ? "supported" : "not supported by this loader");
    printf("build: " __DATE__ " " __TIME__ "\n");
    {
        const u32 cmask = nxGetAppCoreMask();
        printf("[nx-cpu] Process core mask=0x%x (%d cores)\n", cmask, __builtin_popcount(cmask));
    }
    nxReportMemory();

    // "allowdupe" (must be a prefix) skips the duplicate-instance semaphore
    // file; "nodump" skips the minidump handler.
    static char cmdline[2048];
    snprintf(cmdline, sizeof(cmdline), "allowdupe nodump +set r_mode %dx%d", NX_SCREEN_WIDTH, NX_SCREEN_HEIGHT);
    nxAppendPlayerName(cmdline, sizeof(cmdline));
    nxAppendCmdlineFile(cmdline, sizeof(cmdline));
    printf("command line: %s\n", cmdline);
    nx_set_command_line(cmdline);
    // The update check runs while the game loads, so its popup can show as
    // soon as the main menu does (MP takes several seconds to get there).
    // "+set nx_update_check 0" in cmdline.txt turns it off.
    if (!strstr(cmdline, "nx_update_check 0") && !strstr(cmdline, "nx_update_check \"0\""))
        NX_UpdateStartCheck();

    // WinMain runs the engine and never returns (infinite Com_Frame loop).
    int rc = WinMain((HINSTANCE)1, NULL, cmdline, 1);

    socketExit();
    appletUnlockExit();
    return rc;
}
