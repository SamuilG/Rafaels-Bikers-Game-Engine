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
                    HighLeftNet, HighLeftLift, HighRightNet, HighRightLift, HighUpDrive, HighUpClear };
inline constexpr std::array motionNames{"Ready","Forehand","Drive","Low","Backhand","Overhead","Serve","Move",
    "ReadyLow","ReadyHigh","SwitchStance",
    "LowLeftNet","LowLeftLift","LowRightNet","LowRightLift","LowUpDrive","LowUpClear",
    "HighLeftNet","HighLeftLift","HighRightNet","HighRightLift","HighUpDrive","HighUpClear"};
inline bool isDirect(Motion m) { return m>=Motion::LowLeftNet && m<=Motion::HighUpClear; }
inline bool isStroke(Motion m) { return (m>=Motion::Forehand && m<=Motion::Serve) || isDirect(m); }

struct Swing { Guard guard; bool heavy; };
inline Motion directMotion(Guard guard, bool heavy, bool high) {
    if (guard==Guard::Left)
        return high ? (heavy?Motion::HighLeftLift:Motion::HighLeftNet) : (heavy?Motion::LowLeftLift:Motion::LowLeftNet);
    if (guard==Guard::Right)
        return high ? (heavy?Motion::HighRightLift:Motion::HighRightNet) : (heavy?Motion::LowRightLift:Motion::LowRightNet);
    return high ? (heavy?Motion::HighUpClear:Motion::HighUpDrive) : (heavy?Motion::LowUpClear:Motion::LowUpDrive);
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
    glm::vec2 direction{}; // right, deep
    std::optional<Shot> stroke;
    bool sprint = false;
    bool toggleStance = false;
    int feed = -1;
    bool resetFeed = false, toggleRepeat = false;
    std::optional<Swing> swing;
};
struct Athlete {
    glm::vec3 pos{}, velocity{};
    float turn = 0, energy = 1;
    Motion motion = Motion::Ready;
    float elapsed = 0, rate = 1;
    bool striking() const { return isStroke(motion); }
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

inline ReachZone reachZone(Guard g) {
    if (g==Guard::Left)  return {{-.70f,1.00f,-.72f},{.74f,.81f,.85f}};
    if (g==Guard::Right) return {{ .70f,1.00f,-.72f},{.74f,.81f,.85f}};
    return {{.10f,2.00f,-.60f},{.94f,.68f,.90f}};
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
    unsigned contacts = 0, points = 0;

    // Model-space correction for the currently playing arm animation.
    // A return holds the contact position briefly instead of following
    // the outgoing shuttle back across the court.
    glm::vec3 racketCorrection() const {
        const auto& p=players[0];
        if (!hud.swinging || !reaching) return {};
        const float hit=clip(0,p.motion).hit;
        const float in=glm::smoothstep(reachStart,std::max(reachStart+tick,hit),p.elapsed);
        const float out=1.f-glm::smoothstep(hit,hit+.14f,p.elapsed);
        return correction*(in*out);
    }

    void restart() {
        const bool assist = hud.assisted;
        const bool path=hud.showTrajectory, zones=hud.showZones, shoulder=hud.shoulderView;
        *this = Match(rig,hud.gm);
        hud.assisted = assist;
        hud.showTrajectory=path;
        hud.showZones=zones;
        hud.shoulderView=shoulder;
    }

    void resetPractice() {
        feedBase = {0,0,3.57f};
        prepareFeed(-1);
        hud.paused = hud.repeat = false;
        players[1].pos = {0,0,-3.85f};
        shuttle = {players[1].pos+offset(1,clip(1,Motion::Serve).center,0),{}};
        hud.shuttle = shuttle.pos;
        hud.stamina = 1;
    }

    void stepFrame(const Controls& input) {
        if (hud.paused || hud.phase == Phase::Finished) return;
        clock += tick;
        if (input.toggleStance) hud.highStance = !hud.highStance;
        // Keep a single reversible clock even if a swing or footwork takes
        // animation priority. No second key press can restart the transfer.
        stanceTick = std::clamp(stanceTick + (hud.highStance ? 1 : -1),0,switchTicks);
        hud.stanceBlend = float(stanceTick)/switchTicks;
        auto& human = players[0];
        if (!human.striking() && human.motion!=Motion::Move && human.motion!=idle(0))
            change(0,idle(0));
        hud.feedbackLife = std::max(0.f, hud.feedbackLife-tick*1.5f);
        for (int i=0; i<2; ++i) {
            auto& p = players[i];
            if (p.striking()) {
                p.elapsed += tick*p.rate;
                if (p.elapsed >= clip(i,p.motion).duration-.016f) change(i,idle(i));
            }
        }
        if (!hud.gm && input.swing) startSwing(*input.swing);
        if (hud.gm) {
            practice(input);
        } else if (hud.phase == Phase::Point) {
            if (clock >= 1.55f) ready();
        } else if (hud.phase == Phase::Serve) {
            serve(input);
        } else {
            rally(input);
        }
        if (hud.swinging && !swingResolved) {
            const auto& action=clip(0,human.motion);
            if (human.elapsed+.00001f>=action.hit+int(action.sweep.size()/2)*tick) {
                swingResolved=true;
                feedback(Feedback::Miss);
                recordSwing();
            }
        }
        hud.shuttle = shuttle.pos;
        hud.stamina = players[0].energy;
        hud.player=human.pos;
        hud.playerTurn=human.turn;
        hud.inRange=Guard::Neutral;
        if (hud.phase==Phase::Rally && hud.receiver==0 && shuttle.pos.z>0) {
            const auto guard=hud.swinging?hud.swingGuard:hud.guard;
            if (guard!=Guard::Neutral && reachZone(guard).contains(rotate(shuttle.pos-human.pos,-human.turn)))
                hud.inRange=guard;
        }
        updateBeats(input);
        if (hud.phase == Phase::Rally && ++trailStep % 2 == 0) {
            hud.tailCount = std::min(int(hud.tail.size()), hud.tailCount+1);
            for (int j=hud.tailCount-1; j>0; --j) hud.tail[j] = hud.tail[j-1];
            hud.tail[0] = shuttle.pos;
        }
    }

private:
    Profiles rig;
    float clock = 0, serviceSide = 1, reaction = 0, selectedAt = 0;
    bool serving = false, committed = false, missed = false, leaveOut = false;
    int trailStep = 0;
    int stanceTick = 0, switchTicks;
    std::uint32_t seed = 0x91ecc7u;
    std::optional<Shot> pending;
    Window window;
    std::vector<Window> options;
    std::array<Window,motionNames.size()> swingOptions{};
    bool swingResolved=false;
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
    std::array<Footstep,beatLead+beatTolerance> approach{};
    glm::vec2 approachDirection{};
    bool approachSprint=false, approachAssist=false, approachHigh=false;
    int plannedSteps=0, nextStep=0;
    bool timedSwing=false;
    glm::vec2 stick{};
    glm::vec3 feedBase{};

    const Clip& clip(int player, Motion motion) const { return rig[player][int(motion)]; }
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
        if (!player) hud.swinging=isDirect(motion);
        p.motion = motion;
        p.elapsed = 0;
        p.rate = rate;
    }
    void clearSelection() {
        pending.reset();
        committed = missed = leaveOut = false;
        hud.queued = hud.showAim = hud.showLanding = hud.showIntercept = false;
        hud.shot = "";
        hud.timeToHit = 0;
        hud.pressLight=hud.pressHeavy=-1;
        stick = {};
        window = {};
    }

    void startSwing(Swing input) {
        // A mouse press has its own clock. Never steal an opponent's wind-up
        // or turn an early practice swing into a queued return.
        if (hud.phase==Phase::Serve && hud.server==0 && committed) return;
        if ((hud.phase==Phase::Rally && hud.receiver==0) || hud.phase==Phase::Feeding) {
            pending.reset();
            committed=missed=hud.queued=hud.showAim=false;
            hud.shot="";
            stick={};
        }
        const Guard g=input.guard==Guard::Neutral ? Guard::Up : input.guard;
        hud.swingGuard=g;
        hud.swingHeavy=input.heavy;
        hud.swingLabel=g==Guard::Left ? (input.heavy?"左侧挑球":"左侧放网") :
                       g==Guard::Right ? (input.heavy?"右侧挑球":"右侧放网") :
                                         (input.heavy?"上方高远":"上方平抽");
        hud.feedback=Feedback::None;
        hud.peakHit=false;
        hud.contactHeight=0;
        hud.feedbackLife=0;
        hud.pressLight=hud.pressHeavy=-1;
        hud.attempt=nullptr;
        swingResolved=false;
        reaching=false;
        closest=1000;
        change(0,directMotion(g,input.heavy,hud.highStance));
        auto& p=players[0];
        const auto beat=hud.beats[int(g)];
        timedSwing=beat.ready;
        plannedSteps=nextStep=0;
        if (timedSwing) {
            const auto& action=clip(0,p.motion);
            plannedSteps=std::clamp(int(std::ceil(beat.seconds/tick)),1,int(approach.size()));
            p.rate=action.hit/(plannedSteps*tick);
            reachStart=0;
            reaching=true;
            correction=beat.local-action.center;
        }
        p.elapsed=tick*p.rate;
        p.energy=std::max(0.f,p.energy-(input.heavy?.12f:.04f));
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
        move(0,manual ? p.pos+glm::vec3(input.direction.x,0,-input.direction.y)*2.f : p.pos,
             manual && input.sprint);
        p.turn *= .943f;
        if (hud.phase==Phase::Practice) {
            if (manual) feedBase=p.pos;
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
        clearSelection();
        clearPath();
        hud.peakHit=false;
        hud.contactHeight=0;
        hud.swinging=false;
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
        const auto contact = players[s].pos + offset(s,clip(s,Motion::Serve).center,players[s].turn);
        window = {Motion::Serve,0,contact,players[s].pos,players[s].turn};
        shuttle = {contact+glm::vec3(0,.21f,0),glm::vec3(0)};
        hud.shuttle = shuttle.pos;
        hud.stamina = players[0].energy;
        reaction = 1.25f;
        if (!s) setAim(Shot::ShortServe);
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
        if (hud.swinging) return;
        const bool atServe = hud.phase==Phase::Serve;
        if (input.stroke && (!atServe || !committed)) {
            hud.swingLabel="";
            pending = atServe ? (*input.stroke==Shot::Clear ? Shot::LongServe : Shot::ShortServe) : *input.stroke;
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
            case Shot::Lift: hud.shot = "挑球"; break;
            }
        }
        if (pending || atServe) {
            if (glm::length(input.direction)>.17f) stick = input.direction;
            setAim(pending.value_or(Shot::ShortServe));
        }
    }

    void serve(const Controls& input) {
        const int s = hud.server;
        if (!s) select(input);
        else if (!committed && clock>=reaction) {
            pending = random()<.53f ? Shot::ShortServe : Shot::LongServe;
            hud.aim = {-serviceSide*(.46f+1.6f*random()),0,*pending==Shot::ShortServe?2.53f:6.11f};
        }
        if (!committed && pending) {
            committed = true;
            change(s,Motion::Serve);
            window.time = clock + clip(s,Motion::Serve).hit;
        }
        if (!committed) return;
        const float left = window.time-clock;
        const float u = std::clamp(left/clip(s,Motion::Serve).hit,0.f,1.f);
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
    void predict() {
        options.clear();
        swingOptions={};
        Flight probe = shuttle;
        const int r = hud.receiver;
        const float sign = side(r);
        clearPath();
        hud.trajectory.push_back(probe.pos);
        hud.pathNext=1;
        for (int n=1; n<=1200; ++n) {
            const auto before = probe.pos;
            const Impact event = step(probe,tick);
            hud.trajectory.push_back(probe.pos);
            if (event != Impact::None) {
                hud.pathNet=event==Impact::Net;
                break;
            }
            if ((hud.gm && r) || n>600) continue;
            if (probe.pos.z*sign < .14f || probe.pos.y >= before.y) continue;
            // Mouse strokes are straight ahead. Predict the body position
            // for each real racket height, without overriding the click time.
            if (!r) for (int i=int(Motion::LowLeftNet);i<=int(Motion::HighUpClear);++i) {
                const auto local=rig[0][i].center;
                if (local.y>before.y || local.y<=probe.pos.y) continue;
                const float frac=(before.y-local.y)/(before.y-probe.pos.y);
                const auto ball=glm::mix(before,probe.pos,frac);
                auto base=ball-local;
                base.y=0;
                if (std::abs(base.x)<=3.75f && base.z>=.4f && base.z<=7.86f)
                    swingOptions[i]={Motion(i),(n-1+frac)*tick,ball,base,0};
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
                        best = {motion,(n-1+frac)*tick,ball,base,turn};
                    }
                }
                if (best.time>0) options.push_back(best);
            }
        }
        hud.landing = hud.trajectory.back();
        hud.landing.y = 0;
        hud.showLanding = r==0 && !hud.pathNet;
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
        for (const auto& w : options) {
            const float left = w.time-clock;
            if (left < .106f) continue;
            const auto& player = players[r];
            const auto delta = w.base-player.pos;
            float travel = glm::length(delta)/speed(r,sprint,delta,player.energy,hud.stanceBlend);
            float delay = r ? std::max(0.f,reaction-clock) : 0.f;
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
    static void walk(Athlete& p,int i,glm::vec3 target,bool sprint,float seconds,float assistSpeed,float stance) {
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
        const float recovery=isDirect(p.motion) ? 0.f : .105f;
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
            const auto motion = v>.42f ? Motion::Move : idle(i);
            if (motion!=p.motion) change(i,motion);
            if (motion==Motion::Move) p.rate = std::clamp(.60f+v*.17f,.68f,1.68f);
        }
    }

    const Window& readyTarget(float now) const {
        if (hud.guard==Guard::Neutral) return window;
        const auto heavy=directMotion(hud.guard,true,hud.highStance);
        const auto& w=swingOptions[int(heavy)];
        if (w.time-now-clip(0,heavy).hit>=-.015f) return w;
        return swingOptions[int(directMotion(hud.guard,false,hud.highStance))];
    }

    // Advance the same footwork for prediction and live mouse play. A cue
    // belongs to the current approach, even if two zones cover the flight.
    void followTarget(Athlete& p,const Controls& input,const Window& w,float now,
                      float stance,bool striking) const {
        const float left=w.time-now;
        if (glm::length(input.direction)>.16f)
            walk(p,0,p.pos+glm::vec3(input.direction.x,0,-input.direction.y)*2.f,input.sprint,-1,1,stance);
        else if (hud.assisted && left>0 && (striking || now>.19f))
            walk(p,0,w.base,input.sprint,left,.78f,stance);
        else walk(p,0,p.pos,false,-1,1,stance);
        const float yaw=!striking && left>0?w.turn:0.f;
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

    void updateBeats(const Controls& input) {
        hud.beats={};
        if (hud.phase!=Phase::Rally || hud.receiver!=0 || hud.swinging || hud.queued ||
            hud.pathNet || hud.pathNext<=0 || hud.pathNext>=int(hud.trajectory.size())) return;
        const auto& path=hud.trajectory;
        if (glm::distance(path[hud.pathNext-1],shuttle.pos)>.001f) return;

        // Look ahead along the cached physical flight. Only the next 25
        // steps can be committed by a click on this frame.
        approachDirection=input.direction;
        approachSprint=input.sprint;
        approachAssist=hud.assisted;
        approachHigh=hud.highStance;
        auto player=players[0];
        auto a=rotate(shuttle.pos-player.pos,-player.turn);
        const int count=std::min(int(path.size())-hud.pathNext,beatTravel+beatLead+beatTolerance);
        for (int n=0;n<count;++n) {
            const float now=clock+(n+1)*tick;
            const auto& w=readyTarget(now);
            const int stance=std::clamp(stanceTick+(n+1)*(hud.highStance?1:-1),0,switchTicks);
            const float energy=player.energy;
            followTarget(player,input,w,now,float(stance)/switchTicks,false);
            if (n<int(approach.size()))
                approach[n]={player.pos,player.velocity,player.turn,std::max(0.f,energy-player.energy)};
            const auto from=path[hud.pathNext+n-1], to=path[hud.pathNext+n];
            const auto b=rotate(to-player.pos,-player.turn);
            for (Guard dir:{Guard::Up,Guard::Left,Guard::Right}) {
                float enter,leave;
                if (!crossing(reachZone(dir),a,b,from.z,to.z,enter,leave)) continue;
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
            const float until=beat.seconds/tick-beatLead;
            if (until < -beatTolerance) { beat={}; continue; }
            beat.ready=until<=beatTolerance;
            beat.progress=beat.ready?1.f:std::clamp(1.f-(until-beatTolerance)/beatTravel,0.f,1.f);
        }
    }

    void approachSwing(const Controls& input) {
        auto& p=players[0];
        const auto light=directMotion(hud.guard,false,hud.highStance);
        const auto heavy=directMotion(hud.guard,true,hud.highStance);
        const auto prompt=[&](Motion m) {
            const auto& w=swingOptions[int(m)];
            const float lead=w.time-clock-clip(0,m).hit;
            return lead>=-.015f ? std::max(0.f,lead) : -1.f;
        };
        hud.pressLight=hud.swinging ? -1.f : prompt(light);
        hud.pressHeavy=hud.swinging ? -1.f : prompt(heavy);
        // Prefer the first available contact until the user commits. A
        // click locks both the animation and its intercept through contact.
        const auto& w=hud.swinging?swingOptions[int(p.motion)]:readyTarget(clock);
        const float left=w.time-clock;
        hud.showIntercept=left>0 && !(hud.swinging && swingResolved);
        hud.intercept=w.base;
        hud.timeToHit=std::max(0.f,left);
        // Do not divert a timed light stroke to a lower intercept when the
        // click changes the clip or charges stamina. New movement wins.
        if (timedSwing && nextStep<plannedSteps) {
            if (input.direction==approachDirection && input.sprint==approachSprint &&
                hud.assisted==approachAssist && hud.highStance==approachHigh) {
                hud.intercept=approach[plannedSteps-1].pos;
                hud.timeToHit=(plannedSteps-nextStep)*tick;
                const auto& step=approach[nextStep++];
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
            if (hud.swinging || (!pending && hud.guard!=Guard::Neutral)) {
                approachSwing(input);
                return;
            }
        }
        bool sprint = r ? p.energy>.25f && clock>reaction : input.sprint;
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
                change(r,window.motion,windup/std::max(left,tick));
                committed = true;
            }
        }
        const bool manual = !r && !pending && glm::length(input.direction)>.16f;
        if (manual) move(r,p.pos+glm::vec3(input.direction.x,0,-input.direction.y)*2.f,sprint);
        else if (hasWindow && (r ? clock>=reaction :
                 (hud.assisted && (pending || clock>.19f)) || (pending && dist<1.18f)))
            move(r,window.base,sprint,left, r || !hud.assisted ? 1.f : .78f);
        else move(r,p.pos,false);
        float yaw = hasWindow ? window.turn : 0.f;
        p.turn += std::clamp(yaw-p.turn,-tick*6.f,tick*6.f);
    }

    // Once the cork enters the selected zone, look ahead only through the
    // remaining wind-up. Shorten it for late input without holding the ball.
    void alignSwing(const ReachZone& zone, const Clip& action) {
        auto& p=players[0];
        reaching=true;
        reachStart=std::min(p.elapsed,action.hit-tick);
        const float remaining=std::max(0.f,action.hit-p.elapsed);
        Flight probe=shuttle;
        float best=1e6f, delay=0;
        correction={};
        for (float t=0;t<=remaining+.00001f;t+=tick) {
            const auto local=rotate(probe.pos-p.pos-p.velocity*t,-p.turn);
            if (!zone.contains(local)) break;
            const auto error=local-action.center;
            const float score=glm::dot(error,error)+12.f*(remaining-t)*(remaining-t);
            if (score<best) {
                best=score;
                correction=error;
                delay=t;
            }
            if (step(probe,tick)!=Impact::None) break;
        }
        p.rate=std::clamp(remaining/std::max(delay,tick),1.f,2.5f);
    }

    bool checkSwing(glm::vec3 previousBall,glm::vec3 previousBase,float previousTurn) {
        if (swingResolved || shuttle.pos.z<=0) return false;
        auto& p=players[0];
        const auto& action=clip(0,p.motion);
        const auto zone=reachZone(hud.swingGuard);
        const auto a=rotate(previousBall-previousBase,-previousTurn);
        const auto b=rotate(shuttle.pos-p.pos,-p.turn);
        float enter,leave;
        if (!crossing(zone,a,b,previousBall.z,shuttle.pos.z,enter,leave)) {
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
            if (!reaching) alignSwing(zone,action);
            // Never lose a valid contact to a slow authored wind-up.
            if (p.elapsed+.00001f<action.hit && leave>=1.f) return false;
            const auto delta=b-a;
            u=std::clamp(glm::dot(action.center-a,delta)/
                         std::max(1e-10f,glm::dot(delta,delta)),enter,leave);
        }
        const auto cork=glm::mix(previousBall,shuttle.pos,u);
        p.elapsed=std::max(p.elapsed,action.hit);
        p.rate=1;
        const int frame=std::clamp(int(std::lround((p.elapsed-action.hit)/tick))+int(action.sweep.size()/2),
                                   0,int(action.sweep.size())-1);
        correction=glm::mix(a,b,u)-action.sweep[frame];
        closest=glm::length(correction); // Diagnostic only, before arm IK.
        swingResolved=true;
        recordSwing();
        const bool top=hud.swingGuard==Guard::Up;
        const Shot shot=top ? (hud.swingHeavy?Shot::Clear:Shot::Drive)
                            : (hud.swingHeavy?Shot::Lift:Shot::NetShot);
        const float depth=top ? (hud.swingHeavy?5.80f:4.76f) : (hud.swingHeavy?5.95f:1.05f);
        // The shot starts at the cork. No lateral aim, spread or second
        // stamina charge on contact, even if the player is strafing.
        shuttle=launch(cork,{cork.x,0,-depth},shot);
        hud.peakHit=timedSwing;
        hud.contactHeight=cork.y;
        feedback(timedSwing || closest<.12f ? Feedback::Perfect : Feedback::Good);
        clearSelection();
        beginFlight(0,shot);
        return true;
    }

    void rally(const Controls& input) {
        const int receiver = hud.receiver;
        const auto previousBase=players[0].pos, previousBall=shuttle.pos;
        const float previousTurn=players[0].turn;
        auto& other = players[1-receiver];
        const bool recovering = other.striking() && other.elapsed<clip(1-receiver,other.motion).hit+.15f;
        if (!recovering) {
            if (!receiver) {
                if (!hud.gm) move(1,{0,0,-3.57f},false);
            } else if (glm::length(input.direction)>.16f)
                move(0,other.pos+glm::vec3(input.direction.x,0,-input.direction.y)*2.f,input.sprint);
            else {
                const auto home = hud.gm ? feedBase : glm::vec3(0,0,3.57f);
                move(0,hud.assisted ? home : other.pos,false);
            }
            other.turn *= .943f;
        }
        // In practice a return flies to its actual landing without a counter.
        if (!hud.gm || !receiver) planReturn(receiver,input);
        const auto impact = step(shuttle,tick);
        if (hud.pathNext<int(hud.trajectory.size())) ++hud.pathNext;
        if (!receiver && hud.swinging && checkSwing(previousBall,previousBase,previousTurn)) return;
        if (impact!=Impact::None) {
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
            if (shot==Shot::Smash) p.energy = std::max(0.f,p.energy-.14f);
            else p.energy = std::max(0.f,p.energy-.035f);
        }
        shuttle = launch(window.center,target,shot);
        if (!serve && quality<.36f && (shot==Shot::Drive || shot==Shot::Drop))
            shuttle.vel.y -= (.36f-quality)*3.8f;
        clearSelection();
        beginFlight(i,shot);
    }
    void beginFlight(int i, Shot shot) {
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
        if (!hud.gm) reaction = .15f+random()*.17f;
        predict();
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
            if (players[i].motion==Motion::Move) change(i,idle(i));
        }
        clearSelection();
        clock = 0;
        hud.tailCount = 0;
    }
};

} // namespace badminton
