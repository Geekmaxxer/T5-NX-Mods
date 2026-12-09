#include <game_mp/checkpoint_archive.h>
#include <game_mp/zmsaver_capture.h>

#include <array>
#include <fstream>
#include <iostream>
#include <latch>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
using namespace zmsaver;

void Check(bool result, const char *description)
{
    if (!result)
        throw std::runtime_error(description);
    std::cout << description << '\n';
}

Capture Kino()
{
    Capture saved;
    saved.map = "zombie_theater";
    saved.mapIdentity = 1;
    saved.scriptIdentity = 2;
    saved.generation = 1;
    saved.timestamp = 3;
    saved.round = 4;
    saved.remainingSpawns = 5;
    saved.points = 1500;
    saved.health = saved.maxHealth = 100;
    saved.activeWeapon = "m1911_zm";
    saved.weapons.push_back(Weapon{"m1911_zm"});
    auto &player = saved.player.emplace();
    player.weaponReady = true;
    player.onStaticGround = true;
    saved.blockers.emplace();
    auto &wave = saved.wave.emplace();
    wave.active = true;
    wave.ordinarySpawner = true;
    wave.powered = 0;
    wave.elapsedMs = 4500;
    wave.enemyHealth = 450;
    wave.moveSpeed = 32.0f;
    wave.spawnDelay = 1.75f;
    auto &world = saved.world.emplace();
    world.initialPower = 0;
    world.progression.emplace();
    world.powerupsMeasured = true;
    world.powerupsIdle = true;
    world.ordinarySpawnsObserved = true;
    auto &spawns = world.ordinarySpawns.emplace();
    spawns.randomSeed = 4702;
    spawns.count = 6;
    spawns.capacityPollTicks = 2;
    spawns.roundWaitTicks = 17;
    spawns.speedUp = SpeedUp{SpeedUpPhase::Count, 34};
    spawns.order.push_back(ActorSpawner{"stage_zone_spawners", "stage_riser", {1, 2, 3}});
    return saved;
}

void RoundTrip(const Capture &saved, const char *description)
{
    std::string bytes, error;
    Capture decoded;
    if (!EncodeCapture(saved, bytes, error) || !DecodeCapture(bytes, decoded, error))
        throw std::runtime_error(error);
    Check(saved == decoded, description);
}

void TestOrdinaryRoundAdmission()
{
    auto saved = Kino();
    auto &wave = *saved.wave;
    auto &spawns = *saved.world->ordinarySpawns;
    int health = 450;
    for (int round = 5; round <= 15; ++round)
    {
        saved.round = round;
        health += round < 10 ? 100 : static_cast<int>(static_cast<float>(health) * .1f);
        wave.enemyHealth = health;
        wave.nextSpecialRounds[kDogScheduleIndex] = round + 1;
        if (round == 10)
            spawns.speedUp.reset();
        Check(CanResumeRemainingWave(saved), "An ordinary Kino wave above round four can resume");
        RoundTrip(saved, "The higher round retains the ordinary scheduler and its deadlines");
    }
    wave.ordinarySpawner = false;
    saved.world->ordinarySpawnsObserved = false;
    saved.world->ordinarySpawns.reset();
    Check(CanRestorePlayer(saved) && !CanRestartWave(saved) && !CanResumeRemainingWave(saved),
        "An active special spawner retains player restore and gates wave restore");
    RoundTrip(saved, "Active special wave metadata remains readable");
}

void TestLiveDropAdmission()
{
    auto saved = Kino();
    auto &world = *saved.world;
    world.powerupsIdle = false;
    world.dropBag = DropBag{{"full_ammo", "double_points", "insta_kill"}, 2, 2};
    world.dropPacing = DropPacing{2500.0f, 2000.0f, false};
    world.liveDrops = {
        {"full_ammo", {-102.0f, -1060.0f, 122.625f}, {0.0f, 65.0f, 0.0f}, 240, -1},
        {"double_points", {-102.0f, -1450.0f, 122.625f}, {18.0f, 140.0f, -33.0f}, 2, 39},
    };
    Check(CanResumeRemainingWave(saved), "Two supported live drops admit same-wave continuation");
    RoundTrip(saved, "Pre-blink and last-blink drops retain independent timers and poses");

    std::string bytes, error;
    auto &blinking = world.liveDrops.back();
    blinking.waitTicks = 3;
    Check(!EncodeCapture(saved, bytes, error), "A final blink cannot outlast its stock interval");
    blinking.waitTicks = 2;
    blinking.blinkStage = 40;
    Check(!EncodeCapture(saved, bytes, error), "An expired drop cannot be serialized as live");
    blinking.blinkStage = 39;
    world.powerupsIdle = true;
    Check(!EncodeCapture(saved, bytes, error), "A checkpoint cannot advertise idle power-ups while drops remain");
}

void TestOneShotAudioProgress()
{
    auto saved = Kino();
    auto &audio = saved.world->mapAudio.emplace();
    audio.meteors = OneShotProgress{2, {{10, 20, 30}, {40, 50, 60}}};
    audio.radios = OneShotProgress{1, {{15, 25, 35}}};
    RoundTrip(saved, "Kino retains independent partial meteor and radio progress");

    audio.meteors->count = 3;
    audio.meteors->used.push_back({70, 80, 90});
    audio.radios->count = 2;
    audio.radios->used.push_back({45, 55, 65});
    RoundTrip(saved, "Kino retains the completed song triggers and advanced radio sequence");

    saved.wave->powered = 1;
    saved.world->initialPower = 1;
    auto &mechanics = saved.world->mapMechanics.emplace();
    mechanics.kinoReels = KinoReels{{0, 1, 2}, {{{-2613, 329, 87}, {-2462, -1108, 87}, {1841, -2218, 171}}}, 4, 2, {0}};
    RoundTrip(saved, "Physical radio use and the projector's ordered insertions retain independent records");
    saved.world->mapMechanics.reset();
    saved.wave->powered = 0;
    saved.world->initialPower = 0;

    std::string bytes, error;
    audio.meteors->used.pop_back();
    Check(!EncodeCapture(saved, bytes, error), "A consumed meteor needs a distinct authored trigger position");
    saved.map = "zombie_cod5_asylum";
    audio = {};
    audio.toiletFlushes = 2;
    RoundTrip(saved, "Verruckt remembers the next flush will start the song");
    audio.toiletFlushes = 3;
    RoundTrip(saved, "Verruckt remembers its completed song after reload");
}

void TestSumpfAudioProgress()
{
    auto saved = Kino();
    saved.map = "zombie_cod5_sumpf";
    auto &audio = saved.world->mapAudio.emplace();
    audio.sumpfRadios = SumpfRadios{0x49, 0x09};
    for (unsigned phoneStep = 1; phoneStep <= 3; ++phoneStep)
    {
        audio.sumpfPhone = phoneStep;
        RoundTrip(saved, "The Shi No Numa phone step and independent radio loops both survive capture");
    }
    audio.sumpfPhone = 4;
    audio.sumpfRadios = SumpfRadios{0xff, 0x38};
    RoundTrip(saved, "Shi No Numa retains both completed radio groups and the spent phone");

    audio.sumpfPhone.reset();
    audio.sumpfRadios = SumpfRadios{0x07, 0x00};
    audio.sumpfPhoneTransition = SumpfPhoneTransition{SumpfPhonePhase::PickupDelay, 6, 0};
    audio.sumpfRadioCues = {{0, SumpfRadioCuePhase::PreCueDelay, 1, 0}};
    RoundTrip(saved, "Shi No Numa captures phone pickup delay and pre-cue PA wait");

    audio.sumpfPhone = 3;
    audio.sumpfPhoneTransition = SumpfPhoneTransition{SumpfPhonePhase::Ring2Delay, 14, 0};
    audio.sumpfRadios = SumpfRadios{0xff, 0x00};
    audio.sumpfRadioCues = {{0, SumpfRadioCuePhase::Playing, 0, 4250}, {1, SumpfRadioCuePhase::Playing, 0, 1200}};
    audio.sumpfRadioAudio = {{"battle_message", 3100}, {"whisper_message", 950}};
    audio.nachtNextStation = 4;
    audio.nachtRadioPlayedMs = 5200;
    audio.nachtRadioCooldownTicks = 18;
    RoundTrip(saved, "Shi No Numa captures phone rings, active PA radio cues, one-shot radios, and sumpf_kzmb playback");

    std::string bytes, error;
    audio.sumpfPhoneTransition = SumpfPhoneTransition{SumpfPhonePhase::Ring2Delay, 21, 0};
    Check(!EncodeCapture(saved, bytes, error), "Out-of-range Shi No Numa phone transition timer is rejected");
    audio.sumpfPhoneTransition.reset();
    audio.sumpfRadioCues = {{0, SumpfRadioCuePhase::Playing, 1, 100}};
    Check(!EncodeCapture(saved, bytes, error), "Playing PA radio cue cannot carry a delay tick");
    audio.sumpfRadioCues.clear();
    audio.sumpfRadioAudio = {{"secret_message", 100}};
    Check(!EncodeCapture(saved, bytes, error), "One-shot radio playback rejects non-one-shot aliases");
    audio.sumpfRadioAudio.clear();
    audio.sumpfRadios = SumpfRadios{0x49, 0x0b};
    Check(!EncodeCapture(saved, bytes, error), "A radio cannot loop static before its trigger has been used");
    audio.sumpfRadios = SumpfRadios{0xff, 0x38};
    audio.sumpfPhone = 5;
    Check(!EncodeCapture(saved, bytes, error), "An out-of-range Shi No Numa phone step is rejected");
}

void TestTrapAdmission()
{
    auto saved = Kino();
    auto &world = *saved.world;
    auto &traps = world.coolingTraps;
    saved.wave->powered = world.initialPower = 1;
    // Use a neutral fixture to isolate trap admission from Kino's powered roof workers.
    saved.map = "zombie_cosmodrome";
    traps = {{"door_arc", "electric", {10, 20, 30}, 100, true},
             {"furnace", "fire", {40, 50, 60}, 1200, false}};
    Check(CanResumeRemainingWave(saved), "Settled active and cooling stock traps admit continuation");
    RoundTrip(saved, "Stock electric and fire traps retain separate stages and durations");

    std::string bytes, error;
    traps.back().active = true;
    Check(!EncodeCapture(saved, bytes, error), "An active trap cannot borrow a cooldown-length deadline");
    traps.clear();
    world.trapsUnsettled = true;
    Check(CanRestartWave(saved) && !CanResumeRemainingWave(saved), "An unsupported trap transition gates exact continuation");

    world.trapsUnsettled = false;
    saved.map = "zombie_cod5_asylum";
    traps = {{"north_arc", "asylum_electric", {10, 20, 30}, kAsylumTrapStartupTicks, true}};
    RoundTrip(saved, "The corridor worker can resume at its minimum supported startup window");
    --traps.front().waitTicks;
    Check(!EncodeCapture(saved, bytes, error), "A corridor deadline that is too close cannot be reconstructed safely");
    ++traps.front().waitTicks;
    traps.push_back({"south_arc", "asylum_electric", {40, 50, 60}, 100, true});
    Check(!EncodeCapture(saved, bytes, error), "Overlapping active Verruckt corridors are rejected");

    saved.map = "zombie_cod5_sumpf";
    traps = {{"pen_lever", "sumpf_flogger", {10, 20, 30}, 80, false},
             {"jugg_elec", "sumpf_electric", {70, 80, 90}, 200, true},
             {"speed_elec", "sumpf_electric", {100, 110, 120}, 1500, false}};
    RoundTrip(saved, "Flogger and Shi No Numa perk electric traps round-trip");
    traps[0] = {"pen_lever", "sumpf_flogger", {10, 20, 30}, 450, true};
    RoundTrip(saved, "Active swinging Flogger round-trips");
    traps[0] = {"pen_lever", "sumpf_flogger", {10, 20, 30}, kSumpfFloggerActiveTicks + kSumpfFloggerRampUpTicks, true};
    RoundTrip(saved, "Flogger ramp-up before swinging round-trips");
    traps[0].waitTicks = kSumpfFloggerActiveTicks + kSumpfFloggerRampUpTicks + 1;
    Check(!EncodeCapture(saved, bytes, error), "An over-limit active Flogger timer is rejected");
    traps[0] = {"pen_lever", "sumpf_flogger", {10, 20, 30}, 80, false};
    traps[2].active = true;
    Check(!EncodeCapture(saved, bytes, error), "Overlapping active Sumpf electric traps are rejected");
    traps[2].active = false;
    traps[0].switchPhase = TrapSwitchPhase::Closing;
    traps[0].waitTicks = 900;
    traps[0].switchMs = 250;
    traps[1].switchPhase = TrapSwitchPhase::Opening;
    traps[1].waitTicks = kSumpfElectricActiveTicks;
    traps[1].switchMs = 300;
    RoundTrip(saved, "Flogger closing switch and Sumpf opening switch round-trip");
    traps[1].waitTicks = kSumpfElectricActiveTicks - 1;
    Check(!EncodeCapture(saved, bytes, error), "Opening switch must keep full active duration");
    traps.resize(1);
    traps[0].switchPhase = TrapSwitchPhase::Opening;
    traps[0].active = true;
    traps[0].waitTicks = kSumpfFloggerActiveTicks + kSumpfFloggerRampUpTicks;
    traps[0].switchMs = 200;
    RoundTrip(saved, "Flogger opening switch round-trips");
    traps[0].waitTicks = kSumpfFloggerActiveTicks;
    Check(!EncodeCapture(saved, bytes, error), "Flogger opening switch must keep full active plus ramp-up wait");

    for (const char *turretMap : {"zombie_theater", "zombie_cosmodrome"})
    {
        auto turretSave = Kino();
        turretSave.map = turretMap;
        turretSave.wave->powered = 1;
        turretSave.world->initialPower = 1;
        turretSave.world->coolingTraps = {{"turret_1", "auto_turret", {5, 10, 15}, 300, true}};
        RoundTrip(turretSave, "Active auto-turret is admitted on stock turret maps");
        turretSave.world->coolingTraps[0].switchPhase = TrapSwitchPhase::Opening;
        turretSave.world->coolingTraps[0].waitTicks = 600;
        turretSave.world->coolingTraps[0].switchMs = 200;
        RoundTrip(turretSave, "Auto-turret opening handle movement round-trips");
        turretSave.world->coolingTraps[0].switchPhase = TrapSwitchPhase::Closing;
        turretSave.world->coolingTraps[0].active = false;
        turretSave.world->coolingTraps[0].waitTicks = 0;
        turretSave.world->coolingTraps[0].switchMs = 150;
        RoundTrip(turretSave, "Auto-turret closing handle movement round-trips");
    }
    for (const char *nonTurretMap : {"zombie_pentagon", "zombie_coast"})
    {
        auto badTurret = Kino();
        badTurret.map = nonTurretMap;
        badTurret.wave->powered = 1;
        badTurret.world->initialPower = 1;
        badTurret.world->coolingTraps = {{"turret_1", "auto_turret", {5, 10, 15}, 300, true}};
        Check(!EncodeCapture(badTurret, bytes, error), "Maps without authored turret switches reject auto_turret");
    }

    auto templeSave = Kino();
    templeSave.map = "zombie_temple";
    templeSave.world->coolingTraps = {{"water_switch", "shang_waterfall", {1, 2, 3}, 0, false, TrapSwitchPhase::Closing, 400}};
    RoundTrip(templeSave, "Shangri-La waterfall plate return round-trips");
    templeSave.world->coolingTraps[0].switchMs = kWaterfallSwitchMoveMs + 1;
    Check(!EncodeCapture(templeSave, bytes, error), "Waterfall plate return rejects out-of-range duration");
}

void TestMixedDerRieseRound()
{
    auto saved = Kino();
    saved.map = "zombie_cod5_factory";
    saved.round = 16;
    auto &wave = *saved.wave;
    wave.enemyHealth = StockLateRoundHealth(saved.round);
    wave.nextSpecialRounds[kDogScheduleIndex] = 19;
    auto &spawns = *saved.world->ordinarySpawns;
    spawns.speedUp.reset();
    Check(!CanRestartWave(saved), "An unverified late Der Riese wave remains gated");
    spawns.mixedRound = MixedRound{4, 1300, true, 2};
    spawns.mixed = 1;
    spawns.previous = spawns.order.front();
    Check(CanResumeRemainingWave(saved), "A settled mixed-enabled Der Riese wave admits empty-roster continuation");
    RoundTrip(saved, "Mixed Der Riese preserves dog progression and the stock capacity poll");
    spawns.capacityPollTicks = 0;
    spawns.networkWaitTicks = 1;
    RoundTrip(saved, "Mixed Der Riese preserves the final network wait");
    spawns.networkWaitTicks = 0;
    wave.nextSpawnTicks = 12;
    wave.previousSpawner = spawns.previous;
    spawns.mixedRound->dogClips = false;
    spawns.mixedRound->huntedBy.reset();
    RoundTrip(saved, "Mixed Der Riese preserves spawn delay and an absent player dog counter");

    std::string bytes, error;
    spawns.mixedRound->dogHealth = 100;
    Check(!CanRestartWave(saved) && !EncodeCapture(saved, bytes, error), "Incompatible dog health keeps the save from admitting a mixed wave");
    spawns.mixedRound->dogHealth = 1300;
    wave.nextSpecialRounds[kDogScheduleIndex] = saved.round;
    Check(!CanRestartWave(saved) && !EncodeCapture(saved, bytes, error), "The next dog wave cannot masquerade as a mixed ordinary wave");
    wave.nextSpecialRounds[kDogScheduleIndex] = 19;
    Actor dog{};
    dog.className = "actor_zombie_dog";
    dog.health = 1300;
    saved.actors.push_back(dog);
    Check(!CanResumeRemainingWave(saved) && !CanRestoreOrdinaryActors(saved), "A live mixed dog still requires its own actor provider");
    saved.actors.clear();
    saved.map = "zombie_theater";
    Check(!CanRestartWave(saved) && !EncodeCapture(saved, bytes, error), "The Der Riese dog record is map-specific");

    spawns.mixedRound.reset();
    spawns.mixed = 0;
    spawns.unmixedLateRound = true;
    Check(CanResumeRemainingWave(saved), "Older unmixed late-wave records remain eligible");
    RoundTrip(saved, "An unmixed late wave retains its original provider format");
}

void TestInjuryContinuation()
{
    auto saved = Kino();
    saved.health = 10;
    auto &r = saved.player->recovery.emplace();
    r.regenDelayMs = 2400;
    r.pendingDamage = true;
    r.hurtAgain = true;
    Check(CanResumeRemainingWave(saved), "An unprocessed stock hit is eligible for same-wave continuation");
    RoundTrip(saved, "Health provider preserves the hit before the regeneration worker consumes it");

    r.hurtAgeMs = 850;
    r.oldRatio = 0.1f;
    r.lastInvulRatio = 0.1f;
    r.hurtAgain = false;
    r.pendingDamage = false;
    r.transition = InjuryTransition{9, 110, .4f, 5000, true, false};
    r.overlay = HealthOverlay{HealthOverlayPulse::Repeating, 2, 3, 4050, 213, 196, 75, 240, true};
    Check(CanResumeRemainingWave(saved), "A stock severe-health pulse composes with same-wave restore");
    RoundTrip(saved, "The pulse preserves fade endpoints, its step, and the stock deadline");

    std::string bytes, error;
    r.overlay->step = 4;
    Check(!EncodeCapture(saved, bytes, error), "A pulse cannot park beyond the four stock fade waits");
    r.overlay->step = 2;
    r.overlay->fadeAgeMs = 241;
    Check(!EncodeCapture(saved, bytes, error), "A fade age beyond its duration is rejected");
    r.overlay = HealthOverlay{HealthOverlayPulse::Settle, 0, 4, -2000, 123, 0, 300, 500, false};
    r.transition = InjuryTransition{0, 0, 0, 0, true, false};
    saved.health = saved.maxHealth;
    r.hurtAgeMs = 7000;
    RoundTrip(saved, "The final overlay fade can survive a fully healed save");
    r.overlay->redFlag = true;
    Check(!EncodeCapture(saved, bytes, error), "The stock final fade cannot carry an active flash flag");
}

void TestPoweredKino()
{
    auto saved = Kino();
    Check(CanResumeRemainingWave(saved), "Unpowered Kino admits a stock empty-roster wave");
    saved.wave->powered = 1;
    saved.world->progression->push_back({WorldAction::Power, "use_elec_switch"});
    auto &mechanics = saved.world->mapMechanics.emplace();
    mechanics.kinoPowerSettled = true;
    Check(CanRestartWave(saved) && !CanResumeRemainingWave(saved), "Older powered saves retain wave restart");
    RoundTrip(saved, "Older Kino map mechanics remain readable");

    mechanics.kinoRoofSpawnersReady = true;
    Check(CanResumeRemainingWave(saved), "Verified roof state admits powered Kino continuation");
    RoundTrip(saved, "Kino mechanics v2 records the settled roof controllers");

    Actor actor{};
    actor.className = "actor_zombie";
    actor.health = 375;
    actor.runtime = ActorRuntime{saved.world->ordinarySpawns->order.front(), 450, "run",
        ActorFailsafe{200, {12, 25, 44}, 300}, ActorAnimation{"zombie", "run3", "run", {}, 0}};
    saved.actors.push_back(actor);
    Check(CanRestoreOrdinaryActors(saved), "Powered Kino admits a bound standing roster");
    RoundTrip(saved, "Powered Kino composes with actor gait, failsafe and wave deadlines");

    saved.blockers->push_back({"zombie_door", "theater_to_foyer_door", 2, 2, 2, 0});
    auto &steps = *saved.world->progression;
    steps.push_back({WorldAction::Door, "theater_to_foyer_door"});
    Check(CanRestoreOrdinaryActors(saved), "Kino's electric door pair follows its saved power step");
    std::swap(steps[0], steps[1]);
    Check(!CanRestoreWorld(saved), "The electric pair cannot open before power");
    std::swap(steps[0], steps[1]);
    saved.blockers->back().initialEnabled = 1;
    Check(!CanRestoreWorld(saved), "Kino's electric doors require the authored two-sided baseline");
    saved.blockers->back().initialEnabled = 2;
    RoundTrip(saved, "The power-owned doors preserve their ordered world record");

    saved.actors.back().runtime.reset();
    Check(!CanRestoreOrdinaryActors(saved), "An unsupported actor prevents exact continuation");
    saved.actors.back().runtime = actor.runtime;
    saved.wave->ordinarySpawner = false;
    Check(!CanRestoreOrdinaryActors(saved), "An active special wave remains gated");
    saved.wave->ordinarySpawner = true;
    mechanics.kinoPowerSettled = false;
    std::string bytes, error;
    Check(!EncodeCapture(saved, bytes, error), "A roof scene requires settled power");
    mechanics.kinoPowerSettled = true;
    Check(EncodeCapture(saved, bytes, error), "Encode the powered Kino fixture");
    const auto headerEnd = bytes.find('\n') + 1;
    auto payload = bytes.substr(bytes.find('\n', headerEnd) + 1);
    const std::string marker = "provider mechanics_zombie_theater 2";
    const auto offset = payload.find(marker);
    Check(offset != std::string::npos, "Kino roof state has its own provider version");
    payload[offset + marker.size() - 1] = '9';
    bytes = bytes.substr(0, headerEnd) + std::to_string(checkpoint::Crc32(payload.data(), payload.size())) + '\n' + payload;
    Capture decoded;
    Check(DecodeCapture(bytes, decoded, error) && decoded.world && decoded.world->unknownWorldProvider
        && !CanRestoreOrdinaryActors(decoded) && decoded.weapons == saved.weapons,
        "Unknown Kino mechanics preserve weapon preview and gate same-wave continuation");
}

void TestVerrucktPowerDoor()
{
    Check(PowerOpenedDoorTriggers("zombie_cod5_asylum", {WorldAction::Door, "auto180"}) == 1,
        "Verruckt's power-operated door is identified by its authored target");
    Check(PowerOpenedDoorTriggers("zombie_cod5_asylum", {WorldAction::Debris, "auto180"}) == 0,
        "A non-door action cannot be mistaken for a power-operated door");
    Check(PowerOpenedDoorTriggers("zombie_theater", {WorldAction::Door, "theater_to_foyer_door"}) == 2,
        "Kino's foyer door requires both authored electric-door triggers");
    Check(PowerOpenedDoorTriggers("zombie_theater", {WorldAction::Door, "unknown_door"}) == 0,
        "An unknown door is not silently treated as power-operated");
    auto saved = Kino();
    saved.map = "zombie_cod5_asylum";
    saved.wave->powered = 1;
    saved.blockers->push_back({"zombie_door", "auto180", 1, 1, 1, 0});
    auto &steps = *saved.world->progression;
    steps = {{WorldAction::Power, "use_master_switch"}, {WorldAction::Door, "auto180"}};
    Check(CanRestartWave(saved) && CanRestoreWorld(saved), "Verruckt restores the stock power-opened door in a wave restart");
    RoundTrip(saved, "Verruckt's power-opened door keeps its existing checkpoint format");
    std::swap(steps[0], steps[1]);
    Check(!CanRestoreWorld(saved), "Verruckt's electric door must follow its master switch");
    std::swap(steps[0], steps[1]);
    saved.blockers->front().initialTriggers = 2;
    saved.blockers->front().remainingTriggers = 2;
    Check(!CanRestoreWorld(saved), "Verruckt's electric door requires its single authored trigger");
}

void TestCoastPapSearch()
{
    auto saved = Kino();
    saved.map = "zombie_coast";
    saved.wave->powered = 1;
    saved.world->progression->push_back({WorldAction::Power, "use_elec_switch"});
    auto &mechanics = saved.world->mapMechanics.emplace();
    mechanics.coastZiplines.push_back({"coast_path_test", {23, 41, 63}, true});
    RoundTrip(saved, "Older Coast mechanics retain zipline state alone");

    mechanics.coastPapSearchTicks = 822;
    RoundTrip(saved, "Coast search and zipline state round-trip together");
    Check(CanRestoreWorld(saved) && CanRestartWave(saved) && !CanResumeRemainingWave(saved),
        "The Coast lighthouse clock works with world replay and wave restart");
    mechanics.coastZiplines.clear();
    RoundTrip(saved, "The Coast search clock does not require a zipline record");

    std::string bytes, error;
    for (unsigned pond = 0; pond < kCoastPapPonds.size(); ++pond)
    {
        mechanics.coastPapPreviousPond = pond;
        RoundTrip(saved, "A subsequent Coast search preserves its previous pond");
    }
    mechanics.coastPapPreviousPond = static_cast<unsigned>(kCoastPapPonds.size());
    Check(!EncodeCapture(saved, bytes, error), "An unknown previous pond is rejected");
    mechanics.coastPapPreviousPond = 0;
    mechanics.coastPapSearchTicks.reset();
    Check(!EncodeCapture(saved, bytes, error), "A previous Coast pond requires a running search");
    mechanics.coastPapPreviousPond.reset();
    mechanics.coastPapSearchTicks = 0;
    Check(!EncodeCapture(saved, bytes, error), "A spent Coast search clock is rejected");
    mechanics.coastPapSearchTicks = kCoastPapMaxSearchTicks + 1;
    Check(!EncodeCapture(saved, bytes, error), "A Coast search cannot exceed the stock interval");
    mechanics.coastPapSearchTicks = 822;
    saved.wave->powered = 0;
    Check(!EncodeCapture(saved, bytes, error), "The Coast search clock requires power");
    saved.wave->powered = 1;
    saved.map = "zombie_theater";
    Check(!EncodeCapture(saved, bytes, error), "The Coast search clock belongs to Call of the Dead");
    saved.map = "zombie_coast";

    Check(EncodeCapture(saved, bytes, error), "Encode the Coast lighthouse fixture");
    const auto headerEnd = bytes.find('\n') + 1;
    auto payload = bytes.substr(bytes.find('\n', headerEnd) + 1);
    const std::string marker = "provider mechanics_zombie_coast 3";
    const auto offset = payload.find(marker);
    Check(offset != std::string::npos, "The Coast search has its own mechanics version");
    payload[offset + marker.size() - 1] = '9';
    bytes = bytes.substr(0, headerEnd) + std::to_string(checkpoint::Crc32(payload.data(), payload.size())) + '\n' + payload;
    Capture decoded;
    Check(DecodeCapture(bytes, decoded, error) && decoded.world && decoded.world->unknownWorldProvider
        && !CanRestoreWorld(decoded) && !CanRestartWave(decoded) && decoded.weapons == saved.weapons,
        "Unknown Coast mechanics preserve the loadout and gate world replay");

    mechanics.coastWaterFreezeRatio = .19999996f;
    mechanics.coastPapPreviousPond = 1;
    RoundTrip(saved, "Coast water freeze threshold and the previous pond preserve their independent state");
    mechanics.coastPapPreviousPond.reset();
    mechanics.coastPapSearchTicks.reset();
    saved.wave->powered = 0;
    saved.world->progression->clear();
    RoundTrip(saved, "An unpowered Coast wave preserves its current zombie freeze threshold");
    mechanics.coastWaterFreezeRatio = kCoastWaterFreezeMinimum;
    RoundTrip(saved, "A terminal Coast water threshold preserves the completed stock worker");
    mechanics.coastWaterFreezeRatio = .27f;
    Check(!EncodeCapture(saved, bytes, error), "An unsupported Coast water freeze threshold is rejected");
    mechanics.coastWaterFreezeRatio = .04f;
    Check(!EncodeCapture(saved, bytes, error), "A Coast water threshold cannot fall below the stock minimum");
    mechanics.coastWaterFreezeRatio = kCoastWaterFreezeMaximum;
    saved.map = "zombie_theater";
    Check(!EncodeCapture(saved, bytes, error), "The Coast water freeze progression belongs to Call of the Dead");
}

void TestNachtBarrelBurn()
{
    auto saved = Kino();
    saved.map = "zombie_cod5_prototype";
    auto &barrels = saved.world->mapMechanics.emplace().nachtBarrels;
    barrels.push_back(NachtBarrel{{10, 20, 30}, {15, 20, 30}, {0, 90, 0}});
    RoundTrip(saved, "Older Nacht records retain already-destroyed barrels");
    auto &active = barrels.emplace_back(NachtBarrel{{40, 50, 60}, {40, 50, 60}, {0, 180, 0},
        Vector{41, 50, 60}, NachtBarrelBurn{40.125f, kNachtBarrelFusePhases, NachtBarrelAttacker::Player}});
    RoundTrip(saved, "Nacht burning and destroyed barrels share a versioned record");
    Check(CanRestoreWorld(saved), "Nacht barrel fuses admit world replay");
    active.burn->attacker = NachtBarrelAttacker::Barrel;
    active.burn->fusePhase = 1;
    RoundTrip(saved, "Nacht preserves the start of a fuse and self-attributed damage");
    std::string bytes, error;
    active.burn->fusePhase = 0;
    Check(!EncodeCapture(saved, bytes, error), "A Nacht fuse requires a parked phase");
    active.burn->fusePhase = kNachtBarrelFusePhases + 1;
    Check(!EncodeCapture(saved, bytes, error), "A Nacht fuse cannot exceed its stock loop");
    active.burn->fusePhase = 1;
    active.burn->damage = -1;
    Check(!EncodeCapture(saved, bytes, error), "A Nacht barrel's saved burn damage must be positive");
    active.burn->damage = 40;
    active.burn->attacker = static_cast<NachtBarrelAttacker>(3);
    Check(!EncodeCapture(saved, bytes, error), "A Nacht barrel's attacker must have a supported identity");
    active.burn->attacker = NachtBarrelAttacker::None;
    active.origin[0] += 1;
    Check(!EncodeCapture(saved, bytes, error), "A burning Nacht barrel must stay at its authored position");

    active.origin = active.authoredOrigin;
    active.stagger = NachtBarrelStagger{kMaximumNachtBarrelStaggerTicks, 75.0f, NachtBarrelAttacker::Barrel};
    RoundTrip(saved, "Nacht burning and chain-staggered barrels round-trip in mechanics v3");
    Check(EncodeCapture(saved, bytes, error) && bytes.find("provider mechanics_zombie_cod5_prototype 3") != std::string::npos,
        "Nacht barrel staggers upgrade mechanics_zombie_cod5_prototype to v3");
    active.stagger->remainingTicks = kMaximumNachtBarrelStaggerTicks + 1;
    Check(!EncodeCapture(saved, bytes, error), "A Nacht barrel stagger enforces stock randomfloat(1) ceiling");
    active.stagger->remainingTicks = 1;
    active.stagger->pendingDamage = 0;
    Check(!EncodeCapture(saved, bytes, error), "A Nacht barrel stagger requires positive pending damage");
    active.stagger->pendingDamage = 75.0f;
    active.origin[0] += 1;
    Check(!EncodeCapture(saved, bytes, error), "A staggered Nacht barrel must stay at its authored position");
}

void TestSumpfPeter()
{
    auto saved = Kino();
    saved.map = "zombie_cod5_sumpf";
    auto &mechanics = saved.world->mapMechanics.emplace();
    auto &huts = mechanics.sumpfHuts.emplace();
    huts.hutForPerk = huts.markerForPerk = {0, 1, 2, 3};
    huts.openedMask = 2;
    mechanics.sumpfZiplineCooldown = 0;
    mechanics.sumpfZiplineUpper = true;
    RoundTrip(saved, "Earlier Shi No Numa records preserve the upper zipline dock");
    auto &peter = mechanics.sumpfPeter.emplace();
    peter.authoredOrigin = peter.origin = {10253.4f, 802.9f, -355.f};
    peter.pointCount = 2;
    peter.rope[0].position = peter.rope[0].previousStep = peter.rope[0].previousFrame = {10253.f, 802.f, -358.f};
    peter.rope[1].position = peter.rope[1].previousStep = peter.rope[1].previousFrame = {10253.f, 802.f, -324.f};
    peter.ropeAnchors = kPeterBodyAnchor | kPeterWorldAnchor;
    peter.ropeSleeping = true;
    peter.ropeStableFrames = 31;
    RoundTrip(saved, "Peter's hanging pose and both rope anchors coexist with zipline state");
    Check(WaveNeedsWorldReplay(saved) && CanRestoreWorld(saved), "Peter's client state follows the fresh-world restore path");

    mechanics.sumpfZiplineCooldown.reset();
    mechanics.sumpfZiplineUpper = false;
    peter.origin[2] -= 120;
    peter.inPhysics = true;
    peter.health = -50;
    peter.velocity = {0, 0, -10};
    peter.angularVelocity = {.2f, 0, .5f};
    peter.ropeSleeping = false;
    peter.ropeStableFrames = 0;
    peter.ropeAnchors = kPeterWorldAnchor;
    peter.rope[0].previousStep[1] += .25f;
    peter.rope[0].contactFlags = 2;
    RoundTrip(saved, "A detached Peter body and the hanging rope retain independent physics state");

    mechanics.sumpfZiplineCooldown = 320;
    mechanics.sumpfZiplineUpper = false;
    mechanics.sumpfZiplinePaid = true;
    mechanics.sumpfZiplineLever = true;
    SumpfVolFog fog;
    fog.from = {1200.f, 0.001f, 0.002f, 150.f, {0.45f, 0.6f, 0.55f, 1.1f}, {0.82f, 0.84f, 0.82f, 1.f}, {-0.1f, -0.3f, 0.9f}, 0.f, 0.f};
    fog.to = {452.9f, 1.f / 161.557f, 1.f / 426.143f, -675.1f, {0.42f, 0.56f, 0.51f, 1.f}, {0.82f, 0.84f, 0.82f, 1.f}, {-0.1f, -0.3f, 0.9f}, 0.f, 0.f};
    fog.remainingMs = 4200;
    mechanics.sumpfFog = fog;
    RoundTrip(saved, "Shi No Numa paid lower zipline cooldown, inverted lever, and transitioning fog round-trip");

    mechanics.sumpfZiplineCooldown = 0;
    mechanics.sumpfZiplineSwitchMs = 250;
    RoundTrip(saved, "Shi No Numa paid zipline switch recall round-trips");

    mechanics.sumpfZiplineCooldown.reset();
    mechanics.sumpfZiplineUpper = false;
    mechanics.sumpfZiplinePaid = false;
    mechanics.sumpfZiplineLever = true;
    mechanics.sumpfZiplineSwitchMs.reset();
    mechanics.sumpfZiplineRide = SumpfZiplineRide{true, SumpfZipPhase::Moving, 11, 180, 3, true, 1};
    saved.movementType = 1;
    saved.player->motion.reset();
    saved.player->onStaticGround = false;
    saved.player->moverGround.reset();
    saved.player->groundPose.reset();
    Check(CanResumeRemainingWave(saved), "Active Shi No Numa zipline rider admits continuation");
    Check(CanLoadCapture(saved, RestoreMode::RemainingWave) && !CanLoadCapture(saved, RestoreMode::Player)
        && CanLoadCapture(saved, RestoreMode::Loadout), "A linked zipline rider needs map restoration for its pose");
    RoundTrip(saved, "Active Shi No Numa zipline ride with linked rider round-trips");

    std::string badZip, badZipErr;
    mechanics.sumpfZiplineRide->phase = SumpfZipPhase::Disengaging;
    Check(!EncodeCapture(saved, badZip, badZipErr), "Disengaging zipline cannot hold a linked rider");

    std::string bytes, error;
    peter.ropeAnchors = 4;
    Check(!EncodeCapture(saved, bytes, error), "Unsupported Peter rope anchors are rejected");
    peter.ropeAnchors = kPeterWorldAnchor;
    peter.pointCount = kMaximumPeterRopePoints + 1;
    Check(!EncodeCapture(saved, bytes, error), "Peter's rope particle count is bounded");
    peter.pointCount = 2;
    peter.orientation = {};
    Check(!EncodeCapture(saved, bytes, error), "Peter's body requires a unit orientation");
    peter.orientation[3] = 1;
    peter.tethered = true;
    peter.inPhysics = false;
    Check(!EncodeCapture(saved, bytes, error), "A static Peter body cannot own a rigid constraint");
    peter.tethered = false;
    peter.inPhysics = true;
    saved.map = "zombie_theater";
    Check(!EncodeCapture(saved, bytes, error), "Peter's authored objects belong to Shi No Numa");
}

void TestAscensionMonkeySchedule()
{
    auto saved = Kino();
    saved.map = "zombie_cosmodrome";
    auto &state = saved.world->mapMechanics.emplace();
    auto &next = saved.wave->nextSpecialRounds[kAscensionMonkeyScheduleIndex];
    state.ascensionMonkeyPreviousRound = 0;
    RoundTrip(saved, "Ascension preserves an unpowered first-perk gate");
    Check(CanRestartWave(saved), "A pending Ascension perk gate admits an ordinary restart");
    std::string bytes, error;
    next = 7;
    Check(!EncodeCapture(saved, bytes, error), "An unpowered Ascension gate cannot have a scheduled round");
    saved.wave->powered = 1;
    saved.world->progression->push_back({WorldAction::Power, PowerSwitch(saved.map)});
    state.ascensionMonkeyPreviousRound = 3;
    RoundTrip(saved, "Ascension preserves the parked special-round scheduler");
    Check(CanRestartWave(saved) && CanResumeRemainingWave(saved), "A parked monkey tracker admits an ordinary wave");
    state.ascensionMonkeyPreviousRound.reset();
    RoundTrip(saved, "An old Ascension save with only the next round still decodes");
    Check(!CanRestartWave(saved) && CanRestorePlayer(saved), "A scheduler without its previous round gates wave restore");
    state.ascensionMonkeyPreviousRound = 8;
    Check(!EncodeCapture(saved, bytes, error), "The previous monkey round cannot follow the next one");
    state.ascensionMonkeyPreviousRound = 4;
    Check(!EncodeCapture(saved, bytes, error), "An active monkey round is outside the parked provider");
    state.ascensionMonkeyPreviousRound = 3;
    next = 4;
    Check(!EncodeCapture(saved, bytes, error), "A due monkey round cannot resume as an ordinary wave");
    next = 7;
    saved.map = "zombie_theater";
    Check(!EncodeCapture(saved, bytes, error), "Ascension's monkey schedule is rejected on other maps");
}

void TestSoloRevive()
{
    auto saved = Kino();
    auto &player = *saved.player;
    player.quickRevive = QuickRevive{3, 0};
    Check(CanRestorePlayer(saved), "The exhausted machine can restore after the final life is used");
    RoundTrip(saved, "The exhausted machine preserves all three purchases");
    player.quickRevive->lives = 1;
    Check(!CanRestorePlayer(saved), "A remaining solo life requires the Quick Revive perk");
    player.perks.emplace_back("specialty_quickrevive");
    player.perkOrderKnown = true;
    player.perksDrank = 3;
    Check(CanRestorePlayer(saved), "The third purchase can restore with its life still available");
    RoundTrip(saved, "The third purchase retains its unused life");
}

void TestReloadHands()
{
    auto saved = Kino();
    auto &player = *saved.player;
    player.weaponReady = false;
    player.reloadLeft = WeaponReload{ReloadPhase::EmptyMagazine, 870, 240};
    Check(CanRestorePlayer(saved), "A left-only reload is eligible for player restoration");
    RoundTrip(saved, "Preserve a left-hand timer with an idle right hand");
    player.reload = WeaponReload{ReloadPhase::Magazine, 1100, 610};
    RoundTrip(saved, "Preserve the independent right and left reload clocks");

    std::string bytes, error;
    player.weaponReady = true;
    Check(!EncodeCapture(saved, bytes, error), "An active left reload cannot be marked weapon-ready");
    player.weaponReady = false;
    player.reloadLeft->phase = ReloadPhase::SegmentStart;
    Check(!EncodeCapture(saved, bytes, error), "Unsupported left-hand segmented phases are rejected");
    player.reloadLeft.reset();
    player.reload = WeaponReload{ReloadPhase::QuickMagazine, 700, 110};
    player.quickReloadWeapons = {saved.activeWeapon};
    RoundTrip(saved, "Preserve an in-flight quick magazine before insertion");
    player.reload->ammoDelayMs = 0;
    player.quickReloadWeapons.clear();
    RoundTrip(saved, "Preserve a quick reload after the next-magazine bit has flipped");
    player.reload.reset();
    player.weaponReady = true;
    player.quickReloadWeapons = {saved.activeWeapon};
    RoundTrip(saved, "Preserve the next magazine even when the player is idle");
    player.quickReloadWeapons.push_back(saved.activeWeapon);
    Check(!EncodeCapture(saved, bytes, error), "Duplicate quick magazine ownership is rejected");
    player.quickReloadWeapons = {"not_held"};
    Check(!EncodeCapture(saved, bytes, error), "Quick magazine state requires a carried weapon");
}

void TestWindowCoverage()
{
    auto saved = Kino();
    auto &world = *saved.world;
    auto &window = world.windows.emplace_back(Window{"stage_window", {1, 2, 3}, true, {}});
    window.boards.push_back({{12, 23, 34}, {0, 90, 0}, true});
    RoundTrip(saved, "Read legacy window boards without a piece type or a fallen pose");
    window.boards.front().piece = WindowPiece::Bar;
    window.boards.front().fallenPose = WindowPiecePose{{17, 33, 19}, {3, 128, 91}};
    window.boards.push_back({{13, 24, 35}, {0, 90, 0}, false, WindowPiece::Rock});
    window.boards.push_back({{14, 25, 36}, {0, 90, 0}, true, WindowPiece::Vent});
    RoundTrip(saved, "Restore mixed window pieces with a fallen board's original and current poses");
    Check(CanResumeRemainingWave(saved), "Settled mixed window pieces permit exact wave continuation");
    auto brickWall = Kino();
    brickWall.map = "zombie_cod5_asylum";
    auto &wallWin = brickWall.world->windows.emplace_back(Window{"upper_wall_chunk2", {1, 2, 3}, false, {}});
    for (unsigned idx = 0; idx < 15; ++idx)
        wallWin.boards.push_back({{10.0f + idx, 20.0f, 30.0f}, {0, 0, 0}, idx < 3, WindowPiece::Rock});
    RoundTrip(brickWall, "Verruckt 15-chunk brick wall barricades round-trip cleanly");
    Check(CanRestoreWorld(brickWall), "Verruckt 15-chunk brick wall permits world restore");
    world.windowsUnsettled = true;
    RoundTrip(saved, "An unsettled window marker survives alongside other settled windows");
    Check(CanRestoreWorld(saved) && !CanResumeRemainingWave(saved),
        "An unsettled barricade gates exact continuation while allowing world progression replay");
    auto earlyRound = saved;
    earlyRound.world->ordinarySpawns->speedUp.reset();
    RoundTrip(earlyRound, "Unsettled window coverage preserves an early spawner observation without a speed-up worker");
    earlyRound.world->ordinarySpawns.reset();
    earlyRound.world->ordinarySpawnsObserved = false;
    RoundTrip(earlyRound, "Unsettled window coverage preserves the absence of a spawner observation");
    world.windowsUnsettled = false;
    saved.player->weaponReady = false;
    saved.player->reload = WeaponReload{ReloadPhase::Magazine, 1900, 220};
    saved.player->reloadLeft = WeaponReload{ReloadPhase::EmptyMagazine, 950, 0};
    Check(CanResumeRemainingWave(saved), "Both reload clocks can resume alongside a settled mixed window");
    RoundTrip(saved, "Independent reload clocks compose with mixed window and ordinary wave records");

    std::string bytes, error;
    window.boards.front().missing = false;
    Check(!EncodeCapture(saved, bytes, error), "A visible window piece cannot carry a fallen pose");
    window.boards.front().missing = true;
    window.boards.front().piece = static_cast<WindowPiece>(99);
    Check(!EncodeCapture(saved, bytes, error), "Unknown window piece types are rejected");
}

void TestWindowExactWaveAdmission()
{
    auto saved = Kino();
    saved.player->barrierReward = 10;
    auto &world = *saved.world;
    auto &window = world.windows.emplace_back(Window{"stage_window", {1, 2, 3}, false, {}});
    auto &board = window.boards.emplace_back(WindowBoard{{12, 23, 34}, {0, 90, 0}, false});
    const auto checkModes = [&](bool exact, const char *description) {
        const auto live = [&] {
            auto live = saved;
            Actor actor{};
            actor.className = "actor_zombie";
            actor.health = 375;
            actor.runtime = ActorRuntime{world.ordinarySpawns->order.front(), 450, "run", {}, {}, {}};
            live.actors.push_back(std::move(actor));
            return live;
        }();
        Check(CanResumeRemainingWave(saved) == exact && CanRestoreOrdinaryActors(live) == exact
            && CanRestartWave(saved) && CanRestartWave(live) && CanRestoreWorld(saved) && CanRestoreWorld(live), description);
    };
    checkModes(true, "A settled board and paid repair tally admit both exact wave paths");

    world.windowsUnsettled = true;
    checkModes(false, "An unresolved tear gates both exact wave paths without losing restart or world replay");
    world.windowsUnsettled = false;

    window.activeRepairTicks = 12;
    window.activeRepairCost = 10;
    checkModes(false, "An unpaid repair on a settled board gates both exact wave paths");
    RoundTrip(saved, "An unpaid repair record stays readable for wave restart");
    window.activeRepairTicks = 0;
    window.activeRepairCost = 0;

    board.repair = WindowRepair{{{12, 23, 24}, board.angles}, 10, false};
    checkModes(false, "Unfinished board motion alone gates both exact wave paths");
    RoundTrip(saved, "An unfinished repair record stays readable for wave restart");
}

void TestPlayerControlState()
{
    auto saved = Kino();
    auto &player = *saved.player;
    player.aim = WeaponAim{1, 74, false, 550, .36f, true, 3, 12, true};
    player.sprintRecovery = SprintRecovery{2300, -200, 3500, 0, 250, true, true};
    player.barrierReward = 60;
    player.motion = PlayerMotion{std::nullopt, kJumpInputLockoutMs, 0, false, false, 83.5f, 42};
    Check(CanResumeRemainingWave(saved), "Aiming, sprint recovery, and the repair tally compose with an ordinary wave");
    RoundTrip(saved, "Round-trip the scope exit, breath, zoom, sprint clocks, grounded bob, and repair tally");
    player.weaponReady = false;
    player.reload = WeaponReload{ReloadPhase::Magazine, 600, 128};
    player.aim = WeaponAim{.44f, 0, false, 0, 1, false, 1, 41, false};
    RoundTrip(saved, "A weapon can resume a magazine clock while leaving aim");

    std::string bytes, error;
    player.aim->exitDelayMs = 50;
    Check(!EncodeCapture(saved, bytes, error), "An ADS exit hold requires fully raised sights");
    player.aim->exitDelayMs = 0;
    player.aim->holdingBreath = true;
    Check(!EncodeCapture(saved, bytes, error), "Active breath holding requires a fully raised scope");
    player.aim->holdingBreath = false;
    player.reloadLeft = WeaponReload{ReloadPhase::Magazine, 500, 70};
    Check(!EncodeCapture(saved, bytes, error), "An active left-hand reload cannot own ADS");
    player.aim->fraction = 0;
    RoundTrip(saved, "Passive scope history can coexist with dual-wield clocks");

    player.sprintRecovery->endAgeMs = 2400;
    Check(!EncodeCapture(saved, bytes, error), "Sprint recovery cannot end before it started");
    player.sprintRecovery->endAgeMs = -801;
    Check(!EncodeCapture(saved, bytes, error), "Sprint recovery rejects a future end beyond the native delay");
    player.sprintRecovery.reset();
    player.sprintUnsettled = true;
    Check(CanRestorePlayer(saved) && !CanResumeRemainingWave(saved), "An active or unsupported sprint keeps player restore available");
    player.aim.reset();
    player.aimUnsettled = true;
    RoundTrip(saved, "Unsettled aiming and sprinting survive as explicit continuation markers");
    player.barrierReward = -10;
    Check(!EncodeCapture(saved, bytes, error), "A negative repair tally cannot alter the next payout");
    player.barrierReward = 60;
    Check(EncodeCapture(saved, bytes, error), "Encode the combined player controls");
    const auto headerEnd = bytes.find('\n') + 1;
    auto payload = bytes.substr(bytes.find('\n', headerEnd) + 1);
    const std::string marker = "provider player_runtime 6";
    const auto offset = payload.find(marker);
    Check(offset != std::string::npos, "Player controls have their own provider version");
    payload.replace(offset + marker.size() - 1, 1, "99");
    bytes = bytes.substr(0, headerEnd) + std::to_string(checkpoint::Crc32(payload.data(), payload.size())) + '\n' + payload;
    Capture decoded;
    Check(DecodeCapture(bytes, decoded, error) && decoded.unknownPlayerProvider && !CanRestorePlayer(decoded)
        && decoded.weapons == saved.weapons, "Unknown player controls keep the weapon preview readable");
}

void TestBackingPanels()
{
    auto saved = Kino();
    saved.map = "zombie_pentagon";
    auto &window = saved.world->windows.emplace_back(Window{"lab_window", {1, 2, 3}, false, {}});
    window.boards.push_back({{1, 2, 3}, {}, false, WindowPiece::GlassRepairBoard, {}, WindowPanel::Intact});
    window.boards.push_back({{1, 2, 4}, {}, true, WindowPiece::GlassRepairBoard,
        WindowPiecePose{{3, 2, 1}, {90, 0, 0}}, WindowPanel::Removed});
    window.boards.push_back({{1, 2, 5}, {}, false, WindowPiece::MetalRepairBoard, {}, WindowPanel::RemovedWithUnbrokenFlag});
    window.boards.push_back({{1, 2, 6}, {}, false, WindowPiece::Wood});
    RoundTrip(saved, "Five restores intact, torn, and repaired backing panels alongside wooden boards");
    Check(CanResumeRemainingWave(saved), "Settled glass and metal panels can accompany ordinary wave continuation");
    saved.world->ordinarySpawns->speedUp.reset();
    saved.world->windowsUnsettled = true;
    RoundTrip(saved, "Panel version retains early spawner coverage and the unsettled-window marker");
    std::string bytes, error;
    Check(EncodeCapture(saved, bytes, error), "Encode the combined window provider");
    const auto headerEnd = bytes.find('\n') + 1;
    auto payload = bytes.substr(bytes.find('\n', headerEnd) + 1);
    const std::string marker = "provider world_runtime 6 ";
    const auto offset = payload.find(marker);
    Check(offset != std::string::npos, "Compound panels select window provider version six");
    payload.replace(offset, marker.size(), "provider world_runtime 99 ");
    bytes = bytes.substr(0, headerEnd) + std::to_string(checkpoint::Crc32(payload.data(), payload.size())) + '\n' + payload;
    Capture decoded;
    Check(DecodeCapture(bytes, decoded, error) && decoded.unknownWorldProvider && !CanRestoreWorld(decoded)
        && !CanRestartWave(decoded) && decoded.weapons == saved.weapons,
        "A future window provider cannot be used to restart a wave");
    window.boards[0].missing = true;
    Check(!EncodeCapture(saved, bytes, error), "An intact backing panel cannot have a torn replacement board");
    window.boards[0].missing = false;
    window.boards[0].panel.reset();
    Check(!EncodeCapture(saved, bytes, error), "Compound boards require an explicit backing panel state");
    window.boards[0].panel = WindowPanel::Intact;
    window.boards.back().panel = WindowPanel::Removed;
    Check(!EncodeCapture(saved, bytes, error), "Wooden boards cannot carry a glass or metal backing record");
    window.boards.back().panel.reset();
    saved.map = "zombie_theater";
    Check(!EncodeCapture(saved, bytes, error), "Five backing panel records cannot be used on Kino");
}

void TestWallBuySlide()
{
    auto saved = Kino();
    auto &buy = saved.world->revealedWallBuys.emplace_back(WallBuy{"rifle_outline", "m14_zm",
        {10, 20, 30}, {10, 23, 30}, {0, 90, 0}, WallBuySlide{{12, 23, 30}, 250}});
    RoundTrip(saved, "Wall-buy motion preserves the authored model pose and its remaining slide");
    Check(CanResumeRemainingWave(saved), "A visible stock wall-buy slide can accompany exact wave restore");
    saved.world->wallBuysUnsettled = true;
    RoundTrip(saved, "Unknown wall-buy transitions retain incomplete coverage without losing the loadout");
    Check(!CanResumeRemainingWave(saved) && CanRestorePlayer(saved), "Unobserved wall-buy transitions gate exact continuation");
    std::string bytes, error;
    buy.slide->remainingMs = 1001;
    Check(!EncodeCapture(saved, bytes, error), "A wall-buy slide cannot exceed the stock motion window");
    buy.slide->remainingMs = 250;
    buy.slide->origin[0] += 40;
    Check(!EncodeCapture(saved, bytes, error), "A wall-buy slide cannot move outside the stock reveal distance");
    buy.slide->origin = buy.modelOrigin;
    buy.slide->origin[2] += 1;
    Check(!EncodeCapture(saved, bytes, error), "A stock wall-buy slide stays level with its chalk outline");
}

void TestBatch3WindowsAndWallBuys()
{
    auto saved = Kino();
    saved.map = "zombie_pentagon";
    auto &fiveWindow = saved.world->windows.emplace_back(Window{"lab_window", {1, 2, 3}, false, {}, 12, 10});
    fiveWindow.boards.push_back({{1, 2, 3}, {}, false, WindowPiece::RepairBoard, {}, WindowPanel::RemovedWithUnbrokenFlag});
    fiveWindow.boards.push_back({{1, 2, 4}, {}, false, WindowPiece::RepairBoard, {}, WindowPanel::Removed, false,
        WindowRepair{WindowPiecePose{{1, 2, -6}, {0, 5, 0}}, 8, false}});
    fiveWindow.boards.push_back({{1, 2, 5}, {}, false, WindowPiece::MetalRepairBoard, {}, WindowPanel::Removed, false,
        WindowRepair{WindowPiecePose{{1, 2, -8}, {0, 0, 0}}, 15, true}});
    RoundTrip(saved, "Five untyped repair boards, mid-repair windows, and repair rewards round-trip");

    saved = Kino();
    saved.map = "zombie_moon";
    auto &moonWindow = saved.world->windows.emplace_back(Window{"moon_bar_window", {10, 20, 30}, false, {}, 0, 0});
    moonWindow.boards.push_back({{10, 20, 30}, {0, 90, 0}, true, WindowPiece::Bar, {}, std::nullopt, true});
    moonWindow.boards.push_back({{10, 22, 30}, {}, false, WindowPiece::Vent});
    auto &wallBuys = saved.world->revealedWallBuys;
    wallBuys.push_back(WallBuy{"ak74u_chalk", "ak74u_zm",
        {1, 2, 3}, {4, 5, 6}, {0, 90, 180}, {}, WallBuyKind::Weapon, false, true,
        WallBuyRoll{{0, 90, 45}, 250}});
    wallBuys.push_back(WallBuy{"mp5k_chalk", "mp5k_zm",
        {10, 20, 30}, {11, 22, 33}, {0, 0, 180}, {}, WallBuyKind::Weapon, true, true});
    wallBuys.push_back(WallBuy{"bowie_model", "bowie_knife_zm",
        {20, 30, 40}, {21, 31, 41}, {0, 180, 0}, {}, WallBuyKind::Bowie, true, false});
    wallBuys.push_back(WallBuy{"claymore_model", "claymore_zm",
        {30, 40, 50}, {31, 41, 51}, {0, 270, 0}, {}, WallBuyKind::Claymore, true, false});
    auto &unboughtHack = wallBuys[0];
    auto &boughtHack = wallBuys[1];
    auto &bowie = wallBuys[2];
    auto &claymore = wallBuys[3];
    RoundTrip(saved, "Bent bars, Moon hacked wall-buys, Bowie, and Claymore states round-trip");

    std::string bytes, error;
    Check(EncodeCapture(saved, bytes, error), "Encode Batch 3 v11 world_runtime");
    Check(bytes.find("provider world_runtime 11 ") != std::string::npos, "Batch 3 features select world_runtime 11");

    unboughtHack.hacked = false;
    Check(!EncodeCapture(saved, bytes, error), "An unrevealed wall-buy cannot exist without being hacked");
    unboughtHack.hacked = true;
    unboughtHack.hackRoll->remainingMs = kMaximumWallHackRollMs + 1;
    Check(!EncodeCapture(saved, bytes, error), "Moon hack roll duration cannot exceed 500ms");
    unboughtHack.hackRoll.reset();
    bowie.hacked = true;
    Check(!EncodeCapture(saved, bytes, error), "Bowie triggers cannot carry Moon wall-buy hack state");
    bowie.hacked = false;
    boughtHack.kind = WallBuyKind::Sickle;
    boughtHack.revealed = false;
    Check(!EncodeCapture(saved, bytes, error), "Non-Moon or non-Weapon triggers require revealed state");
    boughtHack.kind = WallBuyKind::Weapon;
    boughtHack.revealed = true;
    claymore.slide = WallBuySlide{{31, 41, 51}, 100};
    Check(!EncodeCapture(saved, bytes, error), "Only standard weapon wall-buys can carry slide motion");
    claymore.slide.reset();

    moonWindow.activeRepairTicks = 12;
    Check(!EncodeCapture(saved, bytes, error), "Active window repair ticks require a matching reward cost");
    moonWindow.activeRepairCost = 10;
    moonWindow.boards[1].bent = true;
    Check(!EncodeCapture(saved, bytes, error), "Only bar pieces can record a bent bar prop");
    moonWindow.boards[1].bent = false;
    moonWindow.boards[0].missing = false;
    Check(!EncodeCapture(saved, bytes, error), "Bent bar props require a missing bar piece");
    moonWindow.boards[0].missing = true;
    moonWindow.boards[1].repair = WindowRepair{WindowPiecePose{{10, 22, 20}, {}}, kMaximumWindowRepairTicks + 1, false};
    Check(!EncodeCapture(saved, bytes, error), "Mid-repair board duration must stay within the stock cap");
}

void TestWeaponCycles()
{
    auto saved = Kino();
    auto &player = *saved.player;
    player.weaponReady = false;
    saved.weapons.front().needsRechamber = true;
    player.bolt = BoltAction{530, 190, 1, false, true};
    player.aim = WeaponAim{.91f, 0, true, 0, 1, false, 2, 41, false};
    player.recoilLockMs = 125;
    Check(CanResumeRemainingWave(saved), "A pre-bolt action can continue an ordinary wave");
    RoundTrip(saved, "Preserve the pending bolt event, aimed animation, shot count, and recoil clock");
    player.bolt = BoltAction{251, 0, 1, true, true};
    RoundTrip(saved, "A post-bolt action stays past its bolt event");

    std::string bytes, error;
    player.bolt->boltDelayMs = 1;
    Check(!EncodeCapture(saved, bytes, error), "A bolt event cannot run twice");
    player.bolt->boltDelayMs = 0;
    saved.weapons.front().needsRechamber = false;
    Check(!EncodeCapture(saved, bytes, error), "A bolt action requires the held weapon's chamber flag");
    saved.weapons.front().needsRechamber = true;
    player.bolt->shotCount = 8;
    Check(!EncodeCapture(saved, bytes, error), "Bolt shot count fits the native player state");
    player.bolt.reset();
    player.aim.reset();
    saved.weapons.front().needsRechamber = false;
    saved.velocity = {211.5f, -34.25f, 0.0f};
    player.motion = PlayerMotion{std::nullopt, kJumpInputLockoutMs, 0, false, false, 73, 52};
    player.sprintAction = SprintAction{SprintPhase::Entry, 131, false,
        ActiveSprint{42, 5124, 3500, 0, 750, false}};
    Check(CanResumeRemainingWave(saved), "Grounded sprint entry can continue an ordinary wave");
    RoundTrip(saved, "Preserve sprint entry, previous sprint time, velocity, and recoil");
    player.sprintAction->phase = SprintPhase::Loop;
    player.sprintAction->remainingMs = 0;
    player.sprintAction->active->previousEndAgeMs.reset();
    RoundTrip(saved, "A first sprint loop carries an active budget and no prior end time");
    player.sprintAction->remainingMs = 9;
    Check(!EncodeCapture(saved, bytes, error), "The stock sprint loop has no weapon transition timer");
    player.sprintAction->remainingMs = 0;
    player.sprintAction->active->previousEndAgeMs = 12;
    Check(!EncodeCapture(saved, bytes, error), "An earlier sprint must end before the active one starts");
    player.sprintAction = SprintAction{SprintPhase::Exit, 138, true, {}};
    player.sprintRecovery = SprintRecovery{818, 49, 3000, 0, 350, false, true};
    RoundTrip(saved, "Sprint exit preserves its empty-weapon animation and recovery state");
    const auto savedMotion = player.motion;
    player.motion.reset();
    player.onStaticGround = false;
    Check(!EncodeCapture(saved, bytes, error), "An airborne sprint without player motion does not enter the grounded provider");
    player.motion = savedMotion;
    player.onStaticGround = true;
    player.sprintAction.reset();
    player.weaponReady = true;
    RoundTrip(saved, "A ready weapon can retain its outstanding recoil lock");
    player.recoilLockMs = kMaximumWeaponRecoilMs + 1;
    Check(!EncodeCapture(saved, bytes, error), "Recoil lock fits the native player state");
}

void TestWeaponRecovery()
{
    using enum WeaponRecoveryPhase;
    const auto savedPhases = std::array{
        WeaponRecovery{AfterShot, 132, 1, true},
        WeaponRecovery{BurstCooldown, 182, 3},
        WeaponRecovery{Raise, 45}, WeaponRecovery{FirstRaise, 316},
        WeaponRecovery{QuickRaise, 97}, WeaponRecovery{EmptyRaise, 110},
    };
    auto saved = Kino();
    auto &player = *saved.player;
    player.weaponReady = false;
    player.previouslyRaisedWeapons = {saved.activeWeapon};
    for (const auto &phase : savedPhases)
    {
        saved.weapons.front().clip = phase.phase == EmptyRaise ? 0 : 8;
        player.weaponRecovery = phase;
        Check(CanResumeRemainingWave(saved), "A bounded weapon recovery admits same-wave continuation");
        RoundTrip(saved, "Preserve the weapon recovery phase, count, clock, and raise history");
    }
    std::string bytes, error;
    player.previouslyRaisedWeapons.clear();
    Check(!EncodeCapture(saved, bytes, error), "An in-progress raise requires the held weapon's history");
    player.previouslyRaisedWeapons = {saved.activeWeapon, saved.activeWeapon};
    Check(!EncodeCapture(saved, bytes, error), "Duplicate held-weapon history is rejected");
    player.previouslyRaisedWeapons = {"not_owned_zm"};
    Check(!EncodeCapture(saved, bytes, error), "Raise history names must belong to the captured loadout");
    player.previouslyRaisedWeapons = {saved.activeWeapon};
    player.weaponRecovery = WeaponRecovery{BurstCooldown, 69, 1};
    Check(!EncodeCapture(saved, bytes, error), "An unfinished burst is not an idle cooldown");
    player.weaponRecovery = WeaponRecovery{AfterShot, 156, 1, true};
    player.aim = WeaponAim{.91f, 0, true, 0, 1, false, 0, 0, false};
    player.recoilLockMs = 159;
    RoundTrip(saved, "Completed firing recovery composes with ADS and recoil");
    player.reload = WeaponReload{ReloadPhase::Magazine, 410, 100};
    Check(!EncodeCapture(saved, bytes, error), "A shot and a reload cannot own the same weapon clock");
    player.reload.reset();
    player.weaponReady = true;
    Check(!EncodeCapture(saved, bytes, error), "An active cooldown cannot masquerade as a ready weapon");
    player.weaponRecovery.reset();
    RoundTrip(saved, "A settled weapon retains its history for future switches");

    player.weaponReady = false;
    player.previouslyRaisedWeapons.clear();
    player.weaponRecovery = WeaponRecovery{MeleeWindup, 340, 0, false, 130};
    RoundTrip(saved, "Melee wind-up preserves the pending hit exactly once");
    player.weaponRecovery->actionDelayMs = 341;
    Check(!EncodeCapture(saved, bytes, error), "A melee hit cannot be due after its animation");
    player.weaponRecovery->actionDelayMs = 0;
    Check(!EncodeCapture(saved, bytes, error), "Melee wind-up requires a future hit event");
    player.weaponRecovery = WeaponRecovery{MeleeRecovery, 210};
    RoundTrip(saved, "Post-hit melee recovery carries no outstanding hit");
    player.weaponRecovery->actionDelayMs = 1;
    Check(!EncodeCapture(saved, bytes, error), "Completed melee cannot replay its damage event");
    player.weaponRecovery = WeaponRecovery{MeleeReturn, 120};
    RoundTrip(saved, "Melee return restores the held gun raise without a second hit");

    player.weaponRecovery = WeaponRecovery{BurstBetweenShots, 48, 2, true};
    RoundTrip(saved, "A burst between shots retains its committed shot count and ADS animation");
    player.weaponRecovery->shotCount = 0;
    Check(!EncodeCapture(saved, bytes, error), "A burst continuation requires a shot already committed");
    player.weaponRecovery->shotCount = 4;
    Check(!EncodeCapture(saved, bytes, error), "A finished burst uses the recovery or cooldown phase");
    player.weaponRecovery = WeaponRecovery{AlternateRaise, 130};
    saved.weapons.push_back(Weapon{"m16_gl_upgraded_zm"});
    player.previouslyRaisedWeapons = {saved.activeWeapon};
    player.alternatePrimary = "m16_gl_upgraded_zm";
    RoundTrip(saved, "An alternate raise carries its exact held return weapon");
    player.alternatePrimary = saved.activeWeapon;
    Check(!EncodeCapture(saved, bytes, error), "An alternate mode cannot use itself as its return weapon");
    player.alternatePrimary = "missing_zm";
    Check(!EncodeCapture(saved, bytes, error), "An alternate return weapon must belong to the loadout");
    player.alternatePrimary.clear();
    RoundTrip(saved, "The primary weapon can finish raising after leaving alternate mode");
    player.weaponRecovery.reset();
    player.weaponReady = true;
    player.alternatePrimary = "m16_gl_upgraded_zm";
    RoundTrip(saved, "A settled alternate mode retains the primary weapon selection");

    player.alternatePrimary.clear();
    player.weaponReady = false;
    player.weaponRecovery = WeaponRecovery{FireWindup, 74, 0, false, 38};
    RoundTrip(saved, "A pending shot preserves its original fire deadline and unspent ammo");
    player.weaponRecovery->shotCount = 1;
    Check(!EncodeCapture(saved, bytes, error), "Pending fire cannot already own a committed shot");
    player.weaponRecovery->shotCount = 0;
    player.weaponRecovery->actionDelayMs = 0;
    Check(!EncodeCapture(saved, bytes, error), "A shot wind-up requires a pending event");

    for (const auto phase : {Lower, EmptyLower, QuickLower, QuickEmptyLower, AlternateLower})
    {
        player.weaponRecovery = WeaponRecovery{phase, 75, 0, false, 0, saved.weapons.back().name};
        Check(CanResumeRemainingWave(saved), "A bounded switch can continue the saved wave");
        RoundTrip(saved, "Preserve the stock lowering phase and held destination");
    }
    player.weaponRecovery->switchWeapon.clear();
    Check(!EncodeCapture(saved, bytes, error), "A lowered weapon needs a destination");
    player.weaponRecovery->switchWeapon = saved.activeWeapon;
    Check(!EncodeCapture(saved, bytes, error), "A lowering weapon cannot switch to itself");
    player.weaponRecovery->switchWeapon = "not_owned_zm";
    Check(!EncodeCapture(saved, bytes, error), "A lowering weapon cannot switch to an unowned gun");
    player.weaponRecovery->switchWeapon = saved.weapons.back().name;
    saved.map = "zombie_moon";
    saved.world.reset();
    player.moonEnvironment = MoonPlayerEnvironment{};
    RoundTrip(saved, "The optional Moon environment composes with the weapon switch target");
}

void TestDualWieldFire()
{
    auto saved = Kino();
    auto &player = *saved.player;
    player.weaponReady = false;
    player.dualFireRight = HandFireClock{75, 0, 1};
    player.dualFireLeft = HandFireClock{180, 30, 0};
    Check(CanLoadCapture(saved, RestoreMode::RemainingWave), "Independent hand fire clocks admit same-wave continuation");
    RoundTrip(saved, "Dual-wield fire preserves a spent shot and a pending shot");
    player.dualFireLeft.reset();
    player.reloadLeft = WeaponReload{ReloadPhase::Magazine, 200, 100};
    RoundTrip(saved, "A firing hand can resume while the other hand reloads");

    std::string bytes, error;
    auto bad = saved;
    bad.player->reload = WeaponReload{ReloadPhase::Magazine, 150, 50};
    Check(!EncodeCapture(bad, bytes, error), "A single hand cannot own both a fire and a reload clock");
    bad = saved;
    bad.player->dualFireRight->fireDelayMs = 30;
    Check(!EncodeCapture(bad, bytes, error), "A hand cannot replay a pending shot already committed");
    bad = saved;
    bad.player->dualFireRight->remainingMs = 0;
    Check(!EncodeCapture(bad, bytes, error), "An expired hand fire clock cannot be resumed");
    bad = saved;
    bad.player->aim = WeaponAim{.5f};
    Check(!EncodeCapture(bad, bytes, error), "Dual-wield firing cannot carry an ADS phase");
}

std::string FramedCapture(unsigned version, const std::string &payload)
{
    return "ZMSAVER-NX-CAPTURE " + std::to_string(version) + '\n'
        + std::to_string(checkpoint::Crc32(payload.data(), payload.size())) + '\n' + payload;
}

void TestArchivedFormats()
{
    for (unsigned version = 1; version <= 15; ++version)
    {
        std::string payload =
            "map zombie_theater\nidentity 1 2\ngeneration 9\ntimestamp 3\nround 4\n"
            "server_time 512\nremaining_spawns 5\npoints 1500\norigin 0 0 0\nangles 0 0 0\nvelocity 0 0 0\n"
            "player 100 100 0\nactive_weapon \"m1911_zm\"\nweapons 1\nweapon m1911_zm 4 25 0 0";
        if (version >= 4)
            payload += " 1 2 3 4 5 1";
        payload += "\nactors 0\n";
        if (version >= 3)
            payload += "blockers -\n";
        if (version >= 4)
            payload += "player_runtime 0\nwave_runtime 0\n";
        if (version >= 5)
            payload += "world_runtime 0\n";
        Capture decoded;
        std::string error;
        if (!DecodeCapture(FramedCapture(version, payload), decoded, error))
            throw std::runtime_error("Archived capture v" + std::to_string(version) + ": " + error);
        const auto description = "Archive v" + std::to_string(version) + " preserves the original weapon record";
        Check(decoded.generation == 9 && decoded.activeWeapon == "m1911_zm" && decoded.weapons.size() == 1
            && decoded.weapons.front().clip == 4 && decoded.weapons.front().reserve == 25
            && decoded.weapons.front().model == (version >= 4 ? 1u : 0u)
            && decoded.weapons.front().needsRechamber == (version >= 4), description.c_str());
    }
    std::string bytes, error;
    Check(EncodeCapture(Kino(), bytes, error) && bytes.starts_with("ZMSAVER-NX-CAPTURE 16\n"),
        "New saves keep the v16 archive envelope");
    bytes.back() ^= 1;
    Capture decoded;
    Check(!DecodeCapture(bytes, decoded, error) && error == "capture checksum mismatch",
        "Damaged payloads fail the archive checksum before parsing");
}

void TestSlotPublication(const std::filesystem::path &root)
{
    const auto saved = Kino();
    const auto bank = [&](unsigned slot, unsigned generationBank) {
        return root / saved.map / ("slot-" + std::to_string(slot) + "." + std::to_string(generationBank) + ".zmsnapshot");
    };
    std::array<unsigned, 2> slots{};
    std::array<std::string, 2> errors;
    std::array<bool, 2> wrote{};
    {
        std::latch start(3);
        const auto write = [&](unsigned i) {
            start.arrive_and_wait();
            wrote[i] = WriteNextSlot(root, saved, slots[i], errors[i]);
        };
        const std::jthread first(write, 0);
        const std::jthread second(write, 1);
        start.arrive_and_wait();
    }
    Check(wrote[0] && wrote[1] && slots[0] + slots[1] == 3 && slots[0] != slots[1],
        "Competing first-free publications save to distinct slots");
    const auto original = ReadSlot(root, saved.map, 1);
    Check(original.capture && original.revision.generation == 1, "First publication starts at generation one");
    {
        std::latch start(3);
        const auto write = [&](unsigned i) {
            auto changed = saved;
            changed.points = 1600 + i;
            start.arrive_and_wait();
            wrote[i] = WriteSlot(root, 1, changed, true, errors[i], original.revision);
        };
        const std::jthread first(write, 0);
        const std::jthread second(write, 1);
        start.arrive_and_wait();
    }
    Check(wrote[0] != wrote[1] && errors[wrote[0] ? 1 : 0] == "loaded slot revision changed",
        "A concurrent stale autosave cannot replace the winning revision");
    const auto newest = ReadSlot(root, saved.map, 1);
    Check(newest.capture && newest.revision.generation == 2
        && ReadSlot(root, saved.map, 1, true).revision == original.revision,
        "The published winner retains a readable prior generation");

    auto pending = bank(1, 1);
    pending += ".pending";
    std::filesystem::rename(bank(1, 1), pending);
    Check(ReadSlot(root, saved.map, 1).revision == original.revision,
        "An interrupted publication leaves its pending generation invisible");
    std::string error;
    SlotRevision retried;
    Check(WriteSlot(root, 1, saved, true, error, original.revision, &retried)
        && retried.generation == 2 && !std::filesystem::exists(pending),
        "A retry replaces the stale pending file and publishes once");
    const auto corrupt = [](const std::filesystem::path &path) {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << "damaged";
        output.close();
        if (!output)
            throw std::runtime_error("could not corrupt the slot fixture");
    };
    corrupt(bank(1, 1));
    const auto recovered = ReadSlot(root, saved.map, 1);
    Check(recovered.recovered && recovered.revision == original.revision,
        "A damaged newest bank falls back to the prior valid bank");
    corrupt(bank(1, 0));
    Check(ReadSlot(root, saved.map, 1).state == SlotState::Unreadable && !WriteSlot(root, 1, saved, true, error),
        "Two damaged banks remain protected against overwrite");

    unsigned next = 0;
    for (unsigned wanted = 3; wanted <= kSlots; ++wanted)
        if (!WriteNextSlot(root, saved, next, error) || next != wanted)
            throw std::runtime_error("First-free allocation skipped the wrong slot");
    Check(next == kSlots, "First-free allocation skips the unreadable occupied slot and fills all ten");
    Check(!WriteNextSlot(root, saved, next, error) && error == "all ten slots are occupied",
        "A full map preserves its slots and rejects further allocations");
}

void TestActorMotion()
{
    auto saved = Kino();
    Actor actor{};
    actor.className = "actor_zombie";
    actor.health = 375;
    actor.runtime = ActorRuntime{saved.world->ordinarySpawns->order.front(), 450, "run", {}, {}, {}};
    saved.actors.assign(2, actor);
    auto &motion = saved.actors.front().runtime->motion.emplace();
    motion.velocity = {59.25f, -28.125f, 4.25f};
    motion.yawVelocity = -125.35f;
    motion.footstepMs = 449;
    motion.historyCursor = 9;
    motion.history[2] = {-0.6241f, 0.751f};
    motion.targetsPlayer = true;
    motion.enemyNotifyMs = 0;
    motion.pursuit = ActorPursuit{1, -25};
    RoundTrip(saved, "Actor motion preserves mixed rosters, direction history and a due enemy notification");
    motion.enemyNotifyMs = 925;
    motion.pursuit = ActorPursuit{2, 1675};
    RoundTrip(saved, "Actor motion preserves the enemy notification and stock pursuit deadlines");
    motion.follow = ActorFollow{{180, -44, 16}, 80.0f, 1};
    RoundTrip(saved, "A grounded actor preserves its last player goal and independent follow poll");
    const auto follow = *motion.follow;
    std::string followBytes, followError;
    motion.follow->pollTicks = kActorPursuitPollTicks + 1;
    Check(!EncodeCapture(saved, followBytes, followError), "A follow goal requires a stock poll interval");
    motion.follow = follow;
    motion.follow->goalHeight = 79.0f;
    Check(!EncodeCapture(saved, followBytes, followError), "A follow goal cannot use height outside the native clamp");
    motion.follow = follow;
    motion.pursuit.reset();
    Check(!EncodeCapture(saved, followBytes, followError), "A follow poll requires its enclosing pursuit worker");
    motion.follow.reset();
    motion.enemyNotifyMs.reset();
    motion.pursuit.reset();
    motion.targetsPlayer = false;
    RoundTrip(saved, "Actor motion preserves a zombie with no selected target");

    const auto valid = motion;
    std::string bytes, error;
    motion.enemyNotifyMs = 1;
    Check(!EncodeCapture(saved, bytes, error), "An untargeted zombie cannot own an enemy notification");
    motion = valid;
    motion.historyCursor = kActorMoveHistorySize;
    Check(!EncodeCapture(saved, bytes, error), "An out-of-range move history cursor is rejected");
    motion = valid;
    motion.footstepMs = kActorFootstepIntervalMs;
    Check(!EncodeCapture(saved, bytes, error), "An out-of-range footstep phase is rejected");
    motion = valid;
    motion.history[0][1] = std::numeric_limits<float>::infinity();
    Check(!EncodeCapture(saved, bytes, error), "Non-finite move history is rejected");
    motion = valid;
    motion.pursuit = ActorPursuit{kActorPursuitPollTicks + 1, 400};
    Check(!EncodeCapture(saved, bytes, error), "An out-of-range pursuit wait is rejected");
    motion.pursuit = ActorPursuit{1, 3100};
    Check(!EncodeCapture(saved, bytes, error), "A pursuit deadline beyond the stock interval is rejected");
    motion = valid;
    auto fullRoster = saved;
    fullRoster.actors.assign(kMaximumActors, saved.actors.front());
    RoundTrip(fullRoster, "Motion records for a full roster fit in the actor provider");
    auto &anim = fullRoster.actors.front().runtime->animation.emplace(
        ActorAnimation{"zombie", "run2", "run", {}, 0, .625f});
    RoundTrip(fullRoster, "A looping gait keeps its phase while older actor records remain readable");
    anim.gaitPhase = 1.0f;
    Check(!EncodeCapture(fullRoster, bytes, error), "A looping gait phase cannot reach the wrap boundary");
    anim.gaitPhase = std::numeric_limits<float>::quiet_NaN();
    Check(!EncodeCapture(fullRoster, bytes, error), "A non-finite gait phase is rejected");
    Check(EncodeCapture(saved, bytes, error), "Encode the versioned actor motion fixture");
    const auto headerEnd = bytes.find('\n') + 1;
    auto payload = bytes.substr(bytes.find('\n', headerEnd) + 1);
    const std::string marker = "provider match_actors 4";
    const auto offset = payload.find(marker);
    Check(offset != std::string::npos, "Motion records use actor provider version four");
    payload.replace(offset + marker.size() - 1, 1, "99");
    bytes = bytes.substr(0, headerEnd) + std::to_string(checkpoint::Crc32(payload.data(), payload.size())) + '\n' + payload;
    Capture decoded;
    Check(DecodeCapture(bytes, decoded, error) && decoded.unknownActorProvider
        && !CanRestoreOrdinaryActors(decoded) && decoded.weapons == saved.weapons,
        "Unknown actor providers preserve weapon preview and gate same-wave continuation");
}

void TestActorRouteAndFacing()
{
    auto saved = Kino();
    Actor actor{};
    actor.className = "actor_zombie";
    actor.health = 400;
    actor.runtime = ActorRuntime{saved.world->ordinarySpawns->order.front(), 450, "run"};
    auto &motion = actor.runtime->motion.emplace();
    motion.pursuit = ActorPursuit{2, 1150};
    motion.follow = ActorFollow{{400, 80, 16}, 80.0f, 1};
    motion.facing = ActorFacing{{9, 105}, 102, 3, 2, {4, 12, 18}, {40, 44, 45}};
    auto &route = motion.path.emplace();
    route.goal = motion.follow->goal;
    route.points = {{-1, route.goal}, {14, {360, 80, 16}}, {9, {300, 50, 16}}};
    route.activePoints = 3;
    route.lookaheadNode = 1;
    route.lookaheadDirection = {.6f, .8f, .1f};
    route.forwardDirection = {.6f, .8f};
    route.currentPoint = {320, 60, 16};
    route.currentLength = 40.0f;
    route.lookaheadAmount = 4096.0f;
    route.distanceToNextNode = 20.0f;
    route.ageMs = 75;
    route.retryMs = 150;
    saved.actors.push_back(actor);
    RoundTrip(saved, "Actor navigation and independent facing survive the version-six round trip");
    auto &stored = *saved.actors.front().runtime->motion;
    std::string bytes, error;
    stored.path->lookaheadNode = 3;
    Check(!EncodeCapture(saved, bytes, error), "A lookahead cursor must refer to the active route");
    stored.path = route;
    stored.path->points[1].node = -1;
    Check(!EncodeCapture(saved, bytes, error), "Only the endpoint can omit an authored node identity");
    stored.path = route;
    stored.facing->codeMode = 7;
    Check(!EncodeCapture(saved, bytes, error), "An invalid actor orientation mode cannot be published");
    stored.facing = motion.facing;
    stored.follow.reset();
    Check(!EncodeCapture(saved, bytes, error), "A direct pursuit route requires the sampled player goal");
    stored.follow = motion.follow;
    stored.path->points.clear();
    for (unsigned i = 0; i < kActorPathPoints; ++i)
        stored.path->points.push_back({static_cast<int>(i), {100.0f * i + .000143567f, 882.004212f, 18.102121f}});
    stored.path->activePoints = kActorPathPoints;
    auto fullRoster = saved;
    fullRoster.actors.assign(kMaximumActors, saved.actors.front());
    RoundTrip(fullRoster, "A full roster of maximum-length routes fits the actor section");

    auto &body = fullRoster.actors.front().runtime->appearance.emplace();
    body.damage = ActorTorsoDamage::RightArm;
    body.damageModels = {std::string(120, 'r'), std::string(120, 'l'), std::string(120, 'g')};
    body.body = body.damageModels[0];
    body.head = std::string(120, 'h');
    body.attachments.push_back({body.head, {}, true});
    for (unsigned i = 1; i < kMaximumActorAttachments; ++i)
        body.attachments.push_back({std::string(119, 'p') + std::to_string(i), std::string(120, 't'), i % 2 == 0});
    body.helmetPoppedByPlayer = true;
    body.hiddenParts[2] = 0x08000000u;
    for (auto &entry : fullRoster.actors)
        entry.runtime->appearance = body;
    RoundTrip(fullRoster, "A full roster can carry both maximum-length navigation and appearance records");
}

void TestActorAppearance()
{
    auto saved = Kino();
    Actor actor{};
    actor.className = "actor_zombie";
    actor.health = 110;
    actor.runtime = ActorRuntime{saved.world->ordinarySpawns->order.front(), 250, "run"};
    auto &appearance = actor.runtime->appearance.emplace();
    appearance.body = "body_r_arm_gib";
    appearance.head = "chosen_head";
    appearance.attachments = {{"chosen_head", {}, true}, {"stock_legs", {}, false}};
    appearance.hiddenParts[1] = 0x04000000u;
    appearance.damage = ActorTorsoDamage::RightArm;
    appearance.damageModels = {"body_r_arm_gib", "body_l_arm_gib", "guts_body"};
    appearance.helmetPoppedByPlayer = true;
    saved.actors.push_back(actor);
    auto intact = actor;
    intact.runtime->appearance.reset();
    saved.actors.push_back(intact);
    RoundTrip(saved, "Actor provider 7 preserves ordered models, headwear loss, and settled torso damage");

    auto &stored = *saved.actors.front().runtime->appearance;
    std::string bytes, error;
    stored.body = "other_model";
    Check(!EncodeCapture(saved, bytes, error), "Damage kind must agree with the selected damage model");
    stored = appearance;
    stored.attachments.push_back(stored.attachments.front());
    Check(!EncodeCapture(saved, bytes, error), "A model cannot be attached to the same slot and tag twice");
    stored = appearance;
    stored.attachments.front().tag = "tag_weapon";
    Check(!EncodeCapture(saved, bytes, error), "The saved head must bind to the body root");
    stored = appearance;
    stored.helmet = "still_worn";
    Check(!EncodeCapture(saved, bytes, error), "A helmet marked as knocked off cannot remain equipped");
    stored = appearance;
    stored.damage = ActorTorsoDamage::RightLeg;
    Check(!EncodeCapture(saved, bytes, error), "Leg damage without lost legs stays outside the actor codec");
    stored.damage = static_cast<ActorTorsoDamage>(7);
    Check(!EncodeCapture(saved, bytes, error), "An unsupported body injury stays outside the actor codec");

    stored = appearance;
    auto &runtime = *saved.actors.front().runtime;
    runtime.motion.emplace().targetsPlayer = true;
    runtime.action = ActorAction{"swing_a", {}, .57f, 1.f, 615, true, false};
    RoundTrip(saved, "A restored melee carries its selection, phase, deadline and solo claim");
    saved.actors.back().runtime = runtime;
    Check(!EncodeCapture(saved, bytes, error), "Only one zombie can own the player's melee claim");
    saved.actors.back().runtime->action = ActorAction{"ai_zombie_thundergun_hit_deadfallknee",
        "ai_zombie_thundergun_getup_a", .36f, 1.5f, {}, false, false, 190, true};
    RoundTrip(saved, "A single roster can preserve live melee and pain independently");
    saved.actors.back().runtime->action->painAgeMs = 500;
    Check(!EncodeCapture(saved, bytes, error), "Expired pain cannot carry a pending attacker");
    saved.actors.pop_back();
    runtime.motion->targetsPlayer = false;
    Check(!EncodeCapture(saved, bytes, error), "Melee continuation must include the bound solo target");
    runtime.motion->targetsPlayer = true;
    runtime.action->followupClip = "bad_melee_followup";
    Check(!EncodeCapture(saved, bytes, error), "Melee continuation cannot carry a pain followup clip");
    runtime.action->followupClip.clear();
    runtime.action->phase = std::numeric_limits<float>::infinity();
    Check(!EncodeCapture(saved, bytes, error), "An active clip phase must be finite and below its terminal boundary");
}

void TestPlayerMotion()
{
    auto saved = Kino();
    auto &player = *saved.player;
    player.onStaticGround = false;
    saved.velocity = {142.0f, -30.0f, -150.0f};
    Check(!CanResumeRemainingWave(saved), "An older airborne save lacks the movement state for exact continuation");

    auto &motion = player.motion.emplace();
    Check(CanResumeRemainingWave(saved), "A standing dry fall admits ordinary wave continuation");
    RoundTrip(saved, "A dry fall preserves velocity without inventing a jump");
    motion.jumpOriginZ = 142.135864f;
    motion.jumpAgeMs = 280;
    motion.aimSpreadScale = 46.75f;
    motion.bobCycle = 211;
    saved.velocity[2] = 161.0f;
    RoundTrip(saved, "An ascending jump retains its takeoff height, lockout, spread and bob");
    auto liveWave = saved;
    Actor actor{};
    actor.className = "actor_zombie";
    actor.health = 450;
    actor.runtime = ActorRuntime{saved.world->ordinarySpawns->order.front(), 450, "run", {}, {}, ActorMotion{}};
    liveWave.actors.push_back(actor);
    Check(CanRestoreOrdinaryActors(liveWave), "An airborne player composes with the held ordinary roster");
    RoundTrip(liveWave, "Player and actor motion providers round-trip on the same wave");

    player.weaponReady = false;
    player.reload = WeaponReload{ReloadPhase::Magazine, 300, 100};
    saved.health = 60;
    player.recovery = HealthRecovery{850, 2300, .6f, .6f, {}};
    motion.knockback = true;
    motion.movementTimeMs = 150;
    Check(CanResumeRemainingWave(saved), "An active jump and knockback can coexist with saved injury and reload");
    RoundTrip(saved, "Player provider v4 preserves the existing reload and injury fields");

    std::string bytes, error;
    player.stance = 2;
    Check(!EncodeCapture(saved, bytes, error), "Unsupported airborne stances are rejected");
    player.stance = 0;
    motion.movementTimeMs = kKnockbackMs + 1;
    Check(!EncodeCapture(saved, bytes, error), "Knockback cannot outlive the stock duration");
    motion.movementTimeMs = 60;
    motion.landingStun = true;
    Check(!EncodeCapture(saved, bytes, error), "Conflicting movement timer owners are rejected");
    motion.knockback = false;
    Check(!EncodeCapture(saved, bytes, error), "Landing stun requires a grounded player");

    player.onStaticGround = true;
    motion.movementTimeMs = 1799;
    RoundTrip(saved, "A grounded save retains the landing stun without replaying fall damage");
    auto mover = saved;
    mover.map = "zombie_pentagon";
    mover.player->onStaticGround = false;
    mover.player->groundPose = GroundPose{};
    mover.player->moverGround = MoverGround{"elevator1", "cab_floor", {24, 15, 88}, {0, 0, 0}};
    Check(CanResumeRemainingWave(mover), "Grounded movement timers compose with a settled elevator");
    RoundTrip(mover, "Player provider v4 keeps the authored ground contact and the movement timer");
    motion.landingStun = false;
    RoundTrip(saved, "Stock post-jump slowdown retains its remaining duration");
    motion.jumpOriginZ.reset();
    Check(!EncodeCapture(saved, bytes, error), "Jump slowdown requires the stock jump flag and height");
    motion.movementTimeMs = 0;
    motion.jumpAgeMs = kJumpInputLockoutMs + 1;
    Check(!EncodeCapture(saved, bytes, error), "Jump clock values beyond the stock lockout are rejected");

    player.motion.reset();
    player.motionUnsettled = true;
    Check(CanRestorePlayer(saved) && !CanResumeRemainingWave(saved),
        "Unsupported motion keeps the player loadout but gates exact continuation");
    RoundTrip(saved, "Unsupported motion is stored separately from supported player movement");
    Check(EncodeCapture(saved, bytes, error), "Encode the versioned player motion fixture");
    const auto headerEnd = bytes.find('\n') + 1;
    auto payload = bytes.substr(bytes.find('\n', headerEnd) + 1);
    const std::string marker = "provider player_runtime 4";
    const auto offset = payload.find(marker);
    Check(offset != std::string::npos, "Native movement uses player provider version four");
    payload.replace(offset + marker.size() - 1, 1, "99");
    bytes = bytes.substr(0, headerEnd) + std::to_string(checkpoint::Crc32(payload.data(), payload.size())) + '\n' + payload;
    Capture decoded;
    Check(DecodeCapture(bytes, decoded, error) && decoded.unknownPlayerProvider
        && !CanResumeRemainingWave(decoded) && decoded.weapons == saved.weapons,
        "Unknown player providers preserve weapon preview and gate same-wave continuation");
}

void TestMoonPlayerEnvironment()
{
    auto save = Kino();
    save.map = "zombie_moon";
    save.world.reset();
    save.player->moonEnvironment = MoonPlayerEnvironment{};
    RoundTrip(save, "Area 51 preserves ordinary gravity with the latest player provider");
    Check(CanRestorePlayer(save), "An unpowered Moon save permits player restoration");
    save.player->moonEnvironment = MoonPlayerEnvironment{true, false, true};
    save.player->motionUnsettled = true;
    Check(!CanRestorePlayer(save), "An unsettled Moon movement state is exposed as a loadout save");
    save.player->motionUnsettled = false;
    save.player->weaponReady = false;
    save.player->weaponRecovery = WeaponRecovery{WeaponRecoveryPhase::FireWindup, 140, 0, false, 45};
    RoundTrip(save, "Moon surface gravity composes with a pending bullet event");
    save.wave->powered = 1;
    save.player->moonEnvironment = MoonPlayerEnvironment{true, true, false};
    RoundTrip(save, "Powered pressurized Moon checkpoints preserve the region and gravity");
    Check(!CanRestorePlayer(save), "Player-only mode cannot reconstruct a powered Moon environment");
    save.player->moonEnvironment->onMoon = false;
    save.player->moonEnvironment->lowGravity = true;
    std::string bytes, error;
    Check(!EncodeCapture(save, bytes, error), "Area 51 rejects a lunar gravity override");
    save.wave->powered = 0;
    save.player->moonEnvironment = MoonPlayerEnvironment{};
    save.map = "zombie_theater";
    Check(!EncodeCapture(save, bytes, error), "Other maps reject Moon environment records");
}

void TestWaterMotion()
{
    auto saved = Kino();
    saved.map = "zombie_cod5_sumpf";
    auto &player = *saved.player;
    auto &motion = player.motion.emplace();
    motion.waterLevel = 1;
    saved.velocity = {45.0f, 18.0f, 0.0f};
    Check(CanResumeRemainingWave(saved), "Standing wading can continue an admitted Shi No Numa wave");
    RoundTrip(saved, "A wading pose retains the stock water depth and velocity");
    player.onStaticGround = false;
    player.groundPose.reset();
    motion.waterLevel = 3;
    saved.velocity[2] = 25.0f;
    RoundTrip(saved, "A surface swimmer retains water depth without a ground contact");
    std::string bytes, error;
    motion.waterLevel = 4;
    Check(!EncodeCapture(saved, bytes, error), "Submerged movement requires a drowning-clock provider");
    motion.waterBreath = WaterBreath{15850, 16000, 1000, 15};
    RoundTrip(saved, "Submerged movement keeps the deadline and damage settings for the next drowning pulse");
    motion.waterBreath->ageMs = 16050;
    RoundTrip(saved, "A due drowning pulse remains due after restore");
    motion.waterBreath->ageMs = -1001;
    Check(!EncodeCapture(saved, bytes, error), "A future underwater clock cannot exceed a stock damage interval");
    motion.waterBreath.reset();
    motion.waterLevel = 3;
    motion.movementTimeMs = 100;
    motion.knockback = true;
    Check(!EncodeCapture(saved, bytes, error), "A moving water hazard cannot masquerade as settled swimming");
    motion.movementTimeMs = 0;
    motion.knockback = false;
    saved.map = "zombie_coast";
    Check(!EncodeCapture(saved, bytes, error), "Cold-water script state needs its own provider");
}

void TestMapDropsWeaponPowerupAndLastStand()
{
    auto dropSave = Kino();
    dropSave.world->boxLocation = 0;
    dropSave.world->boxUses = 1;
    dropSave.world->boxMoves = 0;
    dropSave.world->settledBox = BoxAnchor{"chest_0", {10, 20, 30}};
    dropSave.world->boxLayout = BoxLayout{{{"chest_0", {10, 20, 30}}, {"chest_1", {100, 200, 30}}}, 0, true, std::nullopt};
    dropSave.world->fireSale = PowerupTimer{2, 24.5f};
    dropSave.world->powerupsIdle = false;
    dropSave.world->liveDrops = {
        {"free_perk", {140, 20, 12}, {0, 45, 0}, 10, 2},
        {"lose_perk", {220, -40, 12}, {0, 90, 0}, 150, -1},
        {"empty_clip", {300, -40, 12}, {0, 180, 0}, 120, -1},
        {"monkey_swarm", {380, -40, 12}, {0, 270, 0}, 90, -1},
        {"bonus_points_player", {460, -40, 12}, {0, 0, 0}, 80, -1},
        {"bonus_points_team", {540, -40, 12}, {0, 0, 0}, 70, -1},
        {"lose_points_team", {620, -40, 12}, {0, 0, 0}, 60, -1},
        {"minigun", {700, -40, 12}, {0, 0, 0}, 50, -1},
    };
    RoundTrip(dropSave, "Map-specific stock drop kinds serialize cleanly");

    auto moonDropSave = Kino();
    moonDropSave.map = "zombie_moon";
    moonDropSave.world->powerupsIdle = false;
    moonDropSave.world->liveDrops = {
        {"random_weapon", {180, 12, 12}, {0, 15, 0}, 100, -1, "microwavegundw_upgraded_zm", false},
        {"tesla", {280, 12, 12}, {0, 30, 0}, 120, -1, {}, true},
    };
    RoundTrip(moonDropSave, "Moon random_weapon and hackable live drops preserve weapon and hacker state");

    std::string bytes, error;
    auto badDrop = moonDropSave;
    badDrop.world->liveDrops[0].weapon.clear();
    Check(!EncodeCapture(badDrop, bytes, error), "random_weapon requires its resolved weapon name");
    badDrop = moonDropSave;
    badDrop.world->liveDrops[0].hackable = true;
    Check(!EncodeCapture(badDrop, bytes, error), "Moon rejects unhackable kinds marked hackable");
    badDrop = moonDropSave;
    badDrop.world->liveDrops[1].weapon = "m1911_zm";
    Check(!EncodeCapture(badDrop, bytes, error), "Non-random drops reject weapon payloads");

    auto minigunSave = Kino();
    minigunSave.map = "zombie_pentagon";
    minigunSave.activeWeapon = "minigun_zm";
    minigunSave.weapons.push_back({"minigun_zm", 250, 0, 0, 0, false});
    minigunSave.player->weaponPowerup = WeaponPowerup{WeaponPowerupKind::Minigun, "m1911_zm", 27, 14};
    RoundTrip(minigunSave, "Death Machine power-up preserves previous weapon and countdown ticks");

    auto teslaSave = Kino();
    teslaSave.map = "zombie_moon";
    teslaSave.activeWeapon = "tesla_gun_zm";
    teslaSave.weapons.push_back({"tesla_gun_zm", 3, 12, 0, 0, false});
    teslaSave.player->weaponPowerup = WeaponPowerup{WeaponPowerupKind::Tesla, "m1911_zm", 11, 0};
    RoundTrip(teslaSave, "Wunderwaffe power-up preserves HUD state and return weapon");

    auto badWp = minigunSave;
    badWp.player->weaponPowerup->waitTicks = 0;
    Check(!EncodeCapture(badWp, bytes, error), "Minigun power-up requires non-zero countdown wait ticks");
    badWp = teslaSave;
    badWp.player->weaponPowerup->hudTime = 7;
    Check(!EncodeCapture(badWp, bytes, error), "Tesla power-up rejects non-stock HUD states");

    auto lsSave = Kino();
    lsSave.movementType = 6;
    lsSave.health = 1;
    lsSave.maxHealth = 1;
    lsSave.player->stance = 1;
    lsSave.player->groundPose = GroundPose{};
    lsSave.player->equipment = Equipment{"frag_grenade_zm", "cymbal_monkey_zm"};
    lsSave.player->perks.clear();
    lsSave.player->quickRevive = QuickRevive{1, 1};
    lsSave.player->aim.reset();
    lsSave.player->lastStand = LastStandState{
        true, 38, 12, 165, -4200, "ak74u_zm", "m1911_zm", true, false, 100, 3, 1,
        {{"m1911_zm", 8, 0, 32, 40, 16}}, 250,
    };
    RoundTrip(lsSave, "Solo Last Stand state preserves auto-revive, grenades, and pistol memory");
    Check(CanRestorePlayer(lsSave) && CanResumeRemainingWave(lsSave),
        "Solo Last Stand with cleared Quick Revive perk and life=1 is admitted");

    auto badLs = lsSave;
    badLs.player->lastStand->waitingToRevive = false;
    Check(!CanRestorePlayer(badLs), "Last Stand with life=1 and no perk or revive flag is rejected");
    badLs = lsSave;
    badLs.movementType = 0;
    Check(!EncodeCapture(badLs, bytes, error), "Last Stand requires PM_LASTSTAND movement type 6");
    badLs = lsSave;
    badLs.player->stance = 2;
    Check(!EncodeCapture(badLs, bytes, error), "Last Stand requires PM_GetEffectiveStance value 1");

    Loadout minigunLoadout;
    const auto resolveMinigun = [](std::string_view name) -> std::optional<ResolvedWeapon> {
        if (name == "m1911_zm")
            return ResolvedWeapon{1, 1, 1, 0, true};
        if (name == "ak74u_zm")
            return ResolvedWeapon{3, 2, 2, 0, true};
        if (name == "frag_grenade_zm")
            return ResolvedWeapon{4, 3, 0, 0, false};
        if (name == "minigun_zm")
            return ResolvedWeapon{2, -1, 0, 0, true};
        return {};
    };
    Check(BuildLoadout(minigunSave, resolveMinigun, [](unsigned) { return std::optional<ResolvedWeapon>{}; },
        minigunLoadout, error), "BuildLoadout admits unlimited-ammo minigun with clipIndex -1");
    Check(std::ranges::find(minigunLoadout.clips, AmmoAmount{-1, 250}) != minigunLoadout.clips.end(),
        "BuildLoadout preserves unlimited-ammo clip pool count");
    const auto badReserveMinigun = [](std::string_view name) -> std::optional<ResolvedWeapon> {
        if (name == "m1911_zm")
            return ResolvedWeapon{1, 1, 1, 0, true};
        if (name == "ak74u_zm")
            return ResolvedWeapon{3, 2, 2, 0, true};
        if (name == "frag_grenade_zm")
            return ResolvedWeapon{4, 3, 0, 0, false};
        if (name == "minigun_zm")
            return ResolvedWeapon{2, -1, -1, 0, true};
        return {};
    };
    Check(!BuildLoadout(minigunSave, badReserveMinigun, [](unsigned) { return std::optional<ResolvedWeapon>{}; },
        minigunLoadout, error), "BuildLoadout still rejects negative reserve ammo indices");
}

void TestBoxesAndCustomTraps()
{
    auto moonBox = Kino();
    moonBox.map = "zombie_moon";
    moonBox.round = 6;
    moonBox.wave->enemyHealth = StockLateRoundHealth(moonBox.round);
    moonBox.wave->nextSpecialRounds = {};
    auto &world = *moonBox.world;
    world.boxLocation = 0;
    world.boxUses = 3;
    world.boxMoves = 1;
    world.settledBox = BoxAnchor{"chest_0", {10, 20, 30}, 2};
    world.boxLayout = BoxLayout{{{"chest_0", {10, 20, 30}, 0}, {"chest_1", {100, 200, 30}, 9}}, 0, true, std::nullopt};
    world.fireSale = PowerupTimer{2, 20.0f};
    world.powerupsIdle = false;
    world.activeBoxes = {
        {"chest_0", {10, 20, 30}, ActiveBoxStage::Spinning, true, false, false, true, 150, 24, 2, -1, "", {}, {}, 0, false},
        {"chest_1", {100, 200, 30}, ActiveBoxStage::PowerupOffering, false, false, true, true, 0, 0, 120, -1,
         "ray_gun_zm", {100, 200, 70}, {0, 90, 0}, 200, false},
    };
    RoundTrip(moonBox, "Moon hacked box rounds, active respin spin, and powerup offer serialize cleanly");

    std::string bytes, error;
    auto badBox = moonBox;
    badBox.world->boxLayout->order[0].hackedUntilRound = 8;
    Check(!EncodeCapture(badBox, bytes, error), "Active box slot cannot carry an active Moon hack block");
    badBox = moonBox;
    badBox.world->activeBoxes[1].wasTemp = true;
    Check(!EncodeCapture(badBox, bytes, error), "Moon summoned box cannot also be marked Fire Sale temporary");
    badBox = moonBox;
    badBox.map = "zombie_cod5_sumpf";
    badBox.world->boxLayout->order[1].hackedUntilRound = 0;
    badBox.world->activeBoxes.resize(1);
    Check(!EncodeCapture(badBox, bytes, error), "Non-Moon maps reject Moon respin box flags");

    badBox.world->activeBoxes[0] = {"chest_0", {10, 20, 30}, ActiveBoxStage::Offering, true, false, false, false, 0, 0,
        180, -1, "thundergun_zm", {10, 20, 56}, {0, 90, 0}, 9000, false};
    RoundTrip(badBox, "Shi No Numa active weapon offer preserves timeout and descent remaining");
    badBox.world->activeBoxes[0].stage = ActiveBoxStage::Closing;
    badBox.world->activeBoxes[0].weapon.clear();
    badBox.world->activeBoxes[0].weaponOrigin = {};
    badBox.world->activeBoxes[0].weaponAngles = {};
    badBox.world->activeBoxes[0].moveRemainingMs = 0;
    badBox.world->activeBoxes[0].lidRemainingMs = 300;
    badBox.world->activeBoxes[0].waitTicks = 45;
    badBox.world->activeBoxes[0].timedOut = true;
    RoundTrip(badBox, "Box closing cooldown preserves lid close time and timeout flag");

    auto nachtBox = Kino();
    nachtBox.map = "zombie_cod5_prototype";
    nachtBox.wave->nextSpecialRounds = {};
    nachtBox.world->boxLocation = 0;
    nachtBox.world->boxUses = 1;
    nachtBox.world->boxMoves = 0;
    nachtBox.world->settledBox = BoxAnchor{"start_chest", {50, 60, 10}};
    nachtBox.world->activeBoxes = {{"start_chest", {50, 60, 10}, ActiveBoxStage::Spinning, false, false, false, false,
        0, 12, 1, -1, "", {}, {}, 0, false}};
    RoundTrip(nachtBox, "Single-chest Nacht active spin serializes cleanly without BoxLayout");
}

void TestFlyingMinesAdmission()
{
    auto saved = Kino();
    saved.map = "zombie_cod5_asylum";
    saved.round = 3;
    saved.world->ordinarySpawns->speedUp.reset();
    saved.player->equipment.emplace();
    saved.player->equipment->mine = "claymore_zm";
    std::string mineBytes, mineError;
    Check(EncodeCapture(saved, mineBytes, mineError), "Carried mine selection is serializable");
    auto &world = *saved.world;
    world.plantedMines = false;
    world.settledMines.clear();
    world.flyingMines.push_back(FlyingMine{"claymore_zm", {10.0f, 20.0f, 30.0f}, {0.0f, 90.0f, 0.0f}, {50.0f, 0.0f, 10.0f}, 5000, 0});
    Check(EncodeCapture(saved, mineBytes, mineError), "A flying claymore is serializable with its carried selection");
    world.initialPower = 0;
    world.progression = std::vector<WorldStep>{};
    world.powerupsIdle = true;
    world.powerupsMeasured = true;
    world.ordinarySpawnsObserved = true;
    auto &spawns = world.ordinarySpawns.emplace();
    spawns.randomSeed = 4702;
    spawns.count = 6;
    spawns.capacityPollTicks = 2;
    spawns.roundWaitTicks = 17;
    spawns.order.push_back(ActorSpawner{"stage_zone_spawners", "stage_riser", {1, 2, 3}});

    Check(CanResumeRemainingWave(saved), "A save with a flying claymore resumes the saved wave");
    Check(CanRestoreWorld(saved), "A flying mine admits world replay");
    RoundTrip(saved, "Flying claymore in Verruckt serializes and validates");

    saved.world->flyingMines.clear();
    saved.world->settledMines.push_back(PlantedMine{"claymore_zm", {10.0f, 20.0f, 30.0f}, {0.0f, 90.0f, 0.0f}, 5000, 0, true});
    RoundTrip(saved, "A claymore whose stock activation is still pending round-trips");
    Check(CanRestoreWorld(saved), "A known pending mine activation can resume through its stock watcher");
    saved.world->settledMines.clear();
    saved.world->flyingMines.push_back(FlyingMine{"claymore_zm", {10.0f, 20.0f, 30.0f}, {0.0f, 90.0f, 0.0f}, {50.0f, 0.0f, 10.0f}, 5000, 0});

    auto interrupted = Kino();
    interrupted.world->plantedMines = true;
    Check(!CanRestoreWorld(interrupted), "An interrupted mine placement cannot enter the unsupported world restore path");

    saved.map = "zombie_cod5_factory";
    world.flyingMines.front().weapon = "spikemore_zm";
    saved.player->equipment->mine = "spikemore_zm";
    RoundTrip(saved, "Flying spikemore in Der Riese serializes");

    std::string bytes, error;
    auto badFlying = saved;
    badFlying.world->flyingMines.front().velocity = {1e10f, 0, 0};
    Check(!EncodeCapture(badFlying, bytes, error), "Non-finite velocity is rejected");

    badFlying = saved;
    badFlying.world->flyingMines.front().fuseMs = 400;
    Check(!EncodeCapture(badFlying, bytes, error), "Fuse below minimum is rejected");

    badFlying = saved;
    badFlying.world->flyingMines.front().weapon = "knife_ballistic_zm";
    Check(!EncodeCapture(badFlying, bytes, error), "Non-mine weapon in flying mine list is rejected");

    badFlying = saved;
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    badFlying.world->flyingMines.push_back(FlyingMine{"claymore_zm", {1,2,3}, {0,0,0}, {0,0,0}, 5000, 0});
    Check(!EncodeCapture(badFlying, bytes, error), "Flying mine count limit is enforced");

    saved.world->flyingMines.clear();
    saved.weapons.push_back(Weapon{"knife_ballistic_zm"});
    saved.world->flyingBlades.push_back(FlyingBlade{"knife_ballistic_zm", {1, 2, 3}, {0, 90, 0}, {20, 0, 0}, 4000, false});
    RoundTrip(saved, "An in-flight ballistic blade remains readable in the checkpoint format");
    Check(CanRestoreWorld(saved), "A bounded linear ballistic projectile can enter fresh-world replay");
    saved.world->flyingBlades.front().remainingMs = 0;
    Check(!CanRestoreWorld(saved) && !CanResumeRemainingWave(saved),
        "A legacy in-flight blade without remaining lifetime remains gated");

    saved.world->flyingBlades.clear();
    saved.actors.push_back(Actor{"actor_zombie", {20, 30, 40}, {0, 90, 0}, 100});
    saved.actors.back().runtime = ActorRuntime{saved.world->ordinarySpawns->order.front(),
        *saved.wave->enemyHealth, "run"};
    saved.world->attachedBlades.push_back(AttachedBlade{"knife_ballistic_zm", "actor_zombie", 3,
        {1, 2, 3}, {0, 0, 0}, 200, 0, "j_head", true});
    RoundTrip(saved, "An actor-attached ballistic blade remains readable in the checkpoint format");
    Check(!CanRestoreWorld(saved) && !CanRestartWave(saved) && !CanResumeRemainingWave(saved),
        "Actor-attached blades do not advertise world-only or empty-roster wave modes");
    Check(CanRestoreWorld(saved, true) && CanRestoreOrdinaryActors(saved),
        "Actor-attached blades preserve the fresh ordinary zombie roster and world replay");
    Check(CanLoadCapture(saved, RestoreMode::Loadout) && CanLoadCapture(saved, RestoreMode::Player)
        && CanLoadCapture(saved, RestoreMode::RemainingWave) && !CanLoadCapture(saved, RestoreMode::Wave)
        && !CanLoadCapture(saved, RestoreMode::World), "Attached blades only require the roster for world replay");

    saved.world->attachedBlades.front().actorBindingKnown = false;
    Check(!CanRestoreWorld(saved, true) && !CanRestoreOrdinaryActors(saved),
        "A legacy actor-attached blade without a stable owner binding remains gated");
}

void TestBatch4WorldDependencies()
{
    Check(PowerOpenedDoorTriggers("zombie_cod5_factory", {WorldAction::Door, "outside_south_east_door"}) == 1
        && PowerOpenedDoorTriggers("zombie_cod5_factory", {WorldAction::Door, "outside_south_west_door"}) == 1
        && PowerOpenedDoorTriggers("zombie_cod5_factory", {WorldAction::Door, "outside_east_door"}) == 0,
        "Der Riese's power-operated electric doors are distinguished from buyable doors");

    auto factory = Kino();
    factory.map = "zombie_cod5_factory";
    factory.wave->powered = 1;
    factory.blockers = {
        {"zombie_door", "outside_south_east_door", 1, 1, 1, 0},
        {"zombie_door", "outside_south_west_door", 1, 1, 1, 0},
    };
    factory.world->progression = {
        {WorldAction::Power, "use_power_switch"},
        {WorldAction::Door, "outside_south_east_door"},
        {WorldAction::Door, "outside_south_west_door"},
    };
    Check(CanRestartWave(factory) && CanRestoreWorld(factory),
        "Der Riese restores both stock electric doors after its power switch");
    std::swap((*factory.world->progression)[0], (*factory.world->progression)[1]);
    Check(!CanRestoreWorld(factory), "Der Riese's electric doors cannot precede the power switch");
    std::swap((*factory.world->progression)[0], (*factory.world->progression)[1]);
    factory.wave->powered = 0;
    factory.world->initialPower = 0;
    Check(!CanRestoreWorld(factory), "Electric doors require powered state when recorded in progression");
    factory.wave->powered = 1;

    factory.world->blockersUnsettled = true;
    factory.actors.clear();
    factory.remainingSpawns = 6;
    factory.wave->elapsedMs = 1500;
    factory.wave->enemyHealth = 150;
    factory.player->onStaticGround = true;
    factory.world->ordinarySpawnsObserved = true;
    factory.world->powerupsIdle = true;
    factory.world->powerupsMeasured = true;
    Check(CanRestoreWorld(factory) && CanRestartWave(factory) && WaveNeedsWorldReplay(factory)
        && !CanResumeRemainingWave(factory) && !CanRestoreOrdinaryActors(factory),
        "Unsettled moving blockers keep world and wave replay enabled while gating mid-wave continuation");
    RoundTrip(factory, "Unsettled world blocker state round-trips through world_runtime v12");
    factory.world->blockersUnsettled = false;
    Check(CanResumeRemainingWave(factory),
        "Settled blockers re-enable remaining-wave continuation when wave runtime is ready");

    auto moonAirlock = Kino();
    moonAirlock.map = "zombie_moon";
    moonAirlock.blockers = {{"zombie_airlock_buy", "pf1344_auto319", 1, 1, 1, 0}};
    moonAirlock.world->progression = {{WorldAction::Airlock, "pf1344_auto319"}};
    RoundTrip(moonAirlock, "Moon airlock purchase actions round-trip in world_runtime v12");
    Check(FindBlocker(moonAirlock, {WorldAction::Airlock, "pf1344_auto319"}) == &moonAirlock.blockers->front()
        && CanRestoreWorld(moonAirlock) && !CanResumeRemainingWave(moonAirlock),
        "Airlock actions resolve zombie_airlock_buy blockers and admit World while RemainingWave requires moonCore");

    moonAirlock.map = "zombie_theater";
    Check(CanRestoreWorld(moonAirlock), "Generic airlock blocker validation succeeds on an active world map");
    moonAirlock.blockers->front().remainingTriggers = 0;
    Check(!CanRestoreWorld(moonAirlock), "Airlock replay preserves its disabled buy trigger");

    std::string bytes, error;
    moonAirlock.world->progression = {{WorldAction::Debris, "upstairs"}};
    moonAirlock.world->blockersUnsettled = false;
    Check(EncodeCapture(moonAirlock, bytes, error), "Control payload encodes before world_runtime v12 check");
    const auto headerEnd = bytes.find('\n', bytes.find('\n') + 1) + 1;
    auto payload = bytes.substr(headerEnd);
    Check(payload.find("provider world_runtime 12") == std::string::npos,
        "Captures without Batch 4 fields stay below world_runtime v12");
    moonAirlock.world->revealedWallBuys.push_back(WallBuy{"bowie_knife_upgrade", "bowie_knife_zm", {}, {}, {}, {}, WallBuyKind::Bowie});
    Check(EncodeCapture(moonAirlock, bytes, error), "Batch 3 payload encodes cleanly");
    const auto batch3Header = bytes.find('\n', bytes.find('\n') + 1) + 1;
    Check(bytes.substr(batch3Header).find("provider world_runtime 11") != std::string::npos,
        "Captures with Batch 3 fields keep world_runtime v11");
}

void TestCommonAudioAndEasterEggs()
{
    auto five = Kino();
    five.map = "zombie_pentagon";
    auto &fiveAudio = five.world->mapAudio.emplace();
    fiveAudio.fivePhones = OneShotProgress{2, {{-2215, 2239, -466}, {-1007, 4251, -673}}};
    fiveAudio.musicState = "wave_loop";
    RoundTrip(five, "Five red-phone egg progress and settled music state round-trip cleanly");

    std::string bytes, error;
    fiveAudio.eggSongTicks = 4200;
    Check(!EncodeCapture(five, bytes, error), "Active egg song requires all three Five phones");
    fiveAudio.fivePhones->count = 3;
    fiveAudio.fivePhones->used.push_back({-1063, 2868, 58});
    std::ranges::sort(fiveAudio.fivePhones->used);
    fiveAudio.musicState = "egg";
    RoundTrip(five, "Five active Won't Back Down song timer round-trips cleanly");

    auto factory = Kino();
    factory.map = "zombie_cod5_factory";
    auto &factoryAudio = factory.world->mapAudio.emplace();
    factoryAudio.factoryMeteors = OneShotProgress{3, {{-1346, -445, 252}, {902, -557, 163}, {990, -900, 118}}};
    factoryAudio.factoryPhonos = OneShotProgress{2, {{580, -2822, 176}, {1403, 966, 97}}};
    factoryAudio.factoryRadios = 0x15u; // radios 1, 3, 5
    factoryAudio.eggSongTicks = 3100;
    factoryAudio.musicState = "egg";
    RoundTrip(factory, "Der Riese meteors, phonos, radios, and active Beauty of Annihilation timer round-trip cleanly");

    factoryAudio.factoryRadios = 32u;
    Check(!EncodeCapture(factory, bytes, error), "Der Riese radio bitmask stays within the 5 authored bits");
    factoryAudio.factoryRadios = 0x15u;
    factoryAudio.eggSongTicks = 4801;
    Check(!EncodeCapture(factory, bytes, error), "Der Riese egg song timer enforces stock song duration");

    auto asylum = Kino();
    asylum.map = "zombie_cod5_asylum";
    auto &asylumAudio = asylum.world->mapAudio.emplace();
    asylumAudio.toiletFlushes = 3;
    asylumAudio.nachtNextStation = 4;
    asylumAudio.eggSongTicks = 4900;
    asylumAudio.musicState = "egg";
    asylumAudio.musicRoundOverride = false;
    RoundTrip(asylum, "Verruckt toilet song timer and KZMB radio station round-trip in audio v3");

    auto kinoLegacy = Kino();
    kinoLegacy.world->mapAudio.emplace().meteors = OneShotProgress{1, {{10, 20, 30}}};
    Check(EncodeCapture(kinoLegacy, bytes, error) && bytes.find("provider audio_zombie_theater 1") != std::string::npos,
        "Kino captures without v3 audio fields keep audio_zombie_theater v1");

    auto nacht = Kino();
    nacht.map = "zombie_cod5_prototype";
    auto &nachtAudio = nacht.world->mapAudio.emplace();
    nachtAudio.nachtNextStation = 2;
    nachtAudio.nachtRadioPlayedMs = 12345;
    nachtAudio.nachtRadioCooldownTicks = kMaximumNachtRadioCooldownTicks;
    RoundTrip(nacht, "Nacht active radio playback and cooldown round-trip in audio v4");
    Check(EncodeCapture(nacht, bytes, error) && bytes.find("provider audio_zombie_cod5_prototype 4") != std::string::npos,
        "Nacht active radio fields upgrade audio_zombie_cod5_prototype to v4");

    nachtAudio.nachtRadioPlayedMs.reset();
    nachtAudio.nachtRadioCooldownTicks = 15;
    nachtAudio.nachtSong = OneShotProgress{3, {{1, 2, 3}, {4, 5, 6}, {7, 8, 9}}};
    nachtAudio.eggSongTicks = 4540;
    nachtAudio.musicState = "egg";
    nachtAudio.musicRoundOverride = true;
    RoundTrip(nacht, "Nacht radio cooldown persists alongside active Undone override");

    nachtAudio.nachtRadioPlayedMs = 100;
    Check(!EncodeCapture(nacht, bytes, error), "Nacht radio playback cannot be active while Undone overrides radio");
    nachtAudio.eggSongTicks.reset();
    nachtAudio.musicRoundOverride = false;
    nachtAudio.nachtNextStation = 0;
    Check(!EncodeCapture(nacht, bytes, error), "Nacht silent radio track cannot have active playback time");
    nachtAudio.nachtNextStation = 1;
    nachtAudio.nachtRadioCooldownTicks = kMaximumNachtRadioCooldownTicks + 1;
    Check(!EncodeCapture(nacht, bytes, error), "Nacht radio cooldown enforces stock wait(4) ceiling");
}

void TestFactoryTeleportAndFlytrapAudio()
{
    auto saved = Kino();
    saved.map = "zombie_cod5_factory";
    saved.wave->powered = 1;
    saved.world->progression->push_back({WorldAction::Power, PowerSwitch(saved.map)});
    auto &mech = saved.world->mapMechanics.emplace();
    auto &pads = mech.factoryPads.emplace();
    pads.linkedMask = 1u << 1;
    pads.gateOrigin = {0, 0, -40};
    pads.gateClips = 4;
    pads.teleport = FactoryTeleport{1, FactoryTeleportPhase::WireWait, 5, 2, false, {}};
    mech.factoryFlytrapIntro = FactoryFlytrapIntro{0, kFactoryFlytrapIntroTicks0};
    auto &audio = saved.world->mapAudio.emplace();
    audio.factoryFlytrapAudio = {{"sam_fly_laugh", 4200}};
    RoundTrip(saved, "Der Riese Fly Trap intro phase 0, active audio, and first-link wire wait round-trip");
    Check(CanRestoreWorld(saved), "Der Riese WireWait and Fly Trap intro admit world restore");
    std::string bytes, error;
    Check(EncodeCapture(saved, bytes, error)
        && bytes.find("provider audio_zombie_cod5_factory 5") != std::string::npos
        && bytes.find("provider mechanics_zombie_cod5_factory 2") != std::string::npos,
        "Active Fly Trap intro/audio and teleporter travel upgrade Factory providers cleanly");

    mech.factoryFlytrapIntro = FactoryFlytrapIntro{1, kFactoryFlytrapIntroTicks1};
    pads.teleport = FactoryTeleport{1, FactoryTeleportPhase::PadCharge, 25, 19, false, {}};
    audio.factoryFlytrapAudio = {{"sam_fly_act_0", 3100}, {"sam_fly_laugh", 8900}};
    RoundTrip(saved, "Der Riese PadCharge with pending 2D audio and Fly Trap phase 1 round-trip");
    pads.teleport->remainingTicks = 4;
    pads.teleport->secondaryTicks = 0;
    RoundTrip(saved, "Der Riese PadCharge after 2D audio cue preserves completed audio");

    saved.movementType = 1;
    saved.activeWeapon.clear();
    saved.player->onStaticGround = false;
    saved.player->weaponReady = false;
    mech.factoryFlytrapIntro.reset();
    mech.factoryFlytrapFound = 3;
    audio.factoryFlytrapAudio = {{"sam_fly_second", 1500}};
    pads.teleport = FactoryTeleport{1, FactoryTeleportPhase::BlackBox, 28, 27, false, {100, 200, 300}};
    RoundTrip(saved, "Der Riese BlackBox linked state and active Fly Trap response audio round-trip");
    Check(CanRestoreWorld(saved), "Der Riese BlackBox admits world restore without settled weapon or ground");
    Check(CanRestorePlayer(saved), "Der Riese BlackBox admits PM_NORMAL_LINKED holstered player restore");
    Check(CanLoadCapture(saved, RestoreMode::World) && !CanLoadCapture(saved, RestoreMode::Player)
        && !CanLoadCapture(saved, RestoreMode::Loadout), "A holstered BlackBox save can load through its map restore path");
    pads.teleport = FactoryTeleport{1, FactoryTeleportPhase::BlackBox, kFactoryBlackBoxTicks, 0, true, {100, 200, 300}};
    RoundTrip(saved, "Der Riese pre-BlackBox wait_network_frame state round-trips");

    auto bad = saved;
    bad.world->mapMechanics->factoryPads->teleport.reset();
    Check(!CanRestorePlayer(bad), "PM_NORMAL_LINKED holstered state is rejected outside Der Riese BlackBox");
    bad = saved;
    bad.world->mapMechanics->factoryFlytrapIntro = FactoryFlytrapIntro{0, 10};
    Check(!EncodeCapture(bad, bytes, error), "Fly Trap intro cannot coexist with settled Fly Trap found targets");
    bad = saved;
    bad.world->mapMechanics->factoryPads->teleport->pending = true;
    bad.world->mapMechanics->factoryPads->teleport->remainingTicks = 12;
    Check(!EncodeCapture(bad, bytes, error), "BlackBox pending network frame requires full black box timer");
    bad = saved;
    bad.world->mapMechanics->factoryPads->teleport = FactoryTeleport{1, FactoryTeleportPhase::PadCharge, 4, 1, false, {}};
    Check(!EncodeCapture(bad, bytes, error), "PadCharge cannot keep teleport_2d_audio pending past 1.7s");
    bad = saved;
    bad.world->mapAudio->factoryFlytrapAudio = {{"unknown_flytrap_cue", 100}};
    Check(!EncodeCapture(bad, bytes, error), "Factory Fly Trap audio rejects non-Fly-Trap aliases");
    bad = saved;
    bad.world->mapAudio->factoryFlytrapAudio = {{"sam_fly_first", 100}, {"sam_fly_first", 200}};
    Check(!EncodeCapture(bad, bytes, error), "Factory Fly Trap audio rejects duplicate aliases");
}

void TestActorBodiesPoiAndQuads()
{
    auto saved = Kino();
    saved.wave->powered = 1;
    saved.world->initialPower = 1;
    saved.wave->enemyHealth = 400;
    auto &mech = saved.world->mapMechanics.emplace();
    mech.kinoLinks = 2;
    mech.kinoPowerSettled = true;
    mech.kinoRoofSpawnersReady = true;

    Actor crawler{};
    crawler.className = "actor_zombie";
    crawler.health = 240;
    auto &cRt = crawler.runtime.emplace();
    cRt.spawner = saved.world->ordinarySpawns->order.front();
    cRt.maxHealth = 400;
    cRt.speed = "walk";
    cRt.animation = ActorAnimation{"zombie", "crawl_hand_1", "walk", 0, 2, .42f};
    cRt.appearance = ActorAppearance{"torso_base", "", "", {"torso_r", "torso_l", "torso_guts"},
        {{"leg_nolegs", "", false}, {"neck_stump", "", false}}, {}, ActorTorsoDamage::NoLegs, false, false, true};
    cRt.bleed = ActorBleed{12, 48.0f, "MOD_RIFLE_BULLET", true};
    cRt.elemental = ActorElemental{140, 0, 50};
    auto &cMotion = cRt.motion.emplace();
    cMotion.targetName = "teleporter_poi1";
    cMotion.targetOrigin = {10.0f, 20.0f, 30.0f};
    cMotion.enemyNotifyMs = 300;
    cMotion.teamDodgeMs = 150;
    cMotion.teamWaitMs = 200;
    cMotion.meleeCharge = true;
    ActorPath path{};
    path.points = {{12, {0, 0, 0}}, {18, {40, 0, 0}}};
    path.activePoints = 2;
    path.negotiationNode = 1;
    cMotion.follow = ActorFollow{{40, 0, 0}, 128.0f, 2};
    cMotion.pursuit = ActorPursuit{1, 100};
    cMotion.path = path;

    Actor quad{};
    quad.className = "actor_zombie_quad";
    quad.health = 300;
    auto &qRt = quad.runtime.emplace();
    qRt.spawner = ActorSpawner{"quad_zombie_spawner", "stage_spawners", {1, 2, 3}};
    qRt.maxHealth = 300;
    qRt.speed = "sprint";
    qRt.animation = ActorAnimation{"quad_zombie", "sprint4", "sprint", 0, 4, .15f};
    qRt.appearance = ActorAppearance{"c_zom_quad_body", "c_zom_quad_head", "", {},
        {{"c_zom_quad_head", "", false}}, {}, ActorTorsoDamage::Intact, false, true, false};

    saved.actors = {crawler, quad};
    Check(CanRestoreOrdinaryActors(saved), "Crawlers, headless bleeders, elemental damage, POI targets, and quad crawlers restore together");
    RoundTrip(saved, "match_actors v10 preserves extended damaged bodies, bleed, elemental FX, POI target, and quads");

    std::string bytes, error;
    auto bad = saved;
    bad.actors.front().runtime->elemental = ActorElemental{10, 10, 0};
    Check(!EncodeCapture(bad, bytes, error), "Actors cannot be simultaneously on fire and electrocuted");
    bad = saved;
    bad.actors.front().runtime->appearance->headGibbed = false;
    Check(!EncodeCapture(bad, bytes, error), "Bleed worker requires head-gibbed actor appearance");
    bad = saved;
    bad.actors.front().runtime->motion->targetsPlayer = true;
    Check(!EncodeCapture(bad, bytes, error), "Alternate POI target cannot coexist with player target");
    bad = saved;
    bad.actors.back().runtime->maxHealth = 400;
    Check(!CanRestoreOrdinaryActors(bad), "Quad crawlers must match 0.75x ordinary wave enemy health");
}

void TestKinoActiveMechanicsAndTeleporter()
{
    auto saved = Kino();
    saved.wave->powered = 1;
    saved.world->initialPower = 1;
    auto &mech = saved.world->mapMechanics.emplace();
    mech.kinoLinks = 2;
    mech.kinoPowerSettled = false;
    mech.kinoCurtain = KinoCurtainState{KinoCurtainPhase::CurtainsMoving, .45f, 0.0f, 0};
    mech.kinoRoof = KinoRoofProgress{3, 12, 4, 0, 2, 0, true, false, true, 4, 1500};
    KinoReels reels;
    reels.rooms = {0, 1, 2};
    reels.availableMask = 1u;
    reels.held = 2;
    reels.inserted = {2};
    reels.projectorCooldownTicks = 42;
    reels.radioCount = 1;
    mech.kinoReels = reels;
    mech.kinoTeleport = KinoTeleport{KinoTeleportPhase::BlackBoxToProj, 35, 0, 0, false, 0, false, true, 0};
    saved.movementType = 1;
    saved.activeWeapon.clear();
    saved.player->weaponReady = false;
    saved.player->onStaticGround = false;
    Check(CanResumeRemainingWave(saved), "Kino admits active curtains, roof breaks, projector cooldown, and BlackBox teleport transit");
    RoundTrip(saved, "mechanics_zombie_theater v3 round-trips active curtain, roof, reel playback, and BlackBox teleport state");

    mech.kinoTeleport = KinoTeleport{KinoTeleportPhase::EeRoom, 75, 30, 0, false, 0, true, true, 1};
    saved.movementType = 0;
    saved.player->onStaticGround = true;
    Check(CanResumeRemainingWave(saved), "Kino random bonus eeroom state admits holstered player with weapons disabled");
    RoundTrip(saved, "mechanics_zombie_theater v3 round-trips random bonus eeroom and clock state");

    mech.kinoTeleport = KinoTeleport{KinoTeleportPhase::ProjRoom, 420, 9, 14, true, 0, false, true, 0};
    saved.activeWeapon = saved.weapons.front().name;
    saved.player->weaponReady = true;
    RoundTrip(saved, "mechanics_zombie_theater v3 round-trips Pack-a-Punch room countdown, clock, and extracam");

    std::string bytes, error;
    auto bad = saved;
    bad.world->mapMechanics->kinoCooldownTicks = 100;
    Check(!EncodeCapture(bad, bytes, error), "Kino teleporter transit cannot coexist with post-teleport cooldown");
}

void TestExtendedWeaponActionsAndMapItems()
{
    auto saved = Kino();
    saved.weapons.push_back({"bowie_knife_zm", 0, 0, 0, 0, 0, 0, 0, 0, 0, false});
    saved.weapons.push_back({"frag_grenade_zm", 4, 0, 0, 0, 0, 0, 0, 0, 0, false});
    saved.weapons.push_back({"ray_gun_zm", 20, 160, 0, 0, 0, 0, 0, 0, 0, false});
    saved.activeWeapon = "ray_gun_zm";
    saved.player->weaponReady = false;
    saved.player->weaponRecovery = WeaponRecovery{WeaponRecoveryPhase::MeleeChargeWindup, 320, 0, false, 140, {}};
    saved.player->meleeCharge = MeleeChargeState{45.5f, 96, 220};
    saved.player->weaponHeats = {{"ray_gun_zm", 42.5f, false}};
    saved.player->weaponSpinLerp = 0.65f;
    saved.player->mapItems = MapPlayerItems{true, false, {}, false, 0};
    Check(CanRestorePlayer(saved), "Charged melee lunge, weapon heat, spin lerp, and Bowie ownership admit player restore");
    RoundTrip(saved, "player_runtime v19 round-trips charged melee lunge, heat, spin lerp, and Bowie ownership");

    std::string bytes, error;
    auto badCharge = saved;
    badCharge.player->meleeCharge.reset();
    Check(!EncodeCapture(badCharge, bytes, error), "MeleeChargeWindup requires MeleeChargeState");

    auto offhand = Kino();
    offhand.weapons.push_back({"frag_grenade_zm", 4, 0, 0, 0, 0, 0, 0, 0, 0, false});
    offhand.player->weaponReady = false;
    offhand.player->offhandAction = OffhandAction{OffhandPhase::Start, "frag_grenade_zm", 0, 0, 2600, false};
    Check(CanRestorePlayer(offhand), "Active offhand grenade cook admits player restore");
    RoundTrip(offhand, "player_runtime v19 round-trips active offhand grenade cook state");

    offhand.player->offhandAction = OffhandAction{OffhandPhase::End, "frag_grenade_zm", 240, 0, 0, true};
    RoundTrip(offhand, "player_runtime v19 round-trips offhand throw end quick-raise");

    auto dive = Kino();
    dive.player->weaponReady = false;
    dive.player->weaponRecovery = WeaponRecovery{WeaponRecoveryPhase::DiveLoop, 0, 0, true, 0, {}};
    RoundTrip(dive, "player_runtime v19 round-trips dolphin-dive weapon loop with zero remaining time");

    auto cont = Kino();
    cont.player->weaponReady = false;
    cont.player->weaponRecovery = WeaponRecovery{WeaponRecoveryPhase::ContFireIn, 180, 0, false, 0, {}};
    RoundTrip(cont, "player_runtime v19 round-trips continuous-fire spin-up");

    auto airSprint = Kino();
    airSprint.player->weaponReady = false;
    airSprint.player->onStaticGround = false;
    airSprint.player->motion = PlayerMotion{82.0f, 120, 0, false, false, 16.0f, 12, 0, {}};
    airSprint.player->sprintAction = SprintAction{SprintPhase::Loop, 0, false, ActiveSprint{400, std::nullopt, 4000, 4000, 500, false}};
    RoundTrip(airSprint, "player_runtime v19 round-trips airborne sprint continuation");

    auto moonEquip = Kino();
    moonEquip.map = "zombie_moon";
    moonEquip.round = 6;
    moonEquip.weapons.push_back({"equip_hacker_zm", 0, 0, 0, 0, 0, 0, 0, 0, 0, false});
    moonEquip.player->mapItems = MapPlayerItems{false, false, "equip_hacker_zm", false, 3};
    RoundTrip(moonEquip, "player_runtime v19 round-trips Moon Hacker equipment ownership and acquired round");

    auto control = Kino();
    Check(EncodeCapture(control, bytes, error), "Control capture encodes before v19 version check");
    Check(bytes.find("provider player_runtime 19") == std::string::npos,
        "Captures without v19 weapon actions or map items stay below player_runtime v19");
}

void TestWaveTransitionsSpecialRoundsBosses()
{
    std::string bytes, error;
    auto transition = Kino();
    transition.round = 1;
    transition.remainingSpawns = 0;
    transition.wave->active = false;
    transition.wave->ordinarySpawner = false;
    transition.world->ordinarySpawnsObserved = false;
    transition.world->ordinarySpawns.reset();
    transition.wave->transition = WaveTransition{WaveTransitionPhase::ChalkRoundOver, 38, 4, true, 2};
    Check(CanResumeRemainingWave(transition), "Live chalk_round_over wave transition admits remaining wave resume");
    RoundTrip(transition, "world_runtime v13 round-trips ChalkRoundOver wave transition");

    auto badTransition = transition;
    badTransition.wave->transition->targetRound = 3;
    Check(!EncodeCapture(badTransition, bytes, error), "WaveTransition rejects mismatched target round");

    auto dogWave = Kino();
    dogWave.map = "zombie_cod5_factory";
    dogWave.round = 6;
    dogWave.remainingSpawns = 4;
    dogWave.wave->ordinarySpawner = false;
    dogWave.world->ordinarySpawnsObserved = false;
    dogWave.world->ordinarySpawns.reset();
    dogWave.wave->specialRound = SpecialRoundState{SpecialRoundKind::Dog, SpecialRoundPhase::Spawning, 15, 2, 6, 1, 400, true, true, false, false, {}};
    Actor dog;
    dog.className = "actor_zombie_dog";
    dog.origin = {100.0f, -200.0f, 8.0f};
    dog.angles = {0.0f, 90.0f, 0.0f};
    dog.health = 250;
    auto &dogRt = dog.runtime.emplace();
    dogRt.spawner = ActorSpawner{"zombie_spawner_dog_init", "dog_spawner", {120.0f, -210.0f, 8.0f}};
    dogRt.maxHealth = 400;
    dogRt.speed = "sprint";
    dogRt.dog = ActorDog{true, true, 0, true};
    dogWave.actors.push_back(dog);
    Check(CanRestoreOrdinaryActors(dogWave), "Live dog actor during dog round admits actor restore");
    RoundTrip(dogWave, "match_actors v11 and world_runtime v13 round-trip dog round and live fire dog");

    auto quadWave = Kino();
    quadWave.round = 7;
    quadWave.wave->specialRound = SpecialRoundState{SpecialRoundKind::Quad, SpecialRoundPhase::Active, 0, 0, 0, 0, 0, false, false, false, false, "quad_stage_roof"};
    Actor quad;
    quad.className = "actor_zombie_quad";
    quad.health = static_cast<int>(quadWave.wave->enemyHealth.value() * 0.75f);
    auto &quadRt = quad.runtime.emplace();
    quadRt.spawner = ActorSpawner{"quad_zombie_spawner", "stage_quad", {10.0f, 20.0f, 30.0f}};
    quadRt.maxHealth = quad.health;
    quadRt.speed = "run";
    quadRt.quad = ActorQuad{true, true};
    quadWave.actors.push_back(quad);
    Check(CanRestoreOrdinaryActors(quadWave), "Live quad crawler with ActorQuad admits restore");
    RoundTrip(quadWave, "match_actors v11 preserves ActorQuad state");

    auto thiefWave = Kino();
    thiefWave.map = "zombie_pentagon";
    thiefWave.round = 5;
    thiefWave.remainingSpawns = 0;
    thiefWave.wave->powered = 1;
    thiefWave.wave->ordinarySpawner = false;
    thiefWave.wave->nextSpecialRounds[kFiveThiefScheduleIndex] = 10;
    thiefWave.world->ordinarySpawnsObserved = false;
    thiefWave.world->ordinarySpawns.reset();
    thiefWave.world->initialPower = 1;
    thiefWave.world->mapMechanics.emplace();
    thiefWave.world->mapMechanics->fivePreviousThiefRound = 5;
    thiefWave.wave->specialRound = SpecialRoundState{SpecialRoundKind::Thief, SpecialRoundPhase::Active, 0, 1, 1, 0, 15000, false, true, false, false, {}};
    thiefWave.world->bossController = BossController{BossKind::Thief, 2, 0, 5, 10, 1, 0, 0, 0, true, true, false, false, 10};
    Actor thief;
    thief.className = "actor_zombie_electrician";
    thief.origin = {-512.0f, 256.0f, -512.0f};
    thief.health = 12400;
    auto &thiefRt = thief.runtime.emplace();
    thiefRt.spawner = ActorSpawner{"thief_zombie_spawner", "pentagon_thief", {-600.0f, 300.0f, -512.0f}};
    thiefRt.maxHealth = 15000;
    thiefRt.speed = "run";
    thiefRt.thief = ActorThief{"exiting", "run2", true, true, true, true, 1200, 1400, 800, 0, 0, "ray_gun_upgraded_zm", 2, 0x04, 0, 0, 3u, 45, true};
    thiefWave.actors.push_back(thief);
    Check(CanRestoreOrdinaryActors(thiefWave), "Live Pentagon Thief in exiting phase admits actor restore");
    RoundTrip(thiefWave, "match_actors v11 and world_runtime v13 round-trip Pentagon Thief and BossController");

    auto badThiefMap = thiefWave;
    badThiefMap.map = "zombie_theater";
    Check(!EncodeCapture(badThiefMap, bytes, error), "Pentagon Thief fails validation outside zombie_pentagon");

    for (const auto &[kind, mapName] : std::array<std::pair<BossKind, const char *>, 3>{
             std::pair{BossKind::Monkey, "zombie_cosmodrome"},
             std::pair{BossKind::Director, "zombie_coast"},
             std::pair{BossKind::Astronaut, "zombie_moon"}})
    {
        auto bossSave = Kino();
        bossSave.map = mapName;
        bossSave.world->bossController = BossController{kind, 1, 2, 4, 8, 1, 3, 2, 1, true, false, true, false, 20};
        RoundTrip(bossSave, "world_runtime v13 round-trips map BossController");
    }

    auto legacyCheck = Kino();
    Check(EncodeCapture(legacyCheck, bytes, error), "Control capture encodes cleanly before v13/v11 checks");
    Check(bytes.find("provider world_runtime 13") == std::string::npos
        && bytes.find("provider match_actors 11") == std::string::npos,
        "Captures without special rounds, bosses, or special actors stay on older provider versions");
}

void TestFiveLiveMechanics()
{
    std::string bytes, error;
    auto five = Kino();
    five.map = "zombie_pentagon";
    five.round = 6;
    five.wave->powered = 1;
    five.world->initialPower = 1;
    five.world->defconSwitches = {
        {"defcon_1", {10.0f, 20.0f, 30.0f}},
        {"defcon_2", {40.0f, 20.0f, 30.0f}},
        {"defcon_3", {70.0f, 20.0f, 30.0f}},
        {"defcon_4", {100.0f, 20.0f, 30.0f}},
    };
    five.player->onStaticGround = false;
    five.player->groundPose = GroundPose{};
    five.player->moverGround = MoverGround{"elevator1", "elevator1_floor", {0.0f, 0.0f, -120.0f}, {0.0f, 0.0f, 0.0f}};

    auto &mech = five.world->mapMechanics.emplace();
    mech.fiveElevators = FiveElevators{
        0, 0,
        {
            FiveElevatorState{FiveElevatorPhase::Moving, true, true, 3250, 0, 0, -120.5f},
            FiveElevatorState{FiveElevatorPhase::FloorCheckDelay, false, false, 0, 28, 0, 0.0f},
        }};
    FiveDefconClock defcon{};
    defcon.stage = 3;
    defcon.countdownTicks = 95;
    defcon.hideawayTicks = 0;
    defcon.specialRoute = false;
    defcon.hideawayPhase = FiveHideawayPhase::WaitingPapUse;
    defcon.doorPhase = FivePackDoorPhase::OpenOccupied;
    defcon.roomOccupied = true;
    defcon.packMachineInUse = true;
    mech.fiveDefcon = defcon;

    FiveBatteries batteries{};
    batteries.installed = {"elec_trap_1", ""};
    batteries.carried = "fire_trap_2";
    batteries.covers[0] = FiveBatteryCover{FiveCoverPhase::Rotating, 840, {512.0f, -256.0f, -200.0f}, {0.0f, 90.0f, 720.0f}, 2160.0f};
    mech.fiveBatteries = batteries;

    Check(CanResumeRemainingWave(five), "Live Five elevators, occupied PaP DEFCON room, and rotating battery cover admit wave resume");
    RoundTrip(five, "mechanics_zombie_pentagon v5 round-trips elevator transit, live DEFCON/PaP room, and battery cover transitions");

    Check(EncodeCapture(five, bytes, error) && bytes.find("provider mechanics_zombie_pentagon 5") != std::string::npos,
        "Live Five mechanics upgrade mechanics_zombie_pentagon to v5");

    auto badElev = five;
    badElev.world->mapMechanics->fiveElevators->states[0].remainingMs = kFiveElevatorMoveMs + 1;
    Check(!EncodeCapture(badElev, bytes, error), "Five elevator rejects out-of-range transit duration");

    auto badCover = five;
    badCover.world->mapMechanics->fiveBatteries->covers[1] = FiveBatteryCover{FiveCoverPhase::MovingUp, 400, {0, 0, 0}, {0, 0, 0}, 0.0f};
    Check(!EncodeCapture(badCover, bytes, error), "Five battery cover transition requires an installed battery slot");

    auto legacyFive = Kino();
    legacyFive.map = "zombie_pentagon";
    legacyFive.wave->powered = 1;
    legacyFive.world->initialPower = 1;
    legacyFive.world->defconSwitches = five.world->defconSwitches;
    legacyFive.world->mapMechanics.emplace().fiveDefcon = FiveDefconClock{4, 100, 650, false};
    Check(EncodeCapture(legacyFive, bytes, error) && bytes.find("provider mechanics_zombie_pentagon 3") != std::string::npos,
        "Settled legacy Five DEFCON captures keep mechanics_zombie_pentagon v3");
}

void TestAscensionLiveMechanics()
{
    std::string bytes, error;
    auto asc = Kino();
    asc.map = "zombie_cosmodrome";
    asc.round = 6;
    asc.movementType = 1;
    asc.remainingSpawns = 0;
    asc.wave->powered = 1;
    asc.wave->ordinarySpawner = false;
    asc.wave->nextSpecialRounds[kAscensionMonkeyScheduleIndex] = 11;
    asc.world->ordinarySpawnsObserved = false;
    asc.world->ordinarySpawns.reset();
    asc.world->initialPower = 1;
    asc.player->weaponReady = false;
    asc.player->aimUnsettled = false;
    asc.player->motionUnsettled = false;
    asc.player->sprintUnsettled = false;
    asc.player->onStaticGround = false;
    asc.player->motion.reset();
    asc.player->groundPose.reset();
    asc.player->perks = {"specialty_quickrevive", "specialty_armorvest"};
    asc.player->perksDrank = 2;
    asc.player->perkOrderKnown = true;
    asc.player->quickRevive = QuickRevive{1, 1};
    asc.player->equipment = Equipment{};
    asc.wave->specialRound = SpecialRoundState{SpecialRoundKind::Monkey, SpecialRoundPhase::Active, 2, 1, 4, 2, 0, false, false, false, false, {}};
    asc.world->bossController = BossController{BossKind::Monkey, 2, 2, 6, 11, 2, 0, 1, 0, true, true, true, false, 0};

    Actor monkey;
    monkey.className = "actor_zombie_monkey_01";
    monkey.origin = {420.0f, -180.0f, 64.0f};
    monkey.health = 280;
    monkey.healthState = "alive";
    auto &monkeyRt = monkey.runtime.emplace();
    monkeyRt.spawner = ActorSpawner{"monkey_zombie_spawner", "base_entry_zone", {500.0f, -200.0f, 64.0f}};
    monkeyRt.maxHealth = 320;
    monkeyRt.speed = "sprint";
    asc.actors.push_back(monkey);

    auto &mech = asc.world->mapMechanics.emplace();
    mech.ascensionLanderCredits = 7;
    mech.ascensionMonkeyPreviousRound = 6;
    mech.ascensionLanderTransit = AscensionLanderTransit{
        AscensionLanderPhase::Cruising, 3, 1, 0x05, true, false, true, false, 0,
        4200, 0, 12, 1, 0, false,
        {100.0f, 200.0f, 520.0f}, {2.0f, 45.0f, -3.0f},
        {100.0f, 220.0f, 520.0f}, {100.0f, 180.0f, 520.0f}};
    mech.ascensionRocket = AscensionRocketState{
        AscensionRocketPhase::Crashing, 1, 2100, 15, false, false, false, false, 0,
        {800.0f, -400.0f, 2400.0f}, {15.0f, 30.0f, 5.0f},
        {0.0f, 60.0f, 0.0f}, {0.0f, -60.0f, 0.0f},
        {750.0f, -400.0f, 300.0f}, {850.0f, -400.0f, 300.0f},
        {900.0f, -400.0f, 120.0f}, {900.0f, -400.0f, 40.0f},
        {
            AscensionRocketCrashPiece{{800.0f, -400.0f, 1200.0f}, {45.0f, 90.0f, 10.0f}, {810.0f, -390.0f, 20.0f}, 1800, 2700, false},
            AscensionRocketCrashPiece{{805.0f, -395.0f, 20.0f}, {12.0f, 80.0f, 0.0f}, {805.0f, -395.0f, 20.0f}, 0, 0, true},
        }};
    mech.ascensionMonkey = AscensionMonkeyState{
        2, 18, 0,
        {
            AscensionPerkMachine{"specialty_quickrevive", 64, true, true},
            AscensionPerkMachine{"specialty_armorvest", 100, false, false},
        },
        {
            AscensionMonkeyPack{0, "specialty_quickrevive", 3, true, 0, 1500},
            AscensionMonkeyPack{1, "specialty_armorvest", 1, false, 35, 0},
        },
        {
            AscensionMonkeyActor{0, 0, "specialty_quickrevive", "attack_perk", 8, 1, false, false, true, false, {}, {}, 0, 0},
        }};

    Check(CanRestoreOrdinaryActors(asc), "Live Ascension lander flight, crashing rocket, and active monkey encounter admit actor restore");
    RoundTrip(asc, "mechanics_zombie_cosmodrome v4 round-trips live lander transit, rocket flight/crash, and Space Monkey state");
    Check(EncodeCapture(asc, bytes, error) && bytes.find("provider mechanics_zombie_cosmodrome 4") != std::string::npos,
        "Live Ascension mechanics upgrade mechanics_zombie_cosmodrome to v4");

    auto badSpot = asc;
    badSpot.world->mapMechanics->ascensionLanderTransit->riderSpot = 4;
    Check(!EncodeCapture(badSpot, bytes, error), "Ascension lander transit rejects out-of-range rider spot");

    auto badRocket = asc;
    badRocket.world->mapMechanics->ascensionLaunchComplete = true;
    Check(!EncodeCapture(badRocket, bytes, error), "Ascension active rocket state cannot coexist with settled launchComplete");

    auto badMonkeyHealth = asc;
    badMonkeyHealth.world->mapMechanics->ascensionMonkey->machines[0].monkeyHealth = 101;
    Check(!EncodeCapture(badMonkeyHealth, bytes, error), "Ascension monkey rejects machine health above 100");

    auto badMonkeyIdx = asc;
    badMonkeyIdx.world->mapMechanics->ascensionMonkey->monkeys[0].actorIndex = 1;
    Check(!EncodeCapture(badMonkeyIdx, bytes, error), "Ascension monkey rejects out-of-range actorIndex");

    auto pausedOrd = asc;
    pausedOrd.actors.clear();
    pausedOrd.remainingSpawns = 6;
    pausedOrd.wave->ordinarySpawner = true;
    pausedOrd.wave->specialRound.reset();
    pausedOrd.wave->nextSpawnTicks.reset();
    pausedOrd.world->bossController.reset();
    pausedOrd.world->mapMechanics->ascensionMonkey.reset();
    pausedOrd.world->mapMechanics->ascensionMonkeyPreviousRound = 5;
    pausedOrd.world->ordinarySpawnsObserved = true;
    auto &ordSpawns = pausedOrd.world->ordinarySpawns.emplace();
    ordSpawns.randomSeed = 12345u;
    ordSpawns.roundWaitTicks = 10u;
    ordSpawns.order = {ActorSpawner{"zombie_spawner", "zone_a", {100.0f, 0.0f, 0.0f}}};
    Check(CanResumeRemainingWave(pausedOrd), "Ascension lander-paused zero-wait ordinarySpawns admit RemainingWave resume");
    RoundTrip(pausedOrd, "Ascension lander-paused zero-wait ordinarySpawns round-trip cleanly");

    auto badZeroWaitOrd = pausedOrd;
    badZeroWaitOrd.world->mapMechanics->ascensionLanderTransit.reset();
    Check(!EncodeCapture(badZeroWaitOrd, bytes, error), "Zero-wait ordinarySpawns without active Ascension lander transit are rejected");

    auto legacyAsc = Kino();
    legacyAsc.map = "zombie_cosmodrome";
    legacyAsc.wave->powered = 1;
    legacyAsc.world->initialPower = 1;
    legacyAsc.world->mapMechanics.emplace().ascensionMonkeyPreviousRound = 3;
    legacyAsc.wave->nextSpecialRounds[kAscensionMonkeyScheduleIndex] = 8;
    Check(EncodeCapture(legacyAsc, bytes, error) && bytes.find("provider mechanics_zombie_cosmodrome 2") != std::string::npos,
        "Settled legacy Ascension captures stay on mechanics_zombie_cosmodrome v2");
}

void TestCoastLiveMechanics()
{
    auto coast = Kino();
    coast.map = "zombie_coast";
    coast.round = 6;
    coast.wave->powered = 1;
    coast.wave->enemyHealth = 650;
    coast.world->initialPower = 1;
    coast.world->progression->push_back({WorldAction::Power, "use_elec_switch"});
    coast.world->bossController = BossController{BossKind::Director, 0, 0, 0, 0, 0, 1, false, false, true};
    auto &mech = coast.world->mapMechanics.emplace();
    mech.coastStairs = {CoastStair{"buyable_stairs_1", {200.0f, -100.0f, 32.0f}}};
    mech.coastZiplines = {CoastZipline{"zipline_test1", {-500.0f, 120.0f, 240.0f}, true}};
    mech.coastWaterFreezeRatio = 0.25f;
    mech.coastFlinger = CoastFlingerClock{0, 0};
    mech.coastPapLive = CoastPapLive{
        CoastPapPhase::Active, 1, 0, 1850, 0, {120.0f, -800.0f, 10.0f}, {0.0f, 45.0f, 0.0f},
        true, {120.0f, -800.0f, -190.0f}, 0};
    mech.coastEnvironment = CoastEnvironment{true, 4, 1, 60, 12500, true, false};
    mech.coastDirector = CoastDirectorState{
        CoastDirectorPhase::Active, {320.0f, -450.0f, 18.0f}, {0.0f, 110.0f, 0.0f},
        95000, 250000, "damage_one", true, true, false, false, false,
        0, 3200, 12000, 0, 0, 8, 25, true, true};
    auto &dirActor = coast.actors.emplace_back();
    dirActor.className = "actor_zombie_director_romero";
    dirActor.origin = mech.coastDirector->origin;
    dirActor.angles = mech.coastDirector->angles;
    dirActor.health = 1000000;
    dirActor.damageTaken = 95000;
    dirActor.damageLimit = 250000;
    dirActor.healthState = "damage_one";

    Check(CanResumeRemainingWave(coast), "Active Coast mechanics with George actor admit RemainingWave resume");
    RoundTrip(coast, "mechanics_zombie_coast v6 round-trips PaP live, environment, stairs, ziplines, and George state");
    std::string bytes, error;
    Check(EncodeCapture(coast, bytes, error) && bytes.find("provider mechanics_zombie_coast 6") != std::string::npos,
        "Live Coast mechanics upgrade mechanics_zombie_coast to v6");

    auto riding = coast;
    riding.movementType = 1;
    riding.player->onStaticGround = false;
    riding.player->groundPose.reset();
    riding.world->mapMechanics->coastZiplineRide = CoastZiplineRide{
        "zipline_test1", CoastZiplinePhase::Riding, {-220.0f, 40.0f, 190.0f}, {0.0f, 90.0f, 0.0f},
        true, false, true, 0};
    Check(CanResumeRemainingWave(riding) && !CanLoadCapture(riding, RestoreMode::Player),
        "Active Coast zipline ride admits RemainingWave while gating Player-only load");
    RoundTrip(riding, "CoastZiplineRide round-trips in mechanics_zombie_coast v6");

    auto flung = coast;
    flung.movementType = 1;
    flung.player->onStaticGround = false;
    flung.player->groundPose.reset();
    flung.world->mapMechanics->coastFlingerActive = CoastFlingerActive{
        CoastFlingerPhase::HoldingOpen, 22, 0, -45.0f, true, false,
        {100.0f, -200.0f, 40.0f}, {200.0f, 400.0f, 650.0f}, {450.0f, 800.0f, 120.0f}};
    Check(CanResumeRemainingWave(flung) && !CanLoadCapture(flung, RestoreMode::Player),
        "Active Coast flinger launch admits RemainingWave");
    RoundTrip(flung, "CoastFlingerActive round-trips in mechanics_zombie_coast v6");

    auto frozenWater = coast;
    frozenWater.player->motion = PlayerMotion{};
    frozenWater.player->motion->waterLevel = 1;
    frozenWater.world->mapMechanics->coastEnvironment->playerFrozen = true;
    frozenWater.world->mapMechanics->coastEnvironment->playerWaterMs = kCoastWaterFreezeMs + 100;
    RoundTrip(frozenWater, "Frozen Coast water player state round-trips cleanly");

    auto withZombie = coast;
    Actor za{};
    za.className = "actor_zombie_coast_soldier";
    za.origin = {100.0f, 50.0f, 16.0f};
    za.angles = {0.0f, 0.0f, 0.0f};
    za.health = 650;
    za.runtime = ActorRuntime{withZombie.world->ordinarySpawns->order.front(), 650, "sprint", {}, {}, {}};
    za.runtime->motion.emplace();
    za.runtime->motion->targetsPlayer = true;
    za.runtime->motion->pursuit = ActorPursuit{1, 1000};
    withZombie.actors.push_back(za);
    Check(CanRestoreOrdinaryActors(withZombie),
        "Coast ordinary zombies plus George Romero actor admit RemainingWave actor restore");
    RoundTrip(withZombie, "Coast mixed George + ordinary zombie actor list round-trips");

    auto badBothPap = coast;
    badBothPap.world->mapMechanics->coastPapSearchTicks = 2100;
    Check(!EncodeCapture(badBothPap, bytes, error), "CoastPapLive cannot coexist with coastPapSearchTicks");

    auto badDirHealth = coast;
    badDirHealth.world->mapMechanics->coastDirector->healthState = "enraged";
    Check(!EncodeCapture(badDirHealth, bytes, error), "CoastDirector rejects invalid healthState");

    auto badPond = coast;
    badPond.world->mapMechanics->coastPapLive->pond = 3;
    Check(!EncodeCapture(badPond, bytes, error), "CoastPapLive rejects out-of-range pond index");
}

void TestCoastEggQuest()
{
    auto coast = Kino();
    coast.map = "zombie_coast";
    coast.wave->powered = 1;
    coast.world->initialPower = 1;
    coast.world->progression->push_back({WorldAction::Power, "use_elec_switch"});
    auto &mech = coast.world->mapMechanics.emplace();
    mech.coastWaterFreezeRatio = 0.45f;
    mech.coastEnvironment = CoastEnvironment{};

    auto &ce = mech.coastEgg.emplace();
    ce.phase = CoastEggPhase::SacrificeClimb;
    ce.introLinesPlayed = 3;
    ce.fuseSpotIndex = 1;
    ce.generatorMask = 0xF;
    ce.wheelSpot = 4;
    ce.portLeverSpot = 2;
    ce.starboardLeverSpot = 3;
    ce.subSurfaced = true;
    ce.climbRemainingMs = 14250;
    ce.sacrificeEssance = 3500;
    ce.sacrificeAccepted = false;
    ce.sacrificeOrigin = {-400.0f, 1200.0f, 640.0f};
    ce.persistentUnlocked = true;
    Check(CanResumeRemainingWave(coast), "Active Solo CotD Stand-in quest state admits RemainingWave");
    RoundTrip(coast, "CoastEggState Solo sacrifice climb round-trips in mechanics_zombie_coast v6");

    std::string bytes, error;
    auto soloDone = coast;
    soloDone.world->mapMechanics->coastEgg = CoastEggState{};
    soloDone.world->mapMechanics->coastEgg->phase = CoastEggPhase::Complete;
    soloDone.world->mapMechanics->coastEgg->generatorMask = 0xF;
    soloDone.world->mapMechanics->coastEgg->subSurfaced = true;
    soloDone.world->mapMechanics->coastEgg->rewardDropped = true;
    soloDone.world->mapMechanics->coastEgg->persistentUnlocked = true;
    RoundTrip(soloDone, "CoastEggState Solo Complete round-trips cleanly");

    auto badBothCarried = coast;
    badBothCarried.world->mapMechanics->coastEgg->fuseCarried = true;
    badBothCarried.world->mapMechanics->coastEgg->vrilCarried = true;
    Check(!EncodeCapture(badBothCarried, bytes, error), "CoastEgg rejects carrying multiple quest items simultaneously");

    auto badWheel = coast;
    badWheel.world->mapMechanics->coastEgg->wheelSpot = 6;
    Check(!EncodeCapture(badWheel, bytes, error), "CoastEgg rejects out-of-range wheel spot");
}

void TestShangLiveMechanics()
{
    auto shang = Kino();
    shang.map = "zombie_temple";
    shang.wave->powered = 1;
    shang.world->initialPower = 0;
    shang.world->shangSwitchMask = 3;
    shang.world->progression->push_back({WorldAction::Power, "power_trigger_left"});
    shang.world->progression->push_back({WorldAction::Power, "power_trigger_right"});
    auto &mech = shang.world->mapMechanics.emplace();
    mech.shangPerkLayout = ShangPerkLayout{{
        "specialty_armorvest", "specialty_longersprint", "specialty_flakjacket",
        "specialty_deadshot", "specialty_fastreload", "specialty_rof",
    }};
    mech.shangPowerCircuit = ShangPowerCircuit{true, true, true, true, true, true, true, 0, 0, 0};
    mech.shangPapLive = ShangPapLive{
        ShangPapPhase::Warning, 45, 0b1111, {1, 2, 3, 4}, 0b1111, true, false, true, false, false, 56250
    };
    mech.shangMinecart = ShangMinecart{
        ShangMinecartPhase::Returning, true, true, false, false, 80, {120.0f, -340.0f, 64.0f},
        {0.0f, 90.0f, 0.0f}, true, false, true
    };
    auto &wt = mech.shangWaterAndTraps.emplace();
    wt.waterslideOpen = true;
    wt.geysers[0] = ShangGeyserState{"start_geyser", true, true, 120, false, false, {}, {}, 0};
    wt.geysers[1] = ShangGeyserState{"minecart_geyser", true, false, 0, false, false, {}, {}, 0};
    wt.maze = ShangMazeState{true, 5, 2, 0, 12, 140, 0, 0x0555u, 0x00AAu, false};
    wt.activeSpearTraps = {ShangSpearTrap{{300.0f, 120.0f, 16.0f}, 1, true, 25}};
    wt.waterfallActive = true;
    wt.waterfallRemainingTicks = 75;
    wt.waterfallSwitchMs = 0;
    auto &se = mech.shangEncounters.emplace();
    se.nextNapalmSpawnRound = 6;
    se.zombiesLeftBeforeNapalmSpawn = 8;
    se.nextSonicSpawnRound = 5;
    se.zombiesLeftBeforeSonicSpawn = 4;
    se.specialZombieSpawnedThisRound = true;
    se.globalSonicScreamCooldownMs = 4500;
    se.nextMonkeyStealRound = 2;
    se.monkeyEscapeCount = 3;
    se.monkeyEscapeWithPowerupCount = 1;
    se.napalm = ShangNapalmLive{{100.0f, 200.0f, 0.0f}, {0.0f, 45.0f, 0.0f}, 900, 1200, false, true, 2500, 0, false};
    se.sonic = ShangSonicLive{{-220.0f, 80.0f, 16.0f}, {0.0f, 180.0f, 0.0f}, 375, 375, 5000};
    se.monkeys = {ShangMonkeyLive{
        {50.0f, -90.0f, 8.0f}, {0.0f, 270.0f, 0.0f}, 100, ShangMonkeyPhase::Carrying,
        45000, 0, "full_ammo", 1, 12, true
    }};
    se.firePatches = {ShangFirePatch{{110.0f, 210.0f, 0.0f}, 240, 80}};

    Actor napalmSummary{};
    napalmSummary.className = "actor_zombie_napalm";
    napalmSummary.health = 900;
    napalmSummary.origin = se.napalm->origin;
    napalmSummary.angles = se.napalm->angles;
    Actor sonicSummary{};
    sonicSummary.className = "actor_zombie_sonic";
    sonicSummary.health = 375;
    sonicSummary.origin = se.sonic->origin;
    sonicSummary.angles = se.sonic->angles;
    Actor monkeySummary{};
    monkeySummary.className = "actor_zombie_monkey_stealer";
    monkeySummary.health = 100;
    monkeySummary.origin = se.monkeys[0].origin;
    monkeySummary.angles = se.monkeys[0].angles;
    shang.actors = {napalmSummary, sonicSummary, monkeySummary};
    Check(CanResumeRemainingWave(shang), "Shangri-La special-only encounters admit RemainingWave");
    RoundTrip(shang, "Shangri-La live mechanics and special encounters round-trip in mechanics_zombie_temple v4");

    auto withOrdinary = shang;
    Actor viet = Kino().actors.empty() ? Actor{} : Actor{};
    viet.className = "actor_zombie_viet";
    viet.health = *shang.wave->enemyHealth;
    viet.origin = {10.0f, 20.0f, 0.0f};
    auto &rt = viet.runtime.emplace();
    rt.maxHealth = *shang.wave->enemyHealth;
    rt.speed = "run";
    rt.spawner = ActorSpawner{"main_zombie_spawner", "", {0.0f, 0.0f, 0.0f}};
    withOrdinary.actors.push_back(viet);
    Check(CanRestoreOrdinaryActors(withOrdinary), "Shangri-La ordinary actor_zombie_viet + special actors admit OrdinaryActorRestore");

    std::string bytes, error;
    auto missingEncounters = shang;
    missingEncounters.world->mapMechanics->shangEncounters.reset();
    Check(!CanResumeRemainingWave(missingEncounters), "Shangri-La RemainingWave rejects missing shangEncounters");

    auto badBothPap = shang;
    badBothPap.world->mapMechanics->shangPapIdle = ShangPapIdle{{1, 2, 3, 4}, {1, 1, 1, 1}};
    Check(!EncodeCapture(badBothPap, bytes, error), "Shangri-La rejects simultaneous shangPapIdle and shangPapLive");

    auto badPerkDup = shang;
    badPerkDup.world->mapMechanics->shangPerkLayout->slotPerks[1] = "specialty_armorvest";
    Check(!EncodeCapture(badPerkDup, bytes, error), "ShangPerkLayout rejects duplicate perk assignments");

    auto ridingMinecart = shang;
    ridingMinecart.movementType = 1;
    ridingMinecart.player->weaponReady = false;
    ridingMinecart.world->mapMechanics->shangMinecart->playerRiding = true;
    Check(!CanLoadCapture(ridingMinecart, RestoreMode::Player) && CanResumeRemainingWave(ridingMinecart),
        "Shangri-La linked minecart ride gates Player mode while admitting RemainingWave");
}

void TestLiveWorldEntities()
{
    std::string bytes, error;
    auto base = Kino();
    Check(EncodeCapture(base, bytes, error) && bytes.find("provider world_runtime 14") == std::string::npos,
        "Captures without v14 live world entities stay below world_runtime v14");

    auto live = Kino();
    live.world->liveOrdnance = {
        LiveOrdnance{
            LiveOrdnanceKind::Grenade, "frag_grenade_zm", {10.0f, -20.0f, 32.0f}, {0.0f, 90.0f, 0.0f},
            {120.0f, 0.0f, 60.0f}, 3200, 0, true, false, false, 0, 0},
        LiveOrdnance{
            LiveOrdnanceKind::MonkeyBomb, "zombie_cymbal_monkey", {-45.0f, 15.0f, 16.0f}, {0.0f, 180.0f, 0.0f},
            {}, 6500, 1, true, true, true, 0, 0},
        LiveOrdnance{
            LiveOrdnanceKind::GerschDevice, "zombie_black_hole_bomb", {80.0f, 40.0f, 24.0f}, {0.0f, 0.0f, 0.0f},
            {}, 4800, 0, true, true, true, 0, 0},
        LiveOrdnance{
            LiveOrdnanceKind::MatryoshkaDoll, "zombie_nesting_dolls", {12.0f, 8.0f, 20.0f}, {0.0f, 45.0f, 0.0f},
            {90.0f, 45.0f, 10.0f}, 900, 0, true, false, false, 3, 250},
        LiveOrdnance{
            LiveOrdnanceKind::QuantumBomb, "zombie_quantum_bomb", {-120.0f, 64.0f, 16.0f}, {0.0f, 270.0f, 0.0f},
            {}, 2100, 0, true, true, false, 0, 0},
        LiveOrdnance{
            LiveOrdnanceKind::Projectile, "ray_gun_upgraded_zm", {200.0f, -10.0f, 48.0f}, {0.0f, 15.0f, 0.0f},
            {900.0f, 250.0f, 0.0f}, 1800, 0, false, false, false, 0, 0},
    };
    live.world->activePackAPunch = ActivePackAPunch{
        PackAPunchPhase::Offering, "m1911_zm", "m1911_upgraded_zm", {300.0f, -500.0f, 320.0f}, 11500, true};
    live.world->activeBlockers = {
        ActiveBlocker{ActiveBlockerKind::Door, "foyer_to_theater_door", 850, true},
        ActiveBlocker{ActiveBlockerKind::Debris, "stage_debris_01", 600, true},
        ActiveBlocker{ActiveBlockerKind::Airlock, "airlock_tunnel_door", 1200, true},
    };

    Check(CanResumeRemainingWave(live), "Capture with live ordnance, active PaP, and active blockers admits RemainingWave");
    RoundTrip(live, "world_runtime v14 round-trips LiveOrdnance, ActivePackAPunch, and ActiveBlocker");
    Check(EncodeCapture(live, bytes, error) && bytes.find("provider world_runtime 14") != std::string::npos,
        "Live world entities upgrade world_runtime to v14");

    auto badOrdWeapon = live;
    badOrdWeapon.world->liveOrdnance[0].weapon.clear();
    Check(!EncodeCapture(badOrdWeapon, bytes, error), "LiveOrdnance rejects empty weapon name");

    auto badOrdMs = live;
    badOrdMs.world->liveOrdnance[0].remainingMs = 60001;
    Check(!EncodeCapture(badOrdMs, bytes, error), "LiveOrdnance rejects remainingMs above 60000");

    auto tooManyOrd = live;
    tooManyOrd.world->liveOrdnance.resize(kMaximumLiveOrdnance + 1, live.world->liveOrdnance[0]);
    Check(!EncodeCapture(tooManyOrd, bytes, error), "LiveOrdnance rejects exceeding kMaximumLiveOrdnance");

    auto badPapMs = live;
    badPapMs.world->activePackAPunch->remainingMs = kPackAPunchTimeoutMs + 1;
    Check(!EncodeCapture(badPapMs, bytes, error), "ActivePackAPunch rejects remainingMs above kPackAPunchTimeoutMs");

    auto badPapWeapon = live;
    badPapWeapon.world->activePackAPunch->upgradeWeapon.clear();
    Check(!EncodeCapture(badPapWeapon, bytes, error), "ActivePackAPunch rejects empty upgradeWeapon");

    auto tooManyBlockers = live;
    tooManyBlockers.world->activeBlockers.resize(kMaximumActiveBlockers + 1, live.world->activeBlockers[0]);
    Check(!EncodeCapture(tooManyBlockers, bytes, error), "ActiveBlocker rejects exceeding kMaximumActiveBlockers");
}

void TestAscensionSoloCasimir()
{
    std::string bytes, error;
    auto asc = Kino();
    asc.map = "zombie_cosmodrome";
    asc.round = 5;
    asc.remainingSpawns = 6;
    asc.wave->powered = 1;
    asc.world->initialPower = 1;
    auto &mech = asc.world->mapMechanics.emplace();
    mech.ascensionLanderCredits = 4;

    mech.ascensionCasimir = AscensionCasimirState{
        AscensionCasimirPhase::Teleporting, 3200, {-912.0f, 1384.0f, 40.0f}, {0.0f, 90.0f, 0.0f}, false, false};
    RoundTrip(asc, "mechanics_zombie_cosmodrome v5 round-trips AscensionCasimirState Teleporting");
    Check(EncodeCapture(asc, bytes, error)
            && bytes.find("provider mechanics_zombie_cosmodrome 5") != std::string::npos,
        "AscensionCasimirState upgrades mechanics_zombie_cosmodrome to v5");

    mech.ascensionCasimir = AscensionCasimirState{
        AscensionCasimirPhase::TargetTeleported, 0, {-960.0f, 1420.0f, 112.0f}, {0.0f, 180.0f, 0.0f}, false, false};
    RoundTrip(asc, "mechanics_zombie_cosmodrome v5 round-trips TargetTeleported");

    mech.ascensionCasimir = AscensionCasimirState{
        AscensionCasimirPhase::ReroutedPower, 0, {-960.0f, 1420.0f, 112.0f}, {0.0f, 180.0f, 0.0f}, true, true};
    RoundTrip(asc, "mechanics_zombie_cosmodrome v5 round-trips ReroutedPower with light and monkey buttons");

    auto badZeroMs = asc;
    badZeroMs.world->mapMechanics->ascensionCasimir = AscensionCasimirState{
        AscensionCasimirPhase::Teleporting, 0, {}, {}, false, false};
    Check(!EncodeCapture(badZeroMs, bytes, error), "AscensionCasimir Teleporting rejects remainingMs == 0");

    auto badOverflowMs = asc;
    badOverflowMs.world->mapMechanics->ascensionCasimir = AscensionCasimirState{
        AscensionCasimirPhase::Teleporting, kAscensionCasimirTeleportMs + 1, {}, {}, false, false};
    Check(!EncodeCapture(badOverflowMs, bytes, error),
        "AscensionCasimir Teleporting rejects remainingMs above kAscensionCasimirTeleportMs");

    auto badTargetMs = asc;
    badTargetMs.world->mapMechanics->ascensionCasimir = AscensionCasimirState{
        AscensionCasimirPhase::TargetTeleported, 500, {}, {}, false, false};
    Check(!EncodeCapture(badTargetMs, bytes, error), "AscensionCasimir TargetTeleported rejects non-zero remainingMs");

    auto badEarlyLight = asc;
    badEarlyLight.world->mapMechanics->ascensionCasimir = AscensionCasimirState{
        AscensionCasimirPhase::TargetTeleported, 0, {}, {}, true, false};
    Check(!EncodeCapture(badEarlyLight, bytes, error), "AscensionCasimir rejects lightActive before ReroutedPower");

    auto badEarlyButtons = asc;
    badEarlyButtons.world->mapMechanics->ascensionCasimir = AscensionCasimirState{
        AscensionCasimirPhase::TargetTeleported, 0, {}, {}, false, true};
    Check(!EncodeCapture(badEarlyButtons, bytes, error),
        "AscensionCasimir rejects monkeyButtonsRevealed before ReroutedPower");
}

void TestMoonLiveMechanics()
{
    auto moon = Kino();
    moon.map = "zombie_moon";
    moon.round = 4;
    moon.remainingSpawns = 8;
    moon.wave->powered = 1;
    moon.origin = {120.0f, -40.0f, 12.0f};
    moon.player->moonEnvironment = MoonPlayerEnvironment{true, true, true};
    moon.world->initialPower = 1;
    moon.world->ordinarySpawns->speedUp.reset();
    auto &world = *moon.world;
    auto &mech = world.mapMechanics.emplace();
    MoonCoreState core{};
    core.onMoon = true;
    core.everBeenOnMoon = true;
    core.firstTeleporterUsed = true;
    core.nmlLastRound = 4;
    core.prevRoundZombies = 3;
    core.lastPerkIndex = 1;
    core.teleporterToNmlGateOpen = false;
    core.teleporterCooldownRemainingMs = 45000u;
    core.hasHackerPickupOrigin = true;
    core.hackerPickupOrigin = {-320.0f, 140.0f, 8.0f};
    core.malfunctioningPadMask = 2u;
    mech.moonCore = core;

    MoonHazardState hazards{};
    hazards.brokenGlassMask = 5u;
    hazards.breachedAudioZoneMask = 0x13u;
    hazards.diggers[0] = {MoonDiggerPhase::Digging, true, true, false, false, 0u, {10.0f, 20.0f, 30.0f}};
    hazards.diggers[1] = {MoonDiggerPhase::Idle, false, false, false, true, 0u, {40.0f, 50.0f, 60.0f}};
    hazards.diggers[2] = {MoonDiggerPhase::Moving, true, false, false, false, 90000u, {70.0f, 80.0f, 90.0f}};
    hazards.diggerMoving = true;
    mech.moonHazards = hazards;

    mech.moonAstronaut = MoonAstronautLive{{220.0f, -80.0f, 16.0f}, {0.0f, 90.0f, 0.0f}, 900, 1400, 500u};

    MoonSoloQuestState sq{};
    sq.ss1Done = true;
    sq.oscButtonsFree = true;
    sq.oscReleaseComplete = true;
    sq.oscTermsHacked = 4u;
    sq.be1Started = true;
    sq.be1Complete = true;
    sq.beOrigin = {500.0f, 120.0f, 64.0f};
    sq.firstTanksCharged = true;
    sq.samSwitchThrown = true;
    sq.firstTanksDrained = true;
    sq.samRevealed = true;
    sq.platesPhase = 3u;
    sq.wirePhase = 2u;
    sq.datalogsCompleted = 4u;
    sq.carryingDatalog = true;
    mech.moonSoloQuest = sq;

    auto &audio = world.mapAudio.emplace();
    audio.meteors = OneShotProgress{2, {Vector{0.0f, 0.0f, 0.0f}, Vector{1.0f, 0.0f, 0.0f}}};
    audio.radios = OneShotProgress{3, {Vector{0.0f, 0.0f, 0.0f}, Vector{1.0f, 0.0f, 0.0f}, Vector{2.0f, 0.0f, 0.0f}}};
    audio.moonEightBitMask = 5u;

    Check(CanResumeRemainingWave(moon), "MoonLive admits RemainingWave");
    Check(CanRestartWave(moon), "MoonLive admits RestartWave");
    Check(CanRestoreWorld(moon), "MoonLive admits World");
    Check(!CanRestoreOrdinaryActors(moon), "MoonLive without ordinary actors uses RemainingWave instead of OrdinaryActors");
    Check(CanRestorePlayer(moon, true), "MoonLive admits powered Moon with allowPoweredMoon=true");
    Check(!CanRestorePlayer(moon), "MoonLive keeps 1-arg CanRestorePlayer rejecting powered Moon");

    auto moonWithActors = moon;
    Actor quad{};
    quad.className = "actor_zombie_moon_quad";
    quad.health = static_cast<int>(*moon.wave->enemyHealth * 0.75f);
    quad.origin = {100.0f, -20.0f, 12.0f};
    auto &qrt = quad.runtime.emplace();
    qrt.maxHealth = quad.health;
    qrt.speed = "run";
    qrt.spawner = ActorSpawner{"moon_quad_spawner", "", {0.0f, 0.0f, 0.0f}};
    Actor astro{};
    astro.className = "actor_zombie_moon_zombie_astronaut";
    astro.health = 900;
    astro.origin = core.hackerPickupOrigin;
    astro.angles = {0.0f, 90.0f, 0.0f};
    moonWithActors.actors = {quad, astro};
    Check(CanRestoreOrdinaryActors(moonWithActors),
        "MoonLive admits OrdinaryActors with actor_zombie_moon_quad and live Astronaut");
    RoundTrip(moonWithActors, "MoonLive with live Astronaut and phased Nova Crawler roundtrips cleanly");

    std::string bytes, error;
    Check(EncodeCapture(moon, bytes, error)
            && bytes.find("provider mechanics_zombie_moon 2") != std::string::npos
            && bytes.find("provider audio_zombie_moon 4") != std::string::npos,
        "MoonLive encodes mechanics_zombie_moon v2 and audio_zombie_moon v4");
    RoundTrip(moon, "MoonLive roundtrips identically");

    auto badBiodomeBlock = moon;
    badBiodomeBlock.world->mapMechanics->moonHazards->diggers[2].blocked = true;
    Check(!EncodeCapture(badBiodomeBlock, bytes, error), "Moon rejects biodome blocked");

    auto badPlates = moon;
    badPlates.world->mapMechanics->moonSoloQuest->platesPhase = 4u;
    Check(!EncodeCapture(badPlates, bytes, error), "Moon rejects invalid platesPhase");

    auto badWire = moon;
    badWire.world->mapMechanics->moonSoloQuest->wirePhase = 3u;
    Check(!EncodeCapture(badWire, bytes, error), "Moon rejects invalid wirePhase");

    auto badEightBit = moon;
    badEightBit.world->mapAudio->moonEightBitMask = 8u;
    Check(!EncodeCapture(badEightBit, bytes, error), "Moon rejects invalid moonEightBitMask");

    auto badDatalogs = moon;
    badDatalogs.world->mapMechanics->moonSoloQuest->datalogsCompleted = 7u;
    Check(!EncodeCapture(badDatalogs, bytes, error), "Moon rejects datalogs > 6");
}

void TestDeleteSlot(const std::filesystem::path &root)
{
    const auto base = root / "delete-slot-tests";
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::string error;

    // 1. Valid two-bank slot with thumbnails -> DeleteSlot clears both banks & thumbs.
    Thumbnail thumb{};
    thumb.fill(0x5au);
    SlotRevision rev1{}, rev2{};
    auto saved = Kino();
    Check(WriteSlot(base, 1, saved, false, error, {}, &rev1, &thumb), "DeleteSlot test writes gen 1");
    saved.round = 5;
    Check(WriteSlot(base, 1, saved, true, error, rev1, &rev2, &thumb), "DeleteSlot test writes gen 2");
    Check(ReadSlot(base, "zombie_theater", 1, false).state == SlotState::Valid
            && ReadSlot(base, "zombie_theater", 1, true).state == SlotState::Valid
            && ReadSlotThumbnail(base, "zombie_theater", 1, rev2) != nullptr,
        "DeleteSlot test verifies two banks and thumbnail exist before deletion");
    Check(DeleteSlot(base, "zombie_theater", 1, error) && error.empty(), "DeleteSlot removes two-bank valid slot");
    Check(ReadSlot(base, "zombie_theater", 1, false).state == SlotState::Empty
            && ReadSlot(base, "zombie_theater", 1, true).state == SlotState::Empty
            && ReadSlotThumbnail(base, "zombie_theater", 1, rev1) == nullptr
            && ReadSlotThumbnail(base, "zombie_theater", 1, rev2) == nullptr,
        "DeleteSlot leaves both banks and thumbnails empty");

    // 2. Recovered slot (one bank corrupted) -> DeleteSlot clears completely.
    SlotRevision rec1{}, rec2{};
    saved.round = 6;
    Check(WriteSlot(base, 2, saved, false, error, {}, &rec1, &thumb), "DeleteSlot writes gen 1 for recovered slot");
    saved.round = 7;
    Check(WriteSlot(base, 2, saved, true, error, rec1, &rec2, &thumb), "DeleteSlot writes gen 2 for recovered slot");
    {
        std::ofstream corrupt(base / "zombie_theater" / "slot-2.1.zmsnapshot", std::ios::binary | std::ios::trunc);
        corrupt << "corrupted-bank";
    }
    const auto recSlot = ReadSlot(base, "zombie_theater", 2, false);
    Check(recSlot.state == SlotState::Valid && recSlot.recovered, "DeleteSlot test sees recovered slot");
    Check(DeleteSlot(base, "zombie_theater", 2, error) && ReadSlot(base, "zombie_theater", 2, false).state == SlotState::Empty,
        "DeleteSlot removes recovered slot");

    // 3. Unreadable slot (both banks corrupted) + .pending temp files -> DeleteSlot clears all files.
    std::filesystem::create_directories(base / "zombie_theater", ec);
    for (const char *name : {"slot-3.0.zmsnapshot", "slot-3.1.zmsnapshot", "slot-3.0.zmsnapshot.pending",
                             "slot-3.0.zmthumb", "slot-3.0.zmthumb.pending"})
    {
        std::ofstream f(base / "zombie_theater" / name, std::ios::binary | std::ios::trunc);
        f << "junk";
    }
    Check(ReadSlot(base, "zombie_theater", 3, false).state == SlotState::Unreadable,
        "DeleteSlot test sees unreadable slot");
    Check(DeleteSlot(base, "zombie_theater", 3, error) && ReadSlot(base, "zombie_theater", 3, false).state == SlotState::Empty
            && !std::filesystem::exists(base / "zombie_theater" / "slot-3.0.zmsnapshot.pending")
            && !std::filesystem::exists(base / "zombie_theater" / "slot-3.0.zmthumb.pending"),
        "DeleteSlot removes unreadable slot and pending temp files");

    // 4. Deleting already-empty slot succeeds; invalid map or slot fails.
    Check(DeleteSlot(base, "zombie_theater", 10, error), "DeleteSlot succeeds on empty slot");
    Check(!DeleteSlot(base, "not_a_map", 1, error) && !DeleteSlot(base, "zombie_theater", 0, error)
            && !DeleteSlot(base, "zombie_theater", kSlots + 1, error),
        "DeleteSlot rejects invalid map and out-of-range slots");
    std::filesystem::remove_all(base, ec);
}

} // namespace
int main(int argc, char **argv) try
{
    TestOrdinaryRoundAdmission();
    TestLiveDropAdmission();
    TestOneShotAudioProgress();
    TestSumpfAudioProgress();
    TestTrapAdmission();
    TestMixedDerRieseRound();
    TestInjuryContinuation();
    TestPoweredKino();
    TestVerrucktPowerDoor();
    TestCoastPapSearch();
    TestNachtBarrelBurn();
    TestSumpfPeter();
    TestAscensionMonkeySchedule();
    TestSoloRevive();
    TestReloadHands();
    TestWindowCoverage();
    TestWindowExactWaveAdmission();
    TestBackingPanels();
    TestWallBuySlide();
    TestBatch3WindowsAndWallBuys();
    TestPlayerControlState();
    TestWeaponCycles();
    TestWeaponRecovery();
    TestDualWieldFire();
    TestActorMotion();
    TestActorRouteAndFacing();
    TestActorAppearance();
    TestPlayerMotion();
    TestMoonPlayerEnvironment();
    TestWaterMotion();
    TestMapDropsWeaponPowerupAndLastStand();
    TestBoxesAndCustomTraps();
    TestArchivedFormats();
    TestFlyingMinesAdmission();
    TestBatch4WorldDependencies();
    TestCommonAudioAndEasterEggs();
    TestFactoryTeleportAndFlytrapAudio();
    TestActorBodiesPoiAndQuads();
    TestKinoActiveMechanicsAndTeleporter();
    TestExtendedWeaponActionsAndMapItems();
    TestWaveTransitionsSpecialRoundsBosses();
    TestFiveLiveMechanics();
    TestAscensionLiveMechanics();
    TestCoastLiveMechanics();
    TestCoastEggQuest();
    TestShangLiveMechanics();
    TestLiveWorldEntities();
    TestAscensionSoloCasimir();
    TestMoonLiveMechanics();
    if (argc == 2)
    {
        TestSlotPublication(argv[1]);
        TestDeleteSlot(argv[1]);
    }
    return 0;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
