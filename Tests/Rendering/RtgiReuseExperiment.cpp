// Offline scalar diffuse transport experiment. No engine or GPU dependencies.
// A uniform draw selects one of 256 equal-area secondary patches. Each patch
// has prescribed outgoing radiance and two can be very bright. We keep even
// occluded proposals, so the unshadowed target has full support. This is
// reservoir resampling of reconnectable endpoints, not a full ReSTIR GI path
// tracer. No recursive reuse, denoiser, path Jacobian or GPU timings here.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <random>
#include <stdexcept>

namespace {
constexpr int pixels = 72, patches = 256, frames = 72, history = 4, trials = 128;
constexpr std::uint32_t seed = 20261230;
std::mt19937 randomBits(seed);
double uniform() { return double(randomBits()) / 4294967296.0; }

enum Phase { Diffuse, Hot, Motion, Closed, Reopen, PhaseCount };
constexpr const char* phases[] = {"diffuse", "hot", "motion", "blackout", "reopen"};
enum Mode { One, Temporal, Spatial, UngatedStale, GatedStale, Retested, ModeCount };
constexpr const char* modes[] = {"1spp", "temporal_retest", "spatiotemporal_retest",
    "reservoir_stale_ungated", "reservoir_stale_gated", "reservoir_retest_gated"};

struct Receiver {
    int t, pixel;
    double x, y;
    Phase phase;
};

Receiver receiver(int t, int i) {
    // A foreground strip moves across the background. Pixel histories lose
    // geometric correspondence whenever the visible surface changes.
    const double x = 2.0 * (i + .5) / pixels - 1.0;
    const auto phase = t < 16 ? Diffuse : t < 32 ? Hot : t < 56 ? Motion : t < 59 ? Closed : Reopen;
    const bool near = phase == Motion && std::abs(x - ((t - 32) * .1 - 1.15)) < .32;
    return {t, i, x, near ? .75 : 0., phase};
}

double patchX(int j) { return 4. * (j + .5) / patches - 2.; }

// Parallel diffuse surfaces, unit receiver albedo, total area 4. The target
// already includes 1 / proposal probability. Its exact discrete mean follows
// by enumerating all endpoints and evaluating the current connection.
double target(const Receiver& p, int j) {
    const double dx = patchX(j) - p.x, dy = 2. - p.y;
    const double factor = dy / (dx*dx + dy*dy);
    const double radiance = .4 + ((p.phase != Diffuse && (j == 155 || j == 156)) ? 120. : 0.);
    return 4. / std::numbers::pi * radiance * factor * factor;
}

bool visible(const Receiver& p, int j) {
    // Intersect a shutter at height 1.4. A three-frame blackout is just
    // long enough to expose a stale-visibility tail in the history window.
    const double x = p.x + (patchX(j) - p.x) * (1.4 - p.y) / (2. - p.y);
    if (p.phase == Closed) return false;
    if (p.phase == Motion) return std::abs(x - .45 * std::sin(.45 * p.t)) > .19;
    return x < -.85 || x > -.55;
}

struct Draw {
    int t{}, i{}, patch{};
    bool clear{};
};

struct Reservoir {
    Draw winner{};
    double sum{}, selectedTarget{};
    int count{};
    void add(Draw d, double f, double weight, int multiplicity) {
        sum += weight;
        count += multiplicity;
        if (uniform() * sum < weight) {
            winner = d;
            selectedTarget = f;
        }
    }
};

struct Metric {
    double exact{}, value{}, square{}, queries{}, candidates{}, rejected{};
    double localBias{};
    int count{};
    void add(double reference, double estimate, int rays, int used, int available) {
        if (!std::isfinite(estimate) || estimate < 0 || rays < 1 || used < 1 || used > available)
            throw std::runtime_error("Invalid estimate or accounting");
        exact += reference;
        value += estimate;
        square += (estimate - reference) * (estimate - reference);
        queries += rays;
        candidates += used;
        rejected += available - used;
        ++count;
    }
    double rmse() const { return std::sqrt(square / count); }
} metrics[PhaseCount][ModeCount];

// Positive and negative errors can cancel over a moving shadow. For this
// discrete model, expanding both weighted selections in expectation gives
// the average of current target times each source's old visibility. Enumerate
// it without Monte Carlo noise, then take the absolute error per pixel/frame.
// With current visibility every source has the exact reference expectation.
void measureStaleBias(const Receiver& p, int age, double truth) {
    double sum[2]{};
    int count[2]{};
    for (int k = std::max(p.pixel-1, 0); k <= std::min(p.pixel+1, pixels-1); ++k) {
        const bool match = receiver(p.t, k).y == p.y;
        for (int h = 0; h < age; ++h) {
            const auto src = receiver(p.t-h, k);
            double stale = 0;
            for (int j = 0; j < patches; ++j)
                stale += target(p, j) * visible(src, j) / patches;
            sum[0] += stale;
            ++count[0];
            if (match && src.y == p.y) {
                sum[1] += stale;
                ++count[1];
            }
        }
    }
    for (int gate = 0; gate < 2; ++gate)
        metrics[p.phase][gate ? GatedStale : UngatedStale].localBias +=
            std::abs(sum[gate] / count[gate] - truth) * trials;
}

void run() {
    static Draw histories[trials][history][pixels]{};
    for (int t = 0; t < frames; ++t) {
        const int age = std::min(history, t + 1);
        double reference[pixels]{};
        for (int i = 0; i < pixels; ++i) {
            const auto p = receiver(t, i);
            for (int j = 0; j < patches; ++j)
                reference[i] += target(p, j) * visible(p, j) / patches;
            measureStaleBias(p, age, reference[i]);
        }
        for (int trial = 0; trial < trials; ++trial) {
            // Each trial has independent paths. Keep the ring for this trial
            // across frames, sharing the same proposals between all methods.
            auto& ring = histories[trial];
            Reservoir groups[2][pixels]{};
            for (int i = 0; i < pixels; ++i) {
                const auto p = receiver(t, i);
                const int j = int(randomBits() % patches);
                ring[t % history][i] = {t, i, j, visible(p, j)};
                // Compress each temporal group independently. The gated
                // variant discards old receivers of a different surface ID.
                for (int h = 0; h < age; ++h) {
                    const auto d = ring[(t-h) % history][i];
                    const auto f = target(p, d.patch);
                    groups[0][i].add(d, f, f, 1);
                    if (receiver(d.t, i).y == p.y) groups[1][i].add(d, f, f, 1);
                }
            }
            for (int i = 0; i < pixels; ++i) {
                const auto p = receiver(t, i);
                auto& row = metrics[p.phase];
                const double truth = reference[i];
                const auto fresh = ring[t % history][i];
                row[One].add(truth, target(p, fresh.patch) * fresh.clear, 1, 1, 1);
                const int lo = std::max(i-1, 0), hi = std::min(i+1, pixels-1);
                const int offered = (hi - lo + 1) * age;
                Reservoir merged[2]{};
                double total = 0;
                int used = 0;
                for (int k = lo; k <= hi; ++k) {
                    const bool match = receiver(t, k).y == p.y;
                    for (int gate = 0; gate < 2; ++gate) {
                        if (gate && !match) continue;
                        const auto& src = groups[gate][k];
                        const double f = target(p, src.winner.patch);
                        // Correct for the original weighted selection. A
                        // group represents M draws, not one uniform sample.
                        merged[gate].add(src.winner, f, src.sum * f / src.selectedTarget, src.count);
                    }
                    if (!match) continue;
                    double sum = 0;
                    int n = 0;
                    for (int h = 0; h < age; ++h) {
                        const auto d = ring[(t-h) % history][k];
                        if (receiver(d.t, k).y != p.y) continue;
                        const bool clear = h == 0 && k == i ? d.clear : visible(p, d.patch);
                        sum += target(p, d.patch) * clear;
                        ++n;
                    }
                    if (k == i) row[Temporal].add(truth, sum / n, n, n, age);
                    total += sum;
                    used += n;
                }
                row[Spatial].add(truth, total / used, used, used, offered);
                if (merged[1].count != used) throw std::runtime_error("Reservoir multiplicity mismatch");
                for (int gate = 0; gate < 2; ++gate) {
                    const auto& r = merged[gate];
                    const auto d = r.winner;
                    const double weight = r.sum / r.count;
                    row[gate ? GatedStale : UngatedStale].add(truth, weight * d.clear, 1, r.count, offered);
                    if (gate) {
                        const bool reconnect = d.t != t || d.i != i;
                        const bool clear = reconnect ? visible(p, d.patch) : d.clear;
                        row[Retested].add(truth, weight * clear, 1 + reconnect, r.count, offered);
                    }
                }
            }
        }
    }
}
} // namespace

int main() {
    try {
        run();
        if (metrics[Closed][Retested].value != 0 || metrics[Closed][GatedStale].value <= 0 ||
            metrics[Motion][Retested].rejected <= 0 || metrics[Hot][Retested].rmse() >= metrics[Hot][One].rmse())
            throw std::runtime_error("Expected blackout, motion rejection or variance reduction missing");
        std::puts("phase,method,samples,reference,estimate,bias,rmse,visibility_queries,candidates,rejected,mean_abs_expected_bias");
        for (int p = 0; p < PhaseCount; ++p) for (int m = 0; m < ModeCount; ++m) {
            const auto& q = metrics[p][m];
            std::printf("%s,%s,%d,%.8f,%.8f,%.8f,%.8f,%.5f,%.5f,%.5f,%.8f\n", phases[p], modes[m], q.count,
                q.exact/q.count, q.value/q.count, (q.value-q.exact)/q.count, q.rmse(),
                q.queries/q.count, q.candidates/q.count, q.rejected/q.count, q.localBias/q.count);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
