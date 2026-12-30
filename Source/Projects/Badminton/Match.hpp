#pragma once

#include "Flight.hpp"
#include "HudView.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace badminton {

enum class Motion { Ready, Forehand, Drive, Low, Backhand, Overhead, Serve, Move, ReadyLow, ReadyHigh, SwitchStance,
                    LowLeftNet, LowLeftLift, LowRightNet, LowRightLift, LowUpDrive, LowUpClear,
                    HighLeftNet, HighLeftLift, HighRightNet, HighRightLift, HighUpDrive, HighUpClear,
                    LowLeftKill, LowRightKill, LowUpKill, HighLeftSmash, HighRightSmash, HighUpSmash };
inline constexpr std::array motionNames{"Ready","Forehand","Drive","Low","Backhand","Overhead","Serve","Move",
    "ReadyLow","ReadyHigh","SwitchStance",
    "LowLeftNet","LowLeftLift","LowRightNet","LowRightLift","LowUpDrive","LowUpClear",
    "HighLeftNet","HighLeftLift","HighRightNet","HighRightLift","HighUpDrive","HighUpClear",
    "LowLeftKill","LowRightKill","LowUpKill","HighLeftSmash","HighRightSmash","HighUpSmash"};
inline bool isDirect(Motion m) { return m>=Motion::LowLeftNet && m<=Motion::HighUpSmash; }
inline bool isStroke(Motion m) { return (m>=Motion::Forehand && m<=Motion::Serve) || isDirect(m); }

struct Swing {
    // Join is the second button arriving during an existing single press.
    enum class Button { Light, Heavy, Both, Join, Precision };
    Guard guard;
    Button button;
    Swing(Guard g,Button b) : guard(g),button(b) {}
    Swing(Guard g,bool heavy) : Swing(g,heavy?Button::Heavy:Button::Light) {}
};
inline Motion directMotion(Guard guard, bool heavy, bool high) {
    if (guard==Guard::Left)
        return high ? (heavy?Motion::HighLeftLift:Motion::HighLeftNet) : (heavy?Motion::LowLeftLift:Motion::LowLeftNet);
    if (guard==Guard::Right)
        return high ? (heavy?Motion::HighRightLift:Motion::HighRightNet) : (heavy?Motion::LowRightLift:Motion::LowRightNet);
    return high ? (heavy?Motion::HighUpClear:Motion::HighUpDrive) : (heavy?Motion::LowUpClear:Motion::LowUpDrive);
}
inline Motion attackMotion(Guard guard,bool high) {
    if (guard==Guard::Left) return high ? Motion::HighLeftSmash : Motion::LowLeftKill;
    if (guard==Guard::Right) return high ? Motion::HighRightSmash : Motion::LowRightKill;
    return high ? Motion::HighUpSmash : Motion::LowUpKill;
}

// Indexed by keyboard digit. X is from the receiving player's perspective.
struct Feed {
    const char* label;
    Shot shot;
    Motion motion;
    float x, depth;
};
inline constexpr std::array<Feed,10> feeds{{
    {"右扣杀", Shot::Smash, Motion::Overhead, 1.40f,3.70f},
    {"短发球", Shot::ShortServe, Motion::Serve, 1.08f,2.43f},
    {"长发球", Shot::LongServe, Motion::Serve, 1.08f,6.15f},
    {"左吊球", Shot::Drop, Motion::Overhead,-1.91f,1.23f},
    {"右吊球", Shot::Drop, Motion::Overhead, 1.91f,1.23f},
    {"左平抽", Shot::Drive, Motion::Drive,-1.76f,4.65f},
    {"右平抽", Shot::Drive, Motion::Drive, 1.76f,4.65f},
    {"左高远", Shot::Clear, Motion::Overhead,-2.02f,6.10f},
    {"右高远", Shot::Clear, Motion::Overhead, 2.02f,6.10f},
    {"左扣杀", Shot::Smash, Motion::Overhead,-1.40f,3.70f}
}};

struct Clip {
    glm::vec3 center{}; // RacketSocket + 462 mm along the shaft at RacketContact
    float hit = 0, duration = 0;
    // Actual string-bed path sampled at 120 Hz, centred on RacketContact.
    std::array<glm::vec3,13> sweep{};
};
using Profile = std::array<Clip, motionNames.size()>;
using Profiles = std::array<Profile, 2>;
struct Controls {
    glm::vec2 direction{}; // right, forward
    std::optional<Shot> stroke;
    bool dash = false; // Shift / RT press, consumed once
    std::optional<float> dashAxis; // vertical axis at the key edge, zero for RT
    bool dashHeld = false; // keyboard Shift level, retained between simulation ticks
    bool toggleStance = false;
    int feed = -1;
    bool resetFeed = false, toggleRepeat = false;
    std::optional<Swing> swing;
    bool toggleFocus = false;
    int focusSpeedSteps = 0;
    glm::vec2 aimDelta{}; // relative mouse travel, positive Y down
    float powerSteps = 0;
    bool space = false; // contextual keyboard action, separate from gamepad Y
};
enum class Chase { Off, Running, Planted };

// Absolute displacement keeps the support feet, swept hit test and future
// cue samples on the same path, including a shortened step at the boundary.
struct Dash {
    bool high=false;
    int frame=-1;
    glm::vec3 start{}, end{};
    bool awaitingDirection=false;
    bool chain=false; // a held retreat can take another step on the next plant
    Chase chase=Chase::Off;
    Guard chaseGuard=Guard::Neutral;
    glm::vec3 chaseTarget{};
    int duration() const { return high ? 60 : 52; }
    bool active() const { return frame>=0 && frame<duration(); }
    float phase() const { return glm::clamp(float(frame)/duration(),0.f,1.f); }
    float travel() const {
        const float t=phase();
        return high ? .52f*glm::smoothstep(.02f,.50f,t)+.48f*glm::smoothstep(.45f,.90f,t)
                    : glm::smoothstep(.03f,.76f,t);
    }
    static constexpr int holdFrames=12;
    glm::vec3 position() const { return glm::mix(start,end,travel()); }
    glm::vec3 advance(glm::vec3 pos) {
        // After 100 ms of holding, a short serve may need a shorter
        // first stride. Rebase the curve at the current position so the
        // root stays continuous and the feet still finish on frame 52.
        if (frame==holdFrames && chase==Chase::Running && chaseGuard!=Guard::Neutral &&
            glm::dot(chaseTarget-end,end-start)<0) {
            const float t=travel();
            end=glm::dot(chaseTarget-pos,end-start)>0 ? chaseTarget : pos;
            start=(pos-end*t)/(1.f-t);
            chaseTarget=end;
        }
        ++frame;
        return position();
    }
};
struct Athlete {
    glm::vec3 pos{}, velocity{};
    float turn = 0, energy = 1;
    Motion motion = Motion::Ready;
    float elapsed = 0, rate = 1;
    Dash dash{};
    bool striking() const { return isStroke(motion); }
};
// A receipt for presentation. Only checkSwing can issue one, after the
// swept-volume test has already decided the result of the rally.
struct ContactSample {
    unsigned swing, step;
    float fraction, elapsed, turn;
    glm::vec3 base, cork, incoming, outgoing;
    Motion motion;
    glm::vec3 focusOffset{};
    FocusJump jump{};
    float flightScale=1;
};
struct Window {
    Motion motion = Motion::Ready;
    float time = 0;
    glm::vec3 center{}, base{};
    float turn = 0;
};

inline constexpr float tick = 1.f/120;
inline constexpr float contactRadius = .235f;
inline constexpr float width = 2.59f, length = 6.70f;
inline float side(int player) { return player ? -1.f : 1.f; }
inline glm::vec3 rotate(glm::vec3 v, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return {v.x*c + v.z*s, v.y, v.z*c - v.x*s};
}
inline glm::vec3 offset(int player, glm::vec3 v, float turn) {
    v.x *= side(player);
    v.z *= side(player);
    return rotate(v, turn);
}

// Model-space reach, in metres. The same geometry drives collision and F6.
struct ReachZone {
    glm::vec3 center, radii;

    bool contains(glm::vec3 local) const {
        const auto q=(local-center)/radii;
        return glm::dot(q,q)<=1.000001f;
    }

    // For an interior hit, projecting radially to the surface only scales
    // the ellipsoid gradient. At the centre use the incoming side instead.
    glm::vec3 outwardNormal(glm::vec3 local,glm::vec3 travel) const {
        auto d=local-center;
        if (glm::dot(d,d)<1e-10f) d=-travel;
        if (glm::dot(d,d)<1e-10f) return {0,0,-1};
        return glm::normalize(d/(radii*radii));
    }

    // Aim from the net-facing surface at the same lateral position and
    // height. Crossing the centre late must not reverse the return.
    glm::vec3 frontNormal(glm::vec3 local) const {
        auto q=(local-center)/radii;
        q.z=-std::sqrt(std::max(0.f,1.f-q.x*q.x-q.y*q.y));
        return glm::normalize(q/radii);
    }

    // Clip a moving cork against a unit sphere after scaling out the radii.
    // Sweeping both endpoints catches drives that cross a thin edge in one tick.
    bool intersect(glm::vec3 a,glm::vec3 b,float& enter,float& leave) const {
        const auto q=(a-center)/radii, v=(b-a)/radii;
        const float vv=glm::dot(v,v);
        if (vv<1e-12f) return contains(a);
        const float mid=-glm::dot(q,v)/vv;
        const auto nearest=q+v*mid;
        const float chord=1.000001f-glm::dot(nearest,nearest);
        if (chord<0) return false;
        const float half=std::sqrt(chord/vv);
        enter=std::max(enter,mid-half);
        leave=std::min(leave,mid+half);
        return enter<=leave;
    }
};

inline constexpr float focusReach=.32f;
inline glm::vec3 focusAxis(Guard g) {
    if (g==Guard::Left) return {-1,0,0};
    if (g==Guard::Right) return {1,0,0};
    return {0,1,0}; // neutral uses the same overhead default as a click
}

// A direction change retracts the old volume as the new one extends.
inline glm::vec3 zoneShift(Guard g,glm::vec3 reach) {
    const auto axis=focusAxis(g);
    return axis*std::max(0.f,glm::dot(reach,axis));
}

// Copyable so the rhythm preview and the live sweep see the same hand
// travel, including a reversal while entering or leaving focus.
struct FocusReach {
    glm::vec3 start{}, target{}, offset{};
    int elapsed=0;
    void advance(bool focused,Guard guard) {
        const auto next=focused ? focusAxis(guard)*focusReach : glm::vec3{};
        if (next!=target) {
            start=offset;
            target=next;
            elapsed=0;
        }
        constexpr int duration=22;
        if (elapsed<duration)
            offset=glm::mix(start,target,glm::smoothstep(0.f,float(duration),float(++elapsed)));
    }
};

inline ReachZone reachZone(Guard g,glm::vec3 reach={}) {
    const auto shift=zoneShift(g,reach);
    if (g==Guard::Left)  return {glm::vec3(-.70f,1.00f,-.72f)+shift,{.74f,.81f,.85f}};
    if (g==Guard::Right) return {glm::vec3( .70f,1.00f,-.72f)+shift,{.74f,.81f,.85f}};
    return {glm::vec3(.10f,2.00f,-.60f)+shift,{.94f,.68f,.90f}};
}

inline ReachZone focusSlowZone(Guard guard,glm::vec3 reach) {
    auto zone=reachZone(guard,reach);
    zone.radii+=glm::vec3(1.55f);
    return zone;
}

// Copy the blend along with the shuttle for previews. Entering Q inside
// the volume still takes 18 ticks to reach the configured slow motion.
struct FocusRate {
    int elapsed=0;
    float advance(bool inside,float target) {
        constexpr int duration=18;
        elapsed=std::clamp(elapsed+(inside?1:-1),0,duration);
        return glm::mix(1.f,target,glm::smoothstep(0.f,float(duration),float(elapsed)));
    }
};

// The middle button sets the initial velocity itself. No target fitting,
// net clearance correction or player turn should change these angles.
inline glm::vec3 precisionVelocity(FocusAim aim) {
    const float yaw=glm::radians(aim.yaw), pitch=glm::radians(aim.pitch);
    const float speed=aim.power*aim.maxSpeed;
    const float horizontal=speed*std::cos(pitch);
    return {horizontal*std::sin(yaw),speed*std::sin(pitch),-horizontal*std::cos(yaw)};
}

// Standard mouse returns use this mapping. The normal steers the target in
// court space, leaving net clearance and speed to the shot's flight solve.
inline glm::vec3 mouseReturnTarget(glm::vec3 cork,glm::vec3 normal,Shot shot) {
    struct Aim { float depth, adjustment, degrees; };
    const auto aim=[shot,cork]() -> Aim {
        switch (shot) {
        case Shot::NetShot: return {1.05f,.35f,20.f};
        // Leave room for a softer descent when brushing from farther
        // back. A front-court spin should fall just behind the tape.
        case Shot::SpinNet: return {.43f+.14f*std::clamp(cork.z-.5f,0.f,5.f),.12f,15.f};
        case Shot::Lift:    return {5.95f,.50f,15.f};
        case Shot::Drive:   return {4.76f,.70f,14.f};
        case Shot::Clear:   return {5.80f,.55f,14.f};
        case Shot::NetKill: return {2.15f,.40f,18.f};
        case Shot::Smash:   return {3.68f,.55f,14.f};
        default:            return {length*.5f,0,0};
        }
    }();
    const float depth=aim.depth+aim.adjustment*normal.y;
    const float dx=(cork.z+depth)*std::tan(glm::radians(aim.degrees)*normal.x);
    // Ease towards the sideline while keeping 18 cm of out-of-bounds risk.
    const float baseX=std::clamp(cork.x,-width,width);
    const float room=width+.18f-(dx<0 ? -baseX : baseX);
    return {baseX+room*std::tanh(dx/room),0,-depth};
}

inline bool inCourt(glm::vec3 p, int receiver) {
    return std::abs(p.x) <= width && p.z * side(receiver) > 0 && std::abs(p.z) <= length;
}
inline Verdict judge(glm::vec3 p, int receiver, bool serve, float serviceSide) {
    if (!inCourt(p, receiver)) return Verdict::Out;
    if (serve && (std::abs(p.z) < 1.98f || p.x*serviceSide > .02f)) return Verdict::ServiceFault;
    return Verdict::In;
}
inline bool won(int a, int b, int goal) { return a >= goal && (a-b >= 2 || a >= goal+4); }

class Match {
public:
    explicit Match(const Profiles& profiles, bool gm=false) : rig(profiles) {
        switchTicks = std::max(1,int(std::round(clip(0,Motion::SwitchStance).duration/tick)));
        hud.gm = gm;
        if (gm) resetPractice();
        else ready();
    }
    HudView hud{};
    Athlete players[2];
    Flight shuttle{};
    int lastHitter = -1;
    Shot lastShot = Shot::ShortServe;
    // A subsequent air swing must not cancel the shuttle's tumble.
    struct SpinFlight {
        glm::vec3 incoming{}, outgoing{};
        float side=1, elapsed=0;
    } spin;
    unsigned contacts = 0, points = 0;
    unsigned swingId = 0, simulationStep = 0;
    std::optional<ContactSample> contact;

    // Human swings can take their time in free practice and after contact.
    // Incoming shuttles still use the original prediction and sweep clock.
    static constexpr float swingTempo=.85f;
    float strokeMarker() const { return clip(0,players[0].motion).hit; }
    // Read-only animation inputs. Different keyboard shots can share a
    // clip, and the Q dial can reopen while the previous shot recovers.
    std::optional<Shot> selectedReturn() const { return hud.queued ? pending : std::nullopt; }
    float precisionPower() const {
        return std::clamp(glm::length(precisionLaunch)/glm::length(precisionVelocity({0,0,1})),0.f,1.f);
    }
    float strokePoseTime(float held=0) const {
        const auto& p=players[0];
        const auto& action=clip(0,p.motion);
        if (p.elapsed<action.hit) {
            // Keep the initial rate and exact marker. The derivative at
            // the end of this curve is swingTempo, easing into the return.
            const float u=p.elapsed/action.hit;
            return p.elapsed+(1-swingTempo)*p.elapsed*u*(1-u);
        }
        if (!contact || !isDirect(p.motion) || held<=0) return p.elapsed;
        // A render frame can contain several physics steps. Ease the time
        // held for the contact sample back in over the follow-through.
        const float from=contact->elapsed+held;
        const float until=std::min(action.duration,from+.16f);
        if (p.elapsed>=until) return p.elapsed;
        return p.elapsed-held*(1-glm::smoothstep(from,until,p.elapsed));
    }
    FocusJump strikeJump() const {
        if (contact) return contact->jump;
        auto jump=hud.jump;
        if (jump.active() && hud.swinging) {
            const auto& p=players[0];
            jump.advance(timedSwing && plannedSteps>nextStep ? float(plannedSteps-nextStep)
                : std::max(0.f,strokeMarker()-p.elapsed)/std::max(.00001f,p.rate*tick));
        }
        return jump;
    }
    // The committed approach already includes all movement up to the
    // stroke. Manual redirection invalidates this forecast in approachSwing.
    glm::vec3 strikeBase() const {
        if (contact) return contact->base;
        if (timedSwing && plannedSteps>0) return approach[plannedSteps-1].pos;
        return players[0].pos;
    }
    float reachWeight(bool arm=false) const {
        const float end=std::max(reachStart+tick,strokeMarker());
        const float weight=glm::smoothstep(reachStart,end,players[0].elapsed);
        if (!arm || swingShot!=Shot::NetShot) return weight;
        // Open the elbow earlier to soften the peak of a short net reach.
        const float u=std::clamp((players[0].elapsed-reachStart)/(end-reachStart),0.f,1.f);
        return glm::mix(weight,u,.25f);
    }
    // The predicted target in the player's frame at impact, not the
    // position of the shuttle a few ticks later on its outgoing flight.
    std::optional<glm::vec3> strikeTarget() const {
        if (!hud.swinging) return {};
        if (contact) return rotate(contact->cork-contact->base,-contact->turn);
        if (!reaching || !hud.windingUp()) return {};
        return clip(0,players[0].motion).center + correction;
    }

    // Model-space correction for the currently playing arm animation.
    // A return holds the contact position briefly instead of following
    // the outgoing shuttle back across the court.
    glm::vec3 racketCorrection() const {
        const auto& p=players[0];
        if (!hud.swinging || !reaching) return {};
        const float hit=clip(0,p.motion).hit;
        const float out=1.f-glm::smoothstep(hit,hit+.14f,p.elapsed);
        return correction*(reachWeight()*out);
    }

    void restart() {
        const bool assist = hud.assisted;
        const auto speed=hud.focusSpeed;
        const bool path=hud.showTrajectory, zones=hud.showZones, shoulder=hud.shoulderView, eyes=hud.firstPerson;
        *this = Match(rig,hud.gm);
        hud.assisted = assist;
        hud.focusSpeed=speed;
        hud.showTrajectory=path;
        hud.showZones=zones;
        hud.shoulderView=shoulder;
        hud.firstPerson=eyes;
    }

    void resetPractice() {
        exitFocus();
        hud.focusAim={};
        hud.focusOffset={};
        focusReachState={};
        feedBase = {0,0,3.57f};
        prepareFeed(-1);
        hud.paused = hud.repeat = false;
        players[1].pos = {0,0,-3.85f};
        shuttle = {players[1].pos+offset(1,clip(1,Motion::Serve).center,0),{}};
        hud.shuttle = shuttle.pos;
        hud.stamina = 1;
    }

    void stepFrame(Controls input) {
        if (hud.paused || hud.phase == Phase::Finished) return;
        beginFrame(input);
        if (hud.gm) {
            practice(input);
        } else if (hud.phase == Phase::Point) {
            if (clock >= 1.55f) ready();
        } else if (hud.phase == Phase::Serve) {
            serve(input);
        } else {
            rally(input);
        }
        endFrame(input);
    }

private:
    friend class Duel;

    void beginFrame(Controls& input,float shuttleRate=1.f) {
        ++simulationStep;
        if (input.toggleStance) hud.highStance = !hud.highStance;
        const bool retime=shuttleRate!=hud.shuttleRate;
        if (retime) hud.shuttleRate=hud.flightScale=shuttleRate;
        updateFocus(input,retime);
        updateDash(input);
        clock += tick;
        // Keep a single reversible clock even if a swing or footwork takes
        // animation priority. No second key press can restart the transfer.
        stanceTick = std::clamp(stanceTick + (hud.highStance ? 1 : -1),0,switchTicks);
        hud.stanceBlend = float(stanceTick)/switchTicks;
        auto& human = players[0];
        if (!human.striking() && human.motion!=Motion::Move && human.motion!=idle(0))
            change(0,idle(0));
        hud.feedbackLife = std::max(0.f, hud.feedbackLife-tick*1.5f);
        hud.tiredLife=std::max(0.f,hud.tiredLife-tick);
        // In a duel the far athlete has their own input and animation clock.
        for (int i=0; i<(hud.online ? 1 : 2); ++i) {
            auto& p = players[i];
            if (p.striking()) {
                const auto& action=clip(i,p.motion);
                p.elapsed += tick*p.rate;
                const float left=action.duration-p.elapsed;
                if (left<=.00001f) change(i,idle(i));
                else if (!i && hud.recoveryLeft>0) hud.recoveryLeft=left/p.rate;
                else if (i && p.elapsed>=action.hit) p.rate=1;
            }
        }
        if (!hud.gm && input.swing) startSwing(*input.swing);
    }

    void endFrame(const Controls& input) {
        auto& human = players[0];
        if (hud.receiver || (hud.phase!=Phase::Rally && hud.phase!=Phase::Feeding))
            human.dash.chase=Chase::Off;
        if (hud.windingUp()) {
            const auto& action=clip(0,human.motion);
            if (human.elapsed+.00001f>=action.hit+int(action.sweep.size()/2)*tick) {
                feedback(Feedback::Miss);
                recordSwing();
                startRecovery();
            }
        } else if (!hud.swinging && human.striking() && hud.recoveryLeft==0 &&
                   human.elapsed+.00001f>=strokeMarker()) {
            // A committed keyboard return may miss or the rally may end
            // before the animation marker. Still play its follow-through.
            startRecovery();
        }
        hud.shuttle = shuttle.pos;
        hud.stamina = players[0].energy;
        hud.player=human.pos;
        hud.playerTurn=human.turn;
        hud.inRange=Guard::Neutral;
        if (hud.phase==Phase::Rally && hud.receiver==0 && shuttle.pos.z>0) {
            const auto guard=hud.activeGuard();
            if (guard!=Guard::Neutral && reachZone(guard,hud.zoneOffset()).contains(rotate(shuttle.pos-human.pos,-human.turn)))
                hud.inRange=guard;
        }
        // A pre-aim or wheel adjustment alone never opens the directional
        // guide. Retain an aimed shot through its wind-up until contact.
        const bool playable=hud.focused && hud.inRange==hud.focusGuard && hud.inRange!=Guard::Neutral;
        if (!playable || hud.queued || hud.recoveryLeft>0 || hud.needsFocus)
            hud.precisionAiming=false;
        else if (human.striking())
            hud.precisionAiming=hud.precisionAiming && hud.swingPrecision;
        else
            hud.precisionAiming=human.energy+.000001f>=precisionCost() &&
                (hud.precisionAiming || input.aimDelta!=glm::vec2{});
        updateBeats(input);
        if (hud.phase == Phase::Rally && ++trailStep % 2 == 0) {
            hud.tailCount = std::min(int(hud.tail.size()), hud.tailCount+1);
            for (int j=hud.tailCount-1; j>0; --j) hud.tail[j] = hud.tail[j-1];
            hud.tail[0] = shuttle.pos;
        }
    }

    Profiles rig;
    FocusReach focusReachState;
    FocusRate focusRate;
    FocusJump previousJump;
    glm::vec3 previousReach{};
    float clock = 0, serviceSide = 1, reaction = 0, selectedAt = 0;
    bool serving = false, committed = false, missed = false, leaveOut = false;
    int trailStep = 0;
    int stanceTick = 0, switchTicks;
    std::uint32_t seed = 0x91ecc7u;
    std::optional<Shot> pending;
    Window window;
    std::vector<Window> options;
    std::array<Window,motionNames.size()> swingOptions{};
    Shot swingShot=Shot::Drive;
    glm::vec3 precisionLaunch{};
    float closest=1000;
    bool reaching=false;
    float reachStart=0;
    glm::vec3 correction{};
    // The common mouse cue precedes contact by 20 physics ticks. Both
    // strokes have time to reach the same point without pausing the shuttle.
    static constexpr int beatLead=20, beatTolerance=5, beatTravel=78;
    struct Footstep {
        glm::vec3 pos{}, velocity{};
        float turn=0, cost=0;
    };
    std::vector<Footstep> approach;
    glm::vec2 approachDirection{};
    bool approachAssist=false, approachHigh=false;
    int plannedSteps=0, nextStep=0;
    bool timedSwing=false;
    glm::vec2 stick{};
    glm::vec3 feedBase{};

    const Clip& clip(int player, Motion motion) const { return rig[player][int(motion)]; }
    // The player is stationary while focused. Use the same local centre,
    // including the upcoming jump and guard reach, on all three paths:
    // live flight, trajectory preview and the late-hit wind-up.
    float flightRate(FocusRate& rate,glm::vec3 ball,glm::vec3 reach) const {
        if (!hud.focused || hud.receiver!=0) return hud.shuttleRate;
        const auto& p=players[0];
        const auto local=rotate(ball-p.pos,-p.turn);
        return hud.shuttleRate*rate.advance(focusSlowZone(hud.readyGuard(),reach).contains(local),hud.focusSpeed);
    }

    void exitFocus() {
        // Keep the last guard as an ordinary, immediately steerable guard.
        // FocusReach and the camera can ease out independently of input.
        if (hud.focusGuard!=Guard::Neutral) hud.guard=hud.focusGuard;
        hud.focusGuard=Guard::Neutral;
        hud.focused=false;
        hud.precisionAiming=false;
        hud.flightScale=hud.shuttleRate;
        focusRate={};
    }

    void updateFocus(Controls& input,bool rateChanged) {
        const float previousTarget=hud.focusSpeed;
        const bool wasFocused=hud.focused;
        if (hud.gm && input.focusSpeedSteps) {
            const int speed=int(std::lround(hud.focusSpeed*10))+input.focusSpeedSteps;
            hud.focusSpeed=std::clamp(speed,1,10)*.1f;
        }
        if (input.toggleFocus) {
            if (hud.focused) exitFocus();
            else if (hud.phase!=Phase::Point) {
                const auto g=hud.activeGuard();
                hud.focusGuard=g==Guard::Neutral?Guard::Up:g;
                hud.focused=true;
                hud.focusAim={};
            }
        }
        if (hud.focusGuard!=Guard::Neutral) hud.guard=hud.focusGuard;
        if (hud.focused) {
            players[0].velocity={};
            players[0].dash={};
            if (!hud.swinging && !hud.ownServe()) hud.focusAim.adjust(input.aimDelta,input.powerSteps);
        }
        const bool overhead=hud.focused && hud.highStance && hud.readyGuard()==Guard::Up;
        const bool launchJump=input.space && hud.canFocusJump() && !players[0].striking();
        if (launchJump) hud.jump.frame=0;
        // Repeated presses during a jump cannot also queue a smash.
        if (input.space && !overhead && !hud.jump.active()) input.stroke=Shot::Smash;
        if (hud.phase==Phase::Rally && !hud.receiver && (rateChanged || launchJump ||
            wasFocused!=hud.focused || (hud.focused && previousTarget!=hud.focusSpeed)))
            retimeFlight(input);
        previousReach=hud.focusOffset;
        previousJump=hud.jump;
        hud.jump.advance();
        focusReachState.advance(hud.focused,hud.activeGuard());
        hud.focusOffset=focusReachState.offset;
    }

    void retimeFlight(const Controls& input) {
        // A click on a green cue may precede Q by a few ticks, or arrive
        // on the same frame. Refit only that accepted cue, never an idle
        // swing or a miss. Contact still requires the live swept test.
        Guard locked=Guard::Neutral;
        if (timedSwing && hud.windingUp() && nextStep<plannedSteps) locked=hud.swingGuard;
        else if (input.swing && !hud.swinging) {
            const auto g=mouseGuard(*input.swing);
            if (hud.beats[int(g)].ready) locked=g;
        }
        predict(true);
        // The rate can change throughout the remaining flight. Reuse the
        // sampled crossing time for an already committed keyboard return.
        if (committed) for (const auto& w:options) if (w.motion==window.motion) {
            window.time=w.time;
            auto& hitter=players[0];
            hitter.rate=std::max(0.f,clip(0,window.motion).hit-hitter.elapsed)/std::max(tick,w.time-clock);
            break;
        }
        if (locked!=Guard::Neutral) {
            updateBeats(input,locked);
            if (hud.swinging) {
                const auto& beat=hud.beats[int(locked)];
                if (beat.ready) fitSwing(beat);
                else reaching=false;
            }
        }
    }
    Motion idle(int i) const {
        if (i) return Motion::Ready;
        if (!stanceTick) return Motion::ReadyLow;
        if (stanceTick==switchTicks) return Motion::ReadyHigh;
        return Motion::SwitchStance;
    }
    float random() {
        seed = seed*1664525u+1013904223u;
        return float(seed>>8) / 16777216.f;
    }
    void change(int player, Motion motion, float rate=1) {
        auto& p = players[player];
        if (!player) {
            hud.recoveryTotal=hud.recoveryLeft=0;
            hud.swinging=isDirect(motion);
            if (!hud.swinging) hud.swingSpin=hud.swingPrecision=false;
        }
        p.motion = motion;
        p.elapsed = 0;
        p.rate = rate;
    }
    void clearSelection() {
        pending.reset();
        committed = missed = leaveOut = false;
        hud.serveLocked=false;
        hud.servePreview=Verdict::None;
        hud.queued = hud.showAim = hud.showLanding = hud.showIntercept = false;
        hud.shot = "";
        hud.timeToHit = 0;
        hud.pressLight=hud.pressHeavy=-1;
        stick = {};
        window = {};
    }

    static constexpr float lightCost=.04f, heavyCost=.12f, attackCost=.14f;
    float precisionCost() const { return glm::mix(lightCost,heavyCost,hud.focusAim.power); }

    static float shotCost(Shot shot) {
        return shot==Shot::Smash ? attackCost : .035f;
    }
    bool affordable(float cost) {
        if (players[0].energy+.000001f>=cost) return true;
        hud.tiredLife=.65f;
        return false;
    }
    bool spend(float cost) {
        if (!affordable(cost)) return false;
        players[0].energy=std::max(0.f,players[0].energy-cost);
        hud.tiredLife=0;
        return true;
    }

    bool commitSelection(int i,Motion motion,float rate=1) {
        if (!i && !spend(shotCost(*pending))) {
            clearSelection();
            return false;
        }
        change(i,motion,rate);
        committed=true;
        return true;
    }

    void startRecovery() {
        // A late hit or a completed miss sweep may have already played
        // some of the follow-through.
        // Keep that pose and let the actual clip clock unlock the next stroke.
        auto& p=players[0];
        p.rate=swingTempo;
        hud.recoveryTotal=hud.recoveryLeft=(clip(0,p.motion).duration-p.elapsed)/p.rate;
    }

    Guard mouseGuard(Swing input) const {
        if (hud.focusGuard!=Guard::Neutral) return hud.focusGuard;
        return input.guard==Guard::Neutral ? Guard::Up : input.guard;
    }

    Motion configureSwing(Guard g,bool high,Swing::Button button) {
        hud.swingGuard=g;
        hud.swingHeavy=button==Swing::Button::Heavy;
        hud.swingAttack=button==Swing::Button::Both || button==Swing::Button::Join;
        hud.swingSpin=hud.focused && !high && button==Swing::Button::Light;
        hud.swingPrecision=button==Swing::Button::Precision;
        if (hud.swingPrecision) {
            swingShot=Shot::Precision;
            hud.swingLabel="精确击球";
            precisionLaunch=precisionVelocity(hud.focusAim);
            // Use the longer wind-up for a hard stroke or a rising lift.
            return directMotion(g,hud.focusAim.power>=.55f || hud.focusAim.pitch>=30.f,high);
        }
        if (hud.swingSpin) {
            swingShot=Shot::SpinNet;
            hud.swingLabel=g==Guard::Left ? "左侧搓球" : g==Guard::Right ? "右侧搓球" : "上方搓球";
            return directMotion(g,false,false);
        }
        if (hud.swingAttack) {
            swingShot=high ? Shot::Smash : Shot::NetKill;
            hud.swingLabel=high ? "扣杀" : "扑杀";
            return attackMotion(g,high);
        }
        const bool heavy=hud.swingHeavy;
        swingShot=g==Guard::Up ? (heavy?Shot::Clear:Shot::Drive)
                               : (heavy?Shot::Lift:Shot::NetShot);
        hud.swingLabel=g==Guard::Left ? (heavy?"左侧挑球":"左侧放网") :
                       g==Guard::Right ? (heavy?"右侧挑球":"右侧放网") :
                                         (heavy?"上方高远":"上方平抽");
        return directMotion(g,heavy,high);
    }

    void joinSwing() {
        if (!hud.windingUp() || hud.swingAttack || hud.swingPrecision) return;
        auto& p=players[0];
        const float paid=hud.swingHeavy ? heavyCost : lightCost;
        if (!spend(attackCost-paid)) return;
        const bool high=p.motion>=Motion::HighLeftNet && p.motion<=Motion::HighUpClear;
        const auto motion=configureSwing(hud.swingGuard,high,Swing::Button::Join);
        // Preserve the first click's time to contact, approach and IK target
        // across clips with different contact markers. Do not restart P2.
        const auto& from=clip(0,p.motion);
        const auto& to=clip(0,motion);
        const float ratio=to.hit/from.hit;
        p.elapsed*=ratio;
        p.rate*=ratio;
        reachStart*=ratio;
        if (reaching) correction+=from.center-to.center;
        p.motion=motion;
    }

    void startSwing(Swing input) {
        // A mouse press has its own clock. Never steal an opponent's wind-up
        // or turn an early practice swing into a queued return.
        if (hud.ownServe() && (committed || input.button==Swing::Button::Precision)) return;
        if (input.button==Swing::Button::Precision && (!hud.focused || hud.swinging)) return;
        if (input.button==Swing::Button::Join && hud.swinging) {
            joinSwing();
            return;
        }
        if (players[0].striking()) return;
        const float cost=input.button==Swing::Button::Precision ? precisionCost()
                         : input.button==Swing::Button::Light ? lightCost
                         : input.button==Swing::Button::Heavy ? heavyCost : attackCost;
        if (!spend(cost)) return;
        ++swingId;
        contact.reset();
        hud.contactMeasured=false;
        if ((hud.phase==Phase::Rally && hud.receiver==0) || hud.phase==Phase::Feeding) {
            pending.reset();
            committed=missed=hud.queued=hud.showAim=false;
            hud.shot="";
            stick={};
        }
        const auto g=mouseGuard(input);
        const auto motion=configureSwing(g,hud.highStance,input.button);
        hud.feedback=Feedback::None;
        hud.peakHit=false;
        hud.contactHeight=0;
        hud.feedbackLife=0;
        hud.pressLight=hud.pressHeavy=-1;
        hud.attempt=nullptr;
        reaching=false;
        closest=1000;
        change(0,motion,hud.phase==Phase::Practice?swingTempo:1.f);
        auto& p=players[0];
        fitSwing(hud.beats[int(g)]);
        p.elapsed=tick*p.rate;
    }

    void fitSwing(const Beat& beat) {
        auto& p=players[0];
        timedSwing=beat.ready;
        plannedSteps=nextStep=0;
        if (timedSwing) {
            const auto& action=clip(0,p.motion);
            plannedSteps=std::clamp(int(std::ceil(beat.seconds/tick)),1,int(approach.size()));
            p.rate=(action.hit-p.elapsed)/(plannedSteps*tick);
            reachStart=0;
            reaching=true;
            correction=beat.local-action.center;
        }
    }

    void recordSwing() {
        if (hud.gm && closest<1000) {
            hud.attempt=hud.swingLabel;
            hud.contactError=closest;
        }
    }

    // A fresh key replaces even an airborne shot. Restore the chosen start
    // position and energy so a stance comparison changes just one variable.
    void prepareFeed(int digit) {
        contact.reset();
        hud.recoveryLeft=hud.recoveryTotal=hud.tiredLife=0;
        hud.jump={};
        focusRate={};
        hud.flightScale=hud.shuttleRate;
        hud.contactMeasured=false;
        clearSelection();
        clearPath();
        hud.phase = digit<0 ? Phase::Practice : Phase::Feeding;
        hud.feed = digit;
        hud.server = 1;
        hud.receiver = 0;
        hud.rally = hud.tailCount = trailStep = 0;
        hud.feedback = Feedback::None;
        hud.peakHit=false;
        hud.contactHeight=0;
        hud.verdict = Verdict::None;
        hud.attempt = nullptr;
        hud.swinging = false;
        hud.swingAttack = false;
        hud.swingSpin = false;
        hud.swingPrecision = false;
        hud.swingLabel = "";
        hud.contactError = 0;
        clock = selectedAt = 0;
        seed = 0x91ecc7u;
        players[0] = players[1] = {};
        players[0].pos = feedBase;
        players[0].motion = idle(0);
        if (digit<0) return;
        const auto& f = feeds[digit];
        auto& ai = players[1];
        const bool service = f.motion==Motion::Serve;
        serviceSide = -1.f; // AI serves from negative X to the opposite box.
        ai.pos = service ? glm::vec3(-1.03f,0,-3.18f) : glm::vec3(.48f,0,-3.85f);
        ai.turn = service ? .23f : std::atan2(f.x,f.depth-ai.pos.z);
        change(1,f.motion);
        const auto& c = clip(1,f.motion);
        window = {f.motion,c.hit,ai.pos+offset(1,c.center,ai.turn),ai.pos,ai.turn};
        hud.landing = {f.x,0,f.depth};
        hud.showLanding = true;
    }

    void practice(const Controls& input) {
        if (input.resetFeed) {
            resetPractice();
            return;
        }
        if (input.toggleRepeat) hud.repeat = !hud.repeat;
        if (input.feed>=0 && input.feed<int(feeds.size())) prepareFeed(input.feed);
        else if (hud.phase==Phase::Practice && hud.repeat && hud.feed>=0 && clock>=.80f)
            prepareFeed(hud.feed);

        if (input.swing) startSwing(*input.swing);
        if (hud.phase==Phase::Rally) {
            rally(input);
            return;
        }
        auto& p=players[0];
        if (hud.phase==Phase::Feeding) select(input);
        const bool manual = !pending && glm::length(input.direction)>.16f;
        const bool stepping=p.dash.active();
        move(0,manual ? p.pos+glm::vec3(input.direction.x,0,-input.direction.y)*2.f : p.pos,false);
        p.turn *= .943f;
        if (hud.phase==Phase::Practice) {
            if (manual || stepping) feedBase=p.pos;
            return;
        }
        // The feed is released at the animation's measured contact marker.
        // Bypass match AI targeting and spread, including on repeat shots.
        const float left = std::max(0.f,window.time-clock);
        const float u = left/window.time;
        shuttle = {window.center+glm::vec3(0,.23f*u*(2-u),0),{}};
        if (left>.0001f) return;
        const auto shot = feeds[hud.feed].shot;
        shuttle = launch(window.center,hud.landing,shot);
        if (pending) selectedAt -= clock; // early input is relative to the new flight
        beginFlight(1,shot);
    }

    void ready() {
        contact.reset();
        hud.recoveryLeft=hud.recoveryTotal=hud.tiredLife=0;
        hud.jump={};
        hud.contactMeasured=false;
        clearSelection();
        clearPath();
        hud.peakHit=false;
        hud.contactHeight=0;
        hud.swinging=false;
        hud.swingAttack=false;
        hud.swingSpin=false;
        hud.swingPrecision=false;
        hud.swingLabel="";
        clock = 0;
        hud.phase = Phase::Serve;
        hud.rally = hud.tailCount = 0;
        hud.verdict = Verdict::None;
        hud.feedback = Feedback::None;
        hud.receiver = 1-hud.server;
        serviceSide = (hud.score[hud.server]%2 ? -1.f : 1.f)*side(hud.server);
        for (int i=0;i<2;++i) {
            float energy = players[i].energy;
            players[i] = {};
            players[i].motion = idle(i);
            players[i].energy = std::min(1.f,energy+.34f);
            const float x = i==hud.server ? serviceSide*1.03f : -serviceSide*1.18f;
            players[i].pos = {x,0,side(i)*(i==hud.server?3.18f:3.94f)};
        }
        serving = true;
        const int s = hud.server;
        players[s].turn = .23f*serviceSide*side(s);
        const auto serveContact = players[s].pos + offset(s,clip(s,Motion::Serve).center,players[s].turn);
        window = {Motion::Serve,0,serveContact,players[s].pos,players[s].turn};
        shuttle = {serveContact+glm::vec3(0,.21f,0),glm::vec3(0)};
        hud.shuttle = shuttle.pos;
        hud.stamina = players[0].energy;
        reaction = 1.25f;
        hud.serveAim={};
        if (!s) {
            // Solve only the initial diagonal. The marker is off-centre, so
            // swapping sides is not just a sign change on the yaw dial.
            setAim(Shot::ShortServe);
            const auto v=launch(serveContact,hud.aim,Shot::ShortServe).vel;
            hud.serveAim={glm::degrees(std::atan2(v.x,-v.z)),
                          glm::degrees(std::atan2(v.y,std::hypot(v.x,v.z))),
                          glm::length(v)/FocusAim::maxSpeed};
            previewServe();
        }
    }

    void previewServe() {
        // Probe a copy from the future string bed, not the elevated toss.
        // step subdivides at 120 Hz and stops at the first real obstruction.
        Flight probe{window.center,precisionVelocity(hud.serveAim)};
        const auto event=step(probe,10.f);
        hud.aim=probe.pos;
        hud.servePreview=event==Impact::Net ? Verdict::Net : judge(probe.pos,1,true,serviceSide);
    }

    void setAim(Shot shot) {
        hud.showAim = true;
        if (hud.phase==Phase::Serve) {
            const float depth = shot==Shot::LongServe ? 6.02f : 2.51f;
            hud.aim = {-serviceSide*1.29f+stick.x*.93f,0,-depth-stick.y*.38f};
        } else {
            float depth = 5.8f;
            if (shot==Shot::Drop) depth=1.43f;
            if (shot==Shot::Drive) depth=4.76f;
            if (shot==Shot::Smash) depth=3.68f;
            hud.aim = {2.24f*stick.x,0,-std::clamp(depth+stick.y*1.36f,.66f,6.39f)};
        }
    }
    void select(const Controls& input) {
        if (hud.swinging || hud.recoveryLeft>0) return;
        const bool atServe = hud.phase==Phase::Serve;
        if (atServe && hud.serveLocked) return;
        if (atServe && !committed) {
            if (input.aimDelta!=glm::vec2{} || input.powerSteps!=0) {
                hud.serveAim.adjust(input.aimDelta,input.powerSteps);
                previewServe();
            }
            // Consume the same fixed-step middle edge as Q, including its
            // final mouse delta, without starting a return or a second clock.
            if (input.swing && input.swing->button==Swing::Button::Precision) {
                const auto shot=hud.aim.z<-4.34f ? Shot::LongServe : Shot::ShortServe;
                if (!affordable(shotCost(shot))) return;
                precisionLaunch=precisionVelocity(hud.serveAim);
                pending=shot;
                selectedAt=clock;
                hud.serveLocked=hud.queued=true;
                hud.swingLabel="";
                hud.shot="精准发球";
                return;
            }
        }
        if (input.stroke && !committed) {
            const auto shot=atServe ? (*input.stroke==Shot::Clear ? Shot::LongServe : Shot::ShortServe) : *input.stroke;
            if (!affordable(shotCost(shot))) return;
            hud.swingLabel="";
            pending = shot;
            selectedAt = clock;
            hud.queued = true;
            switch (*pending) {
            case Shot::Clear: hud.shot = "高远"; break;
            case Shot::Drop: hud.shot = "吊球"; break;
            case Shot::Drive: hud.shot = "平抽"; break;
            case Shot::Smash: hud.shot = "扣杀"; break;
            case Shot::LongServe: hud.shot = "长发球"; break;
            case Shot::ShortServe: hud.shot = "短发球"; break;
            case Shot::NetShot: hud.shot = "放网"; break;
            case Shot::SpinNet: hud.shot = "搓球"; break;
            case Shot::Lift: hud.shot = "挑球"; break;
            case Shot::NetKill: hud.shot = "扑杀"; break;
            case Shot::Precision: hud.shot = "精确击球"; break;
            }
        }
        if (pending || atServe) {
            if (glm::length(input.direction)>.17f) stick = input.direction;
            if (pending) setAim(*pending);
        }
    }

    void serve(const Controls& input) {
        const int s = hud.server;
        if (!s) select(input);
        else if (!committed && clock>=reaction) {
            pending = random()<.53f ? Shot::ShortServe : Shot::LongServe;
            hud.aim = {-serviceSide*(.46f+1.6f*random()),0,*pending==Shot::ShortServe?2.53f:6.11f};
        }
        if (!committed && pending && commitSelection(s,Motion::Serve)) {
            window.time = clock + clip(s,Motion::Serve).hit;
        }
        if (!players[0].striking()) players[0].energy=std::min(1.f,players[0].energy+tick*.105f);
        if (!committed) return;
        // The player can wait indefinitely. Use the animation's short clock
        // rather than subtracting two large rally times at contact.
        const float marker=clip(s,Motion::Serve).hit;
        const float left=marker-players[s].elapsed;
        const float u = std::clamp(left/marker,0.f,1.f);
        shuttle.pos = window.center + glm::vec3(0,.21f*u*(2-u),0);
        if (left<=.0001f) strike(s);
    }

    void clearPath() {
        hud.beats={};
        timedSwing=false;
        plannedSteps=nextStep=0;
        hud.trajectory.clear();
        hud.pathNext=0;
        hud.pathNet=false;
        hud.inRange=Guard::Neutral;
    }

    // Freeze each possible intercept in court space using the actual clip's
    // contact height. The athlete can approach the shuttle from either side.
    void predict(bool resample=false) {
        options.clear();
        swingOptions={};
        Flight probe = shuttle;
        const int r = hud.receiver;
        const float sign = side(r);
        auto rate=focusRate;
        auto reach=focusReachState;
        auto jump=hud.jump;
        if (resample) {
            // Keep the flown section of F8 and replace only the forecast.
            hud.trajectory.resize(hud.pathNext);
            hud.beats={};
            hud.pathNet=false;
            timedSwing=false;
            plannedSteps=nextStep=0;
        } else {
            clearPath();
            hud.trajectory.push_back(probe.pos);
            hud.pathNext=1;
        }
        const float start=resample ? clock : 0.f;
        const int horizon=int(std::ceil(1200.f/(hud.shuttleRate*(hud.focused?hud.focusSpeed:1.f))));
        for (int n=1; n<=horizon; ++n) {
            const auto before = probe.pos;
            reach.advance(hud.focused,hud.readyGuard());
            jump.advance();
            const float dt=tick*flightRate(rate,before,jump.offset(reach.offset));
            const Impact event = step(probe,dt);
            hud.trajectory.push_back(probe.pos);
            if (event != Impact::None) {
                hud.pathNet=event==Impact::Net;
                break;
            }
            if ((hud.gm && r) || n>horizon/2) continue;
            if (probe.pos.z*sign < .14f || probe.pos.y >= before.y) continue;
            // Plan the approach at each authored racket height. The actual
            // contact on the selected volume determines the outgoing angle.
            if (!r) for (int i=int(Motion::LowLeftNet);i<=int(Motion::HighUpSmash);++i) {
                const auto local=rig[0][i].center;
                if (local.y>before.y || local.y<=probe.pos.y) continue;
                const float frac=(before.y-local.y)/(before.y-probe.pos.y);
                const auto ball=glm::mix(before,probe.pos,frac);
                auto base=ball-local;
                base.y=0;
                if (std::abs(base.x)<=3.75f && base.z>=.4f && base.z<=7.86f)
                    swingOptions[i]={Motion(i),start+(n-1+frac)*tick,ball,base,0};
            }
            for (auto motion : {Motion::Overhead,Motion::Forehand,Motion::Drive,Motion::Backhand,Motion::Low}) {
                const auto local = clip(r,motion).center;
                if (local.y > before.y || local.y <= probe.pos.y) continue;
                const float frac = (before.y-local.y)/(before.y-probe.pos.y);
                const auto ball = glm::mix(before,probe.pos,frac);
                Window best;
                float value = 1e6f;
                for (int a=-4;a<=4;++a) {
                    const float turn = a*.155f;
                    auto base = ball-offset(r,local,turn);
                    base.y = 0;
                    if (std::abs(base.x)>3.75f || base.z*sign<.40f || base.z*sign>7.86f) continue;
                    const float cost = glm::distance(base,players[r].pos)+.39f*std::abs(turn);
                    if (cost<value) {
                        value = cost;
                        best = {motion,start+(n-1+frac)*tick,ball,base,turn};
                    }
                }
                if (best.time>0) options.push_back(best);
            }
        }
        hud.landing = hud.trajectory.back();
        hud.landing.y = 0;
        hud.showLanding = r==0 && !hud.pathNet;
        if (!r && players[0].dash.chase==Chase::Running) aimChase(players[0]);
        leaveOut = r && judge(hud.landing,r,serving,serviceSide)!=Verdict::In;
    }
    static float speed(int i, bool sprint, glm::vec3 delta,float energy,float stance) {
        const float maxSpeed = i ? 4.60f : 5.15f;
        float limit = (maxSpeed+(sprint ? 1.84f : 0.f))*(.74f+.26f*energy);
        if (!i && delta.z!=0) {
            // Court -Z is forward even when the shoulders turn sideways.
            // Taper the penalty towards the sidelines without bending the path.
            constexpr float penalty = .30f;
            const float high = glm::smoothstep(0.f,1.f,stance);
            const float disadvantaged = delta.z<0 ? high : 1.f-high;
            const float depth = delta.z*delta.z/std::max(.000001f,glm::dot(delta,delta));
            limit *= 1.f - penalty*disadvantaged*depth;
        }
        return limit;
    }
    Window choose(int r, bool sprint) const {
        Window best;
        float value = 1e6f;
        const auto& player = players[r];
        // A queued return can steer the sprint only after the lunge.
        const auto& dash=player.dash;
        const bool lunging=!r && dash.chase==Chase::Running && dash.active();
        const float delay=r ? std::max(0.f,reaction-clock) :
                          lunging ? (dash.duration()-dash.frame)*tick : 0.f;
        for (const auto& w : options) {
            const float left = w.time-clock;
            if (left < .106f) continue;
            const auto delta = w.base-(lunging?dash.end:player.pos);
            float travel = glm::length(delta)/speed(r,sprint,delta,player.energy,hud.stanceBlend);
            const float late = std::max(0.f,travel+.055f+delay-left);
            float cost = late*8.f + travel*.39f + w.time*.29f;
            if (w.motion==Motion::Low) cost+=.19f;
            if (w.motion==Motion::Forehand) cost+=left<.34f ? .35f : -.055f;
            if (w.motion==Motion::Overhead && pending==Shot::Smash) cost-=.17f;
            if (w.motion==Motion::Backhand && (w.center.x-player.pos.x)*side(r)>.15f) cost+=.18f;
            if (cost<value) { best=w; value=cost; }
        }
        return best;
    }
    static constexpr float dashCost=.08f;

    // Keep the run on the landing line. At the landing itself a low drop
    // can pass behind the racket. Project the future cork onto the line in
    // reach-zone coordinates and leave space for the selected stroke.
    void aimChase(Athlete& p) const {
        auto& d=p.dash;
        d.chaseGuard=hud.activeGuard();
        d.chaseTarget=hud.landing;
        const auto line=hud.landing-p.pos;
        float best=1.f;
        for (Guard g:{Guard::Left,Guard::Right,Guard::Up}) {
            if (d.chaseGuard!=Guard::Neutral && d.chaseGuard!=g) continue;
            const auto zone=reachZone(g);
            const auto axis=line/zone.radii;
            const float length2=glm::dot(axis,axis);
            if (length2<.000001f) break;
            for (int n=int(hud.trajectory.size())-1;n>=hud.pathNext;--n) {
                const auto ball=hud.trajectory[n];
                if (ball.z<=0) break;
                const auto q=(ball-p.pos-zone.center)/zone.radii;
                const float t=std::clamp(glm::dot(q,axis)/length2,0.f,1.f);
                const auto error=q-axis*t;
                const float score=glm::dot(error,error);
                if (score<best) {
                    best=score;
                    d.chaseTarget=p.pos+line*t;
                }
            }
        }
        d.chaseTarget.x=std::clamp(d.chaseTarget.x,-3.75f,3.75f);
        d.chaseTarget.z=std::clamp(d.chaseTarget.z,.40f,7.86f);
        // A guard change after the plant has been committed must not
        // send the runner back along the lunge.
        if (d.active() && (d.frame>Dash::holdFrames || d.chaseGuard==Guard::Neutral) &&
            glm::dot(d.chaseTarget-d.end,d.end-d.start)<0) d.chaseTarget=d.end;
    }

    // Run this on both the live sweep and the timing preview. A held W
    // must not move the receiver again after the first playable crossing.
    static void plantChase(Athlete& p,Guard guard,glm::vec3 a,glm::vec3 b,float z0,float z1,
                           glm::vec3 previous,glm::vec3 current) {
        auto& d=p.dash;
        if (d.chase!=Chase::Running) return;
        for (Guard g:{Guard::Left,Guard::Right,Guard::Up}) {
            if (guard!=Guard::Neutral && guard!=g) continue;
            float enter,leave;
            if (!crossing(reachZone(g),a-zoneShift(g,previous),b-zoneShift(g,current),
                          z0,z1,enter,leave)) continue;
            d.chase=Chase::Planted;
            if (d.active()) d.end=p.pos;
            d.frame=d.duration();
            p.velocity={};
            return;
        }
    }

    // Only use an incoming forecast in the requested half-plane. Freeze
    // the destination for this step so the feet and contact sweep agree.
    bool launchDash(Athlete& p,bool high,bool held,bool awaiting,bool redirect) const {
        const float stride=high?1.55f:1.65f;
        const float sign=high?1.f:-1.f;
        auto end=p.pos+glm::vec3(0,0,sign*stride);
        bool chain=high && held;
        const bool guided=hud.phase!=Phase::Practice && hud.receiver==0 && hud.showLanding &&
            !hud.pathNet && sign*(hud.landing.z-p.pos.z)>0;
        if (guided) {
            const glm::vec3 delta{hud.landing.x-p.pos.x,0,hud.landing.z-p.pos.z};
            const float distance=glm::length(delta);
            end=p.pos+delta*(stride/std::max(stride,distance));
            // Never turn a shortened final step into a straight retreat
            // just because the target is now level with our feet.
            if (distance<=stride+.01f) chain=false;
        }
        end.x=std::clamp(end.x,-3.75f,3.75f);
        end.z=std::clamp(end.z,.40f,7.86f);
        if (glm::distance(end,p.pos)<.01f) return false;
        if (!redirect) p.energy=std::max(0.f,p.energy-dashCost);
        p.dash={high,0,p.pos,end,awaiting,chain && end.z<7.86f && p.energy+.000001f>=dashCost};
        if (guided && !high && held) {
            p.dash.chase=Chase::Running;
            aimChase(p);
        }
        return true;
    }

    // Also used by the timing cue and the late-contact probe. Release
    // only cancels the next step, never the footfall already in flight.
    bool continueRetreat(Athlete& p) const {
        if (!p.dash.chain || p.dash.active()) return false;
        p.dash.chain=false;
        return p.energy+.000001f>=dashCost && launchDash(p,true,true,false,false);
    }

    void updateDash(const Controls& input) {
        auto& p=players[0];
        if (hud.focused || hud.jump.locksMovement() ||
            (hud.phase!=Phase::Rally && hud.phase!=Phase::Practice && hud.phase!=Phase::Feeding)) return;
        bool changed=false;
        if (p.dash.chase!=Chase::Off && (!input.dashHeld || hud.highStance || input.direction.y<-.16f ||
            hud.receiver || !hud.showLanding || hud.pathNet || hud.phase==Phase::Practice)) {
            p.dash.chase=Chase::Off;
            changed=true;
        }
        if (p.dash.chase==Chase::Running && p.dash.chaseGuard!=hud.activeGuard() &&
            !(timedSwing && hud.windingUp())) {
            aimChase(p);
            changed=true;
        }
        if (p.dash.chain && (!input.dashHeld || !hud.highStance || input.direction.y>.16f ||
                             p.energy+.000001f<dashCost)) {
            p.dash.chain=false;
            changed=true;
        }
        if (input.dash && p.dash.chase==Chase::Off) {
            const float axis=input.dashAxis.value_or(input.direction.y);
            const bool directional=std::abs(axis)>.16f;
            const bool high=directional ? axis<0 : hud.highStance;
            // Shift may arrive up to 50 ms before W/S. Changing the
            // initial direction within that window costs only one step.
            const bool redirect=p.dash.active();
            if (!redirect || (p.dash.awaitingDirection && directional && p.dash.frame<=6)) {
                p.dash.awaitingDirection=false;
                hud.highStance=high;
                if (!redirect || p.dash.high!=high)
                    changed|=launchDash(p,high,input.dashHeld,!directional,redirect);
            }
        } else if (p.dash.chain && !p.dash.active()) {
            continueRetreat(p);
            changed=true;
        }
        if (!changed) return;
        // Invalidate the old run-up even if Shift and click share a tick.
        // Refit an accepted cue without restarting its swing.
        if (timedSwing && hud.windingUp() && nextStep<plannedSteps) {
            updateBeats(input,hud.swingGuard);
            fitSwing(hud.beats[int(hud.swingGuard)]);
            if (!timedSwing) reaching=false;
        } else updateBeats(input);
    }

    void walk(Athlete& p,int i,glm::vec3 target,bool sprint,float seconds,float assistSpeed,float stance) const {
        if (p.dash.active()) {
            const auto next=p.dash.advance(p.pos);
            p.velocity=(next-p.pos)/tick;
            p.pos=next;
            return;
        }
        if (!i && p.dash.chase!=Chase::Off && !pending) {
            target=p.dash.chase==Chase::Planted ? p.pos : p.dash.chaseTarget;
            sprint=true;
            seconds=-1;
            assistSpeed=1;
        }
        // The live player and the copy used by the timing cue must agree.
        // Stop residual momentum as well as manual and assisted movement.
        if (!i && (hud.focused || hud.jump.locksMovement())) target=p.pos;
        target.x = std::clamp(target.x,-3.75f,3.75f);
        target.z = side(i)*std::clamp(target.z*side(i),.40f,7.86f);
        glm::vec3 delta = target-p.pos;
        const float dist = glm::length(delta);
        sprint = sprint && p.energy>.06f && dist>.15f;
        const float limit = speed(i,sprint,delta,p.energy,stance)*assistSpeed;
        float pace = std::min(limit,std::sqrt(55.f*dist));
        if (seconds>=0 && seconds<.21f) pace = std::min(limit,dist/std::max(tick,seconds-tick));
        const auto desired = delta*(pace/std::max(.00001f,dist));
        const auto diff = desired-p.velocity;
        p.velocity += diff * std::min(1.f,43.f*tick/std::max(.0001f,glm::length(diff)));
        if (glm::length(p.velocity)*tick>=dist || dist<.004f) {
            p.velocity = {};
            p.pos = target;
        } else p.pos += p.velocity*tick;
        p.pos.x = std::clamp(p.pos.x,-3.75f,3.75f);
        p.pos.z = side(i)*std::clamp(side(i)*p.pos.z,.40f,7.86f);
        const float v = glm::length(p.velocity);
        const float recovery=p.striking() ? 0.f : .105f;
        p.energy = std::clamp(p.energy+tick*(sprint ? -.25f : (v>2 ? -.023f : recovery)),0.f,1.f);
    }
    void move(int i, glm::vec3 target, bool sprint, float seconds=-1, float assistSpeed=1.f) {
        auto& p = players[i];
        walk(p,i,target,sprint,seconds,assistSpeed,hud.stanceBlend);
        animateFootwork(i);
    }
    void animateFootwork(int i) {
        auto& p=players[i];
        const float v=glm::length(p.velocity);
        if (!p.striking()) {
            const auto motion = v>.42f && !p.dash.active() ? Motion::Move : idle(i);
            if (motion!=p.motion) change(i,motion);
            if (motion==Motion::Move) p.rate = std::clamp(.60f+v*.17f,.68f,1.68f);
        }
    }

    const Window& readyTarget(float now,Guard guard) const {
        if (guard==Guard::Neutral) return window;
        const auto heavy=directMotion(guard,true,hud.highStance);
        const auto& w=swingOptions[int(heavy)];
        if (w.time-now-clip(0,heavy).hit>=-.015f) return w;
        return swingOptions[int(directMotion(guard,false,hud.highStance))];
    }

    // Advance the same footwork for prediction and live mouse play. A cue
    // belongs to the current approach, even if two zones cover the flight.
    void followTarget(Athlete& p,const Controls& input,const Window& w,float now,
                      float stance,bool striking) const {
        const float left=w.time-now;
        if (glm::length(input.direction)>.16f)
            walk(p,0,p.pos+glm::vec3(input.direction.x,0,-input.direction.y)*2.f,false,-1,1,stance);
        else if (hud.assisted && left>0 && (striking || now>.19f))
            walk(p,0,w.base,false,left,.78f,stance);
        else walk(p,0,p.pos,false,-1,1,stance);
        if (hud.focused) return;
        const float yaw=!striking && left>0 && p.dash.chase==Chase::Off?w.turn:0.f;
        p.turn+=std::clamp(yaw-p.turn,-tick*6.f,tick*6.f);
    }

    // The preview and the actual strike clip against the same side of the net.
    static bool crossing(const ReachZone& zone,glm::vec3 a,glm::vec3 b,float z0,float z1,
                         float& enter,float& leave) {
        if (z1<=0) return false;
        enter=z0<=0?std::min(1.f,(.0001f-z0)/(z1-z0)):0.f;
        leave=1;
        return zone.intersect(a,b,enter,leave);
    }

    void updateBeats(const Controls& input,Guard locked=Guard::Neutral) {
        hud.beats={};
        const bool refit=locked!=Guard::Neutral;
        if (hud.phase!=Phase::Rally || hud.receiver!=0 || (players[0].striking() && !refit) || hud.queued ||
            hud.pathNet || hud.pathNext<=0 || hud.pathNext>=int(hud.trajectory.size())) return;
        const auto& path=hud.trajectory;
        if (glm::distance(path[hud.pathNext-1],shuttle.pos)>.001f) return;

        // A new click can commit up to 25 steps. Changing ball speed
        // after the click can stretch those same steps in athlete time.
        const auto guard=refit?locked:hud.readyGuard();
        approachDirection=input.direction;
        approachAssist=hud.assisted;
        approachHigh=hud.highStance;
        auto player=players[0];
        auto reach=focusReachState;
        auto jump=hud.jump;
        auto a=rotate(shuttle.pos-player.pos,-player.turn);
        const int lead=beatLead+beatTolerance;
        const int limit=refit ? int(std::ceil(lead/(hud.focusSpeed*std::min(hud.shuttleRate,1.f))))+beatTravel : lead+beatTravel;
        const int count=std::min(int(path.size())-hud.pathNext,limit);
        approach.resize(refit?count:std::min(lead,count));
        for (int n=0;n<count;++n) {
            const float now=clock+(n+1)*tick;
            const auto& w=readyTarget(now,guard);
            const int stance=std::clamp(stanceTick+(n+1)*(hud.highStance?1:-1),0,switchTicks);
            // Live beginFrame pays for each new retreat. Only record the
            // subsequent walking cost in the cached approach.
            continueRetreat(player);
            const float energy=player.energy;
            followTarget(player,input,w,now,float(stance)/switchTicks,false);
            if (n<int(approach.size()))
                approach[n]={player.pos,player.velocity,player.turn,std::max(0.f,energy-player.energy)};
            const auto from=path[hud.pathNext+n-1], to=path[hud.pathNext+n];
            const auto b=rotate(to-player.pos,-player.turn);
            const auto previous=jump.offset(reach.offset);
            reach.advance(hud.focused,guard);
            jump.advance();
            const auto current=jump.offset(reach.offset);
            plantChase(player,guard,a,b,from.z,to.z,previous,current);
            for (Guard dir:{Guard::Up,Guard::Left,Guard::Right}) {
                if (refit && dir!=locked) continue;
                float enter,leave;
                if (!crossing(reachZone(dir),a-zoneShift(dir,previous),b-zoneShift(dir,current),
                              from.z,to.z,enter,leave)) continue;
                const float u=to.y>from.y?leave:enter;
                const auto point=glm::mix(from,to,u);
                auto& beat=hud.beats[int(dir)];
                if (!beat.active || point.y>beat.point.y) {
                    beat.active=true;
                    beat.seconds=(n+u)*tick;
                    beat.point=point;
                    beat.local=glm::mix(a,b,u);
                }
            }
            a=b;
        }
        for (auto& beat:hud.beats) {
            if (!beat.active) continue;
            if (refit) { beat.ready=true; continue; }
            const float until=beat.seconds/tick-beatLead;
            if (until < -beatTolerance) { beat={}; continue; }
            beat.ready=until<=beatTolerance;
            beat.progress=beat.ready?1.f:std::clamp(1.f-(until-beatTolerance)/beatTravel,0.f,1.f);
        }
    }

    void approachSwing(const Controls& input) {
        auto& p=players[0];
        const auto light=directMotion(hud.readyGuard(),false,hud.highStance);
        const auto heavy=directMotion(hud.readyGuard(),true,hud.highStance);
        const auto prompt=[&](Motion m) {
            const auto& w=swingOptions[int(m)];
            const float lead=w.time-clock-clip(0,m).hit;
            return lead>=-.015f ? std::max(0.f,lead) : -1.f;
        };
        hud.pressLight=hud.swinging ? -1.f : prompt(light);
        hud.pressHeavy=hud.swinging ? -1.f : prompt(heavy);
        // Prefer the first available contact until the user commits. A
        // click locks both the animation and its intercept through contact.
        const auto& w=hud.swinging?swingOptions[int(p.motion)]:readyTarget(clock,hud.readyGuard());
        const float left=w.time-clock;
        hud.showIntercept=left>0 && hud.recoveryLeft==0;
        hud.intercept=w.base;
        hud.timeToHit=std::max(0.f,left);
        // Do not divert a timed light stroke to a lower intercept when the
        // click changes the clip or charges stamina. New movement wins.
        if (timedSwing && nextStep<plannedSteps) {
            if (hud.focused || (input.direction==approachDirection &&
                hud.assisted==approachAssist && hud.highStance==approachHigh)) {
                hud.intercept=approach[plannedSteps-1].pos;
                hud.timeToHit=(plannedSteps-nextStep)*tick;
                const auto& step=approach[nextStep++];
                if (p.dash.active()) p.dash.advance(p.pos);
                p.pos=step.pos;
                p.velocity=step.velocity;
                p.turn=step.turn;
                p.energy=std::max(0.f,p.energy-step.cost);
                return;
            }
            plannedSteps=0;
        }
        followTarget(p,input,w,clock,hud.stanceBlend,hud.swinging);
        animateFootwork(0);
    }

    void planReturn(int r, const Controls& input) {
        auto& p = players[r];
        if (!r && !missed) select(input);
        if (!r) {
            hud.pressLight=hud.pressHeavy=-1;
            if (hud.swinging || (!pending && (hud.readyGuard()!=Guard::Neutral || p.dash.chase!=Chase::Off))) {
                approachSwing(input);
                return;
            }
        }
        // A queued keyboard stroke uses the authored contact point. Its
        // final steps must reach that base, even inside a mouse hit zone.
        const bool chasing=!r && pending && p.dash.chase!=Chase::Off;
        const bool sprint = r ? p.energy>.25f && clock>reaction : chasing;
        if (!committed && !missed) {
            window = choose(r,sprint);
            if (r && clock>=reaction && !leaveOut && !pending) {
                const float pick = random();
                if (window.motion==Motion::Overhead && pick<.43f) pending=Shot::Smash;
                else if (pick<.25f) pending=Shot::Drop;
                else if (pick<.65f) pending=Shot::Clear;
                else pending=Shot::Drive;
                selectedAt = clock;
            }
        }
        const bool hasWindow = window.time>0 && !leaveOut && !missed;
        const float left = window.time-clock;
        const float dist = glm::distance(p.pos,window.base);
        if (!r) {
            hud.showIntercept = hasWindow;
            hud.intercept = window.base;
            hud.timeToHit = std::max(0.f,left);
        }
        if (pending && hasWindow && !committed) {
            const float windup = clip(r,window.motion).hit;
            if (left<=windup+.0001f) {
                if (!commitSelection(r,window.motion,windup/std::max(left,tick))) {
                    move(0,p.pos,false);
                    return;
                }
            }
        }
        const bool manual = !r && !pending && glm::length(input.direction)>.16f;
        if (manual) move(r,p.pos+glm::vec3(input.direction.x,0,-input.direction.y)*2.f,sprint);
        else if (hasWindow && (r ? clock>=reaction :
                 chasing || (hud.assisted && (pending || clock>.19f)) || (pending && dist<1.18f)))
            move(r,window.base,sprint,left, r || chasing || !hud.assisted ? 1.f : .78f);
        else move(r,p.pos,false);
        float yaw = hasWindow ? window.turn : 0.f;
        if (r || !hud.focused) p.turn += std::clamp(yaw-p.turn,-tick*6.f,tick*6.f);
    }

    static float nearestOnSweep(glm::vec3 a,glm::vec3 b,glm::vec3 center,float enter,float leave) {
        const auto delta=b-a;
        return std::clamp(glm::dot(center-a,delta)/std::max(1e-10f,glm::dot(delta,delta)),enter,leave);
    }

    // Once the cork enters the selected zone, look ahead only through the
    // remaining wind-up. Shorten it for late input without holding the ball.
    void alignSwing(const Clip& action) {
        auto& p=players[0];
        reaching=true;
        reachStart=std::min(p.elapsed,action.hit-tick);
        const float remaining=std::max(0.f,action.hit-p.elapsed);
        Flight probe=shuttle;
        auto sample=p;
        const bool dashing=p.dash.active() || p.dash.chain;
        auto reach=focusReachState;
        auto jump=hud.jump;
        auto rate=focusRate;
        float best=1e6f, delay=0;
        correction={};
        glm::vec3 previous{};
        for (float t=0;t<=remaining+.00001f;t+=tick) {
            const auto base=dashing ? sample.pos : p.pos+p.velocity*t;
            const auto local=rotate(probe.pos-base,-p.turn);
            if (!reachZone(hud.swingGuard,jump.offset(reach.offset)).contains(local)) break;
            const auto error=local-action.center;
            const float score=glm::dot(error,error)+12.f*(remaining-t)*(remaining-t);
            if (score<best) {
                best=score;
                // The real crossing may be at the beginning of the last
                // interval. Aim the arm there too, without changing the
                // time selected above or advancing the live shuttle.
                correction=t==0 ? error :
                    glm::mix(previous,local,nearestOnSweep(previous,local,action.center,0,1))-action.center;
                delay=t;
            }
            previous=local;
            reach.advance(hud.focused,hud.swingGuard);
            if (dashing) {
                continueRetreat(sample);
                if (sample.dash.active()) sample.pos=sample.dash.advance(sample.pos);
            }
            jump.advance();
            if (step(probe,tick*flightRate(rate,probe.pos,jump.offset(reach.offset)))!=Impact::None) break;
        }
        p.rate=std::clamp(remaining/std::max(delay,tick),1.f,2.5f);
    }

    bool checkSwing(glm::vec3 previousBall,glm::vec3 previousBase,float previousTurn) {
        if (!hud.windingUp() || shuttle.pos.z<=0) return false;
        auto& p=players[0];
        const auto& action=clip(0,p.motion);
        const auto guard=hud.swingGuard;
        const auto a=rotate(previousBall-previousBase,-previousTurn);
        const auto b=rotate(shuttle.pos-p.pos,-p.turn);
        float enter,leave;
        const auto from=a-zoneShift(guard,previousJump.offset(previousReach));
        const auto to=b-zoneShift(guard,hud.zoneOffset());
        if (!crossing(reachZone(guard),from,to,previousBall.z,shuttle.pos.z,enter,leave)) {
            closest=std::min(closest,glm::distance(b,action.center));
            return false;
        }
        float u;
        if (timedSwing) {
            // An earlier, lower intersection may precede the chosen maximum.
            if (nextStep<plannedSteps) return false;
            // A descending shot peaks at entry. For a rising shot wait
            // for the apex or the last reachable point before it leaves.
            const bool rising=shuttle.pos.y>previousBall.y;
            if (rising && leave>=1.f && p.elapsed+.00001f<action.hit) return false;
            u=rising?leave:enter;
        } else {
            if (!reaching) alignSwing(action);
            // Never lose a valid contact to a slow authored wind-up.
            if (p.elapsed+.00001f<action.hit && leave>=1.f) return false;
            u=nearestOnSweep(a,b,action.center,enter,leave);
        }
        const auto cork=glm::mix(previousBall,shuttle.pos,u);
        p.elapsed=std::max(p.elapsed,action.hit);
        const int frame=std::clamp(int(std::lround((p.elapsed-action.hit)/tick))+int(action.sweep.size()/2),
                                   0,int(action.sweep.size())-1);
        correction=glm::mix(a,b,u)-action.sweep[frame];
        closest=glm::length(correction); // Diagnostic only, before arm IK.
        recordSwing();
        const Shot shot=swingShot;
        // Project only for aiming. The swept contact remains the origin
        // of both the new flight and the racket/footwork presentation.
        const auto base=glm::mix(previousBase,p.pos,u);
        const float turn=glm::mix(previousTurn,p.turn,u);
        const auto local=rotate(cork-base,-turn);
        const auto reach=glm::mix(previousReach,hud.focusOffset,u);
        auto jump=previousJump;
        jump.advance(u);
        const auto zone=reachZone(guard,jump.offset(reach));
        const auto normal=rotate(zone.frontNormal(local),turn);
        const auto incoming=shuttle.vel;
        shuttle=shot==Shot::Precision ? Flight{cork,precisionLaunch}
                                      : launch(cork,mouseReturnTarget(cork,normal,shot),shot);
        contact=ContactSample{swingId,simulationStep,u,p.elapsed,turn,base,cork,incoming,shuttle.vel,
                              p.motion,reach,jump,hud.flightScale};
        if (shot==Shot::SpinNet) spin={incoming,shuttle.vel,guard==Guard::Left?-1.f:1.f,0};
        if (hud.gm) {
            hud.rawNormal=rotate(zone.outwardNormal(local,to-from),turn);
            hud.returnDirection=glm::normalize(shuttle.vel);
        }
        hud.peakHit=timedSwing;
        hud.contactHeight=cork.y;
        feedback(timedSwing || closest<.12f ? Feedback::Perfect : Feedback::Good);
        clearSelection();
        beginFlight(0,shot);
        return true;
    }

    void recover(const Controls& input) {
        const int receiver = hud.receiver;
        auto& other = players[1-receiver];
        // Auto-return uses court time, independent of the arm's slower
        // follow-through. Count any late contact time only once.
        const float recovered=receiver ? hud.recoveryTotal-hud.recoveryLeft : 0.f;
        const float played=other.elapsed+(1-swingTempo)*recovered;
        const bool recovering = other.striking() && played<clip(1-receiver,other.motion).hit+.15f;
        if (!recovering || (receiver && (other.dash.active() || glm::length(input.direction)>.16f))) {
            if (!receiver) {
                if (!hud.gm) move(1,{0,0,-3.57f},false);
            } else if (glm::length(input.direction)>.16f)
                move(0,other.pos+glm::vec3(input.direction.x,0,-input.direction.y)*2.f,false);
            else {
                const auto home = hud.gm ? feedBase : glm::vec3(0,0,3.57f);
                move(0,hud.assisted ? home : other.pos,false);
            }
            other.turn *= .943f;
        }
    }

    void rally(const Controls& input) {
        const int receiver = hud.receiver;
        const auto previousBase=players[0].pos, previousBall=shuttle.pos;
        const float previousTurn=players[0].turn;
        if (!hud.online) recover(input);
        // In practice a return flies to its actual landing without a counter.
        if (!hud.gm || !receiver) planReturn(receiver,input);
        hud.flightScale=flightRate(focusRate,shuttle.pos,hud.zoneOffset());
        const float dt=tick*hud.flightScale;
        const auto impact = step(shuttle,dt);
        if (lastShot==Shot::SpinNet) spin.elapsed+=dt;
        if (hud.pathNext<int(hud.trajectory.size())) ++hud.pathNext;
        auto& player=players[0];
        if (!receiver && !pending && player.dash.chase==Chase::Running) {
            plantChase(player,hud.activeGuard(),rotate(previousBall-previousBase,-previousTurn),
                       rotate(shuttle.pos-player.pos,-player.turn),previousBall.z,shuttle.pos.z,
                       previousJump.offset(previousReach),hud.zoneOffset());
            if (player.dash.chase==Chase::Planted) animateFootwork(0);
        }
        if (!receiver && hud.swinging && checkSwing(previousBall,previousBase,previousTurn)) return;
        if (impact!=Impact::None) {
            exitFocus();
            clearPath();
            auto result = impact==Impact::Net ? Verdict::Net : judge(shuttle.pos,receiver,serving,serviceSide);
            if (hud.gm) {
                hud.verdict = result;
                hud.phase = Phase::Practice;
                hud.tailCount = 0;
                clearSelection();
                clock = 0;
                return;
            }
            settle(result==Verdict::In ? 1-receiver : receiver,result);
            return;
        }
        if (committed && clock+.0001f>=window.time) {
            const auto& p = players[receiver];
            const auto face = p.pos + offset(receiver,clip(receiver,window.motion).center,p.turn);
            const float separation = glm::distance(face,shuttle.pos);
            if (hud.gm) {
                hud.attempt = motionNames[int(window.motion)];
                hud.contactError = separation;
            }
            if (separation <= contactRadius) {
                strike(receiver);
            } else {
                if (hud.gm) clearSelection();
                missed = true;
                committed = false;
                if (!receiver) feedback(Feedback::Miss);
            }
        }
    }
    void feedback(Feedback value) {
        hud.feedback = value;
        hud.feedbackLife = 1.f;
    }
    void strike(int i) {
        Shot shot = *pending;
        const bool serve = shot==Shot::ShortServe || shot==Shot::LongServe;
        auto& p = players[i];
        const auto face = p.pos + offset(i,clip(i,window.motion).center,p.turn);
        const float reach = glm::distance(face,window.center);
        const bool lowSmash = shot==Shot::Smash && window.center.y<1.83f;
        if (lowSmash) shot=Shot::Drive;
        const float lead = window.time-selectedAt;
        const float timing = std::clamp(1.f-std::abs(.335f-lead)*1.55f,.40f,1.f);
        float quality = serve ? 1.f : (i ? .64f+.31f*random() : timing);
        quality = std::clamp(quality - reach*1.8f - .24f*(1.f-p.energy),0.f,1.f);
        if (!i && !serve)
            feedback(lowSmash ? Feedback::Low : quality>.81f ? Feedback::Perfect :
                     quality>.46f ? Feedback::Good : Feedback::Stretched);
        glm::vec3 target = hud.aim;
        if (i && !serve) {
            const float away = players[0].pos.x>.0f ? -1.f : 1.f;
            target.x = (random()<.68f ? away : -away)*(.94f+random()*1.38f);
            target.z = shot==Shot::Drop ? 1.25f : shot==Shot::Clear ? 5.95f :
                       shot==Shot::Smash ? 3.28f : 4.44f;
        }
        if (!serve) {
            const float spread = .07f+1.18f*(1-quality);
            target.x += (2*random()-1)*spread;
            target.z += (2*random()-1)*spread;
            if (i) p.energy=std::max(0.f,p.energy-shotCost(shot));
        }
        shuttle = hud.serveLocked ? Flight{window.center,precisionLaunch} : launch(window.center,target,shot);
        if (!serve && quality<.36f && (shot==Shot::Drive || shot==Shot::Drop))
            shuttle.vel.y -= (.36f-quality)*3.8f;
        clearSelection();
        beginFlight(i,shot);
    }
    void beginFlight(int i, Shot shot) {
        if (!i) {
            startRecovery();
            exitFocus();
        } else {
            focusRate={};
            hud.flightScale=hud.shuttleRate;
        }
        ++contacts;
        ++hud.rally;
        hud.tailCount = 0;
        hud.receiver = 1-i;
        hud.phase = Phase::Rally;
        lastHitter = i;
        lastShot = shot;
        serving = shot==Shot::ShortServe || shot==Shot::LongServe;
        players[i].velocity = {};
        clock = 0;
        if (!hud.gm && !hud.online) reaction = .15f+random()*.17f;
        if (!hud.online || !hud.receiver) predict();
        else clearPath(); // Duel copies the receiver's forecast, including Q slow motion.
    }
    void settle(int winner,Verdict why) {
        hud.verdict = why;
        hud.winner = winner;
        ++hud.score[winner];
        ++points;
        hud.server = winner;
        hud.phase = won(hud.score[winner],hud.score[1-winner],hud.pointsToWin) ? Phase::Finished : Phase::Point;
        for (int i=0;i<2;++i) {
            players[i].velocity = {};
            players[i].dash={};
            if (players[i].motion==Motion::Move) change(i,idle(i));
        }
        clearSelection();
        clock = 0;
        hud.tailCount = 0;
    }
};

} // namespace badminton
