#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zmsaver {
constexpr unsigned kSlots = 10;
constexpr unsigned kMaximumActors = 32;
constexpr unsigned kMaximumWeapons = 15;
constexpr unsigned kMaximumBlockers = 128;
constexpr unsigned kMaximumWindows = 96;
constexpr unsigned kMaximumBoards = 24;
constexpr unsigned kMaximumChests = 16;
constexpr unsigned kMaximumLiveDrops = 8;
constexpr unsigned kMaximumCoolingTraps = 16;
constexpr unsigned kMaximumBlades = 16;
constexpr unsigned kMaximumPlantedMines = 15;
constexpr unsigned kMaximumNachtBarrels = 32;
constexpr unsigned kAsylumTrapTicks = 500;
constexpr unsigned kAsylumTrapStartupTicks = 12;
constexpr unsigned kSumpfElectricActiveTicks = 500;
constexpr unsigned kSumpfElectricStartupTicks = 12;
constexpr unsigned kSumpfElectricCooldownTicks = 1800;
constexpr unsigned kSumpfFloggerActiveTicks = 600;
constexpr unsigned kSumpfFloggerRampUpTicks = 10;
constexpr unsigned kSumpfFloggerCooldownTicks = 900;
constexpr unsigned kTrapSwitchMoveMs = 500;
constexpr unsigned kWaterfallSwitchMoveMs = 750;
constexpr unsigned kBoxOfferTicks = 240;
constexpr unsigned kBoxCloseTicks = 60;
constexpr unsigned kBoxLidMoveMs = 500;
constexpr unsigned kBoxDespawnMoveMs = 12000;

constexpr bool MapHasAutoTurret(std::string_view map)
{
    return map == "zombie_theater" || map == "zombie_cosmodrome";
}

constexpr unsigned BoxSpinWaitLimit(unsigned spinIndex)
{
    return spinIndex < 20 ? 1u : spinIndex < 30 ? 2u : spinIndex < 35 ? 4u : spinIndex < 38 ? 6u : 2u;
}

using Vector = std::array<float, 3>;

struct Weapon {
    std::string name;
    int clip = 0;
    int reserve = 0;
    int alternateClip = 0;
    int alternateReserve = 0;
    unsigned model = 0;
    unsigned camo = 0;
    unsigned lens = 0;
    unsigned reticle = 0;
    unsigned reticleColor = 0;
    bool needsRechamber = false;
    bool operator==(const Weapon &) const = default;
};

struct ActorSpawner {
    std::string name;
    std::string target;
    Vector origin{};
    bool operator==(const ActorSpawner &) const = default;
};

constexpr unsigned kMaximumOrdinarySpawners = 512;
constexpr unsigned kSpawnCapacityPollTicks = 2;
constexpr unsigned kSpawnNetworkWaitTicks = 2;
constexpr unsigned kRoundPollTicks = 20;
constexpr unsigned kSpeedUpCountPollTicks = 40;
constexpr unsigned kSpeedUpRosterPollTicks = 10;
constexpr unsigned kSalePollTicks = 2;

std::optional<int> StockLateRoundHealth(int round);

enum class SpeedUpPhase : unsigned { Finished, Count, Roster };

struct SpeedUp {
    SpeedUpPhase phase = SpeedUpPhase::Finished;
    unsigned remainingTicks = 0;
    bool operator==(const SpeedUp &) const = default;
};

struct MixedRound {
    int dogRoundCount = 0;
    int dogHealth = 0;
    bool dogClips = false;
    std::optional<int> huntedBy;
    bool operator==(const MixedRound &) const = default;
};

bool IsValidMixedRound(const MixedRound &mixed, int round);

struct OrdinarySpawns {
    std::uint32_t randomSeed = 0;
    unsigned count = 0;
    unsigned mixed = 0;
    unsigned capacityPollTicks = 0;
    unsigned networkWaitTicks = 0;
    unsigned roundWaitTicks = 0;
    std::optional<ActorSpawner> previous;
    std::vector<ActorSpawner> order;
    std::optional<SpeedUp> speedUp;
    bool unmixedLateRound = false;
    std::optional<MixedRound> mixedRound;
    bool operator==(const OrdinarySpawns &) const = default;
};

constexpr unsigned kActorFailsafeTicks = 600;
constexpr unsigned kActorRecentBoardMs = 8000;

struct ActorFailsafe {
    unsigned remainingTicks = 0;
    Vector previousOrigin{};
    std::optional<unsigned> boardAgeMs;
    bool operator==(const ActorFailsafe &) const = default;
};

constexpr unsigned kMaximumActorDeathClips = 128;

struct ActorAnimation {
    std::string set;
    std::string gait;
    std::string originalSpeed;
    std::optional<unsigned> deathIndex;
    unsigned deathCount = 0;
    std::optional<float> gaitPhase;
    bool operator==(const ActorAnimation &) const = default;
};

bool IsStockActorGait(std::string_view gait);

constexpr unsigned kActorMoveHistorySize = 10;
constexpr unsigned kActorFootstepIntervalMs = 500;
constexpr unsigned kActorEnemyNotifyMs = 1000;
constexpr unsigned kActorPursuitPollTicks = 2;

struct ActorPursuit {
    unsigned pollTicks = 0;
    int deadlineMs = 0;
    bool operator==(const ActorPursuit &) const = default;
};

struct ActorFollow {
    Vector goal{};
    float goalHeight = 0;
    unsigned pollTicks = 0;
    bool operator==(const ActorFollow &) const = default;
};

constexpr unsigned kActorPathPoints = 32;

struct ActorPathPoint {
    int node = -1;
    Vector origin{};
    bool operator==(const ActorPathPoint &) const = default;
};

struct ActorPath {
    std::vector<ActorPathPoint> points;
    unsigned activePoints = 0;
    unsigned lookaheadNode = 0;
    unsigned flags = 0;
    std::optional<unsigned> negotiationNode;
    Vector goal{};
    Vector currentPoint{};
    Vector lookaheadDirection{};
    std::array<float, 2> forwardDirection{};
    float currentLength = 0;
    float lookaheadDistance = 0;
    float lookaheadAmount = 0;
    float distanceToNextNode = 0;
    unsigned ageMs = 0;
    unsigned retryMs = 0;
    unsigned increases = 0;
    unsigned reductions = 0;
    bool operator==(const ActorPath &) const = default;
};

bool IsValidActorPath(const ActorPath &path);

struct ActorFacing {
    std::array<float, 2> look{};
    float bodyGoal = 0;
    unsigned codeMode = 0;
    unsigned scriptMode = 0;
    Vector codeAngles{};
    Vector scriptAngles{};
    bool operator==(const ActorFacing &) const = default;
};

struct ActorMotion {
    Vector velocity{};
    float yawVelocity = 0;
    unsigned footstepMs = 0;
    unsigned historyCursor = 0;
    std::array<std::array<float, 2>, kActorMoveHistorySize> history{};
    bool targetsPlayer = false;
    std::string targetName;
    Vector targetOrigin{};
    bool meleeCharge = false;
    unsigned teamDodgeMs = 0;
    unsigned teamWaitMs = 0;
    std::optional<unsigned> enemyNotifyMs;
    std::optional<ActorPursuit> pursuit;
    std::optional<ActorFollow> follow;
    std::optional<ActorPath> path;
    std::optional<ActorFacing> facing;
    bool operator==(const ActorMotion &) const = default;
};

bool IsValidActorMotion(const ActorMotion &motion);

constexpr unsigned kMaximumActorAttachments = 6;
constexpr unsigned kActorHiddenPartWords = 5;

enum class ActorTorsoDamage { Intact, RightArm, LeftArm, Guts, RightLeg, LeftLeg, NoLegs };

struct ActorAttachment {
    std::string model;
    std::string tag;
    bool ignoreCollision = false;
    bool operator==(const ActorAttachment &) const = default;
};

struct ActorAppearance {
    std::string body;
    std::string head;
    std::string helmet;
    std::array<std::string, 3> damageModels;
    std::vector<ActorAttachment> attachments;
    std::array<unsigned, kActorHiddenPartWords> hiddenParts{};
    ActorTorsoDamage damage = ActorTorsoDamage::Intact;
    bool helmetPoppedByPlayer = false;
    bool hasLegs = true;
    bool headGibbed = false;
    bool operator==(const ActorAppearance &) const = default;
};

bool IsValidActorAppearance(const ActorAppearance &appearance);

struct ActorBleed {
    unsigned remainingTicks = 0;
    float damage = 0;
    std::string mod;
    bool playerAttacker = false;
    bool operator==(const ActorBleed &) const = default;
};

struct ActorElemental {
    unsigned fireTicks = 0;
    unsigned electricTicks = 0;
    int freezeDamage = 0;
    bool operator==(const ActorElemental &) const = default;
};

struct ActorAction {
    std::string clip;
    std::string followupClip;
    float phase = 0;
    float rate = 1;
    // A melee owns a stock deadline. A pain reaction has no attack deadline.
    std::optional<int> meleeMs;
    bool meleeClaim = false;
    bool interruptible = false;
    unsigned painAgeMs = 0;
    bool playerLastAttacker = false;
    bool operator==(const ActorAction &) const = default;
};

bool IsValidActorAction(const ActorAction &action);

struct ActorDog {
    bool fireDog = false;
    bool visible = true;
    unsigned spawnWaitTicks = 0;
    bool targetsPlayer = false;
    bool operator==(const ActorDog &) const = default;
};

struct ActorQuad {
    bool canExplode = true;
    bool trailActive = false;
    bool operator==(const ActorQuad &) const = default;
};

struct ActorThief {
    std::string thiefState;
    std::string thiefSpeed;
    bool enteredLevel = true;
    bool bonfire = true;
    bool canSpeedUp = false;
    bool victimSeen = false;
    int pregameDamage = 0;
    int endgameDamage = 0;
    int speedDamage = 0;
    int chaseDamage = 0;
    int freezegunDamage = 0;
    std::string stolenWeapon;
    unsigned exitPortalIndex = 0;
    unsigned portalLightMask = 0;
    unsigned chaseSpeedWaitTicks = 0;
    unsigned freezeCountdownTicks = 0;
    std::optional<unsigned> portalOverrideIndex;
    unsigned portalOverrideTicks = 0;
    bool hasWorldGun = false;
    bool operator==(const ActorThief &) const = default;
};

struct ActorRuntime {
    ActorSpawner spawner;
    int maxHealth = 0;
    std::string speed;
    std::optional<ActorFailsafe> failsafe;
    std::optional<ActorAnimation> animation;
    std::optional<ActorMotion> motion;
    std::optional<ActorAppearance> appearance;
    std::optional<ActorAction> action;
    std::optional<ActorBleed> bleed;
    std::optional<ActorElemental> elemental;
    std::optional<ActorDog> dog;
    std::optional<ActorQuad> quad;
    std::optional<ActorThief> thief;
    bool operator==(const ActorRuntime &) const = default;
};

struct Actor {
    std::string className;
    Vector origin{};
    Vector angles{};
    int health = 0;
    std::optional<int> damageTaken;
    std::optional<int> damageLimit;
    std::string healthState;
    std::optional<ActorRuntime> runtime;
    bool operator==(const Actor &) const = default;
};

struct Blocker {
    std::string kind;
    std::string target;
    unsigned initialTriggers = 0;
    unsigned initialEnabled = 0;
    unsigned remainingTriggers = 0;
    unsigned remainingEnabled = 0;
    bool operator==(const Blocker &) const = default;
};

struct GroundPose {
    Vector proneAngles{};
    bool operator==(const GroundPose &) const = default;
};

struct MoverGround {
    std::string platform;
    std::string contact;
    Vector origin{};
    Vector angles{};
    bool operator==(const MoverGround &) const = default;
};

struct QuickRevive {
    int purchases = 0;
    int lives = 0;
    bool operator==(const QuickRevive &) const = default;
};

struct ActionSlot {
    unsigned type = 0;
    std::string weapon;
    bool operator==(const ActionSlot &) const = default;
};

struct Equipment {
    std::string lethal;
    std::string tactical;
    std::string mine;
    std::array<ActionSlot, 4> slots{};
    std::string muleKickThird;
    std::string muleKickLost;
    bool operator==(const Equipment &) const = default;
};

constexpr unsigned kMaximumInjuryInvulTicks = 200;
constexpr unsigned kMaximumInjuryBlurMs = 2050;

struct InjuryTransition {
    unsigned invulnerabilityTicks = 0;
    unsigned blurRemainingMs = 0;
    float blurRadius = 0;
    int longDelayMs = 0;
    bool entityVeryHurt = false;
    bool justRed = false;
    bool operator==(const InjuryTransition &) const = default;
};

enum class HealthOverlayPulse : unsigned { Opening, Repeating, Taper, End, Settle };

struct HealthOverlay {
    HealthOverlayPulse pulse = HealthOverlayPulse::Opening;
    unsigned step = 0;
    unsigned waitTicks = 0;
    int strongFadeRemainingMs = 0;
    unsigned fromAlpha = 0;
    unsigned targetAlpha = 0;
    unsigned fadeAgeMs = 0;
    unsigned fadeDurationMs = 0;
    bool redFlag = false;
    bool operator==(const HealthOverlay &) const = default;
};

struct HealthRecovery {
    int hurtAgeMs = 0;
    int regenDelayMs = 0;
    float oldRatio = 1;
    float lastInvulRatio = 1;
    std::optional<InjuryTransition> transition;
    std::optional<HealthOverlay> overlay;
    bool pendingDamage = false;
    bool hurtAgain = false;
    bool operator==(const HealthRecovery &) const = default;
};

enum class ReloadPhase : unsigned {
    Magazine, EmptyMagazine, SegmentStart, SegmentInsert, SegmentEnd, SegmentStartInterrupted,
    SegmentInsertInterrupted, QuickMagazine, QuickEmptyMagazine
};

constexpr unsigned kMaximumReloadMs = 30000;
struct WeaponReload {
    ReloadPhase phase = ReloadPhase::Magazine;
    unsigned remainingMs = 0;
    unsigned ammoDelayMs = 0;
    bool operator==(const WeaponReload &) const = default;
};

struct WeaponAim {
    float fraction = 0;
    unsigned exitDelayMs = 0;
    bool requested = false;
    unsigned breathMs = 0;
    float breathScale = 1;
    bool holdingBreath = false;
    int zoomSelection = 0;
    unsigned zoomLatchAgeMs = 41;
    bool zoomLatch = false;
    bool operator==(const WeaponAim &) const = default;
};

bool IsValidWeaponAim(const WeaponAim &aim);

struct SprintRecovery {
    unsigned startAgeMs = 0;
    int endAgeMs = 0;
    unsigned startAllowanceMs = 0;
    unsigned durationMs = 0;
    unsigned cooldownMs = 0;
    bool delayed = false;
    bool releaseRequired = false;
    bool operator==(const SprintRecovery &) const = default;
};

bool IsValidSprintRecovery(const SprintRecovery &sprint);

struct BoltAction {
    unsigned remainingMs = 0;
    unsigned boltDelayMs = 0;
    unsigned shotCount = 0;
    bool afterBolt = false;
    bool aimedAnimation = false;
    bool operator==(const BoltAction &) const = default;
};

enum class SprintPhase : unsigned { Entry, Loop, Exit };

struct ActiveSprint {
    unsigned elapsedMs = 0;
    std::optional<unsigned> previousEndAgeMs;
    unsigned allowanceMs = 0;
    unsigned durationMs = 0;
    unsigned cooldownMs = 0;
    bool delayed = false;
    bool operator==(const ActiveSprint &) const = default;
};

struct SprintAction {
    SprintPhase phase = SprintPhase::Entry;
    unsigned remainingMs = 0;
    bool emptyWeapon = false;
    std::optional<ActiveSprint> active;
    bool operator==(const SprintAction &) const = default;
};

bool IsValidBoltAction(const BoltAction &bolt);
bool IsValidSprintAction(const SprintAction &sprint);
constexpr unsigned kMaximumWeaponRecoilMs = 32767;

enum class WeaponRecoveryPhase : unsigned {
    AfterShot, BurstCooldown, Raise, FirstRaise, QuickRaise, EmptyRaise,
    MeleeWindup, MeleeRecovery, MeleeReturn,
    AlternateRaise, BurstBetweenShots, FireWindup,
    Lower, EmptyLower, QuickLower, QuickEmptyLower, AlternateLower,
    MeleeChargeWindup, MeleeChargeRecovery,
    ContFireIn, ContFireLoop, ContFireOut,
    DiveIn, DiveLoop, DiveOut,
    SwimIn, SwimOut,
    NightVisionWear, NightVisionRemove,
};

struct WeaponRecovery {
    WeaponRecoveryPhase phase = WeaponRecoveryPhase::AfterShot;
    unsigned remainingMs = 0;
    unsigned shotCount = 0;
    bool aimedAnimation = false;
    unsigned actionDelayMs = 0;
    std::string switchWeapon;
    bool operator==(const WeaponRecovery &) const = default;
};

struct MeleeChargeState {
    float yaw = 0;
    unsigned dist = 0;
    unsigned timeMs = 0;
    bool operator==(const MeleeChargeState &) const = default;
};

enum class OffhandPhase : unsigned {
    Init, Prepare, Start, Hold, Throw, End,
};

struct OffhandAction {
    OffhandPhase phase = OffhandPhase::Init;
    std::string weapon;
    unsigned remainingMs = 0;
    unsigned actionDelayMs = 0;
    unsigned grenadeTimeLeftMs = 0;
    bool emptyPrimary = false;
    bool operator==(const OffhandAction &) const = default;
};

struct WeaponHeat {
    std::string weapon;
    float heatPercent = 0;
    bool overheating = false;
    bool operator==(const WeaponHeat &) const = default;
};

struct MapPlayerItems {
    bool bowieEquipped = false;
    bool sickleEquipped = false;
    std::string equipmentName;
    bool equipmentActive = false;
    int equipmentGotInRound = 0;
    bool operator==(const MapPlayerItems &) const = default;
};

bool IsValidWeaponRecovery(const WeaponRecovery &recovery);
bool IsValidOffhandAction(const OffhandAction &offhand);

struct HandFireClock {
    unsigned remainingMs = 0;
    unsigned fireDelayMs = 0;
    unsigned shotCount = 0;
    bool operator==(const HandFireClock &) const = default;
};

bool IsValidHandFireClock(const HandFireClock &fire);

constexpr unsigned kJumpInputLockoutMs = 500;
constexpr unsigned kJumpSlowdownMs = 1800;
constexpr unsigned kLandingStunMs = 2000;
constexpr unsigned kKnockbackMs = 200;

struct WaterBreath {
    int ageMs = 0;
    unsigned breathMs = 0;
    unsigned damageIntervalMs = 0;
    unsigned damage = 0;
    bool operator==(const WaterBreath &) const = default;
};

struct PlayerMotion {
    std::optional<float> jumpOriginZ;
    unsigned jumpAgeMs = kJumpInputLockoutMs;
    unsigned movementTimeMs = 0;
    bool landingStun = false;
    bool knockback = false;
    float aimSpreadScale = 0;
    unsigned bobCycle = 0;
    unsigned waterLevel = 0;
    std::optional<WaterBreath> waterBreath;
    bool operator==(const PlayerMotion &) const = default;
};

bool IsValidPlayerMotion(const PlayerMotion &motion, bool onGround);

struct MoonPlayerEnvironment {
    bool onMoon = false;
    bool powered = false;
    bool lowGravity = false;
    bool operator==(const MoonPlayerEnvironment &) const = default;
};

enum class WeaponPowerupKind : unsigned {
    Minigun,
    Tesla
};

struct WeaponPowerup {
    WeaponPowerupKind kind = WeaponPowerupKind::Minigun;
    std::string previousWeapon;
    int hudTime = 0;
    unsigned waitTicks = 0;
    bool operator==(const WeaponPowerup &) const = default;
};

struct LastStandStoredWeapon {
    std::string weapon;
    int clip = 0;
    int leftClip = 0;
    int stock = 0;
    int total = 0;
    int given = 0;
    bool operator==(const LastStandStoredWeapon &) const = default;
};

struct LastStandState {
    bool waitingToRevive = false;
    int bleedoutTime = 0;
    unsigned bleedoutWaitTicks = 0;
    unsigned reviveWaitTicks = 0;
    int startOffsetMs = 0;
    std::string lastActiveWeapon;
    std::string lastStandPistol;
    bool hadPistol = false;
    bool specialSoloSwap = false;
    std::optional<int> preMaxHealth;
    std::optional<int> savedLethalAmmo;
    std::optional<int> savedTacticalAmmo;
    std::vector<LastStandStoredWeapon> storedWeapons;
    int scoreLostWhenDowned = 0;
    bool operator==(const LastStandState &) const = default;
};

struct PlayerRuntime {
    std::string offhand;
    std::string melee;
    std::string stowed;
    int stance = 0;
    bool onStaticGround = false;
    bool weaponReady = false;
    int kills = 0;
    int headshots = 0;
    int downs = 0;
    int revives = 0;
    std::optional<int> scoreTotal;
    std::vector<std::string> perks;
    bool perkOrderKnown = false;
    std::optional<int> perksDrank;
    std::optional<GroundPose> groundPose;
    std::optional<MoverGround> moverGround;
    std::optional<QuickRevive> quickRevive;
    std::optional<Equipment> equipment;
    std::optional<HealthRecovery> recovery;
    std::optional<WeaponReload> reload;
    std::optional<WeaponReload> reloadLeft;
    std::vector<std::string> quickReloadWeapons;
    bool injuryUnsettled = false;
    std::optional<PlayerMotion> motion;
    bool motionUnsettled = false;
    std::optional<WeaponAim> aim;
    bool aimUnsettled = false;
    std::optional<SprintRecovery> sprintRecovery;
    bool sprintUnsettled = false;
    std::optional<int> barrierReward;
    std::optional<BoltAction> bolt;
    std::optional<SprintAction> sprintAction;
    unsigned recoilLockMs = 0;
    std::optional<WeaponRecovery> weaponRecovery;
    std::optional<HandFireClock> dualFireRight;
    std::optional<HandFireClock> dualFireLeft;
    std::vector<std::string> previouslyRaisedWeapons;
    std::string alternatePrimary;
    std::optional<MoonPlayerEnvironment> moonEnvironment;
    std::optional<WeaponPowerup> weaponPowerup;
    std::optional<LastStandState> lastStand;
    std::optional<MeleeChargeState> meleeCharge;
    std::optional<OffhandAction> offhandAction;
    std::vector<WeaponHeat> weaponHeats;
    float weaponSpinLerp = 0;
    std::optional<MapPlayerItems> mapItems;
    bool operator==(const PlayerRuntime &) const = default;
};

enum class WaveTransitionPhase : unsigned { ChalkRoundOver = 1, ChalkOneUp = 2 };

struct WaveTransition {
    WaveTransitionPhase phase = WaveTransitionPhase::ChalkRoundOver;
    unsigned remainingTicks = 0;
    unsigned chalkStep = 0;
    bool fadeIn = false;
    int targetRound = 0;
    bool operator==(const WaveTransition &) const = default;
};

enum class SpecialRoundKind : unsigned { None = 0, Dog = 1, Thief = 2, Quad = 3, Monkey = 4 };
enum class SpecialRoundPhase : unsigned { IntroWait = 1, Spawning = 2, Active = 3, Aftermath = 4 };

struct SpecialRoundState {
    SpecialRoundKind kind = SpecialRoundKind::None;
    SpecialRoundPhase phase = SpecialRoundPhase::IntroWait;
    unsigned waitTicks = 0;
    unsigned spawnedCount = 0;
    unsigned maxSpawns = 0;
    int roundCount = 0;
    int enemyHealth = 0;
    bool dogClips = false;
    bool intermission = false;
    bool lastEnemyDown = false;
    bool deathInPreGame = false;
    std::string quadRoundName;
    bool operator==(const SpecialRoundState &) const = default;
};

struct WaveRuntime {
    bool active = false;
    std::optional<bool> ordinarySpawner;
    std::optional<int> powered;
    std::optional<int> elapsedMs;
    std::optional<int> enemyHealth;
    std::optional<float> moveSpeed;
    std::optional<float> spawnDelay;
    std::optional<unsigned> nextSpawnTicks;
    std::optional<ActorSpawner> previousSpawner;
    std::array<std::optional<int>, 4> nextSpecialRounds{};
    std::optional<WaveTransition> transition;
    std::optional<SpecialRoundState> specialRound;
    bool operator==(const WaveRuntime &) const = default;
};

enum class WorldAction { Power, Door, Debris, Airlock };
enum class RestoreMode { Loadout, Player, Wave, World, RemainingWave };
struct ShangPowerSwitch {
    const char *trigger;
    const char *pulled;
    const char *done;
};
constexpr std::array shangPowerSwitches{
    ShangPowerSwitch{"power_trigger_left", "left_switch_pulled", "left_switch_done"},
    ShangPowerSwitch{"power_trigger_right", "right_switch_pulled", "right_switch_done"},
};


struct WorldStep {
    WorldAction action;
    std::string target;
    bool operator==(const WorldStep &) const = default;
};

struct ChestLocation {
    std::string authoredTag;
    Vector origin{};
    int hackedUntilRound = 0;
    bool operator==(const ChestLocation &) const = default;
};

struct BoxAnchor {
    std::string authoredTag;
    Vector origin{};
    std::optional<int> rayGunPulls;
    bool operator==(const BoxAnchor &) const = default;
};

struct BoxLayout {
    std::vector<ChestLocation> order;
    unsigned active = 0;
    bool used = false;
    std::optional<int> teslaPulls;
    bool operator==(const BoxLayout &) const = default;
};

enum class ActiveBoxStage : unsigned { Spinning, Offering, PowerupOffering, Closing };

struct ActiveBox {
    std::string authoredTag;
    Vector origin{};
    ActiveBoxStage stage = ActiveBoxStage::Spinning;
    bool openedByFireSale = false;
    bool wasTemp = false;
    bool moonSummoned = false;
    bool moonRespin = false;
    unsigned lidRemainingMs = 0;
    unsigned spinIndex = 0;
    unsigned waitTicks = 0;
    int blinkStage = -1;
    std::string weapon;
    Vector weaponOrigin{};
    Vector weaponAngles{};
    unsigned moveRemainingMs = 0;
    bool timedOut = false;
    bool operator==(const ActiveBox &) const = default;
};

constexpr unsigned kMaximumWindowRepairTicks = 30;
constexpr unsigned kMaximumWindowRepairWaitTicks = 20;

enum class WindowPiece : unsigned { Wood, Bar, Vent, Rock, RepairBoard, GlassRepairBoard, MetalRepairBoard };
enum class WindowPanel : unsigned { Intact, Removed, RemovedWithUnbrokenFlag };

struct WindowPiecePose {
    Vector origin{};
    Vector angles{};
    bool operator==(const WindowPiecePose &) const = default;
};

struct WindowRepair {
    WindowPiecePose pose{};
    unsigned remainingTicks = 0;
    bool hidden = false;
    bool operator==(const WindowRepair &) const = default;
};

struct WindowBoard {
    Vector origin{};
    Vector angles{};
    bool missing = false;
    WindowPiece piece = WindowPiece::Wood;
    std::optional<WindowPiecePose> fallenPose;
    std::optional<WindowPanel> panel;
    bool bent = false;
    std::optional<WindowRepair> repair;
    bool operator==(const WindowBoard &) const = default;
};

struct Window {
    std::string target;
    Vector origin{};
    bool clipDisabled = false;
    std::vector<WindowBoard> boards;
    unsigned activeRepairTicks = 0;
    unsigned activeRepairCost = 0;
    bool operator==(const Window &) const = default;
};

struct DefconSwitch {
    std::string target;
    Vector origin{};
    bool operator==(const DefconSwitch &) const = default;
};

struct WeaponCabinet {
    std::string target;
    std::string weapon;
    Vector triggerOrigin{};
    std::array<Vector, 2> doorAngles{};
    bool operator==(const WeaponCabinet &) const = default;
};

struct DropBag {
    std::vector<std::string> order;
    unsigned index = 0;
    int roundDrops = 0;
    bool operator==(const DropBag &) const = default;
};

struct DropPacing {
    float scoreThreshold = 0;
    float scoreIncrement = 0;
    bool pending = false;
    bool operator==(const DropPacing &) const = default;
};

struct LiveDrop {
    std::string name;
    Vector origin{};
    Vector angles{};
    unsigned waitTicks = 0;
    int blinkStage = -1;
    std::string weapon;
    bool hackable = false;
    bool operator==(const LiveDrop &) const = default;
};

constexpr unsigned DropIntervalTicks(int stage)
{
    return stage < 0 ? 300u : stage < 15 ? 10u : stage < 25 ? 5u : 2u;
}

constexpr unsigned kWaterfallCooldownTicks = 600;

enum class TrapSwitchPhase : unsigned { Settled, Opening, Closing };

struct CoolingTrap {
    std::string target;
    std::string type;
    Vector origin{};
    unsigned waitTicks = 0;
    bool active = false;
    TrapSwitchPhase switchPhase = TrapSwitchPhase::Settled;
    unsigned switchMs = 0;
    bool operator==(const CoolingTrap &) const = default;
};

struct OneShotProgress {
    int count = 0;
    std::vector<Vector> used;
    bool operator==(const OneShotProgress &) const = default;
};

struct SumpfRadios {
    unsigned used = 0;
    unsigned loops = 0;
    bool operator==(const SumpfRadios &) const = default;
};

constexpr unsigned kNachtRadioStationCount = 10;
constexpr unsigned kMaximumEggSongTicks = 9000;
constexpr unsigned kMaximumNachtRadioCooldownTicks = 80;
constexpr unsigned kMaximumNachtRadioPlayedMs = 600000;
constexpr unsigned kMaximumFactoryFlytrapAudioMs = 60000;
constexpr unsigned kMaximumFactoryFlytrapAudio = 4;

struct PlayedAudioCue {
    std::string alias;
    unsigned playedMs = 0;
    bool operator==(const PlayedAudioCue &) const = default;
};
using FactoryFlytrapAudio = PlayedAudioCue;

constexpr unsigned kMaximumSumpfPhoneDelayMs = 15000;
constexpr unsigned kMaximumSumpfRadioCueMs = 120000;
constexpr unsigned kMaximumSumpfOneShotRadioMs = 120000;
constexpr unsigned kMaximumSumpfOneShotRadios = 2;

enum class SumpfPhonePhase : unsigned {
    PickupDelay = 0,
    Dial9Sound = 1,
    Dial1Sound = 2,
    FinalDialDelay = 3,
    Ring1Delay = 4,
    Ring2Delay = 5,
    FlushSound = 6,
};

struct SumpfPhoneTransition {
    SumpfPhonePhase phase = SumpfPhonePhase::PickupDelay;
    unsigned remainingTicks = 0;
    unsigned playedMs = 0;
    bool operator==(const SumpfPhoneTransition &) const = default;
};

enum class SumpfRadioCuePhase : unsigned {
    PreCueDelay = 0,
    Playing = 1,
};

struct SumpfRadioCue {
    unsigned group = 0;
    SumpfRadioCuePhase phase = SumpfRadioCuePhase::PreCueDelay;
    unsigned remainingTicks = 0;
    unsigned playedMs = 0;
    bool operator==(const SumpfRadioCue &) const = default;
};

struct MapAudio {
    std::optional<int> toiletFlushes;
    std::optional<OneShotProgress> meteors;
    std::optional<OneShotProgress> radios;
    std::optional<SumpfRadios> sumpfRadios;
    std::optional<unsigned> sumpfPhone;
    std::optional<SumpfPhoneTransition> sumpfPhoneTransition;
    std::vector<SumpfRadioCue> sumpfRadioCues;
    std::vector<PlayedAudioCue> sumpfRadioAudio;
    std::optional<OneShotProgress> nachtSong;
    std::optional<unsigned> nachtNextStation;
    std::optional<unsigned> nachtRadioPlayedMs;
    std::optional<unsigned> nachtRadioCooldownTicks;
    std::optional<OneShotProgress> fivePhones;
    std::optional<OneShotProgress> factoryMeteors;
    std::optional<OneShotProgress> factoryPhonos;
    std::optional<unsigned> factoryRadios;
    std::vector<FactoryFlytrapAudio> factoryFlytrapAudio;
    std::optional<unsigned> eggSongTicks;
    std::optional<std::string> musicState;
    bool musicRoundOverride = false;
    unsigned moonEightBitMask = 0;
    bool operator==(const MapAudio &) const = default;
};

constexpr unsigned kFactoryFlytrapIntroTicks0 = 180;
constexpr unsigned kFactoryFlytrapIntroTicks1 = 120;
constexpr unsigned kMaximumFactoryWireHops = 64;
constexpr unsigned kFactoryTeleportChargeTicks = 40;
constexpr unsigned kFactoryTeleport2dAudioDelayTicks = 34;
constexpr unsigned kFactoryTeleport2dAudioOffsetTicks = kFactoryTeleportChargeTicks - kFactoryTeleport2dAudioDelayTicks;
constexpr unsigned kFactoryBlackBoxTicks = 40;

struct FactoryFlytrapIntro {
    unsigned phase = 0;
    unsigned remainingTicks = 0;
    bool operator==(const FactoryFlytrapIntro &) const = default;
};

enum class FactoryTeleportPhase : unsigned {
    WireWait = 0,
    PadCharge = 1,
    BlackBox = 2,
};

struct FactoryTeleport {
    unsigned pad = 0;
    FactoryTeleportPhase phase = FactoryTeleportPhase::WireWait;
    unsigned remainingTicks = 0;
    unsigned secondaryTicks = 0;
    bool pending = false;
    Vector origin{};
    bool operator==(const FactoryTeleport &) const = default;
};

struct FactoryPads {
    unsigned linkedMask = 0;
    unsigned cooldownTicks = 0;
    int sinceTeleportMs = 0;
    Vector gateOrigin{};
    unsigned gateClips = 0;
    std::optional<unsigned> countdownPad;
    unsigned countdownTicks = 0;
    std::optional<FactoryTeleport> teleport;
    bool operator==(const FactoryPads &) const = default;
};

struct AsylumSpawn {
    std::string wing;
    Vector origin{};
    Vector angles{};
    bool operator==(const AsylumSpawn &) const = default;
};

struct CoastStair {
    std::string target;
    Vector triggerOrigin{};
    bool operator==(const CoastStair &) const = default;
};
constexpr unsigned kMaximumCoastStairs = 8;

enum class FiveElevatorPhase : unsigned {
    Idle = 0,
    ClosingDoors = 1,
    Moving = 2,
    OpeningDoors = 3,
    UnlockDelay = 4,
    FloorCheckDelay = 5,
};

struct FiveElevatorState {
    FiveElevatorPhase phase = FiveElevatorPhase::Idle;
    bool movingDown = false;
    bool playerRiding = false;
    unsigned remainingMs = 0;
    unsigned waitTicks = 0;
    unsigned cooldownTicks = 0;
    float originZ = 0.0f;
    bool operator==(const FiveElevatorState &) const = default;
};

struct FiveElevators {
    unsigned lowerMask = 0;
    unsigned visitedMask = 0;
    std::array<FiveElevatorState, 2> states{};
    bool operator==(const FiveElevators &) const = default;
};

struct AscensionDock {
    unsigned station = 3;
    unsigned activatedCalls = 0;
    bool connected = false;
    Vector anchorAngles{};
    unsigned cooldownTicks = 0;
    bool refuel = false;
    bool operator==(const AscensionDock &) const = default;
};

constexpr unsigned kMaximumAscensionCrashPieces = 8;
constexpr unsigned kMaximumAscensionMachines = 8;
constexpr unsigned kMaximumAscensionPacks = 16;

enum class AscensionLanderPhase : unsigned {
    None = 0,
    GateClosing = 1,
    Ascending = 2,
    Hovering = 3,
    Cruising = 4,
    Landing = 5,
    GateOpening = 6,
};

struct AscensionLanderTransit {
    AscensionLanderPhase phase = AscensionLanderPhase::None;
    unsigned departStation = 3;
    unsigned destStation = 3;
    unsigned activatedCalls = 0;
    bool connected = true;
    bool called = false;
    bool playerRiding = false;
    bool riderLastStand = false;
    unsigned riderSpot = 0;
    unsigned remainingMs = 0;
    unsigned waitTicks = 0;
    unsigned approachTicks = 0;
    unsigned subLeg = 0;
    unsigned cooldownTicks = 0;
    bool refuel = false;
    Vector anchorOrigin{};
    Vector anchorAngles{};
    Vector gateNorthOrigin{};
    Vector gateSouthOrigin{};
    bool operator==(const AscensionLanderTransit &) const = default;
};

enum class AscensionRocketPhase : unsigned {
    Idle = 0,
    ArmRetracting = 1,
    Countdown = 2,
    Liftoff = 3,
    Crashing = 4,
    BayDoorsOpening = 5,
};

struct AscensionRocketCrashPiece {
    Vector origin{};
    Vector angles{};
    Vector targetOrigin{};
    unsigned moveRemainingMs = 0;
    unsigned rotateRemainingMs = 0;
    bool hidden = false;
    bool operator==(const AscensionRocketCrashPiece &) const = default;
};

struct AscensionRocketState {
    AscensionRocketPhase phase = AscensionRocketPhase::Idle;
    unsigned subStep = 0;
    unsigned remainingMs = 0;
    unsigned waitTicks = 0;
    bool damageable = false;
    bool launchComplete = false;
    bool bayOpen = false;
    bool bayDoorsMoving = false;
    unsigned bayDoorRemainingMs = 0;
    Vector rocketOrigin{};
    Vector rocketAngles{};
    Vector gantryLeftAngles{};
    Vector gantryRightAngles{};
    Vector clawLeftOrigin{};
    Vector clawRightOrigin{};
    Vector topDoorOrigin{};
    Vector bottomDoorOrigin{};
    std::vector<AscensionRocketCrashPiece> crashPieces;
    bool operator==(const AscensionRocketState &) const = default;
};

struct AscensionPerkMachine {
    std::string perk;
    int monkeyHealth = 100;
    bool targeted = false;
    bool flashing = false;
    bool operator==(const AscensionPerkMachine &) const = default;
};

struct AscensionMonkeyPack {
    unsigned packIndex = 0;
    std::string perk;
    unsigned spawnedInPack = 0;
    bool spawningDone = false;
    unsigned nextMonkeyWaitTicks = 0;
    unsigned groundHitCooldownMs = 0;
    bool operator==(const AscensionMonkeyPack &) const = default;
};

struct AscensionMonkeyActor {
    unsigned actorIndex = 0;
    unsigned packIndex = 0;
    std::string perk;
    std::string state;
    int machineDamage = 1;
    int attackSpot = -1;
    bool chargePlayer = false;
    bool followingPlayer = false;
    bool dropped = true;
    bool inLanderPod = false;
    Vector podOrigin{};
    Vector podAngles{};
    unsigned podWaitTicks = 0;
    unsigned podMoveRemainingMs = 0;
    bool operator==(const AscensionMonkeyActor &) const = default;
};

struct AscensionMonkeyState {
    unsigned spawnedPacks = 0;
    unsigned nextPackWaitTicks = 0;
    unsigned aftermathWaitTicks = 0;
    std::vector<AscensionPerkMachine> machines;
    std::vector<AscensionMonkeyPack> packs;
    std::vector<AscensionMonkeyActor> monkeys;
    bool operator==(const AscensionMonkeyState &) const = default;
};

inline bool IsAscensionMonkeyClass(std::string_view className)
{
    return className == "actor_zombie_monkey_01"
        || className == "actor_zombie_monkey_02"
        || className == "actor_zombie_monkey_03";
}

constexpr unsigned kAscensionCasimirTeleportMs = 7000;

enum class AscensionCasimirPhase : unsigned {
    Idle = 0, Teleporting = 1, TargetTeleported = 2, ReroutedPower = 3
};

struct AscensionCasimirState {
    AscensionCasimirPhase phase = AscensionCasimirPhase::Idle;
    unsigned remainingMs = 0;
    Vector transformerOrigin{};
    Vector transformerAngles{};
    bool lightActive = false;
    bool monkeyButtonsRevealed = false;
    bool operator==(const AscensionCasimirState &) const = default;
};

struct SumpfHuts {
    std::array<unsigned, 4> hutForPerk{};
    std::array<unsigned, 4> markerForPerk{};
    unsigned openedMask = 0;
    bool operator==(const SumpfHuts &) const = default;
};

constexpr unsigned kMaximumPeterRopePoints = 25;
constexpr unsigned kPeterBodyAnchor = 1;
constexpr unsigned kPeterWorldAnchor = 2;

struct PeterRopePoint {
    Vector position{};
    Vector previousStep{};
    Vector previousFrame{};
    unsigned contactFlags = 0;
    bool operator==(const PeterRopePoint &) const = default;
};

struct SumpfPeter {
    Vector authoredOrigin{};
    Vector origin{};
    std::array<float, 4> orientation{0, 0, 0, 1};
    Vector velocity{};
    Vector angularVelocity{};
    int health = 0;
    bool visible = true;
    bool inPhysics = false;
    bool tethered = false;
    unsigned ropeAnchors = 0;
    int ropeHealth = 0;
    unsigned ropeStableFrames = 0;
    bool ropeSleeping = false;
    bool ropeSettling = false;
    unsigned pointCount = 0;
    std::array<PeterRopePoint, kMaximumPeterRopePoints> rope{};
    bool operator==(const SumpfPeter &) const = default;
};

bool IsValidSumpfPeter(const SumpfPeter &saved);

struct KinoReels {
    std::array<unsigned, 3> rooms{};
    std::array<Vector, 3> origins{};
    unsigned availableMask = 0;
    unsigned held = 0;
    std::vector<unsigned> inserted;
    unsigned projectorCooldownTicks = 0;
    unsigned radioCount = 0;
    bool operator==(const KinoReels &) const = default;
};

enum class KinoCurtainPhase : unsigned {
    CurtainsMoving = 1,
    ScreenLowering = 2,
    ProjectorWarmup = 3,
};

struct KinoCurtainState {
    KinoCurtainPhase phase = KinoCurtainPhase::CurtainsMoving;
    float curtainPhase = 0;
    float screenZ = 0;
    unsigned remainingMs = 0;
    bool operator==(const KinoCurtainState &) const = default;
};

enum class KinoTeleportPhase : unsigned {
    PadWarmup = 1,
    BlackBoxToProj = 2,
    ProjRoom = 3,
    BlackBoxToEeRoom = 4,
    EeRoom = 5,
    BlackBoxToTheater = 6,
    ClockResetDelay = 7,
};

struct KinoTeleport {
    KinoTeleportPhase phase = KinoTeleportPhase::PadWarmup;
    unsigned remainingTicks = 0;
    unsigned clockSecond = 0;
    unsigned clockSubTicks = 0;
    bool extraCamShown = false;
    unsigned extraCamTicks = 0;
    bool eeRoomsInUse = false;
    bool activeFlag = false;
    unsigned spotIndex = 0;
    bool operator==(const KinoTeleport &) const = default;
};

struct KinoRoofProgress {
    unsigned stageStep = 10;
    unsigned stageWaitTicks = 0;
    unsigned lobbyStep = 4;
    unsigned lobbyWaitTicks = 0;
    unsigned diningStep = 2;
    unsigned diningWaitTicks = 0;
    bool lobbyOccupied = false;
    bool diningOccupied = false;
    bool specialQuadRound = false;
    unsigned moonJumps = 0;
    unsigned rocketMoveMs = 0;
    bool operator==(const KinoRoofProgress &) const = default;
};

constexpr unsigned kNachtBarrelFusePhases = 21;
constexpr unsigned kMaximumNachtBarrelStaggerTicks = 20;
constexpr float kMaximumNachtBarrelDamage = 100000.0f;

enum class NachtBarrelAttacker : unsigned {
    None,
    Player,
    Barrel
};

struct NachtBarrelBurn {
    float damage = 0;
    unsigned fusePhase = 0;
    NachtBarrelAttacker attacker = NachtBarrelAttacker::None;
    bool operator==(const NachtBarrelBurn &) const = default;
};

struct NachtBarrelStagger {
    unsigned remainingTicks = 0;
    float pendingDamage = 0;
    NachtBarrelAttacker attacker = NachtBarrelAttacker::None;
    bool operator==(const NachtBarrelStagger &) const = default;
};

struct NachtBarrel {
    Vector authoredOrigin{};
    Vector origin{};
    Vector angles{};
    std::optional<Vector> clipOrigin;
    std::optional<NachtBarrelBurn> burn;
    std::optional<NachtBarrelStagger> stagger;
    bool operator==(const NachtBarrel &) const = default;
};

constexpr unsigned kSumpfZiplineCooldownTicks = 800;
constexpr unsigned kSumpfZipHandleMoveMs = 500;
constexpr unsigned kSumpfZipMaxStepMs = 500;
constexpr unsigned kSumpfZipMaxNodes = 64;
constexpr unsigned kSumpfZipUnlinkTicks = 2;
constexpr unsigned kMaximumSumpfFogBlendMs = 7000;

enum class SumpfZipPhase : unsigned {
    Engaging = 0,
    Moving = 1,
    StepWait = 2,
    Unlinking = 3,
    Disengaging = 4,
};

struct SumpfZiplineRide {
    bool toLower = true;
    SumpfZipPhase phase = SumpfZipPhase::Engaging;
    unsigned nodeIndex = 0;
    unsigned remainingMs = 0;
    unsigned waitTicks = 0;
    bool riding = false;
    unsigned spotIndex = 0;
    bool operator==(const SumpfZiplineRide &) const = default;
};

struct SumpfVolFogParams {
    float fogStart = 0.0f;
    float density = 0.0f;
    float heightDensity = 0.0f;
    float baseHeight = 0.0f;
    std::array<float, 4> color{};
    std::array<float, 4> sunFogColor{};
    std::array<float, 3> sunFogDir{};
    float sunFogStartAng = 0.0f;
    float sunFogEndAng = 0.0f;
    bool operator==(const SumpfVolFogParams &) const = default;
};

struct SumpfVolFog {
    SumpfVolFogParams from;
    SumpfVolFogParams to;
    unsigned remainingMs = 0;
    bool operator==(const SumpfVolFog &) const = default;
};
constexpr unsigned kFiveDefconIntervalTicks = 150;
constexpr unsigned kFiveHideawayTicks = 800;
constexpr unsigned kFiveElevatorMoveMs = 5000;
constexpr unsigned kFiveElevatorDoorMoveMs = 1000;
constexpr unsigned kFiveElevatorUnlockTicks = 2;
constexpr unsigned kFiveElevatorFloorCheckTicks = 40;
constexpr unsigned kFiveElevatorCooldownTicks = 20;
constexpr unsigned kFiveHideawayMoveMs = 2500;
constexpr unsigned kFivePackDoorOpenMs = 1000;
constexpr unsigned kFivePackDoorCloseMs = 250;
constexpr unsigned kFiveDefconPostResetTicks = 40;
constexpr unsigned kFiveBatteryCoverMoveMs = 1000;
constexpr unsigned kFiveBatteryCoverRollMs = 1200;
constexpr unsigned kDogScheduleIndex = 0;
constexpr unsigned kFiveThiefScheduleIndex = 3;
constexpr unsigned kAscensionMonkeyScheduleIndex = 2;

constexpr unsigned kCoastFlingerLaunchTicks = 40;
constexpr unsigned kCoastFlingerWarningTicks = 38;
constexpr unsigned kCoastFlingerHoldOpenTicks = 40;
constexpr unsigned kCoastPapMinSearchTicks = 2000;
constexpr unsigned kCoastPapMaxSearchTicks = 2380;
constexpr unsigned kCoastPapFreakoutTicks = 300;
constexpr unsigned kCoastPapActiveTicks = 2400;
constexpr unsigned kCoastPapMoveMs = 5000;
constexpr unsigned kCoastPapDebrisMoveMs = 3000;
constexpr unsigned kCoastBlizzardHalfStepTicks = 100;
constexpr unsigned kCoastBlizzardClearTicks = 3600;
constexpr unsigned kCoastWaterFreezeMs = 30000;
constexpr unsigned kCoastEggFuseWaitTicks = 430;
constexpr unsigned kCoastEggClimbMs = 25000;
constexpr unsigned kCoastEggVrilLowerMs = 5000;
constexpr int kCoastDirectorMaxDamage = 1000000;
constexpr unsigned kCoastDirectorMaxAwayTicks = 6000;
constexpr unsigned kCoastDirectorMinDelayTicks = 120;
constexpr std::array<std::string_view, 3> kCoastPapPonds{"pp0", "pp1", "pp2"};
constexpr float kCoastWaterFreezeMinimum = 0.05f;
constexpr float kCoastWaterFreezeMaximum = 0.5f;
constexpr float kCoastWaterFreezeStep = 0.05f;

constexpr unsigned kMaximumCoastZiplines = 8;

struct CoastZipline {
    std::string path;
    Vector origin{};
    bool open = false;
    bool operator==(const CoastZipline &) const = default;
};

struct CoastFlingerClock {
    unsigned launchTicks = 0;
    unsigned warningTicks = 0;
    bool operator==(const CoastFlingerClock &) const = default;
};

enum class CoastZiplinePhase : unsigned { Riding = 0, Exiting = 1, Cooldown = 2 };

struct CoastZiplineRide {
    std::string path;
    CoastZiplinePhase phase = CoastZiplinePhase::Riding;
    Vector vehicleOrigin{};
    Vector vehicleAngles{};
    bool speedReduced = false;
    bool rumbleCleared = false;
    bool weaponFireEnabled = false;
    unsigned remainingTicks = 0;
    bool operator==(const CoastZiplineRide &) const = default;
};

enum class CoastFlingerPhase : unsigned { Opening = 0, HoldingOpen = 1, WaitingClear = 2, Closing = 3 };

struct CoastFlingerActive {
    CoastFlingerPhase phase = CoastFlingerPhase::Opening;
    unsigned remainingTicks = 0;
    unsigned moveRemainingMs = 0;
    float flipperPitch = 0.0f;
    bool playerFlung = false;
    bool playerProneFling = false;
    Vector playerLaunchOrigin{};
    Vector playerLaunchVel{};
    Vector playerDestOrigin{};
    bool operator==(const CoastFlingerActive &) const = default;
};

enum class CoastPapPhase : unsigned { Freakout = 0, Rising = 1, Active = 2, WaitingInUse = 3, Sinking = 4 };

struct CoastPapLive {
    CoastPapPhase phase = CoastPapPhase::Freakout;
    unsigned pond = 0;
    std::optional<unsigned> previousPond;
    unsigned remainingTicks = 0;
    unsigned moveRemainingMs = 0;
    Vector machineOrigin{};
    Vector machineAngles{};
    bool debrisHidden = false;
    Vector debrisOrigin{};
    unsigned debrisMoveRemainingMs = 0;
    bool operator==(const CoastPapLive &) const = default;
};

struct CoastEnvironment {
    bool blizzardActive = false;
    unsigned blizzardStep = 0;
    unsigned blizzardSubStep = 0;
    unsigned blizzardRemainingTicks = 0;
    unsigned playerWaterMs = 0;
    bool playerInWater = false;
    bool playerFrozen = false;
    bool operator==(const CoastEnvironment &) const = default;
};

enum class CoastDirectorPhase : unsigned {
    InitialDelay = 0, Entering = 1, Active = 2, Stumbling = 3, Exiting = 4, AwayRounds = 5, AwayTimed = 6
};

struct CoastDirectorState {
    CoastDirectorPhase phase = CoastDirectorPhase::InitialDelay;
    Vector origin{};
    Vector angles{};
    int dmgTaken = 0;
    int maxDamageTaken = 250000;
    std::string healthState = "pristine";
    bool activated = false;
    bool zombified = false;
    bool inWater = false;
    bool defeated = false;
    bool rewardsDropped = false;
    unsigned vr11CalmRemainingMs = 0;
    unsigned groundHitCooldownMs = 0;
    unsigned buffCooldownMs = 0;
    unsigned awayRoundsRemaining = 0;
    unsigned awayWaitTicks = 0;
    unsigned maxAmmoRound = 0;
    int maxAmmoChance = 10;
    bool maxAmmoAvailable = false;
    bool sidequestCompleted = false;
    bool operator==(const CoastDirectorState &) const = default;
};

enum class CoastEggPhase : unsigned {
    Idle = 0,
    DoorIntro = 1,
    FuseHunt = 2,
    FuseCarried = 3,
    FuseWait = 4,
    Generators = 5,
    DoorPostGenerators = 6,
    ShipControls = 7,
    SubRising = 8,
    SacrificeWait = 9,
    SacrificeClimb = 10,
    VrilLowering = 11,
    VrilPickupWait = 12,
    VrilCarried = 13,
    FuseBoxFix = 14,
    Complete = 15
};

struct CoastEggState {
    CoastEggPhase phase = CoastEggPhase::Idle;
    unsigned introLinesPlayed = 0;
    unsigned fuseSpotIndex = 0;
    bool fuseCarried = false;
    unsigned generatorMask = 0;
    unsigned wheelSpot = 0;
    unsigned portLeverSpot = 0;
    unsigned starboardLeverSpot = 0;
    bool subSurfaced = false;
    bool subRetryNextRound = false;
    unsigned phaseWaitTicks = 0;
    unsigned climbRemainingMs = 0;
    int sacrificeEssance = 0;
    bool sacrificeAccepted = false;
    Vector sacrificeOrigin{};
    bool vrilDroppedWaitingPickup = false;
    bool vrilCarried = false;
    bool rewardDropped = false;
    bool persistentUnlocked = false;
    bool operator==(const CoastEggState &) const = default;
};

constexpr unsigned kShangPapPollTicks = 2;
constexpr unsigned kShangPapActiveTicks = 1200;
constexpr unsigned kShangPapWarnTicks = 100;
constexpr unsigned kShangPapFlushTicks = 110;
constexpr unsigned kShangGeyserActiveTicks = 200;
constexpr unsigned kShangMazeCollapseTicks = 200;
constexpr unsigned kShangMazeResetTicks = 60;
constexpr unsigned kShangSpearCycleTicks = 44;
constexpr unsigned kShangWaterfallActiveTicks = 120;
constexpr unsigned kShangFirePatchTicks = 400;
constexpr unsigned kShangMonkeyTimeoutMs = 60000;
constexpr unsigned kShangRandomPerkCount = 6;
constexpr unsigned kShangMaxSpearTraps = 8;
constexpr unsigned kShangMaxFirePatches = 8;
constexpr unsigned kShangMaxMonkeys = 8;
constexpr unsigned kShangMaxMazePaths = 24;

struct ShangPapIdle {
    std::array<unsigned, 4> requiredPlayers{};
    std::array<unsigned, 4> pollTicks{};
    bool operator==(const ShangPapIdle &) const = default;
};

struct ShangPerkLayout {
    std::array<std::string, kShangRandomPerkCount> slotPerks{};
    bool operator==(const ShangPerkLayout &) const = default;
};

struct ShangPowerCircuit {
    bool leftPulled = false;
    bool leftDone = false;
    bool rightPulled = false;
    bool rightDone = false;
    bool powerOn = false;
    bool leftWheelStarted = false;
    bool rightWheelStarted = false;
    unsigned leftWheelDelayTicks = 0;
    unsigned rightWheelDelayTicks = 0;
    unsigned powerOnDelayTicks = 0;
    bool operator==(const ShangPowerCircuit &) const = default;
};

enum class ShangPapPhase : unsigned { Opening = 0, Active = 1, Warning = 2, Flushing = 3, Closing = 4 };

struct ShangPapLive {
    ShangPapPhase phase = ShangPapPhase::Active;
    unsigned remainingTicks = 0;
    unsigned spinnerMask = 0;
    std::array<unsigned, 4> requiredPlayers{};
    unsigned platesActiveMask = 0;
    bool stairsUp = false;
    bool playerClipSolid = true;
    bool warningExploderActive = false;
    bool flushExploderActive = false;
    bool rampActive = false;
    unsigned timerProgressMs = 0;
    bool operator==(const ShangPapLive &) const = default;
};

enum class ShangMinecartPhase : unsigned { Idle = 0, Linking = 1, Riding = 2, Crashing = 3, Returning = 4 };

struct ShangMinecart {
    ShangMinecartPhase phase = ShangMinecartPhase::Idle;
    bool blockersBroken = false;
    bool pusherExtended = false;
    bool forceZoneActive = false;
    bool playerRiding = false;
    unsigned remainingTicks = 0;
    Vector vehicleOrigin{};
    Vector vehicleAngles{};
    bool doorsClosed = false;
    bool frontDoorsOpen = false;
    bool switchFlipped = false;
    bool operator==(const ShangMinecart &) const = default;
};

struct ShangGeyserState {
    std::string name;
    bool unlocked = false;
    bool active = false;
    unsigned remainingTicks = 0;
    bool playerRiding = false;
    bool playerProne = false;
    Vector playerLaunchOrigin{};
    Vector playerLaunchVel{};
    unsigned playerLaunchRemainingMs = 0;
    bool operator==(const ShangGeyserState &) const = default;
};

struct ShangMazeState {
    bool pathActive = false;
    int pathIndex = -1;
    unsigned pathCounter = 0;
    int lastStart = -1;
    int lastEnd = -1;
    unsigned collapseRemainingTicks = 0;
    unsigned endResetWaitTicks = 0;
    unsigned activeCellMask = 0;
    unsigned raisedWallMask = 0;
    bool playerInMud = false;
    bool operator==(const ShangMazeState &) const = default;
};

struct ShangSpearTrap {
    Vector origin{};
    unsigned cycleIndex = 0;
    bool spearsUp = false;
    unsigned remainingTicks = 0;
    bool operator==(const ShangSpearTrap &) const = default;
};

struct ShangWaterAndTraps {
    bool waterslideOpen = false;
    bool playerOnSlide = false;
    std::array<ShangGeyserState, 2> geysers{};
    ShangMazeState maze{};
    std::vector<ShangSpearTrap> activeSpearTraps;
    bool waterfallActive = false;
    unsigned waterfallRemainingTicks = 0;
    unsigned waterfallSwitchMs = 0;
    bool operator==(const ShangWaterAndTraps &) const = default;
};

struct ShangFirePatch {
    Vector origin{};
    unsigned remainingTicks = 0;
    unsigned radius = 80;
    bool operator==(const ShangFirePatch &) const = default;
};

struct ShangNapalmLive {
    Vector origin{};
    Vector angles{};
    int health = 0;
    int maxHealth = 0;
    bool rising = false;
    bool wet = false;
    unsigned wetRemainingMs = 0;
    unsigned canExplodeRemainingMs = 0;
    bool exploding = false;
    bool operator==(const ShangNapalmLive &) const = default;
};

struct ShangSonicLive {
    Vector origin{};
    Vector angles{};
    int health = 0;
    int maxHealth = 0;
    unsigned screamCooldownMs = 0;
    bool operator==(const ShangSonicLive &) const = default;
};

enum class ShangMonkeyPhase : unsigned { Seeking = 0, Carrying = 1, AttackingPlayer = 2, Escaping = 3 };

struct ShangMonkeyLive {
    Vector origin{};
    Vector angles{};
    int health = 100;
    ShangMonkeyPhase phase = ShangMonkeyPhase::Seeking;
    unsigned endTimeRemainingMs = 0;
    unsigned attackRemainingMs = 0;
    std::string stolenPowerup;
    unsigned powerupGrabCount = 0;
    unsigned powerupCycleTicks = 0;
    bool powerupFreePerkEligible = false;
    bool operator==(const ShangMonkeyLive &) const = default;
};

struct ShangEncounters {
    unsigned nextNapalmSpawnRound = 5;
    int zombiesLeftBeforeNapalmSpawn = 0;
    unsigned nextSonicSpawnRound = 4;
    int zombiesLeftBeforeSonicSpawn = 0;
    bool specialZombieSpawnedThisRound = false;
    bool napalmForceSpawn = false;
    unsigned globalSonicScreamCooldownMs = 0;
    unsigned nextMonkeyStealRound = 1;
    unsigned monkeyEscapeCount = 0;
    unsigned monkeyEscapeWithPowerupCount = 0;
    std::optional<ShangNapalmLive> napalm;
    std::optional<ShangSonicLive> sonic;
    std::vector<ShangMonkeyLive> monkeys;
    std::vector<ShangFirePatch> firePatches;
    bool operator==(const ShangEncounters &) const = default;
};

inline bool IsShangSpecialActorClass(std::string_view className)
{
    return className == "actor_zombie_napalm" || className == "actor_zombie_sonic"
        || className == "actor_zombie_monkey_stealer";
}

inline bool IsMoonAstronautClass(std::string_view className)
{
    return className == "actor_zombie_moon_zombie_astronaut";
}

constexpr unsigned kMoonDiggerCount = 3;
constexpr unsigned kMoonDiggerTravelMs = 240000;
constexpr unsigned kMoonDiggerArmMs = 11000;
constexpr unsigned kMoonTeleporterCooldownMs = 120000;
constexpr unsigned kMoonPapGateMs = 30000;
constexpr unsigned kMoonMaxDatalogs = 6;

struct MoonCoreState {
    bool onMoon = true;
    bool everBeenOnMoon = true;
    bool firstTeleporterUsed = false;
    bool enterNml = false;
    bool teleporterUsed = false;
    int nmlLastRound = 1;
    int prevRoundZombies = 0;
    int lastPerkIndex = -1;
    int nmlTimer = 0;
    bool nmlDogsEnabled = false;
    bool startSupersprint = false;
    bool teleporterToNmlGateOpen = true;
    unsigned teleporterCooldownRemainingMs = 0;
    bool teleporterExitNmlGateOpen = false;
    bool papHackedThisVisit = false;
    unsigned papGateRemainingMs = 0;
    bool hasHackerPickupOrigin = false;
    Vector hackerPickupOrigin{};
    Vector hackerPickupAngles{};
    unsigned malfunctioningPadMask = 0;
    bool operator==(const MoonCoreState &) const = default;
};

enum class MoonDiggerPhase : unsigned { Idle = 0, Moving = 1, Lowering = 2, Digging = 3, Retracting = 4 };

struct MoonDiggerState {
    MoonDiggerPhase phase = MoonDiggerPhase::Idle;
    bool breached = false;
    bool blocked = false;
    bool hacked = false;
    bool hackedBeforeBreached = false;
    unsigned remainingMs = 0;
    Vector tracksOrigin{};
    bool operator==(const MoonDiggerState &) const = default;
};

struct MoonHazardState {
    unsigned brokenGlassMask = 0;
    unsigned breachedAudioZoneMask = 0;
    std::array<MoonDiggerState, kMoonDiggerCount> diggers{};
    bool diggerMoving = false;
    bool operator==(const MoonHazardState &) const = default;
};

struct MoonAstronautLive {
    Vector origin{};
    Vector angles{};
    int health = 0;
    int maxHealth = 0;
    unsigned headbuttCooldownMs = 0;
    bool operator==(const MoonAstronautLive &) const = default;
};

struct MoonSoloQuestState {
    bool ss1Done = false;
    bool oscButtonsFree = false;
    bool oscReleaseComplete = false;
    unsigned oscTermsHacked = 0;
    bool be1Started = false;
    bool be1Complete = false;
    Vector beOrigin{};
    bool ctt1Active = false;
    unsigned ctt1Fill = 0;
    unsigned ctt1MaxFill = 0;
    bool firstTanksCharged = false;
    bool samSwitchThrown = false;
    bool firstTanksDrained = false;
    bool samRevealed = false;
    unsigned platesPhase = 0;
    unsigned wirePhase = 0;
    unsigned datalogsCompleted = 0;
    bool carryingDatalog = false;
    bool operator==(const MoonSoloQuestState &) const = default;
};

enum class FiveHideawayPhase : unsigned { Closed = 0, Opening = 1, OpenWait = 2, WaitingPapUse = 3, Closing = 4 };
enum class FivePackDoorPhase : unsigned { Closed = 0, Opening = 1, OpenOccupied = 2, Closing = 3, PostResetCheck = 4 };

struct FiveDefconClock {
    unsigned stage = 0;
    unsigned countdownTicks = 0;
    unsigned hideawayTicks = 0;
    bool specialRoute = false;
    FiveHideawayPhase hideawayPhase = FiveHideawayPhase::OpenWait;
    unsigned hideawayMoveMs = 0;
    FivePackDoorPhase doorPhase = FivePackDoorPhase::Closed;
    unsigned doorMoveMs = 0;
    unsigned postResetTicks = 0;
    bool roomOccupied = false;
    bool packMachineInUse = false;
    bool bonfireReset = false;
    bool operator==(const FiveDefconClock &) const = default;
};

enum class FiveCoverPhase : unsigned { None = 0, MovingUp = 1, Rotating = 2 };

struct FiveBatteryCover {
    FiveCoverPhase phase = FiveCoverPhase::None;
    unsigned remainingMs = 0;
    Vector origin{};
    Vector angles{};
    float targetRoll = 0.0f;
    bool operator==(const FiveBatteryCover &) const = default;
};

struct FiveBatteries {
    std::array<std::string, 2> installed;
    std::string carried;
    std::array<FiveBatteryCover, 2> covers{};
    bool operator==(const FiveBatteries &) const = default;
};

struct MapMechanics {
    std::optional<unsigned> kinoLinks;
    unsigned kinoCooldownTicks = 0;
    bool kinoPowerSettled = false;
    bool kinoRoofSpawnersReady = false;
    std::optional<FactoryPads> factoryPads;
    std::optional<AsylumSpawn> asylumSpawn;
    std::optional<unsigned> ascensionLanderCredits;
    std::optional<AscensionDock> ascensionDock;
    bool ascensionLaunchComplete = false;
    // Zero means that the first perk was bought before the power was on.
    std::optional<unsigned> ascensionMonkeyPreviousRound;
    std::optional<AscensionLanderTransit> ascensionLanderTransit;
    std::optional<AscensionRocketState> ascensionRocket;
    std::optional<AscensionMonkeyState> ascensionMonkey;
    std::optional<AscensionCasimirState> ascensionCasimir;
    std::optional<SumpfHuts> sumpfHuts;
    std::optional<SumpfPeter> sumpfPeter;
    std::optional<unsigned> sumpfZiplineCooldown;
    bool sumpfZiplineUpper = false;
    bool sumpfZiplinePaid = false;
    bool sumpfZiplineLever = false;
    std::optional<unsigned> sumpfZiplineSwitchMs;
    std::optional<SumpfZiplineRide> sumpfZiplineRide;
    std::optional<SumpfVolFog> sumpfFog;
    std::optional<KinoReels> kinoReels;
    std::optional<KinoCurtainState> kinoCurtain;
    std::optional<KinoTeleport> kinoTeleport;
    std::optional<KinoRoofProgress> kinoRoof;
    std::optional<unsigned> factoryFlytrapFound;
    std::optional<FactoryFlytrapIntro> factoryFlytrapIntro;
    std::vector<CoastStair> coastStairs;
    std::optional<CoastFlingerClock> coastFlinger;
    std::vector<CoastZipline> coastZiplines;
    std::optional<unsigned> coastPapSearchTicks;
    std::optional<unsigned> coastPapPreviousPond;
    std::optional<float> coastWaterFreezeRatio;
    std::optional<CoastZiplineRide> coastZiplineRide;
    std::optional<CoastFlingerActive> coastFlingerActive;
    std::optional<CoastPapLive> coastPapLive;
    std::optional<CoastEnvironment> coastEnvironment;
    std::optional<CoastDirectorState> coastDirector;
    std::optional<CoastEggState> coastEgg;
    std::optional<ShangPapIdle> shangPapIdle;
    std::optional<ShangPerkLayout> shangPerkLayout;
    std::optional<ShangPowerCircuit> shangPowerCircuit;
    std::optional<ShangPapLive> shangPapLive;
    std::optional<ShangMinecart> shangMinecart;
    std::optional<ShangWaterAndTraps> shangWaterAndTraps;
    std::optional<ShangEncounters> shangEncounters;
    std::optional<MoonCoreState> moonCore;
    std::optional<MoonHazardState> moonHazards;
    std::optional<MoonAstronautLive> moonAstronaut;
    std::optional<MoonSoloQuestState> moonSoloQuest;
    std::optional<FiveElevators> fiveElevators;
    std::optional<FiveBatteries> fiveBatteries;
    std::optional<FiveDefconClock> fiveDefcon;
    std::optional<int> fivePreviousThiefRound;
    std::vector<NachtBarrel> nachtBarrels;
    bool fivePigDead = false;
    bool unsettled = false;
    bool operator==(const MapMechanics &) const = default;
};

struct Blade {
    std::string weapon;
    Vector origin{};
    Vector angles{};
    Vector pickupOrigin{};
    Vector pickupAngles{};
    bool operator==(const Blade &) const = default;
};

struct FlyingBlade {
    std::string weapon;
    Vector origin{};
    Vector angles{};
    Vector velocity{};
    unsigned remainingMs = 0;
    bool gravity = false;
    bool operator==(const FlyingBlade &) const = default;
};

struct AttachedBlade {
    std::string weapon;
    std::string actorClassname;
    unsigned boneIndex = 0;
    Vector relativeOrigin{};
    Vector relativeAngles{};
    int stickTimeMs = 0;
    unsigned actorIndex = 0;
    std::string boneName;
    bool actorBindingKnown = false;
    bool operator==(const AttachedBlade &) const = default;
};

struct PlantedMine {
    std::string weapon;
    Vector origin{};
    Vector angles{};
    int fuseMs = 0;
    unsigned modelVariant = 0;
    bool activationPending = false;
    bool operator==(const PlantedMine &) const = default;
};

struct FlyingMine {
    std::string weapon;
    Vector origin{};
    Vector angles{};
    Vector velocity{};
    int fuseMs = 0;
    unsigned modelVariant = 0;
    bool operator==(const FlyingMine &) const = default;
};

struct PowerupTimer {
    unsigned gameTicks = 0;
    float hudSeconds = 0;
    bool operator==(const PowerupTimer &) const = default;
};

struct BonfireSale {
    PowerupTimer countdown;
    bool forcedDefcon = false;
    bool operator==(const BonfireSale &) const = default;
};

constexpr unsigned kMaximumWallHackRollMs = 500;
enum class WallBuyKind : unsigned { Weapon, Bowie, Sickle, Claymore, Spikemore };

struct WallBuySlide {
    Vector origin{};
    unsigned remainingMs = 0;
    bool operator==(const WallBuySlide &) const = default;
};

struct WallBuyRoll {
    Vector angles{};
    unsigned remainingMs = 0;
    bool operator==(const WallBuyRoll &) const = default;
};

struct WallBuy {
    std::string target;
    std::string weapon;
    Vector triggerOrigin{};
    Vector modelOrigin{};
    Vector modelAngles{};
    std::optional<WallBuySlide> slide;
    WallBuyKind kind = WallBuyKind::Weapon;
    bool revealed = true;
    bool hacked = false;
    std::optional<WallBuyRoll> hackRoll;
    bool operator==(const WallBuy &) const = default;
};

enum class BossKind : unsigned { None = 0, Thief = 1, Monkey = 2, Director = 3, Astronaut = 4 };

struct BossController {
    BossKind kind = BossKind::None;
    unsigned phase = 0;
    int roundCount = 0;
    int prevRound = 0;
    int nextRound = 0;
    int activeCount = 0;
    int zombiesBeforeSpawn = 0;
    int deathCount = 0;
    int packsKilled = 0;
    bool active = false;
    bool intermission = false;
    bool freePerkFlag = false;
    bool enraged = false;
    unsigned waitTicks = 0;
    bool operator==(const BossController &) const = default;
};

constexpr unsigned kMaximumLiveOrdnance = 24;
constexpr unsigned kMaximumActiveBlockers = 16;
constexpr unsigned kPackAPunchTimeoutMs = 15000;

enum class LiveOrdnanceKind : unsigned {
    Grenade = 0, Projectile = 1, MonkeyBomb = 2, GerschDevice = 3, MatryoshkaDoll = 4, QuantumBomb = 5
};

struct LiveOrdnance {
    LiveOrdnanceKind kind = LiveOrdnanceKind::Grenade;
    std::string weapon;
    Vector origin{};
    Vector angles{};
    Vector velocity{};
    unsigned remainingMs = 0;
    unsigned modelVariant = 0;
    bool gravity = true;
    bool settled = false;
    bool poiActive = false;
    unsigned clusterRemaining = 0;
    unsigned clusterWaitMs = 0;
    bool operator==(const LiveOrdnance &) const = default;
};

enum class PackAPunchPhase : unsigned {
    Swallowing = 0, Upgrading = 1, Ejecting = 2, Offering = 3
};

struct ActivePackAPunch {
    PackAPunchPhase phase = PackAPunchPhase::Offering;
    std::string baseWeapon;
    std::string upgradeWeapon;
    Vector triggerOrigin{};
    unsigned remainingMs = 0;
    bool dualWield = false;
    bool operator==(const ActivePackAPunch &) const = default;
};

enum class ActiveBlockerKind : unsigned { Door = 0, Debris = 1, Airlock = 2 };

struct ActiveBlocker {
    ActiveBlockerKind kind = ActiveBlockerKind::Door;
    std::string target;
    unsigned remainingMs = 0;
    bool pathsConnected = true;
    bool operator==(const ActiveBlocker &) const = default;
};

struct WorldRuntime {
    std::optional<int> initialPower;
    std::optional<std::vector<WorldStep>> progression;
    std::optional<int> boxLocation;
    std::optional<int> boxUses;
    std::optional<int> boxMoves;
    std::optional<BoxAnchor> settledBox;
    std::optional<BoxLayout> boxLayout;
    std::vector<ActiveBox> activeBoxes;
    std::vector<Window> windows;
    bool windowsUnsettled = false;
    std::optional<unsigned> shangSwitchMask;
    std::vector<DefconSwitch> defconSwitches;
    std::optional<WeaponCabinet> weaponCabinet;
    std::optional<DropBag> dropBag;
    std::optional<DropPacing> dropPacing;
    std::vector<LiveDrop> liveDrops;
    std::vector<CoolingTrap> coolingTraps;
    bool trapsUnsettled = false;
    std::optional<MapAudio> mapAudio;
    std::optional<MapMechanics> mapMechanics;
    std::vector<Blade> blades;
    bool bladesUnsettled = false;
    std::vector<FlyingBlade> flyingBlades;
    std::vector<AttachedBlade> attachedBlades;
    bool plantedMines = false;
    std::vector<PlantedMine> settledMines;
    std::vector<FlyingMine> flyingMines;
    bool unknownWorldProvider = false;
    std::array<std::optional<PowerupTimer>, 2> powerupTimers{};
    std::optional<PowerupTimer> fireSale;
    std::optional<BonfireSale> bonfireSale;
    std::vector<WallBuy> revealedWallBuys;
    bool wallBuysUnsettled = false;
    bool blockersUnsettled = false;
    bool powerupsIdle = false;
    bool powerupsMeasured = false;
    std::optional<std::vector<std::string>> activeZones;
    bool ordinarySpawnsObserved = false;
    std::optional<OrdinarySpawns> ordinarySpawns;
    std::optional<BossController> bossController;
    std::vector<LiveOrdnance> liveOrdnance;
    std::optional<ActivePackAPunch> activePackAPunch;
    std::vector<ActiveBlocker> activeBlockers;
    bool operator==(const WorldRuntime &) const = default;
};

struct Capture {
    std::string map;
    std::uint32_t mapIdentity = 0;
    std::uint32_t scriptIdentity = 0;
    std::uint32_t stockScriptSources = 0;
    std::uint64_t generation = 0;
    std::int64_t timestamp = 0;
    int round = 0;
    int serverTime = 0;
    std::optional<int> remainingSpawns;
    std::optional<int> points;
    Vector origin{};
    Vector angles{};
    Vector velocity{};
    int health = 0;
    int maxHealth = 0;
    int movementType = 0;
    std::string activeWeapon;
    std::vector<Weapon> weapons;
    std::vector<Actor> actors;
    std::optional<std::vector<Blocker>> blockers;
    std::optional<PlayerRuntime> player;
    std::optional<WaveRuntime> wave;
    std::optional<WorldRuntime> world;
    bool unknownActorProvider = false;
    bool unknownPlayerProvider = false;
    bool unknownWorldProvider = false;
    bool operator==(const Capture &) const = default;
};

enum class SlotState { Empty, Valid, Unreadable };
struct SlotRevision {
    std::uint64_t generation = 0;
    std::uint32_t checksum = 0;
    bool operator==(const SlotRevision &) const = default;
};
constexpr unsigned kThumbnailWidth = 160;
constexpr unsigned kThumbnailHeight = 90;
using Thumbnail = std::array<std::uint8_t, kThumbnailWidth * kThumbnailHeight * 4>;

struct Slot {
    SlotState state = SlotState::Empty;
    std::optional<Capture> capture;
    SlotRevision revision;
    bool recovered = false;
};

struct ResolvedWeapon {
    unsigned index;
    int clipIndex;
    int ammoIndex;
    unsigned alternate;
    bool selectable;
};

struct AmmoAmount {
    int id;
    int count;
    bool operator==(const AmmoAmount &) const = default;
};

struct Loadout {
    std::vector<unsigned> held;
    std::vector<AmmoAmount> clips;
    std::vector<AmmoAmount> reserves;
    unsigned selected = 0;
};

bool BuildLoadout(const Capture &capture,
    const std::function<std::optional<ResolvedWeapon>(std::string_view)> &byName,
    const std::function<std::optional<ResolvedWeapon>(unsigned)> &byIndex,
    Loadout &out, std::string &error);
bool IsBlockerKind(std::string_view kind);
const char *BlockerKind(WorldAction action);
bool IsMapSupported(std::string_view map);
bool CanRestorePlayer(const Capture &capture, bool allowPoweredMoon = false);
bool CanRestartWave(const Capture &capture);
bool WaveNeedsWorldReplay(const Capture &capture);
bool CanResumeRemainingWave(const Capture &capture);
bool SupportsOrdinaryActorRestore(std::string_view map);
bool CanRestoreOrdinaryActors(const Capture &capture);
bool IsStockLiveDrop(std::string_view name);
bool IsStockBlade(std::string_view weapon);
const char *PowerSwitch(std::string_view map);
unsigned PowerOpenedDoorTriggers(std::string_view map, const WorldStep &step);
const Blocker *FindBlocker(const Capture &capture, const WorldStep &step);
bool CanRestoreWorld(const Capture &capture, bool allowAttachedBlades = false);
bool CanLoadCapture(const Capture &capture, RestoreMode mode);
bool EncodeCapture(const Capture &capture, std::string &bytes, std::string &error);
bool DecodeCapture(std::string_view bytes, Capture &capture, std::string &error);
Slot ReadSlot(const std::filesystem::path &root, std::string_view map, unsigned slot, bool previous = false);
std::unique_ptr<Thumbnail> ReadSlotThumbnail(const std::filesystem::path &root, std::string_view map,
    unsigned slot, SlotRevision revision);
bool WriteSlot(const std::filesystem::path &root, unsigned slot, Capture capture, bool overwrite, std::string &error,
    std::optional<SlotRevision> expected = {}, SlotRevision *published = nullptr, const Thumbnail *thumbnail = nullptr);
bool WriteNextSlot(const std::filesystem::path &root, Capture capture, unsigned &slot, std::string &error,
    const Thumbnail *thumbnail = nullptr, SlotRevision *published = nullptr);
bool DeleteSlot(const std::filesystem::path &root, std::string_view map, unsigned slot, std::string &error);
}
