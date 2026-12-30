#pragma once
#include <glm/glm.hpp>
#include <array>
#include <vector>

namespace badminton {

enum class Phase { Serve, Rally, Point, Finished, Practice, Feeding };
enum class Verdict { None, In, Out, Net, ServiceFault };
enum class Feedback { None, Perfect, Good, Stretched, Miss, Low };
enum class Guard { Neutral, Up, Left, Right };

struct Beat {
    bool active=false, ready=false;
    float progress=0, seconds=0;
    glm::vec3 point{}, local{}; // highest contact in court and player space
};

// Angles in court space, in degrees. Zero points horizontally down court.
struct FocusAim {
    static constexpr float maxYaw=50.f, minPitch=-30.f, maxPitch=65.f, minPower=.05f;
    static constexpr float maxSpeed=36.f; // m/s at full power
    float yaw=0, pitch=18, power=.35f;

    void adjust(glm::vec2 delta,float steps) {
        yaw=glm::clamp(yaw+.12f*delta.x,-maxYaw,maxYaw);
        pitch=glm::clamp(pitch-.12f*delta.y,minPitch,maxPitch);
        power=glm::clamp(power+.05f*steps,minPower,1.f);
    }
};

// Fixed-step clock shared by movement, the reach sweep, cue and pose.
// Fractional frames preserve the actual height at a sub-tick contact.
struct FocusJump {
    static constexpr int takeoff=20, landing=112, duration=142;
    float frame=duration;
    bool active() const { return frame<duration; }
    bool locksMovement() const { return frame<landing; }
    void advance(float steps=1.f) { frame=glm::min(float(duration),frame+steps); }
    float phase() const { return frame/duration; }
    float air() const { return glm::clamp((frame-takeoff)/(landing-takeoff),0.f,1.f); }
    float height() const {
        // P2 already covers a standing overhead strike. Only the extra
        // reach above its envelope is added to the collision volume.
        const float t=air();
        return .32f*4.f*t*(1.f-t);
    }
    float load() const {
        const float t=frame-landing;
        return glm::smoothstep(0.f,11.f,frame)*(1-glm::smoothstep(11.f,float(takeoff),frame))
             + glm::smoothstep(0.f,10.f,t)*(1-glm::smoothstep(10.f,float(duration-landing),t));
    }
    glm::vec3 offset(glm::vec3 extension) const { return extension+glm::vec3(0,height(),0); }
};

struct HudView {
    // Shared court-space footprints for the HUD and the shoulder camera.
    static constexpr float landingRadius=.24f, interceptRadius=.42f;
    glm::mat4 viewProjection{1}; // positive Y points up
    glm::vec3 guardAnchor{}; // rendered racket arm in world space, after IK
    Phase phase = Phase::Serve;
    Verdict verdict = Verdict::None;
    Feedback feedback = Feedback::None;
    int score[2]{}; // 0 = local (near), 1 = opponent (far)
    bool online=false, host=false;
    int server = 0, receiver = 1, winner = 0, rally = 0, pointsToWin = 11;
    float stamina = 1, feedbackLife = 0; // 0..1
    float recoveryLeft = 0, recoveryTotal = 0, tiredLife = 0; // seconds
    bool highStance = false; // requested stance
    float stanceBlend = 0; // current transfer phase, low (0) to high (1)
    bool focused = false;
    bool precisionAiming = false; // mouse movement during this playable interval
    FocusAim focusAim{};
    FocusAim serveAim{};
    Verdict servePreview=Verdict::None;
    bool serveLocked=false; // middle-button serve, through RacketContact
    bool ownServe() const { return !gm && phase==Phase::Serve && server==0; }
    bool serveDial() const { return ownServe() && (!queued || serveLocked); }
    float focusSpeed = .5f, flightScale = 1, shuttleRate = 1; // Q factor, actual and base shuttle rates
    glm::vec3 focusOffset{}; // current reach extension in player space
    FocusJump jump{};
    glm::vec3 zoneOffset() const { return jump.offset(focusOffset); }
    Guard guard = Guard::Neutral;
    Guard focusGuard = Guard::Neutral; // locked for this shot only
    Guard readyGuard() const { return focusGuard!=Guard::Neutral ? focusGuard : guard; }
    Guard swingGuard = Guard::Neutral;
    bool swinging = false, swingHeavy = false, swingAttack = false, swingSpin = false, swingPrecision = false;
    bool windingUp() const { return swinging && recoveryLeft<=0; }
    Guard activeGuard() const { return windingUp() ? swingGuard : readyGuard(); }
    bool canFocusJump() const {
        return focused && highStance && readyGuard()==Guard::Up && !jump.active() && !swinging && !queued;
    }
    const char* swingLabel = "";
    float pressLight = -1, pressHeavy = -1;
    glm::vec3 player{};
    float playerTurn = 0;
    Guard inRange = Guard::Neutral;
    std::array<Beat,4> beats{}; // indexed by Guard, neutral is unused
    bool peakHit = false;
    float contactHeight = 0; // last mouse contact, metres above the court
    glm::vec3 rawNormal{}, returnDirection{}; // GM F6, world directions at trajectory.front()
    bool showTrajectory = true, showZones = false, shoulderView = true, firstPerson = false;
    // Current flight at simulation rate. Last sample is the first impact.
    std::vector<glm::vec3> trajectory;
    int pathNext = 0;
    bool pathNet = false;
    bool assisted = false, paused = false, gamepad = false, needsFocus = false;
    bool gm = false, repeat = false;
    int feed = -1; // selected digit, including 0
    const char* attempt = nullptr; // last player contact check in practice
    float contactError = 0; // reference contact distance, metres
    bool contactMeasured = false, stringHit = false;
    float faceBefore = 0, faceAfter = 0, planeGap = 0; // centre distances and cork surface gap, metres
    int slowMode = 0; // 0: normal, 1: quarter speed, 2: frame hold
    bool showAim = false, showIntercept = false, showLanding = false;
    glm::vec3 aim{}, intercept{}, landing{}, shuttle{};
    std::array<glm::vec3, 12> tail{}; // newest first
    int tailCount = 0;
    float timeToHit = 0; // seconds until preferred strike
    const char* shot = ""; // Chinese label for the selected stroke, or empty
    bool queued = false; // human has selected a stroke
};
}
