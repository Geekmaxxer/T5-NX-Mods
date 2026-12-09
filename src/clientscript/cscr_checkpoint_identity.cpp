#include "cscr_checkpoint_identity.h"
#ifdef KISAK_SP
#include "cscr_variable.h"
#include <game_mp/checkpoint_identity.h>
namespace {
checkpoint::SourceIdentity sources[2];
checkpoint::SourceIdentity authoredSources;
}

void Scr_ResetCheckpointIdentity_SP(scriptInstance_t inst)
{
    sources[inst].Reset();
    if (inst == SCRIPTINSTANCE_SERVER)
        authoredSources.Reset();
}

void Scr_RecordCheckpointSource_SP(scriptInstance_t inst, const char *filename, const char *source, int size,
    const char *original, int originalSize)
{
    if (!source || size < 0)
        return;
    const auto nameHash = checkpoint::Crc32(filename, std::strlen(filename));
    const auto sourceHash = checkpoint::Crc32(source, static_cast<std::size_t>(size));
    sources[inst].RecordDigest(nameHash, size, sourceHash);
    if (inst == SCRIPTINSTANCE_SERVER)
        authoredSources.RecordDigest(nameHash, original ? originalSize : size,
            original ? checkpoint::Crc32(original, static_cast<std::size_t>(originalSize)) : sourceHash);
}

std::uint32_t Scr_ZMSaverSourceIdentity_SP(scriptInstance_t inst)
{
    // ZMSaver restores named fields and workers instead of VM code positions.
    return inst == SCRIPTINSTANCE_SERVER && authoredSources.Count()
        ? authoredSources.Finish(0, 0, 0) : 0;
}
std::uint32_t Scr_CheckpointIdentity_SP(scriptInstance_t inst){
    const auto& pub=gScrVarPub[inst];
    return sources[inst].Finish(pub.checksum,static_cast<std::uint32_t>(pub.endScriptBuffer-pub.programBuffer),sizeof(void*));
}
std::uint32_t Scr_CheckpointSourceCount_SP(scriptInstance_t inst){return sources[inst].Count();}
#endif
