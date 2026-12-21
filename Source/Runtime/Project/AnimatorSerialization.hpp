#pragma once

#include "../Animation/Skeleton.hpp"
#include "ThirdParty/json/json.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace engine {

// One authoring record per model import. All clip and node indices are local
// to that GLB. Mesh parts, runtime clocks, events in flight and previews have
// no independent serialized playback state.
struct SceneAnimation {
    Animator animator;
    std::vector<TwoBoneIK> chains;
    std::vector<BoneConstraint> constraints;
};

inline nlohmann::json SerializeSceneAnimation(const Animator& a,
    const std::vector<TwoBoneIK>& chains, const std::vector<BoneConstraint>& constraints) {
    using Json = nlohmann::json;
    const auto vec = [](const glm::vec3& v) { return Json::array({v.x, v.y, v.z}); };
    Json value{{"animIndex", a.animIndex}, {"playing", a.playing}, {"looping", a.looping},
        {"speed", a.speed}, {"rootMotionNode", a.rootMotionNode}, {"extractRootRotation", a.extractRootRotation},
        {"currentState", a.currentState},
        {"parameters", a.parameters}, {"states", Json::array()}, {"transitions", Json::array()},
        {"events", Json::array()}, {"chains", Json::array()}, {"constraints", Json::array()}};
    for (const auto& state : a.states) {
        Json tree = Json::array();
        for (const auto& point : state.blendTree)
            tree.push_back({{"threshold", point.threshold}, {"animIndex", point.animIndex}});
        value["states"].push_back({{"name", state.name}, {"animIndex", state.animIndex},
            {"looping", state.looping}, {"blendParameter", state.blendParameter}, {"blendTree", std::move(tree)}});
    }
    for (const auto& transition : a.transitions) {
        Json conditions = Json::array();
        for (const auto& c : transition.conditions)
            conditions.push_back({{"parameter", c.parameter}, {"comparison", static_cast<int>(c.comparison)}, {"value", c.value}});
        value["transitions"].push_back({{"from", transition.from}, {"to", transition.to},
            {"fadeSeconds", transition.fadeSeconds}, {"conditions", std::move(conditions)}});
    }
    for (const auto& event : a.events)
        value["events"].push_back({{"animIndex", event.animIndex}, {"time", event.time}, {"name", event.name}});
    for (const auto& c : chains)
        value["chains"].push_back({{"root", c.root}, {"mid", c.mid}, {"end", c.end}, {"target", vec(c.target)},
            {"pole", vec(c.pole)}, {"weight", c.weight}, {"stretch", c.stretch}, {"worldSpace", c.worldSpace},
            {"enabled", c.enabled}});
    for (const auto& c : constraints)
        value["constraints"].push_back({{"node", c.node}, {"minDegrees", vec(c.minDegrees)},
            {"maxDegrees", vec(c.maxDegrees)}, {"enabled", c.enabled}});
    return value;
}

// This pass is also used by the standalone project reader, before any model
// resources, GPU objects or world have been created.
inline SceneAnimation DeserializeSceneAnimation(const nlohmann::json& value) {
    using Json = nlohmann::json;
    const auto number = [](const Json& v, double low = -std::numeric_limits<float>::max(),
                           double high = std::numeric_limits<float>::max()) {
        if (!v.is_number()) throw std::runtime_error("Expected an animation number.");
        const double n = v.get<double>();
        if (!std::isfinite(n) || n < low || n > high)
            throw std::runtime_error("Animation number is out of range.");
        return static_cast<float>(n);
    };
    const auto index = [](const Json& v, bool optional = false, int maximum = std::numeric_limits<int>::max()) {
        if (!v.is_number_integer() || v.get<double>() < (optional ? -1 : 0) || v.get<double>() > maximum)
            throw std::runtime_error("Invalid animation index or comparison.");
        return v.get<int>();
    };
    const auto text = [](const Json& v, bool optional = false) {
        const auto& s = v.get_ref<const std::string&>();
        if ((!optional && s.empty()) || s.size() > 1024 || s.find('\0') != std::string::npos)
            throw std::runtime_error("Invalid animation name.");
        return s;
    };
    const auto vector = [&](const Json& v, float limit) {
        if (!v.is_array() || v.size() != 3) throw std::runtime_error("Expected three animation vector components.");
        return glm::vec3(number(v[0], -limit, limit), number(v[1], -limit, limit), number(v[2], -limit, limit));
    };
    std::size_t remaining = 100000;
    const auto list = [&](const Json& parent, const char* key) -> const Json& {
        const auto& v = parent.at(key);
        if (!v.is_array() || v.size() > remaining)
            throw std::runtime_error(std::string("Expected a bounded animation array for ") + key);
        remaining -= v.size();
        return v;
    };

    SceneAnimation result;
    auto& a = result.animator;
    a.animIndex = index(value.at("animIndex"), true);
    a.playing = value.at("playing").get<bool>();
    a.looping = value.at("looping").get<bool>();
    a.speed = number(value.at("speed"));
    a.rootMotionNode = index(value.at("rootMotionNode"), true);
    a.extractRootRotation = value.value("extractRootRotation", false);
    if (a.extractRootRotation && a.rootMotionNode < 0)
        throw std::runtime_error("Extracting root rotation requires a root motion node.");
    a.currentState = text(value.at("currentState"), true);
    const auto& parameters = value.at("parameters");
    if (!parameters.is_object() || parameters.size() > remaining)
        throw std::runtime_error("Expected a bounded animation parameter map.");
    remaining -= parameters.size();
    for (auto it = parameters.begin(); it != parameters.end(); ++it)
        a.parameters.emplace(text(it.key()), number(it.value()));
    const auto parameter = [&](const Json& v) {
        auto name = text(v);
        if (!a.parameters.contains(name)) throw std::runtime_error("Unknown animation parameter " + name);
        return name;
    };

    std::unordered_set<std::string> names;
    for (const auto& s : list(value, "states")) {
        auto& state = a.states.emplace_back();
        state.name = text(s.at("name"));
        if (!names.insert(state.name).second) throw std::runtime_error("Duplicate animation state " + state.name);
        const auto& tree = list(s, "blendTree");
        state.animIndex = index(s.at("animIndex"), !tree.empty());
        state.looping = s.at("looping").get<bool>();
        state.blendParameter = tree.empty() ? text(s.at("blendParameter"), true) : parameter(s.at("blendParameter"));
        for (const auto& p : tree) {
            const auto threshold = number(p.at("threshold"));
            if (!state.blendTree.empty() && threshold <= state.blendTree.back().threshold)
                throw std::runtime_error("Blend thresholds must increase in state " + state.name);
            state.blendTree.push_back({threshold, index(p.at("animIndex"))});
        }
    }
    if (!a.currentState.empty() && !names.contains(a.currentState))
        throw std::runtime_error("Missing animation state " + a.currentState);
    for (const auto& t : list(value, "transitions")) {
        auto& transition = a.transitions.emplace_back();
        transition.from = text(t.at("from"));
        transition.to = text(t.at("to"));
        if (!names.contains(transition.from) || !names.contains(transition.to))
            throw std::runtime_error("Animation transition refers to an unknown state.");
        transition.fadeSeconds = number(t.at("fadeSeconds"), 0);
        for (const auto& c : list(t, "conditions")) {
            const int op = index(c.at("comparison"), false, static_cast<int>(AnimatorCompare::Greater));
            transition.conditions.push_back({parameter(c.at("parameter")), static_cast<AnimatorCompare>(op), number(c.at("value"))});
        }
    }
    for (const auto& e : list(value, "events"))
        a.events.push_back({index(e.at("animIndex")), number(e.at("time"), 0), text(e.at("name"))});
    for (const auto& v : list(value, "chains")) {
        auto& c = result.chains.emplace_back();
        c.enabled = v.at("enabled").get<bool>();
        c.root = index(v.at("root"), !c.enabled);
        c.mid = index(v.at("mid"), !c.enabled);
        c.end = index(v.at("end"), !c.enabled);
        if (c.enabled && (c.root == c.mid || c.root == c.end || c.mid == c.end))
            throw std::runtime_error("An IK chain needs three distinct nodes.");
        c.target = vector(v.at("target"), 100000000.f);
        c.pole = vector(v.at("pole"), 100000000.f);
        c.weight = number(v.at("weight"), 0, 1);
        c.stretch = v.at("stretch").get<bool>();
        c.worldSpace = v.at("worldSpace").get<bool>();
    }
    for (const auto& v : list(value, "constraints")) {
        auto& c = result.constraints.emplace_back();
        c.enabled = v.at("enabled").get<bool>();
        c.node = index(v.at("node"), !c.enabled);
        c.minDegrees = vector(v.at("minDegrees"), 180);
        c.maxDegrees = vector(v.at("maxDegrees"), 180);
        if (glm::any(glm::greaterThan(c.minDegrees, c.maxDegrees)))
            throw std::runtime_error("Bone rotation minimum exceeds maximum.");
    }
    return result;
}

// Validate against the actual GLB both on save and in resource preflight.
inline void ValidateSceneAnimationBindings(const Animator& a, const std::vector<TwoBoneIK>& chains,
    const std::vector<BoneConstraint>& constraints, const std::vector<EngineNode>& nodes,
    const std::vector<EngineAnimation>& clips) {
    const auto check = [](int index, std::size_t size, const char* type, bool optional = false) {
        if (optional && index == -1) return;
        if (index < 0 || static_cast<std::size_t>(index) >= size)
            throw std::runtime_error(std::string("Missing animation ") + type + " " + std::to_string(index));
    };
    check(a.animIndex, clips.size(), "clip", true);
    check(a.rootMotionNode, nodes.size(), "root motion node", true);
    for (const auto& state : a.states) {
        check(state.animIndex, clips.size(), "state clip", !state.blendTree.empty());
        for (const auto& point : state.blendTree) check(point.animIndex, clips.size(), "blend clip");
    }
    for (const auto& event : a.events) {
        check(event.animIndex, clips.size(), "event clip");
        if (event.time > clips[event.animIndex].duration)
            throw std::runtime_error("Animation event outside clip duration: " + event.name);
    }
    for (const auto& c : chains) {
        for (int node : {c.root, c.mid, c.end}) check(node, nodes.size(), "IK node", !c.enabled);
        if (c.enabled && (nodes[c.mid].parentIndex != c.root || nodes[c.end].parentIndex != c.mid))
            throw std::runtime_error("IK nodes must form a direct parent-child chain.");
    }
    for (const auto& c : constraints) check(c.node, nodes.size(), "constraint node", !c.enabled);
}
} // namespace engine
