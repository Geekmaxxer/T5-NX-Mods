#include "nx_profile.h"
#include "nx_install.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define strcasecmp _stricmp
#define mkdir(p, m) _mkdir(p)
#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & _S_IFMT) == _S_IFDIR)
#endif
#endif

extern "C" const char *nx_get_install_dir(void);

namespace {

static char s_accountFolder[64] = "";
static char s_playersRelDir[96] = "players";
static bool s_accountSet = false;
static bool s_dirCreated = false;

static bool isReservedWindowsName(const char *name)
{
    static const char *const kReserved[] = {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"
    };
    for (const char *r : kReserved)
    {
        if (strcasecmp(name, r) == 0)
            return true;
    }
    return false;
}

static void mkdirRecursive(const char *path)
{
    if (!path || !*path)
        return;
    char tmp[512];
    std::snprintf(tmp, sizeof(tmp), "%s", path);
    char *scan = tmp;
    if (std::strncmp(scan, "sdmc:/", 6) == 0)
        scan += 6;
    else if (scan[0] == '/')
        ++scan;
    for (char *p = scan; *p; ++p)
    {
        if (*p == '/')
        {
            *p = '\0';
            if (mkdir(tmp, 0777) != 0 && errno != EEXIST)
            {
                // Ignore intermediate mountpoint errors.
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0777) != 0 && errno != EEXIST)
    {
        // Best-effort creation.
    }
}

} // namespace

extern "C" void NX_SanitizeAccountFolderName(const char *nickname, uint64_t uidLow, uint64_t uidHigh,
                                             char *out, size_t outSize)
{
    if (!out || outSize == 0)
        return;
    out[0] = '\0';

    char buf[64] = {};
    size_t n = 0;
    if (nickname)
    {
        for (const unsigned char *p = reinterpret_cast<const unsigned char *>(nickname);
             *p && n + 1 < sizeof(buf); ++p)
        {
            const unsigned char c = *p;
            if (c < 0x20u || c == 0x7Fu)
                continue;
            if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/'
                || c == '\\' || c == '|' || c == '?' || c == '*')
            {
                if (n > 0 && buf[n - 1] != '_')
                    buf[n++] = '_';
                continue;
            }
            buf[n++] = static_cast<char>(c);
        }
    }
    buf[n] = '\0';

    // Trim leading spaces/dots and trailing spaces/dots (FAT32 forbids trailing dots/spaces).
    size_t start = 0;
    while (buf[start] == ' ' || buf[start] == '.')
        ++start;
    size_t end = n;
    while (end > start && (buf[end - 1] == ' ' || buf[end - 1] == '.'))
        --end;

    char trimmed[64] = {};
    if (end > start)
    {
        const size_t len = end - start;
        std::memcpy(trimmed, buf + start, len);
        trimmed[len] = '\0';
    }

    if (trimmed[0] == '\0' || isReservedWindowsName(trimmed))
    {
        if (uidLow || uidHigh)
            std::snprintf(out, outSize, "Player_%08x", static_cast<unsigned>(uidLow & 0xFFFFFFFFu));
        else
            std::snprintf(out, outSize, "Default");
    }
    else
    {
        std::snprintf(out, outSize, "%s", trimmed);
    }
}

extern "C" void NX_ProfileSetAccount(const char *nickname, uint64_t uidLow, uint64_t uidHigh)
{
    NX_SanitizeAccountFolderName(nickname, uidLow, uidHigh, s_accountFolder, sizeof(s_accountFolder));
    std::snprintf(s_playersRelDir, sizeof(s_playersRelDir), "players/%s", s_accountFolder);
    s_accountSet = true;
    s_dirCreated = false;
    std::printf("[nx-profile] active Switch account profile: '%s' -> %s/%s/\n",
                s_accountFolder, nx_get_install_dir(), s_playersRelDir);
}

extern "C" void NX_ProfileEnsureInitialized(NxProfileTrigger trigger)
{
    if (!s_accountSet)
    {
        NX_SanitizeAccountFolderName("", 0, 0, s_accountFolder, sizeof(s_accountFolder));
        std::snprintf(s_playersRelDir, sizeof(s_playersRelDir), "players/%s", s_accountFolder);
        s_accountSet = true;
    }

    char absDir[512];
    std::snprintf(absDir, sizeof(absDir), "%s/%s", nx_get_install_dir(), s_playersRelDir);
    struct stat st = {};
    const bool existed = (stat(absDir, &st) == 0 && S_ISDIR(st.st_mode));
    if (!existed)
    {
        mkdirRecursive(absDir);
        std::printf("[nx-profile] created per-account profile folder (trigger=%d): %s\n",
                    (int)trigger, absDir);
    }
    else if (!s_dirCreated)
    {
        std::printf("[nx-profile] using existing per-account profile folder (trigger=%d): %s\n",
                    (int)trigger, absDir);
    }
    s_dirCreated = true;
}

extern "C" const char *NX_GetPlayersDir(void)
{
    return s_playersRelDir;
}

extern "C" const char *NX_GetAccountProfileName(void)
{
    return s_accountFolder[0] ? s_accountFolder : "Default";
}

extern "C" void NX_GetAccountSaveRoot(char *out, size_t outSize)
{
    if (!out || outSize == 0)
        return;
    std::snprintf(out, outSize, "%s/%s/saves", nx_get_install_dir(), NX_GetPlayersDir());
}
