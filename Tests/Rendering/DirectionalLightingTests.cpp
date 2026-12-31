#include "Runtime/Renderer/RenderUtilities/AtmosphereLighting.hpp"
#include "Runtime/Scene/SceneLighting.hpp"
#include "Runtime/Scene/LightSerialization.hpp"
#include "Runtime/Project/SceneSnapshotValidation.hpp"
#include "Runtime/Renderer/RenderUtilities/DirectionalShadowCulling.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace engine;
static void Require(bool ok, const char* message) { if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); } }
static void Near(float actual, float expected, const char* message) { Require(std::abs(actual - expected) < 0.0001f, message); }
static void SameVector(glm::vec3 a, glm::vec3 b, const char* message) { Require(glm::length(a - b) < 0.0001f, message); }
static void Finite(const ShadowData& shadow) {
    for (const auto& m : shadow.lightVP) for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        Require(std::isfinite(m[c][r]), "cascade matrix remains finite");
}
static void TestSolarLighting() {
    AtmosphereSettings settings;
    settings.latitude = 0;
    settings.dayOfYear = 81;
    SameVector(SolarDirection(settings, 6), {1, 0, 0}, "equinox sunrise in the east");
    SameVector(SolarDirection(settings, 12), {0, 1, 0}, "equatorial noon at zenith");
    SameVector(SolarDirection(settings, 18), {-1, 0, 0}, "equinox sunset in the west");
    SameVector(SolarDirection(settings, 0), {0, -1, 0}, "equatorial midnight below the horizon");
    settings.northDegrees = 90;
    SameVector(SolarDirection(settings, 6), {0, 0, -1}, "map heading rotates sunrise");
    settings.northDegrees = 0;
    settings.latitude = 53.8f;
    settings.dayOfYear = 172;
    const auto summer = SolarDirection(settings, 12);
    settings.dayOfYear = 355;
    const auto winter = SolarDirection(settings, 12);
    Require(summer.z < 0 && winter.z < 0 && std::abs(glm::degrees(std::asin(summer.y)) - 59.64f) < .1f &&
        std::abs(glm::degrees(std::asin(winter.y)) - 12.76f) < .1f, "Leeds noon elevation and seasonal tilt");

    AtmosphereData sky;
    sky.sun = {0, 1, 0, 1};
    SameVector(SolarTransmission(sky), {1, 1, 1}, "zero optical thickness transmits the full beam");
    sky.scattering = glm::vec4(1.f);
    const auto overhead = SolarTransmission(sky);
    sky.sun = {1, 0, 0, 1};
    const auto horizon = SolarTransmission(sky);
    Require(glm::all(glm::lessThan(overhead, glm::vec3(1))) && glm::all(glm::lessThan(horizon, overhead)) &&
        horizon.r > horizon.g && horizon.g > horizon.b && horizon.b >= 0, "horizon sunlight attenuates and reddens");
    std::puts("PASS solar direction, seasons, north heading and spectral transmission");
}

static void TestAtmosphereClock() {
    AtmosphereClock clock;
    AtmosphereSettings settings;
    settings.animateTime = true;
    settings.timeHours = 23;
    settings.dayLengthSeconds = 24;
    settings.windDegrees = 90;
    settings.windSpeed = 3;
    const auto step = [&](float dt, bool play = false) {
        return clock.Advance(settings, dt, {0, 3, 4}, {11, 22, 33}, play);
    };
    Require(!step(2).Dynamic(), "disabled atmosphere leaves HDRI active");
    settings.enabled = true;
    const auto manual = step(0);
    Require(manual.Dynamic() && !clock.advancing && manual.eye == glm::vec4(11, 22, 33, 1),
        "manual sun mode retains camera position and ignores animation");
    SameVector(manual.atmosphere.sun, {0, .6f, .8f}, "manual light direction is normalized");
    SameVector(clock.Advance(settings, 0, {}, {}, false).atmosphere.sun, SolarDirection(settings, 23),
        "missing main light falls back to solar time");
    settings.useTimeOfDay = true;
    const auto wrapped = step(2);
    Require(clock.advancing && clock.hour == 1, "animated clock wraps midnight");
    SameVector(wrapped.atmosphere.sun, SolarDirection(settings, 1), "solar time overrides manual light");
    SameVector(wrapped.atmosphere.wind, {0, 6, 0}, "wind displacement follows heading and elapsed time");
    for (float dt : {-1.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
        Require(step(dt).atmosphere.wind == wrapped.atmosphere.wind && clock.hour == 1,
            "invalid frame time cannot contaminate the clock");
    settings.timeHours = 9;
    Require(step(0).atmosphere.wind == wrapped.atmosphere.wind && clock.hour == 9, "paused clock accepts time edits");
    settings.clouds = false;
    const auto clear = step(1);
    Require(clear.atmosphere.clouds.y == 0 && clear.atmosphere.wind == wrapped.atmosphere.wind && clock.hour == 10,
        "clear sky pauses cloud motion independently");
    Require(step(0, true).atmosphere.wind == glm::vec4(0) && clock.hour == 9, "play starts from authored settings");
    step(1, true);
    Require(step(0).Dynamic() && clock.hour == 9, "leaving play restores editor time");
    settings.enabled = false;
    Require(!step(0).Dynamic() && !clock.advancing && clock.hour == 0, "disabling clears the runtime clock");
    std::puts("PASS atmosphere clock, manual sun, wind, midnight and play transitions");
}

static void TestCycleSpeed() {
    AtmosphereClock clock;
    AtmosphereSettings settings;
    settings.enabled = settings.useTimeOfDay = settings.animateTime = true;
    settings.timeHours = 17.f;
    settings.dayLengthSeconds = 120.f;
    const auto step = [&](float dt) { clock.Advance(settings, dt, {}, {}, false); };
    step(5.f);
    Near(float(clock.hour), 18.f, "legacy cycle speed");
    settings.overrideCycleSpeed = true;
    for (int i = 0; i < 210; ++i) step(1.f / 60.f);
    Near(float(clock.hour), 6.f, "3.5 seconds must advance 12 hours across midnight");
    for (int i = 0; i < 105; ++i) step(1.f / 30.f);
    Near(float(clock.hour), 18.f, "one day in seven seconds at varying frame rates");
    settings.overrideDayLengthSeconds = 42.f;
    step(3.5f);
    Near(float(clock.hour), 20.f, "speed edits advance from the current time");
    settings.overrideCycleSpeed = false;
    step(5.f);
    Near(float(clock.hour), 21.f, "disabling override restores the original speed");
    settings.overrideCycleSpeed = true;
    settings.overrideDayLengthSeconds = 1.f;
    step(1.75f);
    Near(float(clock.hour), 3.f, "runtime must limit the fastest cycle to seven seconds");
    std::puts("PASS seven-second day, adjustable cycle speed and continuous restoration");
}

static void TestSkyCaptureThresholds() {
    AtmosphereSettings settings;
    settings.enabled = true;
    auto baked = AtmosphereClock{}.Advance(settings, 0, {0, 1, 0}, {}, false);
    auto live = baked;
    const auto update = [&] { return NeedsSkyCapture(baked, live, true); };
    Require(!update() && NeedsSkyCapture({}, live, false), "only a mode change needs the first capture");
    live.atmosphere.sun = glm::vec4(glm::normalize(glm::vec3(.011f, 1, 0)), 1);
    Require(!update() && NeedsSkyCapture(baked, live, false), "manual edits bypass the animated daytime threshold");
    live.atmosphere.sun = glm::vec4(glm::normalize(glm::vec3(.013f, 1, 0)), 1);
    Require(update(), "accumulated daylight motion refreshes IBL");
    baked.atmosphere.sun = {1, 0, 0, 1};
    live.atmosphere.sun = glm::vec4(glm::normalize(glm::vec3(1, .002f, 0)), 1);
    Require(!update(), "tiny twilight motion reuses the previous capture");
    live.atmosphere.sun = glm::vec4(glm::normalize(glm::vec3(1, .004f, 0)), 1);
    Require(update(), "twilight refreshes sooner than daytime");
    live = baked;
    live.atmosphere.clouds.w = 0;
    live.eye.x = 30;
    live.atmosphere.wind.x = 13;
    Require(!update(), "shadow-only changes and 17m of relative cloud motion reuse the capture");
    live.eye.x = 31;
    Require(update(), "18m of relative cloud motion refreshes the capture");
    live = baked;
    live.eye.y = 13;
    Require(update(), "cloudy sky responds to camera altitude");
    live.atmosphere.clouds.y = 0;
    Require(update(), "disabling clouds requires a new capture");
    baked.atmosphere.clouds.y = 0;
    live.atmosphere.wind.z = 1000;
    live.eye.y = 80;
    Require(!update(), "clear sky ignores wind and small altitude changes");
    live.eye.y = 81;
    Require(update(), "clear sky refreshes beyond its altitude threshold");
    live = baked;
    live.atmosphere.scattering.x += .01f;
    Require(update(), "scattering edits refresh stationary skies");
    std::puts("PASS sky capture thresholds for daylight, twilight, clouds, camera altitude and scattering");
}

static void TestLinkedPointShadow() {
    const LocalShadowExclusion bike{42, 5};
    const glm::mat4 pose(1);
    LightComponent fill, spot;
    fill.specularMultiplier = 0.f;
    spot.type = LightType::Spot;
    auto frame = BuildSceneLighting({{4, "Head", pose, spot}, {1, "Fill", pose, fill, true, bike},
        {2, "Street", pose, fill}, {3, "Other", pose, fill, true, {43, 6}}});
    Require(frame.exclusion == bike && frame.localShadowMask == 15 &&
        frame.lights[0].params.w == kLinkedPointShadow && frame.lights[1].params.w == 0 &&
        frame.lights[2].params.w == 0 && frame.lights[3].params.w == 2,
        "only the linked point filters its owner, preserving other light slots");
    Require(bike.CasterBits(5, 42, 0, UINT32_MAX) == 5 && bike.CasterBits(5, 9, 0, 5) == 5 &&
        bike.CasterBits(10, 7, 42, UINT32_MAX) == 10 && bike.CasterBits(34, 7, 42, UINT32_MAX) == 34,
        "owner, compound and rider retain conventional shadows only");
    Require(bike.CasterBits(5, 9, 0, UINT32_MAX) == 0x45 &&
        bike.CasterBits(17, 9, 0, 6) == 0x91 && bike.CasterBits(10, 7, 43, UINT32_MAX) == 0x4a &&
        bike.CasterBits(1, 9, 0, UINT32_MAX) == 1 && LocalShadowExclusion{}.CasterBits(5, 9, 0, 5) == 5,
        "walls, cutouts, other riders and non-casters keep their visibility policy");
    fill.castsShadows = false;
    frame = BuildSceneLighting({{1, "Fill", pose, fill, true, bike}});
    Require(!frame.exclusion.owner && !frame.localShadowMask && frame.lights.front().params.w == 0,
        "disabling point shadows removes the exclusion");
    std::puts("PASS linked point shadows preserve external casters and ordinary masks");
}

static void TestAtmosphereSun() {
    LightComponent primary, fill, spot;
    primary.type = fill.type = LightType::Directional;
    primary.primaryDirectional = true;
    primary.specularMultiplier = .25f;
    primary.intensity = 0;
    spot.type = LightType::Spot;
    const glm::mat4 world(1);
    auto frame = BuildSceneLighting({{7, "Sun", world, primary}, {2, "Fill", world, fill}, {3, "Spot", world, spot}});
    const auto original = frame;
    ApplyAtmosphereSun(frame, {});
    Require(frame.lights.front().color == original.lights.front().color && !frame.directional.castsShadows,
        "HDRI mode preserves the authored primary");
    AtmosphereSettings settings;
    settings.enabled = true;
    settings.sunIntensity = 5;
    const auto noon = AtmosphereClock{}.Advance(settings, 0, {0, 1, 0}, {}, false).atmosphere;
    ApplyAtmosphereSun(frame, noon);
    const auto& sun = frame.lights.front();
    Require(frame.directional.entityId == 7 && frame.directional.castsShadows && sun.params.w == 1 &&
        sun.params.z == .25f && sun.color.w == 5 && frame.lights.size() == 3 && frame.LightMask(3) == 4 &&
        frame.lights[1].position == original.lights[1].position && frame.lights[2].params.w == 2,
        "solar power restores zero-power primary shadow ownership without changing fill or spotlight");
    SameVector(sun.position, {0, 1, 0}, "sun points toward the sky");
    SameVector(sun.direction, {0, -1, 0}, "shadow rays point away from the sun");
    SameVector(sun.color, SolarTransmission(noon), "primary receives atmospheric extinction");
    auto twilight = noon;
    twilight.sun = {1, 0, 0, 1};
    ApplyAtmosphereSun(frame, twilight);
    Near(sun.color.w, 2.5f, "horizon smoothly fades the direct beam");
    twilight.sun = {0, -1, 0, 1};
    ApplyAtmosphereSun(frame, twilight);
    Require(!frame.directional.castsShadows && sun.params.w == 0 && sun.color.w == 0, "night disables sun shadows");
    primary.castsShadows = false;
    auto disabled = BuildSceneLighting({{7, "Sun", world, primary}});
    ApplyAtmosphereSun(disabled, noon);
    Require(!disabled.directional.castsShadows && disabled.lights[0].params.w == 0, "respect authored shadow switch");
    auto empty = BuildSceneLighting({});
    ApplyAtmosphereSun(empty, noon);
    Require(empty.lights.size() == 1 && !empty.directional.entityId && empty.directional.castsShadows &&
        empty.lights[0].position == glm::vec4(0, 1, 0, 0), "empty scene gets a temporary sun");
    auto local = BuildSceneLighting({{3, "Spot", world, spot}});
    ApplyAtmosphereSun(local, noon);
    Require(local.lights.size() == 2 && local.LightMask(3) == 2 && local.lights[1].params.w == 2,
        "temporary sun shifts the spotlight mask and preserves shadow ownership");
    std::vector<SceneLightCandidate> many;
    for (uint32_t i = 1; i <= MAX_LIGHTS; ++i) many.push_back({i, "Spot", world, spot});
    auto full = BuildSceneLighting(many);
    ApplyAtmosphereSun(full, noon);
    Require(full.lights.size() == MAX_LIGHTS && full.LightMask(1) == 1 && full.LightMask(MAX_LIGHTS) == (1u << (MAX_LIGHTS - 1)) &&
        full.lights.front().params.w == 2, "temporary sun cannot evict authored lights at capacity");
    std::puts("PASS atmosphere primary substitution, shadow ownership, temporary sun and light budget");
}

static void TestIndoorCasterDepth() {
    // A sideline receiver and its off-screen roof stay put as the camera pans.
    // The receiver moves through the first split's blend into cascade 1.
    DirectionalShadowSettings settings;
    settings.firstSplit = 8;
    settings.secondSplit = 23;
    settings.distance = 42;
    settings.casterPadding = 22;
    settings.depthPadding = 15;
    const glm::vec3 eye(0, 1.395f, -3.25f), floor(6.8f, 0, 1.65f);
    const auto sun = glm::normalize(glm::vec3(-.778f, .506f, -.373f));
    const auto roof = floor + 18.f * sun;
    constexpr float aspect = 16.f / 9.f;
    for (float degrees : {48.5f, 84.44f, 100.f}) {
        const float fov = glm::radians(degrees);
        const auto projection = glm::perspectiveRH_ZO(fov, aspect, .05f, 1000.f);
        for (float yaw : {150.f, 135.f, 120.f, 105.f}) {
            const float a = glm::radians(yaw);
            const auto view = glm::lookAt(eye, eye + glm::vec3(std::sin(a), 0, -std::cos(a)), glm::vec3(0, 1, 0));
            const auto csm = compute_csm_matrices(sun, view, fov, aspect, .05f, 1000.f, settings, 2048);
            const float depth = -(view * glm::vec4(floor, 1)).z;
            Require(depth > settings.firstSplit * (1 - settings.blendFraction) && depth < settings.secondSplit,
                "Sideline must be sampled by the second cascade");
            const auto& vp = csm.lightVP[1];
            const auto caster = vp * glm::vec4(roof, 1);
            const auto receiver = vp * glm::vec4(floor, 1);
            Require(caster.z >= 0 && caster.z < receiver.z && receiver.z <= 1,
                "Turning away from the sun clipped a roof casting onto an indoor receiver");
            const auto volume = BuildDirectionalCasterVolume(vp, view, projection, settings.firstSplit,
                settings.secondSplit, settings.blendFraction, settings.filterRadius, 2048, {1280, 720});
            Require(volume.Intersects({roof, glm::vec3(.02f)}), "Off-screen roof must survive caster culling");
        }
    }
}

static void TestDirectionalCasterVolume() {
    const glm::mat4 view(1.0f);
    const auto projection = glm::perspectiveRH_ZO(glm::radians(90.0f), 1.0f, 0.1f, 1000.0f);
    const auto overhead = glm::orthoRH_ZO(-100.f, 100.f, -100.f, 100.f, -100.f, 100.f) *
        glm::lookAt(glm::vec3(0), glm::vec3(0, -1, 0), glm::vec3(0, 0, -1));
    const auto volume = BuildDirectionalCasterVolume(overhead, view, projection, 10, 30, 0.2f, 3, 1024, {1000, 1000});
    auto point = [](glm::vec3 p) { return RenderBounds{p, glm::vec3(0.01f)}; };
    Require(volume.Intersects({}), "Missing bounds must fail open");
    Require(volume.Intersects(point({0, 65, -9})), "Retain off-screen casters above the cascade blend band");
    Require(volume.Intersects(point({0, 65, -30.45f})), "Keep PCF neighbours at the far boundary");
    Require(volume.Intersects({{25, 0, -10}, {17, 1, 1}}), "Keep a building straddling a silhouette plane");
    for (glm::vec3 p : {glm::vec3(0, 0, -4), glm::vec3(0, 0, -50), glm::vec3(0, -40, -12), glm::vec3(23, 0, -12)}) {
        Require(IntersectsBounds(volume.light, point(p)), "Test caster must start inside the light frustum");
        Require(!volume.Intersects(point(p)), "Reject irrelevant casters inside the old orthographic box");
    }
    Require(!volume.Intersects(point({0, 120, -20})), "Keep the original light depth limit");
    // Sample the entire penumbra-facing silhouette, for oblique and axial lights.
    for (auto sun : {glm::vec3(0, 1, 0), glm::vec3(0, 0, -1), glm::vec3(1, -2, 3), glm::vec3(-4, 1, -2)}) {
        sun = glm::normalize(sun);
        const auto cascades = compute_csm_matrices(sun, view, glm::radians(90.f), 1.f, 0.1f, 1000.f, {}, 4096);
        for (int layer = 0; layer < 3; ++layer) {
            const float previous = layer ? cascades.cascadeSplits[layer - 1] : 0.0f;
            const float end = cascades.cascadeSplits[layer];
            const auto v = BuildDirectionalCasterVolume(cascades.lightVP[layer], view, projection,
                previous, end, 0.12f, 2.5f, 4096, {1279, 719});
            for (float depth : {previous * 0.88f, (previous + end) * 0.5f, end})
                for (float x : {-1.f, 0.f, 1.f}) for (float y : {-1.f, 0.f, 1.f})
                    for (float t : {0.f, 10.f, 1000.f}) {
                        const auto box = point(glm::vec3(x, y, -1) * depth + t * sun);
                        if (IntersectsBounds(v.light, box))
                            Require(v.Intersects(box), "Culling removed a caster on a receiver-to-light ray");
                    }
        }
    }
}
int main() {
    TestSolarLighting();
    TestAtmosphereClock();
    TestCycleSpeed();
    TestSkyCaptureThresholds();
    TestLinkedPointShadow();
    TestAtmosphereSun();
    TestDirectionalCasterVolume();
    TestIndoorCasterDepth();
    LightComponent sun;
    sun.type = LightType::Directional; sun.range = 0; sun.primaryDirectional = true;
    sun.direction = NormalizeLightDirection({0.5f, -1, 0.3f});
    const auto parent = glm::translate(glm::mat4(1), {100, 200, 300}) * glm::rotate(glm::mat4(1), 0.7f, glm::vec3(0, 1, 0));
    auto lighting = BuildSceneLighting({{42, "MainSun", parent, sun}});
    SameVector(glm::vec3(lighting.lights[0].position), -NormalizeLightDirection(glm::vec3(parent * glm::vec4(sun.direction, 0))),
        "direct lighting uses the transformed ray direction, never translation");
    const auto view = glm::lookAt(glm::vec3(0, 3, 10), glm::vec3(0), glm::vec3(0, 1, 0));
    auto frame = BuildDirectionalShadowFrame(lighting.directional, view, glm::radians(60.0f), 1.6f, 0.1f, 1000);
    SameVector(glm::vec3(frame.source.position), glm::vec3(lighting.lights[0].position), "illumination and CSM share exactly one direction");
    for (int cascade = 0; cascade < 3; ++cascade) {
        const auto projectedRay = frame.cascades.lightVP[cascade] * glm::vec4(glm::vec3(frame.source.position), 0);
        Near(projectedRay.x, 0, "toward-light direction is parallel to shadow projection depth");
        Near(projectedRay.y, 0, "toward-light direction has no shadow-plane displacement");
        Require(projectedRay.z < 0, "moving toward the light decreases shadow depth");
    }
    Finite(frame.cascades);
    const auto fit = [&](uint32_t layer, uint32_t portal = 0) {
        return BuildDirectionalShadowFrame(lighting.directional, view, glm::radians(60.0f), 1.6f,
            0.1f, 1000, layer, portal);
    };
    const auto small = fit(1024);
    for (const auto size : kShadowMapResolutions) {
        const auto main = fit(size);
        const auto portal = fit(size, 1024);
        const auto crossing = fit(size, 4096);
        Near(main.parameters.raster.w, 0, "main camera always samples the full layer");
        Near(portal.parameters.raster.w, size == 1024 ? 0.0f : 1024.0f / size, "portal UV scale uses physical size");
        Near(crossing.parameters.raster.w, 0, "portal transition cannot exceed its layer");
        for (int i = 0; i < 3; ++i) {
            Require(portal.cascades.lightVP[i] == small.cascades.lightVP[i], "portal snaps to its active texel grid");
            Require(crossing.cascades.lightVP[i] == main.cascades.lightVP[i], "crossing snaps to the main grid");
        }
    }
    Require(small.cascades.lightVP[0] != frame.cascades.lightVP[0], "changing resolution updates CSM snapping");
    std::puts("PASS physical shadow sizes, portal sampling and texel snapping");
    sun.direction = NormalizeLightDirection({-1, -1, 0.8f});
    const auto changed = BuildSceneLighting({{42, "MainSun", parent, sun}});
    const auto changedFrame = BuildDirectionalShadowFrame(changed.directional, view, glm::radians(60.0f), 1.6f, 0.1f, 1000);
    Require(glm::length(glm::vec3(changedFrame.source.position - frame.source.position)) > 0.2f,
        "editing sun direction immediately changes the illumination source");
    Require(changedFrame.cascades.lightVP[0] != frame.cascades.lightVP[0], "editing sun direction changes cascade matrices in the same frame");
    std::puts("PASS transformed sun direction and shadow projection agree before and after edits");

    std::vector<SceneLightCandidate> many;
    LightComponent fill;
    for (int i = 0; i < 30; ++i) many.push_back({uint64_t(i + 1), "fill", glm::mat4(1), fill});
    many.push_back({100, "MainSun", parent, sun});
    auto otherSun = sun; otherSun.primaryDirectional = false;
    many.push_back({101, "SecondarySun", glm::mat4(1), otherSun});
    auto budget = BuildSceneLighting(many);
    Require(budget.lights.size() == 16 && budget.directional.entityId == 100 && budget.lights[0].params.w == 1,
        "primary sun is retained when more than sixteen lights exist");
    auto secondary = BuildSceneLighting({many.back(), many[many.size()-2]});
    Require(secondary.lights[0].params.w == 1 && secondary.lights[1].params.w == 0, "secondary directional light never shares primary shadows");
    auto spot = fill; spot.type = LightType::Spot;
    auto spots = BuildSceneLighting({{1,"first",glm::mat4(1),spot},{2,"second",glm::mat4(1),spot}});
    Require(spots.lights[0].params.w == 2 && spots.lights[1].params.w == 0, "spot shadow assignment is explicit");
    many[1].light = spot;
    many.push_back({102, "headlight", parent, spot});
    const auto ordinaryVolumeLights = BuildSceneLighting(many);
    const auto restrictedVolumeLights = BuildSceneLighting(many, 102);
    Require(ordinaryVolumeLights.LightMask(102) == 0 && restrictedVolumeLights.LightMask(102) == (1u << 15),
        "the required headlight keeps its exact GPU index even when the ordinary light budget is full");
    Require(restrictedVolumeLights.LightMask(2) == (1u << 2) && restrictedVolumeLights.lights[2].params.w == 2 &&
        restrictedVolumeLights.lights.back().params.w == 0,
        "reserving the headlight does not give it another spotlight's shadow");
    auto disabled = sun; disabled.castsShadows = false;
    auto off = BuildSceneLighting({{42,"MainSun",parent,disabled}});
    auto offFrame = BuildDirectionalShadowFrame(off.directional, view, glm::radians(60.0f), 1, 0.1f, 1000);
    Require(off.lights[0].params.w == 0 && offFrame.parameters.raster.z == 0 && offFrame.cascades.cascadeSplits.z == 0,
        "disabling sun shadows removes sampling and shadow projection");
    Require(BuildSceneLighting({{42,"MainSun",parent,sun,false}}).directional.entityId == 0, "hidden sun has no fixed shadow fallback");
    std::puts("PASS stable primary selection, GPU budget and explicit shadow ownership");

    sun.shadow.firstSplit = 8; sun.shadow.secondSplit = 30; sun.shadow.distance = 200;
    sun.shadow.receiverBias = 0.002f; sun.shadow.filterRadius = 4; sun.shadow.blendFraction = 0;
    sun.shadow.strength = 0.4f; sun.shadow.constantBias = 2; sun.shadow.slopeBias = 3;
    lighting = BuildSceneLighting({{42,"MainSun",parent,sun}});
    frame = BuildDirectionalShadowFrame(lighting.directional, view, glm::radians(60.0f), 1, 0.1f, 100);
    Near(frame.cascades.cascadeSplits.x, 8, "first split uses authored setting");
    Near(frame.cascades.cascadeSplits.y, 30, "second split uses authored setting");
    Near(frame.cascades.cascadeSplits.z, 100, "shadow distance respects actual far clip");
    Near(frame.parameters.sampling.x, 0.002f, "receiver bias reaches GPU parameters");
    Near(frame.parameters.sampling.w, 0.4f, "shadow strength reaches GPU parameters");
    Near(frame.parameters.raster.y, 3, "raster slope bias reaches GPU parameters");
    auto clipped = BuildDirectionalShadowFrame(lighting.directional, view, glm::radians(60.0f), 1, 90, 100);
    Require(clipped.cascades.cascadeSplits.x > 90 && clipped.cascades.cascadeSplits.x < clipped.cascades.cascadeSplits.y,
        "large camera near plane cannot invert cascade intervals");
    Finite(clipped.cascades);
    auto narrow = BuildDirectionalShadowFrame(lighting.directional, view, glm::radians(60.0f), 1, 100, std::nextafter(100.0f, 200.0f));
    Finite(narrow.cascades);
    Require(narrow.parameters.raster.z == 0, "unrepresentable cascade intervals are safely disabled");
    std::puts("PASS authored cascade/filter/depth controls and clipping safety");

    const auto saved = SerializeLight(sun);
    Require(SerializeLight(DeserializeLight(saved)) == saved, "light and all shadow parameters round trip");
    auto legacy = saved; legacy.erase("shadow"); legacy.erase("castsShadows"); legacy.erase("primaryDirectional");
    Require(DeserializeLight(legacy).shadow.distance == 800, "legacy light documents retain shadow defaults");
    for (const auto& bad : {nlohmann::json{{"shadow",{{"distance",10},{"secondSplit",70}}}},
        nlohmann::json{{"direction",{0,0,0}}}, nlohmann::json{{"castsShadows","yes"}},
        nlohmann::json{{"shadow",{{"receiverBias",-1}}}}}) {
        auto invalid = saved; invalid.update(bad);
        bool rejected = false;
        try { (void)DeserializeLight(invalid); } catch (const std::exception&) { rejected = true; }
        Require(rejected, "bad light/shadow settings fail before scene mutation");
    }
    nlohmann::json snapshot{{"Entities", {{{"Name","MainSun"},{"Position",{0,0,0}},{"Rotation",{0,0,0}},
        {"Scale",{1,1,1}},{"Light",saved},{"Visible",true}}}}};
    ValidateSceneSnapshot(snapshot);
    std::puts("PASS native/generic serialization compatibility and atomic invalid-setting rejection");
}
