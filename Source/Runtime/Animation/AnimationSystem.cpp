#include "AnimationSystem.hpp"
#include "../Event/EventSystem.hpp"
#include "../Scene/SceneHierarchy.hpp"
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtx/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

const std::vector<glm::mat4>& SkinComponent::Palette() const {
    if (instance && skinIndex >= 0 && size_t(skinIndex) < instance->palettes.size())
        return instance->palettes[skinIndex];
    return boneMatrices;
}

namespace engine {

SkeletonAsset::SkeletonAsset(const EngineModel& model)
    : nodes(model.nodes), clips(model.animations), skins(model.skins), rest(nodes.size()) {
    std::vector<std::vector<int>> children(nodes.size());
    parentFirst.reserve(nodes.size());
    for (int i = 0; i < int(nodes.size()); ++i) {
        const auto& node = nodes[i];
        if (!node.name.empty()) nodeByName.try_emplace(node.name, i);
        if (node.parentIndex == -1) parentFirst.push_back(i);
        else if (Valid(node.parentIndex)) children[node.parentIndex].push_back(i);
        else throw std::runtime_error("Invalid skeleton parent");
        auto& local = rest[i];
        if (node.authoredPose) {
            local = *node.authoredPose;
            continue;
        }
        glm::vec3 skew;
        glm::vec4 perspective;
        if (!glm::decompose(node.localTransform, local.scale, local.rotation, local.translation, skew, perspective))
            throw std::runtime_error("Non-decomposable skeleton transform: " + node.name);
        local.rotation = glm::normalize(local.rotation);
    }
    for (size_t i = 0; i < parentFirst.size(); ++i) {
        const auto& next = children[parentFirst[i]];
        parentFirst.insert(parentFirst.end(), next.begin(), next.end());
    }
    if (parentFirst.size() != nodes.size()) throw std::runtime_error("Cyclic skeleton hierarchy");
    for (auto& skin : skins) {
        if (skin.joints.empty() || (!skin.inverseBindMatrices.empty() && skin.inverseBindMatrices.size() != skin.joints.size()))
            throw std::runtime_error("Invalid skin joint/bind matrix count");
        for (int joint : skin.joints)
            if (!Valid(joint)) throw std::runtime_error("Invalid skin joint");
        if (skin.inverseBindMatrices.empty())
            skin.inverseBindMatrices.resize(skin.joints.size(), glm::mat4(1));
    }
}

SkeletonInstance::SkeletonInstance(std::shared_ptr<const SkeletonAsset> resource)
    : asset(std::move(resource)), globals(asset->nodes.size()), palettes(asset->skins.size()) {
    animator.animIndex = asset->clips.empty() ? -1 : 0;
    animator.playing = !asset->clips.empty();
    for (size_t i = 0; i < palettes.size(); ++i) palettes[i].resize(asset->skins[i].joints.size());
    AnimationSystem::EvaluatePreview(*this, glm::mat4(1));
}

namespace {

void Forward(SkeletonInstance& rig) {
    for (int i : rig.asset->parentFirst) {
        const auto& pose = rig.pose[i];
        const auto local = glm::scale(glm::translate(glm::mat4(1), pose.translation)
            * glm::mat4_cast(pose.rotation), pose.scale);
        const int parent = rig.asset->nodes[i].parentIndex;
        rig.globals[i] = parent < 0 ? local : rig.globals[parent] * local;
    }
}

void RotateToward(SkeletonInstance& rig, int node, glm::vec3 from, glm::vec3 to) {
    if (glm::dot(from, from) < 1e-12f || glm::dot(to, to) < 1e-12f) return;
    const glm::quat delta = glm::rotation(glm::normalize(from), glm::normalize(to));
    glm::quat parentRotation(1, 0, 0, 0);
    for (int p = rig.asset->nodes[node].parentIndex; p >= 0; p = rig.asset->nodes[p].parentIndex)
        parentRotation = rig.pose[p].rotation * parentRotation;
    auto& r = rig.pose[node].rotation;
    r = glm::normalize(glm::inverse(parentRotation) * delta * parentRotation * r);
}

// Solve in model space, then blend local rotations. Rebuild FK before the
// next chain so overlapping chains see the result in authoring order.
void Solve(SkeletonInstance& rig, const TwoBoneIK& chain, const glm::mat4& world) {
    const auto& asset = *rig.asset;
    const int a = chain.root, b = chain.mid, c = chain.end;
    if (!chain.enabled || !(chain.weight > 0) || !asset.Valid(a) || !asset.Valid(b) || !asset.Valid(c) ||
        asset.nodes[b].parentIndex != a || asset.nodes[c].parentIndex != b) return;
    glm::vec3 target = chain.target, pole = chain.pole;
    if (chain.worldSpace) {
        if (!scene_hierarchy::Invertible(world)) return;
        const auto inv = glm::inverse(world);
        target = glm::vec3(inv * glm::vec4(target, 1));
        pole = glm::vec3(inv * glm::vec4(pole, 1));
    }
    const float weight = std::min(1.f, chain.weight);
    const auto oldA = rig.pose[a], oldB = rig.pose[b], oldC = rig.pose[c];
    const auto position = [&](int i) { return glm::vec3(rig.globals[i][3]); };
    const glm::vec3 root = position(a);
    const float distance = glm::length(target - root);
    float upper = glm::length(position(b) - root);
    float lower = glm::length(position(c) - position(b));
    if (!(upper > 1e-6f && lower > 1e-6f) || !std::isfinite(distance)) return;
    if (chain.stretch && distance > upper + lower) {
        const float factor = distance / (upper + lower);
        rig.pose[b].translation *= factor;
        rig.pose[c].translation *= factor;
        upper *= factor;
        lower *= factor;
        Forward(rig);
    }
    const float margin = std::min(.001f, .01f * std::min(upper, lower));
    const float reach = glm::clamp(distance, std::abs(upper - lower) + margin, upper + lower - margin);
    const float cosine = glm::clamp((upper * upper + reach * reach - lower * lower) / (2 * upper * reach), -1.f, 1.f);
    const auto direction = distance > 1e-6f ? (target - root) / distance : glm::vec3(0, 1, 0);
    glm::vec3 bend = pole - root;
    bend -= glm::dot(bend, direction) * direction;
    if (glm::dot(bend, bend) < 1e-8f)
        bend = glm::cross(direction, std::abs(direction.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0));
    const auto joint = upper * (cosine * direction + std::sqrt(1 - cosine * cosine) * glm::normalize(bend));
    RotateToward(rig, a, position(b) - root, joint);
    Forward(rig);
    RotateToward(rig, b, position(c) - position(b), target - position(b));
    if (weight < 1.f) {
        rig.pose[a].rotation = glm::normalize(glm::slerp(oldA.rotation, rig.pose[a].rotation, weight));
        rig.pose[b].rotation = glm::normalize(glm::slerp(oldB.rotation, rig.pose[b].rotation, weight));
        rig.pose[b].translation = glm::mix(oldB.translation, rig.pose[b].translation, weight);
        rig.pose[c].translation = glm::mix(oldC.translation, rig.pose[c].translation, weight);
    }
    Forward(rig);
}

void FinishPose(SkeletonInstance& rig, const glm::mat4& world, const RiderIKComponent* rider) {
    const auto& asset = *rig.asset;
    if (rider && rider->leanAngleDeg != 0) {
        auto lean = glm::angleAxis(glm::radians(rider->leanAngleDeg / 3.f), glm::vec3(1, 0, 0));
        for (auto name : {"Spine", "Spine1", "Spine2"}) {
            const int i = asset.FindNode(name);
            if (i >= 0) rig.pose[i].rotation = glm::normalize(rig.pose[i].rotation * lean);
        }
    }
    Forward(rig);
    if (rider) for (const auto& c : rider->chains) {
        if (!c.enabled) continue;
        TwoBoneIK chain{asset.FindNode(c.rootBone), asset.FindNode(c.midBone), asset.FindNode(c.endBone),
            c.worldTarget, c.worldPole};
        chain.worldSpace = chain.stretch = true;
        Solve(rig, chain, world);
    }
    for (const auto& chain : rig.chains) Solve(rig, chain, world);
    if (rig.poseModifier) {
        rig.poseModifier(rig, world);
        Forward(rig);
    }
    for (const auto& limit : rig.constraints) {
        if (!limit.enabled || !asset.Valid(limit.node)) continue;
        auto& rotation = rig.pose[limit.node].rotation;
        const auto& rest = asset.rest[limit.node].rotation;
        const auto angles = glm::degrees(glm::eulerAngles(glm::inverse(rest) * rotation));
        const auto clamped = glm::clamp(angles, limit.minDegrees, limit.maxDegrees);
        if (clamped != angles) rotation = glm::normalize(rest * glm::quat(glm::radians(clamped)));
    }
    if (!rig.constraints.empty()) Forward(rig);
    for (size_t s = 0; s < asset.skins.size(); ++s) {
        const auto& skin = asset.skins[s];
        for (size_t j = 0; j < skin.joints.size(); ++j)
            rig.palettes[s][j] = rig.globals[skin.joints[j]] * skin.inverseBindMatrices[j];
    }
}

// Convert root motion from the source node's parent frame into model
// space. Rotate about the animated pivot, not an arbitrary mesh origin.
glm::mat4 ModelMotion(SkeletonInstance& rig) {
    const auto& a = rig.animator;
    const auto& asset = *rig.asset;
    if (!asset.Valid(a.rootMotionNode)) return glm::mat4(1);
    auto delta = a.rootDelta;
    auto rotation = a.rootRotationDelta;
    auto pivot = rig.pose[a.rootMotionNode].translation;
    for (int p = asset.nodes[a.rootMotionNode].parentIndex; p >= 0; p = asset.nodes[p].parentIndex) {
        const auto& t = rig.pose[p];
        delta = t.rotation * (t.scale * delta);
        pivot = t.translation + t.rotation * (t.scale * pivot);
        rotation = t.rotation * rotation * glm::inverse(t.rotation);
    }
    const auto previous = rig.motionBasis;
    rig.motionBasis = glm::normalize(rotation * previous);
    delta = glm::conjugate(previous) * delta;
    auto result = glm::mat4_cast(glm::normalize(glm::conjugate(previous) * rig.motionBasis));
    result[3] = glm::vec4(delta + pivot - glm::mat3(result) * pivot, 1.f);
    return result;
}

} // namespace

void AnimationSystem::RefreshGlobals(SkeletonInstance& instance) {
    Forward(instance);
}

void AnimationSystem::SolveChain(SkeletonInstance& instance, const TwoBoneIK& chain, const glm::mat4& world) {
    Solve(instance, chain, world);
}

void AnimationSystem::EvaluatePreview(SkeletonInstance& instance, const glm::mat4& world) {
    auto& player = instance.preview ? *instance.preview : instance.animator;
    EvaluateAnimator(player, instance.asset->clips, instance.asset->rest, 0, instance.pose);
    FinishPose(instance, world, nullptr);
}

void AnimationSystem::Step(float dt, bool editing) {
    if (!mSceneManager) return;
    auto& world = mSceneManager->get_world();
    struct Actor {
        flecs::entity owner;
        std::shared_ptr<SkeletonInstance> instance;
        std::vector<flecs::entity> movingParts;
    };
    std::vector<Actor> actors;
    std::unordered_map<SkeletonInstance*, size_t> indices;
    world.each([&](flecs::entity e, const SkinComponent& skin) {
        if (!skin.instance) return;
        const auto [it, inserted] = indices.emplace(skin.instance.get(), actors.size());
        if (inserted) actors.push_back({e, skin.instance, {}});
        auto& actor = actors[it->second];
        if (e.has<AnimatorComponent>()) actor.owner = e;
        if (!editing && skin.instance->animator.rootMotionNode >= 0) actor.movingParts.push_back(e);
    });
    bool moved = false;
    for (auto& [owner, instance, parts] : actors) {
        // Also recover after direct Flecs destruction outside SceneManager.
        if (!owner.has<AnimatorComponent>()) owner.set<AnimatorComponent>({instance});
        auto& rig = *instance;
        auto& player = editing && rig.preview ? *rig.preview : rig.animator;
        const bool advancing = !editing || (rig.preview && rig.previewPlaying);
        EvaluateAnimator(player, rig.asset->clips, rig.asset->rest, advancing ? dt : 0.f, rig.pose);
        if (editing || parts.empty() ||
            (player.rootDelta == glm::vec3(0) && player.rootRotationDelta == glm::quat(1,0,0,0))) continue;
        std::optional<glm::mat4> motion;
        for (auto part : parts) {
            if (!part.has<LocalTransform>() || part.has<RiderBinding>() || part.has<PhysicsBody>()) continue;
            bool inherited = false;
            for (auto p = part.parent(); IsEntityAlive(p); p = p.parent()) {
                if (p.has<SkinComponent>() && p.get<SkinComponent>().instance == instance) {
                    inherited = true;
                    break;
                }
            }
            if (inherited) continue;
            if (!motion) motion = ModelMotion(rig);
            part.set<LocalTransform>({part.get<LocalTransform>().matrix * *motion});
            moved = true;
        }
    }
    if (moved) mSceneManager->RefreshTransforms();
    for (const auto& [owner, instance, parts] : actors) {
        const auto transform = owner.has<WorldTransform>() ? owner.get<WorldTransform>().matrix : glm::mat4(1);
        FinishPose(*instance, transform, owner.try_get<RiderIKComponent>());
        // Queue after traversal. A callback may destroy the actor or change scenes.
        if (!editing && mEvents) for (const auto& name : instance->animator.firedEvents)
            mEvents->QueueEvent(std::make_unique<AnimationMarkerEvent>(owner.id(), name));
    }
}

} // namespace engine
