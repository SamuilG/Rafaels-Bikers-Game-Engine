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

struct HudView {
    glm::mat4 viewProjection{1}; // positive Y points up
    Phase phase = Phase::Serve;
    Verdict verdict = Verdict::None;
    Feedback feedback = Feedback::None;
    int score[2]{}; // 0 = near, human (Ember), 1 = far, CPU (Cobalt)
    int server = 0, receiver = 1, winner = 0, rally = 0, pointsToWin = 11;
    float stamina = 1, feedbackLife = 0; // 0..1
    bool highStance = false; // requested stance
    float stanceBlend = 0; // current transfer phase, low (0) to high (1)
    Guard guard = Guard::Neutral;
    Guard swingGuard = Guard::Neutral;
    bool swinging = false, swingHeavy = false;
    const char* swingLabel = "";
    float pressLight = -1, pressHeavy = -1;
    glm::vec3 player{};
    float playerTurn = 0;
    Guard inRange = Guard::Neutral;
    std::array<Beat,4> beats{}; // indexed by Guard, neutral is unused
    bool peakHit = false;
    float contactHeight = 0; // last mouse contact, metres above the court
    bool showTrajectory = true, showZones = false, shoulderView = true;
    // Current flight at simulation rate. Last sample is the first impact.
    std::vector<glm::vec3> trajectory;
    int pathNext = 0;
    bool pathNet = false;
    bool assisted = true, paused = false, gamepad = false, needsFocus = false;
    bool gm = false, repeat = false;
    int feed = -1; // selected digit, including 0
    const char* attempt = nullptr; // last player contact check in practice
    float contactError = 0; // racket centre to cork, metres
    bool showAim = false, showIntercept = false, showLanding = false;
    glm::vec3 aim{}, intercept{}, landing{}, shuttle{};
    std::array<glm::vec3, 12> tail{}; // newest first
    int tailCount = 0;
    float timeToHit = 0; // seconds until preferred strike
    const char* shot = ""; // Chinese label for the selected stroke, or empty
    bool queued = false; // human has selected a stroke
};
}
