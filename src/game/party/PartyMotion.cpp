#include "game/party/PartyMotion.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include "engine/core/Types.h"
#include "engine/math/PortableMath.h"

#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/party/FloorRiding.h"
#include "game/party/PartyCollision.h"
#include "game/party/PartyCombo.h"
#include "game/players/ComboMove.h"
#include "game/players/CursorAim.h"
#include "game/players/Knockback.h"
#include "game/players/PlayerDeeds.h"
#include "game/players/PowerupEffects.h"
namespace gdl::game {
namespace {
constexpr f32 kChargeStick = 0.25f;
/** The sixteen spots round a rescuer, x then z in spread steps, in the order they are tried
 * (the spread at 0x80120C30). */
constexpr std::array<f32, 2 * static_cast<usize>(PartyMotion::kRescueSpots)> kRescueSpread{
    -2, -2, -2, 0, -2, 2,  0,  -2, 0, 2,  2, -2, 2, 0,  2, 2,
    -2, -1, -2, 1, -1, -2, -1, 2,  1, -2, 1, 2,  2, -1, 2, 1};
/** A shoved body moving less than this a second shows no push (0.01 a 30 Hz frame,
 * pmotion.c 2042). */
constexpr f32 kPushedStep = 0.3f;
/** A point nearer than this along the ground gives a held body no way to turn. */
constexpr f32 kFacingFrom = 1.0e-5f;
/** Whether the walls or the floor held a step they answered as `answer`, the original's
 * wallResult, which every answer of PlayerCollideFloor but 1 sets (pmotion.c 1240-1242): a wall
 * met it, the floor refused it or pulled it back, or, still, it stands over no floor or one
 * within a thousandth of `floorBase`, the floor it stood on before anything moved it this step
 * (4365-4377, 4391-4398). A lift that carried a still body answers 1. */
bool heldByLevel(PlayerActor::StepAnswer answer, const PlayerActor& actor, f32 floorBase,
                 const WorldCollision& collision) {
    if (answer != PlayerActor::StepAnswer::Still) {
        return answer == PlayerActor::StepAnswer::Walled;
    }
    const auto floor = FloorRiding::support(actor, collision);
    return !floor.has_value() ||
           static_cast<f64>(std::abs(floor->y - floorBase)) <= PlayerActor::kStillStep;
}
/** Whether the deed is a quick swing, pressed or not, at something not low: such a swing
 * starts without turning. */
bool quickSwing(PlayerDeed deed) {
    return deedHas(deed, deed_trait::kClose) &&
           !deedHas(deed, deed_trait::kStrong | deed_trait::kLow);
}
} // namespace
f32 PartyMotion::turboHeading(f32 current, f32 wanted, f32 seconds, f32 turnScale) {
    // PlayerMotion (80085450): 900 degrees/second times the action's turn scale,
    // clamped to the shortest remaining angle, not a fraction of that angle.
    constexpr f32 kTurnRate = 5.0f * std::numbers::pi_v<f32>;
    const f32 limit = kTurnRate * seconds * turnScale;
    const f32 delta = std::remainder(wanted - current, 2.0f * std::numbers::pi_v<f32>);
    return current + std::clamp(delta, -limit, limit);
}
PlayerDeed PartyMotion::turboDeed(const PlayerRuntime& runtime, const PlayInput& in) {
    if (runtime.figure == nullptr) {
        return PlayerDeed::None;
    }
    const bool pojo = in.turboAttackPressed &&
                      (PowerupEffects::of(runtime.actor.save().progress().inventory).special &
                       powerup::kPojo) != 0;
    return turboDeed(runtime.figure->animator(), runtime.turbo.held(), in, pojo);
}

PlayerDeed PartyMotion::turboDeed(const PlayerAnimator& animator, f32 meter, const PlayInput& in,
                                  bool pojo) {
    PlayerDeed deed = PlayerDeed::None;
    if (in.turboAttackPressed) {
        if (pojo && meter >= TurboMeter::kStrongCost) {
            // PlayerMotion case 21: Pojo uses ATTBREATHE at 40, even with a full bar.
            deed = PlayerDeed::Breathe;
        } else if (meter >= TurboMeter::kFullCost) {
            deed = PlayerDeed::TurboFull;
        } else if (meter >= TurboMeter::kStrongCost) {
            deed = PlayerDeed::TurboStrong;
        }
    } else if (in.chargePressed && meter >= TurboMeter::kShoveFrom) {
        deed = PlayerDeed::Shove;
    }
    return animator.canBegin(deed) ? deed : PlayerDeed::None;
}

MoveInput PartyMotion::chargeInput(const PlayerActor& actor, const MoveInput& stick,
                                   f32 cameraYaw) {
    MoveInput rush;
    rush.magnitude = 1.0f;
    if (stick.magnitude >= kChargeStick) {
        rush.direction = stick.direction;
        return rush;
    }
    const Vec3 facing = actor.facing();
    const f32 ahead = portable::atan2(facing.x, facing.z) - cameraYaw;
    rush.direction = Vec2{portable::sin(ahead), portable::cos(ahead)};
    return rush;
}

std::optional<Vec3> PartyMotion::rescueSpot(std::span<const PlayerRuntime> players, usize lost,
                                            const WorldCollision& collision) {
    if (lost >= players.size()) {
        return std::nullopt;
    }
    const PlayerActor& body = players[lost].actor;
    for (usize other = 0; other < players.size(); ++other) {
        if (other == lost || players[other].life != PlayerLife::Standing) {
            continue;
        }
        const PlayerActor& rescuer = players[other].actor;
        if (rescuer.position().y <= collision.lowest() - kLostDepth) {
            continue; // lost too
        }
        const f32 unit = kSpreadMargin + rescuer.reach();
        for (usize k = 0; k < kRescueSpread.size(); k += 2) {
            Vec3 spot =
                rescuer.position() + Vec3{kRescueSpread[k], 0.0f, kRescueSpread[k + 1]} * unit;
            const auto floor = collision.floorAt(spot, kRescueRise, kRescueRise);
            if (!floor.has_value()) {
                continue;
            }
            spot.y = floor->y;
            const Vec3 clear =
                collision.resolveWalls(spot, body.radius(), spot.y + PlayerActor::kFootClearance,
                                       spot.y + body.height() - PlayerActor::kFootClearance);
            if (glm::distance(clear, spot) >= 1e-3f) {
                continue;
            }
            // try_location refuses a spot inside another member (pmotion.c 803).
            Vec3 standing = spot;
            if (!PartyCollision::resolve(players, lost, spot, standing).has_value()) {
                return spot;
            }
        }
    }
    return std::nullopt;
}

StrafeWay PartyMotion::strafeWayOf(f32 heading, f32 facing) {
    constexpr f32 kEighth = 0.7853982f;
    const f32 off = std::remainder(heading - facing, 8.0f * kEighth);
    if (std::abs(off) > 3.0f * kEighth) {
        return StrafeWay::Back;
    }
    if (off > kEighth) {
        return StrafeWay::Right; // the original's sense of a positive turn
    }
    return off < -kEighth ? StrafeWay::Left : StrafeWay::Forward;
}

f32 PartyMotion::actionPace(const PlayerAnimator* animator, bool webbed) {
    // What is asked this update paces nothing yet: PlayerMotion steps by the A48 the last
    // DoPlayerAction left (0x80081C08), before this one starts anything (0x80083D70).
    const f32 pace = animator != nullptr ? animator->moveScale() : 1.0f;
    return webbed ? PlayerAnimator::kWebPace : pace;
}

MoveInput PartyMotion::attackMove(const PlayerActor& actor, const PlayerAnimator* animator,
                                  const MoveInput& move, PlayerDeed deed, f32 cameraYaw,
                                  f32 seconds, bool mayLunge, bool steeringTurbo) {
    MoveInput result = move;
    // A quick swing starts without turning: the original turns its first frame at most 900
    // degrees a second times the old action's turn (0x80085450-0x800854C4), where the walk here
    // would snap the body to the stick. A step carries along the facing even after the stick is
    // released. Do not confuse that motion with Stand.
    const bool quickStarts = quickSwing(deed) && (animator == nullptr || !animator->meleeing());
    f32 turn = animator != nullptr ? animator->turnScale() : 1.0f;
    if (quickStarts) {
        turn = 0;
    }
    if (move.any() && (turn < 1.0f || steeringTurbo)) {
        const f32 wanted = PlayerActor::headingOf(move, cameraYaw);
        const f32 share = 1.0f - portable::pow(1.0f - turn, seconds * kTurnFrames);
        const f32 heading =
            steeringTurbo
                ? turboHeading(actor.yaw(), wanted, seconds, turn)
                : actor.yaw() +
                      std::remainder(wanted - actor.yaw(), 2.0f * std::numbers::pi_v<f32>) * share;
        result.direction =
            Vec2{portable::sin(heading - cameraYaw), portable::cos(heading - cameraYaw)};
    } else if (!move.any() && animator != nullptr && animator->lunging() && mayLunge) {
        const f32 heading = actor.yaw() - cameraYaw;
        result = MoveInput{Vec2{portable::sin(heading), portable::cos(heading)}, 1.0f};
    }
    return result;
}

void PartyMotion::passIt(std::span<PlayerRuntime> players, s32 ticks, Level& level,
                         std::span<const std::optional<usize>> contacts) {
    for (usize i = 0; i < players.size(); ++i) {
        PlayerRuntime& it = players[i];
        if (it.itTicks <= 0) {
            continue;
        }
        if (it.life != PlayerLife::Standing || it.departed) {
            it.itTicks = 0;
            continue;
        }
        const auto contact = i < contacts.size() ? contacts[i] : std::nullopt;
        if (it.itTicks > kItHold && contact.has_value()) {
            const usize j = *contact;
            if (j < players.size() && j != i && players[j].life == PlayerLife::Standing &&
                !players[j].departed) {
                players[j].itTicks = 1;
                it.itTicks = 0;
                level.perform(j, Action::Tagged);
            }
        }
        if (it.itTicks > 0) {
            it.itTicks += ticks;
        }
    }
}

std::vector<CameraSubject> PartyMotion::step(std::span<PlayerRuntime> players,
                                             std::span<const PlayInput> inputs, bool held,
                                             f32 cameraYaw, s32 ticks, f32 seconds,
                                             const WorldCollision& collision, Level& level) {
    const std::vector<f32> yaws(players.size(), cameraYaw);
    return step(players, inputs, held, yaws, ticks, seconds, collision, level);
}

std::vector<CameraSubject> PartyMotion::step(std::span<PlayerRuntime> players,
                                             std::span<const PlayInput> inputs, bool held,
                                             std::span<const f32> cameraYaws, s32 ticks,
                                             f32 seconds, const WorldCollision& collision,
                                             Level& level) {
    // The yaw a player's stick is read against: theirs, else the last given, else none.
    const auto yawOf = [&](usize index) {
        if (index < cameraYaws.size()) {
            return cameraYaws[index];
        }
        return cameraYaws.empty() ? 0.0f : cameraYaws.back();
    };
    // Snapshot after movement, before fixture collision, preserving the camera's frame phase.
    PartyCombo::cancelInvalid(players);
    std::vector<CameraSubject> subjects;
    subjects.reserve(players.size());
    std::vector<std::optional<usize>> contacts(players.size());
    // A body a capture or a partner's combo takes aside makes no step, so it lets go of the
    // Death it held: the swarm takes a hold for one this update's step made.
    const auto letDeathGo = [&](usize index) {
        if (players[index].deathHeld >= 0) {
            level.grabDeath(index, ticks, false, players[index].actor.yaw());
        }
    };
    for (usize i = 0; i < players.size(); ++i) {
        players[i].hitFlashTicks = std::max(0, players[i].hitFlashTicks - ticks);
        PlayerActor& actor = players[i].actor;
        players[i].cursorAiming = false;
        players[i].meleeFacing.reset();
        players[i].attackStep.reset();
        actor.clearWallContacts();
        const auto player = static_cast<usize>(actor.player());
        const f32 cameraYaw = yawOf(i);
        const bool down = players[i].life != PlayerLife::Standing;
        if (down) {
            players[i].capture.clear();
            players[i].transport.clear();
            players[i].knockback.clear();
            if (players[i].departed) {
                letDeathGo(i);
                subjects.push_back({actor.position(), actor.followPoint()});
                continue;
            }
        } else if (players[i].capture.active()) {
            letDeathGo(i);
            players[i].knockback.clear();
            PlayerCapture& capture = players[i].capture;
            const PlayerDeed deed = capture.held() ? PlayerDeed::Grabbed : PlayerDeed::Thrown;
            if (const auto impact = capture.update(seconds, actor, collision)) {
                level.thrownImpact(i, *impact);
            }
            players[i].rammed.clear();
            if (players[i].figure != nullptr) {
                players[i].figure->animate(
                    0, ticks, seconds,
                    players[i].life == PlayerLife::Standing ? deed : PlayerDeed::Die);
            }
            subjects.push_back({actor.position(), actor.followPoint()});
            continue;
        }
        // A body its partner's combo has aside goes where the combo takes it and plays what
        // it asks: hung on the partner, flying as a pinball or steered as a charger.
        if (!down && PartyCombo::aside(players[i])) {
            letDeathGo(i);
            players[i].knockback.clear();
            if (ComboMove::flies(players[i].combo)) {
                PartyCombo::fly(players, i, ticks, seconds, collision, level);
            } else if (ComboMove::ridden(players[i].combo)) {
                const auto dwarf = static_cast<usize>(std::max(players[i].combo.partner, 0));
                const auto steering = dwarf < players.size()
                                          ? static_cast<usize>(players[dwarf].actor.player())
                                          : inputs.size();
                // The dwarf steers against its own camera.
                PartyCombo::ride(players, i,
                                 !held && steering < inputs.size() ? inputs[steering].move
                                                                   : MoveInput{},
                                 dwarf < players.size() ? yawOf(dwarf) : cameraYaw, ticks, seconds,
                                 collision, level);
            }
            PartyCombo::animate(players, i, ticks, seconds, level);
            subjects.push_back({actor.position(), actor.followPoint()});
            continue;
        }
        // Webs own the reaction animation and buttons, but allow a slow escape walk.
        const PlayerAnimator* animator =
            players[i].figure != nullptr ? &players[i].figure->animator() : nullptr;
        const bool steeringTurbo =
            animator != nullptr && (animator->action() == PlayerAnimator::Action::TurboStrong ||
                                    animator->action() == PlayerAnimator::Action::TurboFull);
        const bool webbed = players[i].reaction == PlayerDeed::Webbed ||
                            (animator != nullptr && animator->webbed());
        const bool reeling = players[i].reaction != PlayerDeed::None ||
                             (animator != nullptr && animator->reacting());
        const bool immobilized =
            (players[i].reaction != PlayerDeed::None &&
             players[i].reaction != PlayerDeed::Webbed) ||
            (animator != nullptr && animator->reacting() && !animator->webbed());
        const bool entering =
            players[i].figure != nullptr && players[i].figure->animator().entering();
        // A halo wearer holding Death stands facing him, heeding no button (PlayerMotion,
        // pmotion.c 1621). The hold is judged against the yaw the body has as its step begins,
        // before the stick, a cursor or a knock turns it (melee_yaw, 0x800815F4, 0x80082C18).
        // Standing still while held is the port's: the original's hold leaves the walk alone.
        const f32 startYaw = actor.yaw();
        std::optional<Vec3> deathHeld;
        const bool arriving = players[i].arrival.active();
        const bool mayGrabDeath = !held && !down && !reeling && !entering && !arriving;
        if (mayGrabDeath) {
            deathHeld = level.deathContact(i, startYaw);
        }
        const Restraint restraint = down ? Restraint{} : level.restraint(i);
        MoveInput move =
            !held && !down && !immobilized && !entering && !deathHeld && player < inputs.size()
                ? inputs[player].move
                : MoveInput{};
        std::optional<Vec3> aim =
            !held && !down && !reeling && !entering && !deathHeld && player < inputs.size()
                ? inputs[player].aimDirection
                : std::nullopt;
        // Under Robotron the keys walk the camera's way and the mouse aims only an attack or
        // a throw; while one is held the body turns to the mouse and keeps walking the keys'
        // way, sidestepping and backing as a pad's strafe does, so a shot can be aimed on
        // the move.
        const bool freeAim = aim.has_value() && inputs[player].freeMove;
        if (freeAim) {
            const PlayInput& in = inputs[player];
            if (!(in.attack || in.strongAttack || in.throwPotion)) {
                aim.reset();
            }
        }
        if (aim) {
            players[i].cursorAiming = true;
            const Vec3 toward = *aim;
            const Vec3 facing = portable::hypot(toward.x, toward.z) < 0.01f
                                    ? actor.position() + Vec3{portable::sin(actor.yaw()), 0,
                                                              portable::cos(actor.yaw())}
                                    : actor.position() + toward;
            if (!freeAim) {
                move = cursorRelativeMove(move, actor.position(), facing, cameraYaw);
            }
            // Held turned to its point, the body takes no facing from the cursor: the hold
            // turns it, as it would whatever the stick asked.
            if ((animator == nullptr || !animator->shoving()) && !restraint.faceToward) {
                const f32 turn = animator != nullptr ? animator->turnScale() : 1.0f;
                if (steeringTurbo) {
                    const Vec3 offset = facing - actor.position();
                    actor.turnTo(turboHeading(actor.yaw(), portable::atan2(offset.x, offset.z),
                                              seconds, turn));
                } else if (turn >= 1.0f) {
                    actor.faceToward(facing);
                }
            }
        }
        // Movement can aim a new swing even while an existing swing holds body rotation.
        // Explicit strafe and cursor aim retain the facing instead of the travel heading.
        Vec3 attackFacing = actor.facing();
        if (move.any() && !aim && player < inputs.size() && !inputs[player].strafe) {
            const f32 heading = PlayerActor::headingOf(move, cameraYaw);
            attackFacing = Vec3{portable::sin(heading), 0, portable::cos(heading)};
        }
        players[i].meleeFacing = attackFacing;
        // A charge's frame looks the way it rushes, the stick's way past a quarter, else
        // straight on (pmotion.c 971-977, 1003-1005); held strafe with the stick pushed keeps the
        // look on the body's own yaw, as it does every step (move_yaw, 999-1002). The fire
        // stick's heading (fireang, 996-998) is not modelled, and the port's charge turns the body
        // to its rush whatever is held.
        const bool charging = animator != nullptr && animator->shoving();
        const bool strafing = move.any() && player < inputs.size() && inputs[player].strafe;
        if (charging && !strafing) {
            const f32 rush = PlayerActor::headingOf(chargeInput(actor, move, cameraYaw), cameraYaw);
            players[i].meleeFacing = Vec3{portable::sin(rush), 0, portable::cos(rush)};
        }
        // What the buttons ask: a potion first, when one is carried, then the attack.
        PlayerDeed deed = down ? PlayerDeed::Die : PlayerDeed::None;
        players[i].pojoTurbo = false;
        if (!down && players[i].reaction != PlayerDeed::None) {
            deed = players[i].reaction;
        }
        // While gas or Death's touch lasts, a body standing still with nothing pending may
        // retch (PlayerMotion's reaction 100, the clock field_898).
        players[i].gagSeconds = std::max(players[i].gagSeconds - seconds, 0.0f);
        const bool mayGag =
            !down && deed == PlayerDeed::None && players[i].gagSeconds > 0.0f && !move.any();
        if (deathHeld) {
            deed = PlayerDeed::DeathGrab;
        }
        players[i].reaction = PlayerDeed::None;
        bool potionAsked = false;
        bool potionHeld = false;
        // Whether Auto Attack may force a swing once the step is taken.
        bool mayAutoMelee = false;
        const bool free =
            !held && !down && !reeling && !entering && !deathHeld && player < inputs.size();
        if (free && arriving && inputs[player].defendPressed) {
            deed = PlayerDeed::Defend;
        }
        if (free && !arriving) {
            const PlayInput& in = inputs[player];
            const bool carrying = !actor.save().progress().inventory.potions.empty();
            // fn_80088938 asks the potion buttons before the combo: one held whose potion has
            // yet to go for this press keeps the combo from being tried, carried or not
            // (0x80088AF8-0x80088B68). One held on once its potion has gone and its gesture is
            // over asks for nothing (+0x956 & 0x80), and the buttons after it are heard.
            potionHeld = in.usePotion || in.throwPotion || in.shieldPotion;
            const bool latched = animator != nullptr && animator->potionLatched();
            const bool spent = latched && !animator->conjuring();
            potionAsked = potionHeld && !latched;
            if ((in.usePotion || in.throwPotion) && !carrying) {
                level.perform(i, Action::NoPotion);
            }
            if ((in.shieldPotion) && !carrying) {
                level.perform(i, Action::NoPotion);
            }
            if (const PlayerDeed turbo = turboDeed(players[i], in); turbo != PlayerDeed::None) {
                deed = turbo;
                players[i].pojoTurbo = turbo == PlayerDeed::Breathe;
            } else if (in.shieldPotion && carrying && !spent) {
                deed = PlayerDeed::ShieldPotion;
            } else if (in.usePotion && carrying && !spent) {
                deed = PlayerDeed::UsePotion;
            } else if (in.throwPotion && carrying && !spent) {
                deed = PlayerDeed::ThrowPotion;
            } else if (in.defendPressed) {
                // fn_80088938 tests S_DEFEND's edge (0x1000), not the held
                // turbo level. Holding the button must not renew a completed block.
                deed = PlayerDeed::Defend;
            } else if (in.strongAttack && players[i].figure != nullptr) {
                deed = level.attackDeed(i, true, move.any(), attackFacing);
            } else if (in.attack) {
                deed = level.attackDeed(i, false, move.any(), attackFacing);
            }
            // The combo button with half the meter takes hold of a partner ahead, over
            // anything else the buttons ask but a potion (fn_80088938, 0x80088B6C); a player
            // bringing a boss's legend item into its fight takes hold of nobody (fn_80088EF4's
            // quest_state test, 0x80089038).
            if (!potionAsked && in.combo && players[i].turbo.held() >= ComboMove::kMeterNeeded &&
                animator != nullptr && animator->canBegin(PlayerDeed::Combo) &&
                !level.bearsLegend(i)) {
                if (const auto partner = PartyCombo::partnerFor(players, i)) {
                    PartyCombo::begin(players, i, *partner);
                    deed = PlayerDeed::Combo;
                    level.perform(i, Action::ComboStart);
                }
            }
            const bool cursorForward =
                aim && in.move.direction.x == 0.0f && in.move.direction.y > 0.0f;
            mayAutoMelee = deed == PlayerDeed::None && move.any() && !in.strafe &&
                           (!aim || cursorForward) && !in.attackPressed && !in.chargePressed &&
                           !in.turboAttackPressed && actor.save().autoAttack &&
                           animator != nullptr && animator->canAutoMelee();
        }
        // It retches only on a step the buttons ask nothing of: PlayerMotion takes reaction
        // 100 only on fn_80088938's stand (0x800829A8), so whatever is pressed is heeded.
        if (mayGag && deed == PlayerDeed::None && !potionAsked) {
            deed = PlayerDeed::Gag;
        }
        // mini_inventory_update (8008033C) is a HUD input path, not an attack
        // action. Damage reactions and a halo hold must not block item toggles.
        if (!held && !down && !entering && player < inputs.size()) {
            level.stepSelector(i, inputs[player].selector, ticks);
        }
        // A pickup's gesture, or a gag at food gone bad, is made when nothing else is asked
        // (speak_kind, pmotion.c 1722).
        if (down) {
            players[i].gesture = PlayerDeed::None;
        } else if (players[i].gesture != PlayerDeed::None &&
                   (deed == PlayerDeed::None || deedHas(deed, deed_trait::kAutomatic)) &&
                   !reeling && !held) {
            deed = players[i].gesture;
            players[i].gesture = PlayerDeed::None;
        }
        const auto powerups = PowerupEffects::of(actor.save().progress().inventory);
        actor.setPaceBonus(powerups.paceAdd);
        // The action the animator's last update began in controls how far the body may move.
        const f32 pace = actionPace(animator, webbed);
        // Strafing, the character steps the way the stick is pushed without turning to it.
        const bool strafes = !held && !down && !charging && player < inputs.size() &&
                             (inputs[player].strafe || aim.has_value()) && move.any();
        if (players[i].figure != nullptr) {
            // Mouse aim locks facing, but forward movement uses the ordinary full-stick
            // gait. Backing up, sidestepping, and moving shots retain their strafe actions.
            const bool cursorForward = aim && !inputs[player].strafe && !inputs[player].attack &&
                                       inputs[player].move.direction.x == 0.0f &&
                                       inputs[player].move.direction.y > 0.0f;
            players[i].figure->setStrafe(
                strafes && !cursorForward
                    ? strafeWayOf(PlayerActor::headingOf(move, cameraYaw), actor.yaw())
                    : StrafeWay::None);
        }
        players[i].glow.step(seconds);
        // Held aloft by the console, the body rides no floor, meets nothing and never falls.
        const bool flying = level.flying(i);
        // The floor it stood on (floor_base), which the original's carry leaves as it was.
        const f32 floorBase = actor.floorBase();
        // Riding a moving floor, the body goes where the floor took it (PlayerCheckFloor).
        if (!down && !flying) {
            FloorRiding::carry(players[i], collision);
        } else {
            players[i].floor = {};
        }
        const Vec3 before = actor.position();
        const Vec3 attackFrom = actor.followPoint();
        // A knock slides the body on with the walk and the shove, then what hit it last frame
        // kicks it, turning it to face along the push or against it (PlayerMotion,
        // PlayerKnockback). The step is held to its limit along each axis, which a restraint's
        // pace replaces (0x80081ac8-0x80081b5c, 0x80081c40-0x80081c84). A planted body goes by
        // its walk alone while the slide dies away all the same (0x80081860-0x80081888; the
        // decay, 0x80082914).
        f32 limit = restraint.axisPace ? *restraint.axisPace * seconds : PlayerActor::kUnlimited;
        const Vec3 knocked = players[i].knockback.velocity();
        const bool planted = animator != nullptr && animator->planted();
        Vec3 slide{0.0f};
        if (!down && !flying) {
            if (!restraint.axisPace) {
                limit = players[i].knockback.limit(seconds, actor.speed());
            }
            slide = players[i].knockback.step(seconds, actor.speed());
            if (planted) {
                slide = Vec3{0.0f};
            }
            if (const auto heading = players[i].knockback.kick(
                    actor.yaw(), (powerups.special & powerup::kPojo) != 0)) {
                actor.turnTo(*heading);
            }
        }
        const auto plannedMove = attackMove(actor, animator, move, deed, cameraYaw, seconds,
                                            !held && !down && !immobilized, steeringTurbo);
        // Held, the body walks nowhere and turns to the point at the native rate (heading
        // atan2 to the boss and speed 0, 0x800816c4-0x80081720; the turn, 0x80085450).
        // Past the original's attacks the action the last update began in leaves the stick no
        // share of the step (A50, read before this update's DoPlayerAction, 0x800816C0): the
        // body neither steps nor turns to it (the heading stays move_yaw, pmotion.c 1007),
        // though what it asks is still heard.
        const bool steered = animator == nullptr || animator->steers();
        const MoveInput walk = restraint.faceToward || !steered ? MoveInput{}
                               : charging ? chargeInput(actor, move, cameraYaw)
                                          : plannedMove;
        // A knock carrying it back against its walk lets the walk go nowhere; it still turns.
        const bool opposed = !down && !flying && !planted && walk.any() &&
                             Knockback::opposes(knocked, PlayerActor::headingOf(walk, cameraYaw));
        const PlayerActor::StepAnswer answer =
            actor.update(walk, cameraYaw, seconds, &collision, opposed ? 0.0f : pace, strafes,
                         Vec3{slide.x, 0.0f, slide.z}, limit);
        if (restraint.faceToward) {
            const Vec3 toward = *restraint.faceToward - before;
            if (portable::hypot(toward.x, toward.z) > kFacingFrom) {
                actor.turnTo(turboHeading(actor.yaw(), portable::atan2(toward.x, toward.z), seconds,
                                          animator != nullptr ? animator->turnScale() : 1.0f));
            }
        }
        // The step's rise lifts it no higher than its limit, and nothing presses it down.
        const f32 rise = std::clamp(slide.y, 0.0f, std::max(limit, 0.0f));
        // As the walls and the floor answered the step, before the members' pass and the camera
        // limit (pmotion.c 1196-1242).
        const bool walled = !down && !flying && heldByLevel(answer, actor, floorBase, collision);
        if (!down) {
            players[i].attackStep = PlayerRuntime::AttackStep{attackFrom, actor.followPoint()};
        }
        // The members' blocking pass, after the walls and the floor and before the creatures
        // (pmotion.c 1320-1353): it trims the step toward the point out of a member at nine
        // tenths of the body's width and all of theirs, and leaves the rest of the way out to
        // the push velocity, added once the step is settled.
        const auto block = [&] {
            Vec3 to = actor.position();
            const Vec3 away = PartyCollision::block(players, i, before, to);
            actor.slide(to - actor.position(), &collision);
            return away;
        };
        // The creatures' pass trims the step too, and leaves the rest of the way out of what it
        // met to the push velocity after the members' (pmotion.c 4195-4232, 3262-3302).
        const auto meetCreatures = [&] {
            const CreatureStep met = level.resolveMovement(i, before, actor.position(), walled);
            // A body/fixture push is still movement, not a teleport. Sweep the
            // correction through the same walls and floor edges as the step.
            actor.slide(met.to - actor.position(), &collision);
            return met.away;
        };
        Vec3 blockAway{0.0f};
        Vec3 creatureAway{0.0f};
        Vec3 uncreatured = actor.position(); // the step as the creatures meet it
        if (!down && !flying) {
            // A member in the way meets the step as the stick and the knock meant it, put out
            // of the level's items, and is shoved by that before walls, floors or creatures
            // stop or turn it (PlayerCollideEnemies' first pass, then PlayerCollidePlayers,
            // pmotion.c 1124-1175).
            const Vec3 meant = level.itemStep(i, before, actor.stepAim());
            contacts[i] = PartyCollision::step(players, i, before, meant, seconds, &collision);
            blockAway = block();
            uncreatured = actor.position();
            creatureAway = meetCreatures();
            FloorRiding::land(players, i, before, collision);
        }
        // The shared view's limit holds the step, which then meets the members' blocking pass
        // and the creatures again, in the original's order (the limit comes first there,
        // 0x8008228C); the recheck's blocking pass stands for the first's. What is held is the
        // step as the creatures met it, so that they meet it once (a charge's three quarters,
        // 0x80082724, taken once), unless they carried it out of the view themselves.
        if (!down && !flying) {
            const Vec3 limited = level.limitMovement(i, before, actor.position());
            if (glm::distance(limited, actor.position()) > 1.0e-5f) {
                const Vec3 heldBefore = level.limitMovement(i, before, uncreatured);
                const Vec3 heldStep =
                    glm::distance(heldBefore, uncreatured) > 1.0e-5f ? heldBefore : limited;
                actor.place(before);
                actor.slide(heldStep - before, &collision);
                players[i].attackStep = PlayerRuntime::AttackStep{attackFrom, actor.followPoint()};
                blockAway = block();
                creatureAway = meetCreatures();
                FloorRiding::land(players, i, before, collision);
            }
            players[i].knockback.pushOut(blockAway);
            players[i].knockback.pushOut(creatureAway);
        }
        // A floor gone from under it lets it sink; lost under the world, it stands again
        // beside another, or at the start.
        if (players[i].life != PlayerLife::InTower && !flying) {
            actor.fall(seconds, collision);
        }
        // The rise goes on top of the floor's pull, as dpos.y gathers both (0x80082220).
        if (rise > 0.0f) {
            actor.lift(rise);
        }
        if (!down && !flying && collision.loaded() &&
            actor.position().y <= collision.lowest() - kLostDepth) {
            std::optional<Vec3> spot = rescueSpot(players, i, collision);
            if (!spot.has_value()) {
                spot = level.startPoint();
            }
            if (spot.has_value()) {
                actor.place(*spot);
                players[i].attackStep.reset();
                players[i].knockback.clear();
                players[i].floor = {};
            }
        }
        // Catching a retreating Death creates contact during this step. Damage must
        // see the resolved bodies before Death moves again, not last frame's gap.
        // Recheck existing holds too: floor motion or a shove can separate them.
        deathHeld = level.grabDeath(i, ticks, mayGrabDeath, startYaw);
        if (deathHeld) {
            deed = PlayerDeed::DeathGrab;
        } else if (deed == PlayerDeed::DeathGrab) {
            deed = PlayerDeed::None;
        }
        // Auto Attack's swing is forced once the step is taken, from where it ended and seeded
        // by what it ran into (PlayerGetTarget, 0x80082B88; the forced swing,
        // 0x80083040-0x800830D0), so the step itself went at the walk's pace and turn. A halo's
        // hold on Death, or a gesture, comes first (pmotion.c 1621, 1722).
        if (mayAutoMelee && deed == PlayerDeed::None) {
            deed = level.automaticMeleeDeed(i, attackFacing);
        }
        const bool automatic = deedHas(deed, deed_trait::kAutomatic);
        // Stationary normal attacks face the assisted target. The stick, strafe,
        // charging and authored turbo movement retain control of their heading.
        if (!aim && !move.any() && !charging && player < inputs.size() && !inputs[player].strafe &&
            deedHas(deed, deed_trait::kAimed)) {
            if (const auto target = level.aim(i)) {
                actor.faceToward(*target);
            }
        }
        if (deathHeld) {
            actor.faceToward(*deathHeld);
        }
        if (charging && !arriving) {
            level.perform(i, Action::Ram);
        } else {
            players[i].rammed.clear();
        }
        if (players[i].figure != nullptr) {
            players[i].figure->setAttackSpeed((powerups.weapon & damage::kRapidFire) != 0,
                                              (powerups.special & powerup::kSpeedBoost) != 0);
            players[i].figure->setShielded((powerups.armor & armor::kArmShields) != 0);
            // Shoved and moving, it shows being pushed, facing the way it goes.
            const Vec3 moved = actor.position() - before;
            const bool pushed = !down && players[i].knockback.pushed() &&
                                portable::hypot(moved.x, moved.z) > kPushedStep * seconds;
            if (pushed) {
                actor.turnTo(portable::atan2(moved.x, moved.z));
            }
            players[i].figure->setPushed(pushed);
            // The close attack sees where the nearest thing to strike lies as it decides.
            const bool attackHeld = !held && !down && !arriving && player < inputs.size() &&
                                    (inputs[player].attack || inputs[player].strongAttack);
            if (attackHeld || automatic || players[i].figure->animator().meleeing()) {
                if (const auto sense = level.meleeSense(i, attackHeld, attackFacing)) {
                    players[i].figure->setMelee(*sense);
                }
            }
            players[i].figure->setCombo(players[i].combo.grabberClass, players[i].combo.rideAsked);
            players[i].figure->animate(move.magnitude, ticks, seconds, deed,
                                       level.chainsHeldMelee(), potionHeld);
            players[i].figure->updateTrail(
                players[i].figure->placement(players[i].capture.body().value_or(actor.transform()),
                                             actor.save(), powerups),
                ticks);
            level.advanceTurbo(i, ticks, seconds);
            // A grabber's move goes on: its partner taken up, let fly or set down.
            if (players[i].combo.role == ComboRole::Grabber) {
                PartyCombo::advance(players, i, ticks);
            }
            if (!arriving && players[i].figure->familiarReleased()) {
                level.perform(i, Action::FamiliarShot);
            }
            if (!arriving && players[i].figure->animator().meleeStruck()) {
                level.perform(i, Action::Melee);
            }
            if (players[i].life == PlayerLife::Dying && players[i].figure->animator().dead()) {
                players[i].life = PlayerLife::InTower; // the body goes; its box says where
                level.perform(i, Action::Fallen);
            }
            if (!arriving && players[i].figure->animator().released()) {
                level.perform(i, Action::ThrowWeapon);
            }
            if (!arriving && players[i].figure->animator().strongReleased()) {
                level.perform(i, Action::StrongThrow);
            }
            if (!arriving && players[i].figure->animator().superReleased()) {
                level.perform(i, Action::SuperShot);
            }
            if (!arriving && players[i].figure->animator().itemReleased() != PlayerDeed::None) {
                level.perform(i, Action::ItemAttack);
            }
            players[i].blockLeft = std::max(players[i].blockLeft - seconds, 0.0f);
            // A barred potion's gesture plays out, but nothing goes off at its release and no
            // potion is taken (start_magic skipped, 0x80085258-0x80085280).
            if (!arriving && !restraint.potionsBarred) {
                if (players[i].figure->animator().potionShielded()) {
                    level.perform(i, Action::ShieldPotion);
                }
                if (players[i].figure->animator().potionUsed()) {
                    level.perform(i, Action::UsePotion);
                } else if (players[i].figure->animator().potionThrown()) {
                    level.perform(i, Action::ThrowPotion);
                }
            }
            // A levitating body's feet make no sound (pmotion.c 2931).
            if (const PlayerAnimator::Foot foot = players[i].figure->animator().footfall();
                foot != PlayerAnimator::Foot::None && !powerups.levitating()) {
                level.perform(i, foot == PlayerAnimator::Foot::Second ? Action::SecondFoot
                                                                      : Action::FirstFoot);
            }
        }
        if (players[i].figure == nullptr && players[i].life == PlayerLife::Dying) {
            players[i].life = PlayerLife::InTower; // nothing to play: gone at once
            level.perform(i, Action::Fallen);
        }
        // The step stays until this member's next motion: the shields, after the party's
        // motion, take the frame's target from it as PlayerMotion's one PlayerGetTarget does.
        subjects.push_back(
            CameraSubject{actor.position(), actor.followPoint(), actor.height() * 0.5f});
    }
    // Every rider hangs on its carrier's node as posed this frame; the camera sees it there.
    PartyCombo::carry(players);
    for (usize i = 0; i < players.size() && i < subjects.size(); ++i) {
        if (players[i].combo.riding) {
            const auto& actor = players[i].actor;
            subjects[i] =
                CameraSubject{actor.position(), actor.followPoint(), actor.height() * 0.5f};
        }
    }
    for (PlayerRuntime& runtime : players) {
        runtime.knockback.endFrame();
    }
    passIt(players, ticks, level, contacts);
    return subjects;
}
} // namespace gdl::game
