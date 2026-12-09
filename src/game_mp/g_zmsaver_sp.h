#pragma once

#if defined(KISAK_NX) && defined(KISAK_SP)
#include "zmsaver_capture.h"
struct gentity_s;
struct XAnimTree_s;
struct DObj;
void G_ZMSaverRegister_SP();
bool G_ZMSaverAcceptanceStartup_SP();
void G_ZMSaverCacheScriptFields_SP();
void CG_ZMSaverCacheRadioFields_SP();
void CG_ZMSaverTickRadio_SP();
void CG_ZMSaverObserveScriptWait_SP(unsigned thread, const char *resume, unsigned wakeTime);
void CG_ZMSaverUpdateSumpfPeter_SP();
int G_ZMSaverAdjustScriptWait_SP(unsigned localId, const char *resume, int ticks);
void G_ZMSaverObserveScriptWait_SP(unsigned thread, unsigned leaf, const char *resume, unsigned wakeTime, int originalTicks);
bool G_ZMSaverSuppressClientFlag_SP(const gentity_s *entity, int flag);
void G_ZMSaverInit_SP();
void G_ZMSaverNotifyRoundStart_SP();
void G_ZMSaverNotifyRoundEnd_SP();
void G_ZMSaverBeforeHostQuit_SP();
const char *G_ZMSaverSaveBlocked_SP();
bool G_ZMSaverRestoringScreen_SP();
bool G_ZMSaverAudioMuted_SP();
bool G_ZMSaverCountdownState_SP(int &remainingMs, float &alpha);
bool G_ZMSaverAutoSaveIndicator_SP(unsigned &elapsedMs);
void G_ZMSaverNotifyBeforeFirstWave_SP();
void G_ZMSaverNotifyWorldChanged_SP();
void G_ZMSaverObserveFadingBlur_SP(int client, int durationMs, float radius);
int G_ZMSaverNachtBarrelHazardDuration_SP(int durationMs, const float (&origin)[3]);
bool G_ZMSaverWaterfallHoldsTrigger_SP(unsigned owner);
void G_ZMSaverObserveNotify_SP(unsigned owner, unsigned event);
bool G_ZMSaverObservePlaySound_SP(const gentity_s &entity, unsigned alias, unsigned event);
bool G_ZMSaverSuppressPlayerDamage_SP(const gentity_s *target);
bool G_ZMSaverHoldSpawnSignal_SP();
bool G_ZMSaverSkipRoundOpeningThread_SP(const char *caller, const char *target, unsigned receiver, int parameters);
bool G_ZMSaverHoldsPlayerControls_SP();
bool G_ZMSaverHidesFlytrapFloaters_SP();
void CG_ZMSaverObserveHiddenFlytrapFloater_SP();
void G_ZMSaverActorAllocated_SP(gentity_s &actor, const gentity_s &spawner);
bool G_ZMSaverHoldsActor_SP(const gentity_s &actor);
bool G_ZMSaverFreezesClientEntity_SP(int entNum);
void G_ZMSaverEnsureClientActorPosed_SP(int entNum, DObj *obj);
bool G_ZMSaverNeedsActorActionScripts_SP();
bool G_ZMSaverNeedsKinoTeleportScript_SP();
bool G_ZMSaverNeedsFiveThiefScript_SP();
bool G_ZMSaverStartingActorPain_SP(gentity_s &actor);
void G_ZMSaverOnActorGait_SP(gentity_s &actor, XAnimTree_s *tree, unsigned index, unsigned notifyName);
void G_ZMSaverFrame_SP(bool paused = false);
void G_ZMSaverShutdown_SP();
zmsaver::Slot G_ZMSaverReadSlot_SP(std::string_view map, unsigned slot, bool previous = false);
std::unique_ptr<zmsaver::Thumbnail> G_ZMSaverReadThumbnail_SP(std::string_view map, unsigned slot, zmsaver::SlotRevision revision);
bool G_ZMSaverQueueUiSave_SP(unsigned slot, std::optional<zmsaver::SlotRevision> replace);
bool G_ZMSaverQueueUiRestore_SP(std::string_view map, unsigned slot, zmsaver::RestoreMode mode,
    zmsaver::SlotRevision revision, bool previous = false);
bool G_ZMSaverDeleteSlot_SP(std::string_view map, unsigned slot, std::string &error);
std::string G_ZMSaverRestoreNotice_SP(bool banner = false);
std::string G_ZMSaverSaveStatus_SP(bool &busy);
bool G_ZMSaverUiAuditActive_SP();
std::string G_ZMSaverUiAuditMap_SP();
std::string G_ZMSaverAuditShotPath_SP(const char *filename);
int G_ZMSaverUiAuditStage_SP();
void G_ZMSaverUiAuditAdvance_SP(int nextStage, const char *detail);
void G_ZMSaverUiAuditFail_SP(const char *reason);
bool G_ZMSaverUiAuditCountdownDone_SP();
#endif
