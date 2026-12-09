#include "zmsaver_capture.h"

#include "checkpoint_archive.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <mutex>
#include <sstream>
#include <system_error>
#include <type_traits>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace zmsaver {
namespace fs = std::filesystem;
namespace {
constexpr std::string_view legacyMagic = "ZMSAVER-NX-CAPTURE 1\n";
constexpr std::string_view directorMagic = "ZMSAVER-NX-CAPTURE 2\n";
constexpr std::string_view blockerMagic = "ZMSAVER-NX-CAPTURE 3\n";
constexpr std::string_view runtimeMagic = "ZMSAVER-NX-CAPTURE 4\n";
constexpr std::string_view worldMagic = "ZMSAVER-NX-CAPTURE 5\n";
constexpr std::string_view boxMagic = "ZMSAVER-NX-CAPTURE 6\n";
constexpr std::string_view actorMagic = "ZMSAVER-NX-CAPTURE 7\n";
constexpr std::string_view playerMagic = "ZMSAVER-NX-CAPTURE 8\n";
constexpr std::string_view worldProviderMagic = "ZMSAVER-NX-CAPTURE 9\n";
constexpr std::string_view extendedMagic = "ZMSAVER-NX-CAPTURE 10\n";
constexpr std::string_view mechanicsMagic = "ZMSAVER-NX-CAPTURE 11\n";
constexpr std::string_view teleporterTimerMagic = "ZMSAVER-NX-CAPTURE 12\n";
constexpr std::string_view mapProgressionMagic = "ZMSAVER-NX-CAPTURE 13\n";
constexpr std::string_view worldTransitionsMagic = "ZMSAVER-NX-CAPTURE 14\n";
constexpr std::string_view interactablesMagic = "ZMSAVER-NX-CAPTURE 15\n";
constexpr std::string_view magic = "ZMSAVER-NX-CAPTURE 16\n";
constexpr std::size_t maxBytes = 256 * 1024;
constexpr std::size_t maxProviderBytes = 32 * 1024;
constexpr std::size_t maxActorProviderBytes = 192 * 1024;
constexpr unsigned maximumZones = 128;
constexpr std::array specialWaveKeys{"next_dogs", "next_crawlers", "next_monkeys", "next_thief"};
constexpr std::array powerupTimerKeys{"double_points_clock", "insta_kill_clock"};
std::mutex writeMutex;

bool Fail(std::string &error, const char *reason)
{
    error = reason;
    return false;
}

bool SafeName(std::string_view name, bool optional = false)
{
    return (optional || !name.empty()) && name.size() <= 120
        && name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_+-./") == name.npos;
}

bool Finite(const Vector &vector)
{
    return std::ranges::all_of(vector, [](float value) {
        return std::isfinite(value) && std::abs(value) <= 1.0e7f;
    });
}

bool InFactoryBlackBox(const Capture &capture)
{
    return capture.map == "zombie_cod5_factory" && capture.world && capture.world->mapMechanics
        && capture.world->mapMechanics->factoryPads && capture.world->mapMechanics->factoryPads->teleport
        && capture.world->mapMechanics->factoryPads->teleport->phase == FactoryTeleportPhase::BlackBox;
}

bool InKinoBlackBox(const Capture &capture)
{
    if (capture.map != "zombie_theater" || !capture.world || !capture.world->mapMechanics
        || !capture.world->mapMechanics->kinoTeleport)
        return false;
    const auto phase = capture.world->mapMechanics->kinoTeleport->phase;
    return phase == KinoTeleportPhase::BlackBoxToProj || phase == KinoTeleportPhase::BlackBoxToEeRoom
        || phase == KinoTeleportPhase::BlackBoxToTheater;
}

bool InKinoEeRoom(const Capture &capture)
{
    return capture.map == "zombie_theater" && capture.world && capture.world->mapMechanics
        && capture.world->mapMechanics->kinoTeleport
        && capture.world->mapMechanics->kinoTeleport->phase == KinoTeleportPhase::EeRoom;
}

bool InTeleportBlackBox(const Capture &capture)
{
    return InFactoryBlackBox(capture) || InKinoBlackBox(capture);
}

bool InHolsteredTeleport(const Capture &capture)
{
    return InTeleportBlackBox(capture) || InKinoEeRoom(capture);
}

bool InSumpfZiplineRide(const Capture &capture)
{
    return capture.map == "zombie_cod5_sumpf" && capture.world && capture.world->mapMechanics
        && capture.world->mapMechanics->sumpfZiplineRide
        && capture.world->mapMechanics->sumpfZiplineRide->riding;
}

bool InAscensionLanderRide(const Capture &capture)
{
    return capture.map == "zombie_cosmodrome" && capture.world && capture.world->mapMechanics
        && capture.world->mapMechanics->ascensionLanderTransit
        && capture.world->mapMechanics->ascensionLanderTransit->playerRiding;
}

bool InCoastZiplineRide(const Capture &capture)
{
    return capture.map == "zombie_coast" && capture.world && capture.world->mapMechanics
        && capture.world->mapMechanics->coastZiplineRide
        && capture.world->mapMechanics->coastZiplineRide->phase == CoastZiplinePhase::Riding;
}

bool InCoastFlingerRide(const Capture &capture)
{
    return capture.map == "zombie_coast" && capture.world && capture.world->mapMechanics
        && capture.world->mapMechanics->coastFlingerActive
        && capture.world->mapMechanics->coastFlingerActive->playerFlung;
}

bool InCoastLinkedRide(const Capture &capture)
{
    return InCoastZiplineRide(capture) || InCoastFlingerRide(capture);
}

bool InShangLinkedRide(const Capture &capture)
{
    if (capture.map != "zombie_temple" || !capture.world || !capture.world->mapMechanics)
        return false;
    const auto &mech = *capture.world->mapMechanics;
    return (mech.shangMinecart && mech.shangMinecart->playerRiding)
        || (mech.shangWaterAndTraps
            && (mech.shangWaterAndTraps->playerOnSlide
                || std::ranges::any_of(mech.shangWaterAndTraps->geysers,
                    [](const ShangGeyserState &g) { return g.playerRiding; })));
}

bool HasCoastLiveMechanics(const MapMechanics &mechanics)
{
    return mechanics.coastZiplineRide || mechanics.coastFlingerActive || mechanics.coastPapLive
        || mechanics.coastEnvironment || mechanics.coastDirector || mechanics.coastEgg;
}

bool HasShangLiveMechanics(const MapMechanics &mechanics)
{
    return mechanics.shangPerkLayout || mechanics.shangPowerCircuit || mechanics.shangPapLive
        || mechanics.shangMinecart || mechanics.shangWaterAndTraps || mechanics.shangEncounters;
}

bool IsCoastDirectorActor(const Actor &actor)
{
    return actor.className == "actor_zombie_director_romero";
}

bool IsShangSpecialActor(const Actor &actor)
{
    return IsShangSpecialActorClass(actor.className);
}

bool IsMoonAstronautActor(const Actor &actor)
{
    return IsMoonAstronautClass(actor.className);
}

bool IsSumpfOneShotRadioAlias(std::string_view alias)
{
    return alias == "battle_message" || alias == "whisper_message";
}

bool ValidSumpfFogParams(const SumpfVolFogParams &fog)
{
    auto finiteScalar = [](float value) {
        return std::isfinite(value) && std::abs(value) <= 1.0e6f;
    };
    return finiteScalar(fog.fogStart) && fog.fogStart >= 0.0f
        && finiteScalar(fog.density) && fog.density > 0.0f
        && finiteScalar(fog.heightDensity) && fog.heightDensity >= 0.0f
        && finiteScalar(fog.baseHeight)
        && std::ranges::all_of(fog.color, finiteScalar)
        && std::ranges::all_of(fog.sunFogColor, finiteScalar)
        && Finite(fog.sunFogDir)
        && finiteScalar(fog.sunFogStartAng) && finiteScalar(fog.sunFogEndAng);
}

bool IsFactoryFlytrapAudioAlias(std::string_view alias)
{
    constexpr std::string_view aliases[]{
        "sam_fly_laugh", "sam_fly_act_0", "sam_fly_act_1",
        "sam_fly_first", "sam_fly_second", "sam_fly_last",
    };
    return std::ranges::find(aliases, alias) != std::end(aliases);
}

bool IsValidWaveTransition(const WaveTransition &t, int round)
{
    if (t.phase != WaveTransitionPhase::ChalkRoundOver && t.phase != WaveTransitionPhase::ChalkOneUp)
        return false;
    const int expectedTarget = t.phase == WaveTransitionPhase::ChalkRoundOver ? (round + 1) : round;
    return t.remainingTicks >= 1 && t.remainingTicks <= 400 && t.chalkStep <= 64 && t.targetRound == expectedTarget;
}

bool IsValidSpecialRound(const SpecialRoundState &s, std::string_view map)
{
    if (s.kind == SpecialRoundKind::None || s.kind > SpecialRoundKind::Monkey
        || s.phase < SpecialRoundPhase::IntroWait || s.phase > SpecialRoundPhase::Aftermath
        || s.waitTicks > 600 || s.maxSpawns > 256 || s.spawnedCount > s.maxSpawns
        || s.roundCount < 0 || s.enemyHealth < 0 || !SafeName(s.quadRoundName, true))
        return false;
    switch (s.kind)
    {
    case SpecialRoundKind::Dog:
        return map == "zombie_theater" || map == "zombie_cod5_factory" || map == "zombie_cod5_sumpf";
    case SpecialRoundKind::Thief:
        return map == "zombie_pentagon";
    case SpecialRoundKind::Quad:
        return map == "zombie_theater" || map == "zombie_pentagon" || map == "zombie_moon";
    case SpecialRoundKind::Monkey:
        return map == "zombie_cosmodrome";
    default:
        return false;
    }
}

bool IsValidActorDog(const ActorDog &dog)
{
    if (dog.spawnWaitTicks > 60)
        return false;
    return dog.visible || dog.spawnWaitTicks >= 1;
}

bool IsValidActorThief(const ActorThief &thief, std::string_view map)
{
    if (map != "zombie_pentagon")
        return false;
    const bool validState = thief.thiefState == "stalking" || thief.thiefState == "chasing"
        || thief.thiefState == "sprinting" || thief.thiefState == "stealing" || thief.thiefState == "exiting";
    const bool validSpeed = thief.thiefSpeed == "walk" || thief.thiefSpeed == "run"
        || thief.thiefSpeed == "run2" || thief.thiefSpeed == "sprint";
    if (!validState || !validSpeed || !SafeName(thief.stolenWeapon, true)
        || thief.pregameDamage < 0 || thief.endgameDamage < 0 || thief.speedDamage < 0
        || thief.chaseDamage < 0 || thief.freezegunDamage < 0
        || thief.exitPortalIndex > 4 || thief.portalLightMask > 0x1Fu
        || thief.chaseSpeedWaitTicks > 120 || thief.freezeCountdownTicks > 120)
        return false;
    if (thief.portalOverrideIndex)
        return *thief.portalOverrideIndex <= 16 && thief.portalOverrideTicks >= 1 && thief.portalOverrideTicks <= 80;
    return thief.portalOverrideTicks == 0;
}

bool IsValidBossController(const BossController &boss, std::string_view map)
{
    if (boss.kind == BossKind::None || boss.kind > BossKind::Astronaut || boss.phase > 10
        || boss.roundCount < 0 || boss.prevRound < 0 || boss.nextRound < 0
        || boss.activeCount < 0 || boss.zombiesBeforeSpawn < 0
        || boss.deathCount < 0 || boss.packsKilled < 0 || boss.waitTicks > 6000)
        return false;
    switch (boss.kind)
    {
    case BossKind::Thief: return map == "zombie_pentagon";
    case BossKind::Monkey: return map == "zombie_cosmodrome";
    case BossKind::Director: return map == "zombie_coast";
    case BossKind::Astronaut: return map == "zombie_moon";
    default: return false;
    }
}

bool HasFiveLiveMechanics(const MapMechanics &mechanics)
{
    const bool liveElev = mechanics.fiveElevators && std::ranges::any_of(mechanics.fiveElevators->states, [](const FiveElevatorState &s) {
        return s.phase != FiveElevatorPhase::Idle || s.cooldownTicks != 0;
    });
    const bool liveDefcon = mechanics.fiveDefcon && (mechanics.fiveDefcon->hideawayPhase != FiveHideawayPhase::OpenWait
        || mechanics.fiveDefcon->hideawayMoveMs != 0
        || mechanics.fiveDefcon->doorPhase != FivePackDoorPhase::Closed
        || mechanics.fiveDefcon->doorMoveMs != 0
        || mechanics.fiveDefcon->postResetTicks != 0
        || mechanics.fiveDefcon->roomOccupied
        || mechanics.fiveDefcon->packMachineInUse
        || mechanics.fiveDefcon->bonfireReset);
    const bool liveBatteries = mechanics.fiveBatteries && std::ranges::any_of(mechanics.fiveBatteries->covers, [](const FiveBatteryCover &c) {
        return c.phase != FiveCoverPhase::None;
    });
    return liveElev || liveDefcon || liveBatteries;
}

bool HasWorldV13Fields(const Capture &capture)
{
    return (capture.world && capture.world->bossController)
        || (capture.wave && (capture.wave->transition || capture.wave->specialRound));
}

bool HasWorldV14Fields(const Capture &capture)
{
    return capture.world && (!capture.world->liveOrdnance.empty()
        || capture.world->activePackAPunch.has_value()
        || !capture.world->activeBlockers.empty());
}

bool ValidInternal(const Capture &capture, const char **reason)
{
    auto fail = [&](const char *tag) {
        if (reason)
            *reason = tag;
        return false;
    };
    if (!IsMapSupported(capture.map) || !capture.mapIdentity || !capture.scriptIdentity
        || !capture.generation || capture.timestamp <= 0 || capture.round < 1
        || capture.serverTime < 0 || capture.health <= 0 || capture.maxHealth <= 0
        || capture.movementType < 0 || capture.movementType > 255
        || !Finite(capture.origin) || !Finite(capture.angles) || !Finite(capture.velocity)
        || !SafeName(capture.activeWeapon, true)
        || capture.weapons.size() > kMaximumWeapons || capture.actors.size() > kMaximumActors
        || (capture.remainingSpawns && *capture.remainingSpawns < 0))
        return fail("header");

    for (auto weapon = capture.weapons.begin(); weapon != capture.weapons.end(); ++weapon)
    {
        if (!SafeName(weapon->name) || weapon->clip < 0 || weapon->reserve < 0
            || weapon->alternateClip < 0 || weapon->alternateReserve < 0 || weapon->model > 15
            || weapon->camo > 63 || weapon->lens > 15 || weapon->reticle > 63 || weapon->reticleColor > 7)
            return fail("weapons");
        if (std::any_of(capture.weapons.begin(), weapon, [&](const Weapon &prior) { return prior.name == weapon->name; }))
            return fail("weapons_dup");
    }
    if (capture.player && ![&]() -> bool {
        const auto &p = *capture.player;
        if (p.moonEnvironment)
        {
            const auto &moon = *p.moonEnvironment;
            if (capture.map != "zombie_moon" || (!moon.onMoon && moon.lowGravity)
                || (moon.onMoon && !moon.powered && !moon.lowGravity)
                || (capture.wave && capture.wave->powered && moon.powered != (*capture.wave->powered != 0)))
                return false;
        }
        const auto held = [&](const std::string &name) {
            return name.empty() || std::ranges::find(capture.weapons, name, &Weapon::name) != capture.weapons.end();
        };
        if (!held(p.offhand) || !held(p.melee) || !held(p.stowed) || !held(p.alternatePrimary)
            || (!p.alternatePrimary.empty() && (capture.activeWeapon.empty() || p.alternatePrimary == capture.activeWeapon))
            || p.stance < 0 || p.stance > 2
            || p.kills < 0 || p.headshots < 0 || p.downs < 0 || p.revives < 0 || p.perks.size() > 15
            || (p.perksDrank && *p.perksDrank < 0))
            return false;
        for (auto perk = p.perks.begin(); perk != p.perks.end(); ++perk)
            if (!SafeName(*perk) || std::find(p.perks.begin(), perk, *perk) != perk)
                return false;
        const bool grounded = p.onStaticGround || p.moverGround.has_value();
        if (p.motion && (p.motionUnsettled || capture.movementType != 0
            || (!grounded && p.stance != 0) || !IsValidPlayerMotion(*p.motion, grounded)
            || (p.motion->waterLevel && ((capture.map != "zombie_cod5_sumpf"
                && !(capture.map == "zombie_coast" && capture.world && capture.world->mapMechanics
                    && capture.world->mapMechanics->coastEnvironment))
                || p.stance != 0 || p.moverGround || !p.weaponReady || p.sprintAction))
            || std::ranges::any_of(capture.velocity, [](float speed) { return std::abs(speed) > 2000.0f; })))
            return false;
        if (p.groundPose && ((!p.onStaticGround && !p.moverGround) || !Finite(p.groundPose->proneAngles)))
            return false;
        if (p.moverGround)
        {
            const auto &ground = *p.moverGround;
            const bool five = capture.map == "zombie_pentagon" && (ground.platform == "elevator1" || ground.platform == "elevator2");
            const bool ascension = capture.map == "zombie_cosmodrome" && ground.platform == "lander";
            const bool sumpf = capture.map == "zombie_cod5_sumpf" && ground.platform == "zipline"
                && capture.world && capture.world->mapMechanics && capture.world->mapMechanics->sumpfZiplineCooldown;
            if ((!five && !ascension && !sumpf) || p.onStaticGround || !p.groundPose || !SafeName(ground.contact)
                || !Finite(ground.origin) || !Finite(ground.angles))
                return false;
        }
        if (p.quickRevive && (p.quickRevive->purchases < 0 || p.quickRevive->purchases > 3 || p.quickRevive->lives < 0
            || p.quickRevive->lives > 1 || p.quickRevive->lives > p.quickRevive->purchases))
            return false;
        if (p.equipment)
        {
            const auto &equipment = *p.equipment;
            if (!SafeName(equipment.lethal, true) || !SafeName(equipment.tactical, true)
                || !SafeName(equipment.mine, true)
                || !held(equipment.muleKickThird) || !SafeName(equipment.muleKickLost, true))
                return false;
            for (const auto &slot : equipment.slots)
                if (slot.type > 3 || (slot.type == 1 ? !SafeName(slot.weapon, true) : !slot.weapon.empty()))
                    return false;
        }
        const auto validReload = [](const WeaponReload &reload) {
            return reload.phase <= ReloadPhase::QuickEmptyMagazine && reload.remainingMs
                && reload.remainingMs <= kMaximumReloadMs && reload.ammoDelayMs <= reload.remainingMs
                && (reload.phase != ReloadPhase::SegmentEnd || !reload.ammoDelayMs);
        };
        if (((p.reload || p.reloadLeft) && (p.weaponReady
                || std::ranges::find(capture.weapons, capture.activeWeapon, &Weapon::name) == capture.weapons.end()))
            || (p.reload && !validReload(*p.reload))
            || (p.reloadLeft && (!validReload(*p.reloadLeft) || p.reloadLeft->phase > ReloadPhase::EmptyMagazine
                || (p.reload && p.reload->phase > ReloadPhase::EmptyMagazine)))
            || p.quickReloadWeapons.size() > capture.weapons.size())
            return false;
        for (auto it = p.quickReloadWeapons.begin(); it != p.quickReloadWeapons.end(); ++it)
            if (!SafeName(*it) || std::ranges::find(capture.weapons, *it, &Weapon::name) == capture.weapons.end()
                || std::find(p.quickReloadWeapons.begin(), it, *it) != it)
                return false;
        const bool dualFire = p.dualFireRight || p.dualFireLeft;
        if (dualFire && (p.weaponReady || p.bolt || p.sprintAction || p.weaponRecovery || p.offhandAction || p.lastStand
                || capture.movementType != 0 || capture.activeWeapon.empty() || !held(capture.activeWeapon)
                || (p.dualFireRight && (p.reload || !IsValidHandFireClock(*p.dualFireRight)))
                || (p.dualFireLeft && (p.reloadLeft || !IsValidHandFireClock(*p.dualFireLeft)))
                || (p.aim && (p.aim->fraction || p.aim->requested || p.aim->exitDelayMs))))
            return false;
        if (p.offhandAction && (p.weaponReady || p.reload || p.reloadLeft || p.bolt || p.sprintAction || p.weaponRecovery || dualFire
                || !IsValidOffhandAction(*p.offhandAction) || !held(p.offhandAction->weapon)
                || (capture.movementType != 0 && !(capture.movementType == 6 && p.lastStand)
                    && !(capture.movementType == 1 && (InAscensionLanderRide(capture) || InCoastLinkedRide(capture) || InShangLinkedRide(capture))))))
            return false;
        if ((p.aim && (p.aimUnsettled || !IsValidWeaponAim(*p.aim)
                || (!p.weaponReady && !p.reload && !p.reloadLeft && !p.bolt && !p.sprintAction && !p.weaponRecovery && !dualFire && !p.offhandAction)
                || (p.reloadLeft && (p.aim->fraction || p.aim->requested))
                || !held(capture.activeWeapon) || capture.activeWeapon.empty()))
            || (p.sprintRecovery && (p.sprintUnsettled || !IsValidSprintRecovery(*p.sprintRecovery)))
            || (p.sprintRecovery && capture.movementType != 0
                && !(capture.movementType == 1 && (InTeleportBlackBox(capture) || InAscensionLanderRide(capture) || InCoastLinkedRide(capture) || InShangLinkedRide(capture))))
            || (p.aim && capture.movementType != 0 && !(capture.movementType == 6 && p.lastStand)
                && !(capture.movementType == 1 && (InAscensionLanderRide(capture) || InCoastLinkedRide(capture) || InShangLinkedRide(capture))))
            || (p.barrierReward && (*p.barrierReward <= 0 || *p.barrierReward > 1'000'000)))
            return false;
        if (((p.bolt || p.sprintAction || p.weaponRecovery) && (p.weaponReady || p.reload || p.reloadLeft
                || capture.activeWeapon.empty() || !held(capture.activeWeapon)))
            || (p.sprintAction && capture.movementType != 0)
            || ((p.bolt || p.weaponRecovery) && capture.movementType != 0
                && !(capture.movementType == 6 && p.lastStand)
                && !(capture.movementType == 1 && (InTeleportBlackBox(capture) || InAscensionLanderRide(capture) || InCoastLinkedRide(capture) || InShangLinkedRide(capture))))
            || (p.weaponRecovery && (p.bolt || p.sprintAction || !IsValidWeaponRecovery(*p.weaponRecovery)
                || (((p.weaponRecovery->phase >= WeaponRecoveryPhase::Raise && p.weaponRecovery->phase <= WeaponRecoveryPhase::EmptyRaise)
                        || p.weaponRecovery->phase == WeaponRecoveryPhase::AlternateRaise)
                    && std::ranges::find(p.previouslyRaisedWeapons, capture.activeWeapon) == p.previouslyRaisedWeapons.end())))
            || (p.bolt && (p.sprintAction || !IsValidBoltAction(*p.bolt)
                || !std::ranges::find(capture.weapons, capture.activeWeapon, &Weapon::name)->needsRechamber))
            || (p.sprintAction && (!IsValidSprintAction(*p.sprintAction) || p.sprintUnsettled
                || p.moverGround || p.stance != 0 || p.motionUnsettled
                || (!p.onStaticGround && !p.motion)
                || (p.sprintAction->active && p.sprintRecovery)
                || (p.onStaticGround && p.motion && (p.motion->jumpOriginZ || p.motion->movementTimeMs
                    || p.motion->jumpAgeMs != kJumpInputLockoutMs))))
            || p.recoilLockMs > kMaximumWeaponRecoilMs || p.previouslyRaisedWeapons.size() > capture.weapons.size()
            || !std::isfinite(p.weaponSpinLerp) || p.weaponSpinLerp < 0.0f || p.weaponSpinLerp > 1.0f
            || p.weaponHeats.size() > capture.weapons.size())
            return false;
        const bool needsMeleeCharge = p.weaponRecovery
            && (p.weaponRecovery->phase == WeaponRecoveryPhase::MeleeChargeWindup
                || p.weaponRecovery->phase == WeaponRecoveryPhase::MeleeChargeRecovery);
        if (needsMeleeCharge != p.meleeCharge.has_value())
            return false;
        if (p.meleeCharge && (!std::isfinite(p.meleeCharge->yaw) || std::abs(p.meleeCharge->yaw) > 360.0f
                || !p.meleeCharge->dist || p.meleeCharge->dist > 512u || p.meleeCharge->timeMs > kMaximumReloadMs))
            return false;
        for (auto it = p.weaponHeats.begin(); it != p.weaponHeats.end(); ++it)
            if (!SafeName(it->weapon) || !held(it->weapon) || !std::isfinite(it->heatPercent)
                || it->heatPercent < 0.0f || it->heatPercent > 100.0f || (it->heatPercent == 0.0f && !it->overheating)
                || std::find_if(p.weaponHeats.begin(), it, [&](const auto &other) { return other.weapon == it->weapon; }) != it)
                return false;
        if (p.mapItems)
        {
            const auto &items = *p.mapItems;
            if ((!items.bowieEquipped && !items.sickleEquipped && items.equipmentName.empty())
                || (items.bowieEquipped && !held("bowie_knife_zm"))
                || (items.sickleEquipped && !held("sickle_knife_zm"))
                || (items.equipmentName.empty() && (items.equipmentActive || items.equipmentGotInRound != 0))
                || (!items.equipmentName.empty()
                    && ((items.equipmentName != "equip_gasmask_zm" && items.equipmentName != "equip_hacker_zm")
                        || !held(items.equipmentName) || items.equipmentGotInRound < 0 || items.equipmentGotInRound > capture.round)))
                return false;
        }
        if (p.weaponRecovery)
        {
            const auto phase = p.weaponRecovery->phase;
            const bool lowering = phase >= WeaponRecoveryPhase::Lower && phase <= WeaponRecoveryPhase::AlternateLower;
            const auto &destination = p.weaponRecovery->switchWeapon;
            if (lowering ? (destination.empty() || !SafeName(destination) || destination == capture.activeWeapon || !held(destination))
                         : !destination.empty())
                return false;
        }
        for (auto it = p.previouslyRaisedWeapons.begin(); it != p.previouslyRaisedWeapons.end(); ++it)
            if (!SafeName(*it) || !held(*it) || std::find(p.previouslyRaisedWeapons.begin(), it, *it) != it)
                return false;
        if (p.recovery)
        {
            const auto &r = *p.recovery;
            const bool healthyOverlay = r.overlay && capture.health == capture.maxHealth;
            if (p.injuryUnsettled || capture.health <= 0 || capture.maxHealth < capture.health
                || (capture.maxHealth == capture.health && !healthyOverlay)
                || r.hurtAgeMs < (r.transition || r.pendingDamage ? 0 : 800) || r.hurtAgeMs > 60000
                || r.regenDelayMs <= 0 || r.regenDelayMs > 60000
                || (!r.pendingDamage && !healthyOverlay && (!r.transition || !r.transition->longDelayMs)
                    && r.hurtAgeMs >= r.regenDelayMs)
                || (!r.pendingDamage && r.oldRatio > static_cast<float>(capture.health) / capture.maxHealth)
                || (r.hurtAgain && !r.pendingDamage)
                || (r.pendingDamage && !r.hurtAgain && r.oldRatio <= static_cast<float>(capture.health) / capture.maxHealth)
                || !(r.oldRatio > 0 && r.oldRatio <= 1) || !(r.lastInvulRatio > 0 && r.lastInvulRatio <= 1))
                return false;
            if (r.transition)
            {
                const auto &injury = *r.transition;
                if (injury.invulnerabilityTicks > kMaximumInjuryInvulTicks || injury.blurRemainingMs > kMaximumInjuryBlurMs
                    || !std::isfinite(injury.blurRadius) || injury.blurRadius < 0 || injury.blurRadius > 3.6f
                    || (injury.blurRadius > 0) != (injury.blurRemainingMs > 0)
                    || injury.longDelayMs < 0 || injury.longDelayMs > 60000
                    || (!injury.longDelayMs && !healthyOverlay && (injury.entityVeryHurt || injury.justRed))
                    || (!injury.longDelayMs && !injury.invulnerabilityTicks && !injury.blurRemainingMs && !healthyOverlay))
                    return false;
            }
            if (r.overlay)
            {
                const auto &overlay = *r.overlay;
                if (!r.transition || (!r.transition->longDelayMs && !healthyOverlay) || overlay.pulse > HealthOverlayPulse::Settle
                    || overlay.step > 3 || (overlay.pulse == HealthOverlayPulse::Settle && overlay.step)
                    || !overlay.waitTicks || overlay.waitTicks > 10
                    || overlay.strongFadeRemainingMs < -60000
                    || overlay.strongFadeRemainingMs > (healthyOverlay ? 60000 : r.transition->longDelayMs)
                    || overlay.fromAlpha > 255 || overlay.targetAlpha > 255
                    || overlay.fadeDurationMs > 500 || overlay.fadeAgeMs > overlay.fadeDurationMs
                    || (overlay.pulse == HealthOverlayPulse::Settle && overlay.redFlag))
                    return false;
            }
        }
    if (p.weaponPowerup)
    {
        const auto &wp = *p.weaponPowerup;
        if (p.lastStand || capture.movementType != 0 || wp.kind > WeaponPowerupKind::Tesla
            || !SafeName(wp.previousWeapon) || wp.previousWeapon == capture.activeWeapon || !held(wp.previousWeapon))
            return false;
        const auto active = std::ranges::find(capture.weapons, capture.activeWeapon, &Weapon::name);
        if (wp.kind == WeaponPowerupKind::Minigun)
        {
            if (capture.activeWeapon != "minigun_zm" || active == capture.weapons.end()
                || wp.hudTime < 1 || wp.hudTime > 30 || !wp.waitTicks || wp.waitTicks > 20)
                return false;
        }
        else
        {
            if (capture.activeWeapon != "tesla_gun_zm" || active == capture.weapons.end()
                || (wp.hudTime != 1 && wp.hudTime != 6 && wp.hudTime != 11) || wp.waitTicks != 0
                || (active->clip + active->reserve) <= 0)
                return false;
        }
    }
    if (p.lastStand)
    {
        const auto &ls = *p.lastStand;
        if (p.weaponPowerup || capture.movementType != 6 || p.stance != 1
            || (!p.onStaticGround && !p.moverGround) || p.motion || p.motionUnsettled
            || p.sprintAction || p.sprintRecovery || p.sprintUnsettled
            || ls.bleedoutTime < 0 || ls.bleedoutTime > 60
            || !ls.bleedoutWaitTicks || ls.bleedoutWaitTicks > 20
            || (ls.waitingToRevive ? (!ls.reviveWaitTicks || ls.reviveWaitTicks > 200) : ls.reviveWaitTicks != 0)
            || ls.startOffsetMs < -120000 || ls.startOffsetMs > 1000
            || !SafeName(ls.lastActiveWeapon) || !SafeName(ls.lastStandPistol) || ls.lastStandPistol == "none"
            || !held(ls.lastStandPistol)
            || (ls.preMaxHealth && *ls.preMaxHealth <= 0) || ls.scoreLostWhenDowned < 0
            || (ls.savedLethalAmmo && (*ls.savedLethalAmmo < 0 || *ls.savedLethalAmmo > 1023 || !p.equipment || p.equipment->lethal.empty()))
            || (ls.savedTacticalAmmo && (*ls.savedTacticalAmmo < 0 || *ls.savedTacticalAmmo > 1023 || !p.equipment || p.equipment->tactical.empty()))
            || ls.storedWeapons.size() > kMaximumWeapons)
            return false;
        for (auto it = ls.storedWeapons.begin(); it != ls.storedWeapons.end(); ++it)
            if (!SafeName(it->weapon) || it->clip < 0 || it->leftClip < 0 || it->stock < 0
                || it->total < 0 || it->given < 0
                || std::find_if(ls.storedWeapons.begin(), it, [&](const auto &prior) {
                    return prior.weapon == it->weapon;
                }) != it)
                return false;
    }
    else if (capture.movementType == 6)
        return false;
    return true;
    }())
        return fail("player");
    if (capture.wave)
    {
        const auto &w = *capture.wave;
        if ((w.powered && *w.powered != 0 && *w.powered != 1)
            || (w.elapsedMs && *w.elapsedMs < 0) || (w.enemyHealth && *w.enemyHealth < 0)
            || (w.moveSpeed && (!std::isfinite(*w.moveSpeed) || *w.moveSpeed < 0 || *w.moveSpeed > 1.0e6f))
            || (w.spawnDelay && (!std::isfinite(*w.spawnDelay) || *w.spawnDelay <= 0 || *w.spawnDelay > 600.0f))
            || (w.nextSpawnTicks && (!w.active || !capture.remainingSpawns
                || !w.spawnDelay || !*w.nextSpawnTicks || *w.nextSpawnTicks > 12000)))
            return fail("wave_fields");
        if (w.previousSpawner && (!w.nextSpawnTicks || !SafeName(w.previousSpawner->name)
            || !SafeName(w.previousSpawner->target, true) || !Finite(w.previousSpawner->origin)))
            return fail("wave_prev_spawner");
        if (w.transition)
        {
            if (!IsValidWaveTransition(*w.transition, capture.round))
                return fail("wave_transition");
            if (w.transition->phase == WaveTransitionPhase::ChalkRoundOver
                && (w.active || capture.remainingSpawns.value_or(0) != 0 || !capture.actors.empty()))
                return fail("wave_transition_over");
        }
        if (w.specialRound && !IsValidSpecialRound(*w.specialRound, capture.map))
            return fail("wave_special_round");
    }
    if (capture.blockers)
    {
        const auto &blockers = *capture.blockers;
        if (blockers.size() > kMaximumBlockers)
            return fail("blockers_size");
        for (auto item = blockers.begin(); item != blockers.end(); ++item)
        {
            if (!IsBlockerKind(item->kind) || !SafeName(item->target)
                || item->initialTriggers == 0 || item->initialTriggers > 1024
                || item->initialEnabled > item->initialTriggers
                || item->remainingTriggers > item->initialTriggers
                || item->remainingEnabled > item->remainingTriggers
                || std::any_of(blockers.begin(), item, [&](const Blocker &prior) {
                    return prior.kind == item->kind && prior.target == item->target;
                }))
                return fail("blockers_entry");
        }
    }
    if (capture.world)
    {
        const auto &world = *capture.world;
        if (world.ordinarySpawnsObserved && (!capture.wave || !capture.wave->active || capture.wave->ordinarySpawner != true))
            return fail("world_ord_spawns_obs");
        if (world.ordinarySpawns)
        {
            const auto &spawns = *world.ordinarySpawns;
            const auto validSpawner = [](const ActorSpawner &spawner) {
                return SafeName(spawner.name) && SafeName(spawner.target, true) && Finite(spawner.origin);
            };
            const unsigned waitKinds = static_cast<unsigned>(spawns.capacityPollTicks != 0)
                + static_cast<unsigned>(spawns.networkWaitTicks != 0)
                + static_cast<unsigned>(capture.wave->nextSpawnTicks.has_value());
            const bool landerPausedSpawns = capture.map == "zombie_cosmodrome"
                && world.mapMechanics && world.mapMechanics->ascensionLanderTransit.has_value();
            if (!world.ordinarySpawnsObserved || !capture.remainingSpawns
                || spawns.order.empty() || spawns.order.size() > kMaximumOrdinarySpawners
                || !std::ranges::all_of(spawns.order, validSpawner)
                || spawns.count > 100000 || spawns.mixed > 100000
                || spawns.capacityPollTicks > kSpawnCapacityPollTicks || spawns.networkWaitTicks > kSpawnNetworkWaitTicks
                || !spawns.roundWaitTicks || spawns.roundWaitTicks > kRoundPollTicks
                || (waitKinds != 1 && !(landerPausedSpawns && waitKinds == 0))
                || (spawns.previous && !validSpawner(*spawns.previous))
                || (capture.wave->previousSpawner && capture.wave->previousSpawner != spawns.previous))
                return false;
            if (spawns.unmixedLateRound && (spawns.mixed
                || capture.map == "zombie_cod5_factory" || !capture.wave->enemyHealth
                || StockLateRoundHealth(capture.round) != capture.wave->enemyHealth))
                return false;
            if (spawns.mixedRound && (spawns.unmixedLateRound || capture.map != "zombie_cod5_factory"
                || !IsValidMixedRound(*spawns.mixedRound, capture.round)
                || !capture.wave->enemyHealth || StockLateRoundHealth(capture.round) != capture.wave->enemyHealth
                || capture.wave->nextSpecialRounds[kDogScheduleIndex].value_or(0) <= capture.round))
                return false;
            if (spawns.speedUp)
            {
                const auto [phase, ticks] = *spawns.speedUp;
                const bool hasOrdinaryActor = std::ranges::any_of(capture.actors, [](const Actor &a) {
                    return !IsCoastDirectorActor(a) && !IsShangSpecialActor(a) && !IsMoonAstronautActor(a);
                });
                if (capture.round < 4 || capture.round >= 10
                    || (phase == SpeedUpPhase::Finished && ticks)
                    || (phase == SpeedUpPhase::Count && (!ticks || ticks > kSpeedUpCountPollTicks))
                    || (phase == SpeedUpPhase::Roster && (!ticks || ticks > kSpeedUpRosterPollTicks
                        || *capture.remainingSpawns > 4 || !hasOrdinaryActor))
                    || phase > SpeedUpPhase::Roster)
                    return false;
            }
        }
        if (world.initialPower && *world.initialPower != 0 && *world.initialPower != 1)
            return false;
        if (world.settledBox)
        {
            const auto &box = *world.settledBox;
            if (!world.boxLocation || *world.boxLocation < 0 || !world.boxUses || *world.boxUses < 0
                || !world.boxMoves || *world.boxMoves < 0 || !SafeName(box.authoredTag, true) || !Finite(box.origin)
                || (box.rayGunPulls && *box.rayGunPulls < 0))
                return false;
        }
        if (world.dropBag)
        {
            const auto &bag = *world.dropBag;
            if (bag.order.size() > 64 || bag.index >= bag.order.size() || bag.roundDrops < 0
                || !std::ranges::all_of(bag.order, [](const auto &name) { return SafeName(name); }))
                return false;
        }
        if (world.boxLayout)
        {
            const auto &layout = *world.boxLayout;
            if (!world.settledBox || !world.boxMoves || !world.boxUses || !world.boxLocation
                || layout.order.size() < 2 || layout.order.size() > kMaximumChests
                || layout.active >= layout.order.size() || *world.boxLocation != static_cast<int>(layout.active)
                || (layout.teslaPulls && *layout.teslaPulls < 0))
                return false;
            const auto &active = layout.order[layout.active];
            if (active.authoredTag != world.settledBox->authoredTag || active.origin != world.settledBox->origin
                || active.hackedUntilRound != 0)
                return false;
            for (auto it = layout.order.begin(); it != layout.order.end(); ++it)
            {
                const bool validHacked = !it->hackedUntilRound
                    || (capture.map == "zombie_moon" && it->hackedUntilRound >= capture.round
                        && it->hackedUntilRound <= capture.round + 4);
                if (!SafeName(it->authoredTag) || !Finite(it->origin) || !validHacked
                    || std::any_of(layout.order.begin(), it, [&](const ChestLocation &prior) {
                        return prior.authoredTag == it->authoredTag && prior.origin == it->origin;
                    }))
                    return false;
            }
        }
        if (world.activeBoxes.size() > kMaximumChests)
            return false;
        if (!world.activeBoxes.empty())
        {
            if (!world.settledBox)
                return false;
            for (auto it = world.activeBoxes.begin(); it != world.activeBoxes.end(); ++it)
            {
                if (!SafeName(it->authoredTag) || !Finite(it->origin)
                    || std::any_of(world.activeBoxes.begin(), it, [&](const ActiveBox &prior) {
                        return prior.authoredTag == it->authoredTag && prior.origin == it->origin;
                    })
                    || it->stage > ActiveBoxStage::Closing)
                    return false;
                if ((it->moonSummoned || it->moonRespin || it->stage == ActiveBoxStage::PowerupOffering)
                    && capture.map != "zombie_moon")
                    return false;
                if (it->moonSummoned && (it->wasTemp || it->openedByFireSale))
                    return false;
                if (world.boxLayout)
                {
                    const auto &order = world.boxLayout->order;
                    const auto match = std::ranges::find_if(order, [&](const ChestLocation &chest) {
                        return chest.authoredTag == it->authoredTag && chest.origin == it->origin;
                    });
                    if (match == order.end())
                        return false;
                    const bool isActiveSlot = static_cast<unsigned>(match - order.begin()) == world.boxLayout->active;
                    if (isActiveSlot ? (it->wasTemp || it->moonSummoned) : (!it->wasTemp && !it->moonSummoned))
                        return false;
                    if (it->wasTemp && match->hackedUntilRound >= capture.round)
                        return false;
                    if (it->moonSummoned && match->hackedUntilRound < capture.round)
                        return false;
                }
                else if (world.activeBoxes.size() != 1 || it->authoredTag != world.settledBox->authoredTag
                    || it->origin != world.settledBox->origin || it->wasTemp || it->moonSummoned
                    || it->moonRespin || world.fireSale)
                    return false;
                const bool emptyWeapon = it->weapon.empty() && !it->moveRemainingMs && it->blinkStage == -1;
                switch (it->stage)
                {
                case ActiveBoxStage::Spinning:
                    if (it->lidRemainingMs > kBoxLidMoveMs || it->spinIndex > 39 || !it->waitTicks
                        || it->waitTicks > BoxSpinWaitLimit(it->spinIndex) || !emptyWeapon || it->timedOut)
                        return false;
                    break;
                case ActiveBoxStage::Offering:
                    if (it->lidRemainingMs || it->spinIndex || !it->waitTicks || it->waitTicks > kBoxOfferTicks
                        || !SafeName(it->weapon) || !Finite(it->weaponOrigin) || !Finite(it->weaponAngles)
                        || it->moveRemainingMs > kBoxDespawnMoveMs || it->blinkStage != -1 || it->timedOut)
                        return false;
                    break;
                case ActiveBoxStage::PowerupOffering:
                    if (capture.map != "zombie_moon" || !it->moonRespin || it->lidRemainingMs || it->spinIndex
                        || it->blinkStage < -1 || it->blinkStage >= 40 || !it->waitTicks
                        || it->waitTicks > DropIntervalTicks(it->blinkStage)
                        || !SafeName(it->weapon) || !Finite(it->weaponOrigin) || !Finite(it->weaponAngles)
                        || it->moveRemainingMs > kTrapSwitchMoveMs || it->timedOut)
                        return false;
                    break;
                case ActiveBoxStage::Closing:
                    if (it->lidRemainingMs > kBoxLidMoveMs || it->spinIndex || !it->waitTicks
                        || it->waitTicks > kBoxCloseTicks || it->moonRespin || !emptyWeapon)
                        return false;
                    break;
                }
            }
        }
        if (world.windows.size() > kMaximumWindows)
            return false;
        for (auto it = world.windows.begin(); it != world.windows.end(); ++it)
        {
            if (!SafeName(it->target) || !Finite(it->origin) || it->boards.empty() || it->boards.size() > kMaximumBoards
                || it->activeRepairTicks > kMaximumWindowRepairWaitTicks
                || (it->activeRepairTicks != 0) != (it->activeRepairCost != 0) || it->activeRepairCost > 1000
                || std::any_of(world.windows.begin(), it, [&](const Window &prior) {
                    return prior.target == it->target && prior.origin == it->origin;
                }))
                return false;
            for (auto board = it->boards.begin(); board != it->boards.end(); ++board)
            {
                const bool requiresPanel = board->piece == WindowPiece::GlassRepairBoard
                    || board->piece == WindowPiece::MetalRepairBoard;
                if (!Finite(board->origin) || !Finite(board->angles) || board->piece > WindowPiece::MetalRepairBoard
                    || (requiresPanel && !board->panel)
                    || (board->panel && !requiresPanel && board->piece != WindowPiece::RepairBoard)
                    || (board->panel && (capture.map != "zombie_pentagon"
                        || *board->panel > WindowPanel::RemovedWithUnbrokenFlag
                        || (*board->panel == WindowPanel::Intact && (board->missing || board->repair))))
                    || (board->bent && (board->piece != WindowPiece::Bar || !board->missing || board->repair))
                    || (board->fallenPose && (!board->missing || !Finite(board->fallenPose->origin)
                        || !Finite(board->fallenPose->angles)))
                    || (board->repair && (board->missing || board->fallenPose || !Finite(board->repair->pose.origin)
                        || !Finite(board->repair->pose.angles) || !board->repair->remainingTicks
                        || board->repair->remainingTicks > kMaximumWindowRepairTicks))
                    || std::any_of(it->boards.begin(), board, [&](const WindowBoard &prior) {
                        return prior.origin == board->origin && prior.angles == board->angles;
                    }))
                    return false;
            }
        }
        if (world.dropPacing && (!world.dropBag || !(world.dropPacing->scoreThreshold > 0 && world.dropPacing->scoreThreshold <= 1.0e9f)
            || !(world.dropPacing->scoreIncrement > 0 && world.dropPacing->scoreIncrement <= 1.0e9f)))
            return false;
        if (world.liveDrops.size() > kMaximumLiveDrops || world.coolingTraps.size() > kMaximumCoolingTraps
            || (world.trapsUnsettled && !world.coolingTraps.empty()))
            return false;
        for (const auto &drop : world.liveDrops)
        {
            const bool unhackableMoon = drop.name == "bonus_points_team" || drop.name == "lose_points_team"
                || drop.name == "bonus_points_player" || drop.name == "random_weapon";
            if (world.powerupsIdle || !IsStockLiveDrop(drop.name) || !Finite(drop.origin) || !Finite(drop.angles)
                || drop.blinkStage < -1 || drop.blinkStage >= 40 || !drop.waitTicks
                || drop.waitTicks > DropIntervalTicks(drop.blinkStage)
                || (drop.name == "random_weapon" ? (!SafeName(drop.weapon) || drop.hackable) : !drop.weapon.empty())
                || (drop.hackable && (capture.map != "zombie_moon" || unhackableMoon)))
                return false;
        }
        for (auto it = world.coolingTraps.begin(); it != world.coolingTraps.end(); ++it)
        {
            if (!SafeName(it->target) || !Finite(it->origin) || it->switchPhase > TrapSwitchPhase::Closing
                || std::any_of(world.coolingTraps.begin(), it, [&](const auto &prior) {
                    return it->target == prior.target && it->origin == prior.origin;
                }))
                return false;
            const auto checkSwitch = [&](unsigned maxMove, unsigned activeWait, unsigned minActive, unsigned coolWait,
                bool allowOpening = true, unsigned closingWait = 0) {
                if (it->switchPhase == TrapSwitchPhase::Settled)
                    return !it->switchMs && it->waitTicks >= (it->active ? minActive : 1u)
                        && it->waitTicks <= (it->active ? activeWait : coolWait);
                if (it->switchPhase == TrapSwitchPhase::Opening)
                    return allowOpening && it->active && it->waitTicks == activeWait
                        && it->switchMs >= 1 && it->switchMs <= maxMove;
                return !it->active && it->waitTicks == closingWait && it->switchMs >= 1 && it->switchMs <= maxMove;
            };
            if (it->type == "electric" || it->type == "fire")
            {
                if (!checkSwitch(kTrapSwitchMoveMs, 800, 1, 1200))
                    return false;
            }
            else if (it->type == "auto_turret")
            {
                if (!MapHasAutoTurret(capture.map) || !capture.wave || capture.wave->powered != 1
                    || !checkSwitch(kTrapSwitchMoveMs, 600, 1, 0))
                    return false;
                if (it->switchPhase == TrapSwitchPhase::Settled && !it->active)
                    return false;
            }
            else if (it->type == "asylum_electric" || it->type == "sumpf_electric")
            {
                const bool asylum = it->type == "asylum_electric";
                if (asylum ? (capture.map != "zombie_cod5_asylum" || !capture.wave || capture.wave->powered != 1)
                    : (capture.map != "zombie_cod5_sumpf"))
                    return false;
                if (it->active && std::any_of(world.coolingTraps.begin(), it, [&](const auto &other) {
                    return other.type == it->type && other.active;
                }))
                    return false;
                const unsigned minActive = asylum ? kAsylumTrapStartupTicks : kSumpfElectricStartupTicks;
                const unsigned maxActive = asylum ? kAsylumTrapTicks : kSumpfElectricActiveTicks;
                const unsigned maxCool = asylum ? kAsylumTrapTicks : kSumpfElectricCooldownTicks;
                if (!checkSwitch(kTrapSwitchMoveMs, maxActive, minActive, maxCool))
                    return false;
            }
            else if (it->type == "sumpf_flogger")
            {
                if (capture.map != "zombie_cod5_sumpf"
                    || std::any_of(world.coolingTraps.begin(), it, [](const auto &other) {
                        return other.type == "sumpf_flogger";
                    })
                    || !checkSwitch(kTrapSwitchMoveMs, kSumpfFloggerActiveTicks + kSumpfFloggerRampUpTicks, 1,
                        kSumpfFloggerCooldownTicks, true, kSumpfFloggerCooldownTicks))
                    return false;
            }
            else if (it->type == "shang_waterfall")
            {
                if (capture.map != "zombie_temple" || it->active
                    || std::any_of(world.coolingTraps.begin(), it, [](const CoolingTrap &prior) {
                        return prior.type == "shang_waterfall";
                    })
                    || !checkSwitch(kWaterfallSwitchMoveMs, 0, 1, kWaterfallCooldownTicks, false, 0))
                    return false;
            }
            else
                return false;
        }
        if (world.mapAudio)
        {
            const auto &audio = *world.mapAudio;
            const auto validProgress = [](const auto &progress, int maximum) {
                return !progress || (progress->count > 0 && progress->count <= maximum
                    && progress->used.size() == static_cast<unsigned>(progress->count)
                    && std::ranges::all_of(progress->used, Finite)
                    && std::ranges::is_sorted(progress->used)
                    && std::adjacent_find(progress->used.begin(), progress->used.end()) == progress->used.end());
            };
            const auto isStockMusicState = [](std::string_view state) {
                constexpr std::string_view states[]{
                    "round_start", "round_end", "wave_loop", "game_over", "dog_start",
                    "dog_end", "egg", "egg_safe", "egg_a7x", "sam_reveal"};
                return std::ranges::find(states, state) != std::end(states);
            };
            const auto songDurationLimit = [](std::string_view map, const MapAudio &value) -> unsigned {
                if (map == "zombie_cod5_asylum" && value.toiletFlushes == 3)
                    return 4900;
                if (map == "zombie_cod5_prototype" && value.nachtSong && value.nachtSong->count == 3)
                    return 4540;
                if (map == "zombie_cod5_sumpf" && value.sumpfPhone == 4)
                    return 4800;
                if (map == "zombie_theater" && value.meteors && value.meteors->count == 3)
                    return 4800;
                if (map == "zombie_pentagon" && value.fivePhones && value.fivePhones->count == 3)
                    return 5300;
                if (map == "zombie_cod5_factory" && value.factoryMeteors && value.factoryMeteors->count == 3)
                    return 4800;
                if (map == "zombie_cosmodrome")
                    return 7420;
                if (map == "zombie_coast")
                    return 8480;
                if (map == "zombie_temple")
                    return 7280;
                if (map == "zombie_moon" && value.meteors && value.meteors->count == 3)
                    return 4060;
                return 0;
            };
            if ((audio.toiletFlushes && (capture.map != "zombie_cod5_asylum" || *audio.toiletFlushes < 1 || *audio.toiletFlushes > 3))
                || (audio.meteors && capture.map != "zombie_theater" && capture.map != "zombie_moon")
                || (audio.radios && capture.map != "zombie_theater" && capture.map != "zombie_moon")
                || (audio.moonEightBitMask && (capture.map != "zombie_moon" || audio.moonEightBitMask > 7u))
                || !validProgress(audio.meteors, 3)
                || !validProgress(audio.radios, capture.map == "zombie_moon" ? 5 : 8))
                return false;
            if (audio.sumpfRadios && (capture.map != "zombie_cod5_sumpf" || !audio.sumpfRadios->used
                || audio.sumpfRadios->used > 255 || audio.sumpfRadios->loops > 63
                || (audio.sumpfRadios->loops & ~audio.sumpfRadios->used)))
                return false;
            if (audio.sumpfPhone && (capture.map != "zombie_cod5_sumpf" || !*audio.sumpfPhone || *audio.sumpfPhone > 4))
                return false;
            if (audio.sumpfPhoneTransition)
            {
                const auto &tr = *audio.sumpfPhoneTransition;
                if (capture.map != "zombie_cod5_sumpf" || audio.eggSongTicks)
                    return false;
                using enum SumpfPhonePhase;
                const bool valid = [&]() {
                    switch (tr.phase)
                    {
                    case PickupDelay:
                        return !audio.sumpfPhone && tr.remainingTicks >= 1 && tr.remainingTicks <= 10 && !tr.playedMs;
                    case Dial9Sound:
                    case Dial1Sound:
                        return audio.sumpfPhone == (tr.phase == Dial9Sound ? 1u : 2u)
                            && !tr.remainingTicks && tr.playedMs <= kMaximumSumpfPhoneDelayMs;
                    case FinalDialDelay:
                        return audio.sumpfPhone == 3u && tr.remainingTicks >= 1 && tr.remainingTicks <= 10 && !tr.playedMs;
                    case Ring1Delay:
                    case Ring2Delay:
                        return audio.sumpfPhone == 3u && tr.remainingTicks >= 1 && tr.remainingTicks <= 20 && !tr.playedMs;
                    case FlushSound:
                        return audio.sumpfPhone == 3u && !tr.remainingTicks && tr.playedMs <= kMaximumSumpfPhoneDelayMs;
                    }
                    return false;
                }();
                if (!valid)
                    return false;
            }
            if ((!audio.sumpfRadioCues.empty() || !audio.sumpfRadioAudio.empty()) && capture.map != "zombie_cod5_sumpf")
                return false;
            if (audio.sumpfRadioCues.size() > 2)
                return false;
            for (auto it = audio.sumpfRadioCues.begin(); it != audio.sumpfRadioCues.end(); ++it)
            {
                if (it->group > 1 || (it != audio.sumpfRadioCues.begin() && std::prev(it)->group >= it->group)
                    || !audio.sumpfRadios || ((audio.sumpfRadios->used >> (3u * it->group)) & 7u) != 7u)
                    return false;
                if (it->phase == SumpfRadioCuePhase::PreCueDelay
                    ? (it->remainingTicks != 1 || it->playedMs != 0)
                    : (it->phase != SumpfRadioCuePhase::Playing || it->remainingTicks != 0
                        || it->playedMs > kMaximumSumpfRadioCueMs))
                    return false;
            }
            if (audio.sumpfRadioAudio.size() > kMaximumSumpfOneShotRadios)
                return false;
            for (auto it = audio.sumpfRadioAudio.begin(); it != audio.sumpfRadioAudio.end(); ++it)
            {
                const unsigned bit = it->alias == "battle_message" ? (1u << 6) : (1u << 7);
                if (!IsSumpfOneShotRadioAlias(it->alias) || it->playedMs > kMaximumSumpfOneShotRadioMs
                    || !audio.sumpfRadios || !(audio.sumpfRadios->used & bit)
                    || std::find_if(audio.sumpfRadioAudio.begin(), it, [&](const auto &prior) {
                        return prior.alias == it->alias;
                    }) != it)
                    return false;
            }
            if (audio.nachtSong && (capture.map != "zombie_cod5_prototype" || !validProgress(audio.nachtSong, 3)))
                return false;
            if (audio.nachtNextStation
                && ((capture.map != "zombie_cod5_prototype" && capture.map != "zombie_cod5_asylum" && capture.map != "zombie_cod5_sumpf")
                    || *audio.nachtNextStation >= kNachtRadioStationCount))
                return false;
            if (audio.nachtRadioPlayedMs
                && ((capture.map != "zombie_cod5_prototype" && capture.map != "zombie_cod5_sumpf")
                    || !audio.nachtNextStation || !*audio.nachtNextStation
                    || *audio.nachtRadioPlayedMs > kMaximumNachtRadioPlayedMs || audio.eggSongTicks))
                return false;
            if (audio.nachtRadioCooldownTicks
                && ((capture.map != "zombie_cod5_prototype" && capture.map != "zombie_cod5_sumpf")
                    || !*audio.nachtRadioCooldownTicks || *audio.nachtRadioCooldownTicks > kMaximumNachtRadioCooldownTicks))
                return false;
            if ((audio.fivePhones && capture.map != "zombie_pentagon") || !validProgress(audio.fivePhones, 3)
                || ((audio.factoryMeteors || audio.factoryPhonos || audio.factoryRadios
                    || !audio.factoryFlytrapAudio.empty()) && capture.map != "zombie_cod5_factory")
                || !validProgress(audio.factoryMeteors, 3) || !validProgress(audio.factoryPhonos, 3)
                || (audio.factoryRadios && (!*audio.factoryRadios || *audio.factoryRadios >= 32u))
                || audio.factoryFlytrapAudio.size() > kMaximumFactoryFlytrapAudio)
                return false;
            for (auto it = audio.factoryFlytrapAudio.begin(); it != audio.factoryFlytrapAudio.end(); ++it)
                if (!IsFactoryFlytrapAudioAlias(it->alias) || it->playedMs > kMaximumFactoryFlytrapAudioMs
                    || std::find_if(audio.factoryFlytrapAudio.begin(), it, [&](const auto &prior) {
                        return prior.alias == it->alias;
                    }) != it)
                    return false;
            if (audio.eggSongTicks)
            {
                const unsigned limit = songDurationLimit(capture.map, audio);
                if (!limit || !*audio.eggSongTicks || *audio.eggSongTicks > limit || *audio.eggSongTicks > kMaximumEggSongTicks)
                    return false;
            }
            if ((audio.musicState && !isStockMusicState(*audio.musicState))
                || (audio.musicRoundOverride && !audio.musicState))
                return false;
        }
        if (world.mapMechanics)
        {
            const auto &map = *world.mapMechanics;
            if (map.kinoLinks && (capture.map != "zombie_theater" || *map.kinoLinks < 1 || *map.kinoLinks > 2
                || !capture.wave || capture.wave->powered != 1))
                return false;
            if (map.kinoCooldownTicks && (map.kinoLinks != 2 || map.kinoCooldownTicks > 1800))
                return false;
            if (map.kinoPowerSettled && (capture.map != "zombie_theater" || !capture.wave || capture.wave->powered != 1))
                return false;
            if (map.kinoCurtain)
            {
                const auto &curtain = *map.kinoCurtain;
                if (capture.map != "zombie_theater" || !capture.wave || capture.wave->powered != 1
                    || map.kinoPowerSettled || curtain.phase < KinoCurtainPhase::CurtainsMoving
                    || curtain.phase > KinoCurtainPhase::ProjectorWarmup
                    || !std::isfinite(curtain.curtainPhase) || curtain.curtainPhase < 0 || curtain.curtainPhase >= 1
                    || !std::isfinite(curtain.screenZ) || std::abs(curtain.screenZ) > 1.0e7f
                    || curtain.remainingMs > 15000
                    || (curtain.phase != KinoCurtainPhase::CurtainsMoving && !curtain.remainingMs))
                    return false;
            }
            if (map.kinoTeleport)
            {
                const auto &tp = *map.kinoTeleport;
                if (capture.map != "zombie_theater" || !capture.wave || capture.wave->powered != 1
                    || map.kinoLinks != 2 || (map.kinoCooldownTicks && tp.phase != KinoTeleportPhase::ClockResetDelay)
                    || tp.phase < KinoTeleportPhase::PadWarmup || tp.phase > KinoTeleportPhase::ClockResetDelay
                    || tp.clockSecond > 30 || tp.clockSubTicks > 25 || tp.extraCamTicks > 50 || tp.spotIndex >= 4
                    || tp.remainingTicks > 1800
                    || (tp.phase != KinoTeleportPhase::ProjRoom && (tp.extraCamTicks || tp.extraCamShown)))
                    return false;
            }
            if (map.kinoRoof)
            {
                const auto &roof = *map.kinoRoof;
                if (capture.map != "zombie_theater" || !capture.wave || capture.wave->powered != 1
                    || roof.stageStep > 10 || roof.stageWaitTicks > 60
                    || roof.lobbyStep > 4 || roof.lobbyWaitTicks > 60
                    || roof.diningStep > 2 || roof.diningWaitTicks > 60
                    || roof.moonJumps > 5 || roof.rocketMoveMs > 3500)
                    return false;
            }
            if (map.kinoRoofSpawnersReady && (!map.kinoPowerSettled || capture.map != "zombie_theater"
                || !capture.wave || capture.wave->powered != 1 || capture.wave->ordinarySpawner != true))
                return false;
            if (map.kinoReels)
            {
                const auto &reels = *map.kinoReels;
                if (capture.map != "zombie_theater" || reels.availableMask > 7 || reels.held > 3 || reels.inserted.size() > 3
                    || reels.projectorCooldownTicks > 65 || reels.radioCount > 3
                    || (reels.projectorCooldownTicks && (!capture.wave || capture.wave->powered != 1 || reels.inserted.empty()))
                    || !std::ranges::all_of(reels.origins, Finite))
                    return false;
                unsigned roomMask = 0;
                for (const auto room : reels.rooms)
                {
                    if (room >= 4 || (roomMask & (1u << room)))
                        return false;
                    roomMask |= 1u << room;
                }
                unsigned used = reels.availableMask;
                if (reels.held)
                {
                    if (used & (1u << (reels.held - 1)))
                        return false;
                    used |= 1u << (reels.held - 1);
                }
                for (const auto reel : reels.inserted)
                {
                    if (reel >= 3 || (used & (1u << reel)))
                        return false;
                    used |= 1u << reel;
                }
                if ((reels.held || !reels.inserted.empty() || reels.availableMask != 7)
                    && (!capture.wave || capture.wave->powered != 1))
                    return false;
            }
            if (map.factoryPads)
            {
                const auto &pads = *map.factoryPads;
                if (capture.map != "zombie_cod5_factory" || !capture.wave || capture.wave->powered != 1
                    || (!pads.linkedMask && !pads.countdownPad) || pads.linkedMask > 7 || pads.cooldownTicks > 100
                    || pads.sinceTeleportMs < 0 || pads.sinceTeleportMs > 60001 || !Finite(pads.gateOrigin) || pads.gateClips > 16
                    || (pads.countdownPad && (*pads.countdownPad >= 3 || (pads.linkedMask & (1u << *pads.countdownPad))
                        || pads.cooldownTicks || pads.countdownTicks < 2 || pads.countdownTicks > 620))
                    || (!pads.countdownPad && pads.countdownTicks)
                    || (pads.linkedMask == 7 && pads.gateClips))
                    return false;
                if (pads.teleport)
                {
                    const auto &tp = *pads.teleport;
                    if (tp.pad >= 3 || !(pads.linkedMask & (1u << tp.pad)) || pads.cooldownTicks)
                        return false;
                    if (tp.phase == FactoryTeleportPhase::WireWait)
                    {
                        if (pads.countdownPad || !tp.remainingTicks || tp.remainingTicks > kMaximumFactoryWireHops
                            || !tp.secondaryTicks || tp.secondaryTicks > 2 || tp.pending || tp.origin != Vector{})
                            return false;
                    }
                    else if (tp.phase == FactoryTeleportPhase::PadCharge)
                    {
                        if (!tp.remainingTicks || tp.remainingTicks > kFactoryTeleportChargeTicks
                            || tp.secondaryTicks > kFactoryTeleport2dAudioDelayTicks
                            || (tp.remainingTicks <= kFactoryTeleport2dAudioOffsetTicks
                                ? tp.secondaryTicks != 0
                                : tp.secondaryTicks > tp.remainingTicks)
                            || tp.pending || tp.origin != Vector{})
                            return false;
                    }
                    else if (tp.phase == FactoryTeleportPhase::BlackBox)
                    {
                        if (!tp.remainingTicks || tp.remainingTicks > kFactoryBlackBoxTicks
                            || tp.secondaryTicks > kFactoryBlackBoxTicks
                            || (tp.pending && tp.remainingTicks != kFactoryBlackBoxTicks)
                            || !Finite(tp.origin))
                            return false;
                    }
                    else
                        return false;
                }
            }
            if (map.asylumSpawn)
            {
                const auto &spawn = *map.asylumSpawn;
                if (capture.map != "zombie_cod5_asylum" || (spawn.wing != "north_spawn" && spawn.wing != "south_spawn")
                    || !Finite(spawn.origin) || !Finite(spawn.angles))
                    return false;
            }
            if (map.ascensionLanderCredits && (capture.map != "zombie_cosmodrome"
                || !*map.ascensionLanderCredits || *map.ascensionLanderCredits > 7
                || !capture.wave || capture.wave->powered != 1))
                return false;
            if (map.ascensionLaunchComplete && map.ascensionLanderCredits != 7)
                return false;
            if (map.ascensionDock)
            {
                const auto &dock = *map.ascensionDock;
                if (capture.map != "zombie_cosmodrome" || !capture.wave || capture.wave->powered != 1
                    || map.ascensionLanderTransit
                    || dock.station >= 4 || dock.activatedCalls > 15 || !Finite(dock.anchorAngles)
                    || ((dock.station != 3 || dock.cooldownTicks || map.ascensionLanderCredits) && !dock.connected)
                    || dock.cooldownTicks > (dock.refuel ? 600u : 60u)
                    || dock.cooldownTicks == 1
                    || (dock.refuel && !dock.cooldownTicks))
                    return false;
            }
            if (map.ascensionLanderTransit)
            {
                const auto &tr = *map.ascensionLanderTransit;
                if (capture.map != "zombie_cosmodrome" || !capture.wave || capture.wave->powered != 1
                    || tr.phase < AscensionLanderPhase::GateClosing || tr.phase > AscensionLanderPhase::GateOpening
                    || tr.departStation >= 4 || tr.destStation >= 4 || tr.activatedCalls > 15
                    || tr.riderSpot >= 4 || tr.remainingMs > 30000 || tr.waitTicks > 6000 || tr.approachTicks > 6000
                    || tr.subLeg > 4 || tr.cooldownTicks > (tr.refuel ? 600u : 60u)
                    || (tr.refuel && !tr.cooldownTicks)
                    || (tr.phase != AscensionLanderPhase::GateOpening && tr.cooldownTicks)
                    || (!tr.playerRiding && tr.riderLastStand)
                    || !Finite(tr.anchorOrigin) || !Finite(tr.anchorAngles)
                    || !Finite(tr.gateNorthOrigin) || !Finite(tr.gateSouthOrigin))
                    return fail("world_ascension_lander_transit");
            }
            if (map.ascensionRocket)
            {
                const auto &rkt = *map.ascensionRocket;
                if (capture.map != "zombie_cosmodrome" || !capture.wave || capture.wave->powered != 1
                    || map.ascensionLaunchComplete || map.ascensionLanderCredits != 7
                    || rkt.phase < AscensionRocketPhase::ArmRetracting
                    || rkt.phase > AscensionRocketPhase::BayDoorsOpening
                    || rkt.subStep > 16 || rkt.remainingMs > 60000 || rkt.waitTicks > 6000
                    || rkt.bayDoorRemainingMs > 5000
                    || rkt.crashPieces.size() > kMaximumAscensionCrashPieces
                    || !Finite(rkt.rocketOrigin) || !Finite(rkt.rocketAngles)
                    || !Finite(rkt.gantryLeftAngles) || !Finite(rkt.gantryRightAngles)
                    || !Finite(rkt.clawLeftOrigin) || !Finite(rkt.clawRightOrigin)
                    || !Finite(rkt.topDoorOrigin) || !Finite(rkt.bottomDoorOrigin))
                    return fail("world_ascension_rocket");
                for (const auto &cp : rkt.crashPieces)
                {
                    if (!Finite(cp.origin) || !Finite(cp.angles) || !Finite(cp.targetOrigin)
                        || cp.moveRemainingMs > 10000 || cp.rotateRemainingMs > 10000)
                        return fail("world_ascension_rocket_crash");
                }
            }
            if (map.ascensionMonkey)
            {
                const auto &mk = *map.ascensionMonkey;
                if (capture.map != "zombie_cosmodrome" || !capture.wave || capture.wave->powered != 1
                    || mk.spawnedPacks > kMaximumAscensionPacks
                    || mk.nextPackWaitTicks > 600 || mk.aftermathWaitTicks > 600
                    || mk.machines.size() > kMaximumAscensionMachines
                    || mk.packs.size() > kMaximumAscensionPacks
                    || mk.monkeys.size() > capture.actors.size())
                    return fail("world_ascension_monkey");
                for (const auto &m : mk.machines)
                {
                    if (!SafeName(m.perk) || m.monkeyHealth < 0 || m.monkeyHealth > 100)
                        return fail("world_ascension_monkey_machine");
                }
                for (const auto &pk : mk.packs)
                {
                    if (pk.packIndex >= kMaximumAscensionPacks || !SafeName(pk.perk, true)
                        || pk.spawnedInPack > 16 || pk.nextMonkeyWaitTicks > 600
                        || pk.groundHitCooldownMs > 60000)
                        return fail("world_ascension_monkey_pack");
                }
                for (const auto &ma : mk.monkeys)
                {
                    if (ma.actorIndex >= capture.actors.size()
                        || !IsAscensionMonkeyClass(capture.actors[ma.actorIndex].className)
                        || ma.packIndex >= kMaximumAscensionPacks
                        || !SafeName(ma.perk, true) || !SafeName(ma.state)
                        || ma.machineDamage < 0 || ma.machineDamage > 100
                        || ma.attackSpot < -1 || ma.attackSpot > 8
                        || ma.podWaitTicks > 600 || ma.podMoveRemainingMs > 10000
                        || !Finite(ma.podOrigin) || !Finite(ma.podAngles))
                        return fail("world_ascension_monkey_actor");
                }
            }
            if (map.ascensionCasimir)
            {
                const auto &ac = *map.ascensionCasimir;
                if (capture.map != "zombie_cosmodrome"
                    || ac.phase > AscensionCasimirPhase::ReroutedPower
                    || ac.remainingMs > kAscensionCasimirTeleportMs
                    || (ac.phase == AscensionCasimirPhase::Teleporting && ac.remainingMs == 0)
                    || !Finite(ac.transformerOrigin) || !Finite(ac.transformerAngles)
                    || (ac.remainingMs != 0 && ac.phase != AscensionCasimirPhase::Teleporting)
                    || ((ac.lightActive || ac.monkeyButtonsRevealed) && ac.phase != AscensionCasimirPhase::ReroutedPower))
                    return fail("world_ascension_casimir");
            }
            if ((map.moonCore || map.moonHazards || map.moonAstronaut || map.moonSoloQuest)
                && capture.map != "zombie_moon")
                return fail("world_moon_wrong_map");
            if (map.moonCore)
            {
                const auto &mc = *map.moonCore;
                if (mc.nmlLastRound < 1 || mc.prevRoundZombies < 0
                    || mc.lastPerkIndex < -1 || mc.lastPerkIndex > 1 || mc.nmlTimer < 0
                    || mc.teleporterCooldownRemainingMs > kMoonTeleporterCooldownMs
                    || mc.papGateRemainingMs > kMoonPapGateMs
                    || mc.malfunctioningPadMask > 7u
                    || !Finite(mc.hackerPickupOrigin) || !Finite(mc.hackerPickupAngles))
                    return fail("world_moon_core");
            }
            if (map.moonHazards)
            {
                const auto &mh = *map.moonHazards;
                if (mh.breachedAudioZoneMask > 0xFFu)
                    return fail("world_moon_hazard_mask");
                for (unsigned i = 0; i < kMoonDiggerCount; ++i)
                {
                    const auto &d = mh.diggers[i];
                    if (d.phase > MoonDiggerPhase::Retracting
                        || d.remainingMs > kMoonDiggerTravelMs
                        || !Finite(d.tracksOrigin)
                        || (i == 2 && d.blocked))
                        return fail("world_moon_digger");
                }
            }
            if (map.moonAstronaut)
            {
                const auto &ma = *map.moonAstronaut;
                if (!Finite(ma.origin) || !Finite(ma.angles)
                    || ma.health <= 0 || ma.health > ma.maxHealth
                    || ma.headbuttCooldownMs > 2000u)
                    return fail("world_moon_astronaut");
            }
            if (map.moonSoloQuest)
            {
                const auto &mq = *map.moonSoloQuest;
                if (mq.oscTermsHacked > 4u || mq.platesPhase > 3u || mq.wirePhase > 2u
                    || mq.datalogsCompleted > kMoonMaxDatalogs
                    || !Finite(mq.beOrigin)
                    || (mq.oscReleaseComplete && !mq.oscButtonsFree)
                    || (mq.be1Complete && !mq.be1Started)
                    || (mq.samSwitchThrown && !mq.firstTanksCharged)
                    || (mq.firstTanksDrained && !mq.samSwitchThrown)
                    || (mq.samRevealed && !mq.firstTanksDrained)
                    || (mq.ctt1MaxFill > 0 && mq.ctt1Fill > mq.ctt1MaxFill))
                    return fail("world_moon_quest");
            }
            if (map.sumpfHuts)
            {
                auto huts = map.sumpfHuts->hutForPerk;
                auto markers = map.sumpfHuts->markerForPerk;
                std::ranges::sort(huts);
                std::ranges::sort(markers);
                if (capture.map != "zombie_cod5_sumpf" || map.sumpfHuts->openedMask > 15
                    || huts != std::array{0u, 1u, 2u, 3u} || markers != huts)
                    return false;
            }
            if (map.sumpfPeter && (capture.map != "zombie_cod5_sumpf" || !IsValidSumpfPeter(*map.sumpfPeter)))
                return false;
            if (map.factoryFlytrapFound && (capture.map != "zombie_cod5_factory" || *map.factoryFlytrapFound > 7))
                return false;
            if (map.factoryFlytrapIntro)
            {
                const auto &intro = *map.factoryFlytrapIntro;
                const unsigned maxTicks = intro.phase == 0 ? kFactoryFlytrapIntroTicks0 : kFactoryFlytrapIntroTicks1;
                if (capture.map != "zombie_cod5_factory" || map.factoryFlytrapFound
                    || intro.phase > 1 || !intro.remainingTicks || intro.remainingTicks > maxTicks)
                    return false;
            }
            if (map.fiveElevators)
            {
                const auto &elev = *map.fiveElevators;
                const bool anyActive = std::ranges::any_of(elev.states, [](const FiveElevatorState &s) {
                    return s.phase != FiveElevatorPhase::Idle || s.cooldownTicks != 0;
                });
                if (capture.map != "zombie_pentagon" || elev.visitedMask > 3
                    || (!anyActive && (!elev.visitedMask || (elev.lowerMask & ~elev.visitedMask))))
                    return fail("world_five_elev_mask");
                for (const auto &s : elev.states)
                {
                    if (s.phase > FiveElevatorPhase::FloorCheckDelay || s.cooldownTicks > kFiveElevatorCooldownTicks)
                        return fail("world_five_elev_phase");
                    using enum FiveElevatorPhase;
                    const bool valid = [&]() {
                        if (!std::isfinite(s.originZ) || std::abs(s.originZ) > 1.0e7f)
                            return false;
                        switch (s.phase)
                        {
                        case Idle:
                            return !s.remainingMs && !s.waitTicks && !s.playerRiding;
                        case ClosingDoors:
                        case OpeningDoors:
                            return s.remainingMs >= 1 && s.remainingMs <= kFiveElevatorDoorMoveMs
                                && !s.waitTicks && !s.cooldownTicks;
                        case Moving:
                            return s.remainingMs >= 1 && s.remainingMs <= kFiveElevatorMoveMs
                                && !s.waitTicks && !s.cooldownTicks;
                        case UnlockDelay:
                            return !s.remainingMs && s.waitTicks >= 1 && s.waitTicks <= kFiveElevatorUnlockTicks && !s.cooldownTicks;
                        case FloorCheckDelay:
                            return !s.remainingMs && s.waitTicks >= 1 && s.waitTicks <= kFiveElevatorFloorCheckTicks && !s.cooldownTicks;
                        }
                        return false;
                    }();
                    if (!valid)
                        return fail("world_five_elev_state");
                }
            }
            if (map.fivePigDead && capture.map != "zombie_pentagon")
                return false;
            if (map.sumpfZiplineCooldown && (capture.map != "zombie_cod5_sumpf"
                || *map.sumpfZiplineCooldown > kSumpfZiplineCooldownTicks || !map.sumpfHuts || !(map.sumpfHuts->openedMask & 2)
                || map.sumpfZiplineRide))
                return false;
            if (map.sumpfZiplinePaid && (!map.sumpfZiplineCooldown || capture.map != "zombie_cod5_sumpf"))
                return false;
            if (map.sumpfZiplineSwitchMs && (!map.sumpfZiplinePaid || !map.sumpfZiplineLever || !map.sumpfZiplineCooldown
                || *map.sumpfZiplineCooldown || !*map.sumpfZiplineSwitchMs || *map.sumpfZiplineSwitchMs > kTrapSwitchMoveMs))
                return false;
            if (map.sumpfZiplinePaid && !map.sumpfZiplineSwitchMs && !*map.sumpfZiplineCooldown)
                return false;
            if (map.sumpfZiplineUpper && !map.sumpfZiplinePaid && map.sumpfZiplineCooldown != 0u)
                return false;
            if (map.sumpfZiplineLever && (capture.map != "zombie_cod5_sumpf"
                || !((map.sumpfZiplinePaid && !map.sumpfZiplineUpper)
                    || (map.sumpfZiplineRide && map.sumpfZiplineRide->toLower))))
                return false;
            if (map.sumpfZiplineRide)
            {
                const auto &ride = *map.sumpfZiplineRide;
                if (capture.map != "zombie_cod5_sumpf" || map.sumpfZiplineCooldown || map.sumpfZiplineUpper
                    || map.sumpfZiplinePaid || map.sumpfZiplineSwitchMs || !map.sumpfHuts || !(map.sumpfHuts->openedMask & 2)
                    || ride.nodeIndex >= kSumpfZipMaxNodes || ride.spotIndex >= 4)
                    return false;
                using enum SumpfZipPhase;
                const bool valid = [&]() {
                    switch (ride.phase)
                    {
                    case Engaging:
                        return ride.nodeIndex == 0 && !ride.waitTicks && ride.remainingMs >= 1
                            && ride.remainingMs <= kSumpfZipHandleMoveMs;
                    case Moving:
                        return ride.remainingMs >= 1 && ride.remainingMs <= kSumpfZipMaxStepMs && ride.waitTicks <= 10;
                    case StepWait:
                        return !ride.remainingMs && ride.waitTicks >= 1 && ride.waitTicks <= 10;
                    case Unlinking:
                        return !ride.remainingMs && ride.waitTicks >= 1 && ride.waitTicks <= kSumpfZipUnlinkTicks;
                    case Disengaging:
                        return !ride.riding && !ride.waitTicks && ride.remainingMs >= 1
                            && ride.remainingMs <= kSumpfZipHandleMoveMs;
                    }
                    return false;
                }();
                if (!valid)
                    return false;
            }
            if (map.sumpfFog)
            {
                const auto &fog = *map.sumpfFog;
                if (capture.map != "zombie_cod5_sumpf" || !ValidSumpfFogParams(fog.from) || !ValidSumpfFogParams(fog.to)
                    || fog.remainingMs > kMaximumSumpfFogBlendMs)
                    return false;
            }
            if (map.coastZiplines.size() > kMaximumCoastZiplines
                || (!map.coastZiplines.empty() && capture.map != "zombie_coast"))
                return false;
            for (auto it = map.coastZiplines.begin(); it != map.coastZiplines.end(); ++it)
                if (!SafeName(it->path) || !Finite(it->origin)
                    || (it != map.coastZiplines.begin() && std::prev(it)->path >= it->path))
                    return false;
            if (map.coastFlinger)
            {
                const auto &flinger = *map.coastFlinger;
                constexpr auto cueLead = kCoastFlingerLaunchTicks - kCoastFlingerWarningTicks;
                if (capture.map != "zombie_coast" || !capture.wave || capture.wave->powered != 1
                    || flinger.launchTicks > kCoastFlingerLaunchTicks
                    || flinger.warningTicks != (flinger.launchTicks > cueLead ? flinger.launchTicks - cueLead : 0))
                    return false;
            }
            if (map.coastPapSearchTicks && (capture.map != "zombie_coast" || !capture.wave || capture.wave->powered != 1
                || !*map.coastPapSearchTicks || *map.coastPapSearchTicks > kCoastPapMaxSearchTicks))
                return false;
            if (map.coastPapPreviousPond && (!map.coastPapSearchTicks || *map.coastPapPreviousPond >= kCoastPapPonds.size()))
                return false;
            if (map.coastWaterFreezeRatio)
            {
                const auto ratio = *map.coastWaterFreezeRatio;
                if (capture.map != "zombie_coast" || !std::isfinite(ratio)
                    || ratio < kCoastWaterFreezeMinimum || ratio > kCoastWaterFreezeMaximum
                    || std::abs(ratio - std::round(ratio / kCoastWaterFreezeStep) * kCoastWaterFreezeStep) > .00001f)
                    return false;
            }
            if (map.coastZiplineRide)
            {
                const auto &zr = *map.coastZiplineRide;
                if (capture.map != "zombie_coast" || !SafeName(zr.path) || zr.phase > CoastZiplinePhase::Cooldown
                    || !Finite(zr.vehicleOrigin) || !Finite(zr.vehicleAngles) || zr.remainingTicks > 100)
                    return false;
            }
            if (map.coastFlingerActive)
            {
                const auto &fa = *map.coastFlingerActive;
                if (capture.map != "zombie_coast" || !capture.wave || capture.wave->powered != 1
                    || fa.phase > CoastFlingerPhase::Closing || fa.remainingTicks > kCoastFlingerHoldOpenTicks
                    || fa.moveRemainingMs > 10000 || !std::isfinite(fa.flipperPitch) || std::abs(fa.flipperPitch) > 360.0f
                    || !Finite(fa.playerLaunchOrigin) || !Finite(fa.playerLaunchVel) || !Finite(fa.playerDestOrigin)
                    || (map.coastFlinger && map.coastFlinger->launchTicks))
                    return false;
            }
            if (map.coastPapLive)
            {
                const auto &pl = *map.coastPapLive;
                if (capture.map != "zombie_coast" || !capture.wave || capture.wave->powered != 1
                    || map.coastPapSearchTicks || pl.phase > CoastPapPhase::Sinking || pl.pond >= kCoastPapPonds.size()
                    || (pl.previousPond && (*pl.previousPond >= kCoastPapPonds.size() || *pl.previousPond == pl.pond))
                    || pl.remainingTicks > kCoastPapActiveTicks || pl.moveRemainingMs > kCoastPapMoveMs
                    || !Finite(pl.machineOrigin) || !Finite(pl.machineAngles) || !Finite(pl.debrisOrigin)
                    || pl.debrisMoveRemainingMs > kCoastPapDebrisMoveMs)
                    return false;
            }
            if (map.coastEnvironment)
            {
                const auto &env = *map.coastEnvironment;
                if (capture.map != "zombie_coast" || env.blizzardStep > 12 || env.blizzardSubStep > 2
                    || env.blizzardRemainingTicks > kCoastBlizzardClearTicks
                    || env.playerWaterMs > kCoastWaterFreezeMs + 5000)
                    return false;
            }
            if (map.coastDirector)
            {
                const auto &cd = *map.coastDirector;
                if (capture.map != "zombie_coast" || cd.phase > CoastDirectorPhase::AwayTimed
                    || !Finite(cd.origin) || !Finite(cd.angles)
                    || cd.dmgTaken < 0 || cd.dmgTaken > kCoastDirectorMaxDamage
                    || cd.maxDamageTaken <= 0 || cd.maxDamageTaken > kCoastDirectorMaxDamage * 4
                    || (cd.healthState != "pristine" && cd.healthState != "full"
                        && cd.healthState != "damage_one" && cd.healthState != "damage_two")
                    || cd.vr11CalmRemainingMs > 600000 || cd.groundHitCooldownMs > 10000
                    || cd.buffCooldownMs > 120000 || cd.awayRoundsRemaining > 3
                    || cd.awayWaitTicks > kCoastDirectorMaxAwayTicks || cd.maxAmmoRound > 1000
                    || cd.maxAmmoChance < 0 || cd.maxAmmoChance > 100)
                    return false;
            }
            if (map.coastEgg)
            {
                const auto &ce = *map.coastEgg;
                if (capture.map != "zombie_coast" || ce.phase > CoastEggPhase::Complete
                    || ce.introLinesPlayed > 3 || ce.fuseSpotIndex >= 16 || ce.generatorMask > 0xFu
                    || ce.wheelSpot >= 6 || ce.portLeverSpot >= 5 || ce.starboardLeverSpot >= 5
                    || ce.phaseWaitTicks > 6000
                    || ce.climbRemainingMs > kCoastEggClimbMs || ce.sacrificeEssance < 0
                    || ce.sacrificeEssance > 50000 || !Finite(ce.sacrificeOrigin)
                    || (ce.fuseCarried && ce.vrilCarried))
                    return false;
            }
            if (map.shangPapIdle)
            {
                const auto &pap = *map.shangPapIdle;
                auto ranks = pap.requiredPlayers;
                std::ranges::sort(ranks);
                if (capture.map != "zombie_temple" || map.shangPapLive
                    || !capture.wave || capture.wave->powered != 1 || world.shangSwitchMask != 3
                    || ranks != std::array{1u, 2u, 3u, 4u}
                    || std::ranges::any_of(pap.pollTicks, [](unsigned ticks) { return !ticks || ticks > kShangPapPollTicks; }))
                    return false;
            }
            if (map.shangPerkLayout)
            {
                constexpr std::array<std::string_view, kShangRandomPerkCount> expectedPerks{
                    "specialty_armorvest", "specialty_deadshot", "specialty_fastreload",
                    "specialty_flakjacket", "specialty_longersprint", "specialty_rof",
                };
                if (capture.map != "zombie_temple")
                    return fail("world_shang_perk_layout_map");
                auto sorted = map.shangPerkLayout->slotPerks;
                std::ranges::sort(sorted);
                for (std::size_t i = 0; i < expectedPerks.size(); ++i)
                    if (sorted[i] != expectedPerks[i])
                        return fail("world_shang_perk_layout");
            }
            if (map.shangPowerCircuit)
            {
                const auto &pc = *map.shangPowerCircuit;
                const unsigned pulledMask = (pc.leftPulled ? 1u : 0u) | (pc.rightPulled ? 2u : 0u);
                if (capture.map != "zombie_temple"
                    || (!pc.leftPulled && pc.leftDone) || (!pc.rightPulled && pc.rightDone)
                    || (pc.powerOn && (!pc.leftDone || !pc.rightDone))
                    || pc.leftWheelDelayTicks > 120 || pc.rightWheelDelayTicks > 120 || pc.powerOnDelayTicks > 40
                    || (world.shangSwitchMask && *world.shangSwitchMask != pulledMask))
                    return fail("world_shang_power_circuit");
            }
            if (map.shangPapLive)
            {
                const auto &pl = *map.shangPapLive;
                auto ranks = pl.requiredPlayers;
                std::ranges::sort(ranks);
                if (capture.map != "zombie_temple" || map.shangPapIdle
                    || !capture.wave || capture.wave->powered != 1
                    || pl.phase > ShangPapPhase::Closing || pl.spinnerMask > 0xFu
                    || pl.platesActiveMask > 0xFu || pl.remainingTicks > kShangPapActiveTicks + 200
                    || pl.timerProgressMs > 65000 || ranks != std::array{1u, 2u, 3u, 4u})
                    return fail("world_shang_pap_live");
            }
            if (map.shangMinecart)
            {
                const auto &mc = *map.shangMinecart;
                if (capture.map != "zombie_temple" || mc.phase > ShangMinecartPhase::Returning
                    || mc.remainingTicks > 600 || !Finite(mc.vehicleOrigin) || !Finite(mc.vehicleAngles))
                    return fail("world_shang_minecart");
            }
            if (map.shangWaterAndTraps)
            {
                const auto &wt = *map.shangWaterAndTraps;
                if (capture.map != "zombie_temple" || wt.activeSpearTraps.size() > kShangMaxSpearTraps
                    || wt.waterfallRemainingTicks > kShangWaterfallActiveTicks
                    || wt.waterfallSwitchMs > kWaterfallSwitchMoveMs)
                    return fail("world_shang_water_traps");
                for (std::size_t i = 0; i < wt.geysers.size(); ++i)
                {
                    const auto &g = wt.geysers[i];
                    const std::string_view expectedName = i == 0 ? "start_geyser" : "minecart_geyser";
                    if (g.name != expectedName || g.remainingTicks > kShangGeyserActiveTicks
                        || !Finite(g.playerLaunchOrigin) || !Finite(g.playerLaunchVel)
                        || g.playerLaunchRemainingMs > 10000)
                        return fail("world_shang_geyser");
                }
                if (wt.maze.pathIndex < -1 || wt.maze.pathIndex >= static_cast<int>(kShangMaxMazePaths)
                    || wt.maze.lastStart < -1 || wt.maze.lastStart >= 15
                    || wt.maze.lastEnd < -1 || wt.maze.lastEnd >= 15
                    || wt.maze.collapseRemainingTicks > kShangMazeCollapseTicks
                    || wt.maze.endResetWaitTicks > kShangMazeResetTicks
                    || wt.maze.activeCellMask > 0x7FFFu)
                    return fail("world_shang_maze");
                for (const auto &trap : wt.activeSpearTraps)
                {
                    if (!Finite(trap.origin) || trap.cycleIndex >= 3 || trap.remainingTicks > kShangSpearCycleTicks)
                        return fail("world_shang_spear");
                }
            }
            if (map.shangEncounters)
            {
                const auto &se = *map.shangEncounters;
                if (capture.map != "zombie_temple"
                    || se.zombiesLeftBeforeNapalmSpawn < 0 || se.zombiesLeftBeforeNapalmSpawn > 10000
                    || se.zombiesLeftBeforeSonicSpawn < 0 || se.zombiesLeftBeforeSonicSpawn > 10000
                    || se.globalSonicScreamCooldownMs > 30000
                    || se.monkeyEscapeCount > 10000 || se.monkeyEscapeWithPowerupCount > se.monkeyEscapeCount
                    || se.monkeys.size() > kShangMaxMonkeys || se.firePatches.size() > kShangMaxFirePatches)
                    return fail("world_shang_encounters");
                if (se.napalm)
                {
                    const auto &n = *se.napalm;
                    if (!Finite(n.origin) || !Finite(n.angles) || n.maxHealth <= 0
                        || n.health <= 0 || n.health > n.maxHealth
                        || n.wetRemainingMs > 10000 || n.canExplodeRemainingMs > 5000)
                        return fail("world_shang_napalm");
                }
                if (se.sonic)
                {
                    const auto &s = *se.sonic;
                    if (!Finite(s.origin) || !Finite(s.angles) || s.maxHealth <= 0
                        || s.health <= 0 || s.health > s.maxHealth || s.screamCooldownMs > 30000)
                        return fail("world_shang_sonic");
                }
                for (const auto &m : se.monkeys)
                {
                    if (!Finite(m.origin) || !Finite(m.angles) || m.health <= 0 || m.health > 100000
                        || m.phase > ShangMonkeyPhase::Escaping
                        || m.endTimeRemainingMs > kShangMonkeyTimeoutMs + 5000
                        || m.attackRemainingMs > 30000 || !SafeName(m.stolenPowerup, true)
                        || m.powerupCycleTicks > 40)
                        return fail("world_shang_monkey");
                }
                for (const auto &fp : se.firePatches)
                {
                    if (!Finite(fp.origin) || !fp.remainingTicks || fp.remainingTicks > kShangFirePatchTicks
                        || !fp.radius || fp.radius > 512)
                        return fail("world_shang_fire_patch");
                }
            }
            if (map.fivePreviousThiefRound)
            {
                const int previous = *map.fivePreviousThiefRound;
                const bool activeThiefRound = capture.wave && capture.wave->specialRound
                    && capture.wave->specialRound->kind == SpecialRoundKind::Thief;
                if (capture.map != "zombie_pentagon" || !capture.wave || capture.wave->powered != 1
                    || previous < 1 || (!activeThiefRound && previous == capture.round)
                    || !capture.wave->nextSpecialRounds[kFiveThiefScheduleIndex]
                    || previous > *capture.wave->nextSpecialRounds[kFiveThiefScheduleIndex]
                    || *capture.wave->nextSpecialRounds[kFiveThiefScheduleIndex] <= capture.round)
                    return fail("world_five_thief");
            }
            if (map.ascensionMonkeyPreviousRound)
            {
                if (capture.map != "zombie_cosmodrome" || !capture.wave || !capture.wave->powered)
                    return false;
                const auto previous = *map.ascensionMonkeyPreviousRound;
                const auto next = capture.wave->nextSpecialRounds[kAscensionMonkeyScheduleIndex];
                const bool activeMonkeyRound = capture.wave->specialRound
                    && capture.wave->specialRound->kind == SpecialRoundKind::Monkey;
                if (previous == 0 ? (*capture.wave->powered != 0 || next.has_value())
                    : (*capture.wave->powered != 1 || !next || *next <= capture.round
                        || (!activeMonkeyRound && previous == static_cast<unsigned>(capture.round))
                        || previous > static_cast<unsigned>(*next)))
                    return false;
            }
            if (map.fiveDefcon)
            {
                const auto &clock = *map.fiveDefcon;
                if (capture.map != "zombie_pentagon" || !capture.wave || capture.wave->powered != 1
                    || clock.stage < 1 || clock.stage > 5
                    || clock.hideawayPhase > FiveHideawayPhase::Closing
                    || clock.doorPhase > FivePackDoorPhase::PostResetCheck)
                    return false;
                const bool validHideaway = [&]() {
                    using enum FiveHideawayPhase;
                    switch (clock.hideawayPhase)
                    {
                    case Closed:
                        return !clock.hideawayTicks && !clock.hideawayMoveMs;
                    case Opening:
                        return !clock.hideawayTicks && clock.hideawayMoveMs >= 1 && clock.hideawayMoveMs <= kFiveHideawayMoveMs;
                    case OpenWait:
                        return clock.hideawayTicks >= 1 && clock.hideawayTicks <= kFiveHideawayTicks && !clock.hideawayMoveMs;
                    case WaitingPapUse:
                        return !clock.hideawayTicks && !clock.hideawayMoveMs && clock.packMachineInUse;
                    case Closing:
                        return !clock.hideawayTicks && clock.hideawayMoveMs >= 1 && clock.hideawayMoveMs <= kFiveHideawayMoveMs
                            && !clock.packMachineInUse;
                    }
                    return false;
                }();
                const bool validDoor = [&]() {
                    using enum FivePackDoorPhase;
                    switch (clock.doorPhase)
                    {
                    case Closed:
                        return !clock.doorMoveMs && !clock.postResetTicks;
                    case Opening:
                        return clock.doorMoveMs >= 1 && clock.doorMoveMs <= kFivePackDoorOpenMs && !clock.postResetTicks;
                    case OpenOccupied:
                        return !clock.doorMoveMs && !clock.postResetTicks && clock.roomOccupied;
                    case Closing:
                        return clock.doorMoveMs >= 1 && clock.doorMoveMs <= kFivePackDoorCloseMs && !clock.postResetTicks;
                    case PostResetCheck:
                        return !clock.doorMoveMs && clock.postResetTicks >= 1
                            && clock.postResetTicks <= kFiveDefconPostResetTicks && clock.stage == 1 && !clock.countdownTicks;
                    }
                    return false;
                }();
                if (!validHideaway || !validDoor)
                    return fail("world_five_defcon_phase");
                if (clock.stage == 1)
                {
                    if (clock.countdownTicks || (!world.defconSwitches.empty()
                        && clock.doorPhase == FivePackDoorPhase::Closed && !clock.roomOccupied && !clock.bonfireReset
                        && !clock.postResetTicks))
                        return fail("world_five_defcon_stage1");
                }
                else
                {
                    if (world.defconSwitches.size() != 4 || !clock.countdownTicks || clock.countdownTicks > kFiveDefconIntervalTicks)
                        return fail("world_five_defcon_countdown");
                    if (clock.hideawayPhase == FiveHideawayPhase::OpenWait
                        && clock.doorPhase == FivePackDoorPhase::Closed
                        && !clock.roomOccupied && !clock.packMachineInUse && !clock.bonfireReset
                        && clock.hideawayTicks <= (clock.stage - 2) * kFiveDefconIntervalTicks + clock.countdownTicks)
                        return fail("world_five_defcon_hideaway");
                }
            }
            if (map.fiveBatteries)
            {
                const auto &parts = *map.fiveBatteries;
                const auto &first = parts.installed[0];
                const auto &second = parts.installed[1];
                if (capture.map != "zombie_pentagon" || (first.empty() && second.empty() && parts.carried.empty())
                    || !SafeName(first, true) || !SafeName(second, true) || !SafeName(parts.carried, true)
                    || (!first.empty() && (first == second || first == parts.carried))
                    || (!second.empty() && second == parts.carried))
                    return false;
                for (unsigned i = 0; i < parts.covers.size(); ++i)
                {
                    const auto &c = parts.covers[i];
                    if (c.phase > FiveCoverPhase::Rotating)
                        return false;
                    if (c.phase == FiveCoverPhase::None)
                    {
                        if (c.remainingMs || c.origin != Vector{} || c.angles != Vector{} || c.targetRoll != 0.0f)
                            return false;
                    }
                    else
                    {
                        const unsigned maxMs = c.phase == FiveCoverPhase::MovingUp
                            ? kFiveBatteryCoverMoveMs : kFiveBatteryCoverRollMs;
                        if (parts.installed[i].empty() || !c.remainingMs || c.remainingMs > maxMs
                            || !Finite(c.origin) || !Finite(c.angles) || !std::isfinite(c.targetRoll))
                            return false;
                    }
                }
            }
            if (map.nachtBarrels.size() > kMaximumNachtBarrels || (!map.nachtBarrels.empty() && capture.map != "zombie_cod5_prototype"))
                return false;
            for (auto barrel = map.nachtBarrels.begin(); barrel != map.nachtBarrels.end(); ++barrel)
            {
                if (!Finite(barrel->authoredOrigin) || !Finite(barrel->origin) || !Finite(barrel->angles)
                    || std::hypot(barrel->origin[0] - barrel->authoredOrigin[0], barrel->origin[1] - barrel->authoredOrigin[1],
                        barrel->origin[2] - barrel->authoredOrigin[2]) > 90.f
                    || (barrel->clipOrigin && !Finite(*barrel->clipOrigin))
                    || std::find_if(map.nachtBarrels.begin(), barrel, [&](const auto &prior) {
                        return barrel->authoredOrigin == prior.authoredOrigin
                            || (barrel->clipOrigin && barrel->clipOrigin == prior.clipOrigin);
                    }) != barrel)
                    return false;
                if (barrel->burn && (!std::isfinite(barrel->burn->damage) || barrel->burn->damage <= 0
                    || barrel->burn->damage > kMaximumNachtBarrelDamage
                    || !barrel->burn->fusePhase || barrel->burn->fusePhase > kNachtBarrelFusePhases
                    || barrel->burn->attacker > NachtBarrelAttacker::Barrel || barrel->origin != barrel->authoredOrigin))
                    return false;
                if (barrel->stagger && (!barrel->stagger->remainingTicks || barrel->stagger->remainingTicks > kMaximumNachtBarrelStaggerTicks
                    || !std::isfinite(barrel->stagger->pendingDamage) || barrel->stagger->pendingDamage <= 0
                    || barrel->stagger->pendingDamage > kMaximumNachtBarrelDamage
                    || barrel->stagger->attacker > NachtBarrelAttacker::Barrel || barrel->origin != barrel->authoredOrigin))
                    return false;
            }
            if (map.coastStairs.size() > kMaximumCoastStairs || (!map.coastStairs.empty() && capture.map != "zombie_coast"))
                return false;
            for (auto stair = map.coastStairs.begin(); stair != map.coastStairs.end(); ++stair)
                if (!SafeName(stair->target) || !Finite(stair->triggerOrigin)
                    || std::find_if(map.coastStairs.begin(), stair, [&](const auto &other) { return other.target == stair->target; }) != stair)
                    return false;
        }
        if (world.blades.size() > kMaximumBlades || world.flyingBlades.size() > kMaximumBlades - world.blades.size()
            || world.attachedBlades.size() > kMaximumBlades - world.blades.size() - world.flyingBlades.size()
            || (world.bladesUnsettled && !world.blades.empty()))
            return false;
        for (const auto &blade : world.blades)
            if (!IsStockBlade(blade.weapon) || !Finite(blade.origin) || !Finite(blade.angles)
                || !Finite(blade.pickupOrigin) || !Finite(blade.pickupAngles)
                || std::ranges::find(capture.weapons, blade.weapon, &Weapon::name) == capture.weapons.end())
                return false;
        for (const auto &blade : world.flyingBlades)
            if (!IsStockBlade(blade.weapon) || !Finite(blade.origin) || !Finite(blade.angles)
                || !Finite(blade.velocity) || blade.remainingMs > 120000
                || std::ranges::find(capture.weapons, blade.weapon, &Weapon::name) == capture.weapons.end())
                return false;
        for (const auto &blade : world.attachedBlades)
            if (!IsStockBlade(blade.weapon) || !Finite(blade.relativeOrigin) || !Finite(blade.relativeAngles)
                || blade.boneIndex > 255 || blade.stickTimeMs < 0 || blade.stickTimeMs > 60000
                || (blade.actorClassname != "actor_zombie" && blade.actorClassname != "actor_dog" && blade.actorClassname != "actor_crawler")
                || (blade.actorBindingKnown && (blade.actorIndex >= capture.actors.size()
                    || !SafeName(blade.boneName) || capture.actors[blade.actorIndex].className != blade.actorClassname))
                || std::ranges::find(capture.weapons, blade.weapon, &Weapon::name) == capture.weapons.end())
                return false;
        if (world.settledMines.size() > kMaximumPlantedMines
            || world.flyingMines.size() > kMaximumPlantedMines - world.settledMines.size()
            || (world.plantedMines && (!world.settledMines.empty() || !world.flyingMines.empty())))
            return false;
        for (const auto &mine : world.settledMines)
            if ((mine.weapon != "claymore_zm" && mine.weapon != "spikemore_zm" && mine.weapon != "mine_bouncing_betty")
                || !Finite(mine.origin)
                || !Finite(mine.angles) || mine.fuseMs < 500 || mine.fuseMs > 60000 || mine.modelVariant > 255
                || !capture.player || !capture.player->equipment || capture.player->equipment->mine != mine.weapon)
                return false;
        for (const auto &mine : world.flyingMines)
            if ((mine.weapon != "claymore_zm" && mine.weapon != "spikemore_zm" && mine.weapon != "mine_bouncing_betty")
                || !Finite(mine.origin)
                || !Finite(mine.angles) || !Finite(mine.velocity)
                || mine.fuseMs < 500 || mine.fuseMs > 60000 || mine.modelVariant > 255
                || !capture.player || !capture.player->equipment || capture.player->equipment->mine != mine.weapon)
                return false;
        if (world.fireSale && (!world.powerupsMeasured || world.powerupsIdle || !world.boxLayout || !world.settledBox
            || !world.fireSale->gameTicks || world.fireSale->gameTicks > kSalePollTicks
            || !(world.fireSale->hudSeconds > 0 && world.fireSale->hudSeconds <= 30)))
            return fail("world_fire_sale");
        if (world.bonfireSale)
        {
            const auto &timer = world.bonfireSale->countdown;
            if (capture.map != "zombie_pentagon" || !world.powerupsMeasured || world.powerupsIdle
                || !capture.wave || capture.wave->powered != 1 || world.defconSwitches.size() != 4
                || (world.mapMechanics && world.mapMechanics->fiveDefcon)
                || !timer.gameTicks || timer.gameTicks > kSalePollTicks
                || !(timer.hudSeconds > 0 && timer.hudSeconds <= 30))
                return fail("world_bonfire_sale");
        }
        for (const auto &timer : world.powerupTimers)
            if (timer && (world.powerupsIdle || !timer->gameTicks || timer->gameTicks > 600
                || !(timer->hudSeconds >= 0 && timer->hudSeconds <= 30.001f)))
                return fail("world_powerup_timers");
        if (world.shangSwitchMask)
        {
            const int expectedPowered = world.mapMechanics && world.mapMechanics->shangPowerCircuit
                ? static_cast<int>(world.mapMechanics->shangPowerCircuit->powerOn)
                : static_cast<int>(*world.shangSwitchMask == 3);
            if (capture.map != "zombie_temple" || *world.shangSwitchMask > 3
                || !capture.wave || capture.wave->powered != expectedPowered)
                return false;
        }
        if (!world.defconSwitches.empty() && (capture.map != "zombie_pentagon" || world.defconSwitches.size() > 4
            || !capture.wave || capture.wave->powered != 1))
            return fail("world_five_switches");
        for (auto it = world.defconSwitches.begin(); it != world.defconSwitches.end(); ++it)
            if (!SafeName(it->target) || !Finite(it->origin) || std::find(world.defconSwitches.begin(), it, *it) != it)
                return false;
        if (world.weaponCabinet)
        {
            const auto &cabinet = *world.weaponCabinet;
            if (capture.map != "zombie_cod5_prototype" || !SafeName(cabinet.target) || !SafeName(cabinet.weapon)
                || !Finite(cabinet.triggerOrigin) || !std::ranges::all_of(cabinet.doorAngles, Finite))
                return false;
        }
        if (world.revealedWallBuys.size() > 64)
            return false;
        for (auto it = world.revealedWallBuys.begin(); it != world.revealedWallBuys.end(); ++it)
            if (!SafeName(it->target) || !SafeName(it->weapon) || !Finite(it->triggerOrigin)
                || !Finite(it->modelOrigin) || !Finite(it->modelAngles)
                || it->kind > WallBuyKind::Spikemore
                || (!it->revealed && !it->hacked)
                || (it->hacked && (capture.map != "zombie_moon" || it->kind != WallBuyKind::Weapon))
                || (it->slide && (!it->revealed || it->kind != WallBuyKind::Weapon))
                || (it->hackRoll && (!it->hacked || !Finite(it->hackRoll->angles)
                    || !it->hackRoll->remainingMs || it->hackRoll->remainingMs > kMaximumWallHackRollMs))
                || (it->kind == WallBuyKind::Bowie && it->weapon != "bowie_knife_zm")
                || (it->kind == WallBuyKind::Sickle && it->weapon != "sickle_knife_zm")
                || (it->kind == WallBuyKind::Claymore && it->weapon != "claymore_zm")
                || (it->kind == WallBuyKind::Spikemore && it->weapon != "spikemore_zm")
                || (it->kind == WallBuyKind::Weapon && (it->weapon == "bowie_knife_zm" || it->weapon == "sickle_knife_zm"))
                || std::any_of(world.revealedWallBuys.begin(), it, [&](const WallBuy &prior) {
                    return prior.target == it->target && prior.triggerOrigin == it->triggerOrigin;
                }))
                return false;
            else if (it->slide)
            {
                const auto &slide = *it->slide;
                const auto x = slide.origin[0] - it->modelOrigin[0];
                const auto y = slide.origin[1] - it->modelOrigin[1];
                if (!Finite(slide.origin) || !slide.remainingMs || slide.remainingMs > 1000
                    || slide.origin[2] != it->modelOrigin[2] || x * x + y * y > 64.2f)
                    return false;
            }
        if (world.progression)
        {
            const auto &steps = *world.progression;
            if (steps.size() > kMaximumBlockers + 2)
                return false;
            for (auto it = steps.begin(); it != steps.end(); ++it)
            {
                if ((it->action != WorldAction::Power && it->action != WorldAction::Door
                        && it->action != WorldAction::Debris && it->action != WorldAction::Airlock)
                    || !SafeName(it->target) || std::find(steps.begin(), it, *it) != it)
                    return false;
            }
        }
        if (world.activeZones)
        {
            const auto &zones = *world.activeZones;
            if (zones.size() > maximumZones || !std::ranges::is_sorted(zones)
                || std::adjacent_find(zones.begin(), zones.end()) != zones.end()
                || !std::ranges::all_of(zones, [](const auto &name) { return SafeName(name); }))
                return false;
        }
        if (world.bossController && !IsValidBossController(*world.bossController, capture.map))
            return fail("world_boss");
        if (world.liveOrdnance.size() > kMaximumLiveOrdnance)
            return fail("world_live_ordnance_count");
        for (const auto &ord : world.liveOrdnance)
        {
            if (ord.kind > LiveOrdnanceKind::QuantumBomb || !SafeName(ord.weapon)
                || !Finite(ord.origin) || !Finite(ord.angles) || !Finite(ord.velocity)
                || !ord.remainingMs || ord.remainingMs > 60000 || ord.modelVariant > 255
                || ord.clusterRemaining > 3 || ord.clusterWaitMs > 1000
                || (ord.poiActive && ord.kind != LiveOrdnanceKind::MonkeyBomb
                    && ord.kind != LiveOrdnanceKind::GerschDevice))
                return fail("world_live_ordnance");
        }
        if (world.activePackAPunch)
        {
            const auto &pap = *world.activePackAPunch;
            if (pap.phase > PackAPunchPhase::Offering || !SafeName(pap.baseWeapon)
                || !SafeName(pap.upgradeWeapon) || !Finite(pap.triggerOrigin)
                || !pap.remainingMs || pap.remainingMs > kPackAPunchTimeoutMs)
                return fail("world_active_pap");
        }
        if (world.activeBlockers.size() > kMaximumActiveBlockers)
            return fail("world_active_blockers_count");
        for (const auto &blk : world.activeBlockers)
        {
            if (blk.kind > ActiveBlockerKind::Airlock || !SafeName(blk.target)
                || !blk.remainingMs || blk.remainingMs > 60000)
                return fail("world_active_blocker");
        }
    }
    if (std::ranges::count_if(capture.actors, [](const Actor &actor) {
        return actor.runtime && actor.runtime->action && actor.runtime->action->meleeClaim;
    }) > 1)
        return fail("actors_melee");
    for (const Actor &actor : capture.actors)
    {
        if (!SafeName(actor.className) || actor.health <= 0 || !Finite(actor.origin) || !Finite(actor.angles)
            || (actor.damageTaken && *actor.damageTaken < 0)
            || (actor.damageLimit && *actor.damageLimit <= 0) || !SafeName(actor.healthState, true))
            return fail("actor_base");
        if (!actor.runtime)
            continue;
        const auto &runtime = *actor.runtime;
        if (runtime.failsafe && (!runtime.failsafe->remainingTicks || runtime.failsafe->remainingTicks > kActorFailsafeTicks
            || !Finite(runtime.failsafe->previousOrigin) || runtime.failsafe->boardAgeMs >= kActorRecentBoardMs))
            return fail("actor_failsafe");
        if (runtime.animation)
        {
            const auto &anim = *runtime.animation;
            if (!SafeName(anim.set) || !IsStockActorGait(anim.gait)
                || (anim.originalSpeed != "walk" && anim.originalSpeed != "run" && anim.originalSpeed != "sprint")
                || anim.deathIndex.has_value() != (anim.deathCount != 0) || anim.deathCount > kMaximumActorDeathClips
                || (anim.deathIndex && *anim.deathIndex >= anim.deathCount)
                || (anim.gaitPhase && (!std::isfinite(*anim.gaitPhase) || *anim.gaitPhase < 0 || *anim.gaitPhase >= 1)))
                return fail("actor_anim");
        }
        if (runtime.motion && !IsValidActorMotion(*runtime.motion))
            return fail("actor_motion");
        if (runtime.appearance && !IsValidActorAppearance(*runtime.appearance))
            return fail("actor_appear");
        if (runtime.action && (!IsValidActorAction(*runtime.action) || !runtime.appearance || !runtime.motion
            || (runtime.action->meleeMs && !runtime.motion->targetsPlayer)
            || (runtime.animation && runtime.animation->gaitPhase)))
            return fail("actor_action");
        if (runtime.bleed)
        {
            const auto &bleed = *runtime.bleed;
            if (!bleed.remainingTicks || bleed.remainingTicks > 25 || !std::isfinite(bleed.damage)
                || bleed.damage <= 0 || bleed.damage > 1.0e7f || !SafeName(bleed.mod, true)
                || !runtime.appearance || !runtime.appearance->headGibbed)
                return fail("actor_bleed");
        }
        if (runtime.elemental)
        {
            const auto &elem = *runtime.elemental;
            if ((elem.fireTicks && elem.electricTicks) || elem.fireTicks > 245 || elem.electricTicks > 245
                || elem.freezeDamage < 0 || elem.freezeDamage >= runtime.maxHealth
                || (!elem.fireTicks && !elem.electricTicks && !elem.freezeDamage))
                return fail("actor_elem");
        }
        if (static_cast<unsigned>(runtime.dog.has_value()) + static_cast<unsigned>(runtime.quad.has_value())
                + static_cast<unsigned>(runtime.thief.has_value()) > 1)
            return fail("actor_multi_kind");
        if (runtime.dog && (actor.className != "actor_zombie_dog" || !IsValidActorDog(*runtime.dog)))
            return fail("actor_dog");
        if (runtime.quad && actor.className != "actor_zombie_quad")
            return fail("actor_quad");
        if (runtime.thief && (actor.className != "actor_zombie_electrician" || !IsValidActorThief(*runtime.thief, capture.map)))
            return fail("actor_thief");
        if (!actor.className.starts_with("actor_") || runtime.maxHealth < actor.health
            || !SafeName(runtime.spawner.name) || !SafeName(runtime.spawner.target, true) || !Finite(runtime.spawner.origin)
            || (runtime.speed != "walk" && runtime.speed != "run" && runtime.speed != "sprint"))
            return fail("actor_spawner");
    }
    return true;
}

bool Valid(const Capture &capture)
{
    return ValidInternal(capture, nullptr);
}

void WriteVector(std::ostream &out, const char *name, const Vector &values)
{
    out << name << ' ' << values[0] << ' ' << values[1] << ' ' << values[2] << '\n';
}

template <typename... T>
bool ReadField(std::istream &input, const char *expected, T &&...values)
{
    std::string tag;
    return bool(input >> tag) && tag == expected && bool((input >> ... >> values));
}

template <typename T>
bool ReadOptional(std::istream &input, const char *name, std::optional<T> &result)
{
    std::string text;
    if (!ReadField(input, name, text))
        return false;
    if (text == "-")
        return true;
    std::conditional_t<std::is_same_v<T, bool>, unsigned, T> value;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size())
        return false;
    if constexpr (std::is_same_v<T, bool>)
        if (value > 1)
            return false;
    result = static_cast<T>(value);
    return true;
}

template <typename T>
void WriteOptional(std::ostream &out, const char *name, const std::optional<T> &value)
{
    out << name << ' ';
    if (value)
        out << *value;
    else
        out << '-';
    out << '\n';
}

void WriteProvider(std::ostream &out, std::string_view name, const auto &write, unsigned version = 1)
{
    std::ostringstream section;
    section.imbue(std::locale::classic());
    section << std::setprecision(std::numeric_limits<float>::max_digits10);
    write(section);
    const auto bytes = section.str();
    out << "provider " << name << ' ' << version << ' ' << bytes.size() << '\n' << bytes;
}

bool ReadVersionedProvider(std::istream &input, std::string_view expected, bool &unknown, const auto &read,
    unsigned maxVersion, std::size_t limit)
{
    std::string name;
    unsigned version;
    std::size_t size;
    if (!ReadField(input, "provider", name, version, size) || name != expected
        || !version || size > limit || input.get() != '\n')
        return false;
    std::string bytes(size, '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size)))
        return false;
    if (version > maxVersion)
    {
        unknown = true;
        return true;
    }
    std::istringstream section{std::move(bytes)};
    section.imbue(std::locale::classic());
    return read(section, version) && (section >> std::ws).peek() == std::char_traits<char>::eof();
}

bool ReadProvider(std::istream &input, std::string_view expected, bool &unknown, const auto &read,
    std::size_t limit = maxProviderBytes)
{
    return ReadVersionedProvider(input, expected, unknown, [&](auto &section, unsigned) { return read(section); }, 1, limit);
}

void WriteWorldProviders(std::ostream &out, std::string_view map, const WorldRuntime &world)
{
    const bool extendedTraps = std::ranges::any_of(world.coolingTraps, [&](const CoolingTrap &trap) {
        return trap.switchPhase != TrapSwitchPhase::Settled || trap.switchMs != 0
            || trap.type == "sumpf_electric" || (trap.type == "auto_turret" && map != "zombie_theater");
    });
    const bool hasWaterfall = std::ranges::any_of(world.coolingTraps, [](const CoolingTrap &trap) {
        return trap.type == "shang_waterfall";
    });
    const unsigned trapVersion = extendedTraps ? 3u : hasWaterfall ? 2u : 1u;
    WriteProvider(out, "trap_cooldowns", [&](auto &section) {
        section << "traps " << world.coolingTraps.size() << ' ' << world.trapsUnsettled << '\n';
        for (const auto &trap : world.coolingTraps)
        {
            section << "trap_cooldown " << trap.target << ' ' << trap.type << ' ' << trap.waitTicks << ' ' << trap.active << '\n';
            WriteVector(section, "trap_origin", trap.origin);
            if (trapVersion >= 3)
                section << "trap_switch " << static_cast<unsigned>(trap.switchPhase) << ' ' << trap.switchMs << '\n';
        }
    }, trapVersion);
    const bool audioV6 = world.mapAudio && (world.mapAudio->sumpfPhoneTransition
        || !world.mapAudio->sumpfRadioCues.empty() || !world.mapAudio->sumpfRadioAudio.empty());
    const bool audioV5 = world.mapAudio && !world.mapAudio->factoryFlytrapAudio.empty();
    const bool audioV4 = world.mapAudio && (world.mapAudio->nachtRadioPlayedMs || world.mapAudio->nachtRadioCooldownTicks
        || world.mapAudio->moonEightBitMask);
    const bool audioV3 = world.mapAudio && (world.mapAudio->fivePhones || world.mapAudio->factoryMeteors
        || world.mapAudio->factoryPhonos || world.mapAudio->factoryRadios || world.mapAudio->eggSongTicks
        || world.mapAudio->musicState || world.mapAudio->musicRoundOverride
        || (world.mapAudio->nachtNextStation && map != "zombie_cod5_prototype"));
    const unsigned audioVersion = audioV6 ? 6u : audioV5 ? 5u : audioV4 ? 4u : audioV3 ? 3u
        : (world.mapAudio && world.mapAudio->nachtNextStation) ? 2u : 1u;
    WriteProvider(out, "audio_" + std::string(map), [&](auto &section) {
        section << "map_audio " << world.mapAudio.has_value() << '\n';
        if (!world.mapAudio)
            return;
        const auto &audio = *world.mapAudio;
        WriteOptional(section, "toilet_flushes", audio.toiletFlushes);
        const auto progress = [&](const char *field, const auto &state) {
            section << field << ' ' << (state ? state->count : 0) << '\n';
            if (state)
                for (const auto &position : state->used)
                    WriteVector(section, "used_at", position);
        };
        progress("meteor_progress", audio.meteors);
        progress("radio_progress", audio.radios);
        section << "sumpf_radios " << audio.sumpfRadios.has_value() << '\n';
        if (audio.sumpfRadios)
            section << "sumpf_radio_masks " << audio.sumpfRadios->used << ' ' << audio.sumpfRadios->loops << '\n';
        WriteOptional(section, "sumpf_phone", audio.sumpfPhone);
        progress("nacht_song", audio.nachtSong);
        if (audioVersion >= 3)
        {
            WriteOptional(section, "nacht_radio_station", audio.nachtNextStation);
            progress("five_phones", audio.fivePhones);
            progress("factory_meteors", audio.factoryMeteors);
            progress("factory_phonos", audio.factoryPhonos);
            WriteOptional(section, "factory_radios", audio.factoryRadios);
            WriteOptional(section, "egg_song_ticks", audio.eggSongTicks);
            section << "music_state " << (audio.musicState ? *audio.musicState : "-")
                << ' ' << audio.musicRoundOverride << '\n';
            if (audioVersion >= 4)
            {
                WriteOptional(section, "nacht_radio_played_ms", audio.nachtRadioPlayedMs);
                WriteOptional(section, "nacht_radio_cooldown", audio.nachtRadioCooldownTicks);
                if (map == "zombie_moon")
                    section << "moon_eight_bit " << audio.moonEightBitMask << '\n';
            }
            if (audioVersion >= 5)
            {
                section << "factory_flytrap_audio " << audio.factoryFlytrapAudio.size() << '\n';
                for (const auto &cue : audio.factoryFlytrapAudio)
                    section << "factory_flytrap_cue " << std::quoted(cue.alias) << ' ' << cue.playedMs << '\n';
            }
            if (audioVersion >= 6)
            {
                section << "sumpf_phone_transition " << audio.sumpfPhoneTransition.has_value() << '\n';
                if (audio.sumpfPhoneTransition)
                {
                    const auto &tr = *audio.sumpfPhoneTransition;
                    section << "sumpf_phone_state " << static_cast<unsigned>(tr.phase) << ' '
                        << tr.remainingTicks << ' ' << tr.playedMs << '\n';
                }
                section << "sumpf_radio_cues " << audio.sumpfRadioCues.size() << '\n';
                for (const auto &cue : audio.sumpfRadioCues)
                    section << "sumpf_radio_cue " << cue.group << ' ' << static_cast<unsigned>(cue.phase)
                        << ' ' << cue.remainingTicks << ' ' << cue.playedMs << '\n';
                section << "sumpf_radio_audio " << audio.sumpfRadioAudio.size() << '\n';
                for (const auto &cue : audio.sumpfRadioAudio)
                    section << "sumpf_radio_cue_audio " << std::quoted(cue.alias) << ' ' << cue.playedMs << '\n';
            }
        }
        else if (audio.nachtNextStation)
            section << "nacht_radio_station " << *audio.nachtNextStation << '\n';
    }, audioVersion);
    const unsigned bladeVersion = !world.flyingBlades.empty() || !world.attachedBlades.empty() ? 3u : 1u;
    WriteProvider(out, "ballistic_blades", [&](auto &section) {
        section << "blades " << world.blades.size() << ' ' << world.bladesUnsettled << '\n';
        for (const auto &blade : world.blades)
        {
            section << "blade_weapon " << blade.weapon << '\n';
            WriteVector(section, "blade_origin", blade.origin);
            WriteVector(section, "blade_angles", blade.angles);
            WriteVector(section, "blade_pickup_origin", blade.pickupOrigin);
            WriteVector(section, "blade_pickup_angles", blade.pickupAngles);
        }
        if (bladeVersion < 2)
            return;
        section << "flying_blades " << world.flyingBlades.size() << '\n';
        for (const auto &blade : world.flyingBlades)
        {
            section << "flying_blade_weapon " << blade.weapon << '\n';
            WriteVector(section, "flying_blade_origin", blade.origin);
            WriteVector(section, "flying_blade_angles", blade.angles);
            WriteVector(section, "flying_blade_velocity", blade.velocity);
            section << "flying_blade_remaining " << blade.remainingMs << ' ' << blade.gravity << '\n';
        }
        section << "attached_blades " << world.attachedBlades.size() << '\n';
        for (const auto &blade : world.attachedBlades)
        {
            section << "attached_blade_weapon " << blade.weapon << '\n';
            section << "attached_blade_actor " << blade.actorClassname << '\n';
            section << "attached_blade_bone " << blade.boneIndex << '\n';
            WriteVector(section, "attached_blade_rel_origin", blade.relativeOrigin);
            WriteVector(section, "attached_blade_rel_angles", blade.relativeAngles);
            section << "attached_blade_stick_time " << blade.stickTimeMs << '\n';
            section << "attached_blade_binding " << blade.actorIndex << ' ' << blade.boneName << ' '
                << blade.actorBindingKnown << '\n';
        }
    }, bladeVersion);
    const unsigned mineVersion = std::ranges::any_of(world.settledMines, &PlantedMine::activationPending) ? 3u
        : !world.flyingMines.empty() ? 2u : 1u;
    WriteProvider(out, "placeable_mines", [&](auto &section) {
        section << "planted " << world.plantedMines << '\n';
        section << "settled_mines " << world.settledMines.size() << '\n';
        for (const auto &mine : world.settledMines)
        {
            section << "mine " << mine.weapon << ' ' << mine.fuseMs << ' ' << mine.modelVariant << '\n';
            if (mineVersion >= 3)
                section << "mine_activation_pending " << mine.activationPending << '\n';
            WriteVector(section, "mine_origin", mine.origin);
            WriteVector(section, "mine_angles", mine.angles);
        }
        if (mineVersion < 2)
            return;
        section << "flying_mines " << world.flyingMines.size() << '\n';
        for (const auto &mine : world.flyingMines)
        {
            section << "flying_mine " << mine.weapon << ' ' << mine.fuseMs << ' ' << mine.modelVariant << '\n';
            WriteVector(section, "flying_mine_origin", mine.origin);
            WriteVector(section, "flying_mine_angles", mine.angles);
            WriteVector(section, "flying_mine_velocity", mine.velocity);
        }
    }, mineVersion);
    const auto *mechanics = world.mapMechanics ? &*world.mapMechanics : nullptr;
    const bool sumpfV5 = mechanics && (mechanics->sumpfZiplinePaid || mechanics->sumpfZiplineLever
        || mechanics->sumpfZiplineSwitchMs || mechanics->sumpfZiplineRide || mechanics->sumpfFog);
    const bool kinoV3 = mechanics && (mechanics->kinoCurtain || mechanics->kinoTeleport || mechanics->kinoRoof
        || (mechanics->kinoReels && (mechanics->kinoReels->projectorCooldownTicks
            || mechanics->kinoReels->radioCount != mechanics->kinoReels->inserted.size())));
    const bool fiveV5 = mechanics && map == "zombie_pentagon" && HasFiveLiveMechanics(*mechanics);
    const bool cosmoV5 = mechanics && map == "zombie_cosmodrome" && mechanics->ascensionCasimir;
    const bool cosmoV4 = mechanics && map == "zombie_cosmodrome"
        && (mechanics->ascensionLanderTransit || mechanics->ascensionRocket || mechanics->ascensionMonkey);
    const bool templeV4 = mechanics && map == "zombie_temple" && HasShangLiveMechanics(*mechanics);
    const bool coastV6 = mechanics && map == "zombie_coast" && HasCoastLiveMechanics(*mechanics);
    const bool moonV2 = mechanics && map == "zombie_moon"
        && (mechanics->moonCore || mechanics->moonHazards || mechanics->moonAstronaut || mechanics->moonSoloQuest);
    const unsigned mechanicsVersion = coastV6 ? 6
        : ((mechanics && mechanics->coastWaterFreezeRatio) || (mechanics && sumpfV5) || fiveV5 || cosmoV5 ? 5
        : ((mechanics && mechanics->sumpfPeter)
            || (mechanics && mechanics->fiveDefcon && mechanics->fiveDefcon->stage == 1)
            || (mechanics && mechanics->coastPapPreviousPond)
            || cosmoV4 || templeV4) ? 4
        : mechanics && (mechanics->fiveDefcon || mechanics->fivePreviousThiefRound || mechanics->sumpfZiplineUpper
            || mechanics->coastPapSearchTicks || kinoV3 || std::ranges::any_of(mechanics->nachtBarrels,
                [](const auto &barrel) { return barrel.stagger.has_value(); })) ? 3
        : mechanics && (mechanics->fiveBatteries || mechanics->sumpfZiplineCooldown || mechanics->coastFlinger
            || !mechanics->coastZiplines.empty() || mechanics->shangPapIdle || mechanics->kinoRoofSpawnersReady
            || mechanics->ascensionMonkeyPreviousRound || mechanics->factoryFlytrapIntro
            || (mechanics->factoryPads && mechanics->factoryPads->teleport) || moonV2
            || std::ranges::any_of(mechanics->nachtBarrels,
                [](const auto &barrel) { return barrel.burn.has_value(); })) ? 2 : 1);
    WriteProvider(out, "mechanics_" + std::string(map), [&](auto &section) {
        section << "map_mechanics " << world.mapMechanics.has_value() << '\n';
        if (!world.mapMechanics)
            return;
        const auto &state = *world.mapMechanics;
        section << "unsettled " << state.unsettled << '\n';
        WriteOptional(section, "kino_links", state.kinoLinks);
        section << "kino_cooldown " << state.kinoCooldownTicks << '\n';
        section << "kino_power_settled " << state.kinoPowerSettled << '\n';
        if (map == "zombie_theater" && mechanicsVersion >= 2)
            section << "kino_roof_spawners_ready " << state.kinoRoofSpawnersReady << '\n';
        if (map == "zombie_theater" && mechanicsVersion >= 3)
        {
            section << "kino_curtain " << state.kinoCurtain.has_value() << '\n';
            if (state.kinoCurtain)
                section << "kino_curtain_state " << static_cast<unsigned>(state.kinoCurtain->phase) << ' '
                    << state.kinoCurtain->curtainPhase << ' ' << state.kinoCurtain->screenZ << ' '
                    << state.kinoCurtain->remainingMs << '\n';
            section << "kino_teleport " << state.kinoTeleport.has_value() << '\n';
            if (state.kinoTeleport)
            {
                const auto &tp = *state.kinoTeleport;
                section << "kino_teleport_state " << static_cast<unsigned>(tp.phase) << ' ' << tp.remainingTicks << ' '
                    << tp.clockSecond << ' ' << tp.clockSubTicks << ' ' << tp.extraCamShown << ' '
                    << tp.extraCamTicks << ' ' << tp.eeRoomsInUse << ' ' << tp.activeFlag << ' ' << tp.spotIndex << '\n';
            }
            section << "kino_roof " << state.kinoRoof.has_value() << '\n';
            if (state.kinoRoof)
            {
                const auto &roof = *state.kinoRoof;
                section << "kino_roof_state " << roof.stageStep << ' ' << roof.stageWaitTicks << ' '
                    << roof.lobbyStep << ' ' << roof.lobbyWaitTicks << ' ' << roof.diningStep << ' '
                    << roof.diningWaitTicks << ' ' << roof.lobbyOccupied << ' ' << roof.diningOccupied << ' '
                    << roof.specialQuadRound << ' ' << roof.moonJumps << ' ' << roof.rocketMoveMs << '\n';
            }
        }
        section << "factory_pads " << state.factoryPads.has_value() << '\n';
        if (state.factoryPads)
        {
            const auto &pads = *state.factoryPads;
            section << "factory_state " << pads.linkedMask << ' ' << pads.cooldownTicks << ' '
                << pads.sinceTeleportMs << ' ' << pads.gateClips << '\n';
            WriteVector(section, "factory_gate", pads.gateOrigin);
            WriteOptional(section, "countdown_pad", pads.countdownPad);
            section << "countdown_ticks " << pads.countdownTicks << '\n';
            if (map == "zombie_cod5_factory" && mechanicsVersion >= 2)
            {
                section << "factory_teleport " << pads.teleport.has_value() << '\n';
                if (pads.teleport)
                {
                    const auto &tp = *pads.teleport;
                    section << "factory_teleport_state " << tp.pad << ' ' << static_cast<unsigned>(tp.phase) << ' '
                        << tp.remainingTicks << ' ' << tp.secondaryTicks << ' ' << tp.pending << '\n';
                    WriteVector(section, "factory_teleport_origin", tp.origin);
                }
            }
        }
        if (map == "zombie_cod5_factory" && mechanicsVersion >= 2)
        {
            section << "factory_flytrap_intro " << state.factoryFlytrapIntro.has_value() << '\n';
            if (state.factoryFlytrapIntro)
                section << "factory_flytrap_intro_state " << state.factoryFlytrapIntro->phase << ' '
                    << state.factoryFlytrapIntro->remainingTicks << '\n';
        }
        section << "asylum_spawn " << state.asylumSpawn.has_value() << '\n';
        if (state.asylumSpawn)
        {
            section << "wing " << state.asylumSpawn->wing << '\n';
            WriteVector(section, "asylum_origin", state.asylumSpawn->origin);
            WriteVector(section, "asylum_angles", state.asylumSpawn->angles);
        }
        WriteOptional(section, "ascension_lander_credits", state.ascensionLanderCredits);
        WriteOptional(section, "factory_flytrap_found", state.factoryFlytrapFound);
        section << "coast_stairs " << state.coastStairs.size() << '\n';
        for (const auto &stair : state.coastStairs)
        {
            section << "stair_target " << stair.target << '\n';
            WriteVector(section, "stair_origin", stair.triggerOrigin);
        }
        section << "five_elevators " << state.fiveElevators.has_value() << '\n';
        if (state.fiveElevators)
            section << "five_floors " << state.fiveElevators->lowerMask << ' ' << state.fiveElevators->visitedMask << '\n';
        section << "five_pig_dead " << state.fivePigDead << '\n';
        section << "ascension_launch_complete " << state.ascensionLaunchComplete << '\n';
        section << "ascension_dock " << state.ascensionDock.has_value() << '\n';
        if (state.ascensionDock)
        {
            const auto &dock = *state.ascensionDock;
            section << "ascension_dock_state " << dock.station << ' ' << dock.activatedCalls << ' ' << dock.connected << ' '
                << dock.cooldownTicks << ' ' << dock.refuel << '\n';
            WriteVector(section, "ascension_dock_angles", dock.anchorAngles);
        }
        section << "sumpf_huts " << state.sumpfHuts.has_value() << '\n';
        if (state.sumpfHuts)
        {
            const auto &huts = *state.sumpfHuts;
            section << "sumpf_opened_huts " << huts.openedMask << '\n';
            section << "sumpf_perks";
            for (unsigned i = 0; i < huts.hutForPerk.size(); ++i)
                section << ' ' << huts.hutForPerk[i] << ' ' << huts.markerForPerk[i];
            section << '\n';
        }
        section << "kino_reels " << state.kinoReels.has_value() << '\n';
        if (state.kinoReels)
        {
            const auto &reels = *state.kinoReels;
            section << "kino_reel_state " << reels.availableMask << ' ' << reels.held << ' ' << reels.inserted.size();
            for (const auto reel : reels.inserted)
                section << ' ' << reel;
            section << '\n';
            for (unsigned i = 0; i < reels.rooms.size(); ++i)
            {
                section << "reel_room " << reels.rooms[i] << '\n';
                WriteVector(section, "reel_origin", reels.origins[i]);
            }
            if (map == "zombie_theater" && mechanicsVersion >= 3)
                section << "kino_reel_playback " << reels.projectorCooldownTicks << ' ' << reels.radioCount << '\n';
        }
        section << "nacht_barrels " << state.nachtBarrels.size() << '\n';
        for (const auto &barrel : state.nachtBarrels)
        {
            WriteVector(section, "barrel_authored_origin", barrel.authoredOrigin);
            WriteVector(section, "barrel_origin", barrel.origin);
            WriteVector(section, "barrel_angles", barrel.angles);
            section << "barrel_clip " << barrel.clipOrigin.has_value() << '\n';
            if (barrel.clipOrigin)
                WriteVector(section, "barrel_clip_origin", *barrel.clipOrigin);
            if (map == "zombie_cod5_prototype" && mechanicsVersion >= 2)
            {
                section << "barrel_burning " << barrel.burn.has_value() << '\n';
                if (barrel.burn)
                    section << "barrel_fuse " << barrel.burn->damage << ' ' << barrel.burn->fusePhase
                        << ' ' << static_cast<unsigned>(barrel.burn->attacker) << '\n';
            }
            if (map == "zombie_cod5_prototype" && mechanicsVersion >= 3)
            {
                section << "barrel_staggering " << barrel.stagger.has_value() << '\n';
                if (barrel.stagger)
                    section << "barrel_stagger " << barrel.stagger->remainingTicks << ' ' << barrel.stagger->pendingDamage
                        << ' ' << static_cast<unsigned>(barrel.stagger->attacker) << '\n';
            }
        }
        if (map == "zombie_pentagon" && mechanicsVersion >= 2)
        {
            const FiveBatteries empty;
            const auto &parts = state.fiveBatteries ? *state.fiveBatteries : empty;
            section << "five_batteries " << std::quoted(parts.installed[0]) << ' '
                << std::quoted(parts.installed[1]) << ' ' << std::quoted(parts.carried) << '\n';
        }
        if (map == "zombie_pentagon" && mechanicsVersion >= 3)
        {
            section << "five_defcon_active " << state.fiveDefcon.has_value() << '\n';
            if (state.fiveDefcon)
            {
                const auto &clock = *state.fiveDefcon;
                section << "five_defcon " << clock.stage << ' ' << clock.countdownTicks << ' '
                    << clock.hideawayTicks << ' ' << clock.specialRoute << '\n';
            }
            WriteOptional(section, "five_previous_thief_round", state.fivePreviousThiefRound);
        }
        if (map == "zombie_pentagon" && mechanicsVersion >= 5)
        {
            if (state.fiveElevators)
                for (const auto &s : state.fiveElevators->states)
                    section << "five_elev_state " << static_cast<unsigned>(s.phase) << ' ' << s.movingDown << ' '
                        << s.playerRiding << ' ' << s.remainingMs << ' ' << s.waitTicks << ' '
                        << s.cooldownTicks << ' ' << s.originZ << '\n';
            if (state.fiveDefcon)
            {
                const auto &clock = *state.fiveDefcon;
                section << "five_defcon_ext " << static_cast<unsigned>(clock.hideawayPhase) << ' '
                    << clock.hideawayMoveMs << ' ' << static_cast<unsigned>(clock.doorPhase) << ' '
                    << clock.doorMoveMs << ' ' << clock.postResetTicks << ' '
                    << clock.roomOccupied << ' ' << clock.packMachineInUse << ' ' << clock.bonfireReset << '\n';
            }
            if (state.fiveBatteries)
                for (const auto &c : state.fiveBatteries->covers)
                {
                    section << "five_battery_cover " << static_cast<unsigned>(c.phase) << ' '
                        << c.remainingMs << ' ' << c.targetRoll << '\n';
                    WriteVector(section, "five_cover_origin", c.origin);
                    WriteVector(section, "five_cover_angles", c.angles);
                }
        }
        if (map == "zombie_cod5_sumpf" && mechanicsVersion >= 4)
        {
            WriteOptional(section, "sumpf_zipline", state.sumpfZiplineCooldown);
            section << "sumpf_zipline_upper " << state.sumpfZiplineUpper << '\n';
            if (mechanicsVersion >= 5)
            {
                section << "sumpf_zipline_paid " << state.sumpfZiplinePaid << '\n';
                section << "sumpf_zipline_lever " << state.sumpfZiplineLever << '\n';
                WriteOptional(section, "sumpf_zipline_switch_ms", state.sumpfZiplineSwitchMs);
                section << "sumpf_zipline_ride " << state.sumpfZiplineRide.has_value() << '\n';
                if (state.sumpfZiplineRide)
                {
                    const auto &ride = *state.sumpfZiplineRide;
                    section << "sumpf_zipline_ride_state " << ride.toLower << ' '
                        << static_cast<unsigned>(ride.phase) << ' ' << ride.nodeIndex << ' '
                        << ride.remainingMs << ' ' << ride.waitTicks << ' ' << ride.riding << ' '
                        << ride.spotIndex << '\n';
                }
                section << "sumpf_fog " << state.sumpfFog.has_value() << '\n';
                if (state.sumpfFog)
                {
                    const auto writeFog = [&](const char *prefix, const SumpfVolFogParams &f) {
                        section << prefix << ' ' << f.fogStart << ' ' << f.density << ' '
                            << f.heightDensity << ' ' << f.baseHeight << ' '
                            << f.color[0] << ' ' << f.color[1] << ' ' << f.color[2] << ' ' << f.color[3] << ' '
                            << f.sunFogColor[0] << ' ' << f.sunFogColor[1] << ' ' << f.sunFogColor[2] << ' '
                            << f.sunFogColor[3] << ' ' << f.sunFogDir[0] << ' ' << f.sunFogDir[1] << ' '
                            << f.sunFogDir[2] << ' ' << f.sunFogStartAng << ' ' << f.sunFogEndAng << '\n';
                    };
                    writeFog("sumpf_fog_from", state.sumpfFog->from);
                    writeFog("sumpf_fog_to", state.sumpfFog->to);
                    section << "sumpf_fog_remaining " << state.sumpfFog->remainingMs << '\n';
                }
                section << "sumpf_peter_present " << state.sumpfPeter.has_value() << '\n';
            }
            if (state.sumpfPeter)
            {
                const auto &peter = *state.sumpfPeter;
                section << "sumpf_peter " << peter.visible << ' ' << peter.health << ' ' << peter.inPhysics << ' '
                    << peter.tethered << '\n';
                WriteVector(section, "peter_authored", peter.authoredOrigin);
                WriteVector(section, "peter_origin", peter.origin);
                section << "peter_quaternion";
                for (const float component : peter.orientation)
                    section << ' ' << component;
                section << '\n';
                WriteVector(section, "peter_velocity", peter.velocity);
                WriteVector(section, "peter_angular_velocity", peter.angularVelocity);
                section << "peter_rope " << peter.ropeAnchors << ' ' << peter.ropeHealth << ' ' << peter.ropeStableFrames
                    << ' ' << peter.ropeSleeping << ' ' << peter.ropeSettling << ' ' << peter.pointCount << '\n';
                for (unsigned i = 0; i < peter.pointCount; ++i)
                {
                    const auto &point = peter.rope[i];
                    WriteVector(section, "rope_position", point.position);
                    WriteVector(section, "rope_previous_step", point.previousStep);
                    WriteVector(section, "rope_previous_frame", point.previousFrame);
                    section << "rope_contact " << point.contactFlags << '\n';
                }
            }
        }
        else
        {
            if (state.sumpfZiplineCooldown)
                section << "sumpf_zipline " << *state.sumpfZiplineCooldown << '\n';
            if (state.sumpfZiplineUpper)
                section << "sumpf_zipline_upper 1\n";
        }
        if (map == "zombie_temple" && mechanicsVersion >= 4)
        {
            section << "shang_pap_idle " << state.shangPapIdle.has_value() << '\n';
            if (state.shangPapIdle)
                for (unsigned i = 0; i < state.shangPapIdle->requiredPlayers.size(); ++i)
                    section << "shang_pap_plate " << state.shangPapIdle->requiredPlayers[i] << ' '
                        << state.shangPapIdle->pollTicks[i] << '\n';
            section << "shang_perk_layout " << state.shangPerkLayout.has_value() << '\n';
            if (state.shangPerkLayout)
            {
                section << "shang_perk_slots";
                for (const auto &perk : state.shangPerkLayout->slotPerks)
                    section << ' ' << perk;
                section << '\n';
            }
            section << "shang_power_circuit " << state.shangPowerCircuit.has_value() << '\n';
            if (state.shangPowerCircuit)
            {
                const auto &pc = *state.shangPowerCircuit;
                section << "shang_power_circuit_state " << pc.leftPulled << ' ' << pc.leftDone << ' '
                    << pc.rightPulled << ' ' << pc.rightDone << ' ' << pc.powerOn << ' '
                    << pc.leftWheelStarted << ' ' << pc.rightWheelStarted << ' '
                    << pc.leftWheelDelayTicks << ' ' << pc.rightWheelDelayTicks << ' '
                    << pc.powerOnDelayTicks << '\n';
            }
            section << "shang_pap_live " << state.shangPapLive.has_value() << '\n';
            if (state.shangPapLive)
            {
                const auto &pl = *state.shangPapLive;
                section << "shang_pap_live_state " << static_cast<unsigned>(pl.phase) << ' '
                    << pl.remainingTicks << ' ' << pl.spinnerMask << ' ' << pl.platesActiveMask << ' '
                    << pl.stairsUp << ' ' << pl.playerClipSolid << ' ' << pl.warningExploderActive << ' '
                    << pl.flushExploderActive << ' ' << pl.rampActive << ' ' << pl.timerProgressMs << '\n';
                section << "shang_pap_live_ranks " << pl.requiredPlayers[0] << ' ' << pl.requiredPlayers[1]
                    << ' ' << pl.requiredPlayers[2] << ' ' << pl.requiredPlayers[3] << '\n';
            }
            section << "shang_minecart " << state.shangMinecart.has_value() << '\n';
            if (state.shangMinecart)
            {
                const auto &mc = *state.shangMinecart;
                section << "shang_minecart_state " << static_cast<unsigned>(mc.phase) << ' '
                    << mc.blockersBroken << ' ' << mc.pusherExtended << ' ' << mc.forceZoneActive << ' '
                    << mc.playerRiding << ' ' << mc.remainingTicks << ' ' << mc.doorsClosed << ' '
                    << mc.frontDoorsOpen << ' ' << mc.switchFlipped << '\n';
                WriteVector(section, "shang_minecart_origin", mc.vehicleOrigin);
                WriteVector(section, "shang_minecart_angles", mc.vehicleAngles);
            }
            section << "shang_water_traps " << state.shangWaterAndTraps.has_value() << '\n';
            if (state.shangWaterAndTraps)
            {
                const auto &wt = *state.shangWaterAndTraps;
                section << "shang_water_traps_state " << wt.waterslideOpen << ' ' << wt.playerOnSlide << ' '
                    << wt.waterfallActive << ' ' << wt.waterfallRemainingTicks << ' ' << wt.waterfallSwitchMs
                    << ' ' << wt.activeSpearTraps.size() << '\n';
                for (const auto &g : wt.geysers)
                {
                    section << "shang_geyser " << g.name << ' ' << g.unlocked << ' ' << g.active << ' '
                        << g.remainingTicks << ' ' << g.playerRiding << ' ' << g.playerProne << ' '
                        << g.playerLaunchRemainingMs << '\n';
                    WriteVector(section, "shang_geyser_launch_origin", g.playerLaunchOrigin);
                    WriteVector(section, "shang_geyser_launch_vel", g.playerLaunchVel);
                }
                section << "shang_maze " << wt.maze.pathActive << ' ' << wt.maze.pathIndex << ' '
                    << wt.maze.pathCounter << ' ' << wt.maze.lastStart << ' ' << wt.maze.lastEnd << ' '
                    << wt.maze.collapseRemainingTicks << ' ' << wt.maze.endResetWaitTicks << ' '
                    << wt.maze.activeCellMask << ' ' << wt.maze.raisedWallMask << ' ' << wt.maze.playerInMud << '\n';
                for (const auto &st : wt.activeSpearTraps)
                {
                    WriteVector(section, "shang_spear_origin", st.origin);
                    section << "shang_spear_state " << st.cycleIndex << ' ' << st.spearsUp << ' ' << st.remainingTicks << '\n';
                }
            }
            section << "shang_encounters " << state.shangEncounters.has_value() << '\n';
            if (state.shangEncounters)
            {
                const auto &se = *state.shangEncounters;
                section << "shang_encounters_state " << se.nextNapalmSpawnRound << ' '
                    << se.zombiesLeftBeforeNapalmSpawn << ' ' << se.nextSonicSpawnRound << ' '
                    << se.zombiesLeftBeforeSonicSpawn << ' ' << se.specialZombieSpawnedThisRound << ' '
                    << se.napalmForceSpawn << ' ' << se.globalSonicScreamCooldownMs << ' '
                    << se.nextMonkeyStealRound << ' ' << se.monkeyEscapeCount << ' '
                    << se.monkeyEscapeWithPowerupCount << ' ' << se.napalm.has_value() << ' '
                    << se.sonic.has_value() << ' ' << se.monkeys.size() << ' ' << se.firePatches.size() << '\n';
                if (se.napalm)
                {
                    const auto &n = *se.napalm;
                    WriteVector(section, "shang_napalm_origin", n.origin);
                    WriteVector(section, "shang_napalm_angles", n.angles);
                    section << "shang_napalm_state " << n.health << ' ' << n.maxHealth << ' '
                        << n.rising << ' ' << n.wet << ' ' << n.wetRemainingMs << ' '
                        << n.canExplodeRemainingMs << ' ' << n.exploding << '\n';
                }
                if (se.sonic)
                {
                    const auto &s = *se.sonic;
                    WriteVector(section, "shang_sonic_origin", s.origin);
                    WriteVector(section, "shang_sonic_angles", s.angles);
                    section << "shang_sonic_state " << s.health << ' ' << s.maxHealth << ' ' << s.screamCooldownMs << '\n';
                }
                for (const auto &m : se.monkeys)
                {
                    WriteVector(section, "shang_monkey_origin", m.origin);
                    WriteVector(section, "shang_monkey_angles", m.angles);
                    section << "shang_monkey_state " << m.health << ' ' << static_cast<unsigned>(m.phase) << ' '
                        << m.endTimeRemainingMs << ' ' << m.attackRemainingMs << ' '
                        << std::quoted(m.stolenPowerup) << ' ' << m.powerupGrabCount << ' '
                        << m.powerupCycleTicks << ' ' << m.powerupFreePerkEligible << '\n';
                }
                for (const auto &fp : se.firePatches)
                {
                    WriteVector(section, "shang_fire_origin", fp.origin);
                    section << "shang_fire_state " << fp.remainingTicks << ' ' << fp.radius << '\n';
                }
            }
        }
        else if (state.shangPapIdle)
            for (unsigned i = 0; i < state.shangPapIdle->requiredPlayers.size(); ++i)
                section << "shang_pap_plate " << state.shangPapIdle->requiredPlayers[i] << ' '
                    << state.shangPapIdle->pollTicks[i] << '\n';
        if (map == "zombie_coast" && mechanicsVersion >= 2)
        {
            section << "coast_flinger_present " << state.coastFlinger.has_value() << '\n';
            if (state.coastFlinger)
                section << "coast_flinger " << state.coastFlinger->launchTicks << ' ' << state.coastFlinger->warningTicks << '\n';
            section << "coast_ziplines " << state.coastZiplines.size() << '\n';
            for (const auto &zip : state.coastZiplines)
            {
                section << "coast_zipline " << zip.path << ' ' << zip.open << '\n';
                WriteVector(section, "coast_zipline_origin", zip.origin);
            }
            if (mechanicsVersion >= 5)
            {
                WriteOptional(section, "coast_pap_search", state.coastPapSearchTicks);
                WriteOptional(section, "coast_pap_previous_pond", state.coastPapPreviousPond);
                if (mechanicsVersion >= 6)
                    WriteOptional(section, "coast_water_freeze_ratio", state.coastWaterFreezeRatio);
                else
                    section << "coast_water_freeze_ratio " << *state.coastWaterFreezeRatio << '\n';
            }
            else
            {
                if (state.coastPapSearchTicks)
                    section << "coast_pap_search " << *state.coastPapSearchTicks << '\n';
                if (state.coastPapPreviousPond)
                    section << "coast_pap_previous_pond " << *state.coastPapPreviousPond << '\n';
            }
            if (mechanicsVersion >= 6)
            {
                section << "coast_zipline_ride " << state.coastZiplineRide.has_value() << '\n';
                if (state.coastZiplineRide)
                {
                    const auto &zr = *state.coastZiplineRide;
                    section << "coast_zipline_ride_state " << zr.path << ' ' << static_cast<unsigned>(zr.phase)
                        << ' ' << zr.speedReduced << ' ' << zr.rumbleCleared << ' ' << zr.weaponFireEnabled
                        << ' ' << zr.remainingTicks << '\n';
                    WriteVector(section, "coast_zipline_veh_origin", zr.vehicleOrigin);
                    WriteVector(section, "coast_zipline_veh_angles", zr.vehicleAngles);
                }
                section << "coast_flinger_active " << state.coastFlingerActive.has_value() << '\n';
                if (state.coastFlingerActive)
                {
                    const auto &fa = *state.coastFlingerActive;
                    section << "coast_flinger_active_state " << static_cast<unsigned>(fa.phase)
                        << ' ' << fa.remainingTicks << ' ' << fa.moveRemainingMs << ' ' << fa.flipperPitch
                        << ' ' << fa.playerFlung << ' ' << fa.playerProneFling << '\n';
                    WriteVector(section, "coast_flinger_launch_origin", fa.playerLaunchOrigin);
                    WriteVector(section, "coast_flinger_launch_vel", fa.playerLaunchVel);
                    WriteVector(section, "coast_flinger_dest_origin", fa.playerDestOrigin);
                }
                section << "coast_pap_live " << state.coastPapLive.has_value() << '\n';
                if (state.coastPapLive)
                {
                    const auto &pl = *state.coastPapLive;
                    section << "coast_pap_live_state " << static_cast<unsigned>(pl.phase)
                        << ' ' << pl.pond << ' ' << pl.remainingTicks << ' ' << pl.moveRemainingMs
                        << ' ' << pl.debrisHidden << ' ' << pl.debrisMoveRemainingMs << '\n';
                    WriteOptional(section, "coast_pap_live_prev_pond", pl.previousPond);
                    WriteVector(section, "coast_pap_machine_origin", pl.machineOrigin);
                    WriteVector(section, "coast_pap_machine_angles", pl.machineAngles);
                    WriteVector(section, "coast_pap_debris_origin", pl.debrisOrigin);
                }
                section << "coast_environment " << state.coastEnvironment.has_value() << '\n';
                if (state.coastEnvironment)
                {
                    const auto &env = *state.coastEnvironment;
                    section << "coast_environment_state " << env.blizzardActive << ' ' << env.blizzardStep
                        << ' ' << env.blizzardSubStep << ' ' << env.blizzardRemainingTicks << ' '
                        << env.playerWaterMs << ' ' << env.playerInWater << ' ' << env.playerFrozen << '\n';
                }
                section << "coast_director " << state.coastDirector.has_value() << '\n';
                if (state.coastDirector)
                {
                    const auto &cd = *state.coastDirector;
                    section << "coast_director_state " << static_cast<unsigned>(cd.phase)
                        << ' ' << cd.dmgTaken << ' ' << cd.maxDamageTaken << ' ' << cd.healthState
                        << ' ' << cd.activated << ' ' << cd.zombified << ' ' << cd.inWater
                        << ' ' << cd.defeated << ' ' << cd.rewardsDropped << ' ' << cd.vr11CalmRemainingMs
                        << ' ' << cd.groundHitCooldownMs << ' ' << cd.buffCooldownMs
                        << ' ' << cd.awayRoundsRemaining << ' ' << cd.awayWaitTicks
                        << ' ' << cd.maxAmmoRound << ' ' << cd.maxAmmoChance
                        << ' ' << cd.maxAmmoAvailable << ' ' << cd.sidequestCompleted << '\n';
                    WriteVector(section, "coast_director_origin", cd.origin);
                    WriteVector(section, "coast_director_angles", cd.angles);
                }
                section << "coast_egg " << state.coastEgg.has_value() << '\n';
                if (state.coastEgg)
                {
                    const auto &ce = *state.coastEgg;
                    section << "coast_egg_state " << static_cast<unsigned>(ce.phase)
                        << ' ' << ce.introLinesPlayed << ' ' << ce.fuseSpotIndex
                        << ' ' << ce.fuseCarried << ' ' << ce.generatorMask
                        << ' ' << ce.wheelSpot << ' ' << ce.portLeverSpot << ' ' << ce.starboardLeverSpot
                        << ' ' << ce.subSurfaced << ' ' << ce.subRetryNextRound
                        << ' ' << ce.phaseWaitTicks << ' ' << ce.climbRemainingMs
                        << ' ' << ce.sacrificeEssance << ' ' << ce.sacrificeAccepted
                        << ' ' << ce.vrilDroppedWaitingPickup << ' ' << ce.vrilCarried
                        << ' ' << ce.rewardDropped << ' ' << ce.persistentUnlocked << '\n';
                    WriteVector(section, "coast_egg_sacrifice_origin", ce.sacrificeOrigin);
                }
            }
        }
        if (map == "zombie_cosmodrome" && mechanicsVersion >= 4)
        {
            WriteOptional(section, "ascension_monkey_previous", state.ascensionMonkeyPreviousRound);
            section << "ascension_lander_transit " << state.ascensionLanderTransit.has_value() << '\n';
            if (state.ascensionLanderTransit)
            {
                const auto &tr = *state.ascensionLanderTransit;
                section << "ascension_lander_state " << static_cast<unsigned>(tr.phase) << ' '
                    << tr.departStation << ' ' << tr.destStation << ' ' << tr.activatedCalls << ' '
                    << tr.connected << ' ' << tr.called << ' ' << tr.playerRiding << ' '
                    << tr.riderLastStand << ' ' << tr.riderSpot << ' ' << tr.remainingMs << ' '
                    << tr.waitTicks << ' ' << tr.approachTicks << ' ' << tr.subLeg << ' '
                    << tr.cooldownTicks << ' ' << tr.refuel << '\n';
                WriteVector(section, "ascension_lander_anchor_origin", tr.anchorOrigin);
                WriteVector(section, "ascension_lander_anchor_angles", tr.anchorAngles);
                WriteVector(section, "ascension_lander_gate_north", tr.gateNorthOrigin);
                WriteVector(section, "ascension_lander_gate_south", tr.gateSouthOrigin);
            }
            section << "ascension_rocket " << state.ascensionRocket.has_value() << '\n';
            if (state.ascensionRocket)
            {
                const auto &rkt = *state.ascensionRocket;
                section << "ascension_rocket_state " << static_cast<unsigned>(rkt.phase) << ' '
                    << rkt.subStep << ' ' << rkt.remainingMs << ' ' << rkt.waitTicks << ' '
                    << rkt.damageable << ' ' << rkt.launchComplete << ' ' << rkt.bayOpen << ' '
                    << rkt.bayDoorsMoving << ' ' << rkt.bayDoorRemainingMs << ' '
                    << rkt.crashPieces.size() << '\n';
                WriteVector(section, "ascension_rocket_origin", rkt.rocketOrigin);
                WriteVector(section, "ascension_rocket_angles", rkt.rocketAngles);
                WriteVector(section, "ascension_gantry_left", rkt.gantryLeftAngles);
                WriteVector(section, "ascension_gantry_right", rkt.gantryRightAngles);
                WriteVector(section, "ascension_claw_left", rkt.clawLeftOrigin);
                WriteVector(section, "ascension_claw_right", rkt.clawRightOrigin);
                WriteVector(section, "ascension_top_door", rkt.topDoorOrigin);
                WriteVector(section, "ascension_bottom_door", rkt.bottomDoorOrigin);
                for (const auto &cp : rkt.crashPieces)
                {
                    section << "ascension_crash_piece " << cp.moveRemainingMs << ' '
                        << cp.rotateRemainingMs << ' ' << cp.hidden << '\n';
                    WriteVector(section, "ascension_crash_origin", cp.origin);
                    WriteVector(section, "ascension_crash_angles", cp.angles);
                    WriteVector(section, "ascension_crash_target", cp.targetOrigin);
                }
            }
            section << "ascension_monkey " << state.ascensionMonkey.has_value() << '\n';
            if (state.ascensionMonkey)
            {
                const auto &mk = *state.ascensionMonkey;
                section << "ascension_monkey_state " << mk.spawnedPacks << ' ' << mk.nextPackWaitTicks << ' '
                    << mk.aftermathWaitTicks << ' ' << mk.machines.size() << ' ' << mk.packs.size() << ' '
                    << mk.monkeys.size() << '\n';
                for (const auto &m : mk.machines)
                    section << "ascension_monkey_machine " << m.perk << ' ' << m.monkeyHealth << ' '
                        << m.targeted << ' ' << m.flashing << '\n';
                for (const auto &pk : mk.packs)
                    section << "ascension_monkey_pack " << pk.packIndex << ' ' << std::quoted(pk.perk) << ' '
                        << pk.spawnedInPack << ' ' << pk.spawningDone << ' ' << pk.nextMonkeyWaitTicks << ' '
                        << pk.groundHitCooldownMs << '\n';
                for (const auto &ma : mk.monkeys)
                {
                    section << "ascension_monkey_actor " << ma.actorIndex << ' ' << ma.packIndex << ' '
                        << std::quoted(ma.perk) << ' ' << ma.state << ' ' << ma.machineDamage << ' '
                        << ma.attackSpot << ' ' << ma.chargePlayer << ' ' << ma.followingPlayer << ' '
                        << ma.dropped << ' ' << ma.inLanderPod << ' ' << ma.podWaitTicks << ' '
                        << ma.podMoveRemainingMs << '\n';
                    WriteVector(section, "ascension_monkey_pod_origin", ma.podOrigin);
                    WriteVector(section, "ascension_monkey_pod_angles", ma.podAngles);
                }
            }
            if (mechanicsVersion >= 5)
            {
                section << "ascension_casimir " << state.ascensionCasimir.has_value() << '\n';
                if (state.ascensionCasimir)
                {
                    const auto &ac = *state.ascensionCasimir;
                    section << "ascension_casimir_state " << static_cast<unsigned>(ac.phase) << ' '
                        << ac.remainingMs << ' ' << ac.lightActive << ' ' << ac.monkeyButtonsRevealed << '\n';
                    WriteVector(section, "ascension_casimir_origin", ac.transformerOrigin);
                    WriteVector(section, "ascension_casimir_angles", ac.transformerAngles);
                }
            }
        }
        else if (state.ascensionMonkeyPreviousRound)
            section << "ascension_monkey_previous " << *state.ascensionMonkeyPreviousRound << '\n';
        if (map == "zombie_moon" && mechanicsVersion >= 2)
        {
            section << "moon_core " << state.moonCore.has_value() << '\n';
            if (state.moonCore)
            {
                const auto &mc = *state.moonCore;
                section << "moon_core_state " << mc.onMoon << ' ' << mc.everBeenOnMoon << ' ' << mc.firstTeleporterUsed
                    << ' ' << mc.enterNml << ' ' << mc.teleporterUsed << ' ' << mc.nmlLastRound << ' ' << mc.prevRoundZombies
                    << ' ' << mc.lastPerkIndex << ' ' << mc.nmlTimer << ' ' << mc.nmlDogsEnabled << ' ' << mc.startSupersprint
                    << ' ' << mc.teleporterToNmlGateOpen << ' ' << mc.teleporterCooldownRemainingMs
                    << ' ' << mc.teleporterExitNmlGateOpen << ' ' << mc.papHackedThisVisit << ' ' << mc.papGateRemainingMs
                    << ' ' << mc.hasHackerPickupOrigin << ' ' << mc.malfunctioningPadMask << '\n';
                WriteVector(section, "moon_hacker_origin", mc.hackerPickupOrigin);
                WriteVector(section, "moon_hacker_angles", mc.hackerPickupAngles);
            }
            section << "moon_hazards " << state.moonHazards.has_value() << '\n';
            if (state.moonHazards)
            {
                const auto &mh = *state.moonHazards;
                section << "moon_hazard_masks " << mh.brokenGlassMask << ' ' << mh.breachedAudioZoneMask << ' ' << mh.diggerMoving << '\n';
                for (unsigned i = 0; i < kMoonDiggerCount; ++i)
                {
                    const auto &d = mh.diggers[i];
                    section << "moon_digger " << static_cast<unsigned>(d.phase) << ' ' << d.breached << ' '
                        << d.blocked << ' ' << d.hacked << ' ' << d.hackedBeforeBreached << ' ' << d.remainingMs << '\n';
                    WriteVector(section, "moon_digger_origin", d.tracksOrigin);
                }
            }
            section << "moon_astronaut " << state.moonAstronaut.has_value() << '\n';
            if (state.moonAstronaut)
            {
                const auto &ma = *state.moonAstronaut;
                section << "moon_astronaut_state " << ma.health << ' ' << ma.maxHealth << ' ' << ma.headbuttCooldownMs << '\n';
                WriteVector(section, "moon_astronaut_origin", ma.origin);
                WriteVector(section, "moon_astronaut_angles", ma.angles);
            }
            section << "moon_solo_quest " << state.moonSoloQuest.has_value() << '\n';
            if (state.moonSoloQuest)
            {
                const auto &mq = *state.moonSoloQuest;
                section << "moon_solo_quest_state " << mq.ss1Done << ' ' << mq.oscButtonsFree << ' ' << mq.oscReleaseComplete
                    << ' ' << mq.oscTermsHacked << ' ' << mq.be1Started << ' ' << mq.be1Complete
                    << ' ' << mq.ctt1Active << ' ' << mq.ctt1Fill << ' ' << mq.ctt1MaxFill
                    << ' ' << mq.firstTanksCharged << ' ' << mq.samSwitchThrown << ' ' << mq.firstTanksDrained
                    << ' ' << mq.samRevealed << ' ' << mq.platesPhase << ' ' << mq.wirePhase
                    << ' ' << mq.datalogsCompleted << ' ' << mq.carryingDatalog << '\n';
                WriteVector(section, "moon_be_origin", mq.beOrigin);
            }
        }
    }, mechanicsVersion);
}

bool ReadWorldProviders(std::istream &input, std::string_view map, WorldRuntime &world, bool hasMechanics,
    bool hasTeleporterTimers, bool hasMapProgression, bool hasWorldTransitions, bool hasInteractables, bool hasCoreProviders,
    std::string &error)
{
    const auto vector = [](std::istream &section, const char *field, Vector &value) {
        return ReadField(section, field, value[0], value[1], value[2]);
    };
    if (!ReadVersionedProvider(input, "trap_cooldowns", world.unknownWorldProvider, [&](auto &section, unsigned version) {
        unsigned traps;
        if (!ReadField(section, "traps", traps, world.trapsUnsettled) || traps > kMaximumCoolingTraps)
            return false;
        world.coolingTraps.resize(traps);
        for (auto &trap : world.coolingTraps)
        {
            if (!ReadField(section, "trap_cooldown", trap.target, trap.type, trap.waitTicks)
                || (hasMechanics && !(section >> trap.active))
                || (!hasCoreProviders && trap.active && trap.type == "asylum_electric")
                || (version == 1 && trap.type == "shang_waterfall")
                || (version <= 2 && (trap.type == "sumpf_electric"
                    || (trap.type == "auto_turret" && map != "zombie_theater")))
                || !vector(section, "trap_origin", trap.origin))
                return false;
            if (version >= 3)
            {
                unsigned phase = 0;
                if (!ReadField(section, "trap_switch", phase, trap.switchMs)
                    || phase > static_cast<unsigned>(TrapSwitchPhase::Closing))
                    return false;
                trap.switchPhase = static_cast<TrapSwitchPhase>(phase);
            }
        }
        return true;
    }, hasCoreProviders ? 3 : 1, maxProviderBytes))
        return Fail(error, "invalid trap cooldown provider");
    const unsigned audioVersion = hasCoreProviders
        ? (map == "zombie_cod5_sumpf" ? 6u : map == "zombie_cod5_factory" ? 5u
            : (map == "zombie_cod5_prototype" || map == "zombie_moon") ? 4u : 3u) : 1u;
    if (!ReadVersionedProvider(input, "audio_" + std::string(map), world.unknownWorldProvider, [&](auto &section, unsigned version) {
        bool present;
        if (!ReadField(section, "map_audio", present))
            return false;
        if (!present)
            return true;
        auto &audio = world.mapAudio.emplace();
        const auto progress = [&](const char *field, auto &state) {
            unsigned count;
            if (!ReadField(section, field, count) || count > 8)
                return false;
            if (count)
            {
                auto &value = state.emplace();
                value.count = static_cast<int>(count);
                value.used.resize(count);
                for (auto &position : value.used)
                    if (!vector(section, "used_at", position))
                        return false;
            }
            return true;
        };
        if (!ReadOptional(section, "toilet_flushes", audio.toiletFlushes)
            || !progress("meteor_progress", audio.meteors) || !progress("radio_progress", audio.radios))
            return false;
        if (!hasWorldTransitions)
            return true;
        if (!ReadField(section, "sumpf_radios", present))
            return false;
        if (present)
        {
            auto &state = audio.sumpfRadios.emplace();
            if (!ReadField(section, "sumpf_radio_masks", state.used, state.loops))
                return false;
        }
        if (!hasInteractables)
            return true;
        if (!ReadOptional(section, "sumpf_phone", audio.sumpfPhone) || !progress("nacht_song", audio.nachtSong))
            return false;
        if (version < 2)
            return true;
        if (version == 2)
            return map == "zombie_cod5_prototype" && ReadField(section, "nacht_radio_station", audio.nachtNextStation.emplace());
        std::string musicState;
        if (!ReadOptional(section, "nacht_radio_station", audio.nachtNextStation)
            || !progress("five_phones", audio.fivePhones)
            || !progress("factory_meteors", audio.factoryMeteors)
            || !progress("factory_phonos", audio.factoryPhonos)
            || !ReadOptional(section, "factory_radios", audio.factoryRadios)
            || !ReadOptional(section, "egg_song_ticks", audio.eggSongTicks)
            || !ReadField(section, "music_state", musicState, audio.musicRoundOverride))
            return false;
        if (musicState != "-")
            audio.musicState = std::move(musicState);
        if (version >= 4 && (!ReadOptional(section, "nacht_radio_played_ms", audio.nachtRadioPlayedMs)
            || !ReadOptional(section, "nacht_radio_cooldown", audio.nachtRadioCooldownTicks)
            || (map == "zombie_moon" && !ReadField(section, "moon_eight_bit", audio.moonEightBitMask))))
            return false;
        if (version >= 5)
        {
            unsigned cues;
            if (!ReadField(section, "factory_flytrap_audio", cues) || cues > kMaximumFactoryFlytrapAudio)
                return false;
            audio.factoryFlytrapAudio.resize(cues);
            for (auto &cue : audio.factoryFlytrapAudio)
                if (!ReadField(section, "factory_flytrap_cue", std::quoted(cue.alias), cue.playedMs))
                    return false;
        }
        if (version >= 6)
        {
            bool hasPhoneTr = false;
            if (!ReadField(section, "sumpf_phone_transition", hasPhoneTr))
                return false;
            if (hasPhoneTr)
            {
                unsigned phase = 0;
                auto &tr = audio.sumpfPhoneTransition.emplace();
                if (!ReadField(section, "sumpf_phone_state", phase, tr.remainingTicks, tr.playedMs)
                    || phase > static_cast<unsigned>(SumpfPhonePhase::FlushSound))
                    return false;
                tr.phase = static_cast<SumpfPhonePhase>(phase);
            }
            unsigned cueCount = 0;
            if (!ReadField(section, "sumpf_radio_cues", cueCount) || cueCount > 2)
                return false;
            audio.sumpfRadioCues.resize(cueCount);
            for (auto &cue : audio.sumpfRadioCues)
            {
                unsigned phase = 0;
                if (!ReadField(section, "sumpf_radio_cue", cue.group, phase, cue.remainingTicks, cue.playedMs)
                    || phase > static_cast<unsigned>(SumpfRadioCuePhase::Playing))
                    return false;
                cue.phase = static_cast<SumpfRadioCuePhase>(phase);
            }
            unsigned radioAudioCount = 0;
            if (!ReadField(section, "sumpf_radio_audio", radioAudioCount)
                || radioAudioCount > kMaximumSumpfOneShotRadios)
                return false;
            audio.sumpfRadioAudio.resize(radioAudioCount);
            for (auto &cue : audio.sumpfRadioAudio)
                if (!ReadField(section, "sumpf_radio_cue_audio", std::quoted(cue.alias), cue.playedMs))
                    return false;
        }
        return true;
    }, audioVersion, maxProviderBytes))
        return Fail(error, "invalid map audio provider");
    if (!ReadVersionedProvider(input, "ballistic_blades", world.unknownWorldProvider,
        [&](auto &section, unsigned version) {
            unsigned blades;
            if (!ReadField(section, "blades", blades, world.bladesUnsettled) || blades > kMaximumBlades)
                return false;
            world.blades.resize(blades);
            for (auto &blade : world.blades)
                if (!ReadField(section, "blade_weapon", blade.weapon) || !vector(section, "blade_origin", blade.origin)
                    || !vector(section, "blade_angles", blade.angles) || !vector(section, "blade_pickup_origin", blade.pickupOrigin)
                    || !vector(section, "blade_pickup_angles", blade.pickupAngles))
                    return false;
            if (version >= 2)
            {
                unsigned count;
                if (!ReadField(section, "flying_blades", count) || count > kMaximumBlades - world.blades.size())
                    return false;
                world.flyingBlades.resize(count);
                for (auto &blade : world.flyingBlades)
                    if (!ReadField(section, "flying_blade_weapon", blade.weapon)
                        || !vector(section, "flying_blade_origin", blade.origin)
                        || !vector(section, "flying_blade_angles", blade.angles)
                        || !vector(section, "flying_blade_velocity", blade.velocity)
                        || (version >= 3 && !ReadField(section, "flying_blade_remaining", blade.remainingMs, blade.gravity)))
                        return false;
                if (!ReadField(section, "attached_blades", count)
                    || count > kMaximumBlades - world.blades.size() - world.flyingBlades.size())
                    return false;
                world.attachedBlades.resize(count);
                for (auto &blade : world.attachedBlades)
                    if (!ReadField(section, "attached_blade_weapon", blade.weapon)
                        || !ReadField(section, "attached_blade_actor", blade.actorClassname)
                        || !ReadField(section, "attached_blade_bone", blade.boneIndex)
                        || !vector(section, "attached_blade_rel_origin", blade.relativeOrigin)
                        || !vector(section, "attached_blade_rel_angles", blade.relativeAngles)
                        || !ReadField(section, "attached_blade_stick_time", blade.stickTimeMs)
                        || (version >= 3 && !ReadField(section, "attached_blade_binding", blade.actorIndex,
                            blade.boneName, blade.actorBindingKnown)))
                        return false;
            }
            return true;
        }, 3, maxProviderBytes))
        return Fail(error, "invalid ballistic blade provider");
    if (!ReadVersionedProvider(input, "placeable_mines", world.unknownWorldProvider,
        [&](auto &section, unsigned version) {
            if (!ReadField(section, "planted", world.plantedMines))
                return false;
            if (version == 1 && !hasMechanics)
                return true;
            unsigned count;
            if (!ReadField(section, "settled_mines", count) || count > kMaximumPlantedMines)
                return false;
            world.settledMines.resize(count);
            for (auto &mine : world.settledMines)
                if (!ReadField(section, "mine", mine.weapon, mine.fuseMs, mine.modelVariant)
                    || (version >= 3 && !ReadField(section, "mine_activation_pending", mine.activationPending))
                    || !vector(section, "mine_origin", mine.origin) || !vector(section, "mine_angles", mine.angles))
                    return false;
            if (version >= 2)
            {
                if (!ReadField(section, "flying_mines", count) || count > kMaximumPlantedMines - world.settledMines.size())
                    return false;
                world.flyingMines.resize(count);
                for (auto &mine : world.flyingMines)
                    if (!ReadField(section, "flying_mine", mine.weapon, mine.fuseMs, mine.modelVariant)
                        || !vector(section, "flying_mine_origin", mine.origin)
                        || !vector(section, "flying_mine_angles", mine.angles)
                        || !vector(section, "flying_mine_velocity", mine.velocity))
                        return false;
            }
            return true;
        }, 3, maxProviderBytes))
        return Fail(error, "invalid placeable mine provider");
    const auto readMechanics = [&](std::istream &section, unsigned version) {
        bool present;
        if (!ReadField(section, "map_mechanics", present))
            return false;
        if (!present)
            return true;
        auto &state = world.mapMechanics.emplace();
        if (!ReadField(section, "unsettled", state.unsettled) || !ReadOptional(section, "kino_links", state.kinoLinks)
            || (hasTeleporterTimers && (!ReadField(section, "kino_cooldown", state.kinoCooldownTicks)
                || !ReadField(section, "kino_power_settled", state.kinoPowerSettled)))
            || (map == "zombie_theater" && version >= 2
                && (!ReadField(section, "kino_roof_spawners_ready", state.kinoRoofSpawnersReady)
                    || (version == 2 && !state.kinoRoofSpawnersReady))))
            return false;
        if (map == "zombie_theater" && version >= 3)
        {
            if (!ReadField(section, "kino_curtain", present))
                return false;
            if (present)
            {
                auto &curtain = state.kinoCurtain.emplace();
                unsigned phase = 0;
                if (!ReadField(section, "kino_curtain_state", phase, curtain.curtainPhase, curtain.screenZ, curtain.remainingMs)
                    || phase < static_cast<unsigned>(KinoCurtainPhase::CurtainsMoving)
                    || phase > static_cast<unsigned>(KinoCurtainPhase::ProjectorWarmup))
                    return false;
                curtain.phase = static_cast<KinoCurtainPhase>(phase);
            }
            if (!ReadField(section, "kino_teleport", present))
                return false;
            if (present)
            {
                auto &tp = state.kinoTeleport.emplace();
                unsigned phase = 0;
                if (!ReadField(section, "kino_teleport_state", phase, tp.remainingTicks, tp.clockSecond, tp.clockSubTicks,
                        tp.extraCamShown, tp.extraCamTicks, tp.eeRoomsInUse, tp.activeFlag, tp.spotIndex)
                    || phase < static_cast<unsigned>(KinoTeleportPhase::PadWarmup)
                    || phase > static_cast<unsigned>(KinoTeleportPhase::ClockResetDelay))
                    return false;
                tp.phase = static_cast<KinoTeleportPhase>(phase);
            }
            if (!ReadField(section, "kino_roof", present))
                return false;
            if (present)
            {
                auto &roof = state.kinoRoof.emplace();
                if (!ReadField(section, "kino_roof_state", roof.stageStep, roof.stageWaitTicks, roof.lobbyStep,
                        roof.lobbyWaitTicks, roof.diningStep, roof.diningWaitTicks, roof.lobbyOccupied,
                        roof.diningOccupied, roof.specialQuadRound, roof.moonJumps, roof.rocketMoveMs))
                    return false;
            }
        }
        if (!ReadField(section, "factory_pads", present))
            return false;
        if (present)
        {
            auto &pads = state.factoryPads.emplace();
            if (!ReadField(section, "factory_state", pads.linkedMask, pads.cooldownTicks, pads.sinceTeleportMs, pads.gateClips)
                || !vector(section, "factory_gate", pads.gateOrigin)
                || (hasTeleporterTimers && (!ReadOptional(section, "countdown_pad", pads.countdownPad)
                    || !ReadField(section, "countdown_ticks", pads.countdownTicks))))
                return false;
            if (map == "zombie_cod5_factory" && version >= 2)
            {
                if (!ReadField(section, "factory_teleport", present))
                    return false;
                if (present)
                {
                    auto &tp = pads.teleport.emplace();
                    unsigned phase;
                    if (!ReadField(section, "factory_teleport_state", tp.pad, phase, tp.remainingTicks, tp.secondaryTicks, tp.pending)
                        || phase > static_cast<unsigned>(FactoryTeleportPhase::BlackBox)
                        || !vector(section, "factory_teleport_origin", tp.origin))
                        return false;
                    tp.phase = static_cast<FactoryTeleportPhase>(phase);
                }
            }
        }
        if (map == "zombie_cod5_factory" && version >= 2)
        {
            if (!ReadField(section, "factory_flytrap_intro", present))
                return false;
            if (present)
            {
                auto &intro = state.factoryFlytrapIntro.emplace();
                if (!ReadField(section, "factory_flytrap_intro_state", intro.phase, intro.remainingTicks))
                    return false;
            }
        }
        if (!ReadField(section, "asylum_spawn", present))
            return false;
        if (present)
        {
            auto &spawn = state.asylumSpawn.emplace();
            if (!ReadField(section, "wing", spawn.wing) || !vector(section, "asylum_origin", spawn.origin)
                || !vector(section, "asylum_angles", spawn.angles))
                return false;
        }
        if (!ReadOptional(section, "ascension_lander_credits", state.ascensionLanderCredits))
            return false;
        if (!hasMapProgression)
            return true;
        unsigned stairs;
        if (!ReadOptional(section, "factory_flytrap_found", state.factoryFlytrapFound)
            || !ReadField(section, "coast_stairs", stairs) || stairs > kMaximumCoastStairs)
            return false;
        state.coastStairs.resize(stairs);
        for (auto &stair : state.coastStairs)
            if (!ReadField(section, "stair_target", stair.target) || !vector(section, "stair_origin", stair.triggerOrigin))
                return false;
        if (!ReadField(section, "five_elevators", present))
            return false;
        if (present)
        {
            auto &elevators = state.fiveElevators.emplace();
            if (!ReadField(section, "five_floors", elevators.lowerMask, elevators.visitedMask))
                return false;
        }
        if (!ReadField(section, "five_pig_dead", state.fivePigDead))
            return false;
        if (!hasWorldTransitions)
            return true;
        if (!ReadField(section, "ascension_launch_complete", state.ascensionLaunchComplete)
            || !ReadField(section, "ascension_dock", present))
            return false;
        if (present)
        {
            auto &dock = state.ascensionDock.emplace();
            if (!ReadField(section, "ascension_dock_state", dock.station, dock.activatedCalls, dock.connected, dock.cooldownTicks, dock.refuel)
                || !vector(section, "ascension_dock_angles", dock.anchorAngles))
                return false;
        }
        if (!ReadField(section, "sumpf_huts", present))
            return false;
        if (present)
        {
            auto &huts = state.sumpfHuts.emplace();
            if (!ReadField(section, "sumpf_opened_huts", huts.openedMask) || !ReadField(section, "sumpf_perks"))
                return false;
            for (unsigned i = 0; i < huts.hutForPerk.size(); ++i)
                if (!(section >> huts.hutForPerk[i] >> huts.markerForPerk[i]))
                    return false;
        }
        if (hasInteractables)
        {
            if (!ReadField(section, "kino_reels", present))
                return false;
            if (present)
            {
                auto &reels = state.kinoReels.emplace();
                unsigned inserted;
                if (!ReadField(section, "kino_reel_state", reels.availableMask, reels.held, inserted) || inserted > 3)
                    return false;
                reels.inserted.resize(inserted);
                for (auto &reel : reels.inserted)
                    if (!(section >> reel))
                        return false;
                for (unsigned i = 0; i < reels.rooms.size(); ++i)
                    if (!ReadField(section, "reel_room", reels.rooms[i]) || !vector(section, "reel_origin", reels.origins[i]))
                        return false;
                if (map == "zombie_theater" && version >= 3
                    && !ReadField(section, "kino_reel_playback", reels.projectorCooldownTicks, reels.radioCount))
                    return false;
                if (version < 3)
                    reels.radioCount = static_cast<unsigned>(reels.inserted.size());
            }
        }
        if (hasCoreProviders)
        {
            unsigned count;
            if (!ReadField(section, "nacht_barrels", count) || count > kMaximumNachtBarrels)
                return false;
            state.nachtBarrels.resize(count);
            for (auto &barrel : state.nachtBarrels)
            {
                if (!vector(section, "barrel_authored_origin", barrel.authoredOrigin)
                    || !vector(section, "barrel_origin", barrel.origin) || !vector(section, "barrel_angles", barrel.angles)
                    || !ReadField(section, "barrel_clip", present))
                    return false;
                if (present && !vector(section, "barrel_clip_origin", barrel.clipOrigin.emplace()))
                    return false;
                if (map == "zombie_cod5_prototype" && version >= 2)
                {
                    if (!ReadField(section, "barrel_burning", present))
                        return false;
                    if (present)
                    {
                        auto &burn = barrel.burn.emplace();
                        unsigned attacker;
                        if (!ReadField(section, "barrel_fuse", burn.damage, burn.fusePhase, attacker)
                            || attacker > static_cast<unsigned>(NachtBarrelAttacker::Barrel))
                            return false;
                        burn.attacker = static_cast<NachtBarrelAttacker>(attacker);
                    }
                    if (version >= 3)
                    {
                        if (!ReadField(section, "barrel_staggering", present))
                            return false;
                        if (present)
                        {
                            auto &stagger = barrel.stagger.emplace();
                            unsigned attacker;
                            if (!ReadField(section, "barrel_stagger", stagger.remainingTicks, stagger.pendingDamage, attacker)
                                || attacker > static_cast<unsigned>(NachtBarrelAttacker::Barrel))
                                return false;
                            stagger.attacker = static_cast<NachtBarrelAttacker>(attacker);
                        }
                    }
                }
            }
        }
        if (map == "zombie_pentagon" && version >= 2)
        {
            FiveBatteries parts;
            if (!ReadField(section, "five_batteries", std::quoted(parts.installed[0]),
                std::quoted(parts.installed[1]), std::quoted(parts.carried)))
                return false;
            if (!parts.installed[0].empty() || !parts.installed[1].empty() || !parts.carried.empty())
                state.fiveBatteries = std::move(parts);
            else if (version == 2)
                return false;
            if (version >= 3)
            {
                if (!ReadField(section, "five_defcon_active", present))
                    return false;
                if (present)
                {
                    auto &clock = state.fiveDefcon.emplace();
                    if (!ReadField(section, "five_defcon", clock.stage, clock.countdownTicks, clock.hideawayTicks, clock.specialRoute)
                        || (version == 3 && clock.stage == 1))
                        return false;
                }
                if (!ReadOptional(section, "five_previous_thief_round", state.fivePreviousThiefRound)
                    || (!state.fiveDefcon && !state.fivePreviousThiefRound && version < 5))
                    return false;
            }
            if (version >= 5)
            {
                if (state.fiveElevators)
                {
                    for (auto &s : state.fiveElevators->states)
                    {
                        unsigned phase = 0;
                        if (!ReadField(section, "five_elev_state", phase, s.movingDown, s.playerRiding,
                                s.remainingMs, s.waitTicks, s.cooldownTicks, s.originZ)
                            || phase > static_cast<unsigned>(FiveElevatorPhase::FloorCheckDelay))
                            return false;
                        s.phase = static_cast<FiveElevatorPhase>(phase);
                    }
                }
                if (state.fiveDefcon)
                {
                    auto &clock = *state.fiveDefcon;
                    unsigned hideawayPhase = 0, doorPhase = 0;
                    if (!ReadField(section, "five_defcon_ext", hideawayPhase, clock.hideawayMoveMs, doorPhase,
                            clock.doorMoveMs, clock.postResetTicks, clock.roomOccupied, clock.packMachineInUse,
                            clock.bonfireReset)
                        || hideawayPhase > static_cast<unsigned>(FiveHideawayPhase::Closing)
                        || doorPhase > static_cast<unsigned>(FivePackDoorPhase::PostResetCheck))
                        return false;
                    clock.hideawayPhase = static_cast<FiveHideawayPhase>(hideawayPhase);
                    clock.doorPhase = static_cast<FivePackDoorPhase>(doorPhase);
                }
                if (state.fiveBatteries)
                {
                    for (auto &c : state.fiveBatteries->covers)
                    {
                        unsigned phase = 0;
                        if (!ReadField(section, "five_battery_cover", phase, c.remainingMs, c.targetRoll)
                            || phase > static_cast<unsigned>(FiveCoverPhase::Rotating)
                            || !vector(section, "five_cover_origin", c.origin)
                            || !vector(section, "five_cover_angles", c.angles))
                            return false;
                        c.phase = static_cast<FiveCoverPhase>(phase);
                    }
                }
            }
        }
        if (map == "zombie_cod5_sumpf" && version >= 4)
        {
            if (!ReadOptional(section, "sumpf_zipline", state.sumpfZiplineCooldown)
                || !ReadField(section, "sumpf_zipline_upper", state.sumpfZiplineUpper))
                return false;
            bool hasPeter = true;
            if (version >= 5)
            {
                bool hasRide = false;
                bool hasFog = false;
                if (!ReadField(section, "sumpf_zipline_paid", state.sumpfZiplinePaid)
                    || !ReadField(section, "sumpf_zipline_lever", state.sumpfZiplineLever)
                    || !ReadOptional(section, "sumpf_zipline_switch_ms", state.sumpfZiplineSwitchMs)
                    || !ReadField(section, "sumpf_zipline_ride", hasRide))
                    return false;
                if (hasRide)
                {
                    unsigned phase = 0;
                    auto &ride = state.sumpfZiplineRide.emplace();
                    if (!ReadField(section, "sumpf_zipline_ride_state", ride.toLower, phase, ride.nodeIndex,
                            ride.remainingMs, ride.waitTicks, ride.riding, ride.spotIndex)
                        || phase > static_cast<unsigned>(SumpfZipPhase::Disengaging))
                        return false;
                    ride.phase = static_cast<SumpfZipPhase>(phase);
                }
                if (!ReadField(section, "sumpf_fog", hasFog))
                    return false;
                if (hasFog)
                {
                    auto &fog = state.sumpfFog.emplace();
                    const auto readFog = [&](const char *prefix, SumpfVolFogParams &f) {
                        return ReadField(section, prefix, f.fogStart, f.density, f.heightDensity, f.baseHeight,
                            f.color[0], f.color[1], f.color[2], f.color[3],
                            f.sunFogColor[0], f.sunFogColor[1], f.sunFogColor[2], f.sunFogColor[3],
                            f.sunFogDir[0], f.sunFogDir[1], f.sunFogDir[2], f.sunFogStartAng, f.sunFogEndAng);
                    };
                    if (!readFog("sumpf_fog_from", fog.from) || !readFog("sumpf_fog_to", fog.to)
                        || !ReadField(section, "sumpf_fog_remaining", fog.remainingMs))
                        return false;
                }
                if (!ReadField(section, "sumpf_peter_present", hasPeter))
                    return false;
            }
            if (hasPeter)
            {
                auto &peter = state.sumpfPeter.emplace();
                auto &q = peter.orientation;
                if (!ReadField(section, "sumpf_peter", peter.visible, peter.health, peter.inPhysics, peter.tethered)
                    || !vector(section, "peter_authored", peter.authoredOrigin)
                    || !vector(section, "peter_origin", peter.origin)
                    || !ReadField(section, "peter_quaternion", q[0], q[1], q[2], q[3])
                    || !vector(section, "peter_velocity", peter.velocity)
                    || !vector(section, "peter_angular_velocity", peter.angularVelocity)
                    || !ReadField(section, "peter_rope", peter.ropeAnchors, peter.ropeHealth, peter.ropeStableFrames,
                        peter.ropeSleeping, peter.ropeSettling, peter.pointCount) || peter.pointCount > peter.rope.size())
                    return false;
                for (unsigned i = 0; i < peter.pointCount; ++i)
                {
                    auto &point = peter.rope[i];
                    if (!vector(section, "rope_position", point.position)
                        || !vector(section, "rope_previous_step", point.previousStep)
                        || !vector(section, "rope_previous_frame", point.previousFrame)
                        || !ReadField(section, "rope_contact", point.contactFlags))
                        return false;
                }
            }
        }
        else if (map == "zombie_cod5_sumpf")
        {
            if (version >= 2 && !ReadField(section, "sumpf_zipline", state.sumpfZiplineCooldown.emplace()))
                return false;
            if (version >= 3 && (!ReadField(section, "sumpf_zipline_upper", state.sumpfZiplineUpper)
                || !state.sumpfZiplineUpper))
                return false;
        }
        if (map == "zombie_temple" && version >= 4)
        {
            if (!ReadField(section, "shang_pap_idle", present))
                return false;
            if (present)
            {
                auto &pap = state.shangPapIdle.emplace();
                for (unsigned i = 0; i < pap.requiredPlayers.size(); ++i)
                    if (!ReadField(section, "shang_pap_plate", pap.requiredPlayers[i], pap.pollTicks[i]))
                        return false;
            }
            if (!ReadField(section, "shang_perk_layout", present))
                return false;
            if (present)
            {
                auto &pl = state.shangPerkLayout.emplace();
                std::string tag;
                if (!(section >> tag) || tag != "shang_perk_slots")
                    return false;
                for (auto &perk : pl.slotPerks)
                    if (!(section >> perk))
                        return false;
            }
            if (!ReadField(section, "shang_power_circuit", present))
                return false;
            if (present)
            {
                auto &pc = state.shangPowerCircuit.emplace();
                if (!ReadField(section, "shang_power_circuit_state", pc.leftPulled, pc.leftDone,
                        pc.rightPulled, pc.rightDone, pc.powerOn, pc.leftWheelStarted,
                        pc.rightWheelStarted, pc.leftWheelDelayTicks, pc.rightWheelDelayTicks,
                        pc.powerOnDelayTicks))
                    return false;
            }
            if (!ReadField(section, "shang_pap_live", present))
                return false;
            if (present)
            {
                auto &pl = state.shangPapLive.emplace();
                unsigned phase = 0;
                if (!ReadField(section, "shang_pap_live_state", phase, pl.remainingTicks, pl.spinnerMask,
                        pl.platesActiveMask, pl.stairsUp, pl.playerClipSolid, pl.warningExploderActive,
                        pl.flushExploderActive, pl.rampActive, pl.timerProgressMs)
                    || !ReadField(section, "shang_pap_live_ranks", pl.requiredPlayers[0],
                        pl.requiredPlayers[1], pl.requiredPlayers[2], pl.requiredPlayers[3]))
                    return false;
                pl.phase = static_cast<ShangPapPhase>(phase);
            }
            if (!ReadField(section, "shang_minecart", present))
                return false;
            if (present)
            {
                auto &mc = state.shangMinecart.emplace();
                unsigned phase = 0;
                if (!ReadField(section, "shang_minecart_state", phase, mc.blockersBroken,
                        mc.pusherExtended, mc.forceZoneActive, mc.playerRiding, mc.remainingTicks,
                        mc.doorsClosed, mc.frontDoorsOpen, mc.switchFlipped)
                    || !vector(section, "shang_minecart_origin", mc.vehicleOrigin)
                    || !vector(section, "shang_minecart_angles", mc.vehicleAngles))
                    return false;
                mc.phase = static_cast<ShangMinecartPhase>(phase);
            }
            if (!ReadField(section, "shang_water_traps", present))
                return false;
            if (present)
            {
                auto &wt = state.shangWaterAndTraps.emplace();
                unsigned spearCount = 0;
                if (!ReadField(section, "shang_water_traps_state", wt.waterslideOpen, wt.playerOnSlide,
                        wt.waterfallActive, wt.waterfallRemainingTicks, wt.waterfallSwitchMs, spearCount)
                    || spearCount > kShangMaxSpearTraps)
                    return false;
                for (auto &g : wt.geysers)
                {
                    if (!ReadField(section, "shang_geyser", g.name, g.unlocked, g.active,
                            g.remainingTicks, g.playerRiding, g.playerProne, g.playerLaunchRemainingMs)
                        || !vector(section, "shang_geyser_launch_origin", g.playerLaunchOrigin)
                        || !vector(section, "shang_geyser_launch_vel", g.playerLaunchVel))
                        return false;
                }
                if (!ReadField(section, "shang_maze", wt.maze.pathActive, wt.maze.pathIndex,
                        wt.maze.pathCounter, wt.maze.lastStart, wt.maze.lastEnd,
                        wt.maze.collapseRemainingTicks, wt.maze.endResetWaitTicks,
                        wt.maze.activeCellMask, wt.maze.raisedWallMask, wt.maze.playerInMud))
                    return false;
                wt.activeSpearTraps.resize(spearCount);
                for (auto &st : wt.activeSpearTraps)
                {
                    if (!vector(section, "shang_spear_origin", st.origin)
                        || !ReadField(section, "shang_spear_state", st.cycleIndex, st.spearsUp, st.remainingTicks))
                        return false;
                }
            }
            if (!ReadField(section, "shang_encounters", present))
                return false;
            if (present)
            {
                auto &se = state.shangEncounters.emplace();
                bool hasNapalm = false, hasSonic = false;
                unsigned monkeyCount = 0, fireCount = 0;
                if (!ReadField(section, "shang_encounters_state", se.nextNapalmSpawnRound,
                        se.zombiesLeftBeforeNapalmSpawn, se.nextSonicSpawnRound,
                        se.zombiesLeftBeforeSonicSpawn, se.specialZombieSpawnedThisRound,
                        se.napalmForceSpawn, se.globalSonicScreamCooldownMs,
                        se.nextMonkeyStealRound, se.monkeyEscapeCount,
                        se.monkeyEscapeWithPowerupCount, hasNapalm, hasSonic,
                        monkeyCount, fireCount)
                    || monkeyCount > kShangMaxMonkeys || fireCount > kShangMaxFirePatches)
                    return false;
                if (hasNapalm)
                {
                    auto &n = se.napalm.emplace();
                    if (!vector(section, "shang_napalm_origin", n.origin)
                        || !vector(section, "shang_napalm_angles", n.angles)
                        || !ReadField(section, "shang_napalm_state", n.health, n.maxHealth,
                            n.rising, n.wet, n.wetRemainingMs, n.canExplodeRemainingMs, n.exploding))
                        return false;
                }
                if (hasSonic)
                {
                    auto &s = se.sonic.emplace();
                    if (!vector(section, "shang_sonic_origin", s.origin)
                        || !vector(section, "shang_sonic_angles", s.angles)
                        || !ReadField(section, "shang_sonic_state", s.health, s.maxHealth, s.screamCooldownMs))
                        return false;
                }
                se.monkeys.resize(monkeyCount);
                for (auto &m : se.monkeys)
                {
                    unsigned phase = 0;
                    if (!vector(section, "shang_monkey_origin", m.origin)
                        || !vector(section, "shang_monkey_angles", m.angles)
                        || !ReadField(section, "shang_monkey_state", m.health, phase,
                            m.endTimeRemainingMs, m.attackRemainingMs, std::quoted(m.stolenPowerup),
                            m.powerupGrabCount, m.powerupCycleTicks, m.powerupFreePerkEligible))
                        return false;
                    m.phase = static_cast<ShangMonkeyPhase>(phase);
                }
                se.firePatches.resize(fireCount);
                for (auto &fp : se.firePatches)
                {
                    if (!vector(section, "shang_fire_origin", fp.origin)
                        || !ReadField(section, "shang_fire_state", fp.remainingTicks, fp.radius))
                        return false;
                }
            }
        }
        else if (map == "zombie_temple" && version >= 2)
        {
            auto &pap = state.shangPapIdle.emplace();
            for (unsigned i = 0; i < pap.requiredPlayers.size(); ++i)
                if (!ReadField(section, "shang_pap_plate", pap.requiredPlayers[i], pap.pollTicks[i]))
                    return false;
        }
        if (map == "zombie_coast" && version >= 2)
        {
            if (!ReadField(section, "coast_flinger_present", present))
                return false;
            if (present)
            {
                auto &flinger = state.coastFlinger.emplace();
                if (!ReadField(section, "coast_flinger", flinger.launchTicks, flinger.warningTicks))
                    return false;
            }
            unsigned count;
            if (!ReadField(section, "coast_ziplines", count) || count > kMaximumCoastZiplines
                || (version == 2 && !count && !present))
                return false;
            state.coastZiplines.resize(count);
            for (auto &zip : state.coastZiplines)
                if (!ReadField(section, "coast_zipline", zip.path, zip.open)
                    || !vector(section, "coast_zipline_origin", zip.origin))
                    return false;
            if (version >= 5)
            {
                if (!ReadOptional(section, "coast_pap_search", state.coastPapSearchTicks)
                    || !ReadOptional(section, "coast_pap_previous_pond", state.coastPapPreviousPond))
                    return false;
                if (version >= 6)
                {
                    if (!ReadOptional(section, "coast_water_freeze_ratio", state.coastWaterFreezeRatio))
                        return false;
                }
                else if (!ReadField(section, "coast_water_freeze_ratio", state.coastWaterFreezeRatio.emplace()))
                    return false;
            }
            else
            {
                if (version >= 3 && !ReadField(section, "coast_pap_search", state.coastPapSearchTicks.emplace()))
                    return false;
                if (version >= 4 && !ReadField(section, "coast_pap_previous_pond", state.coastPapPreviousPond.emplace()))
                    return false;
            }
            if (version >= 6)
            {
                if (!ReadField(section, "coast_zipline_ride", present))
                    return false;
                if (present)
                {
                    auto &zr = state.coastZiplineRide.emplace();
                    unsigned phase = 0;
                    if (!ReadField(section, "coast_zipline_ride_state", zr.path, phase, zr.speedReduced,
                            zr.rumbleCleared, zr.weaponFireEnabled, zr.remainingTicks)
                        || !vector(section, "coast_zipline_veh_origin", zr.vehicleOrigin)
                        || !vector(section, "coast_zipline_veh_angles", zr.vehicleAngles))
                        return false;
                    zr.phase = static_cast<CoastZiplinePhase>(phase);
                }
                if (!ReadField(section, "coast_flinger_active", present))
                    return false;
                if (present)
                {
                    auto &fa = state.coastFlingerActive.emplace();
                    unsigned phase = 0;
                    if (!ReadField(section, "coast_flinger_active_state", phase, fa.remainingTicks,
                            fa.moveRemainingMs, fa.flipperPitch, fa.playerFlung, fa.playerProneFling)
                        || !vector(section, "coast_flinger_launch_origin", fa.playerLaunchOrigin)
                        || !vector(section, "coast_flinger_launch_vel", fa.playerLaunchVel)
                        || !vector(section, "coast_flinger_dest_origin", fa.playerDestOrigin))
                        return false;
                    fa.phase = static_cast<CoastFlingerPhase>(phase);
                }
                if (!ReadField(section, "coast_pap_live", present))
                    return false;
                if (present)
                {
                    auto &pl = state.coastPapLive.emplace();
                    unsigned phase = 0;
                    if (!ReadField(section, "coast_pap_live_state", phase, pl.pond, pl.remainingTicks,
                            pl.moveRemainingMs, pl.debrisHidden, pl.debrisMoveRemainingMs)
                        || !ReadOptional(section, "coast_pap_live_prev_pond", pl.previousPond)
                        || !vector(section, "coast_pap_machine_origin", pl.machineOrigin)
                        || !vector(section, "coast_pap_machine_angles", pl.machineAngles)
                        || !vector(section, "coast_pap_debris_origin", pl.debrisOrigin))
                        return false;
                    pl.phase = static_cast<CoastPapPhase>(phase);
                }
                if (!ReadField(section, "coast_environment", present))
                    return false;
                if (present)
                {
                    auto &env = state.coastEnvironment.emplace();
                    if (!ReadField(section, "coast_environment_state", env.blizzardActive, env.blizzardStep,
                            env.blizzardSubStep, env.blizzardRemainingTicks,
                            env.playerWaterMs, env.playerInWater, env.playerFrozen))
                        return false;
                }
                if (!ReadField(section, "coast_director", present))
                    return false;
                if (present)
                {
                    auto &cd = state.coastDirector.emplace();
                    unsigned phase = 0;
                    if (!ReadField(section, "coast_director_state", phase, cd.dmgTaken, cd.maxDamageTaken,
                            cd.healthState, cd.activated, cd.zombified, cd.inWater, cd.defeated,
                            cd.rewardsDropped, cd.vr11CalmRemainingMs, cd.groundHitCooldownMs,
                            cd.buffCooldownMs, cd.awayRoundsRemaining, cd.awayWaitTicks,
                            cd.maxAmmoRound, cd.maxAmmoChance, cd.maxAmmoAvailable, cd.sidequestCompleted)
                        || !vector(section, "coast_director_origin", cd.origin)
                        || !vector(section, "coast_director_angles", cd.angles))
                        return false;
                    cd.phase = static_cast<CoastDirectorPhase>(phase);
                }
                if (!ReadField(section, "coast_egg", present))
                    return false;
                if (present)
                {
                    auto &ce = state.coastEgg.emplace();
                    unsigned phase = 0;
                    if (!ReadField(section, "coast_egg_state", phase, ce.introLinesPlayed,
                            ce.fuseSpotIndex, ce.fuseCarried, ce.generatorMask,
                            ce.wheelSpot, ce.portLeverSpot, ce.starboardLeverSpot, ce.subSurfaced,
                            ce.subRetryNextRound, ce.phaseWaitTicks,
                            ce.climbRemainingMs, ce.sacrificeEssance, ce.sacrificeAccepted,
                            ce.vrilDroppedWaitingPickup, ce.vrilCarried, ce.rewardDropped,
                            ce.persistentUnlocked)
                        || !vector(section, "coast_egg_sacrifice_origin", ce.sacrificeOrigin))
                        return false;
                    ce.phase = static_cast<CoastEggPhase>(phase);
                }
            }
        }
        if (map == "zombie_cosmodrome" && version >= 2)
        {
            if (version < 4)
                return ReadField(section, "ascension_monkey_previous", state.ascensionMonkeyPreviousRound.emplace());
            if (!ReadOptional(section, "ascension_monkey_previous", state.ascensionMonkeyPreviousRound))
                return false;
            if (!ReadField(section, "ascension_lander_transit", present))
                return false;
            if (present)
            {
                unsigned phase = 0;
                auto &tr = state.ascensionLanderTransit.emplace();
                if (!ReadField(section, "ascension_lander_state", phase, tr.departStation, tr.destStation,
                        tr.activatedCalls, tr.connected, tr.called, tr.playerRiding, tr.riderLastStand,
                        tr.riderSpot, tr.remainingMs, tr.waitTicks, tr.approachTicks, tr.subLeg,
                        tr.cooldownTicks, tr.refuel)
                    || phase > static_cast<unsigned>(AscensionLanderPhase::GateOpening)
                    || !vector(section, "ascension_lander_anchor_origin", tr.anchorOrigin)
                    || !vector(section, "ascension_lander_anchor_angles", tr.anchorAngles)
                    || !vector(section, "ascension_lander_gate_north", tr.gateNorthOrigin)
                    || !vector(section, "ascension_lander_gate_south", tr.gateSouthOrigin))
                    return false;
                tr.phase = static_cast<AscensionLanderPhase>(phase);
            }
            if (!ReadField(section, "ascension_rocket", present))
                return false;
            if (present)
            {
                unsigned phase = 0;
                unsigned crashCount = 0;
                auto &rkt = state.ascensionRocket.emplace();
                if (!ReadField(section, "ascension_rocket_state", phase, rkt.subStep, rkt.remainingMs,
                        rkt.waitTicks, rkt.damageable, rkt.launchComplete, rkt.bayOpen, rkt.bayDoorsMoving,
                        rkt.bayDoorRemainingMs, crashCount)
                    || phase > static_cast<unsigned>(AscensionRocketPhase::BayDoorsOpening)
                    || crashCount > kMaximumAscensionCrashPieces
                    || !vector(section, "ascension_rocket_origin", rkt.rocketOrigin)
                    || !vector(section, "ascension_rocket_angles", rkt.rocketAngles)
                    || !vector(section, "ascension_gantry_left", rkt.gantryLeftAngles)
                    || !vector(section, "ascension_gantry_right", rkt.gantryRightAngles)
                    || !vector(section, "ascension_claw_left", rkt.clawLeftOrigin)
                    || !vector(section, "ascension_claw_right", rkt.clawRightOrigin)
                    || !vector(section, "ascension_top_door", rkt.topDoorOrigin)
                    || !vector(section, "ascension_bottom_door", rkt.bottomDoorOrigin))
                    return false;
                rkt.phase = static_cast<AscensionRocketPhase>(phase);
                rkt.crashPieces.resize(crashCount);
                for (auto &cp : rkt.crashPieces)
                {
                    if (!ReadField(section, "ascension_crash_piece", cp.moveRemainingMs, cp.rotateRemainingMs, cp.hidden)
                        || !vector(section, "ascension_crash_origin", cp.origin)
                        || !vector(section, "ascension_crash_angles", cp.angles)
                        || !vector(section, "ascension_crash_target", cp.targetOrigin))
                        return false;
                }
            }
            if (!ReadField(section, "ascension_monkey", present))
                return false;
            if (present)
            {
                unsigned machineCount = 0, packCount = 0, actorCount = 0;
                auto &mk = state.ascensionMonkey.emplace();
                if (!ReadField(section, "ascension_monkey_state", mk.spawnedPacks, mk.nextPackWaitTicks,
                        mk.aftermathWaitTicks, machineCount, packCount, actorCount)
                    || machineCount > kMaximumAscensionMachines || packCount > kMaximumAscensionPacks
                    || actorCount > kMaximumActors)
                    return false;
                mk.machines.resize(machineCount);
                for (auto &m : mk.machines)
                    if (!ReadField(section, "ascension_monkey_machine", m.perk, m.monkeyHealth, m.targeted, m.flashing))
                        return false;
                mk.packs.resize(packCount);
                for (auto &pk : mk.packs)
                    if (!ReadField(section, "ascension_monkey_pack", pk.packIndex, std::quoted(pk.perk),
                            pk.spawnedInPack, pk.spawningDone, pk.nextMonkeyWaitTicks, pk.groundHitCooldownMs))
                        return false;
                mk.monkeys.resize(actorCount);
                for (auto &ma : mk.monkeys)
                {
                    if (!ReadField(section, "ascension_monkey_actor", ma.actorIndex, ma.packIndex,
                            std::quoted(ma.perk), ma.state, ma.machineDamage, ma.attackSpot,
                            ma.chargePlayer, ma.followingPlayer, ma.dropped, ma.inLanderPod,
                            ma.podWaitTicks, ma.podMoveRemainingMs)
                        || !vector(section, "ascension_monkey_pod_origin", ma.podOrigin)
                        || !vector(section, "ascension_monkey_pod_angles", ma.podAngles))
                        return false;
                }
            }
            if (version >= 5)
            {
                if (!ReadField(section, "ascension_casimir", present))
                    return false;
                if (present)
                {
                    unsigned phase = 0;
                    auto &ac = state.ascensionCasimir.emplace();
                    if (!ReadField(section, "ascension_casimir_state", phase, ac.remainingMs,
                            ac.lightActive, ac.monkeyButtonsRevealed)
                        || phase > static_cast<unsigned>(AscensionCasimirPhase::ReroutedPower)
                        || !vector(section, "ascension_casimir_origin", ac.transformerOrigin)
                        || !vector(section, "ascension_casimir_angles", ac.transformerAngles))
                        return false;
                    ac.phase = static_cast<AscensionCasimirPhase>(phase);
                }
            }
        }
        if (map == "zombie_moon" && version >= 2)
        {
            if (!ReadField(section, "moon_core", present))
                return false;
            if (present)
            {
                auto &mc = state.moonCore.emplace();
                if (!ReadField(section, "moon_core_state", mc.onMoon, mc.everBeenOnMoon, mc.firstTeleporterUsed,
                        mc.enterNml, mc.teleporterUsed, mc.nmlLastRound, mc.prevRoundZombies, mc.lastPerkIndex,
                        mc.nmlTimer, mc.nmlDogsEnabled, mc.startSupersprint, mc.teleporterToNmlGateOpen,
                        mc.teleporterCooldownRemainingMs, mc.teleporterExitNmlGateOpen, mc.papHackedThisVisit,
                        mc.papGateRemainingMs, mc.hasHackerPickupOrigin, mc.malfunctioningPadMask)
                    || !vector(section, "moon_hacker_origin", mc.hackerPickupOrigin)
                    || !vector(section, "moon_hacker_angles", mc.hackerPickupAngles))
                    return false;
            }
            if (!ReadField(section, "moon_hazards", present))
                return false;
            if (present)
            {
                auto &mh = state.moonHazards.emplace();
                if (!ReadField(section, "moon_hazard_masks", mh.brokenGlassMask, mh.breachedAudioZoneMask, mh.diggerMoving))
                    return false;
                for (unsigned i = 0; i < kMoonDiggerCount; ++i)
                {
                    unsigned phase = 0;
                    auto &d = mh.diggers[i];
                    if (!ReadField(section, "moon_digger", phase, d.breached, d.blocked, d.hacked,
                            d.hackedBeforeBreached, d.remainingMs)
                        || phase > static_cast<unsigned>(MoonDiggerPhase::Retracting)
                        || !vector(section, "moon_digger_origin", d.tracksOrigin))
                        return false;
                    d.phase = static_cast<MoonDiggerPhase>(phase);
                }
            }
            if (!ReadField(section, "moon_astronaut", present))
                return false;
            if (present)
            {
                auto &ma = state.moonAstronaut.emplace();
                if (!ReadField(section, "moon_astronaut_state", ma.health, ma.maxHealth, ma.headbuttCooldownMs)
                    || !vector(section, "moon_astronaut_origin", ma.origin)
                    || !vector(section, "moon_astronaut_angles", ma.angles))
                    return false;
            }
            if (!ReadField(section, "moon_solo_quest", present))
                return false;
            if (present)
            {
                auto &mq = state.moonSoloQuest.emplace();
                if (!ReadField(section, "moon_solo_quest_state", mq.ss1Done, mq.oscButtonsFree, mq.oscReleaseComplete,
                        mq.oscTermsHacked, mq.be1Started, mq.be1Complete, mq.ctt1Active, mq.ctt1Fill, mq.ctt1MaxFill,
                        mq.firstTanksCharged, mq.samSwitchThrown, mq.firstTanksDrained, mq.samRevealed,
                        mq.platesPhase, mq.wirePhase, mq.datalogsCompleted, mq.carryingDatalog)
                    || !vector(section, "moon_be_origin", mq.beOrigin))
                    return false;
            }
        }
        return true;
    };
    const unsigned mechanicsVersion = !hasCoreProviders ? 1
        : map == "zombie_coast" ? 6
        : (map == "zombie_cod5_sumpf" || map == "zombie_pentagon" || map == "zombie_cosmodrome") ? 5
        : map == "zombie_temple" ? 4
        : (map == "zombie_theater" || map == "zombie_cod5_prototype") ? 3
        : (map == "zombie_cod5_factory" || map == "zombie_moon") ? 2 : 1;
    if (hasMechanics && !ReadVersionedProvider(input, "mechanics_" + std::string(map), world.unknownWorldProvider,
        readMechanics, mechanicsVersion, maxProviderBytes))
        return Fail(error, "invalid map mechanics provider");
    return true;
}

fs::path Bank(const fs::path &root, std::string_view map, unsigned slot, unsigned bank)
{
    return root / map / ("slot-" + std::to_string(slot) + "." + std::to_string(bank) + ".zmsnapshot");
}

struct BankResult {
    SlotState state = SlotState::Empty;
    std::optional<Capture> capture;
    SlotRevision revision;
};

BankResult ReadBank(const fs::path &path, std::string_view map, std::string *decodeError = nullptr)
{
    std::error_code ec;
    const auto type = fs::symlink_status(path, ec).type();
    if (type == fs::file_type::not_found)
        return {};
    if (ec || type != fs::file_type::regular)
        return {SlotState::Unreadable, {}};
    const auto size = fs::file_size(path, ec);
    if (ec || size == 0 || size > maxBytes)
        return {SlotState::Unreadable, {}};

    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    Capture capture;
    std::string error;
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size))
        || input.peek() != std::char_traits<char>::eof()
        || !DecodeCapture(bytes, capture, decodeError ? *decodeError : error) || capture.map != map)
        return {SlotState::Unreadable, {}};
    const SlotRevision revision{capture.generation, checkpoint::Crc32(bytes.data(), bytes.size())};
    return {SlotState::Valid, std::move(capture), revision};
}

bool WriteFile(const fs::path &path, std::string_view contents)
{
    // One writer owns a slot. Exclusive create also prevents adopting a
    // stale temporary file or following a link at this path.
    std::FILE *file = std::fopen(path.string().c_str(), "wbx");
    if (!file)
        return false;
    bool ok = std::fwrite(contents.data(), 1, contents.size(), file) == contents.size()
        && std::fflush(file) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(file)) == 0;
#else
    ok = ok && fsync(fileno(file)) == 0;
#endif
    return std::fclose(file) == 0 && ok;
}

constexpr std::string_view thumbnailMagic = "ZMSAVER-NX-THUMBNAIL 1\n";
constexpr std::size_t maxThumbnailHeader = 128;
constexpr auto thumbnailBytes = std::tuple_size_v<Thumbnail>;

std::unique_ptr<Thumbnail> ReadThumbnailBank(const fs::path &path, SlotRevision revision)
{
    std::error_code ec;
    if (fs::symlink_status(path, ec).type() != fs::file_type::regular || ec)
        return {};
    const auto size = fs::file_size(path, ec);
    if (ec || size <= thumbnailBytes || size > thumbnailBytes + maxThumbnailHeader)
        return {};

    std::ifstream input(path, std::ios::binary);
    std::array<char, maxThumbnailHeader> header{};
    const auto headerSize = static_cast<std::size_t>(size - thumbnailBytes);
    if (!input.read(header.data(), static_cast<std::streamsize>(headerSize)))
        return {};
    std::string_view text(header.data(), headerSize);
    if (!text.starts_with(thumbnailMagic) || text.back() != '\n')
        return {};
    text.remove_prefix(thumbnailMagic.size());
    std::istringstream fields{std::string(text)};
    fields.imbue(std::locale::classic());
    SlotRevision stored;
    std::uint32_t checksum;
    if (!(fields >> stored.generation >> stored.checksum >> checksum) || stored != revision
        || (fields >> std::ws).peek() != std::char_traits<char>::eof())
        return {};

    auto pixels = std::make_unique<Thumbnail>();
    if (!input.read(reinterpret_cast<char *>(pixels->data()), static_cast<std::streamsize>(pixels->size()))
        || input.peek() != std::char_traits<char>::eof()
        || checkpoint::Crc32(pixels->data(), pixels->size()) != checksum)
        return {};
    return pixels;
}

void PublishThumbnail(fs::path destination, SlotRevision revision, const Thumbnail &thumbnail)
{
    destination.replace_extension(".zmthumb");
    auto temporary = destination;
    temporary += ".pending";
    std::error_code ec;
    fs::remove(temporary, ec);
    if (ec)
        return;
    std::string bytes(thumbnailMagic);
    bytes += std::to_string(revision.generation) + ' ' + std::to_string(revision.checksum) + ' '
        + std::to_string(checkpoint::Crc32(thumbnail.data(), thumbnail.size())) + '\n';
    bytes.append(reinterpret_cast<const char *>(thumbnail.data()), thumbnail.size());
    if (WriteFile(temporary, bytes) && ReadThumbnailBank(temporary, revision))
    {
        fs::remove(destination, ec);
        if (!ec)
            fs::rename(temporary, destination, ec);
    }
    std::error_code ignored;
    fs::remove(temporary, ignored);
}

bool ValidSlot(unsigned slot)
{
    return slot >= 1 && slot <= kSlots;
}

unsigned ActiveBank(const BankResult (&banks)[2])
{
    if (!banks[1].capture)
        return 0;
    return !banks[0].capture || banks[1].capture->generation > banks[0].capture->generation ? 1 : 0;
}

bool ConflictingBanks(const BankResult (&banks)[2])
{
    return banks[0].capture && banks[1].capture && banks[0].revision.generation == banks[1].revision.generation
        && banks[0].revision != banks[1].revision;
}
}

bool IsBlockerKind(std::string_view kind)
{
    return kind == "zombie_door" || kind == "zombie_debris" || kind == "zombie_airlock_buy";
}

bool BuildLoadout(const Capture &capture,
    const std::function<std::optional<ResolvedWeapon>(std::string_view)> &byName,
    const std::function<std::optional<ResolvedWeapon>(unsigned)> &byIndex,
    Loadout &out, std::string &error)
{
    if (capture.weapons.empty() || capture.weapons.size() > kMaximumWeapons)
        return Fail(error, "invalid weapon count");

    Loadout plan;
    std::vector<unsigned> requiredAlternates;
    const auto set = [](std::vector<AmmoAmount> &pools, int id, int count, bool allowUnlimitedClip) {
        if (id == 0)
            return count == 0;
        // The player-state snapshot encodes ammo indices in 11 bits and counts in 10.
        // Unlimited-ammo weapons (e.g. Death Machine) keep their clip size under clipIndex -1.
        if ((id < 0 && !(allowUnlimitedClip && id == -1)) || id > 2047 || count < 0 || count > 1023)
            return false;
        const auto existing = std::ranges::find(pools, id, &AmmoAmount::id);
        if (existing != pools.end())
            return existing->count == count;
        if (pools.size() == kMaximumWeapons)
            return false;
        pools.push_back({id, count});
        return true;
    };
    const auto ammunition = [&](const ResolvedWeapon &weapon, int clip, int reserve) {
        return set(plan.clips, weapon.clipIndex, clip, true) && set(plan.reserves, weapon.ammoIndex, reserve, false);
    };
    for (const auto &saved : capture.weapons)
    {
        const auto actual = byName(saved.name);
        if (!actual || !actual->index || std::ranges::find(plan.held, actual->index) != plan.held.end())
            return Fail(error, "unregistered or duplicate weapon in this map");
        plan.held.push_back(actual->index);
        if (!ammunition(*actual, saved.clip, saved.reserve))
            return Fail(error, "invalid or conflicting ammo pool");
        if (actual->alternate)
        {
            const auto alternate = byIndex(actual->alternate);
            if (!alternate || alternate->index != actual->alternate
                || !ammunition(*alternate, saved.alternateClip, saved.alternateReserve))
                return Fail(error, "alternate weapon or ammo incompatible with this map");
            requiredAlternates.push_back(alternate->index);
        }
        else if (saved.alternateClip || saved.alternateReserve)
            return Fail(error, "capture contains ammo without an alternate weapon");

        if (saved.name == capture.activeWeapon && actual->selectable)
            plan.selected = actual->index;
    }
    for (unsigned alternate : requiredAlternates)
        if (std::ranges::find(plan.held, alternate) == plan.held.end())
            return Fail(error, "capture is missing a held alternate weapon");
    if (!plan.selected && !(InHolsteredTeleport(capture) && capture.activeWeapon.empty()))
        return Fail(error, "capture has no supported active weapon");

    out = std::move(plan);
    error.clear();
    return true;
}

bool IsMapSupported(std::string_view map)
{
    constexpr std::string_view names[] = {
        "zombie_theater", "zombie_pentagon", "zombie_cosmodrome", "zombie_coast",
        "zombie_temple", "zombie_moon", "zombie_cod5_prototype", "zombie_cod5_asylum",
        "zombie_cod5_sumpf", "zombie_cod5_factory",
    };
    return std::ranges::find(names, map) != std::end(names);
}

bool CanRestorePlayerInternal(const Capture &capture, bool allowPoweredMoon)
{
    if (!capture.player)
        return false;
    const auto &player = *capture.player;
    if (player.moonEnvironment && ((!allowPoweredMoon && player.moonEnvironment->powered) || player.motionUnsettled
        || (!player.onStaticGround && !player.motion) || (player.stance != 0 && !player.groundPose)))
        return false;
    constexpr std::string_view regularPerks[] = {"specialty_armorvest", "specialty_fastreload", "specialty_rof",
        "specialty_longersprint", "specialty_flakjacket", "specialty_deadshot"};
    const auto supportedPerk = [&](std::string_view perk) {
        if (perk == "specialty_quickrevive")
            return player.quickRevive && player.quickRevive->lives == 1;
        if (perk == "specialty_additionalprimaryweapon")
            return player.equipment.has_value();
        return std::ranges::find(regularPerks, perk) != std::end(regularPerks);
    };
    const bool linkedVehicle = InTeleportBlackBox(capture) || InSumpfZiplineRide(capture)
        || InAscensionLanderRide(capture) || InCoastLinkedRide(capture) || InShangLinkedRide(capture);
    const bool holsteredTeleport = InHolsteredTeleport(capture);
    return capture.points && *capture.points >= 0
        && (player.weaponReady || player.reload || player.reloadLeft || player.bolt || player.sprintAction || player.weaponRecovery
            || player.dualFireRight || player.dualFireLeft || player.offhandAction
            || linkedVehicle || holsteredTeleport)
        && (capture.movementType == 0 || (capture.movementType == 6 && player.lastStand)
            || (capture.movementType == 1 && linkedVehicle))
        && capture.health > 0 && capture.health <= capture.maxHealth
        && (!player.scoreTotal || *player.scoreTotal >= 0)
        && (player.perks.empty() || (player.perkOrderKnown && player.perksDrank
            && *player.perksDrank >= static_cast<int>(player.perks.size())
            && std::ranges::all_of(player.perks, supportedPerk)))
        && (!player.quickRevive || !player.quickRevive->lives
            || std::ranges::find(player.perks, "specialty_quickrevive") != player.perks.end()
            || (player.lastStand && player.lastStand->waitingToRevive))
        && (std::ranges::find(capture.weapons, capture.activeWeapon, &Weapon::name) != capture.weapons.end()
            || (capture.activeWeapon.empty() && holsteredTeleport));
}

bool CanRestorePlayer(const Capture &capture, bool allowPoweredMoon)
{
    return CanRestorePlayerInternal(capture, allowPoweredMoon);
}

std::optional<int> StockLateRoundHealth(int round)
{
    if (round < 16)
        return {};
    int health = 150 + 8 * 100;
    for (int i = 10; i <= round; ++i)
    {
        const int gain = static_cast<int>(static_cast<float>(health) * 0.1f);
        if (health > std::numeric_limits<int>::max() - gain)
            return {};
        health += gain;
    }
    return health;
}

bool IsValidMixedRound(const MixedRound &mixed, int round)
{
    constexpr std::array dogHealth{400, 900, 1300, 1600};
    return round >= 16 && mixed.dogRoundCount >= 2 && mixed.dogRoundCount <= round
        && mixed.dogHealth == dogHealth[std::min(mixed.dogRoundCount - 2, 3)]
        && (!mixed.huntedBy || (*mixed.huntedBy >= 0 && *mixed.huntedBy < std::numeric_limits<int>::max()));
}

bool CanRestartWaveInternal(const Capture &capture, bool allowAttachedBlades)
{
    constexpr std::string_view maps[] = {"zombie_coast", "zombie_temple", "zombie_pentagon", "zombie_cosmodrome",
        "zombie_moon", "zombie_cod5_prototype", "zombie_cod5_asylum", "zombie_cod5_sumpf", "zombie_cod5_factory", "zombie_theater"};
    if (capture.unknownActorProvider || capture.unknownWorldProvider || !capture.wave)
        return false;
    const bool hasTransition = capture.wave->transition.has_value();
    const bool hasSpecial = capture.wave->specialRound.has_value();
    if (!hasTransition && !hasSpecial && !capture.wave->ordinarySpawner.value_or(capture.map != "zombie_theater"))
        return false;
    const auto *spawns = capture.world && capture.world->ordinarySpawns ? &*capture.world->ordinarySpawns : nullptr;
    const bool lateRules = spawns && capture.wave->enemyHealth && StockLateRoundHealth(capture.round) == capture.wave->enemyHealth
        && (capture.map == "zombie_cod5_factory"
            ? spawns->mixedRound && !spawns->unmixedLateRound && IsValidMixedRound(*spawns->mixedRound, capture.round)
                && capture.wave->nextSpecialRounds[kDogScheduleIndex].value_or(0) > capture.round
            : spawns->unmixedLateRound && !spawns->mixedRound && !spawns->mixed);
    const bool laterOrdinary = (hasSpecial || capture.wave->ordinarySpawner == true)
        && (capture.round <= 15 || lateRules);
    const bool minRoundOk = hasTransition ? capture.round >= 1 : capture.round >= 2;
    const bool activeOk = hasTransition ? (capture.wave->transition->phase == WaveTransitionPhase::ChalkOneUp || !capture.wave->active)
        : capture.wave->active;
    return std::ranges::find(maps, std::string_view(capture.map)) != std::end(maps)
        && minRoundOk && (capture.round <= 4 || laterOrdinary || hasTransition) && CanRestorePlayerInternal(capture, true) && activeOk
        && capture.wave->powered && capture.wave->spawnDelay && capture.wave->moveSpeed && capture.blockers
        && (!capture.world || !capture.world->unknownWorldProvider)
        && (capture.player->perks.empty() || capture.player->equipment)
        && (capture.map != "zombie_cosmodrome" || !capture.wave->nextSpecialRounds[kAscensionMonkeyScheduleIndex]
            || (capture.world && capture.world->mapMechanics && capture.world->mapMechanics->ascensionMonkeyPreviousRound))
        && (!WaveNeedsWorldReplay(capture) || CanRestoreWorld(capture, allowAttachedBlades))
        && std::ranges::none_of(capture.wave->nextSpecialRounds,
            [&](const auto &n) { return n && *n > 0 && *n <= capture.round; });
}

bool CanRestartWave(const Capture &capture)
{
    return CanRestartWaveInternal(capture, false)
        && (!capture.world || capture.world->attachedBlades.empty());
}

bool WaveNeedsWorldReplay(const Capture &capture)
{
    if (capture.world && capture.wave && (capture.world->initialPower != capture.wave->powered
        || capture.world->shangSwitchMask.value_or(0)
        || capture.world->blockersUnsettled
        || (capture.world->mapMechanics && capture.world->mapMechanics->sumpfPeter)))
        return true;
    return capture.blockers && std::ranges::any_of(*capture.blockers, [](const Blocker &b) {
        return b.initialTriggers != b.remainingTriggers || b.initialEnabled != b.remainingEnabled;
    });
}

bool HasRestorablePowerups(const WorldRuntime &world)
{
    return world.powerupsIdle || world.fireSale || world.bonfireSale || !world.liveDrops.empty()
        || std::ranges::any_of(world.powerupTimers, &std::optional<PowerupTimer>::has_value);
}

static bool HasUnsettledWindowMotion(const WorldRuntime &world)
{
    return std::ranges::any_of(world.windows, [](const Window &window) {
        return window.activeRepairTicks || std::ranges::any_of(window.boards, [](const WindowBoard &board) {
            return board.repair.has_value();
        });
    });
}

static bool HasSupportedWavePlayerState(const Capture &capture)
{
    const auto &player = *capture.player;
    return !player.injuryUnsettled && !player.motionUnsettled && !player.aimUnsettled && !player.sprintUnsettled
        && (capture.health == capture.maxHealth || player.recovery || player.lastStand)
        && (player.onStaticGround || player.moverGround || player.motion
            || InTeleportBlackBox(capture) || InSumpfZiplineRide(capture)
            || InAscensionLanderRide(capture) || InCoastLinkedRide(capture) || InShangLinkedRide(capture))
        && (player.stance == 0 || player.groundPose);
}

bool IsValidSumpfPeter(const SumpfPeter &saved)
{
    const auto withinWorld = [](const Vector &value) {
        return std::ranges::all_of(value, [](float f) { return std::isfinite(f) && std::abs(f) < 65536.f; });
    };
    float norm = 0;
    for (const float component : saved.orientation)
        norm += component * component;
    if (!withinWorld(saved.authoredOrigin) || !withinWorld(saved.origin) || !(norm >= .999f && norm <= 1.001f)
        || !withinWorld(saved.velocity) || !withinWorld(saved.angularVelocity)
        || (saved.inPhysics && !saved.visible) || (saved.tethered && !saved.inPhysics)
        || (!saved.inPhysics && (saved.velocity != Vector{} || saved.angularVelocity != Vector{}))
        || saved.ropeAnchors > (kPeterBodyAnchor | kPeterWorldAnchor)
        || saved.ropeHealth < 0 || saved.ropeStableFrames > 1000000u
        || (saved.ropeSleeping && saved.ropeSettling) || saved.pointCount < 2 || saved.pointCount > saved.rope.size())
        return false;
    for (unsigned i = 0; i < saved.pointCount; ++i)
    {
        const auto &point = saved.rope[i];
        if (!withinWorld(point.position) || !withinWorld(point.previousStep) || !withinWorld(point.previousFrame)
            || point.contactFlags > 3)
            return false;
    }
    return true;
}

bool IsValidWeaponAim(const WeaponAim &aim)
{
    return aim.fraction >= 0 && aim.fraction <= 1 && aim.exitDelayMs <= 60000
        && (!aim.exitDelayMs || aim.fraction == 1)
        && aim.breathMs <= 65535 && aim.breathScale >= 0 && aim.breathScale <= 16
        && (!aim.holdingBreath || (aim.fraction == 1 && aim.breathMs))
        && aim.zoomSelection >= 0 && aim.zoomSelection < std::numeric_limits<int>::max() && aim.zoomLatchAgeMs <= 41;
}

bool IsValidSprintRecovery(const SprintRecovery &sprint)
{
    return sprint.startAgeMs <= 60000 && sprint.endAgeMs >= -800
        && sprint.endAgeMs <= static_cast<int>(sprint.startAgeMs)
        && sprint.startAllowanceMs <= 16383 && sprint.durationMs <= 16383 && sprint.cooldownMs <= 16383;
}

bool IsValidBoltAction(const BoltAction &bolt)
{
    return bolt.remainingMs && bolt.remainingMs <= kMaximumReloadMs && bolt.shotCount <= 7
        && bolt.boltDelayMs <= bolt.remainingMs && (bolt.afterBolt == !bolt.boltDelayMs);
}

bool IsValidWeaponRecovery(const WeaponRecovery &recovery)
{
    using enum WeaponRecoveryPhase;
    const bool pendingEvent = recovery.phase == MeleeWindup || recovery.phase == FireWindup
        || recovery.phase == MeleeChargeWindup;
    const bool zeroRemainingAllowed = recovery.phase == ContFireLoop || recovery.phase == DiveLoop
        || recovery.phase == SwimIn;
    if (recovery.phase > NightVisionRemove || (!zeroRemainingAllowed && !recovery.remainingMs)
        || recovery.remainingMs > kMaximumReloadMs
        || (pendingEvent ? (!recovery.actionDelayMs || recovery.actionDelayMs > recovery.remainingMs) : recovery.actionDelayMs != 0))
        return false;
    if (recovery.phase == AfterShot)
        return recovery.shotCount <= 7;
    if (recovery.phase == BurstCooldown)
        return recovery.shotCount >= 2 && recovery.shotCount <= 4 && !recovery.aimedAnimation;
    if (recovery.phase == BurstBetweenShots)
        return recovery.shotCount >= 1 && recovery.shotCount < 4;
    if (recovery.phase >= DiveIn && recovery.phase <= DiveOut)
        return !recovery.shotCount; // aimedAnimation carries emptyWeapon bit for dive anim variants (48/49/50 vs 45/46/47).
    return !recovery.shotCount && !recovery.aimedAnimation;
}

bool IsValidOffhandAction(const OffhandAction &offhand)
{
    using enum OffhandPhase;
    if (offhand.phase > End || !SafeName(offhand.weapon)
        || offhand.remainingMs > kMaximumReloadMs || offhand.grenadeTimeLeftMs > kMaximumReloadMs
        || offhand.actionDelayMs > offhand.remainingMs
        || (offhand.emptyPrimary && offhand.phase != End))
        return false;
    if (offhand.phase == Start)
        return !offhand.remainingMs && !offhand.actionDelayMs && offhand.grenadeTimeLeftMs > 0;
    if (offhand.phase == Hold)
        return offhand.remainingMs > 0 && offhand.actionDelayMs > 0;
    return offhand.remainingMs > 0 && !offhand.actionDelayMs
        && (offhand.phase == Throw || !offhand.grenadeTimeLeftMs);
}

bool IsValidHandFireClock(const HandFireClock &fire)
{
    return fire.remainingMs && fire.remainingMs <= kMaximumReloadMs && fire.fireDelayMs <= fire.remainingMs
        && fire.shotCount <= 1 && (!fire.fireDelayMs || !fire.shotCount);
}

bool IsValidSprintAction(const SprintAction &sprint)
{
    if (sprint.phase > SprintPhase::Exit || sprint.remainingMs > kMaximumReloadMs
        || ((sprint.phase == SprintPhase::Loop) != (sprint.remainingMs == 0))
        || ((sprint.phase == SprintPhase::Exit) == sprint.active.has_value()))
        return false;
    if (!sprint.active)
        return true;
    const auto &run = *sprint.active;
    return run.elapsedMs <= 60000 && (!run.previousEndAgeMs
            || (*run.previousEndAgeMs > run.elapsedMs && *run.previousEndAgeMs <= static_cast<unsigned>(std::numeric_limits<int>::max())))
        && run.allowanceMs && run.allowanceMs <= 16383 && run.durationMs <= 16383 && run.cooldownMs <= 16383;
}

bool IsValidPlayerMotion(const PlayerMotion &motion, bool onGround)
{
    if (motion.jumpAgeMs > kJumpInputLockoutMs || !(motion.aimSpreadScale >= 0 && motion.aimSpreadScale <= 255)
        || motion.bobCycle > 255 || (motion.jumpOriginZ && !(std::abs(*motion.jumpOriginZ) <= 1.0e7f))
        || (motion.landingStun && motion.knockback) || motion.waterLevel > 5
        || ((motion.waterLevel >= 4) != motion.waterBreath.has_value()))
        return false;
    if (motion.waterBreath)
    {
        const auto &breath = *motion.waterBreath;
        if (breath.breathMs > 5000000 || breath.damageIntervalMs > 5000000 || breath.damage > 5000
            || static_cast<std::int64_t>(breath.ageMs) < -static_cast<std::int64_t>(breath.damageIntervalMs))
            return false;
    }
    if (motion.waterLevel)
        return !motion.jumpOriginZ && !motion.movementTimeMs && !motion.landingStun && !motion.knockback;
    if (motion.knockback)
        return motion.movementTimeMs > 0 && motion.movementTimeMs <= kKnockbackMs;
    if (motion.landingStun)
        return onGround && motion.movementTimeMs > 0 && motion.movementTimeMs <= kLandingStunMs;
    if (motion.movementTimeMs)
        return motion.jumpOriginZ && motion.movementTimeMs <= kJumpSlowdownMs;
    return !onGround || motion.jumpOriginZ || motion.jumpAgeMs < kJumpInputLockoutMs
        || motion.aimSpreadScale || motion.bobCycle;
}

static bool HasSupportedKinoSpawnerState(const Capture &capture)
{
    return capture.map != "zombie_theater" || capture.wave->powered == 0
        || (capture.world && capture.world->mapMechanics
            && (capture.world->mapMechanics->kinoRoofSpawnersReady
                || capture.world->mapMechanics->kinoCurtain
                || capture.world->mapMechanics->kinoRoof));
}

bool ValidTransientEquipmentForReplay(const Capture &capture, bool allowAttachedBlades)
{
    const auto &world = *capture.world;
    if (world.plantedMines)
        return false;
    if (!allowAttachedBlades && !world.attachedBlades.empty())
        return false;
    return std::ranges::all_of(world.flyingMines, [](const auto &mine) {
            return mine.fuseMs >= 500 && mine.fuseMs <= 60000;
        })
        && std::ranges::all_of(world.flyingBlades, [](const auto &blade) {
            return blade.remainingMs != 0
                && std::ranges::any_of(blade.velocity, [](float value) { return std::abs(value) >= 1.0f; });
        })
        && std::ranges::all_of(world.attachedBlades, [&](const auto &blade) {
            return blade.actorBindingKnown && blade.actorIndex < capture.actors.size()
                && capture.actors[blade.actorIndex].runtime
                && capture.actors[blade.actorIndex].className == blade.actorClassname
                && !blade.boneName.empty();
        });
}

bool CanResumeRemainingWave(const Capture &capture)
{
    const bool hasTransition = capture.wave && capture.wave->transition.has_value();
    const bool hasSpecial = capture.wave && capture.wave->specialRound.has_value();
    const bool spawnCountOk = hasTransition || (hasSpecial && capture.remainingSpawns)
        || (capture.remainingSpawns && *capture.remainingSpawns > 0);
    const bool coastLiveReady = capture.map != "zombie_coast"
        || (capture.world && capture.world->mapMechanics && capture.world->mapMechanics->coastWaterFreezeRatio
            && capture.world->mapMechanics->coastEnvironment);
    const bool shangLiveReady = capture.map != "zombie_temple"
        || (capture.world && capture.world->mapMechanics && capture.world->mapMechanics->shangEncounters
            && capture.world->mapMechanics->shangWaterAndTraps);
    const bool moonLiveReady = capture.map != "zombie_moon"
        || (capture.world && capture.world->mapMechanics && capture.world->mapMechanics->moonCore);
    const bool noOrdinaryActors = std::ranges::none_of(capture.actors, [&](const Actor &actor) {
        return !(capture.map == "zombie_coast" && IsCoastDirectorActor(actor))
            && !(capture.map == "zombie_temple" && IsShangSpecialActor(actor))
            && !(capture.map == "zombie_moon" && IsMoonAstronautActor(actor));
    });
    return CanRestartWave(capture) && HasSupportedWavePlayerState(capture) && HasSupportedKinoSpawnerState(capture)
        && coastLiveReady && shangLiveReady && moonLiveReady && noOrdinaryActors && spawnCountOk
        && capture.wave->elapsedMs && (hasTransition || hasSpecial || capture.wave->enemyHealth)
        && (!capture.world || ((!capture.world->ordinarySpawnsObserved || capture.world->ordinarySpawns)
            && !capture.world->bladesUnsettled && !capture.world->trapsUnsettled && !capture.world->windowsUnsettled
            && !HasUnsettledWindowMotion(*capture.world)
            && !capture.world->wallBuysUnsettled && !capture.world->blockersUnsettled
            && ValidTransientEquipmentForReplay(capture, false)
            && (!capture.world->mapMechanics || !capture.world->mapMechanics->unsettled)
            && (!capture.world->powerupsMeasured || HasRestorablePowerups(*capture.world))));
}

bool SupportsOrdinaryActorRestore(std::string_view map)
{
    return map == "zombie_cod5_prototype" || map == "zombie_cod5_asylum"
        || map == "zombie_cod5_sumpf" || map == "zombie_cod5_factory"
        || map == "zombie_theater" || map == "zombie_pentagon" || map == "zombie_cosmodrome"
        || map == "zombie_coast" || map == "zombie_temple" || map == "zombie_moon";
}

bool IsStockLiveDrop(std::string_view name)
{
    constexpr std::string_view names[]{
        "nuke", "insta_kill", "double_points", "full_ammo", "carpenter", "fire_sale", "bonfire_sale",
        "free_perk", "minigun", "tesla", "random_weapon", "bonus_points_player", "bonus_points_team",
        "lose_points_team", "lose_perk", "empty_clip", "monkey_swarm"
    };
    return std::ranges::find(names, name) != std::end(names);
}

bool IsStockActorGait(std::string_view gait)
{
    if (gait == "crawl_hand_1" || gait == "crawl_hand_2")
        return true;
    if (gait.empty())
        return false;
    const auto number = gait.back();
    gait.remove_suffix(1);
    return number >= '1' && ((gait == "walk" && number <= '8') || (gait == "run" && number <= '6')
        || (gait == "sprint" && number <= '4') || (gait == "crawl" && number <= '6')
        || (gait == "crawl_sprint" && number <= '3'));
}

bool IsValidActorPath(const ActorPath &path)
{
    constexpr unsigned stockFlags = 0x3ff;
    if (path.points.empty() || path.points.size() > kActorPathPoints || !path.activePoints
        || path.activePoints > path.points.size() || path.lookaheadNode >= path.activePoints || (path.flags & ~stockFlags)
        || (path.negotiationNode && *path.negotiationNode >= path.activePoints)
        || !Finite(path.goal) || !Finite(path.currentPoint) || !Finite(path.lookaheadDirection)
        || path.ageMs > 3600000 || path.retryMs > 500 || path.increases > 32767 || path.reductions > 32767
        || !(path.currentLength >= 0 && path.currentLength <= 32768.0f)
        || !(path.lookaheadDistance >= 0 && path.lookaheadDistance <= 32768.0f)
        || !(path.lookaheadAmount >= 0 && path.lookaheadAmount <= 1.e9f)
        || !(path.distanceToNextNode >= 0 && path.distanceToNextNode <= 32768.0f)
        || std::ranges::any_of(path.forwardDirection, [](float value) { return !(std::abs(value) <= 1.001f); })
        || std::ranges::any_of(path.lookaheadDirection, [](float value) { return !(std::abs(value) <= 1.001f); })
        || (path.distanceToNextNode != 0 && path.lookaheadNode + 1 >= path.activePoints))
        return false;
    for (std::size_t i = 0; i < path.points.size(); ++i)
    {
        const auto &point = path.points[i];
        if (!Finite(point.origin) || point.node < -1 || point.node >= 65535
            || (point.node < 0 && i > 0) || (i && point.node == path.points[i - 1].node))
            return false;
        if (i && point.origin[0] == path.points[i - 1].origin[0] && point.origin[1] == path.points[i - 1].origin[1])
            return false;
    }
    return true;
}

bool IsValidActorMotion(const ActorMotion &motion)
{
    const auto angles = [](const auto &values) {
        return std::ranges::all_of(values, [](float value) { return std::abs(value) <= 360.0f; });
    };
    return std::ranges::all_of(motion.velocity, [](float value) { return std::abs(value) <= 4096.0f; })
        && std::abs(motion.yawVelocity) <= 4096.0f && motion.footstepMs < kActorFootstepIntervalMs
        && motion.historyCursor < motion.history.size()
        && (motion.targetName.empty() || (!motion.targetsPlayer && SafeName(motion.targetName) && Finite(motion.targetOrigin)))
        && motion.teamDodgeMs <= 60000 && motion.teamWaitMs <= 60000
        && (!motion.enemyNotifyMs || ((motion.targetsPlayer || !motion.targetName.empty())
            && *motion.enemyNotifyMs <= kActorEnemyNotifyMs))
        && (!motion.pursuit || (motion.pursuit->pollTicks > 0 && motion.pursuit->pollTicks <= kActorPursuitPollTicks
            && motion.pursuit->deadlineMs >= -100 && motion.pursuit->deadlineMs <= 3000))
        && (!motion.follow || (motion.pursuit && Finite(motion.follow->goal) && motion.follow->goalHeight >= 80.0f
            && motion.follow->goalHeight <= 1024.0f && motion.follow->pollTicks > 0
            && motion.follow->pollTicks <= kActorPursuitPollTicks))
        && (!motion.path || (motion.follow && IsValidActorPath(*motion.path)))
        && (!motion.facing || (motion.facing->codeMode >= 1 && motion.facing->codeMode <= 6
            && motion.facing->scriptMode <= 6 && angles(motion.facing->look) && angles(motion.facing->codeAngles)
            && angles(motion.facing->scriptAngles) && std::abs(motion.facing->bodyGoal) <= 360.0f))
        && std::ranges::all_of(motion.history, [](const auto &direction) {
            return std::abs(direction[0]) <= 1.001f && std::abs(direction[1]) <= 1.001f;
        });
}

bool IsValidActorAction(const ActorAction &action)
{
    if (!SafeName(action.clip) || !SafeName(action.followupClip, true)
        || !(action.phase >= 0 && action.phase < 1)
        || !(action.rate >= .25f && action.rate <= 4.f))
        return false;
    if (action.meleeMs)
        return action.followupClip.empty() && *action.meleeMs >= -3600000 && *action.meleeMs <= 3300 && action.rate == 1
            && action.painAgeMs == 0 && !action.playerLastAttacker;
    return !action.meleeClaim && !action.interruptible && action.painAgeMs <= 10000
        && (!action.playerLastAttacker || action.painAgeMs < 500);
}

bool IsValidActorAppearance(const ActorAppearance &appearance)
{
    const auto damage = static_cast<unsigned>(appearance.damage);
    if (!SafeName(appearance.body) || !SafeName(appearance.head, true) || !SafeName(appearance.helmet, true)
        || appearance.attachments.size() > kMaximumActorAttachments
        || damage > static_cast<unsigned>(ActorTorsoDamage::NoLegs)
        || (damage > static_cast<unsigned>(ActorTorsoDamage::Guts) && appearance.hasLegs)
        || (damage && damage <= appearance.damageModels.size() && appearance.body != appearance.damageModels[damage - 1])
        || !std::ranges::all_of(appearance.damageModels, [](const auto &model) { return SafeName(model, true); })
        || (appearance.helmetPoppedByPlayer && !appearance.helmet.empty())
        || (appearance.headGibbed && (!appearance.head.empty() || !appearance.helmet.empty()))
        || (!appearance.head.empty() && appearance.head == appearance.helmet))
        return false;
    for (auto item = appearance.attachments.begin(); item != appearance.attachments.end(); ++item)
    {
        if (!SafeName(item->model) || !SafeName(item->tag, true)
            || std::any_of(appearance.attachments.begin(), item, [&](const auto &prior) {
                return prior.model == item->model && prior.tag == item->tag;
            }))
            return false;
    }
    const auto attached = [&](const auto &model) {
        return model.empty() || std::ranges::any_of(appearance.attachments, [&](const auto &part) {
            return part.model == model && part.tag.empty();
        });
    };
    return attached(appearance.head) && attached(appearance.helmet);
}

bool IsStockBlade(std::string_view weapon)
{
    constexpr std::string_view names[]{"knife_ballistic_zm", "knife_ballistic_upgraded_zm",
        "knife_ballistic_bowie_zm", "knife_ballistic_bowie_upgraded_zm"};
    return std::ranges::find(names, weapon) != std::end(names);
}

bool CanRestoreOrdinaryActors(const Capture &capture)
{
    const auto *special = capture.wave && capture.wave->specialRound ? &*capture.wave->specialRound : nullptr;
    const bool coastLiveReady = capture.map != "zombie_coast"
        || (capture.world && capture.world->mapMechanics && capture.world->mapMechanics->coastWaterFreezeRatio
            && capture.world->mapMechanics->coastEnvironment);
    const bool shangLiveReady = capture.map != "zombie_temple"
        || (capture.world && capture.world->mapMechanics && capture.world->mapMechanics->shangEncounters
            && capture.world->mapMechanics->shangWaterAndTraps);
    const bool moonLiveReady = capture.map != "zombie_moon"
        || (capture.world && capture.world->mapMechanics && capture.world->mapMechanics->moonCore);
    const bool hasOrdinaryActor = std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return !IsCoastDirectorActor(actor) && !IsShangSpecialActor(actor) && !IsMoonAstronautActor(actor);
    });
    return CanRestartWaveInternal(capture, true) && SupportsOrdinaryActorRestore(capture.map)
        && coastLiveReady && shangLiveReady && moonLiveReady && HasSupportedKinoSpawnerState(capture)
        && hasOrdinaryActor && capture.remainingSpawns && capture.wave->elapsedMs
        && (special || capture.wave->enemyHealth)
        && HasSupportedWavePlayerState(capture)
        && capture.world && (!capture.world->ordinarySpawnsObserved || capture.world->ordinarySpawns)
        && !capture.world->bladesUnsettled && !capture.world->trapsUnsettled && !capture.world->windowsUnsettled
        && !HasUnsettledWindowMotion(*capture.world)
        && !capture.world->wallBuysUnsettled && !capture.world->blockersUnsettled
        && ValidTransientEquipmentForReplay(capture, true)
        && (!capture.world->mapMechanics || !capture.world->mapMechanics->unsettled)
        && HasRestorablePowerups(*capture.world)
        && std::ranges::all_of(capture.actors, [&](const auto &actor) {
            if (IsCoastDirectorActor(actor))
                return capture.map == "zombie_coast" && !actor.runtime && capture.world->mapMechanics->coastDirector.has_value();
            if (IsShangSpecialActor(actor))
                return capture.map == "zombie_temple" && !actor.runtime && capture.world->mapMechanics->shangEncounters.has_value();
            if (IsMoonAstronautActor(actor))
                return capture.map == "zombie_moon" && !actor.runtime && capture.world->mapMechanics->moonAstronaut.has_value();
            if (!actor.runtime)
                return false;
            if (actor.className == "actor_zombie_dog")
            {
                if (!actor.runtime->dog)
                    return false;
                if (special && special->kind == SpecialRoundKind::Dog && special->enemyHealth > 0)
                    return actor.runtime->maxHealth == special->enemyHealth
                        || actor.runtime->maxHealth == special->enemyHealth * 4;
                const auto *mixed = capture.world->ordinarySpawns && capture.world->ordinarySpawns->mixedRound
                    ? &*capture.world->ordinarySpawns->mixedRound : nullptr;
                return mixed ? (actor.runtime->maxHealth == mixed->dogHealth
                    || actor.runtime->maxHealth == mixed->dogHealth * 4) : (actor.runtime->maxHealth > 0);
            }
            if (actor.className == "actor_zombie_electrician")
                return capture.map == "zombie_pentagon" && actor.runtime->thief && actor.runtime->maxHealth > 0;
            if (IsAscensionMonkeyClass(actor.className))
                return capture.map == "zombie_cosmodrome" && actor.runtime->maxHealth > 0
                    && special && special->kind == SpecialRoundKind::Monkey
                    && capture.world->mapMechanics && capture.world->mapMechanics->ascensionMonkey;
            if (!capture.wave->enemyHealth)
                return false;
            const int expectedHealth = (actor.className == "actor_zombie_quad" || actor.className == "actor_zombie_moon_quad")
                ? static_cast<int>(*capture.wave->enemyHealth * 0.75f) : *capture.wave->enemyHealth;
            return actor.runtime->maxHealth == expectedHealth;
        });
}

const char *PowerSwitch(std::string_view map)
{
    if (map == "zombie_cod5_factory")
        return "use_power_switch";
    if (map == "zombie_cod5_asylum")
        return "use_master_switch";
    if (map == "zombie_theater" || map == "zombie_pentagon" || map == "zombie_cosmodrome" || map == "zombie_coast"
        || map == "zombie_moon")
        return "use_elec_switch";
    return nullptr;
}

unsigned PowerOpenedDoorTriggers(std::string_view map, const WorldStep &step)
{
    if (step.action != WorldAction::Door)
        return 0;
    if (map == "zombie_theater" && step.target == "theater_to_foyer_door")
        return 2;
    if (map == "zombie_cod5_asylum" && step.target == "auto180")
        return 1;
    if (map == "zombie_cod5_factory"
        && (step.target == "outside_south_east_door" || step.target == "outside_south_west_door"))
        return 1;
    return 0;
}

const char *BlockerKind(WorldAction action)
{
    switch (action)
    {
    case WorldAction::Door:
        return "zombie_door";
    case WorldAction::Debris:
        return "zombie_debris";
    case WorldAction::Airlock:
        return "zombie_airlock_buy";
    default:
        return nullptr;
    }
}

const Blocker *FindBlocker(const Capture &capture, const WorldStep &step)
{
    const auto *kind = BlockerKind(step.action);
    if (!capture.blockers || !kind)
        return nullptr;
    const auto found = std::ranges::find_if(*capture.blockers, [&](const Blocker &b) {
        return b.kind == kind && b.target == step.target;
    });
    return found == capture.blockers->end() ? nullptr : &*found;
}

bool CanRestoreWorld(const Capture &capture, bool allowAttachedBlades)
{
    if (!CanRestorePlayerInternal(capture, true) || capture.unknownWorldProvider || !capture.world || capture.world->unknownWorldProvider
        || !capture.world->progression || !capture.blockers || !capture.wave)
        return false;
    const auto &world = *capture.world;
    if (!ValidTransientEquipmentForReplay(capture, allowAttachedBlades))
        return false;
    const auto &steps = *world.progression;
    unsigned changedGroups = 0;
    for (const auto &b : *capture.blockers)
        if (b.initialTriggers != b.remainingTriggers || b.initialEnabled != b.remainingEnabled)
            ++changedGroups;

    const auto powerChanged = world.initialPower != capture.wave->powered;
    const bool shang = capture.map == "zombie_temple";
    const auto *powerSwitch = PowerSwitch(capture.map);
    const int expectedShangPowered = shang && world.mapMechanics && world.mapMechanics->shangPowerCircuit
        ? static_cast<int>(world.mapMechanics->shangPowerCircuit->powerOn)
        : (world.shangSwitchMask ? static_cast<int>(*world.shangSwitchMask == 3) : 0);
    if (shang && (!world.shangSwitchMask || world.initialPower != 0
        || capture.wave->powered != expectedShangPowered))
        return false;
    if (!shang && powerChanged && (world.initialPower != 0 || capture.wave->powered != 1 || !powerSwitch))
        return false;

    bool sawPower = false;
    unsigned shangSwitchMask = 0;
    unsigned blockerActions = 0;
    for (const auto &step : steps)
    {
        if (step.action == WorldAction::Power)
        {
            if (shang)
            {
                const auto found = std::ranges::find(shangPowerSwitches, step.target, &ShangPowerSwitch::trigger);
                if (found == shangPowerSwitches.end())
                    return false;
                const unsigned bit = 1u << (found - shangPowerSwitches.begin());
                if (shangSwitchMask & bit)
                    return false;
                shangSwitchMask |= bit;
            }
            else if (!powerChanged || sawPower || !powerSwitch || step.target != powerSwitch)
                return false;
            sawPower = true;
            continue;
        }
        ++blockerActions;
        const auto *b = FindBlocker(capture, step);
        if (!b || !b->initialEnabled || b->remainingEnabled)
            return false;
        if (const unsigned electricTriggers = PowerOpenedDoorTriggers(capture.map, step))
        {
            const bool powerOrderOk = capture.map == "zombie_cod5_asylum"
                ? (!powerChanged || sawPower) : sawPower;
            if (!capture.wave->powered || !powerOrderOk
                || b->initialTriggers != electricTriggers || b->initialEnabled != electricTriggers)
                return false;
        }
        if ((step.action == WorldAction::Door || step.action == WorldAction::Airlock)
            && b->remainingTriggers != b->initialTriggers)
            return false;
        if (step.action == WorldAction::Debris && b->remainingTriggers)
            return false;
    }
    return blockerActions == changedGroups && (shang ? shangSwitchMask == *world.shangSwitchMask : sawPower == powerChanged);
}

bool CanLoadCapture(const Capture &capture, RestoreMode mode)
{
    const bool holstered = capture.activeWeapon.empty();
    if (capture.weapons.empty() || (holstered && !InHolsteredTeleport(capture)))
        return false;

    switch (mode)
    {
    case RestoreMode::Loadout:
        return !holstered;
    case RestoreMode::Player:
        return !InHolsteredTeleport(capture) && !InSumpfZiplineRide(capture)
            && !InAscensionLanderRide(capture) && !InCoastLinkedRide(capture)
            && !InShangLinkedRide(capture) && CanRestorePlayer(capture);
    case RestoreMode::Wave:
        return CanRestartWave(capture);
    case RestoreMode::World:
        return CanRestoreWorld(capture);
    case RestoreMode::RemainingWave:
        return CanResumeRemainingWave(capture) || CanRestoreOrdinaryActors(capture);
    }
    return false;
}

bool EncodeCapture(const Capture &capture, std::string &bytes, std::string &error)
{
    const char *invalidReason = nullptr;
    if (!ValidInternal(capture, &invalidReason) || capture.unknownActorProvider || capture.unknownPlayerProvider
        || capture.unknownWorldProvider || (capture.world && capture.world->unknownWorldProvider))
    {
        if (!invalidReason)
        {
            if (capture.unknownActorProvider) invalidReason = "unk_actor_provider";
            else if (capture.unknownPlayerProvider) invalidReason = "unk_player_provider";
            else if (capture.unknownWorldProvider) invalidReason = "unk_world_provider";
            else if (capture.world && capture.world->unknownWorldProvider) invalidReason = "unk_world_rt_provider";
            else invalidReason = "other";
        }
        return Fail(error, (std::string("invalid capture fields: ") + invalidReason).c_str());
    }

    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<float>::max_digits10)
        << "map " << capture.map << '\n'
        << "identity " << capture.mapIdentity << ' ' << capture.scriptIdentity << '\n'
        << "generation " << capture.generation << '\n'
        << "timestamp " << capture.timestamp << '\n'
        << "round " << capture.round << '\n'
        << "server_time " << capture.serverTime << '\n'
        << "remaining_spawns " << (capture.remainingSpawns ? std::to_string(*capture.remainingSpawns) : "-") << '\n'
        << "points " << (capture.points ? std::to_string(*capture.points) : "-") << '\n';
    WriteVector(out, "origin", capture.origin);
    WriteVector(out, "angles", capture.angles);
    WriteVector(out, "velocity", capture.velocity);
    out << "player " << capture.health << ' ' << capture.maxHealth << ' ' << capture.movementType << '\n'
        << "active_weapon " << std::quoted(capture.activeWeapon) << '\n'
        << "weapons " << capture.weapons.size() << '\n';
    for (const auto &weapon : capture.weapons)
        out << "weapon " << weapon.name << ' ' << weapon.clip << ' ' << weapon.reserve << ' '
            << weapon.alternateClip << ' ' << weapon.alternateReserve << ' ' << weapon.model << ' '
            << weapon.camo << ' ' << weapon.lens << ' ' << weapon.reticle << ' ' << weapon.reticleColor
            << ' ' << weapon.needsRechamber << '\n';
    const bool actorV11 = std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return actor.runtime && (actor.runtime->dog || actor.runtime->quad || actor.runtime->thief);
    });
    const bool actorV10 = actorV11 || std::ranges::any_of(capture.actors, [](const Actor &actor) {
        if (!actor.runtime)
            return false;
        const auto &rt = *actor.runtime;
        return rt.bleed || rt.elemental
            || (rt.appearance && (!rt.appearance->hasLegs || rt.appearance->headGibbed
                || rt.appearance->damage > ActorTorsoDamage::Guts))
            || (rt.motion && (!rt.motion->targetName.empty() || rt.motion->meleeCharge
                || rt.motion->teamDodgeMs || rt.motion->teamWaitMs
                || (rt.motion->path && rt.motion->path->negotiationNode)));
    });
    const bool actorActions = actorV10 || capture.stockScriptSources || std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return actor.runtime && actor.runtime->action;
    });
    const bool actorGaitPhase = actorActions || std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return actor.runtime && actor.runtime->animation && actor.runtime->animation->gaitPhase;
    });
    const bool actorAppearance = actorGaitPhase || std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return actor.runtime && actor.runtime->appearance;
    });
    const bool detailedMotion = actorAppearance || std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return actor.runtime && actor.runtime->motion && (actor.runtime->motion->path || actor.runtime->motion->facing);
    });
    const bool followingActors = detailedMotion || std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return actor.runtime && actor.runtime->motion && actor.runtime->motion->follow;
    });
    const bool movingActors = followingActors || std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return actor.runtime && actor.runtime->motion;
    });
    const bool animatedActors = movingActors || std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return actor.runtime && actor.runtime->animation;
    });
    const bool timedActors = animatedActors || std::ranges::any_of(capture.actors, [](const Actor &actor) {
        return actor.runtime && actor.runtime->failsafe;
    });
    WriteProvider(out, "match_actors", [&](std::ostream &out) {
        out << "actors " << capture.actors.size() << '\n';
        if (actorActions)
            out << "actor_script_sources " << capture.stockScriptSources << '\n';
        for (const auto &actor : capture.actors)
        {
            out << "actor " << actor.className << ' ' << actor.health << '\n';
            WriteVector(out, "origin", actor.origin);
            WriteVector(out, "angles", actor.angles);
            out << "damage_taken " << (actor.damageTaken ? std::to_string(*actor.damageTaken) : "-") << '\n'
                << "damage_limit " << (actor.damageLimit ? std::to_string(*actor.damageLimit) : "-") << '\n'
                << "health_state " << std::quoted(actor.healthState) << '\n';
            out << "actor_runtime " << actor.runtime.has_value() << '\n';
            if (actor.runtime)
            {
                const auto &runtime = *actor.runtime;
                out << "actor_spawner " << runtime.spawner.name << ' ' << std::quoted(runtime.spawner.target) << '\n';
                WriteVector(out, "actor_spawner_origin", runtime.spawner.origin);
                out << "actor_vitals " << runtime.maxHealth << ' ' << runtime.speed << '\n';
                if (timedActors)
                {
                    out << "actor_failsafe " << runtime.failsafe.has_value() << '\n';
                    if (runtime.failsafe)
                    {
                        out << "actor_failsafe_ticks " << runtime.failsafe->remainingTicks << '\n';
                        WriteVector(out, "actor_failsafe_origin", runtime.failsafe->previousOrigin);
                        WriteOptional(out, "actor_failsafe_board", runtime.failsafe->boardAgeMs);
                    }
                }
                if (animatedActors)
                {
                    out << "actor_animation " << runtime.animation.has_value() << '\n';
                    if (runtime.animation)
                    {
                        const auto &anim = *runtime.animation;
                        out << "actor_gait " << anim.set << ' ' << anim.gait << ' ' << anim.originalSpeed << ' ' << anim.deathCount << '\n';
                        WriteOptional(out, "actor_death_clip", anim.deathIndex);
                        if (actorGaitPhase)
                            WriteOptional(out, "actor_gait_phase", anim.gaitPhase);
                    }
                }
                if (movingActors)
                {
                    out << "actor_motion " << runtime.motion.has_value() << '\n';
                    if (runtime.motion)
                    {
                        const auto &motion = *runtime.motion;
                        WriteVector(out, "actor_velocity", motion.velocity);
                        out << "actor_motion_state " << motion.yawVelocity << ' ' << motion.footstepMs << ' '
                            << motion.historyCursor << ' ' << motion.targetsPlayer << '\n';
                        WriteOptional(out, "actor_enemy_notify_ms", motion.enemyNotifyMs);
                        out << "actor_pursuit " << motion.pursuit.has_value() << '\n';
                        if (motion.pursuit)
                            out << "actor_pursuit_wait " << motion.pursuit->pollTicks << ' ' << motion.pursuit->deadlineMs << '\n';
                        if (followingActors)
                        {
                            out << "actor_follow " << motion.follow.has_value() << '\n';
                            if (motion.follow)
                            {
                                WriteVector(out, "actor_follow_goal", motion.follow->goal);
                                out << "actor_follow_wait " << motion.follow->goalHeight << ' ' << motion.follow->pollTicks << '\n';
                            }
                        }
                        if (detailedMotion)
                        {
                            out << "actor_path " << motion.path.has_value() << '\n';
                            if (motion.path)
                            {
                                const auto &p = *motion.path;
                                out << "actor_path_header " << p.points.size() << ' ' << p.activePoints << ' '
                                    << p.lookaheadNode << ' ' << p.flags << '\n';
                                WriteVector(out, "actor_path_goal", p.goal);
                                WriteVector(out, "actor_path_point", p.currentPoint);
                                WriteVector(out, "actor_path_look", p.lookaheadDirection);
                                out << "actor_path_cursor " << p.forwardDirection[0] << ' ' << p.forwardDirection[1] << ' '
                                    << p.currentLength << ' ' << p.lookaheadDistance << ' ' << p.lookaheadAmount << ' '
                                    << p.distanceToNextNode << '\n';
                                out << "actor_path_clock " << p.ageMs << ' ' << p.retryMs << ' ' << p.increases << ' ' << p.reductions << '\n';
                                for (const auto &point : p.points)
                                    out << "actor_path_node " << point.node << ' ' << point.origin[0] << ' '
                                        << point.origin[1] << ' ' << point.origin[2] << '\n';
                                if (actorV10)
                                    WriteOptional(out, "actor_path_neg", p.negotiationNode);
                            }
                            out << "actor_facing " << motion.facing.has_value() << '\n';
                            if (motion.facing)
                            {
                                const auto &f = *motion.facing;
                                out << "actor_facing_look " << f.look[0] << ' ' << f.look[1] << ' ' << f.bodyGoal
                                    << ' ' << f.codeMode << ' ' << f.scriptMode << '\n';
                                WriteVector(out, "actor_facing_code", f.codeAngles);
                                WriteVector(out, "actor_facing_script", f.scriptAngles);
                            }
                        }
                        for (const auto &direction : motion.history)
                            out << "actor_move_direction " << direction[0] << ' ' << direction[1] << '\n';
                        if (actorV10)
                        {
                            out << "actor_motion_ext " << std::quoted(motion.targetName) << ' ' << motion.meleeCharge
                                << ' ' << motion.teamDodgeMs << ' ' << motion.teamWaitMs << '\n';
                            WriteVector(out, "actor_target_origin", motion.targetOrigin);
                        }
                    }
                }
                if (actorAppearance)
                {
                    out << "actor_appearance " << runtime.appearance.has_value() << '\n';
                    if (runtime.appearance)
                    {
                        const auto &a = *runtime.appearance;
                        out << "actor_body " << a.body << ' ' << std::quoted(a.head) << ' ' << std::quoted(a.helmet)
                            << ' ' << static_cast<unsigned>(a.damage) << ' ' << a.helmetPoppedByPlayer
                            << ' ' << a.attachments.size() << '\n';
                        out << "actor_damage_models";
                        for (const auto &model : a.damageModels)
                            out << ' ' << std::quoted(model);
                        out << '\n';
                        for (const auto &part : a.attachments)
                            out << "actor_attachment " << part.model << ' ' << std::quoted(part.tag) << ' ' << part.ignoreCollision << '\n';
                        out << "actor_hidden_parts";
                        for (const auto word : a.hiddenParts)
                            out << ' ' << word;
                        out << '\n';
                        if (actorV10)
                            out << "actor_body_ext " << a.hasLegs << ' ' << a.headGibbed << '\n';
                    }
                }
                if (actorActions)
                {
                    out << "actor_action " << runtime.action.has_value() << '\n';
                    if (runtime.action)
                    {
                        const auto &action = *runtime.action;
                        out << "actor_action_clip " << action.clip << ' ' << action.phase << ' ' << action.rate << '\n'
                            << "actor_action_followup " << std::quoted(action.followupClip) << '\n'
                            << "actor_action_state " << action.meleeClaim << ' ' << action.interruptible << ' '
                            << action.painAgeMs << ' ' << action.playerLastAttacker << '\n';
                        WriteOptional(out, "actor_melee_ms", action.meleeMs);
                    }
                }
                if (actorV10)
                {
                    out << "actor_bleed " << runtime.bleed.has_value() << '\n';
                    if (runtime.bleed)
                        out << "actor_bleed_state " << runtime.bleed->remainingTicks << ' ' << runtime.bleed->damage
                            << ' ' << std::quoted(runtime.bleed->mod) << ' ' << runtime.bleed->playerAttacker << '\n';
                    out << "actor_elemental " << runtime.elemental.has_value() << '\n';
                    if (runtime.elemental)
                        out << "actor_elemental_state " << runtime.elemental->fireTicks << ' '
                            << runtime.elemental->electricTicks << ' ' << runtime.elemental->freezeDamage << '\n';
                }
                if (actorV11)
                {
                    out << "actor_dog " << runtime.dog.has_value() << '\n';
                    if (runtime.dog)
                        out << "actor_dog_state " << runtime.dog->fireDog << ' ' << runtime.dog->visible << ' '
                            << runtime.dog->spawnWaitTicks << ' ' << runtime.dog->targetsPlayer << '\n';
                    out << "actor_quad " << runtime.quad.has_value() << '\n';
                    if (runtime.quad)
                        out << "actor_quad_state " << runtime.quad->canExplode << ' ' << runtime.quad->trailActive << '\n';
                    out << "actor_thief " << runtime.thief.has_value() << '\n';
                    if (runtime.thief)
                    {
                        const auto &t = *runtime.thief;
                        out << "actor_thief_state " << std::quoted(t.thiefState) << ' ' << std::quoted(t.thiefSpeed) << ' '
                            << t.enteredLevel << ' ' << t.bonfire << ' ' << t.canSpeedUp << ' ' << t.victimSeen << ' '
                            << t.pregameDamage << ' ' << t.endgameDamage << ' ' << t.speedDamage << ' '
                            << t.chaseDamage << ' ' << t.freezegunDamage << ' ' << std::quoted(t.stolenWeapon) << ' '
                            << t.exitPortalIndex << ' ' << t.portalLightMask << ' ' << t.chaseSpeedWaitTicks << ' '
                            << t.freezeCountdownTicks << ' ' << t.portalOverrideTicks << ' ' << t.hasWorldGun << '\n';
                        WriteOptional(out, "actor_thief_portal_override", t.portalOverrideIndex);
                    }
                }
            }
        }
    }, actorV11 ? 11 : actorV10 ? 10 : actorActions ? 9 : actorGaitPhase ? 8 : actorAppearance ? 7 : detailedMotion ? 6 : followingActors ? 5 : movingActors ? 4 : animatedActors ? 3 : timedActors ? 2 : 1);
    out << "blockers " << (capture.blockers ? std::to_string(capture.blockers->size()) : "-") << '\n';
    if (capture.blockers)
        for (const auto &item : *capture.blockers)
            out << "blocker " << item.kind << ' ' << item.target << ' '
                << item.initialTriggers << ' ' << item.initialEnabled << ' '
                << item.remainingTriggers << ' ' << item.remainingEnabled << '\n';
    const bool nativeMotion = capture.player && (capture.player->motion || capture.player->motionUnsettled);
    const bool extendedReload = capture.player && (capture.player->reloadLeft || !capture.player->quickReloadWeapons.empty()
        || (capture.player->reload && capture.player->reload->phase >= ReloadPhase::QuickMagazine));
    const bool fireWindup = capture.player && capture.player->weaponRecovery
        && capture.player->weaponRecovery->phase == WeaponRecoveryPhase::FireWindup;
    const bool weaponLowering = capture.player && capture.player->weaponRecovery
        && capture.player->weaponRecovery->phase >= WeaponRecoveryPhase::Lower;
    const bool waterState = capture.player && capture.player->motion
        && (capture.player->motion->waterLevel || capture.player->motion->waterBreath);
    const bool injuryContinuation = capture.player && capture.player->recovery
        && (capture.player->recovery->overlay || capture.player->recovery->pendingDamage);
    const bool alternateState = capture.player && (!capture.player->alternatePrimary.empty()
        || (capture.player->weaponRecovery && capture.player->weaponRecovery->phase >= WeaponRecoveryPhase::AlternateRaise));
    const bool meleeAction = alternateState || (capture.player && capture.player->weaponRecovery
        && capture.player->weaponRecovery->phase >= WeaponRecoveryPhase::MeleeWindup);
    const bool weaponRecovery = capture.player && (capture.player->weaponRecovery || !capture.player->previouslyRaisedWeapons.empty() || alternateState);
    const bool weaponCycles = weaponRecovery || (capture.player && (capture.player->bolt || capture.player->sprintAction
        || capture.player->recoilLockMs));
    const bool extendedControls = weaponCycles || (capture.player && (capture.player->aim || capture.player->aimUnsettled
        || capture.player->sprintRecovery || capture.player->sprintUnsettled || capture.player->barrierReward));
    unsigned playerVersion = 1;
    if (capture.player)
    {
        const auto &player = *capture.player;
        if (player.weaponPowerup || player.lastStand)
            playerVersion = 16;
        else if (injuryContinuation)
            playerVersion = 15;
        else if (waterState)
            playerVersion = 14;
        else if (weaponLowering)
            playerVersion = 13;
        else if (player.moonEnvironment)
            playerVersion = 12;
        else if (fireWindup)
            playerVersion = 11;
        else if (alternateState)
            playerVersion = 10;
        else if (meleeAction)
            playerVersion = 9;
        else if (weaponRecovery)
            playerVersion = 8;
        else if (weaponCycles)
            playerVersion = 7;
        else if (extendedControls)
            playerVersion = 6;
        else if (extendedReload)
            playerVersion = 5;
        else if (nativeMotion)
            playerVersion = 4;
        else if (player.injuryUnsettled || player.reload || (player.recovery && player.recovery->transition))
            playerVersion = 3;
        else if (player.moverGround)
            playerVersion = 2;
        if (player.dualFireRight || player.dualFireLeft)
            playerVersion = 18;
        else if (weaponLowering)
            playerVersion = 17;
        const bool extendedWeaponV19 = (player.weaponRecovery && player.weaponRecovery->phase > WeaponRecoveryPhase::AlternateLower)
            || player.meleeCharge || player.offhandAction || !player.weaponHeats.empty()
            || player.weaponSpinLerp > 0.0f || player.mapItems
            || (player.sprintAction && !player.onStaticGround);
        if (extendedWeaponV19)
            playerVersion = 19;
        if (player.lastStand && player.lastStand->scoreLostWhenDowned > 0)
            playerVersion = 20;
    }
    WriteProvider(out, "player_runtime", [&](std::ostream &out) {
        out << "player_runtime " << capture.player.has_value() << '\n';
        if (capture.player)
        {
            const auto &p = *capture.player;
            out << "selection " << std::quoted(p.offhand) << ' ' << std::quoted(p.melee) << ' ' << std::quoted(p.stowed) << '\n'
                << "pose " << p.stance << ' ' << p.onStaticGround << ' ' << p.weaponReady << '\n'
                << "scoreboard " << p.kills << ' ' << p.headshots << ' ' << p.downs << ' ' << p.revives << '\n'
                << "perks " << p.perks.size() << ' ' << p.perkOrderKnown << '\n';
            for (const auto &perk : p.perks)
                out << "perk " << perk << '\n';
            WriteOptional(out, "score_total", p.scoreTotal);
            WriteOptional(out, "perks_drank", p.perksDrank);
            out << "ground_pose " << p.groundPose.has_value() << '\n';
            if (p.groundPose)
                WriteVector(out, "prone_angles", p.groundPose->proneAngles);
            out << "quick_revive " << p.quickRevive.has_value() << '\n';
            if (p.quickRevive)
                out << "revive_uses " << p.quickRevive->purchases << ' ' << p.quickRevive->lives << '\n';
            out << "equipment " << p.equipment.has_value() << '\n';
            if (p.equipment)
            {
                const auto &equipment = *p.equipment;
                out << "grenades " << std::quoted(equipment.lethal) << ' ' << std::quoted(equipment.tactical) << '\n';
                out << "carried_mine " << std::quoted(equipment.mine) << '\n';
                out << "mule_kick " << std::quoted(equipment.muleKickThird) << ' ' << std::quoted(equipment.muleKickLost) << '\n';
                for (const auto &slot : equipment.slots)
                    out << "action_slot " << slot.type << ' ' << std::quoted(slot.weapon) << '\n';
            }
            out << "health_recovery " << p.recovery.has_value() << '\n';
            if (p.recovery)
                out << "recovery_clock " << p.recovery->hurtAgeMs << ' ' << p.recovery->regenDelayMs << ' ' << p.recovery->oldRatio << ' '
                    << p.recovery->lastInvulRatio << '\n';
            const bool extended = playerVersion >= 3;
            if (extended)
                out << "extended_mover_ground " << p.moverGround.has_value() << '\n';
            if (p.moverGround)
            {
                const auto &ground = *p.moverGround;
                out << "mover_ground " << ground.platform << ' ' << ground.contact << '\n';
                WriteVector(out, "mover_origin", ground.origin);
                WriteVector(out, "mover_angles", ground.angles);
            }
            if (extended)
                out << "injury_unsettled " << p.injuryUnsettled << '\n'
                    << "has_injury_transition " << (p.recovery && p.recovery->transition) << '\n';
            if (p.recovery && p.recovery->transition)
            {
                const auto &injury = *p.recovery->transition;
                out << "injury_transition " << injury.invulnerabilityTicks << ' ' << injury.blurRemainingMs << ' '
                    << injury.blurRadius << ' ' << injury.longDelayMs << ' ' << injury.entityVeryHurt << ' ' << injury.justRed << '\n';
            }
            if (extended)
                out << "has_weapon_reload " << p.reload.has_value() << '\n';
            if (p.reload)
                out << "weapon_reload " << static_cast<unsigned>(p.reload->phase) << ' '
                    << p.reload->remainingMs << ' ' << p.reload->ammoDelayMs << '\n';
            if (playerVersion >= 4)
            {
                out << "motion_unsettled " << p.motionUnsettled << '\n'
                    << "has_player_motion " << p.motion.has_value() << '\n';
                if (p.motion)
                {
                    const auto &motion = *p.motion;
                    WriteOptional(out, "jump_origin_z", motion.jumpOriginZ);
                    out << "player_motion " << motion.jumpAgeMs << ' ' << motion.movementTimeMs << ' '
                        << motion.landingStun << ' ' << motion.knockback << ' '
                        << motion.aimSpreadScale << ' ' << motion.bobCycle << '\n';
                    if (playerVersion >= 14)
                    {
                        out << "water_level " << motion.waterLevel << '\n';
                        if (motion.waterBreath)
                        {
                            const auto &breath = *motion.waterBreath;
                            out << "water_breath " << breath.ageMs << ' ' << breath.breathMs << ' '
                                << breath.damageIntervalMs << ' ' << breath.damage << '\n';
                        }
                    }
                }
            }
            if (playerVersion >= 5)
            {
                out << "has_left_reload " << p.reloadLeft.has_value() << '\n';
                if (p.reloadLeft)
                    out << "left_reload " << static_cast<unsigned>(p.reloadLeft->phase) << ' '
                        << p.reloadLeft->remainingMs << ' ' << p.reloadLeft->ammoDelayMs << '\n';
                out << "quick_reload_weapons " << p.quickReloadWeapons.size() << '\n';
                for (const auto &name : p.quickReloadWeapons)
                    out << "quick_reload_weapon " << name << '\n';
            }
            if (playerVersion >= 6)
            {
                out << "aim_state " << p.aimUnsettled << ' ' << p.aim.has_value() << '\n';
                if (p.aim)
                {
                    const auto &aim = *p.aim;
                    out << "weapon_aim " << aim.fraction << ' ' << aim.exitDelayMs << ' ' << aim.requested << ' '
                        << aim.breathMs << ' ' << aim.breathScale << ' ' << aim.holdingBreath << ' '
                        << aim.zoomSelection << ' ' << aim.zoomLatchAgeMs << ' ' << aim.zoomLatch << '\n';
                }
                out << "sprint_state " << p.sprintUnsettled << ' ' << p.sprintRecovery.has_value() << '\n';
                if (p.sprintRecovery)
                {
                    const auto &sprint = *p.sprintRecovery;
                    out << "sprint_recovery " << sprint.startAgeMs << ' ' << sprint.endAgeMs << ' ' << sprint.startAllowanceMs << ' '
                        << sprint.durationMs << ' ' << sprint.cooldownMs << ' ' << sprint.delayed << ' ' << sprint.releaseRequired << '\n';
                }
                WriteOptional(out, "barrier_reward", p.barrierReward);
            }
            if (playerVersion >= 7)
            {
                out << "recoil_lock " << p.recoilLockMs << '\n';
                out << "has_bolt_action " << p.bolt.has_value() << '\n';
                if (p.bolt)
                {
                    const auto &bolt = *p.bolt;
                    out << "bolt_action " << bolt.remainingMs << ' ' << bolt.boltDelayMs << ' ' << bolt.shotCount << ' '
                        << bolt.afterBolt << ' ' << bolt.aimedAnimation << '\n';
                }
                out << "has_sprint_action " << p.sprintAction.has_value() << '\n';
                if (p.sprintAction)
                {
                    const auto &sprint = *p.sprintAction;
                    out << "sprint_action " << static_cast<unsigned>(sprint.phase) << ' ' << sprint.remainingMs << ' '
                        << sprint.emptyWeapon << ' ' << sprint.active.has_value() << '\n';
                    if (sprint.active)
                    {
                        const auto &run = *sprint.active;
                        out << "active_sprint " << run.elapsedMs << ' ' << run.allowanceMs << ' ' << run.durationMs << ' '
                            << run.cooldownMs << ' ' << run.delayed << '\n';
                        WriteOptional(out, "sprint_previous_end", run.previousEndAgeMs);
                    }
                }
            }
            if (playerVersion >= 8)
            {
                out << "has_weapon_recovery " << p.weaponRecovery.has_value() << '\n';
                if (p.weaponRecovery)
                {
                    const auto &recovery = *p.weaponRecovery;
                    out << "weapon_recovery " << static_cast<unsigned>(recovery.phase) << ' ' << recovery.remainingMs
                        << ' ' << recovery.shotCount << ' ' << recovery.aimedAnimation << '\n';
                    if (playerVersion >= 9)
                        out << "weapon_action_delay " << recovery.actionDelayMs << '\n';
                    if (playerVersion >= 13)
                        out << "weapon_switch_target " << std::quoted(recovery.switchWeapon) << '\n';
                }
                out << "raised_weapons " << p.previouslyRaisedWeapons.size() << '\n';
                for (const auto &name : p.previouslyRaisedWeapons)
                    out << "raised_weapon " << name << '\n';
                if (playerVersion >= 10)
                    out << "alternate_primary " << std::quoted(p.alternatePrimary) << '\n';
            }
            if (playerVersion >= 13)
                out << "has_moon_environment " << p.moonEnvironment.has_value() << '\n';
            if (p.moonEnvironment)
            {
                const auto &moon = *p.moonEnvironment;
                out << "moon_environment " << moon.onMoon << ' ' << moon.powered << ' ' << moon.lowGravity << '\n';
            }
            const bool hasInjuryContinuation = p.recovery && (p.recovery->overlay || p.recovery->pendingDamage);
            if (playerVersion >= 16)
                out << "has_injury_continuation " << hasInjuryContinuation << '\n';
            if (playerVersion == 15 || (playerVersion >= 16 && hasInjuryContinuation))
            {
                const auto &r = *p.recovery;
                out << "injury_continuation " << r.pendingDamage << ' ' << r.hurtAgain << ' ' << r.overlay.has_value() << '\n';
                if (r.overlay)
                {
                    const auto &overlay = *r.overlay;
                    out << "health_overlay " << static_cast<unsigned>(overlay.pulse) << ' ' << overlay.step << ' ' << overlay.waitTicks
                        << ' ' << overlay.strongFadeRemainingMs << ' ' << overlay.fromAlpha << ' ' << overlay.targetAlpha
                        << ' ' << overlay.fadeAgeMs << ' ' << overlay.fadeDurationMs << ' ' << overlay.redFlag << '\n';
                }
            }
            if (playerVersion >= 16)
            {
                out << "has_weapon_powerup " << p.weaponPowerup.has_value() << '\n';
                if (p.weaponPowerup)
                {
                    const auto &wp = *p.weaponPowerup;
                    out << "weapon_powerup " << static_cast<unsigned>(wp.kind) << ' ' << std::quoted(wp.previousWeapon)
                        << ' ' << wp.hudTime << ' ' << wp.waitTicks << '\n';
                }
                out << "has_last_stand " << p.lastStand.has_value() << '\n';
                if (p.lastStand)
                {
                    const auto &ls = *p.lastStand;
                    out << "last_stand " << ls.waitingToRevive << ' ' << ls.bleedoutTime << ' ' << ls.bleedoutWaitTicks
                        << ' ' << ls.reviveWaitTicks << ' ' << ls.startOffsetMs << ' ' << std::quoted(ls.lastActiveWeapon)
                        << ' ' << std::quoted(ls.lastStandPistol) << ' ' << ls.hadPistol << ' ' << ls.specialSoloSwap << '\n';
                    WriteOptional(out, "last_stand_pre_max_health", ls.preMaxHealth);
                    WriteOptional(out, "last_stand_lethal_ammo", ls.savedLethalAmmo);
                    WriteOptional(out, "last_stand_tactical_ammo", ls.savedTacticalAmmo);
                    out << "last_stand_stored_weapons " << ls.storedWeapons.size() << '\n';
                    for (const auto &sw : ls.storedWeapons)
                        out << "last_stand_stored_weapon " << std::quoted(sw.weapon) << ' ' << sw.clip << ' ' << sw.leftClip
                            << ' ' << sw.stock << ' ' << sw.total << ' ' << sw.given << '\n';
                }
            }
            if (playerVersion >= 18)
            {
                const auto hand = [&](const char *key, const std::optional<HandFireClock> &fire) {
                    out << key << ' ' << fire.has_value();
                    if (fire)
                        out << ' ' << fire->remainingMs << ' ' << fire->fireDelayMs << ' ' << fire->shotCount;
                    out << '\n';
                };
                hand("right_fire_clock", p.dualFireRight);
                hand("left_fire_clock", p.dualFireLeft);
            }
            if (playerVersion >= 19)
            {
                out << "has_melee_charge " << p.meleeCharge.has_value() << '\n';
                if (p.meleeCharge)
                    out << "melee_charge " << p.meleeCharge->yaw << ' ' << p.meleeCharge->dist << ' ' << p.meleeCharge->timeMs << '\n';
                out << "has_offhand_action " << p.offhandAction.has_value() << '\n';
                if (p.offhandAction)
                    out << "offhand_action " << static_cast<unsigned>(p.offhandAction->phase) << ' '
                        << std::quoted(p.offhandAction->weapon) << ' ' << p.offhandAction->remainingMs << ' '
                        << p.offhandAction->actionDelayMs << ' ' << p.offhandAction->grenadeTimeLeftMs << ' '
                        << p.offhandAction->emptyPrimary << '\n';
                out << "weapon_heats " << p.weaponHeats.size() << '\n';
                for (const auto &heat : p.weaponHeats)
                    out << "weapon_heat " << std::quoted(heat.weapon) << ' ' << heat.heatPercent << ' ' << heat.overheating << '\n';
                out << "weapon_spin_lerp " << p.weaponSpinLerp << '\n';
                out << "has_map_items " << p.mapItems.has_value() << '\n';
                if (p.mapItems)
                    out << "map_items " << p.mapItems->bowieEquipped << ' ' << p.mapItems->sickleEquipped << ' '
                        << std::quoted(p.mapItems->equipmentName) << ' ' << p.mapItems->equipmentActive << ' '
                        << p.mapItems->equipmentGotInRound << '\n';
            }
            if (playerVersion >= 20)
                out << "last_stand_score_lost " << (p.lastStand ? p.lastStand->scoreLostWhenDowned : 0) << '\n';
        }
    }, playerVersion);
    out << "wave_runtime " << capture.wave.has_value() << '\n';
    if (capture.wave)
    {
        const auto &w = *capture.wave;
        out << "wave_active " << w.active << '\n';
        WriteOptional(out, "power", w.powered);
        WriteOptional(out, "elapsed_ms", w.elapsedMs);
        WriteOptional(out, "enemy_health", w.enemyHealth);
        WriteOptional(out, "move_speed", w.moveSpeed);
        WriteOptional(out, "spawn_delay", w.spawnDelay);
        WriteOptional(out, "next_spawn_ticks", w.nextSpawnTicks);
        out << "previous_spawner " << w.previousSpawner.has_value() << '\n';
        if (w.previousSpawner)
        {
            out << "spawner_target " << w.previousSpawner->name << ' ' << std::quoted(w.previousSpawner->target) << '\n';
            WriteVector(out, "spawner_origin", w.previousSpawner->origin);
        }
        for (unsigned i = 0; i < specialWaveKeys.size(); ++i)
            WriteOptional(out, specialWaveKeys[i], w.nextSpecialRounds[i]);
        WriteOptional(out, "ordinary_spawner", w.ordinarySpawner);
    }
    const bool extendedWindows = capture.world && (capture.world->windowsUnsettled
        || std::ranges::any_of(capture.world->windows, [](const Window &window) {
            return std::ranges::any_of(window.boards, [](const WindowBoard &board) {
                return board.piece != WindowPiece::Wood || board.fallenPose;
            });
        }));
    unsigned worldVersion = 1;
    if (capture.world)
    {
        const auto &world = *capture.world;
        const bool slidingWallBuys = world.wallBuysUnsettled || std::ranges::any_of(world.revealedWallBuys, [](const WallBuy &buy) {
            return buy.slide.has_value();
        });
        const bool panels = std::ranges::any_of(world.windows, [](const Window &window) {
            return std::ranges::any_of(window.boards, [](const WindowBoard &board) { return board.panel.has_value(); });
        });
        const bool mapDropDetails = std::ranges::any_of(world.liveDrops, [](const LiveDrop &drop) {
            return !drop.weapon.empty() || drop.hackable;
        });
        const bool extendedBoxes = !world.activeBoxes.empty()
            || (world.boxLayout && std::ranges::any_of(world.boxLayout->order, [](const ChestLocation &chest) {
                return chest.hackedUntilRound != 0;
            }));
        const bool batch3World = std::ranges::any_of(world.windows, [](const Window &window) {
            return window.activeRepairTicks != 0 || window.activeRepairCost != 0
                || std::ranges::any_of(window.boards, [](const WindowBoard &board) {
                    return board.bent || board.repair.has_value();
                });
        }) || std::ranges::any_of(world.revealedWallBuys, [](const WallBuy &buy) {
            return buy.kind != WallBuyKind::Weapon || !buy.revealed || buy.hacked || buy.hackRoll.has_value();
        });
        const bool batch4World = world.blockersUnsettled || (world.progression
            && std::ranges::any_of(*world.progression, [](const WorldStep &step) {
                return step.action == WorldAction::Airlock;
            }));
        if (HasWorldV14Fields(capture))
            worldVersion = 14;
        else if (HasWorldV13Fields(capture))
            worldVersion = 13;
        else if (batch4World)
            worldVersion = 12;
        else if (batch3World)
            worldVersion = 11;
        else if (extendedBoxes)
            worldVersion = 10;
        else if (mapDropDetails)
            worldVersion = 9;
        else if (world.ordinarySpawns && world.ordinarySpawns->mixedRound)
            worldVersion = 8;
        else if (slidingWallBuys)
            worldVersion = 7;
        else if (panels)
            worldVersion = 6;
        else if (extendedWindows)
            worldVersion = 5;
        else if (world.bonfireSale || (world.ordinarySpawns
            && (world.ordinarySpawns->speedUp || world.ordinarySpawns->unmixedLateRound)))
            worldVersion = 4;
        else if (world.fireSale)
            worldVersion = 3;
        else if (world.ordinarySpawnsObserved)
            worldVersion = 2;
    }
    WriteProvider(out, "world_runtime", [&](std::ostream &out) {
        out << "world_runtime " << capture.world.has_value() << '\n';
        if (capture.world)
        {
            const auto &world = *capture.world;
            const bool hasSpeedUp = world.ordinarySpawns && world.ordinarySpawns->speedUp;
            const bool lateUnmixed = world.ordinarySpawns && world.ordinarySpawns->unmixedLateRound;
            WriteOptional(out, "initial_power", world.initialPower);
            WriteOptional(out, "box_location", world.boxLocation);
            WriteOptional(out, "box_uses", world.boxUses);
            WriteOptional(out, "box_moves", world.boxMoves);
            WriteOptional(out, "active_zones", world.activeZones
                ? std::optional(world.activeZones->size()) : std::nullopt);
            if (world.activeZones)
                for (const auto &zone : *world.activeZones)
                    out << "zone " << zone << '\n';
            WriteOptional(out, "world_steps", world.progression
                ? std::optional(world.progression->size()) : std::nullopt);
            if (world.progression)
                for (const auto &step : *world.progression)
                    out << "step " << static_cast<int>(step.action) << ' ' << step.target << '\n';
            out << "settled_box " << world.settledBox.has_value() << '\n';
            if (world.settledBox)
            {
                out << "box_tag " << std::quoted(world.settledBox->authoredTag) << '\n';
                WriteVector(out, "box_origin", world.settledBox->origin);
                WriteOptional(out, "box_raygun_pulls", world.settledBox->rayGunPulls);
            }
            out << "drop_bag " << world.dropBag.has_value() << '\n';
            if (world.dropBag)
            {
                const auto &bag = *world.dropBag;
                out << "drop_bag_state " << bag.order.size() << ' ' << bag.index << ' ' << bag.roundDrops << '\n';
                for (const auto &name : bag.order)
                    out << "drop_bag_item " << name << '\n';
            }
            out << "revealed_wall_buys " << world.revealedWallBuys.size() << '\n';
            for (const auto &buy : world.revealedWallBuys)
            {
                out << "wall_buy " << buy.target << ' ' << buy.weapon << '\n';
                WriteVector(out, "wall_trigger_origin", buy.triggerOrigin);
                WriteVector(out, "wall_model_origin", buy.modelOrigin);
                WriteVector(out, "wall_model_angles", buy.modelAngles);
                if (worldVersion >= 7)
                {
                    out << "wall_slide " << buy.slide.has_value() << '\n';
                    if (buy.slide)
                    {
                        WriteVector(out, "wall_slide_origin", buy.slide->origin);
                        out << "wall_slide_ms " << buy.slide->remainingMs << '\n';
                    }
                }
                if (worldVersion >= 11)
                {
                    out << "wall_buy_ext " << static_cast<unsigned>(buy.kind) << ' ' << buy.revealed << ' '
                        << buy.hacked << ' ' << buy.hackRoll.has_value() << '\n';
                    if (buy.hackRoll)
                    {
                        WriteVector(out, "wall_roll_angles", buy.hackRoll->angles);
                        out << "wall_roll_ms " << buy.hackRoll->remainingMs << '\n';
                    }
                }
            }
            if (worldVersion >= 7)
                out << "wall_buys_unsettled " << world.wallBuysUnsettled << '\n';
            out << "powerups_idle " << world.powerupsIdle << '\n';
            out << "powerups_measured " << world.powerupsMeasured << '\n';
            out << "box_layout " << world.boxLayout.has_value() << '\n';
            if (world.boxLayout)
            {
                const auto &box = *world.boxLayout;
                out << "box_order " << box.order.size() << ' ' << box.active << ' ' << box.used << '\n';
                WriteOptional(out, "box_tesla_pulls", box.teslaPulls);
                for (const auto &chest : box.order)
                {
                    out << "chest_tag " << chest.authoredTag << '\n';
                    WriteVector(out, "chest_origin", chest.origin);
                    if (worldVersion >= 10)
                        out << "chest_hacked_round " << chest.hackedUntilRound << '\n';
                }
            }
            out << "windows " << world.windows.size() << '\n';
            if (worldVersion >= 5)
                out << "windows_unsettled " << world.windowsUnsettled << '\n';
            for (const auto &window : world.windows)
            {
                out << "window " << window.target << ' ' << window.clipDisabled << ' ' << window.boards.size() << '\n';
                WriteVector(out, "window_origin", window.origin);
                if (worldVersion >= 11)
                    out << "window_repair_wait " << window.activeRepairTicks << ' ' << window.activeRepairCost << '\n';
                for (const auto &board : window.boards)
                {
                    out << "board_missing " << board.missing << '\n';
                    if (worldVersion >= 5)
                    {
                        out << "board_piece " << static_cast<unsigned>(board.piece) << ' ' << board.fallenPose.has_value() << '\n';
                        if (board.fallenPose)
                        {
                            WriteVector(out, "board_fallen_origin", board.fallenPose->origin);
                            WriteVector(out, "board_fallen_angles", board.fallenPose->angles);
                        }
                    }
                    if (worldVersion >= 6)
                        WriteOptional(out, "board_panel", board.panel
                            ? std::optional(static_cast<unsigned>(*board.panel)) : std::nullopt);
                    if (worldVersion >= 11)
                    {
                        out << "board_ext " << board.bent << ' ' << board.repair.has_value() << '\n';
                        if (board.repair)
                        {
                            WriteVector(out, "board_repair_origin", board.repair->pose.origin);
                            WriteVector(out, "board_repair_angles", board.repair->pose.angles);
                            out << "board_repair_state " << board.repair->remainingTicks << ' ' << board.repair->hidden << '\n';
                        }
                    }
                    WriteVector(out, "board_origin", board.origin);
                    WriteVector(out, "board_angles", board.angles);
                }
            }
            out << "drop_pacing " << world.dropPacing.has_value() << '\n';
            if (world.dropPacing)
            {
                const auto &pacing = *world.dropPacing;
                out << "pacing_state " << pacing.scoreThreshold << ' ' << pacing.scoreIncrement << ' ' << pacing.pending << '\n';
            }
            out << "live_drops " << world.liveDrops.size() << '\n';
            for (const auto &drop : world.liveDrops)
            {
                out << "live_drop_state " << drop.name << ' ' << drop.waitTicks << ' ' << drop.blinkStage << '\n';
                if (worldVersion >= 9)
                    out << "live_drop_detail " << std::quoted(drop.weapon) << ' ' << drop.hackable << '\n';
                WriteVector(out, "live_drop_origin", drop.origin);
                WriteVector(out, "live_drop_angles", drop.angles);
            }
            for (unsigned i = 0; i < powerupTimerKeys.size(); ++i)
            {
                const auto &timer = world.powerupTimers[i];
                out << powerupTimerKeys[i] << ' ' << timer.has_value();
                if (timer)
                    out << ' ' << timer->gameTicks << ' ' << timer->hudSeconds;
                out << '\n';
            }
            WriteOptional(out, "shang_switch_mask", world.shangSwitchMask);
            out << "defcon_switches " << world.defconSwitches.size() << '\n';
            for (const auto &used : world.defconSwitches)
            {
                out << "defcon_target " << used.target << '\n';
                WriteVector(out, "defcon_origin", used.origin);
            }
            out << "weapon_cabinet " << world.weaponCabinet.has_value() << '\n';
            if (world.weaponCabinet)
            {
                const auto &cabinet = *world.weaponCabinet;
                out << "cabinet_identity " << cabinet.target << ' ' << cabinet.weapon << '\n';
                WriteVector(out, "cabinet_trigger_origin", cabinet.triggerOrigin);
                WriteVector(out, "cabinet_left_angles", cabinet.doorAngles[0]);
                WriteVector(out, "cabinet_right_angles", cabinet.doorAngles[1]);
            }
            WriteWorldProviders(out, capture.map, world);
            if (worldVersion >= 3)
                out << "ordinary_spawns_observed " << world.ordinarySpawnsObserved << '\n';
            if (world.ordinarySpawnsObserved)
            {
                out << "ordinary_spawns " << world.ordinarySpawns.has_value() << '\n';
                if (world.ordinarySpawns)
                {
                    const auto &spawns = *world.ordinarySpawns;
                    out << "spawner_state " << spawns.randomSeed << ' ' << spawns.count << ' ' << spawns.mixed << ' '
                        << spawns.capacityPollTicks << ' ' << spawns.networkWaitTicks << ' ' << spawns.roundWaitTicks
                        << ' ' << spawns.order.size() << ' ' << spawns.previous.has_value() << '\n';
                    const auto writeSpawner = [&](const ActorSpawner &spawner) {
                        out << "spawner " << spawner.name << ' ' << std::quoted(spawner.target) << '\n';
                        WriteVector(out, "spawner_origin", spawner.origin);
                    };
                    if (spawns.previous)
                        writeSpawner(*spawns.previous);
                    for (const auto &spawner : spawns.order)
                        writeSpawner(spawner);
                }
            }
            if (worldVersion >= 4)
            {
                out << "spawn_speedup " << hasSpeedUp << '\n';
                if (hasSpeedUp)
                {
                    const auto &speedUp = *world.ordinarySpawns->speedUp;
                    out << "speedup_state " << static_cast<unsigned>(speedUp.phase) << ' ' << speedUp.remainingTicks << '\n';
                }
                out << "unmixed_late_round " << lateUnmixed << '\n';
                const bool hasMixedDog = world.ordinarySpawns && world.ordinarySpawns->mixedRound;
                if (worldVersion >= 9)
                    out << "has_mixed_dog_round " << hasMixedDog << '\n';
                if (worldVersion == 8 || (worldVersion >= 9 && hasMixedDog))
                {
                    const auto &mixed = *world.ordinarySpawns->mixedRound;
                    out << "mixed_dog_round " << mixed.dogRoundCount << ' ' << mixed.dogHealth << ' ' << mixed.dogClips << '\n';
                    WriteOptional(out, "mixed_dog_hunted_by", mixed.huntedBy);
                }
                out << "active_fire_sale " << world.fireSale.has_value() << '\n';
                out << "active_bonfire_sale " << world.bonfireSale.has_value() << '\n';
            }
            if (world.fireSale)
                out << "fire_sale " << world.fireSale->gameTicks << ' ' << world.fireSale->hudSeconds << '\n';
            if (world.bonfireSale)
            {
                const auto &sale = *world.bonfireSale;
                out << "bonfire_sale " << sale.countdown.gameTicks << ' ' << sale.countdown.hudSeconds
                    << ' ' << sale.forcedDefcon << '\n';
            }
            if (worldVersion >= 10)
            {
                out << "active_boxes " << world.activeBoxes.size() << '\n';
                for (const auto &active : world.activeBoxes)
                {
                    out << "active_box " << active.authoredTag << ' ' << static_cast<unsigned>(active.stage) << ' '
                        << active.openedByFireSale << ' ' << active.wasTemp << ' ' << active.moonSummoned << ' '
                        << active.moonRespin << ' ' << active.lidRemainingMs << ' ' << active.spinIndex << ' '
                        << active.waitTicks << ' ' << active.blinkStage << ' ' << std::quoted(active.weapon) << ' '
                        << active.moveRemainingMs << ' ' << active.timedOut << '\n';
                    WriteVector(out, "active_box_origin", active.origin);
                    WriteVector(out, "active_box_weapon_origin", active.weaponOrigin);
                    WriteVector(out, "active_box_weapon_angles", active.weaponAngles);
                }
            }
            if (worldVersion >= 12)
                out << "blockers_unsettled " << world.blockersUnsettled << '\n';
            if (worldVersion >= 13)
            {
                out << "boss_controller " << world.bossController.has_value() << '\n';
                if (world.bossController)
                {
                    const auto &b = *world.bossController;
                    out << "boss_state " << static_cast<unsigned>(b.kind) << ' ' << b.phase << ' '
                        << b.roundCount << ' ' << b.prevRound << ' ' << b.nextRound << ' '
                        << b.activeCount << ' ' << b.zombiesBeforeSpawn << ' ' << b.deathCount << ' '
                        << b.packsKilled << ' ' << b.active << ' ' << b.intermission << ' '
                        << b.freePerkFlag << ' ' << b.enraged << ' ' << b.waitTicks << '\n';
                }
            }
            if (worldVersion >= 14)
            {
                out << "live_ordnance " << world.liveOrdnance.size() << '\n';
                for (const auto &ord : world.liveOrdnance)
                {
                    out << "ordnance_state " << static_cast<unsigned>(ord.kind) << ' ' << std::quoted(ord.weapon)
                        << ' ' << ord.remainingMs << ' ' << ord.modelVariant << ' ' << ord.gravity
                        << ' ' << ord.settled << ' ' << ord.poiActive << ' ' << ord.clusterRemaining
                        << ' ' << ord.clusterWaitMs << '\n';
                    WriteVector(out, "ordnance_origin", ord.origin);
                    WriteVector(out, "ordnance_angles", ord.angles);
                    WriteVector(out, "ordnance_velocity", ord.velocity);
                }
                out << "active_pap " << world.activePackAPunch.has_value() << '\n';
                if (world.activePackAPunch)
                {
                    const auto &pap = *world.activePackAPunch;
                    out << "active_pap_state " << static_cast<unsigned>(pap.phase) << ' '
                        << std::quoted(pap.baseWeapon) << ' ' << std::quoted(pap.upgradeWeapon) << ' '
                        << pap.remainingMs << ' ' << pap.dualWield << '\n';
                    WriteVector(out, "active_pap_origin", pap.triggerOrigin);
                }
                out << "active_blockers " << world.activeBlockers.size() << '\n';
                for (const auto &blk : world.activeBlockers)
                    out << "active_blocker " << static_cast<unsigned>(blk.kind) << ' ' << std::quoted(blk.target)
                        << ' ' << blk.remainingMs << ' ' << blk.pathsConnected << '\n';
            }
        }
        if (worldVersion >= 13)
        {
            const bool hasTransition = capture.wave && capture.wave->transition;
            out << "wave_transition " << hasTransition << '\n';
            if (hasTransition)
            {
                const auto &t = *capture.wave->transition;
                out << "wave_transition_state " << static_cast<unsigned>(t.phase) << ' '
                    << t.remainingTicks << ' ' << t.chalkStep << ' ' << t.fadeIn << ' ' << t.targetRound << '\n';
            }
            const bool hasSpecial = capture.wave && capture.wave->specialRound;
            out << "special_round " << hasSpecial << '\n';
            if (hasSpecial)
            {
                const auto &s = *capture.wave->specialRound;
                out << "special_round_state " << static_cast<unsigned>(s.kind) << ' '
                    << static_cast<unsigned>(s.phase) << ' ' << s.waitTicks << ' '
                    << s.spawnedCount << ' ' << s.maxSpawns << ' ' << s.roundCount << ' '
                    << s.enemyHealth << ' ' << s.dogClips << ' ' << s.intermission << ' '
                    << s.lastEnemyDown << ' ' << s.deathInPreGame << ' ' << std::quoted(s.quadRoundName) << '\n';
            }
        }
    }, worldVersion);
    const auto payload = out.str();
    bytes = std::string(magic) + std::to_string(checkpoint::Crc32(payload.data(), payload.size())) + '\n' + payload;
    error.clear();
    return true;
}

bool DecodeCapture(std::string_view bytes, Capture &capture, std::string &error)
{
    const bool legacy = bytes.starts_with(legacyMagic);
    const bool director = bytes.starts_with(directorMagic);
    const bool hasCoreProviders = bytes.starts_with(magic);
    const bool hasInteractables = hasCoreProviders || bytes.starts_with(interactablesMagic);
    const bool hasWorldTransitions = hasInteractables || bytes.starts_with(worldTransitionsMagic);
    const bool hasMapProgression = hasWorldTransitions || bytes.starts_with(mapProgressionMagic);
    const bool hasTeleporterTimers = hasMapProgression || bytes.starts_with(teleporterTimerMagic);
    const bool hasMechanics = hasTeleporterTimers || bytes.starts_with(mechanicsMagic);
    const bool hasExtendedProviders = hasMechanics || bytes.starts_with(extendedMagic);
    const bool hasWorldProviders = hasExtendedProviders || bytes.starts_with(worldProviderMagic);
    const bool hasPlayerExtension = hasWorldProviders || bytes.starts_with(playerMagic);
    const bool hasActorRuntime = hasPlayerExtension || bytes.starts_with(actorMagic);
    const bool hasBoxAnchor = hasActorRuntime || bytes.starts_with(boxMagic);
    const bool hasWorld = hasBoxAnchor || bytes.starts_with(worldMagic);
    const bool runtime = hasWorld || bytes.starts_with(runtimeMagic);
    const bool hasBlockers = runtime || bytes.starts_with(blockerMagic);
    if (bytes.size() > maxBytes || (!legacy && !director && !hasBlockers))
        return Fail(error, "unsupported capture format");
    const auto headerSize = legacy ? legacyMagic.size() : director ? directorMagic.size()
        : hasCoreProviders ? magic.size() : hasInteractables ? interactablesMagic.size()
        : hasWorldTransitions ? worldTransitionsMagic.size() : hasMapProgression ? mapProgressionMagic.size()
        : hasTeleporterTimers ? teleporterTimerMagic.size() : hasMechanics ? mechanicsMagic.size()
        : hasExtendedProviders ? extendedMagic.size() : hasWorldProviders ? worldProviderMagic.size()
        : hasPlayerExtension ? playerMagic.size()
        : hasActorRuntime ? actorMagic.size() : hasBoxAnchor ? boxMagic.size()
        : hasWorld ? worldMagic.size() : runtime ? runtimeMagic.size() : blockerMagic.size();
    const auto checksumEnd = bytes.find('\n', headerSize);
    if (checksumEnd == bytes.npos)
        return Fail(error, "missing capture checksum");

    std::uint32_t checksum;
    const auto digits = bytes.substr(headerSize, checksumEnd - headerSize);
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), checksum);
    const auto payload = bytes.substr(checksumEnd + 1);
    if (ec != std::errc{} || end != digits.data() + digits.size()
        || checksum != checkpoint::Crc32(payload.data(), payload.size()))
        return Fail(error, "capture checksum mismatch");

    std::istringstream input{std::string(payload)};
    input.imbue(std::locale::classic());
    Capture result;
    error.clear();
    unsigned weapons;
    const auto vector = [&input](const char *name, Vector &v) { return ReadField(input, name, v[0], v[1], v[2]); };
    if (!ReadField(input, "map", result.map)
        || !ReadField(input, "identity", result.mapIdentity, result.scriptIdentity)
        || !ReadField(input, "generation", result.generation)
        || !ReadField(input, "timestamp", result.timestamp)
        || !ReadField(input, "round", result.round)
        || !ReadField(input, "server_time", result.serverTime)
        || !ReadOptional(input, "remaining_spawns", result.remainingSpawns)
        || !ReadOptional(input, "points", result.points)
        || !vector("origin", result.origin) || !vector("angles", result.angles)
        || !vector("velocity", result.velocity)
        || !ReadField(input, "player", result.health, result.maxHealth, result.movementType)
        || !ReadField(input, "active_weapon", std::quoted(result.activeWeapon))
        || !ReadField(input, "weapons", weapons) || weapons > kMaximumWeapons)
        return Fail(error, "invalid player or match record");

    result.weapons.resize(weapons);
    for (auto &weapon : result.weapons)
        if (!ReadField(input, "weapon", weapon.name, weapon.clip, weapon.reserve, weapon.alternateClip, weapon.alternateReserve)
            || (runtime && !(input >> weapon.model >> weapon.camo >> weapon.lens >> weapon.reticle
                >> weapon.reticleColor >> weapon.needsRechamber)))
            return Fail(error, "invalid weapon record");
    const auto readActors = [&](std::istream &input, unsigned version) {
        unsigned actors;
        const auto vector = [&input](const char *name, Vector &v) { return ReadField(input, name, v[0], v[1], v[2]); };
        if (!ReadField(input, "actors", actors) || actors > kMaximumActors
            || (version >= 9 && !ReadField(input, "actor_script_sources", result.stockScriptSources)))
            return Fail(error, "invalid actor count");
        result.actors.resize(actors);
        for (auto &actor : result.actors)
        {
            if (!ReadField(input, "actor", actor.className, actor.health)
                || !vector("origin", actor.origin) || !vector("angles", actor.angles)
                || (!legacy && (!ReadOptional(input, "damage_taken", actor.damageTaken)
                    || !ReadOptional(input, "damage_limit", actor.damageLimit)
                    || !ReadField(input, "health_state", std::quoted(actor.healthState)))))
                return Fail(error, "invalid actor record");
            if (hasActorRuntime)
            {
                bool present;
                if (!ReadField(input, "actor_runtime", present))
                    return Fail(error, "missing actor runtime record");
                if (present)
                {
                    auto &runtime = actor.runtime.emplace();
                    if (!ReadField(input, "actor_spawner", runtime.spawner.name, std::quoted(runtime.spawner.target))
                        || !vector("actor_spawner_origin", runtime.spawner.origin)
                        || !ReadField(input, "actor_vitals", runtime.maxHealth, runtime.speed))
                        return Fail(error, "invalid actor runtime record");
                    if (version >= 2)
                    {
                        if (!ReadField(input, "actor_failsafe", present))
                            return Fail(error, "missing actor failsafe record");
                        if (present)
                        {
                            auto &timer = runtime.failsafe.emplace();
                            if (!ReadField(input, "actor_failsafe_ticks", timer.remainingTicks)
                                || !vector("actor_failsafe_origin", timer.previousOrigin)
                                || !ReadOptional(input, "actor_failsafe_board", timer.boardAgeMs))
                                return Fail(error, "invalid actor failsafe record");
                        }
                    }
                    if (version >= 3)
                    {
                        if (!ReadField(input, "actor_animation", present))
                            return Fail(error, "missing actor animation marker");
                        if (present)
                        {
                            auto &anim = runtime.animation.emplace();
                            if (!ReadField(input, "actor_gait", anim.set, anim.gait, anim.originalSpeed, anim.deathCount)
                                || !ReadOptional(input, "actor_death_clip", anim.deathIndex)
                                || (version >= 8 && !ReadOptional(input, "actor_gait_phase", anim.gaitPhase)))
                                return Fail(error, "invalid actor animation record");
                        }
                    }
                    if (version >= 4)
                    {
                        if (!ReadField(input, "actor_motion", present))
                            return Fail(error, "missing actor motion marker");
                        if (present)
                        {
                            auto &motion = runtime.motion.emplace();
                            if (!vector("actor_velocity", motion.velocity)
                                || !ReadField(input, "actor_motion_state", motion.yawVelocity, motion.footstepMs,
                                    motion.historyCursor, motion.targetsPlayer)
                                || !ReadOptional(input, "actor_enemy_notify_ms", motion.enemyNotifyMs)
                                || !ReadField(input, "actor_pursuit", present))
                                return Fail(error, "invalid actor motion record");
                            if (present)
                            {
                                auto &pursuit = motion.pursuit.emplace();
                                if (!ReadField(input, "actor_pursuit_wait", pursuit.pollTicks, pursuit.deadlineMs))
                                    return Fail(error, "invalid actor pursuit record");
                            }
                            if (version >= 5)
                            {
                                if (!ReadField(input, "actor_follow", present))
                                    return Fail(error, "missing actor follow marker");
                                if (present)
                                {
                                    auto &follow = motion.follow.emplace();
                                    if (!vector("actor_follow_goal", follow.goal)
                                        || !ReadField(input, "actor_follow_wait", follow.goalHeight, follow.pollTicks))
                                        return Fail(error, "invalid actor follow record");
                                }
                            }
                            if (version >= 6)
                            {
                                if (!ReadField(input, "actor_path", present))
                                    return Fail(error, "missing actor path marker");
                                if (present)
                                {
                                    auto &p = motion.path.emplace();
                                    unsigned count;
                                    if (!ReadField(input, "actor_path_header", count, p.activePoints, p.lookaheadNode, p.flags)
                                        || !count || count > kActorPathPoints || !vector("actor_path_goal", p.goal)
                                        || !vector("actor_path_point", p.currentPoint) || !vector("actor_path_look", p.lookaheadDirection)
                                        || !ReadField(input, "actor_path_cursor", p.forwardDirection[0], p.forwardDirection[1],
                                            p.currentLength, p.lookaheadDistance, p.lookaheadAmount, p.distanceToNextNode)
                                        || !ReadField(input, "actor_path_clock", p.ageMs, p.retryMs, p.increases, p.reductions))
                                        return Fail(error, "invalid actor path record");
                                    p.points.resize(count);
                                    for (auto &point : p.points)
                                        if (!ReadField(input, "actor_path_node", point.node, point.origin[0], point.origin[1], point.origin[2]))
                                            return Fail(error, "invalid actor path point");
                                    if (version >= 10 && !ReadOptional(input, "actor_path_neg", p.negotiationNode))
                                        return Fail(error, "invalid actor negotiation marker");
                                }
                                if (!ReadField(input, "actor_facing", present))
                                    return Fail(error, "missing actor facing marker");
                                if (present)
                                {
                                    auto &f = motion.facing.emplace();
                                    if (!ReadField(input, "actor_facing_look", f.look[0], f.look[1], f.bodyGoal, f.codeMode, f.scriptMode)
                                        || !vector("actor_facing_code", f.codeAngles) || !vector("actor_facing_script", f.scriptAngles))
                                        return Fail(error, "invalid actor facing record");
                                }
                            }
                            for (auto &direction : motion.history)
                                if (!ReadField(input, "actor_move_direction", direction[0], direction[1]))
                                    return Fail(error, "invalid actor move history");
                            if (version >= 10
                                && (!ReadField(input, "actor_motion_ext", std::quoted(motion.targetName),
                                        motion.meleeCharge, motion.teamDodgeMs, motion.teamWaitMs)
                                    || !vector("actor_target_origin", motion.targetOrigin)))
                                return Fail(error, "invalid actor extended motion record");
                        }
                    }
                    if (version >= 7)
                    {
                        if (!ReadField(input, "actor_appearance", present))
                            return Fail(error, "missing actor appearance marker");
                        if (present)
                        {
                            auto &a = runtime.appearance.emplace();
                            unsigned damage, count;
                            const unsigned maxDamage = version >= 10
                                ? static_cast<unsigned>(ActorTorsoDamage::NoLegs)
                                : static_cast<unsigned>(ActorTorsoDamage::Guts);
                            if (!ReadField(input, "actor_body", a.body, std::quoted(a.head), std::quoted(a.helmet),
                                damage, a.helmetPoppedByPlayer, count) || count > kMaximumActorAttachments
                                || damage > maxDamage
                                || !ReadField(input, "actor_damage_models", std::quoted(a.damageModels[0]),
                                    std::quoted(a.damageModels[1]), std::quoted(a.damageModels[2])))
                                return Fail(error, "invalid actor body record");
                            a.damage = static_cast<ActorTorsoDamage>(damage);
                            a.attachments.resize(count);
                            for (auto &part : a.attachments)
                                if (!ReadField(input, "actor_attachment", part.model, std::quoted(part.tag), part.ignoreCollision))
                                    return Fail(error, "invalid actor attachment");
                            if (!ReadField(input, "actor_hidden_parts", a.hiddenParts[0], a.hiddenParts[1],
                                a.hiddenParts[2], a.hiddenParts[3], a.hiddenParts[4]))
                                return Fail(error, "invalid actor hidden part mask");
                            if (version >= 10 && !ReadField(input, "actor_body_ext", a.hasLegs, a.headGibbed))
                                return Fail(error, "invalid actor extended body record");
                        }
                    }
                    if (version >= 9)
                    {
                        if (!ReadField(input, "actor_action", present))
                            return Fail(error, "missing actor action marker");
                        if (present)
                        {
                            auto &action = runtime.action.emplace();
                            if (!ReadField(input, "actor_action_clip", action.clip, action.phase, action.rate)
                                || !ReadField(input, "actor_action_followup", std::quoted(action.followupClip))
                                || !ReadField(input, "actor_action_state", action.meleeClaim, action.interruptible,
                                    action.painAgeMs, action.playerLastAttacker)
                                || !ReadOptional(input, "actor_melee_ms", action.meleeMs))
                                return Fail(error, "invalid actor action record");
                        }
                    }
                    if (version >= 10)
                    {
                        if (!ReadField(input, "actor_bleed", present))
                            return Fail(error, "missing actor bleed marker");
                        if (present)
                        {
                            auto &bleed = runtime.bleed.emplace();
                            if (!ReadField(input, "actor_bleed_state", bleed.remainingTicks, bleed.damage,
                                    std::quoted(bleed.mod), bleed.playerAttacker))
                                return Fail(error, "invalid actor bleed record");
                        }
                        if (!ReadField(input, "actor_elemental", present))
                            return Fail(error, "missing actor elemental marker");
                        if (present)
                        {
                            auto &elem = runtime.elemental.emplace();
                            if (!ReadField(input, "actor_elemental_state", elem.fireTicks, elem.electricTicks,
                                    elem.freezeDamage))
                                return Fail(error, "invalid actor elemental record");
                        }
                    }
                    if (version >= 11)
                    {
                        if (!ReadField(input, "actor_dog", present))
                            return Fail(error, "missing actor dog marker");
                        if (present)
                        {
                            auto &dog = runtime.dog.emplace();
                            if (!ReadField(input, "actor_dog_state", dog.fireDog, dog.visible, dog.spawnWaitTicks,
                                    dog.targetsPlayer))
                                return Fail(error, "invalid actor dog record");
                        }
                        if (!ReadField(input, "actor_quad", present))
                            return Fail(error, "missing actor quad marker");
                        if (present)
                        {
                            auto &quad = runtime.quad.emplace();
                            if (!ReadField(input, "actor_quad_state", quad.canExplode, quad.trailActive))
                                return Fail(error, "invalid actor quad record");
                        }
                        if (!ReadField(input, "actor_thief", present))
                            return Fail(error, "missing actor thief marker");
                        if (present)
                        {
                            auto &t = runtime.thief.emplace();
                            if (!ReadField(input, "actor_thief_state", std::quoted(t.thiefState), std::quoted(t.thiefSpeed),
                                    t.enteredLevel, t.bonfire, t.canSpeedUp, t.victimSeen, t.pregameDamage,
                                    t.endgameDamage, t.speedDamage, t.chaseDamage, t.freezegunDamage,
                                    std::quoted(t.stolenWeapon), t.exitPortalIndex, t.portalLightMask,
                                    t.chaseSpeedWaitTicks, t.freezeCountdownTicks, t.portalOverrideTicks, t.hasWorldGun)
                                || !ReadOptional(input, "actor_thief_portal_override", t.portalOverrideIndex))
                                return Fail(error, "invalid actor thief record");
                        }
                    }
                }
            }
        }
        return true;
    };
    if (!hasCoreProviders && !readActors(input, 1))
        return false;
    if (hasCoreProviders && !ReadVersionedProvider(input, "match_actors", result.unknownActorProvider, readActors, 11, maxActorProviderBytes))
    {
        if (error.empty())
            return Fail(error, "invalid match_actors provider");
        return false;
    }
    if (hasBlockers)
    {
        std::optional<int> count;
        if (!ReadOptional(input, "blockers", count) || (count && (*count < 0 || *count > static_cast<int>(kMaximumBlockers))))
            return Fail(error, "invalid blocker count");
        if (count)
        {
            result.blockers.emplace(static_cast<unsigned>(*count));
            for (auto &item : *result.blockers)
                if (!ReadField(input, "blocker", item.kind, item.target,
                    item.initialTriggers, item.initialEnabled, item.remainingTriggers, item.remainingEnabled))
                    return Fail(error, "invalid blocker record");
        }
    }
    if (runtime)
    {
        const auto readPlayer = [&](std::istream &input, unsigned version) {
            bool player;
            const auto vector = [&input](const char *name, Vector &v) { return ReadField(input, name, v[0], v[1], v[2]); };
            if (!ReadField(input, "player_runtime", player))
                return Fail(error, "missing player runtime record");
            if (player)
            {
                auto &p = result.player.emplace();
                unsigned perks;
                if (!ReadField(input, "selection", std::quoted(p.offhand), std::quoted(p.melee), std::quoted(p.stowed))
                    || !ReadField(input, "pose", p.stance, p.onStaticGround, p.weaponReady)
                    || !ReadField(input, "scoreboard", p.kills, p.headshots, p.downs, p.revives)
                    || !ReadField(input, "perks", perks, p.perkOrderKnown) || perks > 15)
                    return Fail(error, "invalid player runtime record");
                p.perks.resize(perks);
                for (auto &perk : p.perks)
                    if (!ReadField(input, "perk", perk))
                        return Fail(error, "invalid player perk record");
                if (!ReadOptional(input, "score_total", p.scoreTotal) || !ReadOptional(input, "perks_drank", p.perksDrank))
                    return Fail(error, "invalid player statistics record");
                if (hasPlayerExtension)
                {
                    bool present;
                    if (!ReadField(input, "ground_pose", present)
                        || (present && !vector("prone_angles", p.groundPose.emplace().proneAngles))
                        || !ReadField(input, "quick_revive", present))
                        return Fail(error, "invalid ground pose record");
                    if (present)
                    {
                        auto &revive = p.quickRevive.emplace();
                        if (!ReadField(input, "revive_uses", revive.purchases, revive.lives))
                            return Fail(error, "invalid solo revive record");
                    }
                    if (!ReadField(input, "equipment", present))
                        return Fail(error, "missing equipment record");
                    if (present)
                    {
                        auto &e = p.equipment.emplace();
                        if (!ReadField(input, "grenades", std::quoted(e.lethal), std::quoted(e.tactical))
                            || (hasExtendedProviders && !ReadField(input, "carried_mine", std::quoted(e.mine)))
                            || !ReadField(input, "mule_kick", std::quoted(e.muleKickThird), std::quoted(e.muleKickLost)))
                            return Fail(error, "invalid grenade or Mule Kick record");
                        for (auto &slot : e.slots)
                            if (!ReadField(input, "action_slot", slot.type, std::quoted(slot.weapon)))
                                return Fail(error, "invalid action slot record");
                    }
                    if (!ReadField(input, "health_recovery", present))
                        return Fail(error, "missing health recovery record");
                    if (present)
                    {
                        auto &r = p.recovery.emplace();
                        if (!ReadField(input, "recovery_clock", r.hurtAgeMs, r.regenDelayMs, r.oldRatio, r.lastInvulRatio))
                            return Fail(error, "invalid health recovery record");
                    }
                }
                bool moverGround = version == 2;
                if (version >= 3 && !ReadField(input, "extended_mover_ground", moverGround))
                    return Fail(error, "missing extended mover ground marker");
                if (moverGround)
                {
                    auto &ground = p.moverGround.emplace();
                    if (!ReadField(input, "mover_ground", ground.platform, ground.contact)
                        || !vector("mover_origin", ground.origin) || !vector("mover_angles", ground.angles))
                        return Fail(error, "invalid mover ground record");
                }
                if (version >= 3)
                {
                    bool injuryPresent;
                    if (!ReadField(input, "injury_unsettled", p.injuryUnsettled)
                        || !ReadField(input, "has_injury_transition", injuryPresent))
                        return Fail(error, "missing injury transition marker");
                    if (injuryPresent)
                    {
                        if (!p.recovery)
                            return Fail(error, "missing recovery clock for injury transition");
                        auto &injury = p.recovery->transition.emplace();
                        if (!ReadField(input, "injury_transition", injury.invulnerabilityTicks, injury.blurRemainingMs,
                            injury.blurRadius, injury.longDelayMs, injury.entityVeryHurt, injury.justRed))
                            return Fail(error, "invalid injury transition record");
                    }
                    bool reloadPresent;
                    if (!ReadField(input, "has_weapon_reload", reloadPresent)
                        || (version == 3 && !reloadPresent && !injuryPresent && !p.injuryUnsettled))
                        return Fail(error, "missing extended player state");
                    if (reloadPresent)
                    {
                        unsigned phase;
                        auto &reload = p.reload.emplace();
                        if (!ReadField(input, "weapon_reload", phase, reload.remainingMs, reload.ammoDelayMs)
                            || phase > static_cast<unsigned>(version >= 5 ? ReloadPhase::QuickEmptyMagazine
                                : ReloadPhase::SegmentInsertInterrupted))
                            return Fail(error, "invalid weapon reload record");
                        reload.phase = static_cast<ReloadPhase>(phase);
                    }
                }
                if (version >= 4)
                {
                    bool present;
                    if (!ReadField(input, "motion_unsettled", p.motionUnsettled)
                        || !ReadField(input, "has_player_motion", present) || (version == 4 && !p.motionUnsettled && !present))
                        return Fail(error, "missing player motion marker");
                    if (present)
                    {
                        auto &motion = p.motion.emplace();
                        if (!ReadOptional(input, "jump_origin_z", motion.jumpOriginZ)
                            || !ReadField(input, "player_motion", motion.jumpAgeMs, motion.movementTimeMs,
                                motion.landingStun, motion.knockback, motion.aimSpreadScale, motion.bobCycle)
                            || (version >= 14 && !ReadField(input, "water_level", motion.waterLevel)))
                            return Fail(error, "invalid player motion record");
                        if (motion.waterLevel >= 4)
                        {
                            auto &breath = motion.waterBreath.emplace();
                            if (!ReadField(input, "water_breath", breath.ageMs, breath.breathMs,
                                breath.damageIntervalMs, breath.damage))
                                return Fail(error, "invalid underwater damage clock");
                        }
                    }
                }
                if (version >= 5)
                {
                    bool present;
                    if (!ReadField(input, "has_left_reload", present))
                        return Fail(error, "missing left reload marker");
                    if (present)
                    {
                        unsigned phase;
                        auto &reload = p.reloadLeft.emplace();
                        if (!ReadField(input, "left_reload", phase, reload.remainingMs, reload.ammoDelayMs)
                            || phase > static_cast<unsigned>(ReloadPhase::EmptyMagazine))
                            return Fail(error, "invalid left reload record");
                        reload.phase = static_cast<ReloadPhase>(phase);
                    }
                    unsigned count;
                    if (!ReadField(input, "quick_reload_weapons", count) || count > result.weapons.size())
                        return Fail(error, "invalid quick reload weapon count");
                    p.quickReloadWeapons.resize(count);
                    for (auto &name : p.quickReloadWeapons)
                        if (!ReadField(input, "quick_reload_weapon", name))
                            return Fail(error, "invalid quick reload weapon record");
                }
                if (version >= 6)
                {
                    bool aimPresent, sprintPresent;
                    if (!ReadField(input, "aim_state", p.aimUnsettled, aimPresent))
                        return Fail(error, "invalid aim state marker");
                    if (aimPresent)
                    {
                        auto &aim = p.aim.emplace();
                        if (!ReadField(input, "weapon_aim", aim.fraction, aim.exitDelayMs, aim.requested,
                            aim.breathMs, aim.breathScale, aim.holdingBreath, aim.zoomSelection, aim.zoomLatchAgeMs, aim.zoomLatch))
                            return Fail(error, "invalid weapon aim record");
                    }
                    if (!ReadField(input, "sprint_state", p.sprintUnsettled, sprintPresent))
                        return Fail(error, "invalid sprint state marker");
                    if (sprintPresent)
                    {
                        auto &sprint = p.sprintRecovery.emplace();
                        if (!ReadField(input, "sprint_recovery", sprint.startAgeMs, sprint.endAgeMs, sprint.startAllowanceMs,
                            sprint.durationMs, sprint.cooldownMs, sprint.delayed, sprint.releaseRequired))
                            return Fail(error, "invalid sprint recovery record");
                    }
                    if (!ReadOptional(input, "barrier_reward", p.barrierReward))
                        return Fail(error, "invalid barricade reward tally");
                }
                if (version >= 7)
                {
                    bool boltPresent, sprintPresent;
                    if (!ReadField(input, "recoil_lock", p.recoilLockMs)
                        || !ReadField(input, "has_bolt_action", boltPresent))
                        return Fail(error, "invalid weapon cycle markers");
                    if (boltPresent)
                    {
                        auto &bolt = p.bolt.emplace();
                        if (!ReadField(input, "bolt_action", bolt.remainingMs, bolt.boltDelayMs, bolt.shotCount,
                            bolt.afterBolt, bolt.aimedAnimation))
                            return Fail(error, "invalid bolt action");
                    }
                    if (!ReadField(input, "has_sprint_action", sprintPresent))
                        return Fail(error, "invalid sprint action marker");
                    if (sprintPresent)
                    {
                        unsigned phase;
                        bool active;
                        auto &sprint = p.sprintAction.emplace();
                        if (!ReadField(input, "sprint_action", phase, sprint.remainingMs, sprint.emptyWeapon, active)
                            || phase > static_cast<unsigned>(SprintPhase::Exit))
                            return Fail(error, "invalid sprint action");
                        sprint.phase = static_cast<SprintPhase>(phase);
                        if (active)
                        {
                            auto &run = sprint.active.emplace();
                            if (!ReadField(input, "active_sprint", run.elapsedMs, run.allowanceMs, run.durationMs,
                                run.cooldownMs, run.delayed) || !ReadOptional(input, "sprint_previous_end", run.previousEndAgeMs))
                                return Fail(error, "invalid active sprint clock");
                        }
                    }
                }
                if (version >= 8)
                {
                    bool present;
                    if (!ReadField(input, "has_weapon_recovery", present))
                        return Fail(error, "invalid weapon recovery marker");
                    if (present)
                    {
                        unsigned phase;
                        auto &recovery = p.weaponRecovery.emplace();
                        if (!ReadField(input, "weapon_recovery", phase, recovery.remainingMs, recovery.shotCount,
                            recovery.aimedAnimation) || phase > static_cast<unsigned>(
                                version >= 19 ? WeaponRecoveryPhase::NightVisionRemove
                                              : version >= 17 ? WeaponRecoveryPhase::AlternateLower
                                              : version >= 11 ? WeaponRecoveryPhase::FireWindup
                                              : version >= 10 ? WeaponRecoveryPhase::BurstBetweenShots
                                              : version >= 9 ? WeaponRecoveryPhase::MeleeReturn : WeaponRecoveryPhase::EmptyRaise)
                            || (version >= 9 && !ReadField(input, "weapon_action_delay", recovery.actionDelayMs))
                            || (version >= 13 && !ReadField(input, "weapon_switch_target", std::quoted(recovery.switchWeapon))))
                            return Fail(error, "invalid weapon recovery");
                        recovery.phase = static_cast<WeaponRecoveryPhase>(phase);
                    }
                    unsigned count;
                    if (!ReadField(input, "raised_weapons", count) || count > result.weapons.size())
                        return Fail(error, "invalid previously raised weapon count");
                    p.previouslyRaisedWeapons.resize(count);
                    for (auto &name : p.previouslyRaisedWeapons)
                        if (!ReadField(input, "raised_weapon", name))
                            return Fail(error, "invalid previously raised weapon record");
                    if (version >= 10 && !ReadField(input, "alternate_primary", std::quoted(p.alternatePrimary)))
                        return Fail(error, "invalid alternate primary weapon record");
                }
                bool moonEnvironment = version == 12;
                if (version >= 13 && !ReadField(input, "has_moon_environment", moonEnvironment))
                    return Fail(error, "invalid Moon player environment marker");
                if (moonEnvironment)
                {
                    auto &moon = p.moonEnvironment.emplace();
                    if (!ReadField(input, "moon_environment", moon.onMoon, moon.powered, moon.lowGravity))
                        return Fail(error, "invalid Moon player environment");
                }
                if (version >= 15)
                {
                    bool hasInjury = true;
                    if (version >= 16 && !ReadField(input, "has_injury_continuation", hasInjury))
                        return Fail(error, "missing injury continuation flag");
                    if (hasInjury)
                    {
                        bool overlayPresent;
                        if (!p.recovery || !ReadField(input, "injury_continuation", p.recovery->pendingDamage,
                            p.recovery->hurtAgain, overlayPresent) || (!p.recovery->pendingDamage && !overlayPresent))
                            return Fail(error, "invalid injury continuation marker");
                        if (overlayPresent)
                        {
                            auto &overlay = p.recovery->overlay.emplace();
                            unsigned pulse;
                            if (!ReadField(input, "health_overlay", pulse, overlay.step, overlay.waitTicks,
                                overlay.strongFadeRemainingMs, overlay.fromAlpha, overlay.targetAlpha,
                                overlay.fadeAgeMs, overlay.fadeDurationMs, overlay.redFlag)
                                || pulse > static_cast<unsigned>(HealthOverlayPulse::Settle))
                                return Fail(error, "invalid health overlay");
                            overlay.pulse = static_cast<HealthOverlayPulse>(pulse);
                        }
                    }
                }
                if (version >= 16)
                {
                    bool wpPresent = false, lsPresent = false;
                    if (!ReadField(input, "has_weapon_powerup", wpPresent))
                        return Fail(error, "missing weapon powerup marker");
                    if (wpPresent)
                    {
                        unsigned kind = 0;
                        auto &wp = p.weaponPowerup.emplace();
                        if (!ReadField(input, "weapon_powerup", kind, std::quoted(wp.previousWeapon), wp.hudTime, wp.waitTicks)
                            || kind > static_cast<unsigned>(WeaponPowerupKind::Tesla))
                            return Fail(error, "invalid weapon powerup record");
                        wp.kind = static_cast<WeaponPowerupKind>(kind);
                    }
                    if (!ReadField(input, "has_last_stand", lsPresent))
                        return Fail(error, "missing last stand marker");
                    if (lsPresent)
                    {
                        auto &ls = p.lastStand.emplace();
                        unsigned storedCount = 0;
                        if (!ReadField(input, "last_stand", ls.waitingToRevive, ls.bleedoutTime, ls.bleedoutWaitTicks,
                                ls.reviveWaitTicks, ls.startOffsetMs, std::quoted(ls.lastActiveWeapon),
                                std::quoted(ls.lastStandPistol), ls.hadPistol, ls.specialSoloSwap)
                            || !ReadOptional(input, "last_stand_pre_max_health", ls.preMaxHealth)
                            || !ReadOptional(input, "last_stand_lethal_ammo", ls.savedLethalAmmo)
                            || !ReadOptional(input, "last_stand_tactical_ammo", ls.savedTacticalAmmo)
                            || !ReadField(input, "last_stand_stored_weapons", storedCount) || storedCount > kMaximumWeapons)
                            return Fail(error, "invalid last stand record");
                        ls.storedWeapons.resize(storedCount);
                        for (auto &sw : ls.storedWeapons)
                            if (!ReadField(input, "last_stand_stored_weapon", std::quoted(sw.weapon),
                                    sw.clip, sw.leftClip, sw.stock, sw.total, sw.given))
                                return Fail(error, "invalid last stand stored weapon");
                    }
                }
                if (version >= 18)
                {
                    const auto hand = [&](const char *key, std::optional<HandFireClock> &fire) {
                        bool present = false;
                        if (!ReadField(input, key, present))
                            return false;
                        if (!present)
                            return true;
                        auto &clock = fire.emplace();
                        return bool(input >> clock.remainingMs >> clock.fireDelayMs >> clock.shotCount);
                    };
                    if (!hand("right_fire_clock", p.dualFireRight) || !hand("left_fire_clock", p.dualFireLeft)
                        || (version == 18 && !p.dualFireRight && !p.dualFireLeft))
                        return Fail(error, "invalid dual-wield fire clocks");
                }
                if (version >= 19)
                {
                    bool present = false;
                    if (!ReadField(input, "has_melee_charge", present))
                        return Fail(error, "missing melee charge marker");
                    if (present)
                    {
                        auto &charge = p.meleeCharge.emplace();
                        if (!ReadField(input, "melee_charge", charge.yaw, charge.dist, charge.timeMs))
                            return Fail(error, "invalid melee charge record");
                    }
                    if (!ReadField(input, "has_offhand_action", present))
                        return Fail(error, "missing offhand action marker");
                    if (present)
                    {
                        unsigned phase = 0;
                        auto &offhand = p.offhandAction.emplace();
                        if (!ReadField(input, "offhand_action", phase, std::quoted(offhand.weapon), offhand.remainingMs,
                                offhand.actionDelayMs, offhand.grenadeTimeLeftMs, offhand.emptyPrimary)
                            || phase > static_cast<unsigned>(OffhandPhase::End))
                            return Fail(error, "invalid offhand action record");
                        offhand.phase = static_cast<OffhandPhase>(phase);
                    }
                    unsigned heatCount = 0;
                    if (!ReadField(input, "weapon_heats", heatCount) || heatCount > result.weapons.size())
                        return Fail(error, "invalid weapon heat count");
                    p.weaponHeats.resize(heatCount);
                    for (auto &heat : p.weaponHeats)
                        if (!ReadField(input, "weapon_heat", std::quoted(heat.weapon), heat.heatPercent, heat.overheating))
                            return Fail(error, "invalid weapon heat record");
                    if (!ReadField(input, "weapon_spin_lerp", p.weaponSpinLerp)
                        || !ReadField(input, "has_map_items", present))
                        return Fail(error, "invalid weapon spin or map items marker");
                    if (present)
                    {
                        auto &items = p.mapItems.emplace();
                        if (!ReadField(input, "map_items", items.bowieEquipped, items.sickleEquipped,
                                std::quoted(items.equipmentName), items.equipmentActive, items.equipmentGotInRound))
                            return Fail(error, "invalid map items record");
                    }
                }
                if (version >= 20)
                {
                    int scoreLost = 0;
                    if (!ReadField(input, "last_stand_score_lost", scoreLost) || scoreLost < 0)
                        return Fail(error, "invalid last stand score lost");
                    if (p.lastStand)
                        p.lastStand->scoreLostWhenDowned = scoreLost;
                    else if (scoreLost != 0)
                        return Fail(error, "unexpected last stand score lost");
                }
            }
            return version == 1 || player;
        };
        if (!hasCoreProviders)
        {
            if (!readPlayer(input, 1))
                return false;
        }
        else if (!ReadVersionedProvider(input, "player_runtime", result.unknownPlayerProvider, readPlayer, 20, maxProviderBytes))
        {
            if (error.empty())
                return Fail(error, "invalid player_runtime provider");
            return false;
        }
        bool wave;
        if (!ReadField(input, "wave_runtime", wave))
            return Fail(error, "missing wave runtime record");
        if (wave)
        {
            auto &w = result.wave.emplace();
            if (!ReadField(input, "wave_active", w.active) || !ReadOptional(input, "power", w.powered)
                || !ReadOptional(input, "elapsed_ms", w.elapsedMs) || !ReadOptional(input, "enemy_health", w.enemyHealth)
                || !ReadOptional(input, "move_speed", w.moveSpeed) || !ReadOptional(input, "spawn_delay", w.spawnDelay))
                return Fail(error, "invalid wave runtime record");
            if (hasWorldProviders && !ReadOptional(input, "next_spawn_ticks", w.nextSpawnTicks))
                return Fail(error, "invalid ordinary spawn delay");
            if (hasExtendedProviders)
            {
                bool present;
                if (!ReadField(input, "previous_spawner", present))
                    return Fail(error, "missing previous spawner record");
                if (present)
                {
                    auto &source = w.previousSpawner.emplace();
                    if (!ReadField(input, "spawner_target", source.name, std::quoted(source.target))
                        || !vector("spawner_origin", source.origin))
                        return Fail(error, "invalid previous spawner record");
                }
            }
            for (unsigned i = 0; i < specialWaveKeys.size(); ++i)
                if (!ReadOptional(input, specialWaveKeys[i], w.nextSpecialRounds[i]))
                    return Fail(error, "invalid special wave record");
            if (hasMapProgression && !ReadOptional(input, "ordinary_spawner", w.ordinarySpawner))
                return Fail(error, "invalid ordinary spawner ownership");
        }
    }
    const auto readWorld = [&](std::istream &input, unsigned version) {
        const auto vector = [&input](const char *name, Vector &v) { return ReadField(input, name, v[0], v[1], v[2]); };
        bool present;
        if (!ReadField(input, "world_runtime", present))
            return Fail(error, "missing world runtime record");
        if (present)
        {
            auto &world = result.world.emplace();
            std::optional<unsigned> zones, steps;
            if (!ReadOptional(input, "initial_power", world.initialPower) || !ReadOptional(input, "box_location", world.boxLocation)
                || !ReadOptional(input, "box_uses", world.boxUses) || !ReadOptional(input, "box_moves", world.boxMoves)
                || !ReadOptional(input, "active_zones", zones) || (zones && *zones > maximumZones))
                return Fail(error, "invalid world runtime record");
            if (zones)
            {
                world.activeZones.emplace(*zones);
                for (auto &zone : *world.activeZones)
                    if (!ReadField(input, "zone", zone))
                        return Fail(error, "invalid active zone record");
            }
            if (!ReadOptional(input, "world_steps", steps) || (steps && *steps > kMaximumBlockers + 2))
                return Fail(error, "invalid world progression count");
            if (steps)
            {
                world.progression.emplace(*steps);
                for (auto &step : *world.progression)
                {
                    int action;
                    const int maxAction = static_cast<int>(version >= 12 ? WorldAction::Airlock : WorldAction::Debris);
                    if (!ReadField(input, "step", action, step.target) || action < 0 || action > maxAction)
                        return Fail(error, "invalid world progression record");
                    step.action = static_cast<WorldAction>(action);
                }
            }
            if (hasBoxAnchor)
            {
                bool settled;
                if (!ReadField(input, "settled_box", settled))
                    return Fail(error, "missing settled box record");
                if (settled)
                {
                    auto &box = world.settledBox.emplace();
                    if (!ReadField(input, "box_tag", std::quoted(box.authoredTag)) || !vector("box_origin", box.origin)
                        || !ReadOptional(input, "box_raygun_pulls", box.rayGunPulls))
                        return Fail(error, "invalid settled box record");
                }
            }
            if (hasActorRuntime)
            {
                bool present;
                if (!ReadField(input, "drop_bag", present))
                    return Fail(error, "missing drop bag record");
                if (present)
                {
                    unsigned count;
                    auto &bag = world.dropBag.emplace();
                    if (!ReadField(input, "drop_bag_state", count, bag.index, bag.roundDrops) || count > 64)
                        return Fail(error, "invalid drop bag record");
                    bag.order.resize(count);
                    for (auto &item : bag.order)
                        if (!ReadField(input, "drop_bag_item", item))
                            return Fail(error, "invalid drop bag item");
                }
                unsigned count;
                if (!ReadField(input, "revealed_wall_buys", count) || count > 64)
                    return Fail(error, "invalid wall-buy count");
                world.revealedWallBuys.resize(count);
                for (auto &buy : world.revealedWallBuys)
                {
                    if (!ReadField(input, "wall_buy", buy.target, buy.weapon) || !vector("wall_trigger_origin", buy.triggerOrigin)
                        || !vector("wall_model_origin", buy.modelOrigin) || !vector("wall_model_angles", buy.modelAngles))
                        return Fail(error, "invalid wall-buy record");
                    if (version >= 7)
                    {
                        bool sliding;
                        if (!ReadField(input, "wall_slide", sliding))
                            return Fail(error, "missing wall-buy slide marker");
                        if (sliding)
                        {
                            auto &slide = buy.slide.emplace();
                            if (!vector("wall_slide_origin", slide.origin) || !ReadField(input, "wall_slide_ms", slide.remainingMs))
                                return Fail(error, "invalid wall-buy slide record");
                        }
                    }
                    if (version >= 11)
                    {
                        unsigned kind = 0;
                        bool rolling = false;
                        if (!ReadField(input, "wall_buy_ext", kind, buy.revealed, buy.hacked, rolling)
                            || kind > static_cast<unsigned>(WallBuyKind::Spikemore))
                            return Fail(error, "invalid extended wall-buy record");
                        buy.kind = static_cast<WallBuyKind>(kind);
                        if (rolling)
                        {
                            auto &roll = buy.hackRoll.emplace();
                            if (!vector("wall_roll_angles", roll.angles) || !ReadField(input, "wall_roll_ms", roll.remainingMs))
                                return Fail(error, "invalid wall-buy hack roll record");
                        }
                    }
                }
                if (version >= 7 && !ReadField(input, "wall_buys_unsettled", world.wallBuysUnsettled))
                    return Fail(error, "invalid wall-buy coverage marker");
                if (!ReadField(input, "powerups_idle", world.powerupsIdle))
                    return Fail(error, "invalid power-up activity record");
            }
            if (hasWorldProviders)
            {
                bool present;
                if (!ReadField(input, "powerups_measured", world.powerupsMeasured)
                    || !ReadField(input, "box_layout", present))
                    return Fail(error, "missing box layout record");
                if (present)
                {
                    unsigned count;
                    auto &box = world.boxLayout.emplace();
                    if (!ReadField(input, "box_order", count, box.active, box.used) || count > kMaximumChests
                        || !ReadOptional(input, "box_tesla_pulls", box.teslaPulls))
                        return Fail(error, "invalid box order record");
                    box.order.resize(count);
                    for (auto &chest : box.order)
                    {
                        if (!ReadField(input, "chest_tag", chest.authoredTag) || !vector("chest_origin", chest.origin))
                            return Fail(error, "invalid box location");
                        if (version >= 10 && !ReadField(input, "chest_hacked_round", chest.hackedUntilRound))
                            return Fail(error, "invalid hacked box round");
                    }
                }
                unsigned count;
                if (!ReadField(input, "windows", count) || count > kMaximumWindows)
                    return Fail(error, "invalid window count");
                if (version >= 5 && !ReadField(input, "windows_unsettled", world.windowsUnsettled))
                    return Fail(error, "invalid window coverage marker");
                world.windows.resize(count);
                for (auto &window : world.windows)
                {
                    unsigned boards;
                    if (!ReadField(input, "window", window.target, window.clipDisabled, boards) || boards > kMaximumBoards
                        || !vector("window_origin", window.origin))
                        return Fail(error, "invalid window record");
                    if (version >= 11 && !ReadField(input, "window_repair_wait", window.activeRepairTicks, window.activeRepairCost))
                        return Fail(error, "invalid active window repair timer");
                    window.boards.resize(boards);
                    for (auto &board : window.boards)
                    {
                        if (!ReadField(input, "board_missing", board.missing))
                            return Fail(error, "invalid board record");
                        if (version >= 5)
                        {
                            unsigned piece;
                            bool fallen;
                            const auto maximum = version >= 6 ? WindowPiece::MetalRepairBoard : WindowPiece::RepairBoard;
                            if (!ReadField(input, "board_piece", piece, fallen) || piece > static_cast<unsigned>(maximum))
                                return Fail(error, "invalid window piece");
                            board.piece = static_cast<WindowPiece>(piece);
                            if (fallen)
                            {
                                auto &pose = board.fallenPose.emplace();
                                if (!vector("board_fallen_origin", pose.origin) || !vector("board_fallen_angles", pose.angles))
                                    return Fail(error, "invalid fallen window piece pose");
                            }
                        }
                        if (version >= 6)
                        {
                            std::optional<unsigned> panel;
                            if (!ReadOptional(input, "board_panel", panel)
                                || (panel && *panel > static_cast<unsigned>(WindowPanel::RemovedWithUnbrokenFlag)))
                                return Fail(error, "invalid backing panel state");
                            if (panel)
                                board.panel = static_cast<WindowPanel>(*panel);
                        }
                        if (version >= 11)
                        {
                            bool repairing = false;
                            if (!ReadField(input, "board_ext", board.bent, repairing))
                                return Fail(error, "invalid extended board record");
                            if (repairing)
                            {
                                auto &repair = board.repair.emplace();
                                if (!vector("board_repair_origin", repair.pose.origin)
                                    || !vector("board_repair_angles", repair.pose.angles)
                                    || !ReadField(input, "board_repair_state", repair.remainingTicks, repair.hidden))
                                    return Fail(error, "invalid active board repair record");
                            }
                        }
                        if (!vector("board_origin", board.origin) || !vector("board_angles", board.angles))
                            return Fail(error, "invalid board pose");
                    }
                }
                if (!ReadField(input, "drop_pacing", present))
                    return Fail(error, "missing drop pacing record");
                if (present)
                {
                    auto &pacing = world.dropPacing.emplace();
                    if (!ReadField(input, "pacing_state", pacing.scoreThreshold, pacing.scoreIncrement, pacing.pending))
                        return Fail(error, "invalid drop pacing record");
                }
                unsigned drops = 0;
                if (hasExtendedProviders)
                {
                    if (!ReadField(input, "live_drops", drops) || drops > kMaximumLiveDrops)
                        return Fail(error, "invalid live drop count");
                }
                else
                {
                    if (!ReadField(input, "live_drop", present))
                        return Fail(error, "missing live drop record");
                    drops = present;
                }
                world.liveDrops.resize(drops);
                for (auto &drop : world.liveDrops)
                    if (!ReadField(input, "live_drop_state", drop.name, drop.waitTicks)
                        || (hasExtendedProviders && !(input >> drop.blinkStage))
                        || (version >= 9 && !ReadField(input, "live_drop_detail", std::quoted(drop.weapon), drop.hackable))
                        || !vector("live_drop_origin", drop.origin) || !vector("live_drop_angles", drop.angles))
                        return Fail(error, "invalid live drop record");
                for (unsigned i = 0; i < powerupTimerKeys.size(); ++i)
                {
                    if (!ReadField(input, powerupTimerKeys[i], present))
                        return Fail(error, "missing power-up clock record");
                    if (present)
                    {
                        auto &timer = world.powerupTimers[i].emplace();
                        if (!(input >> timer.gameTicks >> timer.hudSeconds))
                            return Fail(error, "invalid power-up clock");
                    }
                }
                unsigned defconCount;
                if (!ReadOptional(input, "shang_switch_mask", world.shangSwitchMask)
                    || !ReadField(input, "defcon_switches", defconCount) || defconCount > (hasMapProgression ? 4u : 3u))
                    return Fail(error, "invalid map power or DEFCON record");
                world.defconSwitches.resize(defconCount);
                for (auto &used : world.defconSwitches)
                    if (!ReadField(input, "defcon_target", used.target) || !vector("defcon_origin", used.origin))
                        return Fail(error, "invalid DEFCON switch record");
                if (!ReadField(input, "weapon_cabinet", present))
                    return Fail(error, "missing weapon cabinet record");
                if (present)
                {
                    auto &cabinet = world.weaponCabinet.emplace();
                    if (!ReadField(input, "cabinet_identity", cabinet.target, cabinet.weapon)
                        || !vector("cabinet_trigger_origin", cabinet.triggerOrigin)
                        || !vector("cabinet_left_angles", cabinet.doorAngles[0])
                        || !vector("cabinet_right_angles", cabinet.doorAngles[1]))
                        return Fail(error, "invalid weapon cabinet record");
                }
                if (hasExtendedProviders && !ReadWorldProviders(input, result.map, world, hasMechanics,
                    hasTeleporterTimers, hasMapProgression, hasWorldTransitions, hasInteractables, hasCoreProviders, error))
                    return false;
                if (version == 2)
                    world.ordinarySpawnsObserved = true;
                if (version >= 3 && !ReadField(input, "ordinary_spawns_observed", world.ordinarySpawnsObserved))
                    return Fail(error, "missing ordinary spawner observation record");
                if (world.ordinarySpawnsObserved)
                {
                    if (!ReadField(input, "ordinary_spawns", present))
                        return Fail(error, "missing ordinary spawner record");
                    if (present)
                    {
                        auto &spawns = world.ordinarySpawns.emplace();
                        unsigned count;
                        bool previous;
                        if (!ReadField(input, "spawner_state", spawns.randomSeed, spawns.count, spawns.mixed,
                            spawns.capacityPollTicks, spawns.networkWaitTicks, spawns.roundWaitTicks, count, previous) || count > kMaximumOrdinarySpawners)
                            return Fail(error, "invalid ordinary spawner state");
                        const auto readSpawner = [&](ActorSpawner &spawner) {
                            return ReadField(input, "spawner", spawner.name, std::quoted(spawner.target))
                                && vector("spawner_origin", spawner.origin);
                        };
                        if (previous && !readSpawner(spawns.previous.emplace()))
                            return Fail(error, "invalid previous spawner");
                        spawns.order.resize(count);
                        for (auto &spawner : spawns.order)
                            if (!readSpawner(spawner))
                                return Fail(error, "invalid spawner order");
                    }
                }
                bool fireSale = version == 3;
                bool bonfireSale = false;
                if (version >= 4)
                {
                    bool hasSpeedUp;
                    if (!ReadField(input, "spawn_speedup", hasSpeedUp))
                        return Fail(error, "missing ordinary speed-up marker");
                    if (hasSpeedUp)
                    {
                        unsigned phase;
                        unsigned ticks;
                        if (!world.ordinarySpawns || !ReadField(input, "speedup_state", phase, ticks)
                            || phase > static_cast<unsigned>(SpeedUpPhase::Roster))
                            return Fail(error, "invalid ordinary speed-up record");
                        world.ordinarySpawns->speedUp = SpeedUp{static_cast<SpeedUpPhase>(phase), ticks};
                    }
                    bool lateUnmixed;
                    if (!ReadField(input, "unmixed_late_round", lateUnmixed) || (lateUnmixed && !world.ordinarySpawns))
                        return Fail(error, "invalid unmixed-round marker");
                    if (lateUnmixed)
                        world.ordinarySpawns->unmixedLateRound = true;
                    if (version >= 8)
                    {
                        bool mixedPresent = version == 8;
                        if (version >= 9 && !ReadField(input, "has_mixed_dog_round", mixedPresent))
                            return Fail(error, "missing mixed dog marker");
                        if (mixedPresent)
                        {
                            if (!world.ordinarySpawns)
                                return Fail(error, "mixed dog state requires the ordinary spawner");
                            auto &mixed = world.ordinarySpawns->mixedRound.emplace();
                            if (!ReadField(input, "mixed_dog_round", mixed.dogRoundCount, mixed.dogHealth, mixed.dogClips)
                                || !ReadOptional(input, "mixed_dog_hunted_by", mixed.huntedBy))
                                return Fail(error, "invalid mixed dog state");
                        }
                    }
                    if (!ReadField(input, "active_fire_sale", fireSale)
                        || !ReadField(input, "active_bonfire_sale", bonfireSale)
                        || (version == 4 && !hasSpeedUp && !bonfireSale && !lateUnmixed))
                        return Fail(error, "invalid active sale markers");
                }
                if (fireSale)
                {
                    auto &sale = world.fireSale.emplace();
                    if (!ReadField(input, "fire_sale", sale.gameTicks, sale.hudSeconds))
                        return Fail(error, "invalid active Fire Sale record");
                }
                if (bonfireSale)
                {
                    auto &sale = world.bonfireSale.emplace();
                    if (!ReadField(input, "bonfire_sale", sale.countdown.gameTicks, sale.countdown.hudSeconds, sale.forcedDefcon))
                        return Fail(error, "invalid active Bonfire Sale record");
                }
            }
            if (version >= 10)
            {
                unsigned activeCount = 0;
                if (!ReadField(input, "active_boxes", activeCount) || activeCount > kMaximumChests)
                    return Fail(error, "invalid active box count");
                world.activeBoxes.resize(activeCount);
                for (auto &active : world.activeBoxes)
                {
                    unsigned stage = 0;
                    if (!ReadField(input, "active_box", active.authoredTag, stage, active.openedByFireSale,
                            active.wasTemp, active.moonSummoned, active.moonRespin, active.lidRemainingMs,
                            active.spinIndex, active.waitTicks, active.blinkStage, std::quoted(active.weapon),
                            active.moveRemainingMs, active.timedOut)
                        || stage > static_cast<unsigned>(ActiveBoxStage::Closing)
                        || !vector("active_box_origin", active.origin)
                        || !vector("active_box_weapon_origin", active.weaponOrigin)
                        || !vector("active_box_weapon_angles", active.weaponAngles))
                        return Fail(error, "invalid active box record");
                    active.stage = static_cast<ActiveBoxStage>(stage);
                }
            }
            if (version >= 12 && !ReadField(input, "blockers_unsettled", world.blockersUnsettled))
                return Fail(error, "invalid blocker coverage marker");
            if (version >= 13)
            {
                bool hasBoss = false;
                if (!ReadField(input, "boss_controller", hasBoss))
                    return Fail(error, "missing boss controller marker");
                if (hasBoss)
                {
                    unsigned kind = 0;
                    auto &b = world.bossController.emplace();
                    if (!ReadField(input, "boss_state", kind, b.phase, b.roundCount, b.prevRound, b.nextRound,
                            b.activeCount, b.zombiesBeforeSpawn, b.deathCount, b.packsKilled,
                            b.active, b.intermission, b.freePerkFlag, b.enraged, b.waitTicks)
                        || kind > static_cast<unsigned>(BossKind::Astronaut))
                        return Fail(error, "invalid boss controller record");
                    b.kind = static_cast<BossKind>(kind);
                }
            }
            if (version >= 14)
            {
                unsigned ordCount = 0;
                if (!ReadField(input, "live_ordnance", ordCount) || ordCount > kMaximumLiveOrdnance)
                    return Fail(error, "invalid live ordnance count");
                world.liveOrdnance.resize(ordCount);
                for (auto &ord : world.liveOrdnance)
                {
                    unsigned kind = 0;
                    if (!ReadField(input, "ordnance_state", kind, std::quoted(ord.weapon),
                            ord.remainingMs, ord.modelVariant, ord.gravity, ord.settled, ord.poiActive,
                            ord.clusterRemaining, ord.clusterWaitMs)
                        || kind > static_cast<unsigned>(LiveOrdnanceKind::QuantumBomb)
                        || !vector("ordnance_origin", ord.origin)
                        || !vector("ordnance_angles", ord.angles)
                        || !vector("ordnance_velocity", ord.velocity))
                        return Fail(error, "invalid live ordnance record");
                    ord.kind = static_cast<LiveOrdnanceKind>(kind);
                }
                bool hasPap = false;
                if (!ReadField(input, "active_pap", hasPap))
                    return Fail(error, "missing active pap marker");
                if (hasPap)
                {
                    unsigned phase = 0;
                    auto &pap = world.activePackAPunch.emplace();
                    if (!ReadField(input, "active_pap_state", phase, std::quoted(pap.baseWeapon),
                            std::quoted(pap.upgradeWeapon), pap.remainingMs, pap.dualWield)
                        || phase > static_cast<unsigned>(PackAPunchPhase::Offering)
                        || !vector("active_pap_origin", pap.triggerOrigin))
                        return Fail(error, "invalid active pap record");
                    pap.phase = static_cast<PackAPunchPhase>(phase);
                }
                unsigned blkCount = 0;
                if (!ReadField(input, "active_blockers", blkCount) || blkCount > kMaximumActiveBlockers)
                    return Fail(error, "invalid active blockers count");
                world.activeBlockers.resize(blkCount);
                for (auto &blk : world.activeBlockers)
                {
                    unsigned kind = 0;
                    if (!ReadField(input, "active_blocker", kind, std::quoted(blk.target),
                            blk.remainingMs, blk.pathsConnected)
                        || kind > static_cast<unsigned>(ActiveBlockerKind::Airlock))
                        return Fail(error, "invalid active blocker record");
                    blk.kind = static_cast<ActiveBlockerKind>(kind);
                }
            }
        }
        bool hasWaveV13 = false;
        if (version >= 13)
        {
            bool hasTransition = false, hasSpecial = false;
            if (!ReadField(input, "wave_transition", hasTransition))
                return Fail(error, "missing wave transition marker");
            if (hasTransition)
            {
                unsigned phase = 0;
                if (!result.wave)
                    return Fail(error, "wave transition requires wave runtime");
                auto &t = result.wave->transition.emplace();
                if (!ReadField(input, "wave_transition_state", phase, t.remainingTicks, t.chalkStep, t.fadeIn, t.targetRound)
                    || (phase != static_cast<unsigned>(WaveTransitionPhase::ChalkRoundOver)
                        && phase != static_cast<unsigned>(WaveTransitionPhase::ChalkOneUp)))
                    return Fail(error, "invalid wave transition record");
                t.phase = static_cast<WaveTransitionPhase>(phase);
                hasWaveV13 = true;
            }
            if (!ReadField(input, "special_round", hasSpecial))
                return Fail(error, "missing special round marker");
            if (hasSpecial)
            {
                unsigned kind = 0, phase = 0;
                if (!result.wave)
                    return Fail(error, "special round requires wave runtime");
                auto &s = result.wave->specialRound.emplace();
                if (!ReadField(input, "special_round_state", kind, phase, s.waitTicks, s.spawnedCount, s.maxSpawns,
                        s.roundCount, s.enemyHealth, s.dogClips, s.intermission, s.lastEnemyDown, s.deathInPreGame,
                        std::quoted(s.quadRoundName))
                    || kind > static_cast<unsigned>(SpecialRoundKind::Monkey)
                    || phase < static_cast<unsigned>(SpecialRoundPhase::IntroWait)
                    || phase > static_cast<unsigned>(SpecialRoundPhase::Aftermath))
                    return Fail(error, "invalid special round record");
                s.kind = static_cast<SpecialRoundKind>(kind);
                s.phase = static_cast<SpecialRoundPhase>(phase);
                hasWaveV13 = true;
            }
        }
        return version == 1 || result.world.has_value() || hasWaveV13;
    };
    if (hasWorld && !hasCoreProviders && !readWorld(input, 1))
        return false;
    if (hasCoreProviders && !ReadVersionedProvider(input, "world_runtime", result.unknownWorldProvider, readWorld, 14, maxBytes))
    {
        if (error.empty())
            return Fail(error, "invalid world_runtime provider");
        return false;
    }
    if ((input >> std::ws).peek() != std::char_traits<char>::eof() || !Valid(result))
        return Fail(error, "invalid capture values or trailing records");

    capture = std::move(result);
    error.clear();
    return true;
}

Slot ReadSlot(const fs::path &root, std::string_view map, unsigned slot, bool previous)
{
    if (!IsMapSupported(map) || !ValidSlot(slot))
        return {SlotState::Unreadable, {}};
    BankResult banks[] = {ReadBank(Bank(root, map, slot, 0), map), ReadBank(Bank(root, map, slot, 1), map)};
    if (ConflictingBanks(banks))
        return {SlotState::Unreadable, {}};
    const unsigned newest = ActiveBank(banks);
    auto &active = banks[newest];
    auto &older = banks[1 - newest];
    if (previous)
    {
        if (active.capture && older.capture && active.revision.generation > older.revision.generation)
            return {SlotState::Valid, std::move(older.capture), older.revision};
        return {SlotState::Empty, {}};
    }
    if (active.capture)
        return {SlotState::Valid, std::move(active.capture), active.revision, older.state == SlotState::Unreadable};
    return {banks[0].state == SlotState::Empty && banks[1].state == SlotState::Empty
        ? SlotState::Empty : SlotState::Unreadable, {}};
}

std::unique_ptr<Thumbnail> ReadSlotThumbnail(const fs::path &root, std::string_view map, unsigned slot, SlotRevision revision)
{
    if (!IsMapSupported(map) || !ValidSlot(slot) || !revision.generation)
        return {};
    for (unsigned bank = 0; bank < 2; ++bank)
        if (auto image = ReadThumbnailBank(Bank(root, map, slot, bank).replace_extension(".zmthumb"), revision))
            return image;
    return {};
}

static bool WriteSlotLocked(const fs::path &root, unsigned slot, Capture capture, bool overwrite, std::string &error,
    std::optional<SlotRevision> expected, SlotRevision *published, const Thumbnail *thumbnail)
{
    if (!IsMapSupported(capture.map) || !ValidSlot(slot))
        return Fail(error, "invalid map or slot");
    const auto map = capture.map;
    BankResult banks[] = {ReadBank(Bank(root, map, slot, 0), map), ReadBank(Bank(root, map, slot, 1), map)};
    if (ConflictingBanks(banks))
        return Fail(error, "slot banks disagree at the same generation");
    const unsigned active = ActiveBank(banks);
    if (expected && (!banks[active].capture || banks[active].revision != *expected))
        return Fail(error, "loaded slot revision changed");
    if ((!overwrite || !banks[active].capture)
        && (banks[0].state != SlotState::Empty || banks[1].state != SlotState::Empty))
        return Fail(error, "slot is occupied");
    if (banks[active].capture && banks[active].capture->generation == std::numeric_limits<std::uint64_t>::max())
        return Fail(error, "slot generation exhausted");
    capture.generation = banks[active].capture ? banks[active].capture->generation + 1 : 1;

    std::string bytes;
    if (!EncodeCapture(capture, bytes, error))
        return false;
    const auto destination = Bank(root, map, slot, banks[active].capture ? 1 - active : 0);
    std::error_code ec;
    fs::create_directories(destination.parent_path(), ec);
    if (ec)
        return Fail(error, "cannot create the save directory");
    auto temporary = destination;
    temporary += ".pending";
    fs::remove(temporary, ec);
    if (ec || !WriteFile(temporary, bytes))
        return Fail(error, "cannot write or flush the capture");

    std::string decodeError;
    const auto staged = ReadBank(temporary, map, &decodeError);
    if (!decodeError.empty())
    {
        error = "staged capture failed readback: " + decodeError;
        return false;
    }
    if (!staged.capture)
        return Fail(error, "staged capture failed readback");
    if (*staged.capture != capture)
        return Fail(error, "staged capture changed during readback");
    if (expected && ReadSlot(root, map, slot).revision != *expected)
        return Fail(error, "loaded slot revision changed before publication");
    // Replace the inactive bank only. If publication is interrupted, the
    // active generation is still in its original file.
    fs::remove(destination, ec);
    if (ec)
        return Fail(error, "cannot replace the inactive save bank");
    fs::rename(temporary, destination, ec);
    if (ec)
        return Fail(error, "cannot publish the capture");
    if (published)
        *published = staged.revision;
    // The capture is already durable. A missing or damaged preview leaves
    // this generation available and cannot be mistaken for another revision.
    if (thumbnail)
    {
        try
        {
            PublishThumbnail(destination, staged.revision, *thumbnail);
        }
        catch (const std::exception &)
        {
            // File or allocation errors on the sidecar leave the save usable.
        }
    }
    error.clear();
    return true;
}

bool WriteSlot(const fs::path &root, unsigned slot, Capture capture, bool overwrite, std::string &error,
    std::optional<SlotRevision> expected, SlotRevision *published, const Thumbnail *thumbnail)
{
    std::lock_guard lock(writeMutex);
    return WriteSlotLocked(root, slot, std::move(capture), overwrite, error, expected, published, thumbnail);
}

bool WriteNextSlot(const fs::path &root, Capture capture, unsigned &slot, std::string &error, const Thumbnail *thumbnail,
    SlotRevision *published)
{
    std::lock_guard lock(writeMutex);
    if (!IsMapSupported(capture.map))
        return Fail(error, "invalid map");
    for (unsigned candidate = 1; candidate <= kSlots; ++candidate)
        if (ReadSlot(root, capture.map, candidate).state == SlotState::Empty)
        {
            if (!WriteSlotLocked(root, candidate, std::move(capture), false, error, {}, published, thumbnail))
                return false;
            slot = candidate;
            return true;
        }
    return Fail(error, "all ten slots are occupied");
}

bool DeleteSlot(const fs::path &root, std::string_view map, unsigned slot, std::string &error)
{
    std::lock_guard lock(writeMutex);
    if (!IsMapSupported(map) || !ValidSlot(slot))
        return Fail(error, "invalid map or slot");
    std::string firstError;
    for (unsigned bank = 0; bank < 2; ++bank)
    {
        const auto snap = Bank(root, map, slot, bank);
        const auto thumb = fs::path(snap).replace_extension(".zmthumb");
        auto snapPending = snap;
        snapPending += ".pending";
        auto thumbPending = thumb;
        thumbPending += ".pending";
        for (const auto &path : {snap, thumb, snapPending, thumbPending})
        {
            std::error_code ec;
            fs::remove(path, ec);
            if (ec && firstError.empty())
                firstError = "cannot remove " + path.filename().string() + ": " + ec.message();
        }
    }
    if (!firstError.empty())
        return Fail(error, firstError.c_str());
    error.clear();
    return true;
}
}
