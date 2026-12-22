#pragma once

#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace badminton {

enum class Shot { Clear, Drop, Drive, Smash, ShortServe, LongServe, NetShot, Lift, NetKill, SpinNet, Precision };
enum class Impact { None, Net, Floor };

// SI units, +Y up. The particle is at the centre of the rounded cork.
struct Flight {
    glm::vec3 pos{}, vel{};
};

namespace flight_detail {
constexpr float radius = 0.013f;
constexpr float halfWidth = 3.05f;
constexpr float gravity = 9.81f;
constexpr float drag = 0.16f; // inverse metres, terminal speed about 7.8 m/s
constexpr float tick = 1.f / 120.f;

inline float tape(float x) {
    const float u = x / halfWidth;
    return 1.524f + 0.026f * u * u;
}

inline glm::vec3 acceleration(glm::vec3 v) {
    const float speed = std::sqrt(v.x*v.x + v.y*v.y + v.z*v.z);
    return (-drag * speed) * v - glm::vec3(0, gravity, 0);
}

// RK4 integrates position and velocity together, including during the very
// rapid initial deceleration of a smash.
inline Flight advance(const Flight& f, float dt) {
    const glm::vec3 a = acceleration(f.vel);
    const glm::vec3 vb = f.vel + a * (dt * .5f);
    const glm::vec3 b = acceleration(vb);
    const glm::vec3 vc = f.vel + b * (dt * .5f);
    const glm::vec3 c = acceleration(vc);
    const glm::vec3 vd = f.vel + c * dt;
    const glm::vec3 d = acceleration(vd);
    return {f.pos + (f.vel + 2.f * (vb + vc) + vd) * (dt / 6.f),
            f.vel + (a + 2.f * (b + c) + d) * (dt / 6.f)};
}

struct Arc {
    double lift; // minimum rise over the straight chord halfway to the target
    double gap;  // minimum vertical gap between cork and tape
};

inline Arc arc(Shot shot, double range) {
    // Ease the speed of long diagonals without slowing a put-away at the net.
    const double extra = .11 * (std::max)(0., range - 8.);
    switch (shot) {
    case Shot::Clear:      return {3.85, .28};
    case Shot::Drop:       return {1.10 + extra, .34};
    case Shot::Drive:      return { .69 + extra, .18};
    case Shot::Smash:      return { .29 + extra, .07};
    case Shot::ShortServe: return { .72 + extra, .13};
    case Shot::LongServe:  return {4.60, .36};
    case Shot::NetShot:    return { .42, .075};
    case Shot::SpinNet:    return { .34, .035};
    case Shot::Lift:       return {4.25, .24};
    case Shot::NetKill:    return { .14 + extra, .045};
    case Shot::Precision:  break; // direct velocity, never solved from a landing target
    }
    return {3.85, .28};
}

// With horizontal travel s and speed u, y''(s) = -g/u². Under quadratic
// drag the ratio q = (u0/u)² grows at d(log q)/ds = 2k sqrt(1 + y'²).
// Integrate q and its two primitives exactly on a constant-slope interval.
struct Curve {
    double q = 1., integral = 0., drop = 0.;
    void extend(double ds, double slope) {
        const double rate = 2. * drag * std::sqrt(1. + slope * slope);
        const double change = q * std::expm1(rate * ds);
        drop += integral * ds + (change / rate - q * ds) / rate;
        integral += change / rate;
        q += change;
    }
};
} // namespace flight_detail

// Target specifies the desired XZ landing point. A low contact automatically
// adds loft where needed. Mis-hits can alter vel after this one-time solve.
inline Flight launch(glm::vec3 start, glm::vec3 target, Shot shot) {
    using namespace flight_detail;
    const glm::vec3 delta(target.x - start.x, 0, target.z - start.z);
    const float length = std::sqrt(delta.x*delta.x + delta.z*delta.z);
    if (length < .0001f) return {start, {0, 0, 0}};

    // Permit aiming beyond either baseline, but bound pathological UI input.
    const double range = (std::min)(double(length), 18.);
    const double dy = double(radius) - start.y;
    const Arc style = arc(shot, range);
    const bool crosses = start.z * target.z < 0.f;
    const double fraction = crosses ? -double(start.z) / delta.z : .5;
    const float crossX = start.x + float(fraction) * delta.x;
    const double need = crosses && std::abs(crossX) <= halfWidth
        ? tape(crossX) + radius + style.gap - (start.y + fraction * dy) : 0.;

    // Iterate the slope estimate. For a fixed q profile, the ball's rise above
    // the chord at fraction t is (g/u0²) * (t * drop(end) - drop(t)).
    // Both height constraints therefore give lower bounds on the same scalar.
    constexpr int count = 48;
    const double ds = range / count;
    std::array<double, count + 1> slope, integral;
    slope.fill(dy / range);
    double curvature = 0., pitch = 0.;
    for (int pass = 0; pass < 12; ++pass) {
        Curve curve;
        double midDrop = 0., netDrop = 0.;
        integral[0] = 0.;
        for (int i = 0; i < count; ++i) {
            const double tangent = .5 * (slope[i] + slope[i+1]);
            if (need > 0. && i == int(fraction * count)) {
                Curve atNet = curve;
                atNet.extend(ds * (fraction * count - i), tangent);
                netDrop = atNet.drop;
            }
            curve.extend(ds, tangent);
            integral[i+1] = curve.integral;
            if (i+1 == count / 2) midDrop = curve.drop;
        }
        const double mid = .5 * curve.drop - midDrop;
        curvature = style.lift / mid;
        if (need > 0.) {
            const double net = fraction * curve.drop - netDrop;
            // A near-vertical rescue can still fail if virtually under the tape.
            if (net > 0.) curvature = (std::clamp)(need / net, curvature, 6.8 / mid);
        }
        pitch = (dy + curvature * curve.drop) / range;
        double error = 0.;
        for (int i = 0; i <= count; ++i) {
            const double update = pitch - curvature * integral[i] - slope[i];
            error = (std::max)(error, std::abs(update) * range);
            slope[i] += .9 * update;
        }
        if (error < .0001) break;
    }
    const double speed = std::sqrt(gravity / curvature);
    glm::vec3 velocity = delta * (float(speed) / length);
    velocity.y = float(speed * pitch);
    return {start, velocity};
}

// Stop at the first event, preserving the incoming velocity for the caller.
inline Impact step(Flight& f, float dt) {
    using namespace flight_detail;
    if (dt > 0.f && f.pos.y <= radius && f.vel.y <= 0.f) {
        f.pos.y = radius;
        return Impact::Floor;
    }
    while (dt > 0.f) {
        const float h = (std::min)(dt, tick);
        const Flight next = advance(f, h);
        auto contact = [&](auto reached) {
            float lo = 0.f, hi = h;
            for (int i = 0; i < 18; ++i) {
                const float t = .5f * (lo + hi);
                if (reached(advance(f, t).pos)) hi = t;
                else lo = t;
            }
            return advance(f, hi);
        };
        if ((f.pos.z > 0.f && next.pos.z <= 0.f) || (f.pos.z < 0.f && next.pos.z >= 0.f)) {
            Flight hit = contact([&](glm::vec3 p) { return p.z * f.pos.z <= 0.f; });
            if (std::abs(hit.pos.x) <= halfWidth && hit.pos.y >= radius &&
                hit.pos.y <= tape(hit.pos.x) + radius) {
                hit.pos.z = 0.f;
                f = hit;
                return Impact::Net;
            }
        }
        if (next.pos.y <= radius) {
            f = contact([](glm::vec3 p) { return p.y <= radius; });
            f.pos.y = radius;
            return Impact::Floor;
        }
        f = next;
        dt -= h;
    }
    return Impact::None;
}

// Predict the first obstruction or floor strike without mutating live play.
inline glm::vec3 landing(Flight f) {
    for (int i = 0; i < 1200; ++i)
        if (step(f, flight_detail::tick) != Impact::None) break;
    return f.pos;
}

} // namespace badminton
