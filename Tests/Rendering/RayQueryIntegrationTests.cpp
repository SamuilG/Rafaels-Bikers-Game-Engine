#include "Applications/ApplicationPaths.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Project/SceneDocument.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Scene/GameCameraEntity.hpp"
#include "Runtime/Scene/SceneAssetIdentity.hpp"
#include "Runtime/Scene/model_loader/stb_image_write.h"
#include "Runtime/UserState/UserState.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace engine;
namespace fs = std::filesystem;

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

#include "TexturePackingTests.inl"

void Check(VkResult value, const char* operation) {
    if (value != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": " + std::to_string(value));
}

struct Image {
    unsigned width, height;
    std::vector<uint8_t> pixels;
    bool srgb;
};

namespace engine {
// The production viewport only needs color and sampled usage. Opt this test's
// viewport into transfer source usage once the output resolution is stable.
struct RayQueryTestAccess {
    static auto LightingInputs(const RenderSystem& renderer) {
        return renderer.mRayQueryScene.LightingInputs();
    }

    static auto UploadEmitterTest(RenderSystem& renderer) {
        EngineModel model;
        model.materials.resize(3);
        for (auto& m : model.materials) {
            m.fromGltf = true;
            m.metallicFactor = 0;
        }
        model.materials[1].emissiveFactor = {0, 1, 0, 0};
        model.materials[1].imported.emissiveStrength = 8.f;
        model.materials[2].baseColorFactor = {0, 0, 0, 1};
        model.meshes.resize(3);
        auto quad = [&](uint32_t slot, float x, float halfSide) {
            auto& m = model.meshes[slot];
            m.materialIndex = slot;
            const auto first = static_cast<uint32_t>(m.positions.size());
            for (auto uv : {glm::vec2(-1,-1), glm::vec2(-1,1), glm::vec2(1,1), glm::vec2(1,-1)}) {
                m.positions.emplace_back(x + halfSide * uv.x, 0.f, halfSide * uv.y);
                m.normals.emplace_back(0, 1, 0);
                m.texcoords.push_back(.5f + .5f * uv);
                m.localAabbMin = glm::min(m.localAabbMin, m.positions.back());
                m.localAabbMax = glm::max(m.localAabbMax, m.positions.back());
            }
            for (auto index : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(first + index);
        };
        quad(0, 0.f, 6.f);
        // Disconnected light heads in one primitive, as in city imports.
        quad(1, -2.f, .11f);
        quad(1,  2.f, .11f);
        quad(2, 0.f, .65f);
        return renderer.UploadModelAsset("@runtime/ddgi-emitters", std::move(model));
    }

    // Color Room normally uploads 14 separate buffers. Triplicate its geometry
    // to exercise the real shared-page uploader, without adding any entities.
    static auto UploadSharedPage(RenderSystem& renderer, const ModelAsset& source) {
        const auto& meshes = source.model.meshes;
        Require(meshes.size() == 14, "Expected 14 Color Room meshes");
        EngineModel model;
        model.materials.resize(source.model.materials.size()); // Original entities retain their materials.
        for (int i = 0; i < 3; ++i) model.meshes.insert(model.meshes.end(), meshes.begin(), meshes.end());
        auto page = renderer.UploadModelAsset("@runtime/ray-query-page", std::move(model));
        const auto first = page->firstMesh;
        const auto address = [&](VkBuffer buffer) {
            const VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buffer};
            return vkGetBufferDeviceAddress(renderer.mWindow.device, &info);
        };
        const auto positions = renderer.mMeshPositions.at(first).buffer;
        const auto indices = renderer.mMeshIndices.at(first).buffer;
        const auto texcoords = renderer.mMeshTexCoords.at(first).buffer;
        const auto normals = renderer.mMeshNormals.at(first).buffer;
        for (size_t slot = first + 2 * meshes.size(); slot < first + 3 * meshes.size(); ++slot) {
            const auto& p = renderer.mMeshPositions.at(slot);
            const auto& i = renderer.mMeshIndices.at(slot);
            const auto& uv = renderer.mMeshTexCoords.at(slot);
            const auto& n = renderer.mMeshNormals.at(slot);
            const auto& geometry = renderer.mRayQueryGeometry.at(slot);
            Require(p.buffer == positions && i.buffer == indices && p.offset && i.offset &&
                geometry.positions == address(positions) + p.offset && geometry.indices == address(indices) + i.offset,
                "Expected nonzero offsets into shared vertex and index buffers");
            Require(uv.buffer == texcoords && uv.offset && geometry.texcoords == address(texcoords) + uv.offset,
                "DDGI UV lookup ignored a shared-page offset");
            Require(n.buffer == normals && n.offset && geometry.normals == address(normals) + n.offset,
                "Reflection normal lookup ignored a shared-page offset");
        }
        return page;
    }

    static void EnableCapture(RenderSystem& renderer) {
        renderer.WaitForGpuIdle();
        renderer.mFinalScene = create_offscreen_buffer(renderer.mWindow, renderer.mAllocator,
            renderer.mSceneOutputExtent, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, renderer.mWindow.swapchainFormat);
        const VkDescriptorImageInfo image{renderer.mDefaultSampler.handle, renderer.mFinalScene.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,
            renderer.m_sceneViewportTexId, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image};
        vkUpdateDescriptorSets(renderer.mWindow.device, 1, &write, 0, nullptr);
    }

    static std::vector<uint32_t> Read(const RenderSystem& renderer, bool depth) {
        const auto extent = depth ? renderer.mSceneExtent : renderer.mSceneOutputExtent;
        const auto& window = renderer.mWindow;
        const auto& allocator = renderer.mAllocator;
        const auto image = depth ? renderer.mDepthBuffer.image : renderer.mFinalScene.image;
        const VkImageAspectFlags aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        const auto layout = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const auto pixelCount = std::size_t(extent.width) * extent.height;
        Check(vkDeviceWaitIdle(window.device), "Wait for the viewport");
        auto readback = lut::create_buffer(allocator, 4 * pixelCount, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
        auto pool = lut::create_command_pool(window);
        auto command = lut::alloc_command_buffer(window, pool.handle);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Check(vkBeginCommandBuffer(command, &begin), "Begin the readback");
        const VkImageSubresourceRange range{aspect, 0, 1, 0, 1};
        lut::image_barrier(command, image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT,
            layout, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, range);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {aspect, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
        lut::buffer_barrier(command, readback.buffer, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        lut::image_barrier(command, image, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT, layout, range);
        Check(vkEndCommandBuffer(command), "End the readback");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        Check(vkQueueSubmit(window.graphicsQueue, 1, &submit, VK_NULL_HANDLE), "Submit the readback");
        Check(vkQueueWaitIdle(window.graphicsQueue), "Wait for readback memory");
        std::vector<uint32_t> words(pixelCount);
        void* mapped = nullptr;
        Check(vmaMapMemory(allocator.allocator, readback.allocation, &mapped), "Map the readback");
        Check(vmaInvalidateAllocation(allocator.allocator, readback.allocation, 0, VK_WHOLE_SIZE), "Invalidate the readback");
        std::memcpy(words.data(), mapped, 4 * pixelCount);
        vmaUnmapMemory(allocator.allocator, readback.allocation);
        return words;
    }

    static Image ReadViewport(const RenderSystem& renderer) {
        const auto extent = renderer.mSceneOutputExtent;
        const auto format = renderer.mWindow.swapchainFormat;
        const bool bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
        Require(bgra || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM, "Unsupported capture format");
        const auto words = Read(renderer, false);
        Image out{extent.width, extent.height, std::vector<uint8_t>(words.size() * 3),
            format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB};
        const auto* bytes = reinterpret_cast<const uint8_t*>(words.data());
        for (std::size_t pixel = 0; pixel < words.size(); ++pixel) {
            out.pixels[3 * pixel] = bytes[4 * pixel + (bgra ? 2 : 0)];
            out.pixels[3 * pixel + 1] = bytes[4 * pixel + 1];
            out.pixels[3 * pixel + 2] = bytes[4 * pixel + (bgra ? 0 : 2)];
        }
        return out;
    }
};
} // namespace engine

void Save(const Image& image, const fs::path& path) {
    std::ofstream file(path, std::ios::binary);
    const auto write = [](void* user, void* data, int size) {
        static_cast<std::ofstream*>(user)->write(static_cast<const char*>(data), size);
    };
    Require(stbi_write_png_to_func(write, &file, image.width, image.height, 3, image.pixels.data(),
        image.width * 3) && file.good(), "Write viewport capture");
}

// Compare independent D32 raster depth and query distances from the same frame.
// Reconstruct distance from the near plane, then use ray_query.comp's palette
// and its intermediate UNORM8 quantization. Ignore empty sky in the denominator.
double DepthAgreement(const RenderSystem& renderer, const Image& distance, const fs::path& reference) {
    static_assert(cfg::kDepthFormat == VK_FORMAT_D32_SFLOAT);
    const auto depth = RayQueryTestAccess::Read(renderer, true);
    Require(depth.size() * 3 == distance.pixels.size(), "Raster and trace resolutions differ");
    const auto& camera = renderer.RenderCameraState();
    const double n = camera.nearPlane, f = camera.farPlane;
    const double scale = std::tan(glm::radians(camera.cameraFov) * 0.5) / distance.height;
    Image raster = distance;
    size_t covered = 0, matched = 0;
    for (size_t i = 0; i < depth.size(); ++i) {
        const double z = std::bit_cast<float>(depth[i]);
        const double x = (2.0 * (i % distance.width) + 1.0 - distance.width) * scale;
        const double y = (2.0 * (i / distance.width) + 1.0 - distance.height) * scale;
        const double t = (n * f / (f - z * (f - n)) - n) * std::sqrt(1 + x*x + y*y);
        const double d = std::clamp(std::log2(1 + t) / 7, 0.0, 1.0);
        const glm::dvec3 rgb = z < 1 ? glm::mix(glm::dvec3(1, .82, .25), glm::dvec3(.04, .12, .65), d)
                                      : glm::dvec3(.005, .009, .015);
        bool matches = true;
        for (int c = 0; c < 3; ++c) {
            double value = std::round(rgb[c] * 255.0) / 255.0;
            if (distance.srgb) value = 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
            const auto expected = static_cast<uint8_t>(std::round(value * 255.0));
            raster.pixels[i*3 + c] = expected;
            if (std::abs(distance.pixels[i*3 + c] - expected) > 3) matches = false;
        }
        if (z < 1 || !matches) {
            ++covered;
            if (matches) ++matched;
        }
    }
    Save(raster, reference);
    Require(covered > depth.size() / 10, "Insufficient scene coverage");
    return double(matched) / covered;
}

// Fraction of pixels with a visible change in at least one channel.
double Difference(const Image& a, const Image& b) {
    Require(a.width == b.width && a.height == b.height, "Viewport size changed");
    size_t changed = 0;
    for (size_t i = 0; i < a.pixels.size(); i += 3) {
        if (std::abs(a.pixels[i] - b.pixels[i]) > 8 ||
            std::abs(a.pixels[i + 1] - b.pixels[i + 1]) > 8 ||
            std::abs(a.pixels[i + 2] - b.pixels[i + 2]) > 8) ++changed;
    }
    return double(changed) / (a.width * a.height);
}

bool HasPass(const FrameGraph& graph, const char* name) {
    return std::any_of(graph.passes.begin(), graph.passes.end(), [name](const auto& pass) { return pass.name == name; });
}

double MeanDelta(const Image& a, const Image& b) {
    Require(a.width == b.width && a.height == b.height, "Viewport size changed");
    double sum = 0;
    for (size_t i = 0; i < a.pixels.size(); ++i)
        sum += std::abs(a.pixels[i] - b.pixels[i]);
    return sum / a.pixels.size();
}

double MeanRgb(const Image& image) {
    double sum = 0;
    for (const auto value : image.pixels) sum += value;
    return sum / image.pixels.size();
}

void MeasureDdgi(const FrameGraph& graph, const DdgiStatus& status, const fs::path& path, auto& tick,
    const char* label = nullptr) {
    auto last = graph.frame;
    const bool sleeping = status.sleeping;
    std::ofstream csv(path);
    csv << "frame,placement_ms,trace_ms,integrate_ms,composite_ms,total_ms\n";
    std::vector<double> times;
    for (int i = 0; i < 64 && times.size() < 32; ++i) {
        tick();
        Require(!HasPass(graph, "Ray Query build TLAS"), "DDGI rebuilt the static TLAS");
        Require(status.sleeping == sleeping && (sleeping || status.statsReady) && !status.placementRays,
            "Static probe updates changed during timing");
        if (sleeping) {
            Require(!status.updated && !status.rayCount && !HasPass(graph, "DDGI placement") &&
                !HasPass(graph, "DDGI trace") && !HasPass(graph, "DDGI integrate") &&
                HasPass(graph, "DDGI composite") && !HasPass(graph, "SSGI ray trace"),
                "Sleeping probes reissued rays or lost their cached lighting");
        }
        if (graph.frame == last || graph.timingState != FrameGraph::TimingState::Ready) continue;
        last = graph.frame;
        double placement = 0, trace = 0, integrate = 0, composite = 0;
        for (const auto& pass : graph.passes) {
            if (pass.name == "DDGI placement") placement = pass.gpu.milliseconds.value_or(0);
            if (pass.name == "DDGI trace") trace = pass.gpu.milliseconds.value_or(0);
            if (pass.name == "DDGI integrate") integrate = pass.gpu.milliseconds.value_or(0);
            if (pass.name == "DDGI composite") composite = pass.gpu.milliseconds.value_or(0);
        }
        if (composite <= 0 || (!sleeping && (trace <= 0 || integrate <= 0))) continue;
        times.push_back(placement + trace + integrate + composite);
        csv << graph.frame << ',' << placement << ',' << trace << ',' << integrate << ',' << composite
            << ',' << times.back() << '\n';
    }
    if (!times.empty()) {
        std::sort(times.begin(), times.end());
        std::cout << (label ? label : sleeping ? "DDGI sleep" : status.nearCount ? "DDGI near" : "DDGI") << " passes 1280x720 n="
            << times.size() << " median_ms="
            << (times[(times.size() - 1) / 2] + times[times.size() / 2]) * 0.5
            << " p95_ms=" << times[(times.size() * 95 - 1) / 100] << std::endl;
    } else std::cout << "DDGI GPU timestamps unavailable" << std::endl;
}

struct DdgiViews { Image lit, indirect, late; };

DdgiViews CheckBounceModes(UserState& state, auto& capture) {
    auto& gi = state.render.ddgi;
    const auto original = gi;
    const auto& stats = state.capabilities.ddgi;
    // Equal frame counts after reset give all variants the same sample rotations.
    auto resetAndCapture = [&](const char* name) {
        ++state.editor.ddgiResetSequence;
        return capture(name, 8u);
    };
    gi.indirectOnly = false;
    gi.relocation = gi.classification = gi.multiBounce = false;
    resetAndCapture("phase2-lit");
    gi.indirectOnly = true;
    const auto phase2 = resetAndCapture("phase2");
    Require(stats.statsReady && !stats.relocated && !stats.inactive &&
        stats.rayCount == stats.updated * gi.raysPerProbe, "Phase 2 did not restore the full probe budget");
    gi.relocation = gi.classification = true;
    const auto single = resetAndCapture("single");
    gi.multiBounce = true;
    gi.feedback = 0;
    const auto zero = resetAndCapture("feedback-zero");
    Require(MeanDelta(zero, single) < 0.1, "Zero feedback changed the single-bounce result");
    gi.feedback = original.feedback;
    auto bounce = resetAndCapture("bounce");
    const auto settled = capture("converged", 12u);
    auto late = capture("late", 12u);
    const auto gain = MeanRgb(bounce) - MeanRgb(single);
    const auto drift = MeanDelta(settled, late);
    std::cout << "DDGI mean RGB8 phase2=" << MeanRgb(phase2) << " single=" << MeanRgb(single)
        << " multi=" << MeanRgb(bounce) << " gain=" << gain << " late drift=" << drift << std::endl;
    // At native strength a diffuse bounce in a dark room may only add a few
    // display levels. Require broad positive gain, then test the same pair at
    // a common higher display strength for high-contrast signal separation.
    size_t brighter = 0;
    for (size_t i = 0; i < single.pixels.size(); i += 3)
        if (bounce.pixels[i] > single.pixels[i] + 1 || bounce.pixels[i+1] > single.pixels[i+1] + 1 ||
            bounce.pixels[i+2] > single.pixels[i+2] + 1) ++brighter;
    const double coverage = double(brighter) / (single.width * single.height);
    std::cout << "DDGI positive RGB8 gain above one level=" << coverage << std::endl;
    Require(gain > 0.02 && gain > 0.01 * MeanRgb(single) && coverage > 0.05, "No broad multi-bounce contribution");
    Require(drift < 6 && MeanRgb(late) < 1.2 * MeanRgb(settled), "Indirect feedback failed to settle");
    gi.intensity = 4;
    gi.multiBounce = false;
    const auto highSingle = resetAndCapture("single-x4");
    gi.multiBounce = true;
    const auto highBounce = resetAndCapture("bounce-x4");
    Require(Difference(highBounce, highSingle) > 0.0001, "No high-contrast multi-bounce contribution");
    gi.intensity = original.intensity;

    gi.indirectOnly = false;
    auto lit = resetAndCapture("phase3");
    gi.showProbes = true;
    const auto overlay = resetAndCapture("probes");
    gi.showProbes = false;
    const auto restored = resetAndCapture("probes-off");
    std::cout << "DDGI probe overlay changed fraction=" << Difference(overlay, lit) << std::endl;
    Require(Difference(overlay, lit) > 0.0001 && MeanDelta(restored, lit) < 0.1,
        "Probe visualization is missing or changed the normal rendering");
    gi = original;
    return {std::move(lit), std::move(bounce), std::move(late)};
}

void CheckNearField(UserState& state, glm::mat4& camera, const std::string& id,
    const DdgiViews& single, const FrameGraph& graph,
    const fs::path& timings, auto& tick, auto& capture) {
    auto& gi = state.render.ddgi;
    const auto original = gi;
    const auto originalCamera = camera;
    const auto& stats = state.capabilities.ddgi;
    const auto& as = state.capabilities.rayQuery;
    const auto tlas = as.tlasBuilds;
    const auto blas = as.blasBuilds;
    const uint32_t count = gi.counts[0] * gi.counts[1] * gi.counts[2];
    const uint32_t budget = gi.probesPerFrame;
    Require(!gi.nearField && !stats.nearCount && !stats.nearUpdated && !stats.nearValid,
        "The optional near field changed the default single grid");

    // Both variants receive 48 frames with the same total ray budget. The two
    // grids get four sweeps each, while the phase 3 reference gets eight.
    auto matched = [&](const char* name, bool isolated) {
        gi.indirectOnly = isolated;
        ++state.editor.ddgiResetSequence;
        return capture(name, 8u);
    };
    gi.nearField = true;
    const auto nearLit = matched("near-lit", false);
    Require(stats.nearCount == count && stats.nearValid == count && stats.probeCount == 2 * count &&
        stats.valid == stats.probeCount && stats.updated == budget && stats.nearUpdated == budget / 2 &&
        stats.statsReady && stats.rayCount && stats.rayCount <= budget * gi.raysPerProbe &&
        stats.inactive + stats.relocated <= stats.probeCount, "Incorrect two-grid DDGI budget");
    std::cout << "DDGI near probes=" << stats.nearValid << " total=" << stats.valid
        << " near updated=" << stats.nearUpdated << " total updated=" << stats.updated
        << " rays=" << stats.rayCount << " bytes=" << stats.bytes << std::endl;
    MeasureDdgi(graph, stats, timings, tick);
    gi.showProbes = true;
    const auto markers = matched("near-probes", false);
    gi.showProbes = false;
    const auto nearIndirect = matched("near-indirect", true);
    const auto litDelta = MeanDelta(nearLit, single.lit);
    const auto indirectDelta = MeanDelta(nearIndirect, single.indirect);
    std::cout << "DDGI single/near mean absolute RGB8 change lit=" << litDelta << " indirect="
        << indirectDelta << " markers=" << Difference(markers, nearLit) << std::endl;
    Require(litDelta > 0.01 && indirectDelta > 0.05 && MeanRgb(nearIndirect) > 1 &&
        Difference(markers, nearLit) > 0.0001, "Missing near-field lighting or markers");
    // Compare two fine spacings at the exact same per-grid sample count. A
    // slower coarse-grid sweep alone must not satisfy the lighting test.
    // In Color Room the original eye is >5 m above the floor. With the
    // current scene bounds nearly all receivers lie outside both grids at
    // that height. Inspect the same floor patch from inside the fine volume.
    Image floor{};
    if (id == "color-room") {
        const glm::vec3 eye(originalCamera[3].x, 1.65f, originalCamera[3].z);
        camera = glm::inverse(glm::lookAt(eye, eye + glm::vec3(.6053f,-.35f,-.794f), glm::vec3(0,1,0)));
        floor = matched("near-floor", true);
    }
    gi.nearScale = 0.25f;
    const auto tight = matched("near-tight", true);
    const auto spacingDelta = MeanDelta(tight, id == "color-room" ? floor : nearIndirect);
    std::cout << "DDGI fine spacing RGB8 delta=" << spacingDelta << std::endl;
    Require(spacingDelta > 0.05, "Changing fine probe spacing had no effect");
    camera = originalCamera;
    gi.nearScale = original.nearScale;

    // Manual bounds put the camera in the middle of an axis-aligned grid with
    // exactly 1 m fine spacing, independent of the authored scene extents.
    gi.autoBounds = false;
    gi.center = {camera[3].x, camera[3].y, camera[3].z};
    gi.size = {32, 16, 24};
    const uint32_t slab = gi.counts[1] * gi.counts[2];
    const auto manual = capture("near-manual", 6u);
    const auto inactive = stats.inactive;
    const auto relocated = stats.relocated;
    camera[0] *= -1;
    camera[2] *= -1;
    tick();
    Require(!stats.scrolled && stats.valid == 2 * count && !stats.placementRays,
        "A camera rotation invalidated the world-space near grid");
    camera = originalCamera;
    auto moveTo = [&](float x, uint32_t minSlabs, uint32_t maxSlabs) {
        camera[3].x = originalCamera[3].x + x;
        tick();
        const auto entering = stats.scrolled;
        std::cout << "DDGI scroll x=" << x << " entering=" << entering << " near valid="
            << stats.nearValid << " of " << stats.nearCount << std::endl;
        Require(entering % slab == 0 && entering >= minSlabs * slab && entering <= maxSlabs * slab,
            "Near-field scrolling replaced the wrong slabs");
        // Only newly exposed probes lose history. They must be visited before
        // any overlapping near probe, without taking the far grid's budget.
        for (auto pending = entering;;) {
            pending -= std::min(pending, budget / 2);
            Require(stats.nearValid == count - pending && stats.valid == 2 * count - pending &&
                stats.updated == budget && stats.nearUpdated == budget / 2,
                "The near grid lost overlapping history or failed to prioritize missing probes");
            if (!pending) break;
            tick();
            Require(!stats.scrolled, "A stationary camera triggered a second scroll");
        }
    };
    moveTo(3, 3, 3);
    moveTo(0, 3, 3);
    moveTo(160, 7, 8);
    moveTo(320, 0, 0); // Outside the same clamped edge.
    moveTo(-320, 14, 16);
    moveTo(0, 7, 8);
    const auto returned = capture("near-returned", 6u);
    std::cout << "DDGI scroll return mean absolute RGB8 change=" << MeanDelta(manual, returned) << std::endl;
    Require(stats.statsReady && !stats.placementRays && stats.inactive == inactive && stats.relocated == relocated &&
        MeanDelta(manual, returned) < 8 && as.tlasBuilds == tlas && as.blasBuilds == blas,
        "Near-field scrolling did not settle or rebuilt scene geometry");

    gi.nearBudget = 0.25f;
    tick();
    Require(stats.nearUpdated == budget / 4 && stats.updated == budget, "Near budget split was ignored");
    // Roll two axes at once before the first slab can finish. The corner
    // belongs to both slabs and must only be retired once.
    camera[3].x += 2;
    camera[3].z -= 2;
    tick();
    const uint32_t entering = count - (gi.counts[0] - 2) * gi.counts[1] * (gi.counts[2] - 2);
    Require(stats.scrolled == entering && stats.nearValid == count - entering + budget / 4,
        "Diagonal scroll invalidated the wrong cells");
    camera = originalCamera;
    tick();
    Require(stats.scrolled == entering && stats.nearValid == count - entering + budget / 4,
        "Reversing an incomplete scroll lost overlapping history");
    gi.counts = {3, 2, 3};
    gi.nearBudget = 0.8f;
    capture("near-small");
    Require(stats.updated == 36 && stats.nearUpdated == 18 && stats.valid == 36 &&
        stats.statsReady && stats.rayCount <= 36u * gi.raysPerProbe,
        "Small grids scheduled duplicate probes or failed to share excess budget");
    gi = original;
    camera = originalCamera;
    gi.indirectOnly = true;
    const auto restored = capture("near-off", 8u);
    Require(!stats.nearCount && stats.valid == count && MeanDelta(single.indirect, restored) < 0.1,
        "Disabling the near grid did not restore the single-grid result");
    gi = original;
    std::cout << "PASS DDGI near field, scrolling, budget and single-grid restoration" << std::endl;
}

void CheckStaticEmitters(RenderSystem& renderer, SceneManager& scene, UserState& state, glm::mat4& camera,
                         auto& tick, auto& capture) {
    const auto saved = state.render.ddgi;
    const auto eye = camera;
    auto& gi = state.render.ddgi;
    gi.multiBounce = false;
    gi.hysteresis = 0;
    gi.rapidRelight = false;
    gi.skyMode = DdgiSkyMode::Ddgi;
    gi.skyContribution = 1;
    gi.skyIntensity = 0;
    gi.intensity = 2;
    gi.raysPerProbe = 32;
    const auto page = RayQueryTestAccess::UploadEmitterTest(renderer);
    scene.load_static_model(page->model, page->firstMesh, page->firstMaterial, RenderLayer::Default);
    const glm::vec3 center(-8.f, 60.f, 0.f);
    camera = glm::inverse(glm::lookAt(center + glm::vec3(0, 8, 1), center, glm::vec3(0, 1, 0)));
    const auto at = [&](float x, float y) { return glm::translate(glm::mat4(1), center + glm::vec3(x, y, 0)); };
    auto add = [&](uint32_t i, const glm::mat4& transform) {
        auto e = scene.create_dynamic_entity(nullptr, page->firstMesh + i, page->firstMaterial + i, transform);
        e.remove<DynamicObject>().add<StaticObject>();
        return e;
    };
    auto floor = add(0, at(0, 0));
    auto lamps = add(1, at(0, 2));
    const auto& status = state.capabilities.ddgi;
    const auto& graph = renderer.GetFrameGraph();
    const auto both = capture("emitters-both", 4);
    Require(status.largeScene && status.emitterCount >= 2 && HasPass(graph, "DDGI emitters"),
        "Missing explicit city emitter resolve");
    const auto count = status.emitterCount;
    auto screen = add(2, at(-2.f, 1.6f));
    const auto blocked = capture("emitters-blocked");
    screen.destruct();
    const auto restored = capture("emitters-restored");
    std::cout << "DDGI unblocked delta=" << MeanDelta(both, restored) << std::endl;
    Require(MeanDelta(both, restored) < 0.1, "Removing the blocker did not restore emitter lighting");
    scene.set_local_transform(lamps, at(80, 2));
    const auto moved = capture("emitters-moved");
    Require(status.emitterCount == count && !RayQueryTestAccess::LightingInputs(renderer).layoutChanged,
        "Moving static emitters lost their world-space samples");
    scene.set_local_transform(lamps, at(0, 2));
    const auto returned = capture("emitters-returned");
    Require(MeanDelta(both, returned) < 0.1, "Returning static lights did not restore their illumination");
    auto dark = MakeMaterialInstance(page->model.materials[1]);
    dark.emissiveFactor = glm::vec3(0);
    lamps.get_mut<MaterialComponent>().instance = dark;
    lamps.modified<MaterialComponent>();
    const auto off = capture("emitters-off");
    Require(status.emitterCount + 2 == count && MeanDelta(moved, off) < 0.25,
        "A moved or disabled light left illumination at its previous location");
    auto greenPatch = [&](const Image& image, float xCenter, float zCenter, float halfSide,
                          const Image* previous = nullptr) {
        const auto receiver = center + glm::vec3(xCenter, 0, zCenter);
        const auto view = glm::inverse(camera) * glm::vec4(receiver, 1);
        const float fov = glm::radians(renderer.RenderCameraState().cameraFov);
        const float scale = (image.height * .5f) / (-view.z * std::tan(fov * .5f));
        const int cx = int(image.width * .5f + view.x * scale), cy = int(image.height * .5f - view.y * scale);
        const int radius = int(halfSide * scale);
        Require(radius > 0 && cx >= radius && cy >= radius && cx + radius < int(image.width) &&
            cy + radius < int(image.height), "Emitter receiver outside the viewport");
        double sum = 0;
        for (int y = cy-radius; y < cy+radius; ++y) for (int x = cx-radius; x < cx+radius; ++x) {
            const auto channel = 3 * (x + y * image.width) + 1;
            const int value = image.pixels[channel];
            sum += previous ? std::abs(value - int(previous->pixels[channel])) : value;
        }
        return sum / (4.0 * radius * radius);
    };
    auto green = [&](const Image& image, bool right) {
        // Measure symmetric floor patches inside the projected shadow, clear
        // of the blocker itself. The two light footprints overlap at x=0.
        const auto patch = [&](const Image& im) { return greenPatch(im, right ? 3.25f : -3.25f, 1.25f, .4f); };
        return patch(image) - patch(off);
    };
    const double left = green(both, false), right = green(both, true);
    std::cout << "DDGI two emitters green gain " << left << " / " << right
        << " blocked " << green(blocked,false) << " / " << green(blocked,true) << std::endl;
    Require(std::min(left, right) > 1 && std::min(left, right) > 0.85 * std::max(left, right),
        "Equal sub-cell emitters did not light both receivers evenly");
    Require(green(blocked, false) < .2 * left && green(blocked, true) > .95 * right,
        "Emitter visibility ignored the blocker or shadowed the other light");

    // Tilt through a full three-pixel sampling interval at grazing incidence.
    // Integrate the green excess over the floor, independent of its screen row.
    lamps.get_mut<MaterialComponent>().instance = MakeMaterialInstance(page->model.materials[1]);
    lamps.modified<MaterialComponent>();
    // Compare the same two receivers against the exhaustive estimator.
    // Change a blocker without changing the selected emitters, then move
    // both sources to exercise invalidation of packed light addresses.
    gi.restirDi = true;
    for (const bool v2 : {false,true}) {
        gi.restirV2 = v2;
        const std::string prefix = v2 ? "restir2-" : "restir-";
        const auto resampled = capture(prefix+"both", 4);
        Require(status.restirActive && status.restirHistoryValid && status.emitterCount == count &&
            green(resampled,false) > .85*left && green(resampled,true) > .85*right &&
            green(resampled,false) < 1.15*left && green(resampled,true) < 1.15*right,
            "DI resampling lost a lamp or counted its emission twice");
        auto shade = add(2, at(-2.f, 1.6f));
        const auto shadowed = capture(prefix+"blocked", 4);
        Require(green(shadowed,false) < .25*left && green(shadowed,true) > .85*right,
            "DI reuse ignored the current shadow ray");
        shade.destruct();
        scene.set_local_transform(lamps, at(80, 2));
        const auto diMoved = capture(prefix+"moved", 1);
        Require(MeanDelta(diMoved, off) < .25, "Old DI samples survived a light-index rebuild");
        scene.set_local_transform(lamps, at(0, 2));
        std::cout << "PASS " << prefix << "two lamps, blocker and moved lights" << std::endl;
    }
    gi.restirV2 = false;
    gi.restirDi = false;
    const auto diLegacy = capture("restir-returned");
    Require(!status.restirActive && !status.restirBytes && MeanDelta(diLegacy, both) < .1,
        "Returning to the ordinary light estimator retained DI state");
    std::cout << "PASS ReSTIR two lamps, blocker, moved lights and legacy restore" << std::endl;
    // Match the old linear gain on the same pair of emitters. No sky or
    // secondary feedback is present on this receiver. Its patch response
    // should agree with the integrated path and survive a zero bounce gain.
    {
        auto& render = state.render;
        const auto old = render;
        // The test floor sits in full sun above the roof. Isolate the
        // lamps in the normal HDR path before the exposure curve clips it.
        auto sun = scene.find_entity("MainSun");
        Require(IsEntityAlive(sun) && sun.has<LightComponent>(), "Missing sun in lamp test");
        const auto sunlight = sun.get<LightComponent>();
        auto darkSun = sunlight;
        darkSun.color = {0.f, 0.f, 0.f};
        sun.set<LightComponent>(darkSun);
        render.iblEnabled = render.bloomEnabled = render.ssrEnabled = false;
        render.volumetricLighting.enabled = render.eyeAdaptation.enabled = false;
        render.bloomExposure = 2.f;
        gi.indirectOnly = false;
        const auto reference = capture("integrated-lighting");
        gi.intensity = 0.f;
        const auto unlit = capture("integrated-base");
        render.independentEmitters = true;
        render.unifiedDi = false; // Compare Legacy against the integrated Legacy estimator.
        render.emitterIntensity = old.ddgi.intensity;
        const auto direct = capture("independent-zero-bounce");
        gi.intensity = old.ddgi.intensity;
        const auto combined = capture("independent-combined");
        Require(state.capabilities.emitters.emitterCount == count && HasPass(graph, "Static emitters") &&
            !HasPass(graph, "DDGI emitters"), "Two-lamp test did not switch to independent sampling");
        render.emitterIntensity = 0.f;
        const auto muted = capture("independent-muted");
        for (bool side : {false, true}) {
            const auto base = green(unlit, side);
            const auto target = green(reference, side) - base;
            const auto tolerance = std::max(3., .15 * std::abs(target));
            std::cout << "Independent lamp target=" << target << " combined=" << green(combined,side)-base
                << " direct=" << green(direct,side)-base << " muted=" << green(muted,side)-base << std::endl;
            Require(target > 1. && std::abs(green(combined,side)-base-target) < tolerance &&
                std::abs(green(direct,side)-base-target) < tolerance && std::abs(green(muted,side)-base) < tolerance,
                "Duplicate or missing lamp contribution after decoupling DI and DDGI gains");
        }
        std::cout << "PASS independent lamp energy and separate gains" << std::endl;

        // Isolate the local diffuse term. Both patches are inside one cone
        // or point footprint each, away from the lamp geometry. Use the
        // ordinary Deferred light loop as a reference at the same exposure.
        gi.intensity = 0.f;
        gi.restirDi = gi.restirV2 = true;
        render.adaptiveUnifiedDi = false;
        render.enhancedEmitterDi = render.stableEmitterDi = false;
        render.emitterIntensity = old.ddgi.intensity;
        render.localLightShare = .5f;
        const auto glow = lamps.get<MaterialComponent>().instance;
        lamps.get_mut<MaterialComponent>().instance = dark;
        lamps.modified<MaterialComponent>();
        auto localAt = [&](float x, float y) { return glm::translate(at(x, y), glm::vec3(0, 0, 1.25f)); };
        auto local = [&](bool spot) {
            auto e = scene.create_light_entity(spot ? "DI spot" : "DI point",
                spot ? LightType::Spot : LightType::Point, {0, 1, 0}, .65f,
                localAt(spot ? 3.25f : -3.25f, 3.f), 6.f, {0, -1, 0}, 20.f, 30.f);
            e.get_mut<LightComponent>().specularMultiplier = 0.f;
            e.modified<LightComponent>();
            return e;
        };
        const auto& di = state.capabilities.emitters;
        auto sample = [&](const std::string& name, bool unified) {
            render.unifiedDi = unified;
            const auto image = capture("unified-" + name);
            Require(di.unifiedActive == unified && (!unified || (di.restirActive && !di.restirFallback)),
                "Wrong direct-lighting path after switching unified DI");
            return image;
        };
        auto signal = [&](const Image& im, bool side) { return green(im, side) - green(unlit, side); };
        auto checkEnergy = [&](const Image& im, double expected, bool side) {
            const double actual = signal(im, side);
            std::cout << "Unified " << (side ? "right" : "left") << " target=" << expected
                << " measured=" << actual << std::endl;
            Require(expected > 8 && expected < 185 && std::abs(actual-expected) < .16 * expected,
                "Unified DI lost a light or duplicated the Deferred diffuse term");
        };
        auto point = local(false);
        const double pointTarget = signal(sample("point-reference", false), false);
        checkEnergy(sample("point", true), pointTarget, false);
        Require(!di.emitterCount && di.pointCount == 1 && !di.spotCount,
            "Point-only DI required a static emitter or included the sun");
        // At this height the blocker shadows the patch but misses its camera rays.
        auto shade = add(2, localAt(-3.25f, 2.65f));
        Require(signal(sample("point-blocked", true), false) < .2 * pointTarget,
            "A blocked point light survived DI visibility or the old diffuse loop");
        shade.destruct();
        point.destruct();
        auto spot = local(true);
        const double spotTarget = signal(sample("spot-reference", false), true);
        checkEnergy(sample("spot", true), spotTarget, true);
        Require(!di.emitterCount && !di.pointCount && di.spotCount == 1,
            "Spot-only DI reused stale point lights or required a static emitter");
        spot.get_mut<LightComponent>().direction = {0, 1, 0};
        spot.modified<LightComponent>();
        Require(signal(sample("spot-away", true), true) < .1 * spotTarget,
            "An edited spotlight kept illuminating receivers outside its cone");
        spot.get_mut<LightComponent>().direction = {0, -1, 0};
        spot.modified<LightComponent>();
        point = local(false);
        lamps.get_mut<MaterialComponent>().instance = glow;
        lamps.modified<MaterialComponent>();
        const auto separate = sample("separate", false);
        const auto mixed = sample("mixed", true);
        Require(di.emitterCount == count && di.pointCount == 1 && di.spotCount == 1,
            "Unified DI did not include all three source types");

        // capture() waits for probe sweeps. Step single frames here so an
        // invalid first history read or a one-frame ghost cannot go unnoticed.
        const auto reservoirBytes = di.restirBytes;
        Require(di.restirHistoryValid && reservoirBytes, "Unified DI did not build history");
        render.diImportance = .85f;
        render.diStability = .8f;
        render.diVisibilityBudget = 2;
        auto switchSampler = [&](bool adaptive) {
            render.adaptiveUnifiedDi = adaptive;
            tick();
            Require(di.unifiedActive && !di.restirHistoryValid && !di.restirFallback,
                "Switching unified DI estimators reused incompatible history");
            tick();
            Require(di.restirHistoryValid && di.restirBytes == reservoirBytes,
                "Unified DI did not resume history on the same reservoir budget");
        };
        switchSampler(true);
        const auto adaptive = capture("unified-adaptive", 1);
        tick();
        const auto steady = RayQueryTestAccess::ReadViewport(renderer);
        for (bool side : {false, true}) {
            const auto target = signal(separate, side);
            checkEnergy(adaptive, target, side);
            const auto swing = std::abs(signal(adaptive, side) - signal(steady, side)) / target;
            std::cout << "Adaptive DI steady receiver change=" << swing * 100 << "%" << std::endl;
            Require(swing < .05, "Stationary mixed-light receiver flickered between frames");
        }

        // Keep both IDs alive. Each old footprint should immediately return
        // to the measured static light level while history elsewhere survives.
        auto editLocals = [&](bool away) {
            scene.set_local_transform(point, localAt(away ? -12.f : -3.25f, 3.f));
            spot.get_mut<LightComponent>().direction = {0, away ? 1.f : -1.f, 0};
            spot.modified<LightComponent>();
            tick();
            Require(di.unifiedActive && di.restirHistoryValid, "Local light edit cleared global DI history");
            const auto first = RayQueryTestAccess::ReadViewport(renderer);
            for (bool side : {false, true}) checkEnergy(first, signal(away ? direct : separate, side), side);
        };
        editLocals(true);
        editLocals(false);
        // At neutral settings 12.4 should match the same mixed illumination,
        // without doubling either the analytic or the static contribution.
        render.emitterRange = 1.f;
        render.emitterDirection = render.emitterSpecular = render.emitterCalibration = 0.f;
        render.emitterRoughness = .18f;
        for (bool enhanced : {true, false}) {
            render.enhancedEmitterDi = enhanced;
            tick();
            Require(di.unifiedActive && di.restirActive && !di.restirFallback && !di.restirHistoryValid &&
                di.emitterCount == count && di.pointCount == 1 && di.spotCount == 1,
                "Enhanced DI inherited incompatible history or lost a light on entry/exit");
            const auto first = RayQueryTestAccess::ReadViewport(renderer);
            for (bool side : {false, true}) checkEnergy(first, signal(adaptive, side), side);
            tick();
            Require(di.restirHistoryValid && di.restirBytes && di.restirBytes <= (64ull << 20) &&
                (enhanced || di.restirBytes == reservoirBytes), "Enhanced DI history budget or restoration failed");
        }
        switchSampler(false);
        render.emitterIntensity = 0.f;
        const auto locals = sample("static-muted", true);
        render.emitterIntensity = old.ddgi.intensity;
        const auto previous = sample("restored", false);
        for (bool side : {false, true}) {
            const auto target = signal(separate, side);
            const auto localTarget = side ? spotTarget : pointTarget;
            Require(target > localTarget + 8, "Mixed-light test did not illuminate the patch with both source types");
            checkEnergy(mixed, target, side);
            checkEnergy(locals, localTarget, side);
            checkEnergy(previous, target, side);
        }

        // Overlap an 8x weaker point with the spot. The opposite receiver
        // only sees static emitters. Compare to the ordinary Deferred loop
        // before reducing the proposal and visibility budgets to one.
        scene.set_local_transform(point, localAt(3.25f, 3.f));
        point.get_mut<LightComponent>().intensity *= .125f;
        point.modified<LightComponent>();
        const auto skewed = capture("unified-skewed-reference", 1);
        render.unifiedDi = render.adaptiveUnifiedDi = true;
        for (bool minimum : {false, true}) {
            if (minimum) {
                gi.restirCandidates = 1;
                render.diVisibilityBudget = 1;
            }
            const auto result = capture(minimum ? "unified-minimum" : "unified-skewed", 1);
            Require(di.unifiedActive && di.restirHistoryValid && !di.restirFallback &&
                di.pointCount == 1 && di.spotCount == 1 && di.emitterCount == count,
                "Adaptive unified DI lost a source or fell back under budget");
            for (bool side : {false, true}) checkEnergy(result, signal(skewed, side), side);
        }
        std::cout << "PASS adaptive DI history, light edits, mixed energy and single candidate, bytes="
            << reservoirBytes << std::endl;
        point.destruct();
        spot.destruct();

        // Only the two static heads remain. Sun, IBL, SSR, bloom, auto exposure
        // and secondary bounce are off. Keep the normal HDR output throughout.
        gi.restirCandidates = 32;
        render.diVisibilityBudget = 2;
        auto staticOnly = [&](const char* name) {
            const auto image = capture(std::string("enhanced-") + name, 1);
            Require(di.active && di.restirActive && !di.restirFallback && di.emitterCount == count &&
                !di.pointCount && !di.spotCount, "Static-only enhanced DI lost its table or fell back");
            return image;
        };
        render.enhancedEmitterDi = true;
        const auto isotropic = staticOnly("isotropic");
        render.emitterCalibration = 1.f;
        const auto calibrated = staticOnly("calibrated");
        render.emitterCalibration = 0.f;
        render.emitterDirection = 1.f;
        // The imported quads face +Y. Rotate them about X so both centers
        // stay fixed while the same areas now face the floor.
        const auto backFacing = staticOnly("back");
        scene.set_local_transform(lamps, glm::rotate(at(0, 2), glm::radians(180.f), glm::vec3(1, 0, 0)));
        const auto frontFacing = staticOnly("front");
        for (bool side : {false, true}) {
            const double full = signal(isotropic, side), reduced = signal(calibrated, side);
            const double backLight = signal(backFacing, side), frontLight = signal(frontFacing, side);
            std::cout << "Enhanced DI original=" << full << " calibrated=" << reduced
                << " back=" << backLight << " front=" << frontLight << std::endl;
            checkEnergy(isotropic, signal(direct, side), side);
            // This is an encoded, tone-mapped result. A 50% area reduction
            // must dim the patch but does not halve its RGB8 value.
            Require(reduced > .20 * full && reduced < .95 * full, "Emitter area calibration did not dim the floor");
            Require(frontLight > .30 * full && backLight < .1 * frontLight, "Emitter direction ignored winding");
        }

        // At y=71 the 6.82 m legacy radius stops above the y=64 cell
        // boundary. The 2x range must also update the spatial light index.
        scene.set_local_transform(lamps, at(0, 11));
        render.emitterDirection = 0.f;
        render.emitterIntensity = 4.f;
        const auto shortRange = staticOnly("range-1");
        render.emitterRange = 2.f;
        const auto longRange = staticOnly("range-2");
        for (bool side : {false, true}) {
            const double nearValue = signal(shortRange, side), farValue = signal(longRange, side);
            std::cout << "Enhanced DI high fixture 1x=" << nearValue << " 2x=" << farValue << std::endl;
            Require(farValue > 1. && nearValue < .1 * farValue, "Extended emitter range missed a neighboring cell");
        }

        scene.set_local_transform(lamps, at(0, 2));
        render.emitterRange = 1.f;
        render.emitterIntensity = .5f;
        const auto floorMaterial = floor.get<MaterialComponent>().instance;
        auto metal = MakeMaterialInstance(page->model.materials[0]);
        metal.baseColorFactor = {.2f, .2f, .2f, 1.f};
        metal.metallicFactor = 1.f;
        metal.roughnessFactor = .1f;
        floor.get_mut<MaterialComponent>().instance = metal;
        floor.modified<MaterialComponent>();
        const auto matte = staticOnly("specular-off");
        render.emitterSpecular = 1.f;
        const auto glossy = staticOnly("specular-on");
        auto shutter = add(2, at(2.3f, 1.5f));
        const auto shadow = staticOnly("specular-shadow");
        shutter.destruct();
        render.emitterRoughness = .6f;
        const auto broad = staticOnly("roughness-floor");
        // Intersect the eye-to-mirrored-source ray with the floor.
        // The source itself projects elsewhere, well outside this patch.
        const auto highlight = [&](const Image& image, bool side, const Image* previous = nullptr) {
            return greenPatch(image, side ? 1.6f : -1.6f, .2f, .12f, previous);
        };
        for (bool side : {false, true}) {
            const double base = highlight(matte, side), peak = highlight(glossy, side) - base;
            const double masked = highlight(shadow, side) - base, wide = highlight(broad, side) - base;
            std::cout << "Enhanced GGX base=" << base << " gain=" << peak << " blocked=" << masked
                << " rough=" << wide << std::endl;
            Require(peak > 5. && wide < .95 * peak, "Missing static GGX highlight or ignored roughness floor");
            Require(side ? masked < .2 * peak : masked > .8 * peak, "Static GGX visibility failed on a metal receiver");
        }

        // Use the exhaustive 12.4 result above as a brightness reference. One
        // fresh visibility test now makes both lamps compete in one reservoir.
        // Measure per-pixel changes so opposite flicker cannot cancel out.
        render.emitterRoughness = .18f;
        render.diVisibilityBudget = 1;
        render.emitterSpecularHistory = 32;
        render.emitterSpecularResponse = .8f;
        auto measureGloss = [&](bool stable, float importance) {
            render.stableEmitterDi = stable;
            render.emitterSpecularImportance = importance;
            tick();
            Require(!di.restirHistoryValid && di.restirActive && !di.restirFallback,
                "Changed GGX sampling distribution reused incompatible history");
            for (int i = 0; i < 7; ++i) tick();
            Require(di.restirHistoryValid && di.restirBytes && di.restirBytes <= (64ull << 20),
                "GGX history failed to resume within the reservoir budget");
            auto previousFrame = RayQueryTestAccess::ReadViewport(renderer);
            double ratio[2]{}, noise = 0.;
            constexpr int frames = 8;
            for (int i = 0; i < frames; ++i) {
                tick();
                auto current = RayQueryTestAccess::ReadViewport(renderer);
                for (bool side : {false, true}) {
                    const double base = highlight(matte, side);
                    ratio[side] += (highlight(current, side) - base) / (highlight(glossy, side) - base) / frames;
                    noise += highlight(current, side, &previousFrame) / (2 * frames);
                }
                previousFrame = std::move(current);
            }
            std::cout << "GGX stable=" << stable << " importance=" << importance << " relative peaks="
                << ratio[0] << "/" << ratio[1] << " temporal green MAE=" << noise << std::endl;
            for (double value : ratio)
                Require(value > .80 && value < 1.20, "Single visibility GGX changed highlight energy");
            return noise;
        };
        const auto enhancedNoise = measureGloss(false, 0.f);
        const auto uniformNoise = measureGloss(true, 0.f);
        const auto stableNoise = measureGloss(true, .8f);
        Require(stableNoise <= std::min(enhancedNoise, uniformNoise) * 1.25 + 1.,
            "Specular importance increased stationary highlight flicker");

        auto checkGlossFrame = [&](const Image& expected) {
            tick();
            const auto frame = RayQueryTestAccess::ReadViewport(renderer);
            for (bool side : {false, true})
                Require(std::abs(highlight(frame, side) - highlight(expected, side)) < .12 * highlight(glossy, side),
                    "Static highlight was lost or left stale energy on the first frame");
        };
        scene.set_local_transform(lamps, at(80, 2));
        checkGlossFrame(matte);
        Require(!di.restirHistoryValid, "Moved lamp retained GGX history");
        scene.set_local_transform(lamps, at(0, 2));
        render.diVisibilityBudget = 2;
        checkGlossFrame(glossy);
        auto cover = add(2, at(2.3f, 1.5f));
        checkGlossFrame(shadow);
        cover.destruct();
        checkGlossFrame(glossy);
        render.emitterSpecular = 0.f;
        checkGlossFrame(matte);
        render.emitterSpecular = 1.f;
        checkGlossFrame(glossy);
        tick();
        Require(di.restirHistoryValid, "GGX history did not recover after re-enabling highlights");
        render.stableEmitterDi = false;
        checkGlossFrame(glossy);
        Require(!di.restirHistoryValid, "Switching back to 12.4 reused stable highlight history");
        std::cout << "PASS stable GGX importance, temporal energy, moved lamps, visibility and 12.4 restore" << std::endl;

        // 12.6 uses the same Deferred GGX response as 12.5. Isolate two
        // non-overlapping local highlights well below display saturation.
        render.stableEmitterDi = true;
        render.localSpecularVisibility = render.localVisibilityOnly = false;
        render.localVisibilityMode = 0;
        render.localVisibilityReuse = .85f;
        render.localLightRadius = .08f;
        render.localVisibilityBudget = 2;
        render.localVisibilityDistance = 32.f;
        scene.set_local_transform(lamps, at(80, 2)); // Preserve the stable static emitter path.
        metal.roughnessFactor = .36f;
        floor.get_mut<MaterialComponent>().instance = metal;
        floor.modified<MaterialComponent>();
        point = local(false);
        spot = local(true);
        for (auto light : {point, spot}) {
            auto& settings = light.get_mut<LightComponent>();
            settings.castsShadows = true;
            settings.specularMultiplier = 1.f;
            settings.intensity = .15f;
            light.modified<LightComponent>();
        }
        // Eye (0,8,1), mirrored sources (+/-3.25,-3,1.25).
        const auto localPeak = [&](const Image& image, bool side, const Image* previous = nullptr) {
            return greenPatch(image, (side ? 26.f : -26.f) / 11.f, 13.f / 11.f, .12f, previous);
        };
        const auto localFrame = [&] {
            tick();
            Require(di.unifiedActive && di.restirActive && !di.restirFallback &&
                di.pointCount == 1 && di.spotCount == 1 && graph.warnings.empty(),
                "Local GGX test lost a light or left unified DI");
            return RayQueryTestAccess::ReadViewport(renderer);
        };
        auto rasterGloss = localFrame();
        Require(di.emitterCount == count, "Moving emitters disabled the 12.5 reference");
        for (bool side : {false, true}) {
            const double peak = localPeak(rasterGloss, side);
            std::cout << "Local GGX " << (side ? "spot" : "point") << " 12.5=" << peak << std::endl;
            Require(peak > 12. && peak < 185., "Missing or clipped local GGX reference");
        }
        auto checkLocal = [&](const char* step, bool pointBlocked, bool spotBlocked) {
            auto frame = localFrame();
            std::cout << "Local GGX " << step << " point=" << localPeak(frame, false)
                << " spot=" << localPeak(frame, true) << std::endl;
            for (bool side : {false, true}) {
                const double expected = localPeak(rasterGloss, side), actual = localPeak(frame, side);
                if (side ? spotBlocked : pointBlocked)
                    Require(actual < .15 * expected, "Local GGX leaked through a blocker");
                else
                    Require(std::abs(actual - expected) < .06 * expected + 1.,
                        "Local visibility lost or duplicated unoccluded Deferred GGX");
            }
            return frame;
        };
        render.localSpecularVisibility = true;
        checkLocal("clear", false, false);
        // Keep the little shutters inside the spot shadow map's 10 cm
        // near plane and clear of both camera rays. Only RT can see them.
        auto shutterTransform = [&](float x) { return glm::scale(localAt(x, 2.93f), glm::vec3(.25f)); };
        auto shutterAt = [&](float x) { return add(2, shutterTransform(x)); };
        auto pointCover = shutterAt(-3.25f);
        checkLocal("point covered", true, false);
        auto spotCover = shutterAt(3.25f);
        checkLocal("both covered", true, true);
        render.localVisibilityBudget = 1;
        checkLocal("spot priority", false, true);
        render.localVisibilityBudget = 2;
        render.localVisibilityDistance = 5.f; // Source is 3 m away, eye is over 8 m away.
        checkLocal("outside camera range", false, false);
        render.localVisibilityDistance = 32.f;
        point.get_mut<LightComponent>().castsShadows = false;
        point.modified<LightComponent>();
        checkLocal("point shadows disabled", false, true);
        point.get_mut<LightComponent>().castsShadows = true;
        point.modified<LightComponent>();
        render.localSpecularVisibility = false;
        checkLocal("back to 12.5", false, false);
        render.localSpecularVisibility = true;
        checkLocal("re-enabled", true, true);

        // Both shutters have a 16.25 cm half-width, enough to hide the
        // entire 8 cm source. Exercise motion without changing object IDs,
        // then remove and add casters. Read the first frame after each edit.
        const auto checkLocalModes = [&](const char* surface) {
            const auto exercise = [&](int mode) {
                render.localVisibilityMode = mode;
                std::cout << "Local GGX " << surface << " 12." << 6 + mode << std::endl;
                checkLocal("both covered on entry", true, true);
                for (int i = 0; i < 6; ++i) tick();
                scene.set_local_transform(pointCover, shutterTransform(-5.f));
                checkLocal("point shutter moved aside", false, true);
                scene.set_local_transform(spotCover, shutterTransform(5.f));
                checkLocal("spot shutter moved aside", false, false);
                for (int i = 0; i < 6; ++i) tick();
                const auto clear = checkLocal("settled clear", false, false);
                scene.set_local_transform(spotCover, shutterTransform(3.25f));
                checkLocal("spot shutter returned", false, true);
                scene.set_local_transform(pointCover, shutterTransform(-3.25f));
                checkLocal("point shutter returned", true, true);
                spotCover.destruct();
                checkLocal("spot shutter removed", true, false);
                pointCover.destruct();
                checkLocal("point shutter removed", false, false);
                pointCover = shutterAt(-3.25f);
                checkLocal("point shutter added", true, false);
                spotCover = shutterAt(3.25f);
                checkLocal("spot shutter added", true, true);
                return clear;
            };
            const auto adaptiveClear = exercise(1);
            // An 8 cm light seen from these highlights subtends about 1.46
            // degrees in radius. Force the reduced initial budget during
            // the moving-blocker checks, including clear and fully dark frames.
            render.localPenumbraAngle = 3.f;
            render.localPenumbraRefine = true;
            exercise(3);
            exercise(2);
            // At shutter height the central rays cross x = +/-3.229 m.
            // The inner edges at +/-3.2175 m block those rays but expose
            // part of each disk. Average over pixels and sampling phases.
            scene.set_local_transform(pointCover, shutterTransform(-3.38f));
            scene.set_local_transform(spotCover, shutterTransform(3.38f));
            const auto measureEdge = [&](const char* label) {
                std::array<double, 2> gain{};
                constexpr int samples = 4;
                for (int i = 0; i < samples; ++i) {
                    const auto edge = localFrame();
                    for (bool side : {false, true})
                        gain[side] += localPeak(edge, side) / (samples * localPeak(adaptiveClear, side));
                }
                std::cout << "Local GGX " << label << " point=" << gain[0] << " spot=" << gain[1] << std::endl;
                return gain;
            };
            const auto penumbra = measureEdge("penumbra");
            for (double gain : penumbra)
                Require(gain > .05 && gain < .95, "12.8 did not resolve a partially obscured light disk");

            render.localVisibilityMode = 3;
            const auto checkEdge = [&](const char* label, float angle, bool refine, double tolerance) {
                render.localPenumbraAngle = angle;
                render.localPenumbraRefine = refine;
                const auto budget = measureEdge(label);
                for (bool side : {false, true}) {
                    Require(budget[side] > .05 && budget[side] < .95,
                        "12.9 collapsed a penumbra to a hard shadow");
                    Require(std::abs(budget[side] - penumbra[side]) < tolerance,
                        "12.9 changed the partially occluded highlight too far from 12.8");
                }
            };
            // The default and zero thresholds should retain the 12.8 disk
            // on this near receiver. Allow a coarser estimate under pressure.
            checkEdge("12.9 default", .6f, true, .10);
            checkEdge("12.9 full budget", 0.f, true, .10);
            checkEdge("12.9 reduced", 3.f, true, .20);
            checkEdge("12.9 reduced without refinement", 3.f, false, .25);
            render.localPenumbraAngle = .6f;
            render.localPenumbraRefine = true;
            render.localLightRadius = 0.f;
            checkLocal("12.9 zero radius at the same edge", true, true);
            render.localVisibilityMode = 2;
            checkLocal("zero radius at the same edge", true, true);
            scene.set_local_transform(pointCover, shutterTransform(-5.f));
            scene.set_local_transform(spotCover, shutterTransform(5.f));
            const auto zeroClear = checkLocal("zero radius clear", false, false);
            for (bool side : {false, true})
                Require(localPeak(zeroClear, side, &adaptiveClear) < 2.,
                    "Zero-radius 12.8 changed the 12.7 highlight profile");
            render.localVisibilityMode = 3;
            const auto budgetZero = checkLocal("12.9 zero radius clear", false, false);
            for (bool side : {false, true})
                Require(localPeak(budgetZero, side, &adaptiveClear) < 2.,
                    "Zero-radius 12.9 changed the 12.7 highlight profile");
            render.localLightRadius = .08f;
            render.localVisibilityMode = 0;
            checkLocal("back to 12.6 clear", false, false);
            scene.set_local_transform(pointCover, shutterTransform(-3.25f));
            scene.set_local_transform(spotCover, shutterTransform(3.25f));
            checkLocal("back to 12.6 covered", true, true);
            std::cout << "PASS " << surface << " 12.7/12.8 shutter motion, energy and 12.6 restore" << std::endl;
            std::cout << "PASS " << surface << " 12.9 adaptive penumbra, refinement, shutter motion and zero radius" << std::endl;
        };
        checkLocalModes("metal");
        // Wet surfaces pre-evaluate their coat and base lobes in the G-buffer.
        // Prove both are shadowed and that resolving them preserves energy.
        metal.properties.clearcoatFactor = 1.f;
        metal.properties.clearcoatRoughness = .32f;
        floor.get_mut<MaterialComponent>().instance = metal;
        floor.modified<MaterialComponent>();
        render.localSpecularVisibility = false;
        rasterGloss = localFrame();
        Require(localPeak(rasterGloss, false) > 12. && localPeak(rasterGloss, true) > 12.,
            "Missing clearcoat GGX reference");
        render.localSpecularVisibility = true;
        checkLocal("clearcoat covered", true, true);
        checkLocalModes("clearcoat");
        lamps.get_mut<MaterialComponent>().instance = dark;
        lamps.modified<MaterialComponent>();
        checkLocal("no static emitters", true, true);
        Require(!di.emitterCount, "Local-only visibility test retained static lights");
        spotCover.destruct();
        checkLocal("spot uncovered", true, false);
        pointCover.destruct();
        checkLocal("clearcoat uncovered", false, false);
        point.destruct();
        spot.destruct();
        render.localSpecularVisibility = render.stableEmitterDi = false;
        lamps.get_mut<MaterialComponent>().instance = glow;
        lamps.modified<MaterialComponent>();
        scene.set_local_transform(lamps, at(0, 2));
        std::cout << "PASS local GGX visibility, energy, budget, camera range and 12.5 restore" << std::endl;

        floor.get_mut<MaterialComponent>().instance = floorMaterial;
        floor.modified<MaterialComponent>();
        render.enhancedEmitterDi = false;
        render.emitterIntensity = old.ddgi.intensity;
        const auto restoredDi = staticOnly("return-123");
        for (bool side : {false, true}) checkEnergy(restoredDi, signal(direct, side), side);
        std::cout << "PASS enhanced DI history, area, direction, range, metal GGX, visibility and 12.3 restore" << std::endl;
        sun.set<LightComponent>(sunlight);
        render = old;
        std::cout << "PASS unified point, spot, mixed DI, shadows and separate path restoration" << std::endl;
    }
    const float focal = both.height * .5f / std::tan(glm::radians(renderer.RenderCameraState().cameraFov) * .5f);
    const auto greenSignal = [](const Image& image, int rx, int ry) {
        const int cx = int(image.width) / 2, cy = int(image.height) / 2;
        Require(rx > 0 && ry > 0 && rx <= cx && ry <= cy, "Emitter signal window outside the viewport");
        int signal = 0;
        for (int y = cy - ry; y < cy + ry; ++y) for (int x = cx - rx; x < cx + rx; ++x) {
            const auto j = 3 * (y * image.width + x);
            signal += std::max(0, int(image.pixels[j + 1]) - int(image.pixels[j]));
        }
        return signal;
    };
    const glm::vec3 from = center + glm::vec3(0, 2.2f, 52);
    int dimmest = 0, brightest = 0;
    for (int i = 0; i < 7; ++i) {
        const auto to = center + glm::vec3(0, (i - 3) * .5f * 52.f / focal, 0);
        camera = glm::inverse(glm::lookAt(from, to, glm::vec3(0, 1, 0)));
        const auto image = capture("emitters-pitch-" + std::to_string(i), 1);
        const int signal = greenSignal(image, 48, 8);
        dimmest = i ? std::min(dimmest, signal) : signal;
        brightest = std::max(brightest, signal);
    }
    std::cout << "DDGI distant lamp signal " << dimmest << " .. " << brightest << std::endl;
    Require(dimmest > 0 && dimmest > .75 * brightest, "Distant emitter lighting pulsed during a subpixel tilt");

    // Turn the floor into a facade far from the world origin. A small
    // change of projection must not send shadow rays behind their own wall.
    const glm::vec3 wall(-358, 38, -870);
    const auto upright = glm::rotate(glm::translate(glm::mat4(1), wall), glm::radians(90.f), glm::vec3(1, 0, 0));
    scene.set_local_transform(floor, upright);
    scene.set_local_transform(lamps, glm::translate(upright, glm::vec3(0, 2, 0)));
    const glm::vec3 street = wall + glm::vec3(13, -2, 46);
    const int radius = int(focal * 4.f / glm::distance(wall, street));
    for (int i = 0; i < 9; ++i) {
        const auto to = wall + glm::vec3(0, (i - 4) * .25f * 46.f / focal, 0);
        camera = glm::inverse(glm::lookAt(street, to, glm::vec3(0, 1, 0)));
        const auto image = capture("emitters-wall-" + std::to_string(i), 1);
        const int signal = greenSignal(image, radius, radius);
        dimmest = i ? std::min(dimmest, signal) : signal;
        brightest = std::max(brightest, signal);
    }
    std::cout << "DDGI distant facade signal " << dimmest << " .. " << brightest << std::endl;
    Require(dimmest > 0 && dimmest > .9 * brightest, "Distant wall lighting flickered under a small camera tilt");
    lamps.destruct();
    floor.destruct();
    camera = eye;
    gi = saved;
}

void CheckLargeScene(RenderSystem& renderer, SceneManager& scene, UserState& state, glm::mat4& camera,
                     auto& tick, auto& capture) {
    auto& gi = state.render.ddgi;
    const auto original = gi;
    const auto eye = camera;
    const auto& stats = state.capabilities.ddgi;
    const uint32_t count = gi.counts[0] * gi.counts[1] * gi.counts[2];
    Require(gi.autoBounds && gi.adaptLargeScenes && !gi.nearField, "Unexpected large-scene defaults");

    // Main has fewer than 50 batches. Extend it well beyond 128 m on both
    // sides, with one high outlier, to exercise the robust vertical fit.
    const auto source = scene.PrepareRigidRenderCandidates().front();
    std::vector<flecs::entity> distant;
    for (int i = 0; i < 50; ++i) {
        const float x = (i < 25 ? -1.f : 1.f) * (250.f + 32.f * (i % 25));
        const auto transform = glm::translate(glm::mat4(1), glm::vec3(x, i == 0 ? 600.f : 0.f, 0)) * source.transform;
        distant.push_back(scene.create_dynamic_entity(nullptr, source.meshIndex, source.materialIndex, transform));
    }
    gi.indirectOnly = true;
    ++state.editor.ddgiResetSequence;
    const auto indirect = capture("large-indirect", 8u);
    const float heightStep = stats.spacing[1];
    Require(stats.largeScene && !gi.nearField && stats.nearCount == count && stats.nearValid == count &&
        stats.valid == 2 * count && stats.nearUpdated && stats.updated == uint32_t(gi.probesPerFrame) &&
        stats.statsReady && stats.rayCount && stats.rayCount <= stats.updated * gi.raysPerProbe,
        "Automatic near grid missing or over budget");
    Require(std::max(stats.spacing[0], stats.spacing[2]) > 8.f && heightStep > 0.f &&
        std::all_of(stats.nearSpacing.begin(), stats.nearSpacing.end(), [](float v) { return v > 0.f && v <= 4.f; }),
        "Large-scene local spacing was not capped");
    Require(MeanRgb(indirect) > 1, "Distant geometry left nearby receivers without indirect light");

    // Cross the render-worker threshold with remote, unchanging geometry.
    // Exercise concurrent lighting and visibility, then return to a small scene.
    std::vector<flecs::entity> buildings;
    for (int i = 0; i < 1024; ++i) {
        const glm::vec3 pos(420 + i % 32, 0, 120 + i / 32);
        const auto matrix = glm::scale(glm::translate(glm::mat4(1), pos), glm::vec3(.05f));
        auto building = scene.create_dynamic_entity(nullptr, source.meshIndex, source.materialIndex, matrix);
        building.remove<DynamicObject>().add<StaticObject>();
        buildings.push_back(building);
    }

    // A stationary camera in Leeds saw flashes while pickups rotated. Exercise
    // both an irrelevant point-light rotation and continuous remote TLAS edits.
    // With a single bounce the converged static receiver should stay unchanged.
    const auto lampTransform = glm::translate(glm::mat4(1), glm::vec3(eye[3]) + glm::vec3(4, 0, 0));
    auto lamp = scene.create_light_entity("DDGI test light", LightType::Point, {0, 1, 0}, 24.f, lampTransform, 18.f);
    gi.multiBounce = false;
    gi.skyMode = DdgiSkyMode::Ddgi;
    gi.skyContribution = 0.65f;
    gi.intensity = 2.f;
    const auto settled = capture("large-green", 10u);
    scene.set_local_transform(lamp, glm::rotate(lampTransform, 0.8f, glm::vec3(0, 1, 0)));
    tick();
    Require(!stats.responding, "Rotating a point light restarted global relighting");
    const auto builds = state.capabilities.rayQuery.tlasBuilds;
    const auto meshTable = RayQueryTestAccess::LightingInputs(renderer).meshes;
    const auto remote = distant.front().get<LocalTransform>().matrix;
    const auto sweep = (stats.probeCount + stats.updated - 1) / stats.updated;
    double peak = 0;
    for (uint32_t i = 0; i < 2 * sweep; ++i) {
        auto moved = remote;
        moved[3].y += float(i + 1) * 0.05f;
        scene.set_local_transform(distant.front(), moved);
        tick();
        Require(stats.active && stats.updated && !stats.scrolled && stats.responding,
            "Remote motion did not exercise DDGI placement and response");
        const auto inputs = RayQueryTestAccess::LightingInputs(renderer);
        Require(inputs.meshes == meshTable && !inputs.layoutChanged && !inputs.materialsChanged &&
            inputs.moved.size() == 1 && inputs.moved.front()->entityId == distant.front().id(),
            "Moving one prop invalidated the static ray geometry or material table");
        peak = std::max(peak, MeanDelta(settled, RayQueryTestAccess::ReadViewport(renderer)));
    }
    std::cout << "DDGI stationary receiver peak RGB8 delta=" << peak << std::endl;
    Require(state.capabilities.rayQuery.tlasBuilds > builds && peak < 0.1,
        "Remote geometry changes caused stationary indirect light to flicker");
    Require(scene.RigidRowsInspected() < buildings.size(), "DDGI revisited unmodified static buildings");
    lamp.destruct();
    const auto unlit = capture("large-green-off", 4u);
    Require(MeanDelta(settled, unlit) > 0.1, "Large-scene probes missed an actual light change");
    camera[3].x += 12.f;
    tick();
    Require(stats.scrolled && stats.scrolled < count, "Automatic near grid did not scroll with the camera");
    camera = eye;
    for (auto building : buildings) building.destruct();
    CheckStaticEmitters(renderer, scene, state, camera, tick, capture);
    gi.adaptLargeScenes = false;
    tick();
    Require(!stats.largeScene && !stats.emitterCount && !HasPass(renderer.GetFrameGraph(), "DDGI emitters") &&
        !stats.nearCount && stats.probeCount == count && stats.spacing[1] > 4 * heightStep,
        "Disabling adaptation did not restore the untrimmed single grid");
    for (auto entity : distant) entity.destruct();
    gi = original;
    ++state.editor.ddgiResetSequence;
    std::cout << "PASS DDGI large scene, indirect RGB8=" << MeanRgb(indirect) << std::endl;
}

void CheckProbePlacement(SceneManager& scene, UserState& state, glm::mat4& camera, auto& capture) {
    auto wall = flecs::entity::null();
    scene.get_world().each([&](flecs::entity entity, const SceneEntityIdentity& identity) {
        if (identity.value == "wall-red") wall = entity;
    });
    Require(IsEntityAlive(wall) && wall.has<MeshComponent>(), "Missing solid wall for probe placement");
    const glm::mat4 world = wall.get<WorldTransform>().matrix;
    const glm::mat4 local = wall.get<LocalTransform>().matrix;
    const auto& model = *wall.get<ModelAssetReference>().asset;
    const auto& mesh = model.model.meshes.at(wall.get<MeshComponent>().meshIndex - model.firstMesh);
    // The central probe column sits 10 cm inside the closed slab. The other
    // probes straddle its two faces. Use the actual transform of the rotated room.
    Require(mesh.localAabbMin.z + 0.1f < mesh.localAabbMax.z, "Unexpected wall thickness");
    const glm::vec3 center(world * glm::vec4(0, 0, mesh.localAabbMin.z + 0.1f, 1));
    const auto originalCamera = camera;
    camera = world * glm::inverse(glm::lookAt(glm::vec3(0, 0, -6), glm::vec3(0), glm::vec3(0, 1, 0)));
    auto& gi = state.render.ddgi;
    const auto original = gi;
    const auto& stats = state.capabilities.ddgi;
    const auto& as = state.capabilities.rayQuery;
    const auto initialBuilds = as.blasBuilds;
    gi.autoBounds = gi.relocation = gi.indirectOnly = false;
    gi.classification = gi.showProbes = true;
    gi.center = {center.x, center.y, center.z};
    gi.size = {4.5f, 4.5f, 4.5f};
    gi.counts = {3, 3, 3};
    auto measure = [&](const char* name) {
        capture(name);
        std::cout << "DDGI " << name << " inactive=" << stats.inactive << " relocated=" << stats.relocated
            << " primary rays=" << stats.rayCount << std::endl;
        Require(stats.statsReady && stats.valid == 27 && stats.updated == 27 && stats.inactive <= 27 &&
            stats.rayCount == (27 - stats.inactive) * gi.raysPerProbe,
            "Inactive probes did not reduce the actual number of primary rays");
        return stats;
    };
    const auto buried = measure("wall-classified");
    Require(buried.inactive >= 3 && !buried.relocated, "Probes inside the wall were not classified");
    gi.relocation = true;
    const auto moved = measure("wall-relocated");
    Require(moved.relocated && moved.inactive < buried.inactive, "Relocation did not recover embedded probes");
    const auto top = as.tlasBuilds;
    // No editor reset on motion. A TLAS update must invalidate old placements.
    auto translated = local;
    translated[3].z += 3.5f;
    scene.set_local_transform(wall, translated);
    const auto clear = measure("wall-away");
    Require(as.tlasBuilds > top && clear.relocated < moved.relocated, "Probes did not react to moving the wall");
    scene.set_local_transform(wall, local);
    const auto restored = measure("wall-restored");
    Require(as.blasBuilds == initialBuilds && restored.inactive == moved.inactive &&
        restored.relocated == moved.relocated, "Restoring the wall changed the BLAS or failed to restore placement");
    gi = original;
    camera = originalCamera;
}

// All vertices of the chosen source must be behind the eye. Changing its
// emission cannot change the G-buffer or directly contribute to the viewport.
void CheckOffscreenBounce(SceneManager& scene, UserState& state, glm::mat4& camera, auto& capture,
    auto& tick, RenderSystem& renderer, const fs::path& output) {
    auto wall = flecs::entity::null();
    scene.get_world().each([&](flecs::entity entity, const SceneEntityIdentity& identity) {
        if (identity.value == "wall-red") wall = entity;
    });
    Require(IsEntityAlive(wall) && wall.has<MaterialComponent>(), "Missing Color Room wall");
    const auto original = camera;
    const auto transform = wall.get<WorldTransform>().matrix;
    camera = transform * glm::inverse(glm::lookAt(glm::vec3(0, -2, -3),
        glm::vec3(0, -2, -12), glm::vec3(0, 1, 0)));
    const auto& asset = *wall.get<ModelAssetReference>().asset;
    const auto& mesh = asset.model.meshes.at(wall.get<MeshComponent>().meshIndex - asset.firstMesh);
    const glm::mat4 localToEye = glm::inverse(camera) * transform;
    Require(!mesh.positions.empty() && std::all_of(mesh.positions.begin(), mesh.positions.end(),
        [&](glm::vec3 p) { return (localToEye * glm::vec4(p, 1)).z > 0.0f; }), "Emitter is in front of the camera");

    const auto previous = wall.get<MaterialComponent>().instance;
    auto setEmission = [&](glm::vec3 color) {
        auto& instance = wall.get_mut<MaterialComponent>().instance.emplace();
        instance.metallicFactor = 0;
        instance.emissiveFactor = color;
        instance.properties.emissiveStrength = 4;
        wall.modified<MaterialComponent>();
    };
    auto emit = [&](glm::vec3 color, const char* name, uint32_t sweeps = 2) {
        setEmission(color);
        ++state.editor.ddgiResetSequence;
        return capture(name, sweeps);
    };
    const auto red = emit({1, 0, 0}, "offscreen-red");
    const auto blue = emit({0, 0, 1}, "offscreen-blue");
    // All three runs warm up with the same red emitter and sample sequence.
    // Only the transition to blue is timed, and it must preserve the full atlas.
    auto& gi = state.render.ddgi;
    const auto& status = state.capabilities.ddgi;
    const bool previousResponse = gi.fastResponse;
    const bool previousRelight = gi.rapidRelight;
    struct Transition { Image start, first, third; };
    const auto switchToBlue = [&](bool fast, bool rapid = false) {
        gi.fastResponse = fast;
        gi.rapidRelight = rapid;
        auto start = emit({1, 0, 0}, rapid ? "response-red-rapid" : fast ? "response-red" : "response-red-slow", 10);
        Require(!status.responding && status.updated && status.valid == status.probeCount,
            "Offscreen emitter did not finish warming up");
        const auto sweep = (status.probeCount + status.updated - 1) / status.updated;
        const auto builds = state.capabilities.rayQuery.tlasBuilds;
        setEmission({0, 0, 1});
        for (uint32_t i = 0; i < sweep; ++i) {
            tick();
            Require(status.active && status.responding == fast && status.valid == status.probeCount &&
                state.capabilities.rayQuery.tlasBuilds == builds, "Incorrect DDGI response to an emissive edit");
        }
        auto result = RayQueryTestAccess::ReadViewport(renderer);
        const std::string prefix = std::string("color-room-ddgi-response-") + (rapid ? "rapid" : fast ? "fast" : "slow");
        Save(result, output / (prefix + ".png"));
        for (uint32_t i = 0; i < sweep * 2; ++i) {
            tick();
            Require(status.responding == rapid, "Unexpected DDGI feedback response duration");
        }
        auto third = RayQueryTestAccess::ReadViewport(renderer);
        Save(third, output / (prefix + "3.png"));
        tick();
        Require(!status.responding, "Rapid relighting did not finish after three sweeps");
        return Transition{std::move(start), std::move(result), std::move(third)};
    };
    const auto [slowRed, slow, slowThird] = switchToBlue(false);
    const auto [fastRed, fast, fastThird] = switchToBlue(true);
    const auto [rapidRed, rapid, rapidThird] = switchToBlue(true, true);
    gi.fastResponse = previousResponse;
    gi.rapidRelight = previousRelight;
    const auto target = emit({0, 0, 1}, "response-blue", 11);
    const auto slowError = MeanDelta(slow, target), fastError = MeanDelta(fast, target);
    std::cout << "DDGI red to blue mean absolute RGB8 error after one sweep slow=" << slowError
        << " fast=" << fastError << std::endl;
    Require(MeanDelta(slowRed, fastRed) < 0.1, "Fast response changed the static emitter baseline");
    Require(slowError > 1.0 && fastError < 0.8 * slowError,
        "Fast response failed to reduce the old emitter's color after one sweep");
    const auto slowTail = MeanDelta(slowThird, target), fastTail = MeanDelta(fastThird, target);
    std::cout << "DDGI red to blue mean absolute RGB8 error after three sweeps slow=" << slowTail
        << " fast=" << fastTail << std::endl;
    Require(fastTail < fastError && fastTail < 0.7 * slowTail, "Indirect color did not continue to converge");
    const auto rapidError = MeanDelta(rapid, target), rapidTail = MeanDelta(rapidThird, target);
    std::cout << "DDGI rapid relight RGB8 error first=" << rapidError << " third=" << rapidTail << std::endl;
    Require(MeanDelta(rapidRed, fastRed) < 0.1, "Rapid relight affected steady lighting");
    Require(rapidError < fastError && rapidTail < fastTail && rapidTail < rapidError,
        "Rapid relight did not reduce old feedback at both checkpoints");
    wall.get_mut<MaterialComponent>().instance = previous;
    wall.modified<MaterialComponent>();
    camera = original;
    size_t changed = 0;
    for (size_t i = 0; i < red.pixels.size(); i += 3)
        if (red.pixels[i] > blue.pixels[i] + 12 && blue.pixels[i + 2] > red.pixels[i + 2] + 12) ++changed;
    const auto fraction = double(changed) / (red.width * red.height);
    std::cout << "DDGI offscreen red/blue response=" << fraction << std::endl;
    Require(fraction > 0.01, "Visible surfaces do not respond to the offscreen emitter");
}

void CheckAdaptiveUpdates(RenderSystem& renderer, SceneManager& scene, UserState& state, glm::mat4& camera,
    const std::string& id, const fs::path& output, const Image& continuous, auto& tick) {
    auto& gi = state.render.ddgi;
    const auto original = gi;
    const auto eye = camera;
    const auto& status = state.capabilities.ddgi;
    const auto& graph = renderer.GetFrameGraph();
    const auto builds = state.capabilities.rayQuery.tlasBuilds;
    const auto save = [&](const char* name) {
        auto image = RayQueryTestAccess::ReadViewport(renderer);
        Save(image, output / (id + "-ddgi-" + name + ".png"));
        return image;
    };
    auto waitForSleep = [&] {
        uint32_t frames = 0;
        do {
            tick();
            ++frames;
            Require(status.active && HasPass(graph, "DDGI composite") && !HasPass(graph, "SSGI ray trace") &&
                graph.warnings.empty(), "Adaptive DDGI lost the exclusive diffuse lighting path");
            if (!status.nearCount && frames == 24) save("adaptive-running");
        } while (!status.sleeping && frames < 300);
        std::cout << "DDGI " << (gi.nearField ? "dual" : "single") << " sleep frames=" << frames
            << " drift=" << status.drift << " threshold=" << gi.convergenceThreshold << std::endl;
        Require(status.sleeping && status.driftReady && std::isfinite(status.drift) &&
            status.drift >= 0 && status.drift <= gi.convergenceThreshold &&
            status.valid == status.probeCount && !status.updated && !status.nearUpdated && !status.rayCount &&
            !status.placementRays, "DDGI did not stop tracing after convergence");
    };
    gi = DdgiSettings{};
    gi.enabled = gi.indirectOnly = true;
    Require(gi.adaptiveUpdates, "Adaptive DDGI should default to enabled");
    ++state.editor.ddgiResetSequence;
    waitForSleep();
    const auto frozen = save("sleep");
    std::cout << "DDGI sleep vs continuous 32 sweeps mean absolute RGB8 change="
        << MeanDelta(frozen, continuous) << std::endl;
    Require(MeanDelta(frozen, continuous) < 8, "Sleeping discarded the converged indirect illumination");
    // Time the normal composite, matching the continuously updated benchmark.
    gi.indirectOnly = false;
    for (int i = 0; i < 8; ++i) tick();
    Require(status.sleeping, "Switching DDGI debug views woke the probe grid");
    save("sleep-lit");
    MeasureDdgi(graph, status, output / (id + "-ddgi-sleep-timings.csv"), tick);
    gi.indirectOnly = true;
    tick();
    const auto stable = save("sleep-stable");
    camera[0] *= -1;
    camera[2] *= -1;
    tick();
    Require(status.sleeping && MeanDelta(frozen, RayQueryTestAccess::ReadViewport(renderer)) > 1.0,
        "Sleeping must still shade new surfaces without retracing probes");
    camera = eye;
    tick();
    const auto returned = save("sleep-returned");
    std::cout << "DDGI sleep mean absolute RGB8 change static=" << MeanDelta(frozen, stable)
        << " turn/return=" << MeanDelta(frozen, returned) << std::endl;
    Require(status.sleeping && MeanRgb(frozen) > 1 && MeanDelta(frozen, stable) < 0.1 &&
        MeanDelta(frozen, returned) < 0.1, "Cached indirect light was lost or changed while sleeping");

    // The edited source is the actual directional light in the loaded scene.
    auto sun = flecs::entity::null();
    scene.get_world().each([&](flecs::entity e, const LightComponent& light) {
        if (light.type == LightType::Directional && light.primaryDirectional) sun = e;
    });
    Require(IsEntityAlive(sun), "Missing primary sunlight for DDGI wake test");
    const auto source = sun.get<LightComponent>();
    auto changed = source;
    changed.color = {0.05f, 0.1f, 3.0f};
    sun.set<LightComponent>(changed);
    tick();
    Require(!status.sleeping && status.updated && status.valid == status.probeCount && status.responding &&
        HasPass(graph, "DDGI trace"), "Editing sunlight did not resume DDGI with its history intact");
    const auto sweep = (status.probeCount + status.updated - 1) / status.updated;
    for (uint32_t i = 1; i < sweep; ++i) tick();
    const auto awake = save("sleep-wake");
    sun.set<LightComponent>(source);
    Require(MeanDelta(frozen, awake) > 0.1 && state.capabilities.rayQuery.tlasBuilds == builds,
        "New sunlight did not reach receivers or rebuilt static geometry");

    if (id == "color-room") {
        // The manual grid has 1 m near spacing and room to scroll in either direction.
        gi.nearField = true;
        gi.autoBounds = false;
        gi.counts = {8, 4, 6};
        gi.center = {eye[3].x, eye[3].y, eye[3].z};
        gi.size = {16, 8, 12};
        waitForSleep();
        camera[3].x += 1;
        tick();
        Require(!status.sleeping && status.scrolled == 24 && status.nearUpdated && status.updated &&
            HasPass(graph, "DDGI trace"), "Exposing a near-grid slab did not wake DDGI");
        waitForSleep();
        ++state.editor.ddgiResetSequence;
        tick();
        Require(!status.sleeping && status.valid == status.updated && status.valid < status.probeCount &&
            HasPass(graph, "DDGI placement"), "Manual reset did not wake and clear sleeping probes");
    }
    camera = eye;
    gi = original;
    std::cout << "PASS DDGI convergence, cached shading and wake" << std::endl;
}

void CheckSkyRoof(SceneManager& scene, UserState& state, auto& capture) {
    auto ceiling = flecs::entity::null();
    scene.get_world().each([&](flecs::entity entity, const SceneEntityIdentity& identity) {
        if (identity.value == "ceiling") ceiling = entity;
    });
    Require(IsEntityAlive(ceiling) && ceiling.has<EntityStatus>() && ceiling.get<EntityStatus>().should_render,
        "Missing visible ceiling in Color Room");
    auto& gi = state.render.ddgi;
    gi.skyOnly = false;
    gi.skyOcclusion = true;
    // The room is about 10 m high and rotated around Y. Keep both the
    // floor and the roof inside the same grid throughout the geometry edits.
    const auto& roof = ceiling.get<WorldTransform>().matrix[3];
    gi.autoBounds = false;
    gi.center = {roof.x, roof.y - 5.f, roof.z};
    gi.size = {52.f, 12.f, 52.f};
    gi.hysteresis = 0.6f;
    ++state.editor.ddgiResetSequence;
    const auto closed = capture("sky-roof-closed", 12u);
    const auto& stats = state.capabilities.rayQuery;
    const auto count = stats.instanceCount;
    const auto builds = stats.tlasBuilds;
    // No history resets or grid refits between the three captures. Measure
    // the same floor pixels, excluding the ceiling and the newly exposed sky.
    ceiling.get_mut<EntityStatus>().should_render = false;
    ceiling.modified<EntityStatus>();
    const auto open = capture("sky-roof-open", 12u);
    const auto openCount = stats.instanceCount;
    ceiling.get_mut<EntityStatus>().should_render = true;
    ceiling.modified<EntityStatus>();
    const auto restored = capture("sky-roof-restored", 12u);
    Require(openCount < count && stats.instanceCount == count && stats.tlasBuilds >= builds + 2,
        "The edited ceiling did not reach the ray scene");
    auto floorMean = [](const Image& image) {
        const auto begin = image.pixels.size() * 3 / 4;
        double sum = 0;
        for (size_t i = begin; i < image.pixels.size(); ++i) sum += image.pixels[i];
        return sum / (image.pixels.size() - begin);
    };
    const auto a = floorMean(closed), b = floorMean(open), c = floorMean(restored);
    std::cout << "DDGI floor sky visibility RGB8 closed=" << a << " open=" << b
        << " restored=" << c << std::endl;
    Require(b > a + 2 && std::abs(c - a) < 0.5 * (b - a),
        "Removing and restoring the ceiling did not change sky visibility on the floor");
}

void CheckSkyLighting(RenderSystem& renderer, SceneManager& scene, UserState& state, const std::string& id,
    const fs::path& output, auto& tick, auto& capture) {
    auto& render = state.render;
    const auto original = render;
    const auto& graph = renderer.GetFrameGraph();
    const auto& status = state.capabilities.ddgi;
    // Use fixed exposure and only opaque lighting for the controlled comparison.
    // Authored settings get a separate comparison at the end of the scene.
    render.environment = EnvironmentLightingSettings{};
    render.environment.ignoreSceneOverride = render.iblEnabled = true;
    render.environment.diffuseIntensity = id == "main" ? 0.24f : 0.18f;
    render.bloomEnabled = render.volumetricLighting.enabled = render.ssrEnabled = false;
    render.bloomExposure = 4.5f;
    render.toneMapping = ToneMappingSettings{};
    auto& gi = render.ddgi;
    gi = DdgiSettings{};
    gi.enabled = true;
    gi.adaptiveUpdates = false;
    auto matched = [&](const char* name) {
        ++state.editor.ddgiResetSequence;
        return capture(name, 12u);
    };
    Require(gi.skyMode == DdgiSkyMode::LegacyIbl, "Old scenes must keep legacy diffuse IBL");
    const auto legacy = matched("sky-legacy");
    const auto rayCount = status.rayCount;
    MeasureDdgi(graph, status, output / (id + "-ddgi-sky-legacy-timings.csv"), tick, "DDGI sky legacy");
    // Isolate the hand-off from the ordinary bounce cache which must refill.
    gi.intensity = 0;
    tick();
    const auto coldReference = RayQueryTestAccess::ReadViewport(renderer);
    gi.skyMode = DdgiSkyMode::Ddgi;
    tick();
    const auto first = RayQueryTestAccess::ReadViewport(renderer);
    Save(first, output / (id + "-ddgi-sky-initial.png"));
    std::cout << "DDGI sky cold switch RGB8 delta=" << MeanDelta(coldReference, first) << std::endl;
    Require(status.active && status.valid && status.valid < status.probeCount && MeanDelta(coldReference, first) < 0.5,
        "The partial probe grid left dark patches on a cold switch");
    gi.intensity = 1;
    const auto lit = matched("sky-ddgi");
    std::cout << "DDGI sky lit RGB8 legacy=" << MeanRgb(legacy) << " ddgi=" << MeanRgb(lit)
        << " delta=" << MeanDelta(legacy, lit) << " rays=" << status.rayCount << " bytes=" << status.bytes << std::endl;
    Require(status.statsReady && status.rayCount == rayCount && rayCount > 0 &&
        MeanRgb(lit) > 1 && MeanDelta(legacy, lit) > 0.1,
        "Missing diffuse sky takeover or a changed DDGI ray budget");
    // Compare background samples only. Bloom, volumetric lighting and
    // temporal antialiasing are off so foreground changes cannot bleed in.
    const auto depth = RayQueryTestAccess::Read(renderer, true);
    Require(depth.size() * 3 == lit.pixels.size(), "Depth and sky capture resolutions differ");
    size_t background = 0;
    double skyDelta = 0;
    for (size_t i = 0; i < depth.size(); ++i) {
        if (std::bit_cast<float>(depth[i]) < 1.f) continue;
        ++background;
        for (int c = 0; c < 3; ++c) skyDelta += std::abs(legacy.pixels[i * 3 + c] - lit.pixels[i * 3 + c]);
    }
    skyDelta /= 3 * std::max<size_t>(1, background);
    std::cout << "DDGI skybox pixels=" << background << " RGB8 delta=" << skyDelta << std::endl;
    Require((id != "color-room" || background > 1000) && skyDelta < 1, "Sky takeover affected the visible skybox");
    MeasureDdgi(graph, status, output / (id + "-ddgi-sky-timings.csv"), tick, "DDGI sky enabled");
    const float specular = render.environment.specularIntensity;
    render.environment.specularIntensity = 0;
    const auto noSpecular = matched("sky-no-specular");
    std::cout << "DDGI sky specular IBL RGB8 delta=" << MeanDelta(lit, noSpecular) << std::endl;
    Require(MeanDelta(lit, noSpecular) > 0.01, "Diffuse takeover suppressed specular IBL");
    render.environment.specularIntensity = specular;
    gi.skyContribution = 0;
    const auto zeroContribution = matched("sky-zero-contribution");
    std::cout << "DDGI sky legacy / zero contribution RGB8 delta=" << MeanDelta(legacy, zeroContribution) << std::endl;
    Require(MeanDelta(legacy, zeroContribution) < 0.5, "Zero takeover failed to restore legacy IBL");
    gi.skyContribution = 1;
    gi.skyOnly = true;
    const auto only = matched("sky-only");
    gi.intensity = DdgiSettings::kMaxIntensity;
    const auto maxGain = matched("sky-only-max-gain");
    Require(MeanRgb(only) > 0.1 && MeanDelta(only, maxGain) < 0.1, "Sky irradiance depends on DDGI strength");
    gi.intensity = 1;
    gi.skyRadianceClamp = DdgiSettings::kMinRadianceClamp;
    const auto clamped = matched("sky-clamped");
    Require(MeanRgb(clamped) <= MeanRgb(only) + 0.1, "Lower sky clamp increased irradiance");
    gi.skyRadianceClamp = DdgiSettings{}.skyRadianceClamp;
    gi.skyIntensity = 0;
    const auto black = matched("sky-zero-intensity");
    std::cout << "DDGI sky isolated mean RGB8 unit=" << MeanRgb(only) << " clamped=" << MeanRgb(clamped) << " zero=" << MeanRgb(black)
        << " gain delta=" << MeanDelta(only, maxGain) << std::endl;
    Require(MeanRgb(black) < 0.5, "Disabled sky injection left stale irradiance in the sky-only view");
    gi.skyIntensity = 1;
    render.iblEnabled = false;
    const auto noIbl = matched("sky-ibl-off");
    std::cout << "DDGI sky IBL disabled RGB8 mean=" << MeanRgb(noIbl) << std::endl;
    Require(MeanRgb(noIbl) < 0.5, "IBL master switch did not disable DDGI sky injection");
    render.iblEnabled = true;
    gi.skyOnly = false;
    gi.skyOcclusion = true;
    const auto visibility = matched("sky-visibility");
    const auto [low, high] = std::minmax_element(visibility.pixels.begin(), visibility.pixels.end());
    Require(*high - *low > 8, "Missing directional sky visibility");
    render.bloomExposure = 0.5f;
    render.toneMapping.acesEnabled = false;
    const auto unchanged = matched("sky-visibility-low-exposure");
    Require(MeanDelta(visibility, unchanged) < 0.1, "Scene exposure changed the sky visibility display");
    render.bloomExposure = 4.5f;
    render.toneMapping = ToneMappingSettings{};
    // A settled atlas must keep responding to receiver-only controls without
    // retracing. Changes to the source environment must wake both levels.
    gi.nearField = gi.adaptiveUpdates = true;
    gi.skyOcclusion = false;
    gi.skyOnly = true;
    unsigned frames = 0;
    do {
        tick();
        ++frames;
    } while (!status.sleeping && frames < 360);
    std::cout << "DDGI sky dual sleep frames=" << frames << " drift=" << status.drift << std::endl;
    Require(status.sleeping && status.nearValid && !status.rayCount && !status.updated && graph.warnings.empty(),
        "The two sky layers failed to settle");
    const auto settled = RayQueryTestAccess::ReadViewport(renderer);
    gi.skyIntensity = 4;
    tick();
    const auto boosted = RayQueryTestAccess::ReadViewport(renderer);
    Require(status.sleeping && MeanRgb(boosted) > MeanRgb(settled) + 0.1,
        "Sky intensity failed to update from the sleeping atlas");
    render.environment.rotationDegrees = 90;
    tick();
    Require(!status.sleeping && status.updated && status.nearUpdated && status.responding && graph.warnings.empty(),
        "Rotating the sky did not wake both grids");
    render.environment.rotationDegrees = 0;
    gi.skyIntensity = 1;
    if (id == "color-room") {
        // A stationary procedural sky should settle just like a static HDRI.
        // Advance authored time manually so this works with the zero-dt test clock.
        auto& atmosphere = render.environment.atmosphere;
        const auto& sky = state.capabilities.skybox;
        atmosphere.enabled = atmosphere.useTimeOfDay = true;
        atmosphere.windSpeed = 0.f;
        atmosphere.timeHours = 12.f;
        for (unsigned i = 0; i < 600; ++i) {
            tick();
            if (sky.dynamicSky && !sky.updatingIbl && status.sleeping) break;
        }
        Require(sky.dynamicSky && !sky.updatingIbl && status.sleeping && status.driftReady,
            "A stationary procedural sky did not settle");
        atmosphere.cloudShadow = 0.25f;
        tick();
        Require(!status.sleeping && status.updated && status.nearUpdated && status.responding,
            "Changing only cloud shadows did not wake both DDGI layers");
        for (unsigned i = 0; i < 48; ++i) {
            atmosphere.timeHours += 0.003f;
            tick();
            Require(!status.sleeping && status.updated && status.nearUpdated && !status.placementRays &&
                status.valid == status.probeCount && status.driftReady && std::isfinite(status.drift) &&
                graph.warnings.empty(), "Moving the sun discarded DDGI history or stalled the probe update");
        }
        atmosphere = AtmosphereSettings{};
        for (unsigned i = 0; i < 600; ++i) {
            tick();
            if (!sky.dynamicSky && !sky.updatingIbl && !sky.loading) break;
        }
        Require(!sky.dynamicSky && !sky.updatingIbl && !sky.loading && sky.error.empty(),
            "Restoring the HDRI failed after dynamic DDGI");
    }
    gi.nearField = gi.adaptiveUpdates = gi.skyOnly = false;
    if (id == "color-room") {
        CheckSkyRoof(scene, state, capture);
        const auto saved = gi;
        gi.schedule = DdgiSchedule::LocalPriority;
        auto localCapture = [&](const std::string& name, uint32_t sweeps) { return capture("local-"+name,sweeps); };
        CheckSkyRoof(scene, state, localCapture);
        gi = saved;
    }

    // Outside a manual volume, even a full takeover must match ordinary IBL.
    gi.skyOcclusion = false;
    gi.autoBounds = false;
    gi.center = {1000.f, 1000.f, 1000.f};
    gi.skyMode = DdgiSkyMode::LegacyIbl;
    const auto outsideLegacy = capture("sky-legacy-outside");
    gi.skyMode = DdgiSkyMode::Ddgi;
    const auto outside = capture("sky-ddgi-outside");
    std::cout << "DDGI sky outside RGB8 delta=" << MeanDelta(outsideLegacy, outside) << std::endl;
    Require(MeanDelta(outsideLegacy, outside) < 0.5 && status.inactive == status.probeCount && !status.rayCount,
        "Outside receivers lost legacy diffuse lighting");
    render = original;
    std::cout << "PASS DDGI sky takeover, visibility and fallback" << std::endl;
}

void CheckSsgiSky(RenderSystem& renderer, UserState& state, const fs::path& output, auto& tick) {
    auto& render = state.render;
    const auto original = render;
    render.environment = EnvironmentLightingSettings{};
    render.environment.ignoreSceneOverride = render.iblEnabled = true;
    render.environment.diffuseIntensity = 0.18f;
    render.bloomEnabled = render.volumetricLighting.enabled = render.ssrEnabled = false;
    render.bloomExposure = 4.5f;
    render.toneMapping = ToneMappingSettings{};
    // Exercise SSGI both on its own and as the fallback for unavailable DDGI.
    render.ddgi.enabled = !state.capabilities.rayQueryEnabled;
    auto& gi = render.ssgi;
    gi = ScreenSpaceGiSettings{};
    gi.enabled = true;
    gi.intensity = 0.f; // Isolate the diffuse environment hand-off from local bounce.
    const auto& graph = renderer.GetFrameGraph();
    auto capture = [&](const std::string& name = {}) {
        for (int i = 0; i < 8; ++i) tick();
        const bool cascades = gi.method == ScreenSpaceGiMethod::RadianceCascades;
        Require(!state.capabilities.ddgi.active && !HasPass(graph, "DDGI composite") && graph.warnings.empty() &&
            HasPass(graph, "SSGI upsample / HDR composition") && HasPass(graph, "SSGI ray trace") != cascades &&
            HasPass(graph, "RC irradiance resolve") == cascades, "Incorrect SSGI sky rendering path");
        auto image = RayQueryTestAccess::ReadViewport(renderer);
        if (!name.empty()) Save(image, output / ("color-room-ssgi-sky-" + name + ".png"));
        return image;
    };
    Require(gi.skyMode == SsgiSkyMode::LegacyIbl, "SSGI changed legacy sky defaults");
    const auto legacy = capture("legacy");
    const auto depth = RayQueryTestAccess::Read(renderer, true);
    Require(depth.size() * 3 == legacy.pixels.size(), "SSGI depth and color resolution mismatch");
    render.environment.diffuseIntensity = 0.f;
    const auto noDiffuse = capture();
    render.iblEnabled = false;
    const auto noIbl = capture();
    Require(MeanDelta(legacy, noDiffuse) > 0.1 && MeanDelta(noDiffuse, noIbl) > 0.01,
        "Color Room needs both diffuse and specular IBL to test SSGI sky takeover");
    render.environment.diffuseIntensity = 0.18f;
    gi.skyMode = SsgiSkyMode::Ssgi;
    for (auto method : {ScreenSpaceGiMethod::VisibilitySlices, ScreenSpaceGiMethod::RayMarch,
                        ScreenSpaceGiMethod::RadianceCascades}) {
        gi.method = method;
        const std::string label = method == ScreenSpaceGiMethod::VisibilitySlices ? "slices" :
            method == ScreenSpaceGiMethod::RayMarch ? "rays" : "cascades";
        render.iblEnabled = true;
        gi.skyContribution = 0.f;
        Require(MeanDelta(legacy, capture()) < 0.5, "Zero SSGI sky contribution changed legacy lighting");
        gi.skyContribution = 1.f;
        gi.skyIntensity = 0.f;
        Require(MeanDelta(noDiffuse, capture()) < 0.5,
            "SSGI left legacy diffuse sky in the base pass or suppressed specular IBL");
        gi.skyIntensity = 1.f;
        const auto lit = capture(label + "-lit");
        Require(MeanDelta(lit, legacy) > 0.1 && MeanRgb(lit) > MeanRgb(noDiffuse) + 0.1,
            "SSGI did not replace legacy diffuse lighting with visible sky light");
        gi.skyOnly = true;
        const auto only = capture(label + "-only");
        gi.intensity = ScreenSpaceGiSettings::kMaxIntensity;
        const auto boosted = capture();
        gi.intensity = 0.f;
        Require(MeanRgb(only) > 0.1 && MeanDelta(only, boosted) < 0.5, "SSGI sky depends on local bounce strength");
        render.iblEnabled = false;
        Require(MeanRgb(capture()) < 0.5, "SSGI sky-only view ignored disabled IBL");
        gi.skyOnly = false;
        Require(MeanDelta(noIbl, capture()) < 0.5, "SSGI injected sky lighting with IBL disabled");
        render.iblEnabled = true;
        gi.skyOcclusion = true;
        const auto visibility = capture(label + "-visibility");
        gi.skyOcclusion = false;
        unsigned low = 255, high = 0;
        size_t background = 0;
        double skyDelta = 0;
        for (size_t i = 0; i < depth.size(); ++i) {
            const auto p = i * 3;
            if (std::bit_cast<float>(depth[i]) >= 1.f) {
                ++background;
                for (int c = 0; c < 3; ++c)
                    skyDelta += std::abs(legacy.pixels[p + c] - lit.pixels[p + c]);
                continue;
            }
            const unsigned v = visibility.pixels[p];
            low = std::min(low, v);
            high = std::max(high, v);
        }
        Require(background > 1000 && skyDelta / (3 * background) < 1, "SSGI changed the visible skybox");
        Require(high > low + 8 && MeanDelta(visibility, only) > 1,
            "SSGI visibility did not show a distinct occlusion signal on opaque surfaces");
        std::cout << "PASS SSGI sky " << label << " legacy delta=" << MeanDelta(lit, legacy)
            << " isolated RGB8=" << MeanRgb(only) << " visibility=" << low << ".." << high << std::endl;
    }
    render = original;
}

void CheckDdgi(RenderSystem& renderer, SceneManager& scene, UserState& state, glm::mat4& camera,
    const std::string& id, const fs::path& output, const Image& baseline, bool hardware, auto& tick) {
    auto& settings = state.render.ddgi;
    const auto original = settings;
    const auto& status = state.capabilities.ddgi;
    const auto& as = state.capabilities.rayQuery;
    const auto& graph = renderer.GetFrameGraph();
    Require(!status.active && !HasPass(graph, "DDGI trace"), "DDGI ran before activation");
    settings = DdgiSettings{};
    settings.enabled = true;
    // Keep the continuous-update reference and earlier sweep tests deterministic.
    settings.adaptiveUpdates = false;
    const uint32_t count = settings.counts[0] * settings.counts[1] * settings.counts[2];
    const auto sweep = (count + settings.probesPerFrame - 1) / settings.probesPerFrame;
    auto capture = [&](const std::string& name, uint32_t sweeps = 2) {
        // Allow both the probe sweeps and frame-slot counter readbacks to finish.
        for (uint32_t i = 0; i < std::max(8u, sweeps * sweep); ++i) tick();
        const bool active = hardware && settings.enabled;
        if (status.active != active) std::cerr << name << ": " << status.message << std::endl;
        Require(status.active == active && HasPass(graph, "DDGI placement") == active &&
            HasPass(graph, "DDGI trace") == active &&
            HasPass(graph, "DDGI integrate") == active && HasPass(graph, "DDGI composite") == active,
            "Wrong DDGI pass selection");
        Require(!HasPass(graph, "Ray Query trace"), "DDGI triggered the full-screen ray diagnostic");
        Require(state.render.ssgi.enabled && HasPass(graph, "SSGI ray trace") != active, "Incorrect SSGI fallback");
        for (const auto& warning : graph.warnings) std::cerr << warning << std::endl;
        Require(graph.warnings.empty(), "DDGI frame graph warning");
        auto image = RayQueryTestAccess::ReadViewport(renderer);
        Save(image, output / (id + "-ddgi-" + name + ".png"));
        return image;
    };
    const auto lit = capture("lit");
    if (hardware) {
        std::cout << "DDGI probes=" << status.probeCount << " valid=" << status.valid
            << " updated=" << status.updated << " rays=" << status.rayCount << " bytes=" << status.bytes
            << " inactive=" << status.inactive << " relocated=" << status.relocated << std::endl;
        Require(status.probeCount == count && status.valid == count && status.bytes &&
            status.updated == uint32_t(settings.probesPerFrame) &&
            status.statsReady && status.rayCount && status.rayCount <= status.updated * settings.raysPerProbe &&
            status.rayCount % settings.raysPerProbe == 0 && status.inactive + status.relocated <= count,
            "Incorrect DDGI probe budget");
        const auto builds = as.tlasBuilds;
        const auto bottomBuilds = as.blasBuilds;
        MeasureDdgi(graph, status, output / (id + "-ddgi-timings.csv"), tick);

        // Keep SSGI requested throughout. Zero intensity isolates the exact
        // same Deferred base lighting without accidentally adding SSGI.
        settings.intensity = 0;
        const auto direct = capture("base");
        settings.indirectOnly = true;
        const auto black = capture("zero");
        settings.intensity = 1;
        const auto indirect = capture("indirect");
        const auto stable = capture("stable");
        camera[0] *= -1;
        camera[2] *= -1;
        const auto back = capture("back");
        camera[0] *= -1;
        camera[2] *= -1;
        const auto returned = capture("returned");
        std::cout << "DDGI mean absolute RGB8 change lit/base=" << MeanDelta(lit, direct)
            << " indirect/zero=" << MeanDelta(indirect, black) << " static=" << MeanDelta(stable, indirect)
            << " turn/return=" << MeanDelta(stable, returned) << std::endl;
        Require(MeanDelta(lit, direct) > 0.3 && MeanDelta(indirect, black) > 1.0, "No diffuse bounce in the viewport");
        Require(MeanDelta(back, stable) > 1, "Camera rotation did not change visible receivers");
        Require(MeanDelta(stable, indirect) < 6 && MeanDelta(stable, returned) < 8, "Unstable DDGI with static lighting");
        Require(as.tlasBuilds == builds && as.blasBuilds == bottomBuilds, "Camera motion rebuilt DDGI geometry");
        ++state.editor.ddgiResetSequence;
        tick();
        Require(status.valid == status.updated && status.valid < count, "Probe history reset was ignored");
        uint32_t peakPlacement = 0;
        for (uint32_t i = 0; i < 2 * sweep; ++i) {
            tick();
            if (status.statsReady) peakPlacement = std::max(peakPlacement, status.placementRays);
        }
        std::cout << "DDGI peak placement rays after reset=" << peakPlacement << std::endl;
        Require(peakPlacement && peakPlacement <= 52 * status.updated, "Placement was skipped or exceeded its budget");
        const auto defaults = settings;
        bool surveyed = false;
        for (uint32_t i = 0; i < 2 * sweep; ++i) {
            settings.feedback += 0.01f;
            settings.clearance += 0.005f;
            tick();
            Require(status.valid == count, "Live tuning restarted the probe sweep");
            surveyed |= status.statsReady && status.placementRays > 0;
        }
        Require(surveyed, "Clearance edits did not refresh cached probe placements");
        settings = defaults;
        const auto singleGrid = CheckBounceModes(state, capture);
        CheckNearField(state, camera, id, singleGrid, graph, output / (id + "-ddgi-near-timings.csv"), tick, capture);
        CheckAdaptiveUpdates(renderer, scene, state, camera, id, output, singleGrid.late, tick);
        CheckSkyLighting(renderer, scene, state, id, output, tick, capture);
        if (id == "main") CheckLargeScene(renderer, scene, state, camera, tick, capture);
        if (id == "color-room") {
            CheckOffscreenBounce(scene, state, camera, capture, tick, renderer, output);
            CheckProbePlacement(scene, state, camera, capture);
            settings.schedule = DdgiSchedule::LocalPriority;
            auto localCapture = [&](const std::string& name) { return capture("local-"+name); };
            CheckProbePlacement(scene, state, camera, localCapture);
            settings.schedule = DdgiSchedule::RoundRobin;
        }

        settings.counts = {8, 4, 6};
        settings.raysPerProbe = 32;
        settings.probesPerFrame = 64;
        capture("low-budget");
        Require(status.probeCount == 192 && status.updated == 64 && status.statsReady &&
            status.rayCount && status.rayCount <= 2048 && status.rayCount % 32 == 0, "DDGI budget change ignored");
        settings.autoBounds = false;
        settings.center = {1000, 1000, 1000};
        const auto outside = capture("outside");
        Require(MeanDelta(outside, black) < 0.5, "Indirect light leaked outside the manual volume");
        Require(status.statsReady && status.inactive == status.probeCount && !status.rayCount,
            "Distant empty cells still traced lighting rays");

        // The regular editor can start with SSGI disabled. No motion-vector
        // or screen-space GI resources should be required for probe shading.
        settings.autoBounds = true;
        state.render.ssgi.enabled = false;
        for (bool taa : {false, true}) {
            state.render.taaEnabled = taa;
            for (int i = 0; i < 12; ++i) tick();
            Require(status.active && status.valid == status.probeCount && HasPass(graph, "DDGI composite") &&
                !HasPass(graph, "SSGI ray trace") && graph.warnings.empty(), "DDGI depends on SSGI");
            const auto standalone = RayQueryTestAccess::ReadViewport(renderer);
            Require(MeanDelta(standalone, black) > 1, "Missing standalone probe lighting");
        }
        state.render.taaEnabled = false;
        state.render.ssgi.enabled = true;
        std::cout << "PASS standalone DDGI with and without TAA" << std::endl;
    } else {
        Require(!status.bytes && !as.bytes && Difference(lit, baseline) < 0.02, "Unavailable DDGI did not fall back to SSGI");
        settings.showProbes = settings.nearField = true;
        const auto fallback = capture("fallback-stable", 4);
        Require(!status.statsReady && !status.rayCount && !status.placementRays && !status.nearCount &&
            MeanDelta(lit, fallback) < 1, "Probe visualization changed fallback lighting");
        settings.skyMode = DdgiSkyMode::Ddgi;
        settings.skyOnly = true;
        const auto skyFallback = capture("sky-fallback");
        Require(!status.active && !status.bytes && MeanDelta(fallback, skyFallback) < 1,
            "An unavailable probe sky mode modified the fallback viewport");
        if (id == "main") {
            const auto saved = state.render;
            auto light = scene.create_light_entity("DI fallback", LightType::Point,
                {0, 1, 0}, 4.f, camera, 24.f);
            const auto reference = capture("local-raster");
            state.render.independentEmitters = state.render.unifiedDi = true;
            state.render.adaptiveUnifiedDi = state.render.enhancedEmitterDi = state.render.stableEmitterDi = false;
            settings.restirDi = settings.restirV2 = true;
            const auto requested = capture("local-unavailable");
            const auto& di = state.capabilities.emitters;
            Require(!di.unifiedActive && !di.restirActive && !di.bytes &&
                MeanDelta(reference, skyFallback) > .2 && MeanDelta(reference, requested) < 1,
                "Unavailable unified DI removed or changed raster point lighting");
            state.render.adaptiveUnifiedDi = true;
            const auto adaptive = capture("local-adaptive-unavailable", 1);
            Require(!di.unifiedActive && !di.restirActive && !di.bytes && MeanDelta(reference, adaptive) < 1,
                "Unavailable adaptive DI removed or changed raster point lighting");
            state.render.enhancedEmitterDi = true;
            const auto enhanced = capture("local-enhanced-unavailable", 1);
            Require(!di.unifiedActive && !di.restirActive && !di.bytes && MeanDelta(reference, enhanced) < 1,
                "Unavailable enhanced DI removed or changed raster point lighting");
            state.render.stableEmitterDi = true;
            const auto stable = capture("local-stable-unavailable", 1);
            Require(!di.unifiedActive && !di.restirActive && !di.bytes && MeanDelta(reference, stable) < 1,
                "Unavailable stable highlights removed or changed raster point lighting");
            state.render.localSpecularVisibility = true;
            for (bool debug : {false, true}) {
                state.render.localVisibilityOnly = debug;
                const auto image = capture(debug ? "local-debug-unavailable" : "local-visibility-unavailable", 1);
                Require(!di.unifiedActive && !di.restirActive && !di.bytes && !as.bytes &&
                    MeanDelta(reference, image) < 1,
                    "Unavailable local visibility or its debug view replaced raster point lighting");
            }
            light.destruct();
            state.render = saved;
            std::cout << "PASS unified DI raster fallback" << std::endl;
        }
    }
    settings = original;
    const auto off = capture("off");
    Require(!status.bytes && !status.statsReady && Difference(off, baseline) < 0.02,
        "Disabling DDGI did not restore the SSGI viewport");
    std::cout << "PASS DDGI " << id << (hardware ? " hardware" : " fallback") << std::endl;
}

// Exercise material routing even on machines without hardware ray queries.
void CheckEmitterMaterials() {
    EngineModel model;
    auto& source = model.materials.emplace_back();
    source.fromGltf = true;
    source.emissiveFactor = {0.f, .4f, 0.f, 0.f};
    source.baseColorTexture = 0;
    auto& mesh = model.meshes.emplace_back();
    mesh.positions = {{0,0,0}, {.2f,0,0}, {0,0,.2f}};
    mesh.indices = {0,1,2};
    RenderBatch lamp{};
    lamp.transform = glm::translate(glm::mat4(1), glm::vec3(-120, 5, 700));
    lamp.isStatic = true;
    const RenderBatch* batches[]{&lamp};
    RayQueryGeometry geometry[1]{};
    geometry[0].generation = 1;
    geometry[0].texcoords = 4;
    DdgiTexture textures[]{DdgiTexture(16*16, 0xff336699u), DdgiTexture(16*16, 0xff446688u)};
    auto build = [&](bool sampleEmitters = true) { return BuildDdgiMaterials(batches, geometry, model, textures, sampleEmitters); };
    auto ordinary = [](const DdgiMaterialData& table) {
        return !table.emitterCount && table.texels[0] == 0 && table.materials[0].emission.g == .4f;
    };
    Require(ordinary(build(false)), "Disabled explicit sampling must preserve probe-hit emission");
    const auto sampled = build();
    const auto first = sampled.materials[0].firstTexel;
    std::unordered_set<std::uint64_t> owned;
    lamp.entityId = 17;
    const auto shared = BuildDdgiMaterials(batches, geometry, model, textures, true, nullptr, false, false, &owned);
    const auto emission = shared.materials[0].emission;
    Require(owned.size() == 1 && owned.contains(17) && emission.g == .4f && emission.w < 0 &&
        -1.f - emission.w == sampled.materials[0].emission.w && shared.texels == sampled.texels,
        "Independent emitter tagging lost cached hit emission, F0 or index");
    Require(sampled.emitterCount == 1 && sampled.materials[0].emission.g == 0 &&
        first && sampled.texels.at(2 * first) == 0xff336699u && sampled.texels[0] &&
        sampled.texels.size() == 2 * (first + 256) &&
        MovedDdgiEmitter(batches, model), "Dim emitter was missed, counted twice or corrupted the texture table");
    // Toggle without changing any source, including the texture. The previous
    // index must not suppress hit emission or leave the maps at old offsets.
    const auto disabled = BuildDdgiMaterials(batches, geometry, model, textures, false, sampled.cache.get());
    Require(ordinary(disabled) && !disabled.reuseTexels && !disabled.reuseEmitters &&
        disabled.texels.at(2 * disabled.materials[0].firstTexel) == 0xff336699u,
        "Disabling explicit sampling left stale emission or texture offsets");
    const auto restored = BuildDdgiMaterials(batches, geometry, model, textures, true, disabled.cache.get());
    Require(restored.emitterCount == 1 && restored.materials[0].emission.g == 0 &&
        restored.materials[0].firstTexel == first && restored.texels == sampled.texels,
        "Re-enabling explicit sampling failed to restore the emitter table");
    // Mirror the shader's absolute uvec2/word addressing for the cell containing the lamp.
    const auto hash = (std::uint32_t(-15) * 73856093u) ^ (87u * 83492791u);
    const auto bucket = 2 * (sampled.texels[0] + (hash & sampled.texels[1]));
    const auto begin = sampled.texels.at(bucket);
    const auto end = sampled.texels.at(bucket + 1);
    Require(begin < end && end <= 2 * first &&
        std::bit_cast<float>(sampled.texels.at(2 * sampled.texels.at(begin) + 1)) == 5.f,
        "The emitter index overlaps a texture map or points to a stale light");

    RenderBatch prop = lamp;
    prop.isStatic = false;
    prop.materialInstance = MakeMaterialInstance(source);
    prop.materialInstance->emissiveFactor = glm::vec3(.75f);
    const RenderBatch* reordered[]{&prop, &lamp};
    const auto refresh = [&] {
        return BuildDdgiMaterials(reordered, geometry, model, textures, true, sampled.cache.get());
    };
    prop.entityId = 22;
    const auto reorderedTable = BuildDdgiMaterials(reordered, geometry, model, textures, true, shared.cache.get(), false, false, &owned);
    Require(reorderedTable.reuseEmitters && owned.size() == 1 && owned.contains(17) &&
        reorderedTable.materials[0].emission.w >= 0 && reorderedTable.materials[0].emission.g == .75f &&
        reorderedTable.materials[1].emission.w < 0, "Incorrect ownership of a dynamic copy of the same material");
    const auto attached = refresh();
    Require(attached.reuseEmitters && attached.reuseTexels && attached.texels.empty() &&
        attached.emitterCount == 1 && attached.materials[0].emission.g == .75f &&
        attached.materials[1].emission.g == 0 && attached.materials[1].firstTexel == first,
        "Reordering dynamic instances must update hit materials without re-sampling static lights");
    textures[0][0] = 0xffabcdefu;
    const auto replaced = refresh();
    Require(replaced.reuseEmitters && !replaced.reuseTexels && replaced.texels.at(2 * first) == 0xffabcdefu &&
        std::equal(sampled.texels.begin(), sampled.texels.begin() + 2 * first, replaced.texels.begin()),
        "Recycling a texture slot reused old pixels or rebuilt the static grid");
    textures[0][0] = 0xff336699u;
    ++geometry[0].generation;
    Require(!refresh().reuseEmitters, "Recycling a mesh slot retained the previous emitter");
    --geometry[0].generation;
    lamp.transform[3].y += 1.f;
    Require(!refresh().reuseTexels, "A moved light left its old position in the index");
    lamp.transform[3].y -= 1.f;
    lamp.materialInstance = prop.materialInstance;
    Require(!refresh().reuseEmitters, "An emissive override left stale light intensity");
    lamp.materialInstance.reset();
    lamp.isStatic = false;
    Require(ordinary(build()) && !MovedDdgiEmitter(batches, model) && !refresh().reuseEmitters,
        "Dynamic glow retained a static light");
    lamp.isStatic = true;
    source.emissiveTexture = 0;
    Require(ordinary(build()), "A texture mask was replaced with a uniform emitter");
    source.emissiveTexture = -1;
    const auto originalTransform = lamp.transform;
    lamp.transform = glm::scale(lamp.transform, glm::vec3(20));
    const auto broad = build();
    const auto broadAgain = BuildDdgiMaterials(batches, geometry, model, textures, true, broad.cache.get());
    Require(ordinary(broad) && broadAgain.reuseEmitters && broadAgain.materials[0].emission.g == .4f,
        "A cached area light lost its hit emission");

    // Revealing an accessory introduces a new texture. A subsequent change
    // to just the TLAS order should preserve both the light grid and maps.
    lamp.transform = originalTransform;
    model.materials.emplace_back().baseColorTexture = 1;
    prop.materialIndex = 1;
    const auto accessory = refresh();
    const RenderBatch* swapped[]{&lamp, &prop};
    const auto remap = BuildDdgiMaterials(swapped, geometry, model, textures, true, accessory.cache.get());
    Require(accessory.reuseEmitters && !accessory.reuseTexels && remap.reuseTexels &&
        remap.materials[0].firstTexel == first && remap.materials[1].firstTexel == accessory.materials[0].firstTexel &&
        accessory.texels.at(2 * remap.materials[1].firstTexel) == 0xff446688u,
        "A newly visible texture or instance reorder broke the cached map offsets");
}

int main(int argc, char** argv) try {
    const auto args = apps::CommandLinePaths(argc, argv);
    const auto output = fs::absolute(args.at(1));
    const bool hardware = args.at(2) == "hardware";
    CheckTexturePacking();
    CheckEmitterMaterials();
    apps::UseRepositoryAssets(args.front());
    const auto project = ProjectDescriptor::Load("Projects/Sponza/Sponza.steerproj");
    Require(project.scenes.at(0).id == "main" && project.scenes.at(2).id == "color-room",
        "Expected Sponza levels 1 and 3 to be Main and Color Room");
    fs::current_path(project.assetRoot.parent_path());

    UserState state;
    auto rendererState = state.Renderer();
    auto sceneState = state.Scene();
    SceneManager scene;
    scene.SetState(&sceneState);
    scene.Init();
    bool running = true;
    RenderSystem renderer(running, &scene);
    renderer.SetState(&rendererState);
    renderer.ConfigureHost(false, false, false);
    renderer.SetSkyboxPath(SceneSkyboxPath(project.assetRoot, project.Scene("main").path));
    renderer.Init();
    ImGui::GetIO().IniFilename = nullptr;
    auto window = renderer.GetGLFWWindow();
    glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
    glfwSetWindowSize(window, 1280, 720);
    renderer.SetFrameGraphProfiling(true);
    Require(state.editor.rayQueryView == RayQueryView::Off, "Debug view must default to off");
    Require(!state.render.ddgi.enabled, "DDGI must default to off");

    uint64_t mainTriangles = 0;
    for (const std::string id : {"main", "color-room"}) {
        std::cout << "Loading Sponza / " << id << std::endl;
        if (id == "color-room") {
            // Reuse the device and renderer so a stale TLAS from Main will be observable.
            renderer.ClearSceneTransientResources();
            scene.Shutdown();
            scene.Init();
            renderer.SetActiveScene(&scene, nullptr);
        }
        InstantiateSceneDocument(project.ReadScene(id), scene, renderer);
        const auto authoredGi = state.render.ddgi;
        const auto authoredEnvironment = state.render.environment;
        const auto authoredFog = state.render.volumetricLighting;
        const auto authoredExposure = state.render.bloomExposure;
        auto roomSun = flecs::entity::null();
        LightComponent authoredSun{};
        // Keep the original benchmark lighting stable across editor saves.
        // The live scene's lighting gets its own comparison below.
        if (id == "main") {
            state.render.environment.diffuseIntensity = 0.24f;
            state.render.volumetricLighting.density = 0.007f;
            state.render.volumetricLighting.scatteringStrength = 0.42f;
        } else {
            // Use a lit control for the spacing/sky checks. A zero-dt run
            // otherwise freezes the newly authored atmosphere at midnight.
            // The authored comparison below restores the original environment.
            state.render.environment.atmosphere.enabled = false;
            state.render.bloomExposure = 4.5f;
            state.render.environment.intensity = 0.57f;
            state.render.environment.diffuseIntensity = 0.18f;
            // Match the oblique illumination used by the original spacing
            // fixture. Vertical sun leaves both fine grids almost unlit.
            roomSun = scene.find_entity("MainSun");
            Require(IsEntityAlive(roomSun) && roomSun.has<LightComponent>(), "Missing Color Room sun");
            authoredSun = roomSun.get<LightComponent>();
            auto reference = authoredSun;
            reference.direction = {-0.489768f, -0.502694f, -0.712338f};
            roomSun.set<LightComponent>(reference);
        }
        // Isolate query/debug and DDGI ownership of the acceleration structures.
        // Hybrid reflections and the Color Room's contact shadows would
        // independently keep the TLAS alive with both off.
        state.render.reflections.mode = ReflectionMode::Ssr;
        state.render.contactShadows.mode = DirectionalShadowMode::Cascades;
        // An authored RTGI override also keeps the TLAS alive and takes
        // priority over DDGI. Start both comparison paths from SSGI.
        state.render.rtgi.enabled = false;
        state.render.giLighting = {};
        state.render.giEnabled = true;
        state.render.ddgi = DdgiSettings{};
        state.render.path = RenderPath::Deferred;
        state.render.particlesEnabled = false;
        state.render.vsyncEnabled = false;
        state.render.superResolution = SuperResolution::Off;
        state.render.taaEnabled = false;
        state.render.eyeAdaptation.enabled = false;
        state.render.ssgi.enabled = true;
        state.render.ssgi.method = ScreenSpaceGiMethod::VisibilitySlices;
        state.render.ssgi.indirectOnly = false;
        state.editor.editorViewportGrid = false;
        state.editor.editorViewportSkybox = true;
        state.editor.editorViewportBackdrop = false;
        auto camera = FindGameCameraEntity(scene.get_world()).get<GameCameraComponent>().freeTransform;
        if (id == "main") {
            // Look down the atrium rather than at the floor.
            camera = glm::inverse(glm::lookAt(glm::vec3(-25.17f, 5, -2.57f),
                glm::vec3(9.83f, 3, -3.07f), glm::vec3(0, 1, 0)));
        } else {
            // Keep the floor in the fine volume regardless of the saved editor pose.
            const glm::vec3 eye(-3.4663f, 5.7572f, -5.3805f);
            camera = glm::inverse(glm::lookAt(eye, eye + glm::vec3(0.6053f, -0.055f, -0.794f), glm::vec3(0, 1, 0)));
        }
        const auto& stats = state.capabilities.rayQuery;
        const auto& graph = renderer.GetFrameGraph();
        auto tick = [&] {
            glfwPollEvents();
            renderer.BeginGameFrame();
            scene.Update(0);
            state.camera.RequestFree();
            Require(state.camera.SetFreeTransform(camera), "Set test camera");
            renderer.Update(0);
            Require(running, "Renderer stopped");
        };
        if (id == "color-room" && hardware) {
            // Main was still tracing when this scene was loaded.
            for (int i = 0; i < 4; ++i) tick();
            Require(stats.active && stats.triangleCount != mainTriangles, "Stale TLAS after scene switch");
            state.editor.rayQueryView = RayQueryView::Off;
        }
        for (int i = 0; i < 12; ++i) tick();
        std::cout << "Device " << graph.profileContext.device << " / " << stats.message << std::endl;
        Require(state.capabilities.rayQueryEnabled == hardware, "Unexpected ray query capability");
        Require(!stats.active && !HasPass(graph, "Ray Query trace"), "Trace pass present before activation");
        Require(graph.profileContext.width == 1280 && graph.profileContext.height == 720, "Unexpected resolution");
        RayQueryTestAccess::EnableCapture(renderer);
        auto capture = [&](RayQueryView mode, const std::string& name) {
            state.editor.rayQueryView = mode;
            for (int i = 0; i < 8; ++i) tick();
            const bool active = hardware && mode != RayQueryView::Off;
            if (stats.active != active) std::cerr << name << ": " << stats.message << std::endl;
            Require(stats.active == active && HasPass(graph, "Ray Query trace") == active, "Wrong trace state");
            for (const auto& warning : graph.warnings) std::cerr << warning << std::endl;
            Require(graph.warnings.empty(), "Frame graph reported a warning");
            if (!active) Require(HasPass(graph, "SSGI ray trace"), "Lost the configured SSGI path");
            auto image = RayQueryTestAccess::ReadViewport(renderer);
            Save(image, output / (id + "-" + name + ".png"));
            const auto [low, high] = std::minmax_element(image.pixels.begin(), image.pixels.end());
            Require(*high - *low > 20, "Viewport has no contrast");
            return image;
        };

        const auto baseline = capture(RayQueryView::Off, "raster");
        const auto distance = capture(RayQueryView::Distance, "distance");
        if (hardware) {
            const auto stable = stats;
            std::cout << "BLAS=" << stable.blasCount << " instances=" << stable.instanceCount
                << " triangles=" << stable.triangleCount << " skipped=" << stable.skippedCount
                << " bytes=" << stable.bytes << " BLAS builds=" << stable.blasBuilds
                << " TLAS builds=" << stable.tlasBuilds << std::endl;
            Require(stable.blasCount && stable.instanceCount && stable.triangleCount && stable.bytes &&
                stable.blasBuilds && stable.tlasBuilds, "Empty acceleration structures");
            if (id == "main") mainTriangles = stable.triangleCount;
            else Require(stable.triangleCount != mainTriangles, "Reused Main geometry in Color Room");
            Require(Difference(baseline, distance) > 0.10, "Distance view still shows raster lighting");
            const auto agreement = DepthAgreement(renderer, distance, output / (id + "-raster-distance.png"));
            std::cout << "Raster / trace distance agreement=" << agreement << std::endl;
            // Main has foliage and alpha masks. Phase 1 only traces opaque triangles.
            Require(agreement > (id == "main" ? 0.98 : 0.999), "Traced geometry disagrees with raster depth");

            // Only the steady-state diagnostic trace is timed. Readbacks and AS builds are excluded.
            std::vector<double> timings;
            std::ofstream csv(output / (id + "-timings.csv"));
            csv << "frame,trace_ms,display_ms\n";
            auto last = graph.frame;
            for (int i = 0; i < 64 && timings.size() < 32; ++i) {
                tick();
                Require(!HasPass(graph, "Ray Query build TLAS"), "Static geometry triggered a TLAS rebuild");
                if (graph.frame == last || graph.timingState != FrameGraph::TimingState::Ready) continue;
                last = graph.frame;
                double trace = 0, display = 0;
                for (const auto& pass : graph.passes) {
                    if (pass.name == "Ray Query trace") trace = pass.gpu.milliseconds.value_or(0);
                    if (pass.name == "Ray Query display") display = pass.gpu.milliseconds.value_or(0);
                }
                if (trace > 0) {
                    timings.push_back(trace);
                    csv << graph.frame << ',' << trace << ',' << display << '\n';
                }
            }
            if (!timings.empty()) {
                std::sort(timings.begin(), timings.end());
                const auto median = (timings[(timings.size() - 1) / 2] + timings[timings.size() / 2]) * 0.5;
                std::cout << "1280x720 distance trace n=" << timings.size() << " median_ms="
                    << median << " p95_ms=" << timings[(timings.size() * 95 - 1) / 100] << std::endl;
            } else std::cout << "GPU timestamps unavailable" << std::endl;

            const auto instances = capture(RayQueryView::Instances, "instances");
            const auto normals = capture(RayQueryView::Normals, "normals");
            Require(Difference(instances, normals) > 0.10 && Difference(normals, distance) > 0.10,
                "Diagnostic views do not distinguish the same geometry");
            const auto panorama = capture(RayQueryView::Panorama, "panorama");
            const auto original = camera;
            camera[0] *= -1.0f;
            camera[2] *= -1.0f;
            const auto opposite = capture(RayQueryView::Normals, "normals-back");
            const auto rotated = capture(RayQueryView::Panorama, "panorama-back");
            camera = original;
            const auto viewDelta = Difference(normals, opposite);
            const auto panoDelta = Difference(panorama, rotated);
            std::cout << "180 deg rotation changed normals=" << viewDelta << " panorama=" << panoDelta << std::endl;
            Require(viewDelta > 0.01 && panoDelta < 0.0001, "Panorama depends on camera-facing geometry");
            Require(stats.instanceCount == stable.instanceCount && stats.blasBuilds == stable.blasBuilds &&
                stats.tlasBuilds == stable.tlasBuilds, "Camera rotation or debug selection changed the AS");

            if (id == "color-room") {
                // Hide and restore a real mesh in memory. The BLAS cache should be reusable.
                auto ceiling = flecs::entity::null();
                scene.get_world().each([&](flecs::entity entity, const SceneEntityIdentity& identity) {
                    if (identity.value == "ceiling") ceiling = entity;
                });
                Require(IsEntityAlive(ceiling) && ceiling.has<EntityStatus>(), "Missing Color Room ceiling");
                ceiling.get_mut<EntityStatus>().should_render = false;
                ceiling.modified<EntityStatus>();
                const auto hidden = capture(RayQueryView::Panorama, "panorama-open");
                Require(stats.instanceCount < stable.instanceCount && stats.tlasBuilds > stable.tlasBuilds &&
                    Difference(panorama, hidden) > 0.01, "Hiding the ceiling did not update geometry");
                ceiling.get_mut<EntityStatus>().should_render = true;
                ceiling.modified<EntityStatus>();
                const auto restored = capture(RayQueryView::Panorama, "panorama-closed");
                Require(stats.instanceCount == stable.instanceCount && stats.blasBuilds == stable.blasBuilds &&
                    Difference(panorama, restored) < 0.0001, "Restoring the ceiling did not restore the TLAS");

                const auto source = ceiling.get<ModelAssetReference>().asset;
                const auto page = RayQueryTestAccess::UploadSharedPage(renderer, *source);
                // Register bounds for the new slots. The page contains no scene instances.
                scene.load_static_model(page->model, page->firstMesh, page->firstMaterial, RenderLayer::Default);
                const auto count = static_cast<uint32_t>(source->model.meshes.size());
                const auto slices = page->firstMesh + 2 * count;
                auto remap = [&](uint32_t from, uint32_t to) {
                    // Beacon.glb is a separate model in this scene. Only the
                    // fourteen meshes from ColorRoom.glb belong to this page.
                    uint32_t remapped = 0;
                    scene.get_world().each([&](MeshComponent& mesh, const ModelAssetReference& model) {
                        if (model.asset != source) return;
                        Require(mesh.meshIndex - from < count, "Unexpected Color Room mesh slot");
                        mesh.meshIndex = to + (mesh.meshIndex - from);
                        ++remapped;
                    });
                    Require(remapped == count, "Not all Color Room meshes were remapped");
                };
                remap(source->firstMesh, slices);
                const auto paged = capture(RayQueryView::Panorama, "page-panorama");
                const auto pagedNormals = capture(RayQueryView::Normals, "page-normals");
                Require(stats.instanceCount == stable.instanceCount && stats.blasBuilds == stable.blasBuilds + count &&
                    paged.pixels == panorama.pixels && pagedNormals.pixels == normals.pixels,
                    "Shared-page geometry changed the Color Room trace");
                remap(slices, source->firstMesh);
                Require(capture(RayQueryView::Normals, "page-restored").pixels == normals.pixels,
                    "Restoring the original mesh slots changed the trace");
                std::cout << "PASS shared page (42 meshes, 14 offset slices)" << std::endl;
            }
        } else {
            Require(!stats.blasBuilds && !stats.tlasBuilds && !stats.bytes, "Fallback built acceleration structures");
            Require(Difference(baseline, distance) < 0.02, "Fallback changed the raster image");
        }
        const auto off = capture(RayQueryView::Off, "off");
        Require(Difference(baseline, off) < 0.02, "Disabling the debug view changed the raster image");
        Require(!stats.instanceCount && !stats.bytes, "AS still reported after disabling the diagnostic");
        CheckDdgi(renderer, scene, state, camera, id, output, baseline, hardware, tick);
        if (id == "color-room") CheckSsgiSky(renderer, state, output, tick);
        if (hardware && authoredGi.enabled) {
            const auto previous = state.render;
            state.render.environment = authoredEnvironment;
            state.render.volumetricLighting = authoredFog;
            state.render.bloomExposure = authoredExposure;
            if (IsEntityAlive(roomSun)) roomSun.set<LightComponent>(authoredSun);
            auto& authored = state.render.ddgi;
            authored = authoredGi;
            authored.showProbes = authored.indirectOnly = false;
            ++state.editor.ddgiResetSequence;
            const auto& status = state.capabilities.ddgi;
            for (int f = 0; f < 150; ++f) {
                tick();
                Require(status.active && !HasPass(graph, "SSGI ray trace") && graph.warnings.empty(),
                    "Authored DDGI lighting failed");
                if (status.sleeping) break;
            }
            const auto result = RayQueryTestAccess::ReadViewport(renderer);
            Save(result, output / (id + "-ddgi-authored.png"));
            authored.intensity = 0;
            tick();
            const auto reference = RayQueryTestAccess::ReadViewport(renderer);
            Save(reference, output / (id + "-ddgi-authored-base.png"));
            std::cout << "DDGI authored diffuse IBL=" << authoredEnvironment.diffuseIntensity
                << " strength=" << authoredGi.intensity << " feedback=" << authoredGi.feedback
                << " lit/zero RGB8 delta=" << MeanDelta(result, reference) << std::endl;
            // Re-run both sky modes with the saved lighting gains and matching
            // exposure. Include high-strength setups to detect blown highlights.
            authored.intensity = authoredGi.intensity;
            authored.skyContribution = 1;
            authored.adaptiveUpdates = false;
            auto skyCapture = [&](DdgiSkyMode mode, const char* name) {
                authored.skyMode = mode;
                ++state.editor.ddgiResetSequence;
                for (unsigned i = 0; i < 72; ++i) tick();
                Require(status.active && !HasPass(graph, "SSGI ray trace") && graph.warnings.empty(),
                    "Authored sky comparison lost DDGI");
                auto image = RayQueryTestAccess::ReadViewport(renderer);
                Save(image, output / (id + "-ddgi-sky-authored-" + name + ".png"));
                return image;
            };
            const auto oldSky = skyCapture(DdgiSkyMode::LegacyIbl, "legacy");
            const auto newSky = skyCapture(DdgiSkyMode::Ddgi, "ddgi");
            authored.skyContribution = 0.8f;
            const auto blended = skyCapture(DdgiSkyMode::Ddgi, "blend");
            authored.skyContribution = 1;
            authored.skyIntensity = 4;
            const auto boosted = skyCapture(DdgiSkyMode::Ddgi, "boost");
            std::cout << "DDGI sky authored RGB8 takeover 80%=" << MeanRgb(blended)
                << " intensity 4=" << MeanRgb(boosted) << std::endl;
            auto clipped = [](const Image& image) {
                return double(std::count(image.pixels.begin(), image.pixels.end(), 255)) / image.pixels.size();
            };
            std::cout << "DDGI sky authored RGB8 legacy=" << MeanRgb(oldSky) << " ddgi=" << MeanRgb(newSky)
                << " clipped channel fraction legacy=" << clipped(oldSky) << " ddgi=" << clipped(newSky) << std::endl;
            state.render = previous;
        }
        if (id == "main" && hardware) {
            state.editor.rayQueryView = RayQueryView::Normals;
            for (int i = 0; i < 4; ++i) tick();
            Require(stats.active && stats.triangleCount == mainTriangles, "Could not re-enable the trace");
        }
        std::cout << "PASS " << id << std::endl;
    }
    renderer.Shutdown();
    scene.Shutdown();
    return 0;
}
catch (const std::exception& error) {
    std::cerr << "FAIL " << error.what() << std::endl;
    return 1;
}
