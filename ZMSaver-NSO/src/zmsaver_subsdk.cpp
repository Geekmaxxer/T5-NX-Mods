// ZMSaver-NSO (subsdk1) for OpenBLOPS-NX (SP only).
// Registers into main.nso's g_nxModHost via T5NxMod_Register().
// Routes all saves through per-account Switch profile storage
// (sdmc:/switch/OpenBLOPS-NX/players/<AccountName>/saves/zmsaver/)
// and automatically disables itself whenever any Mod-Launcher mod is active.

#include "game_mp/g_zmsaver_sp.h"
#include "zmsaver_thumbnail.h"
#include "zmsaver_ui.h"

#include <nx/nx_mod_hooks.h>
#include <nx/nx_mod_interop.h>

#include <bgame/bg_weapons_def.h>
#include <cgame/cg_weapons.h>
#include <cgame_mp/cg_local_mp.h>
#include <cgame_mp/cg_main_mp.h>
#include <cgame_mp/cg_servercmds_mp.h>
#include <client_mp/client_mp.h>
#include <client_mp/cl_cgame_mp.h>
#include <client_mp/cl_input_mp.h>
#include <clientscript/cscr_stringlist.h>
#include <clientscript/cscr_vm.h>
#include <stringed/stringed_hooks.h>
#include <gfx_d3d/r_gfx.h>
#include <gfx_d3d/r_rendercmds.h>
#include <gfx_d3d/rb_backend.h>
#include <qcommon/cmd.h>
#include <qcommon/common.h>
#include <ui/ui_shared.h>
#include <universal/com_memory.h>
#include <universal/dvar.h>
#include <universal/q_shared.h>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace {

static char *zmsAdjustScriptSource(int instInt, const char *filename, char *source, int *length)
{
    const auto inst = static_cast<scriptInstance_t>(instInt);
    const bool melee = !I_stricmp(filename, "animscripts/zombie_melee.gsc");
    const bool pain = !I_stricmp(filename, "animscripts/zombie_pain.gsc");
    const bool theaterTp = !I_stricmp(filename, "maps/zombie_theater_teleporter.gsc");
    const bool thiefAi = !I_stricmp(filename, "maps/_zombiemode_ai_thief.gsc");
    if (inst != SCRIPTINSTANCE_SERVER || !zombiemode || !zombiemode->current.enabled
        || (!((melee || pain) && G_ZMSaverNeedsActorActionScripts_SP())
            && !(theaterTp && G_ZMSaverNeedsKinoTeleportScript_SP())
            && !(thiefAi && G_ZMSaverNeedsFiveThiefScript_SP())))
        return source;

    std::string adjusted(source, *length);
    if (thiefAi)
    {
        constexpr std::string_view portalInit = "portal_count = level.max_thief_portals - 1;\n\tportal_current = 0;";
        constexpr std::string_view portalInitCr = "portal_count = level.max_thief_portals - 1;\r\n\tportal_current = 0;";
        constexpr std::string_view lightOn = "thief_light( 4, 1 );";
        auto initPos = adjusted.find(portalInit);
        auto initLen = portalInit.size();
        if (initPos == adjusted.npos)
        {
            initPos = adjusted.find(portalInitCr);
            initLen = portalInitCr.size();
        }
        const auto lightPos = adjusted.find(lightOn);
        if (initPos == adjusted.npos || lightPos == adjusted.npos || initPos + initLen > lightPos)
            return source;
        adjusted.replace(lightPos, lightOn.size(), "thief_light( portal_count, 1 );");
        adjusted.replace(initPos, initLen,
            "portal_count = level.max_thief_portals - 1;\n\tportal_current = 0;\n\t"
            "if ( IsDefined( self._zms_thief_portal_count ) )\n\t{\n\t\t"
            "portal_count = self._zms_thief_portal_count;\n\t\t"
            "portal_current = (level.max_thief_portals - 1) - portal_count;\n\t}");
    }
    else if (theaterTp)
    {
        constexpr std::string_view roll = "if ( randomint( 100 ) > 24 && !IsDefined( level.eeroomsinuse ) )";
        constexpr std::string_view drop = "if( RandomInt( 100 ) > 65  )";
        const auto rollPos = adjusted.find(roll);
        const auto dropPos = adjusted.find(drop);
        if (rollPos == adjusted.npos || dropPos == adjusted.npos || rollPos + roll.size() > dropPos)
            return source;
        adjusted.replace(dropPos, drop.size(), "if ( !IsDefined( level._zms_ee_room ) && RandomInt( 100 ) > 65 )");
        adjusted.replace(rollPos, roll.size(),
            "if ( ( ( IsDefined( level._zms_ee_room ) && level._zms_ee_room ) || ( !IsDefined( level._zms_ee_room ) && randomint( 100 ) > 24 ) ) && !IsDefined( level.eeroomsinuse ) )");
    }
    else if (melee)
    {
        constexpr std::string_view signature = "MeleeCombat()";
        constexpr std::string_view setup = "assert( CanMeleeAnyRange() );";
        constexpr std::string_view timer = "resetGiveUpTime();";
        constexpr std::string_view clip = R"(self SetFlaggedAnimKnobAllRestart("meleeanim", zombie_attack, %body, 1, .2, 1);)";
        const auto function = adjusted.find(signature);
        const auto startup = adjusted.find(setup);
        const auto deadline = adjusted.find(timer);
        const auto animation = adjusted.find(clip);
        if (!(function < startup && startup < deadline && deadline < animation && animation != adjusted.npos)
            || adjusted.find(clip, animation + clip.size()) != adjusted.npos)
            return source;
        const auto loop = adjusted.find('{', adjusted.find("for ( ;; )", deadline + timer.size()));
        if (!(deadline < loop && loop < animation))
            return source;

        adjusted.insert(animation + clip.size(), "\n\t\t}\n");
        adjusted.insert(loop + 1, R"(
        if (IsDefined(zmsClip))
        {
            self thread EyesAtEnemy();
            self SetFlaggedAnimKnobAllRestart("meleeanim", zmsClip, %body, 1, 0, 1);
            zmsClip = undefined;
        }
        else
        {
)");
        adjusted.insert(deadline + timer.size(), R"(
    }
    else
    {
        realMelee = zmsClaim;
        if (realMelee)
            animscripts\zombie_utility::IAmMeleeing(self.enemy);
        self AnimMode("zonly_physics");
    }
)");
        adjusted.insert(startup, "if (!IsDefined(zmsClip))\n\t{\n\t");
        adjusted.replace(function, signature.size(), "MeleeCombat(zmsClip, zmsClaim)");
        adjusted.insert(adjusted.find_last_not_of('\0') + 1, "\n\nzmsaver_melee_patch_present()\n{\n}\n");
    }
    else
    {
        if (adjusted.find("playPainAnim( painAnim )") == adjusted.npos)
            return source;
        adjusted.insert(adjusted.find_last_not_of('\0') + 1, R"(

zmsaver_resume_pain(zmsClip, zmsRate, zmsPainTime, zmsFollowupClip)
{
    self endon("killanimscript");
    self.a.script = "zombie_pain";
    self.a.special = "none";
    self.a.painTime = zmsPainTime;
    self AnimMode("gravity");
    self SetFlaggedAnimKnobAllRestart("painanim", zmsClip, %body, 1, 0, zmsRate);
    self animscripts\zombie_shared::DoNoteTracks("painanim");
    if (!IsDefined(zmsFollowupClip) || !IsDefined(self) || !IsAlive(self) || !self.has_legs
        || (IsDefined(self.marked_for_death) && self.marked_for_death))
        return;
    if (zmsFollowupClip == %ai_zombie_thundergun_getup_quick_a && (self.a.gib_ref == "left_arm" || self.a.gib_ref == "right_arm"))
        return;
    self SetFlaggedAnimKnobAllRestart("painanim", zmsFollowupClip, %body, 1, .2, self.animPlayBackRate);
    self animscripts\zombie_shared::DoNoteTracks("painanim");
}
)");
    }
    *length = static_cast<int>(adjusted.size());
    auto *result = static_cast<char *>(Hunk_AllocateTempMemoryHigh(*length + 1, "ZMSaverActorActionScript"));
    std::memcpy(result, adjusted.data(), *length);
    result[*length] = 0;
    return result;
}

static void zmsOnServerCommand(int localClientNum, const char *cmd)
{
    if (!cmd)
        return;
    if (!std::strcmp(cmd, "zmsaver_alternate"))
    {
        if (!localClientNum && Dvar_GetBool("zmsaver_enabled") && !Dvar_GetBool("onlinegame")
            && !Dvar_GetBool("systemlink") && Cmd_Argc() == 3)
        {
            auto *game = CG_GetLocalClientGlobals(localClientNum);
            const auto *snap = game->nextSnap;
            const auto matches = [](const char *text, unsigned expected) {
                unsigned parsed = 0;
                const auto *end = text + std::strlen(text);
                const auto result = std::from_chars(text, end, parsed);
                return result.ec == std::errc{} && result.ptr == end && parsed == expected;
            };
            if (snap)
            {
                const auto &state = snap->ps;
                const unsigned alternate = state.weapon;
                const unsigned primary = state.lastWeaponAltModeSwitch;
                const auto count = static_cast<unsigned>(BG_GetNumWeapons());
                if (alternate && primary && alternate < count && primary < count
                    && matches(Cmd_Argv(1), alternate) && matches(Cmd_Argv(2), primary)
                    && BG_GetWeaponDef(alternate)->inventoryType == WEAPINVENTORY_ALTMODE
                    && BG_GetWeaponDef(primary)->inventoryType == WEAPINVENTORY_PRIMARY
                    && BG_GetWeaponVariantDef(primary)->altWeaponIndex == alternate
                    && BG_PlayerHasWeapon(&state, alternate) && BG_PlayerHasWeapon(&state, primary))
                    CG_SetLastWeaponForAlt(game, &state, alternate, primary);
            }
        }
        return;
    }
    if (!std::strcmp(cmd, "zmsaver_weapon_phase"))
    {
        if (!localClientNum && Dvar_GetBool("zmsaver_enabled") && !Dvar_GetBool("onlinegame")
            && !Dvar_GetBool("systemlink") && Cmd_Argc() == 5)
        {
            const auto parse = [](const char *text, int &out) {
                const auto *end = text + std::strlen(text);
                const auto result = std::from_chars(text, end, out);
                return result.ec == std::errc{} && result.ptr == end;
            };
            int weapon, rightAnim, rightState, leftAnim;
            if (parse(Cmd_Argv(1), weapon) && parse(Cmd_Argv(2), rightAnim)
                && parse(Cmd_Argv(3), rightState) && parse(Cmd_Argv(4), leftAnim))
                CG_QueueZMSaverWeaponPhaseView_SP(weapon, rightAnim, rightState, leftAnim);
        }
        return;
    }
    if (!std::strcmp(cmd, "zmsaver_stance"))
    {
        if (!localClientNum && Dvar_GetBool("zmsaver_enabled") && !Dvar_GetBool("onlinegame")
            && !Dvar_GetBool("systemlink") && Cmd_Argc() == 2)
        {
            const char *stance = Cmd_Argv(1);
            if (!std::strcmp(stance, "0"))
                CL_SetStance(localClientNum, CL_STANCE_STAND);
            else if (!std::strcmp(stance, "1"))
                CL_SetStance(localClientNum, CL_STANCE_PRONE);
            else if (!std::strcmp(stance, "2"))
                CL_SetStance(localClientNum, CL_STANCE_CROUCH);
        }
        return;
    }
}

static bool zmsHideFlytrapFloater(const centity_s *entity, bool clientOnly)
{
    if (!entity || !entity->nextState.targetname || !G_ZMSaverHidesFlytrapFloaters_SP())
        return false;
    constexpr char name[] = "ee_floaty_stuff";
    const unsigned target = clientOnly ? SL_FindString(name, SCRIPTINSTANCE_CLIENT)
        : static_cast<unsigned>(Scr_GetHashCode(SCRIPTINSTANCE_CLIENT, name, sizeof(name) - 1));
    if (entity->nextState.targetname != static_cast<unsigned short>(target))
        return false;
    CG_ZMSaverObserveHiddenFlytrapFloater_SP();
    return true;
}

static void zmsOnDrawHud(int localClientNum)
{
    if (localClientNum != 0)
        return;
    if (G_ZMSaverRestoringScreen_SP())
    {
        int width = 0, height = 0;
        float aspect = 0.0f;
        CL_GetScreenDimensions(&width, &height, &aspect);
        constexpr float black[]{0.0f, 0.0f, 0.0f, 1.0f};
        if (cls.whiteMaterial)
            CL_DrawStretchPicPhysical(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height),
                0.0f, 0.0f, 0.0f, 0.0f, black, cls.whiteMaterial);
        const auto *placement = &scrPlaceView[localClientNum];
        constexpr float yellow[]{1.0f, 1.0f, 0.0f, 1.0f};
        constexpr float scale = 1.5f * 0.25f;
        if (auto *font = UI_GetFontHandle(placement, 6, scale))
        {
            const char *label = "Restoring Match";
            const auto textWidth = UI_TextWidth(label, 0, font, scale);
            const auto textHeight = UI_TextHeight(font, scale);
            UI_DrawText(placement, const_cast<char *>(label), 0x7fffffff, font,
                -textWidth * 0.5f, textHeight * 0.5f, 2, 2, scale, yellow, 0);
        }
        return;
    }
    int remaining = 0;
    float alpha = 0.0f;
    if (G_ZMSaverCountdownState_SP(remaining, alpha))
    {
        const auto *placement = &scrPlaceView[localClientNum];
        const int seconds = remaining > 0 ? (remaining + 999) / 1000 : 0;
        const int frame = remaining > 0 ? (seconds * 1000 - remaining) / 50 : 0;
        const float pulse = remaining > 0
            ? (frame < 3 ? (frame + 1) / 3.0f : std::max(0.0f, 1.0f - (frame - 2) / 5.0f))
            : 0.0f;
        const float labelColor[]{1.0f, 1.0f, 1.0f, alpha};
        const float yellow[]{1.0f, 1.0f, 0.0f, alpha};
        const auto draw = [&](const char *label, float y, float scale, const float *color) {
            if (auto *font = UI_GetFontHandle(placement, 6, scale))
            {
                const auto width = UI_TextWidth(label, 0, font, scale);
                const auto height = UI_TextHeight(font, scale);
                UI_DrawText(placement, const_cast<char *>(label), 0x7fffffff, font, -width * .5f,
                    y + height * .5f, 2, 2, scale, color, 0);
            }
        };
        char digit[16];
        std::snprintf(digit, sizeof(digit), "%d", seconds);
        const char *heading = SEH_StringEd_GetString(const_cast<char *>("MP_MATCH_STARTING_IN"));
        draw(heading ? heading : "Match Starting in:", -40.0f, 1.5f * .25f, labelColor);
        draw(digit, 0, 2.2f * .25f * (1.0f + pulse), yellow);
        return;
    }
    unsigned autoSaveElapsed = 0;
    if (G_ZMSaverAutoSaveIndicator_SP(autoSaveElapsed))
    {
        const auto *placement = &scrPlaceView[localClientNum];
        constexpr float yellow[]{1.0f, 1.0f, 0.0f, 1.0f};
        constexpr float scale = 0.24f;
        if (auto *font = UI_GetFontHandle(placement, 0, scale))
        {
            constexpr const char *kFrames[]{"AutoSaving.", "AutoSaving..", "AutoSaving...", "AutoSaving.."};
            const char *text = kFrames[(autoSaveElapsed / 250u) % 4u];
            const auto maxWidth = UI_TextWidth("AutoSaving...", 0, font, scale);
            const auto height = UI_TextHeight(font, scale);
            UI_DrawText(placement, const_cast<char *>(text), 0x7fffffff, font,
                -static_cast<float>(maxWidth) - 8.0f, static_cast<float>(height) + 6.0f,
                3, 1, scale, yellow, 3);
        }
    }
    std::string message = G_ZMSaverRestoreNotice_SP(true);
    if (!message.empty())
    {
        const auto *placement = &scrPlaceView[localClientNum];
        constexpr float scale = .38f;
        if (auto *font = UI_GetFontHandle(placement, 0, scale))
        {
            const auto width = UI_TextWidth(message.c_str(), 0, font, scale);
            UI_DrawText(placement, message.data(), 0x7fffffff, font, 320.0f - width * .5f, 220.0f, 1, 1,
                scale, colorWhite, 3);
        }
    }
}

static bool zmsObservePlaySound(const gentity_s *entity, unsigned alias, unsigned event)
{
    return entity ? G_ZMSaverObservePlaySound_SP(*entity, alias, event) : false;
}

static int zmsNachtBarrelHazardDuration(int durationMs, const float *origin3)
{
    if (!origin3)
        return durationMs;
    const float o[3] = {origin3[0], origin3[1], origin3[2]};
    return G_ZMSaverNachtBarrelHazardDuration_SP(durationMs, o);
}

static void zmsActorAllocated(gentity_s *actor, const gentity_s *spawner)
{
    if (actor && spawner)
        G_ZMSaverActorAllocated_SP(*actor, *spawner);
}

static bool zmsHoldsActor(const gentity_s *actor)
{
    return actor ? G_ZMSaverHoldsActor_SP(*actor) : false;
}

static bool zmsStartingActorPain(gentity_s *actor)
{
    return actor ? G_ZMSaverStartingActorPain_SP(*actor) : false;
}

static void zmsOnActorGait(gentity_s *actor, XAnimTree_s *tree, unsigned index, unsigned notifyName)
{
    if (actor)
        G_ZMSaverOnActorGait_SP(*actor, tree, index, notifyName);
}

static bool zmsCountdownState(int *remainingMs, float *alpha)
{
    int rem = 0;
    float a = 0.0f;
    if (!G_ZMSaverCountdownState_SP(rem, a))
        return false;
    if (remainingMs) *remainingMs = rem;
    if (alpha) *alpha = a;
    return true;
}

static bool zmsAutoSaveIndicator(unsigned *elapsedMs)
{
    unsigned elapsed = 0;
    if (!G_ZMSaverAutoSaveIndicator_SP(elapsed))
        return false;
    if (elapsedMs) *elapsedMs = elapsed;
    return true;
}

static bool zmsGetRestoreNotice(bool banner, char *out, size_t outSize)
{
    std::string msg = G_ZMSaverRestoreNotice_SP(banner);
    if (msg.empty())
        return false;
    if (out && outSize > 0)
        std::snprintf(out, outSize, "%s", msg.c_str());
    return true;
}

static bool zmsIsThumbnailImage(const GfxImage *img)
{
    return img && img == R_ZMSaverThumbnailImage();
}

static void zmsCaptureThumbnail(void *sceneSurface, const void *viewport)
{
    if (sceneSurface && viewport)
        RB_CaptureZMSaverThumbnail(static_cast<IDirect3DSurface9 *>(sceneSurface),
                                   *static_cast<const GfxViewport *>(viewport));
}

static bool zmsAcceptFastIntro()
{
    return Dvar_GetBool("zmsaver_accept_fast");
}

} // namespace

extern "C" bool T5NxMod_Register(T5NxModHost *host)
{
    if (!host || host->abiVersion != T5_NX_MOD_ABI_VERSION)
        return false;
    if (host->targetMode != T5_NX_TARGET_SP)
        return false;

    T5NxZMSaverHooks &z = host->zms;
    z.registered                  = true;
    z.onRegister                  = &G_ZMSaverRegister_SP;
    z.onInitGame                  = &G_ZMSaverInit_SP;
    z.onShutdown                  = &G_ZMSaverShutdown_SP;
    z.onFrame                     = &G_ZMSaverFrame_SP;
    z.onAcceptanceStartup         = &G_ZMSaverAcceptanceStartup_SP;
    z.onBeforeHostQuit            = &G_ZMSaverBeforeHostQuit_SP;

    z.cacheScriptFields           = &G_ZMSaverCacheScriptFields_SP;
    z.cacheRadioFields            = &CG_ZMSaverCacheRadioFields_SP;
    z.tickRadio                   = &CG_ZMSaverTickRadio_SP;
    z.updateSumpfPeter            = &CG_ZMSaverUpdateSumpfPeter_SP;
    z.adjustScriptSource          = &zmsAdjustScriptSource;
    z.onServerCommand             = &zmsOnServerCommand;
    z.observeClientScriptWait     = &CG_ZMSaverObserveScriptWait_SP;
    z.adjustServerScriptWait      = &G_ZMSaverAdjustScriptWait_SP;
    z.observeServerScriptWait     = &G_ZMSaverObserveScriptWait_SP;
    z.notifyRoundStart            = &G_ZMSaverNotifyRoundStart_SP;
    z.notifyRoundEnd              = &G_ZMSaverNotifyRoundEnd_SP;
    z.notifyBeforeFirstWave       = &G_ZMSaverNotifyBeforeFirstWave_SP;
    z.notifyWorldChanged          = &G_ZMSaverNotifyWorldChanged_SP;
    z.observeNotify               = &G_ZMSaverObserveNotify_SP;
    z.observePlaySound            = &zmsObservePlaySound;
    z.waterfallHoldsTrigger       = &G_ZMSaverWaterfallHoldsTrigger_SP;
    z.holdSpawnSignal             = &G_ZMSaverHoldSpawnSignal_SP;
    z.skipRoundOpeningThread      = &G_ZMSaverSkipRoundOpeningThread_SP;
    z.needsActorActionScripts     = &G_ZMSaverNeedsActorActionScripts_SP;
    z.needsKinoTeleportScript     = &G_ZMSaverNeedsKinoTeleportScript_SP;
    z.needsFiveThiefScript        = &G_ZMSaverNeedsFiveThiefScript_SP;

    z.suppressClientFlag          = &G_ZMSaverSuppressClientFlag_SP;
    z.observeFadingBlur           = &G_ZMSaverObserveFadingBlur_SP;
    z.nachtBarrelHazardDuration   = &zmsNachtBarrelHazardDuration;
    z.suppressPlayerDamage        = &G_ZMSaverSuppressPlayerDamage_SP;
    z.holdsPlayerControls         = &G_ZMSaverHoldsPlayerControls_SP;
    z.hidesFlytrapFloaters        = &G_ZMSaverHidesFlytrapFloaters_SP;
    z.observeHiddenFlytrapFloater = &CG_ZMSaverObserveHiddenFlytrapFloater_SP;
    z.hideFlytrapFloater          = &zmsHideFlytrapFloater;
    z.actorAllocated              = &zmsActorAllocated;
    z.holdsActor                  = &zmsHoldsActor;
    z.freezesClientEntity         = &G_ZMSaverFreezesClientEntity_SP;
    z.ensureClientActorPosed      = &G_ZMSaverEnsureClientActorPosed_SP;
    z.startingActorPain           = &zmsStartingActorPain;
    z.onActorGait                 = &zmsOnActorGait;

    z.isRestoringScreen           = &G_ZMSaverRestoringScreen_SP;
    z.isAudioMuted                = &G_ZMSaverAudioMuted_SP;
    z.countdownState              = &zmsCountdownState;
    z.autoSaveIndicator           = &zmsAutoSaveIndicator;
    z.getRestoreNotice            = &zmsGetRestoreNotice;
    z.onDrawHud                   = &zmsOnDrawHud;
    z.thumbnailPending            = &R_ZMSaverThumbnailPending;
    z.auditShotPending            = &R_ZMSaverAuditShotPending;
    z.isThumbnailImage            = &zmsIsThumbnailImage;
    z.onReleaseGraphics           = &R_ReleaseZMSaverThumbnailImage;
    z.captureThumbnail            = &zmsCaptureThumbnail;
    z.captureAuditShot            = &RB_CaptureZMSaverAuditShot;
    z.acceptFastIntro             = &zmsAcceptFastIntro;

    z.uiIsHiddenHighlight         = &ZMSaverUi_IsHiddenHighlight;
    z.uiIsCustomSettingsPage      = &ZMSaverUi_IsCustomSettingsPage;
    z.uiIsCustomSettingsRow       = &ZMSaverUi_IsCustomSettingsRow;
    z.uiIsSyntheticCategory       = &ZMSaverUi_IsSyntheticCategory;
    z.uiPrepareSettingsMenu       = &ZMSaverUi_PrepareSettingsMenu;
    z.uiPreparePauseMenu          = &ZMSaverUi_PreparePauseMenu;
    z.uiHandleKey                 = &ZMSaverUi_HandleKey;
    z.uiRunEventScript            = &ZMSaverUi_RunEventScript;
    z.uiBeforeMenuPaint           = &ZMSaverUi_BeforeMenuPaint;
    z.uiAfterMenuPaint            = &ZMSaverUi_AfterMenuPaint;
    z.uiPaintItemBg               = &ZMSaverUi_PaintItemBg;
    z.uiStyleItemText             = &ZMSaverUi_StyleItemText;
    z.uiTick                      = &ZMSaverUi_Tick;

    std::printf("[zmsaver-subsdk] Registered ZMSaver hooks (SP, per-account saves + mod interop)\n");
    return true;
}
