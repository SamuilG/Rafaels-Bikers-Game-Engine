#include "Projects/Badminton/Flight.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace badminton;

namespace {
constexpr float tick = 1.f / 120.f;
constexpr float cork = .013f;
constexpr Shot shots[]{Shot::Clear, Shot::Drop, Shot::Drive, Shot::Smash,
                       Shot::ShortServe, Shot::LongServe, Shot::NetShot, Shot::Lift, Shot::NetKill, Shot::SpinNet};

void require(bool result, const char* message) {
    if (!result) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

void near(glm::vec3 a, glm::vec3 b, float tolerance, const char* message) {
    const glm::vec3 d = a - b;
    require(d.x*d.x + d.y*d.y + d.z*d.z <= tolerance*tolerance, message);
}

void trajectories() {
    for (Shot shot : shots) {
        for (float z : {.70f, 3.5f, 6.65f}) {
            for (float height : {.35f, 1.15f, 1.85f, 2.8f}) {
                for (float end : {-.9f, -2.15f, -5.8f, -6.7f}) {
                    for (float side : {-2.5f, .5f, 2.5f}) {
                        const glm::vec3 start(2.5f, height, z), target(side, 41.f, end);
                        const Flight f = launch(start, target, shot);
                        near(f.pos, start, 0.f, "launch moved the contact point");
                        const Flight opposite = launch({start.x, height, -z}, {side, 0, -end}, shot);
                        near(opposite.vel, {f.vel.x, f.vel.y, -f.vel.z}, 0.f,
                             "sides differ or target.y influenced launch");
                        const glm::vec3 prediction = landing(f);
                        near(prediction, {side, cork, end}, .004f, "missed target or hit the net");
                        Flight live = f;
                        require(step(live, 5.f) == Impact::Floor, "expected floor contact");
                        near(prediction, live.pos, .00001f, "predictor and live flight disagree");
                    }
                }
            }
        }
    }
    const Flight out = launch({0, 1.1f, -4}, {3.45f, 0, 7.1f}, Shot::LongServe);
    near(landing(out), {3.45f, cork, 7.1f}, .004f, "solver clamped an out-of-bounds shot");
    const Flight vertical = launch({0, 1, -2}, {0, 0, -2}, Shot::Clear);
    near(landing(vertical), {0, cork, -2}, .00001f, "zero horizontal range");
}

void strokes() {
    const glm::vec3 high(0, 2.5f, 3.75f), target(0, 0, -4.25f);
    auto clear = launch(high, target, Shot::Clear);
    auto drop = launch(high, target, Shot::Drop);
    auto drive = launch(high, target, Shot::Drive);
    auto smash = launch(high, target, Shot::Smash);
    require(smash.vel.y < 0 && smash.vel.z < drive.vel.z &&
            drive.vel.z < drop.vel.z && drop.vel.z < clear.vel.z,
            "pace or direction of high-contact shots");
    const float initial = smash.vel.z;
    require(step(smash, .1f) == Impact::None && smash.vel.z > initial * .8f,
            "smash did not decelerate rapidly");
    require(step(clear, .7f) == Impact::None && clear.pos.y > 4.f, "flat clear");
    auto shortServe = launch({0, 1.08f, 2.7f}, {.7f, 0, -2.3f}, Shot::ShortServe);
    auto longServe = launch({0, 1.08f, 2.7f}, {.7f, 0, -6.4f}, Shot::LongServe);
    require(step(shortServe, .5f) == Impact::None && shortServe.pos.y < 1.9f,
            "short serve should pass near the tape");
    require(step(longServe, .8f) == Impact::None && longServe.pos.y > 4.5f,
            "long serve should carry high");
    const glm::vec3 nearTape{0,2.22f,.8f}, forecourt{0,0,-2.15f};
    const auto kill=launch(nearTape,forecourt,Shot::NetKill);
    const auto soft=launch(nearTape,forecourt,Shot::NetShot);
    require(kill.vel.y<0 && kill.vel.z<soft.vel.z, "net kill should press down faster than a net shot");
    for (Shot shot : {Shot::Smash, Shot::Drive, Shot::NetKill}) {
        auto low = launch({0, .6f, 1.3f}, target, shot);
        require(low.vel.y > 0, "low contact was not lifted");
        low.vel.y *= .22f;
        const auto predicted = landing(low);
        require(step(low, 2.f) == Impact::Net, "mis-hit incorrectly auto-corrected");
        near(predicted, low.pos, 0, "prediction ignored the net");
    }
}

void underhandStrokes() {
    // Both sides of the body send the shuttle straight down the line.
    for (float x : {-2.5f, 0.f, 2.5f}) for (float y : {.84f, 1.2f}) {
        for (float z : {.40f, 1.5f, 3.5f, 6.7f}) {
            const glm::vec3 start(x,y,z);
            Flight soft = launch(start,{x,0,-1.05f},Shot::NetShot);
            Flight lift = launch(start,{x,0,-5.95f},Shot::Lift);
            near(landing(soft),{x,cork,-1.05f},.004f,"net shot missed the forecourt");
            near(landing(lift),{x,cork,-5.95f},.004f,"lift missed the backcourt");
            require(soft.vel.x==0 && lift.vel.x==0 && soft.vel.z<0 && lift.vel.z<0,
                    "underhand return should travel straight ahead");
            require(lift.vel.y>soft.vel.y && soft.vel.y>0, "underhand strokes need distinct upward speeds");
            require(step(lift,.8f)==Impact::None && lift.pos.y>4.f, "lift should carry high");
            Flight before;
            do {
                before=soft;
                require(step(soft,tick)==Impact::None, "net shot failed to reach the far side");
            } while (soft.pos.z>0);
            const float t=before.pos.z/(before.pos.z-soft.pos.z);
            const float gap=before.pos.y+t*(soft.pos.y-before.pos.y)-flight_detail::tape(x)-cork;
            require(gap>.05f && gap<.10f, "net shot should skim the tape");
        }
    }
}

void impacts() {
    Flight center{{0, 1.55f, .03f}, {0, 0, -20}};
    Flight edge{{3.05f, 1.55f, -.03f}, {0, 0, 20}};
    Flight wide{{3.051f, 1.2f, .03f}, {0, 0, -20}};
    require(step(center, tick) == Impact::None, "net too high at center");
    require(step(edge, tick) == Impact::Net && edge.pos.z == 0.f && edge.vel.z > 0,
            "missed higher edge of tape or lost impact velocity");
    require(step(wide, tick) == Impact::None, "infinite net beyond the post");
    // Both surfaces would be crossed within this one tick. Resolve the earlier.
    Flight floorFirst{{0, .014f, .025f}, {0, -2, -10}};
    Flight netFirst{{0, .025f, .001f}, {0, -2, -10}};
    require(step(floorFirst, tick) == Impact::Floor && floorFirst.pos.z > 0 &&
            floorFirst.pos.y == cork && floorFirst.vel.y < 0, "floor before net");
    near(landing(floorFirst), floorFirst.pos, 0, "landed shuttle should not move");
    require(step(netFirst, tick) == Impact::Net && netFirst.pos.z == 0 &&
            netFirst.pos.y > cork, "net before floor");
    Flight f{{1, 2, 1}, {2, 4, -6}};
    const Flight original = f;
    require(step(f, 0) == Impact::None && step(f, -1) == Impact::None, "nonpositive dt");
    near(f.pos, original.pos, 0, "position changed with paused time");
    near(f.vel, original.vel, 0, "velocity changed with paused time");
    Flight fine = original;
    for (int i = 0; i < 32; ++i) step(fine, tick / 4);
    step(f, tick * 8);
    near(f.pos, fine.pos, .00001f, "substep-dependent position");
    near(f.vel, fine.vel, .00001f, "substep-dependent velocity");
}
} // namespace

int main() {
    trajectories();
    strokes();
    underhandStrokes();
    impacts();
    std::puts("Badminton flight tests passed.");
}
