#include "Runtime/Animation/Animator.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
using namespace engine;

void Require(bool value, const char* reason) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", reason);
        std::exit(1);
    }
}

void Near(float value, float target, const char* reason) {
    Require(std::isfinite(value) && std::abs(value - target) < 0.0001f, reason);
}

EngineAnimation Move(std::string name, float seconds, float start, float end) {
    EngineAnimation clip;
    clip.name = name;
    clip.duration = seconds;
    clip.channels.push_back({0, 0, 0});
    clip.samplers.push_back({{0, seconds}, {{start, 0, 0, 0}, {end, 0, 0, 0}}, 0});
    return clip;
}

struct Player {
    Animator a;
    std::vector<EngineAnimation> clips{Move("Walk", 1, 0, 4), Move("Run", 2, 10, 26)};
    std::vector<LocalPose> rest{2}, output;

    float Tick(float dt) {
        EvaluateAnimator(a, clips, rest, dt, output);
        return output.at(0).translation.x;
    }
};

void TestPlayback() {
    Player p;
    auto& a = p.a;
    p.rest[0].translation.x = -3;
    p.rest[0].scale.y = 2;
    p.rest[1].translation.x = 7;
    Near(p.Tick(1), -3, "no clip resolves the complete rest pose");
    Require(a.Play(p.clips, "Walk") && a.animIndex == 0, "play by name");
    a.speed = 2;
    Near(p.Tick(.125f), 1, "speed scales time");
    Near(p.output[0].scale.y, 2, "unanimated scale uses rest");
    Near(p.output[1].translation.x, 7, "unanimated node uses rest");
    a.Pause();
    Near(p.Tick(1), 1, "pause freezes playback");
    a.Resume();
    a.looping = false;
    Near(p.Tick(2), 4, "non-looping clamps to duration");
    Require(!a.Play(p.clips, 5) && !a.Play(p.clips, "unknown") && !a.Play(p.clips, 1, -1),
            "invalid switches are rejected");
    Near(p.Tick(0), 4, "rejected switch leaves state untouched");
    a.speed = -1;
    Require(a.Play(p.clips, 1), "play by index");
    Near(p.Tick(.5f), 22, "negative speed starts at the end");
    Near(p.Tick(20), 10, "non-looping reverse clamps at zero");
    a.Rewind(p.clips);
    Near(p.Tick(0), 26, "rewind respects direction");
    Require(a.Play(p.clips, -1), "clear selected clip");
    Near(p.Tick(.5f), -3, "return to rest");
}

void TestSamplers() {
    Player p;
    auto& clip = p.clips[0];
    clip.channels.push_back({1, 0, 1});
    clip.channels.push_back({2, 1, 2});
    clip.samplers.push_back({{0, 1}, {{0, 0, 0, 1}, {0, 0, 1, 0}}, 0});
    clip.samplers.push_back({{0, .5f, 1}, {{3, 3, 3, 0}, {4, 4, 4, 0}, {5, 5, 5, 0}}, 1});
    p.a.Play(p.clips, 0);
    p.Tick(.25f);
    Near(p.output[1].scale.x, 3, "STEP holds previous value");
    p.Tick(.25f);
    Near(p.output[1].scale.x, 4, "STEP advances on exact key");
    Near(p.output[0].rotation.z, std::sqrt(.5f), "linear rotation uses quaternion slerp");

    clip.duration = 2;
    const glm::vec4 zero(0);
    clip.samplers[0] = {{0, 2}, {zero, zero, {4, 0, 0, 0}, zero, {8, 0, 0, 0}, zero}, 2};
    clip.samplers[1] = {{0, 2}, {zero, {0, 0, 0, 1}, zero, zero, {0, 0, 1, 0}, zero}, 2};
    p.a.looping = false;
    Near(p.Tick(.5f), 5, "CUBICSPLINE scales tangents by key interval");
    Near(glm::length(p.output[0].rotation), 1, "cubic quaternion normalized");
    Near(p.Tick(1), 8, "last cubic key reads the value rather than its tangent");
    clip.samplers[0].values.pop_back();
    clip.channels.push_back({-2, 0, 0});
    clip.channels.push_back({0, 99, 0});
    Near(p.Tick(0), 0, "malformed tracks are ignored");
}

void TestFade() {
    Player p;
    p.a.Play(p.clips, 0);
    p.Tick(.25f);
    p.a.Play(p.clips, 1, .5f);
    Near(p.Tick(0), 1, "preview preserves source pose");
    Near(p.Tick(.25f), 7, "both clips advance during crossfade");
    p.a.Pause();
    Near(p.Tick(1), 7, "pause freezes a fade");
    p.a.Resume();
    Near(p.Tick(.25f), 14, "fade arrives at target");
    Require(!p.a.Fading(), "fade completes");
    p.a.Play(p.clips, -1, 1);
    Near(p.Tick(.5f), 9, "a fade can target the rest pose");
    p.a.ResetTransient();
    Near(p.Tick(0), 0, "reset cancels the old fade");
    p.a.Play(p.clips, 0);
    p.a.Play(p.clips, 1, 1);
    const float halfway = p.Tick(.5f);
    p.a.Play(p.clips, 0, 1);
    Near(p.Tick(0), halfway, "interrupted transition starts at the blended pose");
    Near(p.Tick(.5f), (halfway + 2) * .5f, "interruption blends from a stable snapshot");

    p.a.rootMotionNode = 0;
    p.a.looping = false;
    p.a.Play(p.clips, 0);
    p.Tick(.75f);
    p.a.Play(p.clips, 1, .25f);
    p.Tick(.5f);
    Near(p.a.rootDelta.x, 3.5f, "motion beyond fade end has full target weight");
}

void TestStateMachine() {
    Player p;
    auto& a = p.a;
    a.states = {{"Walk", 0}, {"Move", -1, true, "speed", {{0, 0}, {2, 1}}}, {"Stop", 1, false}};
    a.transitions = {
        {"Walk", "Move", .5f, {{"speed", AnimatorCompare::GreaterEqual, 1}, {"ground", AnimatorCompare::Equal, 1}}},
        {"Move", "Stop", 0, {{"ground", AnimatorCompare::Less, 1}}}
    };
    Require(a.PlayState(p.clips, "Walk"), "select state");
    a.SetParameter("speed", 1);
    p.Tick(.25f);
    Require(a.currentState == "Walk", "missing condition blocks transition");
    a.SetParameter("ground", 1);
    p.Tick(0);
    Require(a.currentState == "Walk", "preview never takes a transition");
    // At phase 0.25, Move blends 1 and 14 equally. Walk is now at 2.
    Near(p.Tick(.25f), 4.75f, "conditional crossfade into a phase-synchronized tree");
    Require(a.currentState == "Move" && a.Fading(), "transition updates destination state");
    a.SetParameter("ground", 0);
    Near(p.Tick(.25f), 10, "transition cannot interrupt an active fade");
    Near(p.Tick(.25f), 12, "transition after fade");
    Require(a.currentState == "Stop" && !a.looping, "state controls looping");
    a.PlayState(p.clips, "Move");
    a.SetParameter("speed", 100);
    a.currentTime = .5f;
    Near(p.Tick(0), 18, "clamp to upper blend point");
    a.SetParameter("speed", -1);
    Near(p.Tick(0), 2, "clamp to lower blend point");
    a.states[1].blendTree[1].threshold = 0;
    Require(!a.PlayState(p.clips, "Move"), "reject duplicate thresholds");
    a.Play(p.clips, 0);
    Require(a.currentState.empty(), "direct clip selection leaves graph");
}

void TestRootAndEvents() {
    Player p;
    auto& a = p.a;
    a.rootMotionNode = 0;
    a.events = {{0, .75f, "R"}, {0, .25f, "L"}, {0, 1, "end"}, {0, 0, "start"}, {1, .25f, "run"}};
    a.Play(p.clips, 0);
    p.rest[0].translation.x = 3;
    Near(p.Tick(2.25f), 3, "extraction pins translation at rest");
    Near(a.rootDelta.x, 9, "root delta includes whole loops");
    Require(a.firedEvents == std::vector<std::string>{"start", "L", "R", "end", "start", "L", "R", "end", "start", "L"},
            "events sorted in playback order across multiple wraps");
    p.Tick(.125f);
    Require(a.firedEvents.empty(), "boundary event does not repeat");
    a.speed = -1;
    p.Tick(.75f);
    Near(a.rootDelta.x, -3, "reverse root delta across wrap");
    Require(a.firedEvents == std::vector<std::string>{"L", "start", "end", "R"}, "reverse event order");
    p.Tick(0);
    Near(a.rootDelta.x, 0, "preview clears root motion");
    Require(a.firedEvents.empty(), "preview clears event output");
    a.speed = 1;
    a.Play(p.clips, 1, .5f);
    p.Tick(.25f);
    Near(a.rootDelta.x, 1.25f, "fade integrates root velocities without clip origin jumps");
    Require(a.firedEvents == std::vector<std::string>{"run"}, "only incoming events fire in a fade");
    a.Pause();
    p.Tick(2);
    Near(a.rootDelta.x, 0, "paused root motion cleared");
    Require(a.firedEvents.empty(), "no events while paused");
    a.states = {{"Move", -1, true, "weight", {{0, 0}, {1, 1}}}};
    a.SetParameter("weight", .75f);
    a.PlayState(p.clips, "Move");
    p.Tick(.25f);
    Near(a.rootDelta.x, 3.25f, "blend tree combines phase-matched motion");
    Require(a.firedEvents == std::vector<std::string>{"run"}, "only dominant blend point produces events");
    a.Play(p.clips, 0);
    p.Tick(std::numeric_limits<float>::infinity());
    Require(a.firedEvents.empty(), "invalid time step ignored");
    p.Tick(100000);
    Require(a.firedEvents.size() == 4096, "large steps have a bounded event queue");
}

void TestRootRotation() {
    Player p;
    auto& a = p.a;
    const glm::quat identity(1, 0, 0, 0);
    const auto turn = [](float degrees) { return glm::angleAxis(glm::radians(degrees), glm::vec3(0, 0, 1)); };
    const auto same = [](glm::quat q, glm::quat expected, const char* reason) {
        if (glm::dot(q, expected) < 0) q = -q;
        Near(glm::length(q - expected), 0, reason);
    };
    const auto xyzw = [](glm::quat q) { return glm::vec4(q.x, q.y, q.z, q.w); };
    const auto base = glm::angleAxis(.7f, glm::vec3(1, 0, 0));
    for (auto& clip : p.clips) {
        const auto last = turn(clip.duration == 1 ? 90.f : -90.f) * base;
        clip.channels.push_back({1, 0, 1});
        clip.samplers.push_back({{0, clip.duration}, {xyzw(base), xyzw(last)}, 0});
    }
    p.rest[0].rotation = turn(10);
    a.rootMotionNode = 0;
    a.Play(p.clips, 0);
    p.Tick(.25f);
    same(a.rootRotationDelta, identity, "rotation extraction defaults off");
    same(p.output[0].rotation, turn(22.5f) * base, "translation-only extraction retains animation rotation");
    a.extractRootRotation = true;
    p.Tick(0);
    same(p.output[0].rotation, p.rest[0].rotation, "rotation pinned to rest even in preview");
    same(a.rootRotationDelta, identity, "preview extracts no rotation");
    p.Tick(.5f);
    same(a.rootRotationDelta, turn(45), "parent-space rotation increment with offset first key");
    p.Tick(1.5f);
    same(a.rootRotationDelta, turn(135), "forward rotation over two seams");
    a.speed = -1;
    p.Tick(2.25f);
    same(a.rootRotationDelta, turn(-202.5f), "reverse rotation over multiple wraps");
    a.Pause();
    p.Tick(1);
    same(a.rootRotationDelta, identity, "pause clears rotation increment");

    a.speed = 1;
    a.states = {{"Turn", -1, true, "weight", {{0, 0}, {1, 1}}}};
    a.SetParameter("weight", .25f);
    a.PlayState(p.clips, "Turn");
    p.Tick(.5f);
    same(a.rootRotationDelta, turn(22.5f), "phase-synchronized tree blends rotation deltas");
    a.Play(p.clips, 0);
    a.Play(p.clips, 1, .5f);
    p.Tick(.25f);
    same(a.rootRotationDelta, turn(14.0625f), "fade blends angular increments");
    p.Tick(.5f);
    same(a.rootRotationDelta, turn(-14.0625f), "rotation after fade has full incoming weight");

    // The middle key uses a different axis so the seam factors cannot commute.
    auto mid = glm::angleAxis(.9f, glm::vec3(0, 1, 0));
    const auto end = turn(90) * base;
    p.clips[0].samplers[1] = {{0, .5f, 1}, {xyzw(base), xyzw(mid), xyzw(end)}, 0};
    a.Play(p.clips, 0);
    a.currentTime = .5f;
    p.Tick(.75f);
    const auto quarter = glm::slerp(base, mid, .5f);
    same(a.rootRotationDelta, quarter * glm::inverse(base) * end * glm::inverse(mid),
         "rotation composes noncommuting seam segments in playback order");
    a.ResetTransient();
    same(a.rootRotationDelta, identity, "reset clears rotation increment");
}
} // namespace

int main() {
    TestPlayback();
    TestSamplers();
    TestFade();
    TestStateMachine();
    TestRootAndEvents();
    TestRootRotation();
    std::puts("Animator tests passed.");
}
