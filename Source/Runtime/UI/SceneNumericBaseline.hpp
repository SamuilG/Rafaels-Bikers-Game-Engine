#pragma once

#include "../AudioSystem/AudioSystem.hpp"
#include "../Particle/ParticleSystem.hpp"
#include "../Renderer/RenderSystem.hpp"
#include "../Renderer/RenderUtilities/light.hpp"
#include "../Scene/GameCameraEntity.hpp"
#include "../Scene/MaterialInstance.hpp"
#include "../Scene/PortalShardEmitter.hpp"
#include "../Scene/SceneManager.hpp"
#include "../UserState/EditorState.hpp"
#include "../UserState/RenderSettings.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace engine::scene_numeric_baseline {

struct EntityValues {
    glm::mat4 transform{1.0f};
    std::optional<LightComponent> light;
    std::optional<MaterialInstance> material;
    std::optional<CameraSettings> camera;
    std::optional<PortalShardEmitter> portalShard;
};

struct ParticleValues {
    ParticleConfig config;
    std::uint32_t count;
};

struct SoundValues {
    float volume;
    float pitch;
};

struct AudioValues {
    float masterVolume;
    std::unordered_map<std::string, SoundValues> sounds;
};

namespace detail {

struct Checkpoint {
    ecs_world_t* world = nullptr;
    const AudioSystem* audioOwner = nullptr;
    std::optional<RenderSettings> render;
    std::optional<EditorState> editor;
    std::optional<AudioValues> audio;
    std::unordered_map<flecs::entity_t, EntityValues> entities;
    std::unordered_map<const ParticleSystem*, ParticleValues> particles;
};

inline Checkpoint& Saved() {
    static Checkpoint checkpoint;
    return checkpoint;
}

} // namespace detail

inline void Reset() {
    detail::Saved() = {};
}

inline void Capture(SceneManager* scene, RenderSystem* renderer, const EditorState* editor = nullptr) {
    if (renderer && renderer->IsEditorPlaying()) return;

    auto& saved = detail::Saved();
    if (scene) {
        auto& world = scene->get_world();
        saved.world = world.c_ptr();
        saved.entities.clear();
        world.each([&](flecs::entity entity, const LocalTransform& local) {
            if (entity.name() == "Preview_Object") return;

            EntityValues values;
            values.transform = local.matrix;
            if (entity.has<GameCameraComponent>()) {
                const auto& camera = entity.get<GameCameraComponent>();
                values.transform = camera.freeTransform;
                values.camera = camera.settings;
            }
            if (entity.has<LightComponent>()) values.light = entity.get<LightComponent>();
            if (entity.has<MaterialComponent>()) values.material = entity.get<MaterialComponent>().instance;
            if (entity.has<PortalShardEmitter>()) values.portalShard = entity.get<PortalShardEmitter>();
            saved.entities.emplace(entity.id(), std::move(values));
        });
    }

    if (renderer) {
        saved.render = renderer->GetSaveRenderSettings();
        saved.particles.clear();
        for (const auto& particle : renderer->GetParticles())
            saved.particles.emplace(particle.get(), ParticleValues{particle->config, particle->count()});

        const auto* audio = renderer->GetAudioSystem();
        saved.audioOwner = audio;
        saved.audio.reset();
        if (audio) {
            saved.audio = AudioValues{audio->GetMasterVolume(), {}};
            for (const auto& name : audio->GetSoundNames())
                saved.audio->sounds.emplace(name, SoundValues{audio->GetVolume(name), audio->GetPitch(name)});
        }
    }

    if (editor) saved.editor = *editor;
}

inline const RenderSettings* Render() {
    const auto& render = detail::Saved().render;
    return render ? &*render : nullptr;
}

inline const EditorState* Editor() {
    const auto& editor = detail::Saved().editor;
    return editor ? &*editor : nullptr;
}

inline const EntityValues* Entity(flecs::entity entity) {
    const auto& saved = detail::Saved();
    if (!entity.id() || entity.world().c_ptr() != saved.world) return nullptr;
    const auto found = saved.entities.find(entity.id());
    return found == saved.entities.end() ? nullptr : &found->second;
}

inline const ParticleValues* Particle(const ParticleSystem& particle) {
    const auto& saved = detail::Saved().particles;
    const auto found = saved.find(&particle);
    return found == saved.end() ? nullptr : &found->second;
}

// Capacity changes reinitialize an existing emitter. Deleting it ends its identity.
inline void ForgetParticle(const ParticleSystem& particle) {
    detail::Saved().particles.erase(&particle);
}

inline const AudioValues* Audio(const AudioSystem* audio) {
    const auto& saved = detail::Saved();
    return audio && audio == saved.audioOwner && saved.audio ? &*saved.audio : nullptr;
}

} // namespace engine::scene_numeric_baseline
