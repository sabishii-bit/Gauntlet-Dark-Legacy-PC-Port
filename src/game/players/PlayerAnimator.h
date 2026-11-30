#pragma once

#include <array>
#include <optional>
#include <string_view>

#include "engine/assets/AnimationSet.h"
#include "engine/core/Types.h"
#include "engine/world/AnimationPlayer.h"
#include "engine/world/TreePose.h"

#include "game/players/PlayerDeeds.h" // IWYU pragma: export

namespace gdl::game {

/** What a player's stick asks of the body. */
enum class PlayerMotion : u8 { Stand, Walk, Run };

/** How far the nearest thing to strike lies: within a swing, within a step, or beyond. */
enum class MeleeRange : u8 { Beyond, Step, Swing };

/** What a close attack knows of the nearest thing to strike (AnimAction's collision bits). */
struct MeleeSense {
    MeleeRange range = MeleeRange::Swing;
    bool low = false; ///< short enough, and near enough, for a low strike
    f32 yaw = 0.0f;   ///< the way to it against the facing, from -pi to pi
    bool operator==(const MeleeSense&) const = default;
};

/** What a completed swing does to what it strikes. */
enum class MeleeBlow : u8 {
    None,
    Plain, ///< the character's own harm
    Heavy, ///< twice it, knocking back
    Kick,  ///< its own harm, knocking a short body down
    Power  ///< three times it, knocking down
};

/** Which way a strafing character steps, against the way it faces. */
enum class StrafeWay : u8 { None, Forward, Back, Left, Right };

/** Whether a body just bound plays its entrance (`START`) before anything else, or stands at
 * its stance at once. */
enum class Entrance : u8 { Play, Skip };

/**
 * The actions a character's body plays, sequenced the way the original game does: the
 * entrance once as the level begins, the stance loop, a fidget after a minute standing still
 * and a second one twenty seconds later that then loops, the two halves of the walk and run
 * cycles taking turns, and the throw of its weapon while the attack is held (a wind-up cut
 * short at its second frame, the release, whose end lets the weapon go, and the recovery,
 * after which the next throw starts or the body eases back to its stance), and a potion
 * used where it stands or thrown (a raising of the hand, then a release whose start is the
 * moment the magic goes off or the bottle flies), and a legend item let fly with one of
 * those gestures or the special shot, nothing else leaving the hand. Each tick the
 * request becomes a decision (which action, when it may cut in, whether it loops, how long
 * it blends), the sequence steps, and the pose is evaluated for drawing.
 */
class PlayerAnimator {
    friend void visitNativeState(NativeStateDigest& digest, const PlayerAnimator& value);

public:
    enum class Action : u8 {
        Ready,
        Idle1,
        Idle2,
        Idle2Loop,
        Walk1,
        Walk2,
        Run1,
        Run2,
        Start,
        Throw,       ///< the wind-up from a stand
        ThrowMoving, ///< the wind-up cut in from a first half of walking or running
        ThrowRelease,
        ThrowMovingRelease,
        ThrowRecover,
        ThrowMovingRecover,
        UsePotion, ///< the hand raised
        UsePotionRelease,
        ThrowPotion,
        ThrowPotionRelease,
        Death,    ///< falls and stays down
        HitReact, ///< recoils from a blow
        Stun,     ///< reels, stunned
        TurboStrong,
        TurboFull,
        Shove,
        DefendRaise, ///< the guard coming up
        Defend,      ///< held up, which is when it blocks
        DefendLower,
        StrongThrow, ///< the strong throw's wind-up, at whose end the weapon leaves
        StrongThrowRecover,
        // Strafing, two half cycles a way, in the order of StrafeWay; then the same attacking.
        StrafeForward1,
        StrafeForward2,
        StrafeBack1,
        StrafeBack2,
        StrafeLeft1,
        StrafeLeft2,
        StrafeRight1,
        StrafeRight2,
        StrafeShootForward1,
        StrafeShootForward2,
        StrafeShootBack1,
        StrafeShootBack2,
        StrafeShootLeft1,
        StrafeShootLeft2,
        StrafeShootRight1,
        StrafeShootRight2,
        FallBack, ///< onto its back
        GetUpBack,
        FallForward, ///< onto its face
        GetUpForward,
        SpecialShot, ///< the special shot's wind-up, at whose end the legend item leaves
        SpecialShotRecover,
        SpikeHit, ///< native action 129 plays HITREACT, not the unused SPIKEHIT sequence
        Grabbed,
        WebReact,
        Quick1,
        Quick2,
        Quick3,
        Quick2Recover,
        Quick3Recover,
        SlowStart,
        SlowSwing,
        SlowRecover,
        LowKick,
        LowKickRecover,
        Low1,
        Low2,
        LowRecover,
        // The quick swings turned to a side or behind, in the table's own order: the first
        // of each pair follows the first and third swings, the second follows the second.
        Right,
        Right2,
        RightRecover,
        Right2Recover,
        Left,
        Left2,
        LeftRecover,
        Left2Recover,
        Turn,
        Turn2,
        TurnRecover,
        Turn2Recover,
        TurnLeft,
        TurnLeft2,
        TurnLeftRecover,
        TurnLeft2Recover,
        Spin, ///< the third strong press of a chain
        SpinRecover,
        Step1, ///< a swing that steps into what is a pace away
        Step2,
        Step3,
        Step2Recover,
        Step3Recover,
        WalkStrike, ///< the step cut in from a second half of walking or running
        WalkStrikeRecover,
        PowerClose, ///< a strong press after the first swing of a chain
        PowerCloseRecover,
        PowerMed, ///< after the second
        PowerMedRecover,
        PowerLow, ///< the close one at something short
        PowerLowRecover,
        SpecialShotRepeat,
        Hammer,
        HammerRecover,
        Breathe,
        BreatheRecover,
        FireLeft,
        FireLeftRecover,
        FireRight,
        FireRightRecover,
        Pick,             ///< a hand to the ground for what was taken, at full pace
        Gag,              ///< STUN2, looped while it lasts
        ShieldReady,      ///< the stance with a shield on the arm
        ShieldRun,        ///< and its gait, walking or running
        DeathGrabStart,   ///< the hands going out to Death
        DeathGrab,        ///< held on him, looped
        DeathGrabRelease, ///< and let go
        Whirled,          ///< flung up by a whirlwind (P_WHIRLWIND), then up again
        Pushed,           ///< shoved by another member, in place of standing or walking
        // The two-player combo: the grabber's move, then what its partner plays, in the
        // original's order (COMBOACT1..3, COMBOWAR1..COMBOJES).
        ComboAct1,
        ComboAct2, ///< the dwarf's ride, looped while it lasts
        ComboAct3,
        ComboWar1, ///< in the warrior's hands
        ComboWar2, ///< the pinball, looped while it flies
        ComboWar3, ///< and its landing
        ComboVal,  ///< lifting the valkyrie
        ComboWiz,  ///< in the wizard's hands
        ComboArc,  ///< lifting the archer
        ComboDwf1, ///< the dwarf climbing on
        ComboDwf2, ///< the charger, looped while it is steered
        ComboDwf3, ///< and its end
        ComboKni,  ///< in the knight's hands
        ComboSor,  ///< in the sorceress's
        ComboJes   ///< in the jester's
    };
    /** The foot that came down as a stepping cycle ended. */
    enum class Foot : u8 { None, First, Second };

    /** Native action-machine state at a completed simulation tick. No pointers,
     * assets or world side effects are owned here. Presentation blending restarts
     * from the corrected pose; decision clocks, input latches and releases resume
     * exactly when the retained inputs are replayed. */
    struct Checkpoint {
        static constexpr s32 kMaxTicks = static_cast<s32>(AnimationPlayer::kCheckpointSeconds * 60);
        static constexpr f32 kMaxGuardArmor = 1000;
        AnimationPlayer::Checkpoint animation;
        Action action = Action::Ready;
        Action paceAction = Action::Ready;
        Foot footfall = Foot::None;
        MeleeBlow meleeBlow = MeleeBlow::None;
        MeleeSense melee;
        s32 character = -1;
        s32 chain = 0;
        s32 potionThrowTicks = 0;
        s32 comboClass = -1;
        s32 stillTicks = 0;
        s32 fidgetTicks = 0;
        PlayerDeed itemReleased = PlayerDeed::None;
        StrafeWay strafe = StrafeWay::None;
        f32 guardArmor = 5;
        f32 attackSeconds = 0;
        f64 phaseSeconds = 0;
        f32 shotFrame = 0;
        bool entered = true;
        bool released = false;
        bool attackBegan = false;
        bool quickPress = false;
        bool strongPress = false;
        bool quickHeld = false;
        bool strongHeld = false;
        bool moved = false;
        bool shielded = false;
        bool pushed = false;
        bool potionUsed = false;
        bool potionThrown = false;
        bool potionThrowReleased = false;
        bool dead = false;
        bool turboBegan = false;
        bool strongReleased = false;
        bool potionShielded = false;
        bool shieldAsked = false;
        bool legendAsked = false;
        bool legendReleased = false;
        bool superReleased = false;
        bool superHeld = false;
        bool rapid = false;
        bool speed = false;
        bool comboRide = false;
        bool potionLatch = false;
        bool valid() const;
        bool operator==(const Checkpoint&) const = default;
    };
    Checkpoint checkpoint() const;
    /** The stance blend retains an arbitrary source pose, including a prior
     * interrupted blend. A sequence/frame pair cannot reconstruct that source. */
    struct TransitionPose {
        TreePose::Checkpoint current;
        TreePose::Checkpoint previous;
        bool valid() const;
        bool operator==(const TransitionPose&) const = default;
    };
    std::optional<TransitionPose> transitionPose() const;
    /** Requires a bound trusted class tree. Failure does not mutate the animator. */
    bool restore(const Checkpoint& state);
    static constexpr usize kActionCount = static_cast<usize>(Action::ComboJes) + 1;
    static constexpr std::array<std::string_view, kActionCount> kSequenceNames{
        "READY",        "IDLE1",        "IDLE2",        "IDLE2_LOOP",   "WALK1",
        "WALK2",        "RUN1",         "RUN2",         "START",        "THROW1S",
        "THROW2S",      "THROW1",       "THROW2",       "THROW1R",      "THROW2R",
        "MAGICS",       "MAGICR",       "THROWPOTIONS", "THROWPOTIONR", "DEATH",
        "HITREACT",     "STUN1",        "ATTPWRB",      "ATTPWRC",      "SHOVE",
        "DEFEND1",      "DEFEND2",      "DEFENDR",      "ATTPWRATHROW", "ATTPWRATHROWR",
        "STRAFE_WLKF1", "STRAFE_WLKF2", "STRAFE_WLKB1", "STRAFE_WLKB2", "STRAFE_WLKL1",
        "STRAFE_WLKL2", "STRAFE_WLKR1", "STRAFE_WLKR2", "STRAFE_ATKF1", "STRAFE_ATKF2",
        "STRAFE_ATKB1", "STRAFE_ATKB2", "STRAFE_ATKL1", "STRAFE_ATKL2", "STRAFE_ATKR1",
        "STRAFE_ATKR2", "FALLDOWN",     "GETUP",        "FALLFRNT",     "GETUP2",
        "SSHOT1",       "SSHOTR",       "HITREACT",     "GRABBED",      "WEBREACT",
        "ATTQUICK1",    "ATTQUICK2",    "ATTQUICK3",    "ATTQUICK2R",   "ATTQUICK3R",
        "ATTSTART",     "ATTSLOW1",     "ATTSLOW1R",    "ATTLOWK",      "ATTLOWKR",
        "ATTLOW1",      "ATTLOW2",      "ATTLOWR",      "ATTQ3RIGHT",   "ATTQ2RIGHT",
        "ATTQ3RIGHTR",  "ATTQ2RIGHTR",  "ATTQ3LEFT",    "ATTQ2LEFT",    "ATTQ3LEFTR",
        "ATTQ2LEFTR",   "ATTQ2180",     "ATTQ3180",     "ATTQ2180R",    "ATTQ3180R",
        "ATTQ2180L",    "ATTQ3180L",    "ATTQ2180LR",   "ATTQ3180LR",   "ATT360",
        "ATT360R",      "ATTSTEP1",     "ATTSTEP2",     "ATTSTEP3",     "ATTSTEP2R",
        "ATTSTEP3R",    "ATTWALK2",     "ATTWALK2R",    "ATTPWRACLOSE", "ATTPWRACLOSER",
        "ATTPWRAMED",   "ATTPWRAMEDR",  "ATTPWRALOW",   "ATTPWRALOWR",  "SSHOT2",
        "ATTCHOP",      "ATTCHOPR",     "ATTBREATHE",   "ATTBREATHER",  "ATTFIREL",
        "ATTFIRELR",    "ATTFIRER",     "ATTFIRERR",    "PICK",         "STUN2",
        "SHIELD_READY", "SHIELD_RUN",   "DEATHGRABS",   "DEATHGRAB",    "DEATHGRABR",
        "FLYUP",        "PUSHED",       "COMBOACT1",    "COMBOACT2",    "COMBOACT3",
        "COMBOWAR1",    "COMBOWAR2",    "COMBOWAR3",    "COMBOVAL",     "COMBOWIZ",
        "COMBOARC",     "COMBODWF1",    "COMBODWF2",    "COMBODWF3",    "COMBOKNI",
        "COMBOSOR",     "COMBOJES"};
    /** How many rows the original's action table has (0x80126C68, READY to GRABBED). */
    static constexpr usize kNativeActionCount = 149;
    /** Each action's row of the original's action table, the number PlayerData +0x208 holds
     * while it plays; where the table repeats a sequence, the row PlayerMotion and
     * DoPlayerAction use for it (the plain throw's THROW1S 92, from a stride THROW2S 94). */
    static constexpr std::array<u8, kActionCount> kNativeActions{
        0,   1,   2,   3,   17,  18,  19,  20,  124, 92,  94,  95,  96,  97,  98,  115, 116,
        117, 118, 126, 130, 127, 86,  87,  8,   119, 120, 121, 99,  100, 9,   10,  11,  12,
        13,  14,  15,  16,  71,  72,  73,  74,  75,  76,  77,  78,  131, 132, 133, 134, 107,
        109, 129, 148, 128, 39,  40,  41,  42,  43,  32,  33,  34,  82,  83,  79,  80,  81,
        44,  45,  46,  47,  48,  49,  50,  51,  52,  53,  54,  55,  56,  57,  58,  59,  60,
        61,  62,  63,  64,  65,  66,  69,  70,  35,  36,  37,  38,  84,  85,  108, 112, 113,
        110, 111, 103, 104, 105, 106, 28,  122, 21,  22,  29,  30,  31,  135, 26,  88,  89,
        90,  136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147};
    /** The first of the rows a partner is never taken from in the original (ATTPWRALOW, then
     * the turbo moves and the combo move), the row after them (THROW1S), and the first of
     * the rows from which none is taken again (SSHOT1): fn_80088EF4, 0x80089010. */
    static constexpr u8 kNativePowerLow = 84;
    static constexpr u8 kNativeThrow = 91;
    static constexpr u8 kNativeSpecialShot = 107;
    static constexpr f32 kReleaseFrame = 2.0f;     ///< of the wind-up, from which it gives way
    static constexpr f32 kGagHold = 10.0f;         ///< frames of retching before anything cuts in
    static constexpr s32 kFidgetTicks = 1800;      ///< standing still before the first fidget
    static constexpr s32 kSecondFidgetTicks = 600; ///< after the first before the second
    static constexpr f32 kRunMagnitude = 0.75f;    ///< stick beyond this runs
    static constexpr f32 kStanceBlend = 2.0f / 30.0f; ///< seconds a body eases back into its stance

    /** Takes the class tree's sequences; false when it has no stance. With `Entrance::Play`
     * the entrance sequence plays before anything else. */
    bool bind(const TreeInfo& tree, Entrance entrance = Entrance::Play);
    void unbind();
    bool bound() const { return m_tree != nullptr; }
    /** Prediction can restore only ordinary locomotion, never an attack/event cursor. */
    static bool locomotion(Action action);
    static bool rollbackTurboAction(Action action);
    /** A plain charge also needs a host-certified ram-free movement region;
     * it drains the meter rather than executing the B/C strike timeline. */
    static bool rollbackShoveAction(Action action);

    /** Steps `ticks` of the game clock (`seconds` long) under `motion`, throwing while
     * `attack` is held. */
    void update(PlayerMotion motion, s32 ticks, f32 seconds, bool attack = false) {
        update(motion, ticks, seconds, attack ? PlayerDeed::Attack : PlayerDeed::None);
    }
    /** Steps under `motion` and `deed`. `potionHeld` says a potion button is still held: the
     * potion gone for its press then asks for no other, whatever the deed, until every potion
     * button is up (fn_80088938, 0x80088B50-0x80088B60); without it the deed alone says so. */
    void update(PlayerMotion motion, s32 ticks, f32 seconds, PlayerDeed deed,
                bool chainHeldMelee = false, bool potionHeld = false);
    /** What the close attack knows of its nearest target, set before each update. */
    void setMelee(const MeleeSense& sense) { m_melee = sense; }
    /** The class of the partner making the combo this body is held or thrown in (which
     * COMBO sequence it plays), and whether the dwarf's ride is to go on (COMBOACT2 loops
     * while it is). Set before each update. */
    void setCombo(s32 grabberClass, bool ride) {
        m_comboClass = grabberClass;
        m_comboRide = ride;
    }
    /** Whether the body is making its class's combo move (COMBOACT1..3). */
    bool comboing() const;
    /** Whether the body is in a partner's combo: held, flying or landing. */
    bool comboBound() const;
    /** Whether the body is the warrior's pinball or the dwarf's charger. */
    bool comboThrown() const {
        return m_current == Action::ComboWar2 || m_current == Action::ComboDwf2;
    }
    /** Whether a partner may take hold of the body now: its entrance played and its action
     * one a partner may be taken from (takeableIn). */
    bool comboTakeable() const { return m_entered && takeableIn(m_current); }
    /** Whether a partner may be taken from `action` (fn_80088EF4, 0x80089010): the original
     * refuses its rows 84 to 90 (the low power swing, the turbo moves, the combo move) and
     * those from 107 (the special shot, the hammer and breath, potions, the guard, the gag,
     * the entrance, death, the reactions and a partner's combo); a charge, a strong throw or
     * a gauntlet's shot is taken. None outside the actions. */
    static bool takeableIn(Action action);
    /** Whether a knock or a shove leaves the body where it stands (plantedIn). */
    bool planted() const { return plantedIn(m_current); }
    /** Whether `action` is in the original's attack categories 11 and 12 (the turbo moves, the
     * special shot, the hammer, the breath and the combo; PlayerAttackType, 0x800ADBFC), in
     * which PlayerMotion carries the body by its walk alone, leaving the knock and the shove
     * out (0x80081860-0x80081888). None outside the actions. */
    static bool plantedIn(Action action);
    /** What a partner held by a grabber of `grabberClass` plays (PlayerMotion's case 38). */
    static Action comboHeldActionOf(s32 grabberClass);
    /** What a partner let go of by one plays (case 39): only the warrior's and the dwarf's. */
    static Action comboThrownActionOf(s32 grabberClass);
    /** Whether the body is holding Death, or reaching for him or letting him go. */
    bool grabbingDeath() const;
    /** Whether a shield is borne on the arm: the stance and gait are the shield's. */
    void setShielded(bool shielded) { m_shielded = shielded; }
    /** Whether another member is pushing the body along: standing, walking or running, it
     * shows being pushed instead (P_PUSHED, pmotion.c 2042). Set before each update. */
    void setPushed(bool pushed) { m_pushed = pushed; }
    /** The character whose body this is: some classes keep their feet in the power swings. */
    void setCharacter(s32 character);
    /** Which way the character strafes from now on (none: it walks and runs as ever). Set
     * before each update: moving, it steps that way with its facing held, and an attack asked
     * of it is made as it goes. */
    void setStrafe(StrafeWay way) { m_strafe = way; }
    /** Whether the body is in a strafing step, shooting or not. */
    bool strafing() const;
    /** Whether the body is off its feet or getting back onto them. */
    bool floored() const;
    /** Whether this tick's step began a shield potion's release. */
    bool potionShielded() const { return m_potionShielded; }

    static PlayerMotion motionFor(f32 stickMagnitude);

    Action action() const { return m_current; }
    /** Whether this action belongs to the attack groups that provoke a creature's block. */
    static bool isBlockableAttack(Action action);
    /** Whether the body is anywhere in a throw; its feet stay where they are meanwhile. */
    bool throwing() const { return isThrow(m_current); }
    /** Whether the body is busy with a potion. */
    bool conjuring() const;
    /** Whether the body is falling dead or lies dead; nothing else is asked of it then. */
    bool dying() const { return m_current == Action::Death; }
    /** Whether it has finished falling (at once for a class with no such sequence). */
    bool dead() const { return m_dead; }
    /** Whether this tick's step began a potion's release: its magic goes off, or it flies. */
    bool potionUsed() const { return m_potionUsed; }
    bool potionThrown() const { return m_potionThrown; }
    /** Held game ticks during the potion's wind-up; frozen on first release. */
    s32 potionThrowTicks() const { return m_potionThrowTicks; }
    /** Whether a potion has gone for the press of its button still held: until the button
     * comes up it asks for no other. */
    bool potionLatched() const { return m_potionLatch; }
    /** Whether the weapon has left the hand and the body is recovering from the throw. */
    bool recovering() const {
        return m_current == Action::ThrowRecover || m_current == Action::ThrowMovingRecover;
    }
    /** Whether this tick's step ended a release: the moment the weapon flies. */
    bool released() const { return m_released; }
    /** Whether this tick's step began a swing, a throw's wind-up, the special shot or a shooting
     * strafe half; never a legend item's gesture, its special shot included, through which the
     * original's rite skips what reads the mark (0x80083D74-0x800846D4). */
    bool attackBegan() const { return m_attackBegan; }
    /** Whether starting `action` begins an attack: the rows whose start the original marks in
     * act_bits (DoPlayerAction). None outside the actions. */
    static bool beginsAttack(Action action);
    bool meleeing() const { return isMelee(m_current); }
    /** One contact at the completed swing, never a projectile release. */
    bool meleeStruck() const { return m_meleeBlow != MeleeBlow::None; }
    /** What this tick's completed swing does to what it strikes. */
    MeleeBlow meleeBlow() const { return m_meleeBlow; }
    /** Strikes counted into the current chain of close attacks (none outside one). */
    s32 meleeChain() const { return m_chain; }
    /** Whether unpressed walking/running may begin a contact swing. Buffered attack
     * edges and actions already owning the body must finish first. */
    bool canAutoMelee() const;
    static bool isMelee(Action action);
    /** How long the attack had been going when the weapon was let go. */
    f32 attackSeconds() const { return m_attackSeconds; }
    /** The arrival is pending or still playing; player input must wait. */
    bool entering() const { return !m_entered || m_current == Action::Start; }
    /** How much of its pace the body's next step takes: the share left by the action that was
     * current as the last update began (DoPlayerAction stores A48 by its entry action, and
     * PlayerMotion steps by it before the next call's DoPlayerAction), so a new action paces
     * the step two updates after it begins. */
    f32 moveScale() const;
    /** Whether the stick steers the body's next step at all, by the action moveScale answers
     * for: DoPlayerAction leaves it no share (A50) past the original's attacks, the potions,
     * the guard, retching, the entrance, the reactions and a partner's combo among them, the
     * web and the dwarf's ride aside. Unsteered, the stick neither moves nor turns the body. */
    bool steers() const;
    static constexpr f32 kChargePace = 1.5f;
    static constexpr f32 kRunPace = 1.3f;      ///< a run covers more ground than a walk
    static constexpr f32 kStrafePace = 0.667f; ///< strafing steps, shooting or not
    static constexpr f32 kWebPace = 0.4f;
    static constexpr f32 kQuickMeleePace = 0.25f;
    // The stationary heavy-throw control policy also covers its recovery. Retail
    // PWRA_THROW/PWRA_THROW_R used .25 here (DoPlayerAction's A48).
    static constexpr f32 kStrongThrowPace = 0.0f;
    /** How far the current action lets the body turn toward the stick: none, part of the way
     * each 30 Hz frame, or all of it. */
    f32 turnScale() const;
    bool running() const { return m_current == Action::Run1 || m_current == Action::Run2; }
    /** Whether the body is in a stepping swing or recovering from one: it carries on at half
     * its pace with the stick let go. */
    bool lunging() const;
    /** Web contact suppresses attacks, but leaves a slow escape walk. */
    bool webbed() const { return m_current == Action::WebReact; }
    /** Whether the guard is coming up, up or going down; the feet stay put throughout. */
    bool guarding() const {
        return m_current == Action::DefendRaise || m_current == Action::Defend ||
               m_current == Action::DefendLower;
    }
    /** Whether the guard is up, which is when it takes the force out of a blow. */
    bool defending() const { return m_current == Action::Defend; }
    /** Whether the body is shoving, which takes half the force out of a blow. */
    bool shoving() const { return m_current == Action::Shove; }
    /** Whether the last update began in the charge: PlayerMotion shoves by the action its frame
     * began in (anim, pmotion.c 928, 1698), as the party's motion rams by it. */
    bool chargeFrame() const { return m_paceAction == Action::Shove; }
    /** Whether the body is in a turbo move, which plays through with nothing else heeded. */
    bool turboing() const {
        return m_current == Action::TurboStrong || m_current == Action::TurboFull ||
               m_current == Action::Shove || strongThrowing() || specialShooting() ||
               itemAttacking() || comboing();
    }
    /** Whether the body is in the special shot or recovering from it. */
    bool specialShooting() const {
        return m_current == Action::SpecialShot || m_current == Action::SpecialShotRecover ||
               m_current == Action::SpecialShotRepeat;
    }
    /** Attack-state invulnerability, including combo release/landing. Ordinary strong
     * throws, power swings and shoves remain vulnerable despite locking their animation. */
    bool damageProtected() const {
        return m_current == Action::TurboStrong || m_current == Action::TurboFull ||
               specialShooting() || m_current == Action::Hammer ||
               m_current == Action::HammerRecover || m_current == Action::Breathe ||
               m_current == Action::BreatheRecover || comboing() || comboBound();
    }
    /** Whether the body is making a legend item's gesture: the moment its wind-up ends is
     * `legendReleased`, and no potion or weapon goes with it. */
    bool castingLegend() const { return m_legendAsked; }
    bool legendReleased() const { return m_legendReleased; }
    bool superReleased() const { return m_superReleased; }
    bool itemAttacking() const;
    PlayerDeed itemReleased() const { return m_itemReleased; }
    /** Item animation multipliers are latched when the next sequence starts;
     * movement, simulation and transition clocks remain unchanged. */
    void setAttackSpeed(bool rapid, bool speed) {
        m_rapid = rapid;
        m_speed = speed;
    }
    /** Scaled retail armor (0..5), which sets the block phase's duration. */
    void setGuardArmor(f32 armor) { m_guardArmor = armor; }
    /** Whether the body is in the strong throw or recovering from it. */
    bool strongThrowing() const {
        return m_current == Action::StrongThrow || m_current == Action::StrongThrowRecover;
    }
    /** Whether this tick's step ended the strong throw's wind-up: the weapon flies. */
    bool strongReleased() const { return m_strongReleased; }
    /** Whether this move has a sequence and may interrupt the current action.
     * Turbos and special attacks can replace ordinary attacks, not other special moves. */
    bool canBegin(PlayerDeed deed) const;
    /** The action a turbo deed plays; the stance for any other deed. */
    static Action turboActionOf(PlayerDeed deed);
    /** The first half of the strafing step `way`, shooting or not. */
    static Action strafeStep(StrafeWay way, bool shooting);
    /** The first half of a walking, running or strafing half cycle, and its other half. Any
     * other action is its own first half and has none (the stance). */
    static Action firstHalfOf(Action step);
    static Action otherHalfOf(Action step);
    /** Whether this tick's step began a turbo move: the meter pays for it then. */
    bool turboBegan() const { return m_turboBegan; }
    /** Whether a hit reaction owns the animation. Webs still permit slow movement. */
    bool reacting() const {
        return m_current == Action::HitReact || m_current == Action::Stun ||
               m_current == Action::SpikeHit || m_current == Action::Grabbed ||
               m_current == Action::WebReact || floored();
    }
    /** The footfall this tick, if a half cycle of walking or running, or a cycle of the
     * shield's gait or the charge, just ended. */
    Foot footfall() const { return m_footfall; }
    const TreePose& pose() const { return m_pose; }
    /** Visual-only fractional pose, interpolated between simulation updates. Gameplay
     * attachments and attack windows must continue to use pose() and frame(). */
    void evaluatePresentation(TreePose& out, f32 alpha = 1.0f) const;
    /** Continue only the current sequence/transition during imported departure.
     * No action decision is applied and no gameplay release is emitted. */
    void advancePresentation(f32 seconds);
    const AnimationPlayer& player() const { return m_player; }
    s32 stillTicks() const { return m_stillTicks; }
    s32 fidgetTicks() const { return m_fidgetTicks; }
    /** The sequence an action plays, falling back to the stance when the tree lacks it. */
    u32 sequenceOf(Action action) const;

private:
    /** When a decided action may start: the original's four cut-in rules. */
    enum class Cut : u8 { WhenDoneIfDifferent, WhenDone, IfDifferent, Now };

    /** How the current action answers a request. */
    struct Decision {
        explicit Decision(Action request = Action::Ready) : action(request), requested(request) {}
        Action action;
        Action requested; ///< before follow-up/refinement, for native item-speed eligibility
        Cut cut = Cut::WhenDoneIfDifferent;
        bool repeat = false;
        bool shotBoundary = false; ///< timed ranged continuation, not an input interrupt
        f32 transition = 0.0f;
        f32 startFrame = 0.0f;
    };

    /** What the animator knows of one action: the run it belongs to, its attack category, the
     * pace and turn it leaves the body, what its swing does, what it gives way to by itself and
     * when, a half cycle's foot and other half, and its traits. */
    struct ActionInfo;
    /** The row of `action`; the row of no family, category or trait outside the actions. */
    static const ActionInfo& info(Action action);
    static bool isThrow(Action action);
    /** Native attack categories 1..10, excluding an active legend-item gesture. */
    bool ordinaryAttack() const;
    /** Whether the gag still holds every request off: STUN2 lets nothing cut in before its
     * kGagHold-th frame unless its cycle is over (DoPlayerAction 0x800ACDD8-0x800ACE0C). */
    bool retchHolds() const;
    Decision decide(Action requested) const;
    /** What the current action gives way to by itself, the request aside from cutting
     * in: a chain's next swing, a wind-up's release, a loop's next cycle. */
    Decision continuation(Action requested) const;
    /** Where `requested` cuts the current action short at once rather than waiting
     * for its end: a partner's combo, a potion, an attack, Death's grab. */
    void applyCutIns(Action requested, Decision& d) const;
    f32 readyTransition() const;
    Action meleeRequest(PlayerDeed deed, bool moved) const;
    Action chainAfter(Action swing) const;
    Action refine(Action action) const;
    static Action powerOf(s32 chain);
    bool playable(Action action) const;
    /** A strong press buffered within a chain: the next swing is a power one. */
    bool buffered() const { return m_strongPress && m_chain != 0; }
    f32 animationDuration(const Decision& decision) const;
    void play(const Decision& decision, f32 seconds);

    const TreeInfo* m_tree = nullptr;
    std::array<s32, kActionCount> m_sequences{};
    Action m_current = Action::Ready;
    Action m_paceAction = Action::Ready; ///< current as the last update began: it paces the step
    Foot m_footfall = Foot::None;
    bool m_entered = true; ///< the entrance has played (or was not asked for)
    bool m_released = false;
    bool m_attackBegan = false;
    MeleeBlow m_meleeBlow = MeleeBlow::None;
    MeleeSense m_melee;
    s32 m_character = -1;
    s32 m_chain = 0;            ///< strikes in the current chain, each on a fresh press
    bool m_quickPress = false;  ///< a fresh press of the attack since the last strike began
    bool m_strongPress = false; ///< of the strong attack
    bool m_quickHeld = false;   ///< last update's buttons, to tell a press
    bool m_strongHeld = false;
    bool m_moved = false; ///< the stick asked for movement this update
    bool m_shielded = false;
    bool m_pushed = false;
    bool m_potionUsed = false;
    bool m_potionThrown = false;
    s32 m_potionThrowTicks = 0;
    bool m_potionThrowReleased = false;
    bool m_dead = false;
    bool m_turboBegan = false;
    bool m_strongReleased = false;
    bool m_potionShielded = false;
    bool m_shieldAsked = false; ///< the potion being used is for a shield
    bool m_legendAsked = false; ///< the gesture under way is a legend item's
    bool m_legendReleased = false;
    bool m_superReleased = false;
    bool m_superHeld = false;
    PlayerDeed m_itemReleased = PlayerDeed::None;
    bool m_rapid = false;
    bool m_speed = false;
    f32 m_guardArmor = 5.0f;
    StrafeWay m_strafe = StrafeWay::None;
    s32 m_comboClass = -1;      ///< the grabber's class, for a body held or thrown in a combo
    bool m_comboRide = false;   ///< the dwarf's ride goes on: COMBOACT2 loops
    bool m_potionLatch = false; ///< a potion has gone for this press of its button
    f32 m_attackSeconds = 0.0f; ///< since the attack began, while it goes on
    f64 m_phaseSeconds = 0.0;   ///< elapsed real time in the current animation phase
    f32 m_shotFrame = 0.0f;     ///< last native-cadence sample, for the wind-up's old-frame test
    s32 m_stillTicks = 0;       ///< ticks standing still
    s32 m_fidgetTicks = 0;      ///< ticks since the first fidget, 0 before it
    AnimationPlayer m_player;
    TreePose m_pose;
    TreePose m_previous; ///< what showed when the current sequence started, for blending
    TreePose m_presentationPrevious;
    u64 m_presentationGeneration = 0;
};

} // namespace gdl::game
