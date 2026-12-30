#include "PbrGpuHarness.hpp"
#include "Runtime/UserState/RenderSettings.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <chrono>
#include <thread>
#include <utility>
namespace {
void Near(float value, float expected, float tolerance, const char* message) {
    if (!std::isfinite(value) || std::abs(value - expected) > tolerance) {
        std::cerr << "Actual " << value << ", expected " << expected << '\n'; throw std::runtime_error(message);
    }
}
void TestShading(Gpu& gpu, const IblResources& ibl, bool whiteEnvironment = true, bool patternEnvironment = false) {
    const VkDevice device = gpu.context.device;
    auto makeLayout = [&](std::vector<VkDescriptorSetLayoutBinding> bindings) {
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; info.bindingCount = uint32_t(bindings.size()); info.pBindings = bindings.data();
        VkDescriptorSetLayout raw{}; VK_CHECK(vkCreateDescriptorSetLayout(device, &info, nullptr, &raw)); return labut2::DescriptorSetLayout(device, raw);
    };
    std::vector<VkDescriptorSetLayoutBinding> sceneBindings;
    for (uint32_t i = 0; i < 5; ++i) {
        sceneBindings.push_back({i, i ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
            VkShaderStageFlags(i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT), nullptr});
    }
    auto sceneLayout = makeLayout(sceneBindings), materialLayout = gpu.MaterialLayout(), compositeLayout = gpu.CompositeLayout();
    const auto skyboxBindings = SkyboxDescriptorBindings();
    Require((skyboxBindings[0].stageFlags & VK_SHADER_STAGE_FRAGMENT_BIT) != 0,
        "Skybox environment UBO is visible to the fragment shader");
    auto skyboxSetLayout = makeLayout({skyboxBindings.begin(),skyboxBindings.end()});
    auto makePipelineLayout = [&](std::vector<VkDescriptorSetLayout> sets, uint32_t size, VkShaderStageFlags stages) {
        VkPushConstantRange push{stages,0,size}; VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = uint32_t(sets.size()); info.pSetLayouts = sets.data(); info.pushConstantRangeCount = size ? 1 : 0; info.pPushConstantRanges = size ? &push : nullptr;
        VkPipelineLayout raw{}; VK_CHECK(vkCreatePipelineLayout(device, &info, nullptr, &raw)); return labut2::PipelineLayout(device, raw);
    };
    auto pbrLayout = makePipelineLayout({sceneLayout.handle, materialLayout.handle}, 128, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    auto compLayout = makePipelineLayout({compositeLayout.handle}, sizeof(glsl::CompositeParameters), VK_SHADER_STAGE_FRAGMENT_BIT);
    float backgroundEv = 0.f;
    auto skyboxLayout = makePipelineLayout({skyboxSetLayout.handle},sizeof(float),VK_SHADER_STAGE_FRAGMENT_BIT);
    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,5},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,10 + engine::kMaterialTextureCount}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; poolInfo.maxSets = 4; poolInfo.poolSizeCount = 2; poolInfo.pPoolSizes = sizes;
    VkDescriptorPool rawPool{}; VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &rawPool)); labut2::DescriptorPool pool(device,rawPool);
    auto allocate = [&](VkDescriptorSetLayout layout) { VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; info.descriptorPool = rawPool; info.descriptorSetCount = 1; info.pSetLayouts = &layout; VkDescriptorSet set{}; VK_CHECK(vkAllocateDescriptorSets(device, &info, &set)); return set; };
    VkDescriptorSet sceneSet = allocate(sceneLayout.handle), materialSet = allocate(materialLayout.handle), compositeSet = allocate(compositeLayout.handle);
    VkDescriptorSet skyboxSet = allocate(skyboxSetLayout.handle);
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler rawSampler{}; VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &rawSampler)); labut2::Sampler sampler(device, rawSampler);
    samplerInfo.compareEnable = VK_TRUE; samplerInfo.compareOp = VK_COMPARE_OP_LESS;
    VkSampler rawShadow{}; VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &rawShadow)); labut2::Sampler shadowSampler(device, rawShadow);
    auto bindImage = [&](VkDescriptorSet set, uint32_t binding, VkImageView view, VkSampler s) {
        VkDescriptorImageInfo image{s,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}; VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set; write.dstBinding = binding; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &image;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    };
    auto bindBuffer = [&](VkDescriptorSet set, uint32_t binding, VkBuffer buffer, size_t size) {
        VkDescriptorBufferInfo b{buffer,0,size}; VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; write.dstSet = set; write.dstBinding = binding;
        write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; write.pBufferInfo = &b; vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    };
    auto texture = [&](Pixel pixel) { auto& image = gpu.Image(1, VK_FORMAT_R32G32B32A32_SFLOAT); const VkImageView view = image.view; gpu.Upload(image.image,1,1,&pixel,sizeof(pixel)); return view; };
    const auto white = texture({1,1,1,1}), black = texture({0,0,0,0}), normal = texture({.5f,.5f,1,1}), hdr = texture({4,4,4,1});
    auto& shadow = gpu.Image(1,VK_FORMAT_D32_SFLOAT,4); const VkImageView shadowView = shadow.view; const float depth[4] = {1,1,1,1};
    gpu.Upload(shadow.image,1,4,depth,sizeof(depth),VK_IMAGE_ASPECT_DEPTH_BIT);
    struct Scene {
        glm::mat4 camera{1}, projection{1}, projCam{1}; glm::vec4 cameraPos{0,0,10000,1}, lights[64]{}, lightPos{}, lightColor{};
        uint32_t lightCount{}, renderMode{}, iblEnabled{}, pad{}; glm::mat4 lightVP[4]{}; glm::vec4 cascadeSplits{}, clip{};
        glsl::EnvironmentParameters environment;
        glm::vec4 directionalShadowSampling{0.00005f, 2.5f, 0.12f, 1};
        glm::vec4 directionalShadowRaster{1.5f, 1.85f, 1, 0};
        glsl::CheckpointWaveParameters checkpointWave;
        glsl::CheckpointDustMotion checkpointDust;
        glm::vec4 portalViewport{0.0f};
        glm::vec4 occlusionTargetAndRadius{0.0f};
        glm::vec4 atmosphere[4]{};
        glm::vec4 sunDisk{}, sunLens{};
        glm::uvec4 directLighting{};
    } scene;
    struct Object {
        glm::mat4 transform{1}; glm::vec4 base{1}, emissive{0,0,0,1}; float metallic = 1, roughness = 1, cutoff = 0, pad = 0; glm::vec4 clip{};
    } object;
    static_assert(offsetof(Scene, environment) == 1568 && offsetof(Scene, occlusionTargetAndRadius) == 2208 &&
        offsetof(Scene, atmosphere) == 2224 && offsetof(Scene, sunDisk) == 2288 && offsetof(Scene, sunLens) == 2304 &&
        offsetof(Scene, directLighting) == 2320 && sizeof(Scene) == 2336 && sizeof(Object) == 128);
    const VkBuffer ubo = gpu.Buffer(sizeof(scene),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,&scene).buffer;
    // All draws finish before their uniform storage is reused.
    auto updateScene = [&]() { auto it = std::find_if(gpu.buffers.begin(),gpu.buffers.end(),[&](auto& b) { return b.buffer == ubo; }); void* p{}; VK_CHECK(vmaMapMemory(gpu.allocator.allocator,it->allocation,&p)); std::memcpy(p,&scene,sizeof(scene)); vmaFlushAllocation(gpu.allocator.allocator,it->allocation,0,sizeof(scene)); vmaUnmapMemory(gpu.allocator.allocator,it->allocation); };
    bindBuffer(sceneSet,0,ubo,sizeof(scene)); bindImage(sceneSet,1,shadowView,rawShadow);
    bindBuffer(skyboxSet,0,ubo,sizeof(scene));
    bindBuffer(compositeSet,6,ubo,sizeof(scene));
    bindImage(sceneSet,2,ibl.prefilteredEnvMap.view,ibl.sampler.handle); bindImage(sceneSet,3,ibl.irradianceMap.view,ibl.sampler.handle); bindImage(sceneSet,4,ibl.brdfLut.view,ibl.sampler.handle);
    for (uint32_t i = 0; i < engine::kMaterialTextureCount; ++i) bindImage(materialSet,i,i == 4 ? normal : white,rawSampler);
    gpu.BindMaterialProperties(materialSet);
    struct Vertex { float x,y,z,u,v,nx,ny,nz; } vertices[] = {{-1,-1,.5f,0,0,0,0,1},{-1,3,.5f,0,2,0,0,1},{3,-1,.5f,2,0,0,0,1}};
    const VkBuffer vertexBuffer = gpu.Buffer(sizeof(vertices),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,vertices).buffer;
    auto hdrPipeline = gpu.Pipeline(pbrLayout.handle,true), ldrPipeline = gpu.Pipeline(pbrLayout.handle,true,true), compositePipeline = gpu.Pipeline(compLayout.handle,false);
    constexpr uint32_t extent = 8;
    auto draw = [&](VkPipeline pipeline, VkPipelineLayout layout, const void* push, uint32_t pushBytes,
        bool pbr, bool ldr = false, bool skybox = false, float depthClear = 1.f, Pixel* sceneMask = nullptr) {
        const uint32_t count = pbr && !ldr ? 3 : 1;
        constexpr uint32_t center = extent / 2 * extent + extent / 2;
        std::array<VkImage,3> targets{}; std::array<VkRenderingAttachmentInfo,3> attachments{};
        for (uint32_t i = 0; i < count; ++i) {
            auto& image = gpu.Image(extent, ldr ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R16G16B16A16_SFLOAT); targets[i] = image.image;
            attachments[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; attachments[i].imageView = image.view; attachments[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; attachments[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            if (skybox) attachments[i].clearValue.color = { .0625f, .125f, .25f, 1.f };
        }
        VkImage depthImage{}; VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        if (skybox) {
            auto& image = gpu.Image(extent,VK_FORMAT_D32_SFLOAT); depthImage = image.image;
            depthAttachment.imageView = image.view; depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            depthAttachment.clearValue.depthStencil = {depthClear,0};
        }
        gpu.Begin(); for (uint32_t i = 0; i < count; ++i) gpu.Barrier(targets[i],VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        if (skybox) gpu.Barrier(depthImage,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO}; info.renderArea.extent = {extent,extent}; info.layerCount = 1; info.colorAttachmentCount = count; info.pColorAttachments = attachments.data();
        if (skybox) info.pDepthAttachment = &depthAttachment;
        vkCmdBeginRendering(gpu.command,&info); vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
        VkViewport viewport{0,0,float(extent),float(extent),0,1}; VkRect2D scissor{{0,0},{extent,extent}};
        vkCmdSetViewport(gpu.command,0,1,&viewport); vkCmdSetScissor(gpu.command,0,1,&scissor);
        VkDescriptorSet sets[] = {skybox ? skyboxSet : pbr ? sceneSet : compositeSet, materialSet};
        vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,skybox ? 1 : pbr ? 2 : 1,sets,0,nullptr);
        if (pbr) { VkDeviceSize offset = 0; vkCmdBindVertexBuffers(gpu.command,0,1,&vertexBuffer,&offset); }
        if (skybox) vkCmdPushConstants(gpu.command,layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(float),&backgroundEv);
        else vkCmdPushConstants(gpu.command,layout,pbr ? VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_FRAGMENT_BIT,0,pushBytes,push);
        vkCmdDraw(gpu.command,3,1,0,0); vkCmdEndRendering(gpu.command); gpu.Submit();
        auto frame = gpu.Read(targets[0],extent,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,ldr);
        for (auto& pixel : frame) for (float c : pixel) Require(std::isfinite(c),"Every production shader output pixel remains finite");
        for (uint32_t i = 1; i < count; ++i) {
            const auto pixels = gpu.Read(targets[i],extent,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            for (const auto& pixel : pixels)
                for (uint32_t c = 0; c < 4; ++c) {
                    Require(std::isfinite(pixel[c]),"Scene mask and normal attachments remain finite including sharp GGX peaks");
                    if (skybox) Near(pixel[c],attachments[i].clearValue.color.float32[c],.0001f,"Skybox preserves scene mask and normal buffers");
                }
            if (i == 1 && sceneMask) *sceneMask = pixels[center];
        }
        return frame[center];
    };
    // The 8x8 attachment has no pixel at NDC (0,0). Aim the light at the
    // exact centre of the pixel read by draw(), using a tilted camera.
    auto aimSun = [&](float fov) {
        scene = {};
        scene.cameraPos = {0,0,0,1};
        scene.camera = glm::lookAtRH(glm::vec3(0), glm::vec3(0,.5f,1), glm::vec3(0,1,0));
        scene.projection = glm::perspectiveRH_ZO(glm::radians(fov),1.f,.1f,100.f);
        scene.projection[1][1] *= -1;
        scene.projCam = scene.projection * scene.camera;
        constexpr float ndc = 1.f / extent;
        const auto point = glm::inverse(scene.projCam) * glm::vec4(ndc,ndc,0,1);
        scene.lightPos = glm::vec4(glm::normalize(glm::vec3(point)),0);
        scene.lightColor = {1,.85f,.6f,2.5f};
        scene.sunDisk = {glm::radians(.265f),1,0,0};
        scene.sunLens = {1,1,1,0};
    };
    if (whiteEnvironment) {
        const Pixel cubePixels[6] = {{4,2,.5f,1},{.25f,3,1,1},{4,2,.5f,1},{4,2,.5f,1},{4,2,.5f,1},{4,2,.5f,1}};
        auto& cube = gpu.Image(1,VK_FORMAT_R32G32B32A32_SFLOAT,6,true);
        const VkImageView cubeView = cube.view; gpu.Upload(cube.image,1,6,cubePixels,sizeof(cubePixels));
        bindImage(skyboxSet,1,cubeView,rawSampler);
        auto skyboxPipeline = gpu.Pipeline(skyboxLayout.handle,true,false,false,true);
        const auto sky = draw(skyboxPipeline.handle,skyboxLayout.handle,nullptr,0,true,false,true);
        Near(sky[0],4,.005f,"Skybox color remains linear HDR in the scene MRT");
        Near(sky[1],2,.005f,"Skybox retains source channel ratios");
        Near(sky[2],.5f,.002f,"Skybox uses the float attachment without sRGB encoding");
        backgroundEv = -1.f;
        const auto dim = draw(skyboxPipeline.handle,skyboxLayout.handle,nullptr,0,true,false,true);
        for (int c=0;c<3;++c) Near(dim[c],sky[c]*.5f,.005f,"Background -1 EV halves only visible sky radiance");
        backgroundEv = 0.f;
        const auto occluded = draw(skyboxPipeline.handle,skyboxLayout.handle,nullptr,0,true,false,true,.5f);
        Near(occluded[0],.0625f,.0001f,"Foreground depth prevents skybox overwrite");
        Near(occluded[1],.125f,.0001f,"Foreground depth preserves scene color");
        engine::EnvironmentLightingSettings settings;
        settings.rotationDegrees = 90;
        scene.environment = engine::MakeEnvironmentParameters(settings); updateScene();
        const auto rotated = draw(skyboxPipeline.handle,skyboxLayout.handle,nullptr,0,true,false,true);
        Near(rotated[0],.25f,.005f,"Skybox rotation selects the inverse-rotated cube face");
        Near(rotated[1],3,.005f,"Skybox rotation is updated without rebaking");
        settings.rotationDegrees = 0; settings.intensity = 2; settings.saturation = 0; settings.tint = {.5f,1,1};
        scene.environment = engine::MakeEnvironmentParameters(settings); updateScene();
        const auto tinted = draw(skyboxPipeline.handle,skyboxLayout.handle,nullptr,0,true,false,true);
        Near(tinted[0],2.3169f,.01f,"Skybox applies saturation and RGB tint in linear space");
        Near(tinted[1],4.6338f,.01f,"Skybox applies global environment intensity");
        aimSun(4.f);
        auto disk = [&](float depth = 1.f) {
            updateScene();
            return draw(skyboxPipeline.handle,skyboxLayout.handle,nullptr,0,true,false,true,depth)[0];
        };
        scene.sunDisk.y = 0.f;
        const float background = disk();
        scene.sunDisk.y = 1.f;
        const float center = disk();
        Require(center > background + 1.f,"Sun disk did not follow the primary light on the image sky");
        Near(disk(.5f),.0625f,.0001f,"An opaque surface did not mask the sun disk");
        scene.atmosphere[0] = {glm::vec3(scene.lightPos),1};
        scene.atmosphere[1] = {1,1,1,1};
        const float physical = disk();
        scene.sunDisk.y = 0.f;
        const float clearSky = disk();
        Near(physical - clearSky,center - background,.15f,"The sky modes applied different sun disk radiance");
        Require(clearSky < physical * .5f,"Physical atmosphere retained a second sun disk");
        scene.sunDisk.y = 1.f;
        scene.atmosphere[2] = {1,4,1800,1};
        const float cloudy = disk();
        scene.sunDisk.y = 0.f;
        Near(cloudy,disk(),.002f,"Opaque clouds did not mask the physical sun disk");
        aimSun(4.f);
        scene.lightColor.w = 0;
        Near(disk(),background,.002f,"A disabled image-sky light left a visible sun");
        scene.lightColor.w = 2.5f;
        scene.lightPos = glm::rotate(glm::mat4(1),glm::radians(1.2f),glm::vec3(0,1,0)) * scene.lightPos;
        Near(disk(),background,.002f,"Moving the primary light did not move the sun disk");
        scene.sunDisk.z = 1.f;
        Require(disk() > background + .01f,"Solar halo did not extend past the disk");
        scene.sunDisk.z = 0.f;
        scene.sunDisk.x = glm::radians(2.5f);
        Require(disk() > background + 1.f,"Increasing the angular diameter did not expand the sun disk");
        scene = {}; updateScene();
        std::cout << "[PASS] Image and physical sun disk: direction, power, diameter, halo, scene depth and clouds.\n";
        std::cout << "[PASS] Skybox: dedicated production descriptors, fragment UBO controls, three HDR attachments and foreground occlusion.\n";
    }
    if (patternEnvironment) {
        object.metallic = 1; object.roughness = .02f; scene.iblEnabled = 1; updateScene();
        const auto initial = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
        Require(initial[0] > .9f && initial[1] < .05f && initial[2] > .9f,"IBL initially reflects the +Z magenta face");
        engine::EnvironmentLightingSettings settings;
        settings.rotationDegrees = 90;
        settings.specularIntensity = 1.0f;
        scene.environment = engine::MakeEnvironmentParameters(settings); updateScene();
        const auto rotated = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
        Require(rotated[0] < .05f && rotated[1] > .9f && rotated[2] < .05f,"IBL rotation selects the same -X green face as the skybox");
        std::cout << "[PASS] Live IBL rotation matches the skybox coordinate convention.\n";
        return;
    }
    // An emissive-only surface must keep radiance above one through the scene pass.
    object.emissive = {.8f,.8f,.8f,1};
    Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],4,.005f,"PBR scene preserves linear HDR radiance");
    Near(draw(ldrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true,true)[0],.988f,.005f,"Thumbnail specialization converts HDR once to sRGB UNORM");
    if (whiteEnvironment) {
        MaterialProperties material;
        material.emissiveStrength = .5f;
        gpu.BindMaterialProperties(materialSet, material);
        Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],.4f,.001f,"Material emission scales linear HDR once");
        Near(draw(ldrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true,true)[0],.762f,.005f,"Thumbnail uses the same emission before tone mapping");
        gpu.BindMaterialProperties(materialSet);
    }
    object.emissive = {0,0,0,1}; scene.iblEnabled = 1; updateScene();
    if (!whiteEnvironment) {
        for (float metallic : {0.f, 1.f}) {
            object.metallic = metallic; object.roughness = .5f;
            scene.iblEnabled = 1; updateScene();
            const auto enabled = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
            for (uint32_t c = 0; c < 3; ++c)
                Require(enabled[c] > .005f && enabled[c] < 1.f,"Project skybox illuminates both nonmetal and metal without direct lights");
            scene.iblEnabled = 0; updateScene();
            const auto disabled = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
            for (uint32_t c = 0; c < 3; ++c) Near(disabled[c],0,.0001f,"IBL toggle removes actual project environment illumination");
            std::cout << "[PASS] Actual skybox IBL toggle, metallic=" << metallic << ": RGB "
                << enabled[0] << ", " << enabled[1] << ", " << enabled[2] << " -> 0.\n";
        }
        object.metallic = 1; scene.iblEnabled = 1;
        engine::EnvironmentLightingSettings settings;
        settings.saturation = 0;
        settings.specularIntensity = 1.0f;
        scene.environment = engine::MakeEnvironmentParameters(settings); updateScene();
        const auto grayscale = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
        Require(grayscale[0] > .01f,"Desaturated project IBL retains illumination");
        Near(grayscale[0],grayscale[1],.002f,"Environment saturation removes project sky color cast");
        Near(grayscale[1],grayscale[2],.002f,"Environment saturation keeps neutral metal neutral");
        std::cout << "[PASS] Live environment saturation on the actual project skybox.\n";
        return;
    }
    engine::EnvironmentLightingSettings environment;
    environment.intensity = 0;
    scene.environment = engine::MakeEnvironmentParameters(environment); updateScene();
    Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],0,.0001f,"Zero environment intensity removes IBL");
    environment.intensity = 2; environment.specularIntensity = .5f;
    scene.environment = engine::MakeEnvironmentParameters(environment); updateScene();
    Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],1,.015f,"Global and specular IBL strengths multiply consistently");
    environment.specularIntensity = 0;
    scene.environment = engine::MakeEnvironmentParameters(environment); updateScene();
    Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],0,.0001f,"Specular IBL can be independently disabled on metal");
    object.metallic = 0; environment.diffuseIntensity = .5f;
    scene.environment = engine::MakeEnvironmentParameters(environment); updateScene();
    Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],.96f,.015f,"Diffuse IBL has an independent strength control");
    {
        // A white, diffuse-only furnace isolates the energy left after Fresnel.
        MaterialProperties material;
        material.ior = 2.5f;
        material.specularFactor = .75f;
        material.specularColorFactor = {.5f,1,1};
        material.occlusionStrength = .25f;
        gpu.BindMaterialProperties(materialSet, material);
        bindImage(materialSet,5,texture({.2f,0,0,1}),rawSampler);
        bindImage(materialSet,6,texture({0,0,0,.5f}),rawSampler);
        auto& tintMap = gpu.Image(1,VK_FORMAT_R8G8B8A8_SRGB);
        const uint8_t texel[]{255,128,0,0};
        gpu.Upload(tintMap.image,1,1,texel,sizeof(texel));
        bindImage(materialSet,7,tintMap.view,rawSampler);
        const auto diffuse = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
        const float weightedF0 = (9.f / 49.f) * .75f * .5f;
        Near(diffuse[0],.8f * (1.f - .5f * weightedF0),.002f,"IOR, specular factor, texture alpha and linear RGB factor");
        Near(diffuse[1],.8f * (1.f - .21586f * weightedF0),.002f,"Specular tint map is decoded from sRGB once");
        Near(diffuse[2],.8f,.002f,"Material AO interpolates between unoccluded and texture red");
        for (uint32_t i = 5; i <= 7; ++i) bindImage(materialSet,i,white,rawSampler);
        gpu.BindMaterialProperties(materialSet);
    }
    environment = {};
    environment.tint = {.5f,1,.25f};
    environment.specularIntensity = 1.0f;
    object.metallic = 1;
    scene.environment = engine::MakeEnvironmentParameters(environment); updateScene();
    const auto tint = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
    Near(tint[0],.5f,.015f,"IBL applies the environment red multiplier");
    Near(tint[1],1,.015f,"IBL preserves the unchanged green multiplier");
    Near(tint[2],.25f,.015f,"IBL applies the environment blue multiplier");
    scene.environment = {}; updateScene();
    std::cout << "[PASS] Live IBL controls: global/diffuse/specular intensity and tint.\n";
    for (float roughness : {.02f,.25f,.5f,.75f,1.f}) {
        object.roughness = roughness;
        const auto p = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
        for (uint32_t c = 0; c < 3; ++c) Near(p[c],1,.015f,"Compensated white metal passes GPU white-furnace test across roughness");
    }
    scene.cameraPos = {10000,0,1000,1}; updateScene();
    Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],1,.015f,"White furnace also holds at a grazing view");
    {
        const auto original = object;
        MaterialProperties material;
        material.specularFactor = 0;
        gpu.BindMaterialProperties(materialSet, material);
        Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],1,.015f,"Dielectric weight does not tint or dim metals");
        object.metallic = 0;
        object.roughness = .25f;
        object.base = {0,0,0,1};
        Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],0,.0001f,"Zero specular weight removes grazing IBL including the DFG bias");
        gpu.BindMaterialProperties(materialSet);
        Require(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0] > .05f,"Restoring legacy properties restores grazing reflection");
        object = original;
        std::cout << "[PASS] Material emission, thumbnail, AO, IOR, sRGB specular tint, alpha weight, grazing response and metal isolation.\n";
    }
    scene.cameraPos = {0,0,10000,1};
    // Direct lighting must use the GGX lobe, even with environment lighting off.
    scene.iblEnabled = 0; scene.lightCount = 1; scene.lights[0] = {0,0,1,0}; scene.lights[1] = {1,1,1,1}; scene.lights[3].z = 1; updateScene();
    {
        const auto savedObject = object;
        const auto savedScene = scene;
        object.base = {0,0,0,1};
        object.metallic = 0;
        object.roughness = .4f;
        auto shade = [&](const MaterialProperties& p) {
            gpu.BindMaterialProperties(materialSet, p);
            updateScene();
            auto c = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
            for (int i=0; i<3; ++i) Require(std::isfinite(c[i]) && c[i]>=0, "Invalid layered HDR radiance");
            return c;
        };
        MaterialProperties p;
        p.specularFactor = 0;
        p.clearcoatFactor = 1;
        p.clearcoatRoughness = .2f;
        const auto glossy = shade(p);
        p.clearcoatRoughness = .65f;
        Require(glossy[0] > .5f && glossy[0] > 10.f*shade(p)[0], "Clearcoat GGX must respond to its own roughness");
        bindImage(materialSet,8,texture({0,1,1,1}),rawSampler);
        Near(shade(p)[0],0,.0001f,"Clearcoat weight must read red, independently of alpha");
        bindImage(materialSet,8,white,rawSampler);
        p.clearcoatFactor=0;
        scene.cameraPos={10000,0,2000,1};
        scene.lights[0]={1,0,.2f,0};
        p.sheenColor={1,.1f,0};
        p.sheenRoughness=.6f;
        const auto sheen = shade(p);
        Require(sheen[0]>.02f && sheen[0]>8*sheen[1] && sheen[2]==0,"Sheen lost the colored grazing lobe");
        scene.cameraPos={0,0,10000,1};
        scene.lights[0]={0,0,1,0};
        Require(shade(p)[0]<.01f*sheen[0], "Sheen became a constant tint");
        p={};
        object.metallic=1;
        object.base={.75f,.75f,.75f,1};
        scene.lights[0]={1,0,1,0};
        p.anisotropyStrength=.85f;
        const auto along=shade(p);
        p.anisotropyRotation=1.57079633f;
        Require(along[0]>3*shade(p)[0], "A 90 degree tangent rotation did not rotate the GGX lobe");
        p={};
        object.metallic=0;
        p.specularFactor=0;
        p.diffuseTransmissionFactor=1;
        p.diffuseTransmissionColor={.1f,.8f,0};
        scene.lights[0]={.25f,0,-1,0};
        const auto back=shade(p);
        Require(back[1]>.1f && back[1]>7*back[0] && back[2]==0, "Backlighting did not transmit its own diffuse color");
        scene.lights[0]={0,0,1,0};
        Near(shade(p)[1],0,.0001f,"A fully transmitting diffuse layer must remove front diffuse");
        p={};
        scene.lights[0]={1,0,-.15f,0};
        const auto hard=shade(p);
        p.subsurfaceFactor=1;
        p.subsurfaceRadius=.1f;
        const auto soft=shade(p);
        Require(soft[0] > hard[0]+.01f && soft[0]>2*soft[2], "SSS did not soften the terminator with the authored profile");
        p={};
        p.iridescenceFactor=1;
        object.metallic=1;
        object.roughness=.6f;
        scene.lights[0]={0,0,1,0};
        p.iridescenceThicknessMax=260;
        const auto thin=shade(p);
        p.iridescenceThicknessMax=400;
        const auto thick=shade(p);
        Require(std::abs((thin[0]-thin[2])-(thick[0]-thick[2]))>.01f, "Film thickness did not change reflected hue");
        // With all lights off, the only signal comes from the emissive UV ramp.
        // A white height map intersects at the top, black at the bottom.
        scene.lightCount=0;
        scene.cameraPos={10000,0,10000,1};
        object.emissive={1,1,1,1};
        auto& ramp=gpu.Image(2,VK_FORMAT_R32G32B32A32_SFLOAT);
        const Pixel pixels[4]{{0,0,0,1},{1,1,1,1},{0,0,0,1},{1,1,1,1}};
        gpu.Upload(ramp.image,2,1,pixels,sizeof(pixels));
        bindImage(materialSet,3,ramp.view,rawSampler);
        p={};
        const auto flat=shade(p);
        p.parallaxScale=.15f;
        Near(shade(p)[0],flat[0],.001f,"POM moved the top surface");
        bindImage(materialSet,16,black,rawSampler);
        Near(flat[0]-shade(p)[0],.30f,.009f,"POM did not reach the bottom surface at the expected offset");
        bindImage(materialSet,3,white,rawSampler);
        bindImage(materialSet,16,white,rawSampler);
        object=savedObject;
        scene=savedScene;
        gpu.BindMaterialProperties(materialSet);
        updateScene();
        std::cout<<"[PASS] Clearcoat, Charlie, rotated GGX, diffuse transmission, POM, SSS and thin-film optics.\n";
    }
    {
        const auto originalObject = object;
        const auto originalScene = scene;
        object.base = {0,0,0,1};
        object.metallic = 0;
        object.roughness = .5f;
        const auto legacy = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
        MaterialProperties material;
        material.ior = 2.5f;
        material.specularColorFactor = {1,.5f,0};
        material.specularFactor = .5f;
        gpu.BindMaterialProperties(materialSet, material);
        const auto tinted = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
        Require(tinted[0] > 2.f * legacy[0] && tinted[1] > legacy[1] && tinted[2] == 0.f,
            "Direct GGX did not apply the IOR, specular color and weight to the dielectric highlight");
        scene.cameraPos = {10000,0,1000,1};
        scene.lights[0] = {-10,0,1,0};
        updateScene();
        Require(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0] > .1f,
            "Direct grazing test needs a measurable highlight");
        material.specularFactor = 0;
        gpu.BindMaterialProperties(materialSet, material);
        Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],0,.0001f,
            "Zero specular weight left a direct grazing reflection");
        gpu.BindMaterialProperties(materialSet);
        object = originalObject;
        scene = originalScene;
        updateScene();
    }
    object.roughness = 1;
    auto direct = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
    Require(std::isfinite(direct[0]) && direct[0] > .1f && direct[0] < .4f,"Direct GGX rough highlight is finite and nonzero with IBL disabled");
    object.roughness = .02f;
    auto peak = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
    Require(peak[0] > 60000 && peak[0] <= 65504,"Sharp white-metal highlight stays within RGBA16F range");
    scene.lights[0] = {.9848078f,0,.1736482f,0}; object.roughness = .2f; updateScene();
    auto tail = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
    Require(tail[0] > .0004f && tail[0] < .0012f,"Direct GGX retains its long tail away from the mirror direction");
    scene.lights[3].z = 0; updateScene();
    Near(draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true)[0],0,.0001f,"Per-light specular multiplier remains effective");
    std::cout << "[PASS] Production PBR HDR, PNG specialization, white furnace and direct GGX/specular controls.\n";

    {
        const auto originalScene = scene;
        const auto originalObject = object;
        constexpr float tangentTilt = .16f;
        const float tangentZ = std::sqrt(1.f - tangentTilt * tangentTilt);
        auto encodeNormal = [](float c) { return static_cast<uint8_t>(std::lround(127.5f * (c + 1.f))); };
        std::array<std::array<uint8_t, 4>, extent * extent> fineNormals;
        for (uint32_t y = 0; y < extent; ++y) {
            for (uint32_t x = 0; x < extent; ++x) {
                const float tangentX = x % 2 == 0 ? tangentTilt : -tangentTilt;
                fineNormals[y * extent + x] = { encodeNormal(tangentX), encodeNormal(0.f), encodeNormal(tangentZ), 255 };
            }
        }
        auto& normalMap = gpu.Image(extent, VK_FORMAT_R8G8B8A8_UNORM);
        gpu.Upload(normalMap.image, extent, 1, fineNormals.data(), sizeof(fineNormals));
        const VkImageView fineNormalView = normalMap.view;

        scene.lights[0] = {0,0,1,0};
        scene.lights[3].z = 1;
        object.roughness = .105f;
        updateScene();
        const float flatPeak = draw(hdrPipeline.handle, pbrLayout.handle, &object, sizeof(object), true)[0];
        Require(flatPeak > 100.f, "Flat reference preserves a sharp HDR specular peak");

        bindImage(materialSet, 4, fineNormalView, rawSampler);
        std::array<float, 5> jitteredPeaks{};
        constexpr std::array<float, 5> jitterPixels = {-.5f, -.25f, 0.f, .25f, .5f};
        for (size_t i = 0; i < jitterPixels.size(); ++i) {
            // At half a pixel the opposing normals average to a short vector.
            // Both sides of the fragment quad then report the same direction.
            scene.projCam[3].x = 2.f * jitterPixels[i] / float(extent);
            updateScene();
            jitteredPeaks[i] = draw(hdrPipeline.handle, pbrLayout.handle, &object, sizeof(object), true)[0];
        }
        const auto [darkest, brightest] = std::minmax_element(jitteredPeaks.begin(), jitteredPeaks.end());
        std::cout << "Specular HDR across projection jitter phases: " << *darkest << " to " << *brightest
            << ", flat reference " << flatPeak << ".\n";
        Require(*darkest > 0.f && *brightest < .02f * flatPeak,
            "Subpixel normal variation broadens the highlight when projected samples align with the light");
        Require(*brightest - *darkest < .01f * flatPeak,
            "Fine normal detail stays stable over subpixel projection jitter");

        // A smooth, magnified ridge faces the light at the center pixel. Its
        // neighbors have a different slope even though the ridge is resolved.
        constexpr uint32_t ridgeExtent = 4;
        constexpr std::array<float, ridgeExtent> ridgeSlopes = {-.28f, -.12f, .04f, .20f};
        std::array<Pixel, ridgeExtent * ridgeExtent> ridgeNormals;
        for (uint32_t y = 0; y < ridgeExtent; ++y) {
            for (uint32_t x = 0; x < ridgeExtent; ++x) {
                const float nx = ridgeSlopes[x];
                const float nz = std::sqrt(1.f - nx * nx);
                ridgeNormals[y * ridgeExtent + x] = {.5f + .5f * nx, .5f, .5f + .5f * nz, 1.f};
            }
        }
        auto& ridgeMap = gpu.Image(ridgeExtent, VK_FORMAT_R32G32B32A32_SFLOAT);
        gpu.Upload(ridgeMap.image, ridgeExtent, 1, ridgeNormals.data(), sizeof(ridgeNormals));
        scene.projCam[3].x = 0;
        scene.lights[1].a = .01f;
        object.base = {.85f, .57f, .19f, 1.f};
        object.roughness = .13f;
        updateScene();
        bindImage(materialSet, 4, normal, rawSampler);
        const auto alignedHighlight = draw(hdrPipeline.handle, pbrLayout.handle, &object, sizeof(object), true);
        bindImage(materialSet, 4, ridgeMap.view, rawSampler);
        const auto ridgeHighlight = draw(hdrPipeline.handle, pbrLayout.handle, &object, sizeof(object), true);
        std::cout << "Resolved gold ridge HDR peak: " << ridgeHighlight[0]
            << ", aligned reference " << alignedHighlight[0] << ".\n";
        Require(ridgeHighlight[0] > engine::BloomSettings{}.threshold &&
                ridgeHighlight[0] >= .65f * alignedHighlight[0],
            "Resolved gold highlight retains bloom-worthy linear HDR intensity");
        Require(ridgeHighlight[0] > ridgeHighlight[1] && ridgeHighlight[1] > ridgeHighlight[2],
            "Resolved gold highlight retains its source hue");

        // Model a prefiltered footprint where opposing unit tangent normals
        // average to (0, 0, .975). The lobe still needs enough energy for Bloom.
        std::array<Pixel, extent * extent> averagedNormals;
        averagedNormals.fill({.5f, .5f, .9875f, 1.f});
        auto& averagedMap = gpu.Image(extent, VK_FORMAT_R32G32B32A32_SFLOAT);
        gpu.Upload(averagedMap.image, extent, 1, averagedNormals.data(), sizeof(averagedNormals));
        scene.lights[1].a = .25f;
        object.roughness = .30f;
        updateScene();
        bindImage(materialSet, 4, normal, rawSampler);
        const float unfilteredPeak = draw(hdrPipeline.handle, pbrLayout.handle, &object, sizeof(object), true)[0];
        bindImage(materialSet, 4, averagedMap.view, rawSampler);
        const float filteredPeak = draw(hdrPipeline.handle, pbrLayout.handle, &object, sizeof(object), true)[0];
        std::cout << "Prefiltered gold HDR peak: " << filteredPeak << ", aligned reference " << unfilteredPeak << ".\n";
        Require(filteredPeak > engine::BloomSettings{}.threshold && filteredPeak < .6f * unfilteredPeak,
            "Prefiltered normals broaden the HDR highlight within a bloom-preserving range");

        bindImage(materialSet, 4, normal, rawSampler);
        scene = originalScene;
        object = originalObject;
        updateScene();
        std::cout << "[PASS] Production PBR specular antialiasing under subpixel projection jitter.\n";
    }

    const auto beforeDirectional = scene;
    const auto beforeDirectionalObject = object;
    auto& primaryShadow = gpu.Image(1, VK_FORMAT_D32_SFLOAT, 4);
    const float primaryDepth[] = {0.25f, 1, 1, 1};
    gpu.Upload(primaryShadow.image, 1, 4, primaryDepth, sizeof(primaryDepth), VK_IMAGE_ASPECT_DEPTH_BIT);
    bindImage(sceneSet, 1, primaryShadow.view, rawShadow);
    scene.iblEnabled = 0; scene.lightCount = 2; scene.cascadeSplits = {5,20,80,0};
    scene.lights[0] = {0,0,1,0}; scene.lights[1] = {1,0,0,1}; scene.lights[3] = {0,0,1,1};
    scene.lights[4] = {0,0,1,0}; scene.lights[5] = {0,0,1,1}; scene.lights[7] = {0,0,1,0};
    for (auto& matrix : scene.lightVP) { matrix = glm::mat4(0); matrix[3] = {0,0,0.5f,1}; }
    object.metallic = 0; object.roughness = 1; object.base = {1,1,1,1}; updateScene();
    const auto primaryOnly = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
    Require(primaryOnly[0] < .001f && primaryOnly[2] > .1f, "only assigned primary directional light samples cascade shadow");
    scene.directionalShadowSampling.w = .5f; updateScene();
    const auto halfPrimary = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
    Require(halfPrimary[0] > .05f && halfPrimary[0] < halfPrimary[2] * .6f, "shadow strength modifies direct illumination without affecting secondary light");
    scene.directionalShadowRaster.z = 0; updateScene();
    const auto noPrimaryShadow = draw(hdrPipeline.handle,pbrLayout.handle,&object,sizeof(object),true);
    Near(noPrimaryShadow[0], noPrimaryShadow[2], .002f, "disabled primary shadows preserve both direct lights");
    {
        // Isolate the red sun, green point light and blue secondary directional
        // in one HDR readback. The cloud deck is dense enough to block the sun.
        scene.lightCount = 3;
        scene.lights[0] = {0,.6f,.8f,0};
        scene.lights[8] = {0,0,2,1}; scene.lights[9] = {0,1,0,1}; scene.lights[10].w = 8;
        scene.lights[11].z = 1;
        const auto sample = [&](float strength, float density = 4.f, float enabled = 1.f) {
            scene.atmosphere[0] = glm::vec4(glm::vec3(scene.lights[0]), enabled);
            scene.atmosphere[2] = {1, density, 1800, strength};
            updateScene();
            return draw(hdrPipeline.handle, pbrLayout.handle, &object, sizeof(object), true);
        };
        const auto clear = sample(1, 4, 0);
        Require(clear[0] > .1f && clear[1] > .1f && clear[2] > .1f, "All three cloud-shadow controls are lit");
        const auto overcast = sample(1);
        const auto partial = sample(.5f);
        Require(overcast[0] < clear[0] * .1f, "Dense clouds attenuate the primary sun");
        Near(partial[0], .5f * (clear[0] + overcast[0]), .002f, "Cloud shadow strength blends direct sunlight");
        for (const auto& lit : {overcast, partial}) {
            Near(lit[1], clear[1], .001f, "Cloud shadows leave point lights unchanged");
            Near(lit[2], clear[2], .001f, "Cloud shadows leave secondary directional lights unchanged");
        }
        Near(sample(0)[0], clear[0], .001f, "Disabling cloud shadows restores the sun");
        Near(sample(1, 0)[0], clear[0], .001f, "Disabling clouds restores the sun");
        scene.directionalShadowRaster.z = 1;
        Near(sample(.5f)[0], .5f * partial[0], .002f, "Cloud and cascade shadow visibility multiply");
        std::cout << "[PASS] PBR sun under clear, half-strength and dense cloud shadows: "
            << clear[0] << ", " << partial[0] << ", " << overcast[0] << ".\n";
    }
    scene = beforeDirectional; object = beforeDirectionalObject; updateScene();
    bindImage(sceneSet, 1, shadowView, rawShadow);
    std::cout << "[PASS] Primary sun shadow ownership and live shadow strength/enable controls in production PBR.\n";
    // A portal carries the remote HDR radiance and Bloom eligibility into the main view.
    auto portalPipeline = gpu.Pipeline(pbrLayout.handle,true,false,true);
    bindImage(materialSet,0,hdr,rawSampler);
    bindImage(materialSet,1,texture({.625f, 0, 0, 1}),rawSampler);
    const glm::vec4 viewExtents(8.0f, 8.0f, 1.0f, 1.0f);
    struct PortalPush { glm::mat4 transform{1}; glm::vec4 params{0}; glm::vec4 extents; };
    PortalPush portalPush{glm::mat4(1.0f), glm::vec4(0.0f), viewExtents};
    static_assert(sizeof(PortalPush) == 96);
    Pixel portalMask{};
    auto portal = draw(portalPipeline.handle,pbrLayout.handle,&portalPush,sizeof(portalPush),true,false,false,1.0f,&portalMask);
    Near(portal[0],4.12f,.015f,"Portal surface copies HDR radiance without display conversion");
    Near(portal[3],1,.001f,"Portal surface remains opaque inside the mask");
    Require(portalMask == Pixel{.625f, 0.0f, 0.0f, 2.0f}, "The aperture carries remote Bloom coverage and its grading marker");
    portalPush.transform[3].z = -.51f;
    portal = draw(portalPipeline.handle,pbrLayout.handle,&portalPush,sizeof(portalPush),true,false,false,1.0f,&portalMask);
    Near(portal[0],4.12f,.015f,"Portal surface survives crossing the camera near plane");
    Near(portal[3],1,.001f,"Near-plane portal keeps its surface coverage");
    Require(portalMask == Pixel{.625f, 0.0f, 0.0f, 2.0f}, "Near-plane portal retains the same scene mask");
    bindImage(materialSet,1,black,rawSampler);
    draw(portalPipeline.handle,pbrLayout.handle,&portalPush,sizeof(portalPush),true,false,false,1.0f,&portalMask);
    Require(portalMask == Pixel{0.0f, 0.0f, 0.0f, 2.0f}, "A remote sky pixel keeps its Bloom exclusion and portal grading");
    std::cout << "[PASS] Production portal shaders: HDR copy, remote Bloom eligibility, grading and near-plane coverage.\n";
    struct Mosaic { int enabled = 0; float size = 1; } mosaic;
    bindBuffer(compositeSet,2,gpu.Buffer(sizeof(mosaic),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,&mosaic).buffer,sizeof(mosaic));
    bindImage(compositeSet,0,hdr,rawSampler); bindImage(compositeSet,1,black,rawSampler); bindImage(compositeSet,3,black,rawSampler); bindImage(compositeSet,4,white,rawSampler);
    bindImage(compositeSet,5,white,rawSampler);
    auto comp = engine::MakeCompositeParameters(.5f,0,false,true,engine::ToneMappingSettings{});
    Near(draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0],.91485f,.002f,"Composite applies exposure before exactly one ACES curve");
    engine::ToneMappingSettings toneMapping; toneMapping.acesEnabled = false;
    comp = engine::MakeCompositeParameters(.125f,0,false,true,toneMapping);
    Near(draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0],.5f,.002f,"ACES bypass retains exposure in linear output");
    bindImage(compositeSet,3,texture({.2f,.2f,.2f,.5f}),rawSampler);
    bindImage(compositeSet,4,texture({.25f,.25f,.25f,1}),rawSampler);
    Near(draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0],.075f,.002f,"Forward composite applies SSR/AO before exposure");
    comp = engine::MakeCompositeParameters(.125f,0,false,true,toneMapping,true);
    Near(draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0],.5f,.002f,"Deferred composite does not apply HDR SSR/AO twice");
    bindImage(compositeSet,3,black,rawSampler);bindImage(compositeSet,4,white,rawSampler);
    comp = engine::MakeCompositeParameters(.125f,0,false,true,toneMapping);
    std::cout<<"[PASS] Deferred precomposed HDR bypasses duplicate SSR/AO in the final composite.\n";
    comp.exposure = .5f;
    Near(draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0],1,.002f,"ACES bypass safely clips HDR at display white");
    toneMapping.acesEnabled = true; toneMapping.acesCurve = {.8f,.2f,1.4f,.7f,.3f};
    comp = engine::MakeCompositeParameters(.5f,0,false,true,toneMapping);
    Near(draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0],3.6f/7.3f,.002f,"All five editable ACES coefficients reach the shader");
    toneMapping.acesCurve = {1,0,0,0,0};
    comp = engine::MakeCompositeParameters(.5f,0,false,true,toneMapping);
    Near(draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0],1,.002f,"ACES denominator guard prevents nonfinite curve output");
    comp = engine::MakeCompositeParameters(.5f,0,false,true,engine::ToneMappingSettings{});
    std::cout << "[PASS] Live ACES controls: bypass, exposure, five curve coefficients and finite denominator.\n";
    comp.exposure = 1;
    const float originalBrightness = draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0];
    comp.exposure = .35f;
    const float reducedBrightness = draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0];
    Require(reducedBrightness < originalBrightness,"Lower exposure darkens HDR scene and portal radiance");
    // Midtones reveal excessive exposure more clearly than an HDR highlight
    // already near the tone curve's shoulder. Check both presentation paths.
    bindImage(compositeSet,0,texture({.5f,.5f,.5f,1}),rawSampler);
    for (float srgbOutput : {0.f,1.f}) {
        comp.srgbOutput = srgbOutput; comp.exposure = .7f;
        const auto previousGray = draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false);
        comp.exposure = .35f;
        const auto currentGray = draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false);
        Require(currentGray[0] < previousGray[0] * .85f,"Lower exposure visibly darkens midtones in both presentation paths");
        for (uint32_t c = 1; c < 3; ++c) Near(currentGray[c],currentGray[0],.001f,"Exposure keeps neutral materials neutral");
        std::cout << "[PASS] Midtone exposure, sRGB target=" << srgbOutput << ": "
            << previousGray[0] << " -> " << currentGray[0] << ".\n";
    }
    bindImage(compositeSet,0,hdr,rawSampler);
    comp.exposure = .5f;
    comp.srgbOutput = 0;
    Near(draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0],.9616f,.002f,"UNORM presentation receives sRGB encoding");
    bindImage(compositeSet,0,black,rawSampler); comp.editorBackdrop = 1;
    auto backdrop = draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false);
    Require(backdrop[0] > .89f && backdrop[0] < .95f,"Editor backdrop remains in its authored display space");
    // A resolved edge has premultiplied radiance and fractional coverage. It
    // must blend with paper after tone mapping, rather than expose black clear.
    comp.srgbOutput = 1;
    bindImage(compositeSet,0,black,rawSampler);
    const auto paperLinear = draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false);
    bindImage(compositeSet,0,texture({1,.2f,.05f,1}),rawSampler);
    const auto surfaceLinear = draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false);
    for (float srgbOutput : {0.f,1.f}) {
        comp.srgbOutput = srgbOutput;
        bindImage(compositeSet,0,texture({.25f,.05f,.0125f,.25f}),rawSampler);
        const auto edge = draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false);
        for (uint32_t c = 0; c < 3; ++c) {
            float expected = paperLinear[c] * .75f + surfaceLinear[c] * .25f;
            if (srgbOutput < .5f) expected = expected <= .0031308f ? 12.92f*expected : 1.055f*std::pow(expected,1.f/2.4f)-.055f;
            Near(edge[c],expected,.003f,"MSAA coverage blends with paper in linear space without dark fringes");
        }
    }
    std::cout << "[PASS] MSAA editor edge coverage and paper compositing in both display paths.\n";
    std::cout << "[PASS] Production composite: HDR exposure, single tone map, display encoding and editor backdrop.\n";

    // Isolate the lens response from sky radiance, bloom and exposure adaptation.
    aimSun(50.f);
    scene.sunDisk = {glm::radians(2.f),0,0,.65f};
    bindImage(compositeSet,0,black,rawSampler);
    comp = engine::MakeCompositeParameters(.25f,0,false,true,engine::ToneMappingSettings{});
    VkSamplerCreateInfo nearestInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkSampler rawNearest{};
    VK_CHECK(vkCreateSampler(device,&nearestInfo,nullptr,&rawNearest));
    labut2::Sampler nearest(device,rawNearest);
    constexpr uint32_t depthSize = 128;
    auto makeDepth = [&](uint32_t edge) {
        std::vector<float> data(depthSize * depthSize);
        for (size_t i = 0; i < data.size(); ++i) data[i] = i % depthSize < edge ? 1.f : .5f;
        auto& image = gpu.Image(depthSize,VK_FORMAT_D32_SFLOAT);
        gpu.Upload(image.image,depthSize,1,data.data(),data.size()*sizeof(float),VK_IMAGE_ASPECT_DEPTH_BIT);
        return image.view;
    };
    const auto clearDepth = makeDepth(depthSize);
    const auto halfDepth = makeDepth(depthSize / 2 + depthSize / (2 * extent));
    const auto blockedDepth = makeDepth(0);
    auto flare = [&](VkImageView view) {
        bindImage(compositeSet,5,view,rawNearest);
        updateScene();
        return draw(compositePipeline.handle,compLayout.handle,&comp,sizeof(comp),false)[0];
    };
    const float visible = flare(clearDepth);
    const float partial = flare(halfDepth);
    const float hidden = flare(blockedDepth);
    Require(visible > .001f && visible > partial && partial > hidden,"Sun visibility did not smoothly attenuate lens flare");
    Near(hidden,0,.0001f,"Opaque geometry leaked lens flare");
    scene.sunLens.y = 0.f;
    const float withoutStreak = flare(clearDepth);
    scene.sunLens.x = 0.f;
    const float glowOnly = flare(clearDepth);
    Require(visible > withoutStreak && withoutStreak > glowOnly && glowOnly > 0.f,
        "Streak and ghost controls did not independently modulate the optical response");
    // Resolved color stays stable under projection jitter. Reconstructed depth
    // does too, while native depth follows the jittered geometry.
    scene.sunLens = {1,1,1,1};
    scene.projection[2].x = 2.f / depthSize;
    scene.projCam = scene.projection * scene.camera;
    Near(flare(clearDepth),visible,.001f,"Deferred TAA moved the flare with projection jitter");
    Require(flare(halfDepth) > partial,"Native depth did not follow the jittered sun projection");
    scene.sunLens.w = 2.f;
    Near(flare(halfDepth),partial,.001f,"Resolved depth retained a jitter offset");
    scene.projection[2].x = 0.f;
    scene.projCam = scene.projection * scene.camera;
    scene.sunLens.w = 0.f;
    scene.sunDisk.w = 0;
    Near(flare(clearDepth),0,.0001f,"Disabled lens flare changed composite color");
    scene.sunDisk.w = .65f;
    scene.lightColor.w = 0;
    Near(flare(clearDepth),0,.0001f,"An unpowered sun produced lens flare");
    scene.lightColor.w = 2.5f;
    scene.atmosphere[0] = {glm::vec3(scene.lightPos),1};
    scene.atmosphere[1] = {1,1,1,1};
    scene.atmosphere[2] = {1,4,1800,1};
    Near(flare(clearDepth),0,.0001f,"Thick cloud cover leaked lens flare");
    aimSun(50.f);
    scene.sunDisk.w = .65f;
    scene.camera = glm::lookAtRH(glm::vec3(0),glm::vec3(0,.5f,-1),glm::vec3(0,1,0));
    scene.projCam = scene.projection * scene.camera;
    Near(flare(clearDepth),0,.0001f,"A sun behind the camera produced lens flare");
    std::cout << "[PASS] Lens flare under clear, partial and blocked depth: " << visible << ", " << partial << ", " << hidden
        << ". Checked ghosts, streaks, jitter, power, disable, clouds and rear hemisphere.\n";
}
void TestBloomAndEyeMeter(Gpu& gpu) {
    const VkDevice device = gpu.context.device;
    std::array<VkDescriptorSetLayoutBinding, 5> bindings{};
    for (uint32_t i = 0; i < bindings.size(); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = uint32_t(bindings.size()); setInfo.pBindings = bindings.data();
    VkDescriptorSetLayout rawSetLayout{};
    VK_CHECK(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &rawSetLayout));
    labut2::DescriptorSetLayout setLayout(device, rawSetLayout);
    struct Prefilter {
        float threshold = 1.0f, softKnee = 0.5f, peakLimit = 5.0f;
        uint32_t flags{};
    } parameters;
    struct TemporalBloom {
        glm::vec2 currentJitter{}, previousJitter{};
        float nearPlane = .2f, farPlane = 100.f;
        uint32_t historyValid = 0;
        float bloomThreshold = engine::BloomSettings{}.threshold;
    } temporalParameters;
    static_assert(sizeof(Prefilter) == 16);
    static_assert(sizeof(TemporalBloom) == 32);
    const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(TemporalBloom)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pSetLayouts = &rawSetLayout; layoutInfo.pPushConstantRanges = &range;
    VkPipelineLayout rawLayout{};
    VK_CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &rawLayout));
    labut2::PipelineLayout layout(device, rawLayout);
    auto prefilter = gpu.Pipeline(rawLayout, false, false, false, false, false, false, false, "bloom_prefilter.frag.spv");
    auto temporal = gpu.Pipeline(rawLayout, false, false, false, false, false, false, false, "bloom_temporal.frag.spv");
    auto downsample = gpu.Pipeline(rawLayout, false, false, false, false, false, false, false, "bloom_downsample.frag.spv");
    auto upsample = gpu.Pipeline(rawLayout, false, false, false, false, false, false, false, "bloom_upsample.frag.spv");
    constexpr VkFormat meterFormat = VK_FORMAT_R32_SFLOAT;
    auto eyeMeter = gpu.Pipeline(rawLayout, false, false, false, false, false, false, false,
        "eye_adaptation_meter.frag.spv", nullptr, meterFormat, VK_COLOR_COMPONENT_R_BIT);

    const VkDescriptorPoolSize density{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, uint32_t(bindings.size())};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = poolInfo.poolSizeCount = 1; poolInfo.pPoolSizes = &density;
    VkDescriptorPool rawPool{};
    VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &rawPool));
    labut2::DescriptorPool pool(device, rawPool);
    VkDescriptorSetAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocateInfo.descriptorPool = rawPool; allocateInfo.descriptorSetCount = 1; allocateInfo.pSetLayouts = &rawSetLayout;
    VkDescriptorSet set{};
    VK_CHECK(vkAllocateDescriptorSets(device, &allocateInfo, &set));
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.minFilter = samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler rawSampler{};
    VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &rawSampler));
    labut2::Sampler sampler(device, rawSampler);
    samplerInfo.minFilter = samplerInfo.magFilter = VK_FILTER_NEAREST;
    VkSampler rawNearest{};
    VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &rawNearest));
    labut2::Sampler nearest(device, rawNearest);

    auto texture = [&](uint32_t size, const std::vector<Pixel>& pixels) {
        const auto& image = gpu.Image(size, VK_FORMAT_R32G32B32A32_SFLOAT);
        gpu.Upload(image.image, size, 1, pixels.data(), pixels.size() * sizeof(Pixel));
        return image.view;
    };
    const auto black = texture(1, {{0, 0, 0, 0}}), white = texture(1, {{1, 1, 1, 1}});
    auto draw = [&](VkPipeline pipeline, uint32_t size, std::array<VkImageView, 5> sources,
                    const void* push = nullptr, uint32_t bytes = 0, VkFormat outputFormat = VK_FORMAT_R16G16B16A16_SFLOAT) {
        std::array<VkDescriptorImageInfo, 5> images{};
        std::array<VkWriteDescriptorSet, 5> writes{};
        for (uint32_t i = 0; i < images.size(); ++i) {
            images[i] = {pipeline == temporal.handle && i >= 2 ? rawNearest : rawSampler,
                sources[i] ? sources[i] : black, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = set; writes[i].dstBinding = i; writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[i].pImageInfo = &images[i];
        }
        vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
        const auto& target = gpu.Image(size, outputFormat);
        gpu.Begin();
        gpu.Barrier(target.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = target.view; color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        const VkRect2D scissor{{}, {size, size}};
        const VkViewport viewport{0, 0, float(size), float(size), 0, 1};
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea = scissor; rendering.layerCount = rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
        vkCmdBeginRendering(gpu.command, &rendering);
        vkCmdSetViewport(gpu.command, 0, 1, &viewport);
        vkCmdSetScissor(gpu.command, 0, 1, &scissor);
        vkCmdBindPipeline(gpu.command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(gpu.command, VK_PIPELINE_BIND_POINT_GRAPHICS, rawLayout, 0, 1, &set, 0, nullptr);
        if (bytes) vkCmdPushConstants(gpu.command, rawLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, bytes, push);
        vkCmdDraw(gpu.command, 3, 1, 0, 0);
        vkCmdEndRendering(gpu.command);
        gpu.Barrier(target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        gpu.Submit();
        return std::pair{target.image, target.view};
    };
    auto checkRgb = [](const Pixel& actual, const Pixel& expected, const char* message) {
        for (uint32_t c = 0; c < 3; ++c) Near(actual[c], expected[c], .004f, message);
    };
    auto extract = [&](Pixel pixel, VkImageView mask, VkImageView ssr = {}, VkImageView ao = {}) {
        const auto source = texture(1, {pixel});
        const auto result = draw(prefilter.handle, 1, {source, mask, ssr, ao}, &parameters, sizeof(parameters));
        return gpu.Read(result.first, 1)[0];
    };
    checkRgb(extract({4, 1, .25f, 1}, white), {3, .75f, .1875f}, "Bloom preserves linear HDR channel ratios");
    parameters.threshold = 2;
    checkRgb(extract({4, 1, .25f, 1}, white), {2, .5f, .125f}, "Bloom responds to the live HDR threshold");
    parameters.threshold = 1;
    checkRgb(extract({.25f, .25f, .25f, 1}, white), {}, "Bloom rejects values below the soft knee");
    checkRgb(extract({1, .5f, .25f, 1}, white), {.125f, .0625f, .03125f}, "Bloom fades in around the threshold");
    parameters.softKnee = 0;
    checkRgb(extract({1, .5f, .25f, 1}, white), {}, "A zero knee uses a hard threshold");
    parameters.softKnee = .5f;
    parameters.peakLimit = 2.5f;
    checkRgb(extract({10000, 5000, 2500, 1}, white), {2.5f, 1.25f, .625f}, "Bloom peak clamp stays finite and preserves hue");
    parameters.peakLimit = 5;
    checkRgb(extract({4, 1, .25f, 1}, texture(1, {{0, 0, 0, 2}})), {}, "An ineligible pixel through a portal does not seed Bloom");
    checkRgb(extract({4, 1, .25f, 1}, texture(1, {{1, 0, 0, 2}})), {3, .75f, .1875f},
        "An eligible pixel through a portal seeds the same Bloom as the main view");
    parameters.flags = 1;
    checkRgb(extract({2, 1, .5f, .5f}, texture(1, {{.5f, 0, 0, 1}})), {1.5f, .75f, .375f},
        "The editor thresholds covered radiance before applying edge eligibility");
    checkRgb(extract({4, 2, 1, 0}, white), {}, "Uncovered editor background does not seed bloom");
    const auto reflection = texture(1, {{7, 3, 1, .5f}}), occlusion = texture(1, {{.25f, 0, 0, 1}});
    parameters.flags = 2;
    checkRgb(extract({4, 2, 1, 1}, white, reflection, occlusion), {3, 1.3125f, .46875f},
        "Forward bloom uses the composed SSAO and SSR color");
    parameters.flags = 0;
    checkRgb(extract({4, 2, 1, 1}, white, reflection, occlusion), {3, 1.5f, .75f},
        "Deferred bloom does not reapply SSAO and SSR");

    std::vector<Pixel> sparse(25, {0, 0, 0, 1});
    sparse.front() = {10000, 5000, 2500, 1};
    sparse.back() = {4, 1, .25f, 1};
    const auto input = texture(5, sparse);
    const auto filtered = draw(prefilter.handle, 3, {input, white}, &parameters, sizeof(parameters));
    const auto taps = gpu.Read(filtered.first, 3);
    Require(taps.front()[0] > 0 && taps.front()[0] < 1, "Sparse highlights are damped before entering the pyramid");
    checkRgb(taps.back(), {3, .75f, .1875f}, "Odd source extents retain the last row and column");
    std::cout << "[PASS] Bloom soft threshold, hue and peak, coverage, screen effects and sparse highlights.\n";

    const Pixel field{4, 1, .25f, 1};
    const auto constant = texture(5, std::vector<Pixel>(25, field));
    const auto fine = draw(prefilter.handle, 3, {constant, white}, &parameters, sizeof(parameters));
    const auto [coarseImage, coarseView] = draw(downsample.handle, 2, {fine.second});
    for (const auto& pixel : gpu.Read(coarseImage, 2))
        checkRgb(pixel, {3, .75f, .1875f}, "Downsampling retains flat-field energy");
    float spread = .6f;
    const auto combined = draw(upsample.handle, 3, {fine.second, coarseView}, &spread, sizeof(spread));
    for (const auto& pixel : gpu.Read(combined.first, 3))
        checkRgb(pixel, {3, .75f, .1875f}, "Upsampling retains flat-field energy");

    const auto coarseSparse = draw(downsample.handle, 2, {filtered.second});
    spread = 0;
    const auto narrow = draw(upsample.handle, 3, {filtered.second, coarseSparse.second}, &spread, sizeof(spread));
    spread = 1;
    const auto wide = draw(upsample.handle, 3, {filtered.second, coarseSparse.second}, &spread, sizeof(spread));
    const auto narrowPixels = gpu.Read(narrow.first, 3), widePixels = gpu.Read(wide.first, 3);
    checkRgb(narrowPixels.back(), taps.back(), "Zero spread retains the detail level");
    Require(widePixels.back()[0] < narrowPixels.back()[0] && widePixels[4][0] > narrowPixels[4][0],
        "Higher spread moves energy from a narrow highlight into a wider halo");
    std::cout << "[PASS] Bloom pyramid flat-field gain and adjustable halo spread.\n";

    constexpr uint32_t bloomSize = 3, sceneSize = 5;
    constexpr size_t center = bloomSize * (bloomSize / 2) + bloomSize / 2;
    constexpr float surfaceDepth = 5.f;
    const float nearPlane = temporalParameters.nearPlane, farPlane = temporalParameters.farPlane;
    const auto projectDepth = [&](float z) {
        return ((z - nearPlane) * farPlane) / ((farPlane - nearPlane) * z);
    };
    const float deviceDepth = projectDepth(surfaceDepth);
    const auto makeDepth = [&](const std::vector<float>& pixels) {
        auto& image = gpu.Image(sceneSize, VK_FORMAT_D32_SFLOAT);
        gpu.Upload(image.image, sceneSize, 1, pixels.data(), pixels.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
        return image.view;
    };
    const auto depthView = makeDepth(std::vector<float>(sceneSize * sceneSize, deviceDepth));
    const auto motion = texture(sceneSize, std::vector<Pixel>(sceneSize * sceneSize, Pixel{}));
    const auto metadata = texture(sceneSize, std::vector<Pixel>(sceneSize * sceneSize, Pixel{1, 0, 0, 1}));
    const auto portalMetadata = texture(sceneSize, std::vector<Pixel>(sceneSize * sceneSize, Pixel{1, 0, 0, 2}));
    const auto rawBloom = [&](float peak) {
        std::vector<Pixel> pixels(bloomSize * bloomSize, {0.f, 0.f, 0.f, 1.f});
        pixels[center] = {peak, peak * .5f, peak * .125f, 1.f};
        return texture(bloomSize, pixels);
    };
    constexpr float lowPeak = 0.f, highPeak = .08f;
    const auto dimBloom = rawBloom(lowPeak);
    const auto brightBloom = rawBloom(highPeak);
    const auto makeHistory = [&](float depth) {
        return texture(bloomSize, std::vector<Pixel>(bloomSize * bloomSize, Pixel{.065f, .0325f, .008125f, depth}));
    };
    const auto resolveBloom = [&](VkImageView current, VkImageView history, VkImageView coverage,
                                  VkImageView velocity = {}, VkImageView depth = {}) {
        return draw(temporal.handle, bloomSize, {current, history, depth ? depth : depthView, velocity ? velocity : motion, coverage},
            &temporalParameters, sizeof(temporalParameters));
    };
    const auto previous = makeHistory(surfaceDepth);
    const auto firstFrame = gpu.Read(resolveBloom(brightBloom, previous, metadata).first, bloomSize)[center];
    Near(firstFrame[0], highPeak, .003f, "A reset Bloom frame uses only current radiance");
    Near(firstFrame[3], surfaceDepth, .02f, "Bloom history stores linear surface depth");
    temporalParameters.currentJitter.x = .5f;
    const auto jitteredFirst = gpu.Read(resolveBloom(brightBloom, previous, metadata).first, bloomSize)[center];
    Near(jitteredFirst[0], highPeak * (2.f / 3.f), .003f, "Bloom removes projection jitter across an odd final block");
    temporalParameters.currentJitter.x = 0.f;
    temporalParameters.historyValid = 1;
    const auto validHistory = gpu.Read(resolveBloom(dimBloom, previous, metadata).first, bloomSize)[center];
    Require(validHistory[0] > lowPeak + .01f, "Bloom uses history on a matching visible surface");
    const auto disoccluded = gpu.Read(resolveBloom(brightBloom, makeHistory(30.f), metadata).first, bloomSize)[center];
    Near(disoccluded[0], highPeak, .003f, "Bloom rejects history from a different depth");
    const auto throughPortal = gpu.Read(resolveBloom(brightBloom, previous, portalMetadata).first, bloomSize)[center];
    Near(throughPortal[0], highPeak, .003f, "Portals retain their current-frame Bloom radiance");
    Require(throughPortal[3] < -1.f, "Bloom Portal pixels cannot seed future history");

    std::vector<Pixel> shiftedHistory(bloomSize * bloomSize, {0.f, 0.f, 0.f, surfaceDepth});
    shiftedHistory[center + 1] = {.065f, .0325f, .008125f, surfaceDepth};
    const auto shifted = texture(bloomSize, shiftedHistory);
    const auto velocity = texture(sceneSize, std::vector<Pixel>(sceneSize * sceneSize, Pixel{2.f, 0.f, 0.f, 0.f}));
    temporalParameters.previousJitter.x = .5f;
    const auto reprojected = gpu.Read(resolveBloom(dimBloom, shifted, metadata, velocity).first, bloomSize)[center];
    Require(reprojected[0] > .03f, "Bloom follows previous-minus-current pixel motion after removing jitter");
    temporalParameters.previousJitter.x = 0.f;

    // A one-pixel emitter against the sky moves across the prefilter block
    // boundary with projection jitter. Its surface remains visible in both frames.
    std::vector<float> edgeDepth(sceneSize * sceneSize, 1.f);
    constexpr size_t inside = 2 * sceneSize + 2, outside = inside - 1;
    edgeDepth[inside] = deviceDepth;
    const auto insideDepth = makeDepth(edgeDepth);
    std::swap(edgeDepth[inside], edgeDepth[outside]);
    const auto outsideDepth = makeDepth(edgeDepth);
    const auto sceneMotion = [&](float x) {
        return texture(sceneSize, std::vector<Pixel>(sceneSize * sceneSize, Pixel{x, 0, 0, 0}));
    };
    const auto right = sceneMotion(.5f), left = sceneMotion(-.5f);
    constexpr int warmup = 16, measured = 8;
    for (bool edge : {false, true}) {
        VkImageView historyView = previous;
        float resolvedMin = 1.f, resolvedMax = 0.f, resolvedSum = 0.f;
        const float jitter = edge ? .25f : 0.f;
        for (int i = 0; i < warmup + measured; ++i) {
            const bool lit = i % 2 == 0;
            temporalParameters.currentJitter.x = lit ? jitter : -jitter;
            temporalParameters.previousJitter.x = -temporalParameters.currentJitter.x;
            const auto [image, view] = resolveBloom(lit ? brightBloom : dimBloom, historyView, metadata,
                edge ? (lit ? left : right) : motion, edge ? (lit ? insideDepth : outsideDepth) : depthView);
            historyView = view;
            if (i < warmup) continue;
            const auto pixel = gpu.Read(image, bloomSize)[center];
            Near(pixel[3], surfaceDepth, .02f, "Bloom lost the emitter's depth across jitter phases");
            resolvedMin = std::min(resolvedMin, pixel[0]);
            resolvedMax = std::max(resolvedMax, pixel[0]);
            resolvedSum += pixel[0];
        }
        // One input pixel is half a Bloom texel. Account for the bilinear shift of the isolated seed.
        const float expectedMean = (lowPeak + highPeak) * .5f * (1.f - jitter * .5f);
        std::cout << "Temporal Bloom " << (edge ? "edge" : "flat") << " peak: " << resolvedMin << " to " << resolvedMax
            << ", mean " << resolvedSum / measured << " (expected " << expectedMean << ").\n";
        Require(resolvedMax - resolvedMin < .25f * (highPeak - lowPeak), "Temporal Bloom did not suppress flicker");
        Near(resolvedSum / measured, expectedMean, .1f * expectedMean, "Temporal Bloom lost highlight energy");
    }
    temporalParameters.currentJitter = temporalParameters.previousJitter = {};
    // Subpixel signage can disappear from the entire depth footprint on
    // alternate jitter phases. Test both directions against a distant wall.
    std::vector<float> street(sceneSize * sceneSize, projectDepth(60.f));
    const auto wall = makeDepth(street);
    street[inside] = projectDepth(30.f);
    const auto bulb = makeDepth(street);
    std::vector<Pixel> streetHistory(bloomSize * bloomSize, {0.f, 0.f, 0.f, 60.f});
    streetHistory[center] = {.065f, .0325f, .008125f, 60.f};
    const auto visible = resolveBloom(brightBloom, texture(bloomSize, streetHistory), metadata, motion, bulb);
    const auto covered = gpu.Read(visible.first, bloomSize)[center];
    const auto missing = gpu.Read(resolveBloom(dimBloom, visible.second, metadata, motion, wall).first, bloomSize)[center];
    Require(covered[0] < .071f && missing[0] > .055f, "Distant Bloom flashed as a stationary bulb lost coverage");
    const auto flatCut = gpu.Read(resolveBloom(dimBloom, makeHistory(30.f), metadata, motion, wall).first, bloomSize)[center];
    Near(flatCut[0], 0.f, .001f, "Unrelated flat far surfaces shared Bloom history");
    const auto movingCut = gpu.Read(resolveBloom(dimBloom, visible.second, metadata, right, wall).first, bloomSize)[center];
    Near(movingCut[0], 0.f, .001f, "A moving edge retained the distant bulb's Bloom");

    std::vector<Pixel> crossingMotion(sceneSize * sceneSize, Pixel{});
    crossingMotion[inside] = {2.f, 0, 0, 0};
    const auto crossing = resolveBloom(dimBloom, previous, metadata, texture(sceneSize, crossingMotion), insideDepth);
    const auto movingEdge = gpu.Read(crossing.first, bloomSize)[center];
    Near(movingEdge[0], 0.f, .001f, "A moving foreground dragged the background glow");
    Require(movingEdge[3] < -1.f, "Conflicting motion seeded future Bloom history");
    std::cout << "[PASS] DLSS and DLAA Bloom stabilization, jittered edges, motion, reset, disocclusion and Portal rejection.\n";

    // Sky, a quarter-covered surface, blank editor paper, and a Portal.
    const auto meteringScene = texture(2, {{4, .5f, 2, 1}, {1, .125f, .5f, .25f}, {8, 8, 8, 0}, {16, 8, 4, 1}});
    const auto meteringMetadata = texture(2, {{0, 0, 0, 1}, {.25f, 0, 0, .25f}, {0, 0, 0, 0}, {0, 0, 0, 2}});
    const auto meter = [&](uint32_t flags) {
        const auto target = draw(eyeMeter.handle, 2, {meteringScene, meteringMetadata, reflection, occlusion},
            &flags, sizeof(flags), meterFormat);
        std::array<float, 4> values{};
        const auto& staging = gpu.Buffer(sizeof(values), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        gpu.Begin();
        gpu.Barrier(target.first, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {2, 2, 1};
        vkCmdCopyImageToBuffer(gpu.command, target.first, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1, &copy);
        VkBufferMemoryBarrier toHost{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        toHost.srcQueueFamilyIndex = toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toHost.buffer = staging.buffer; toHost.size = sizeof(values);
        vkCmdPipelineBarrier(gpu.command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            0, 0, nullptr, 1, &toHost, 0, nullptr);
        gpu.Submit();
        void* mapped{};
        VK_CHECK(vmaMapMemory(gpu.allocator.allocator, staging.allocation, &mapped));
        VK_CHECK(vmaInvalidateAllocation(gpu.allocator.allocator, staging.allocation, 0, VK_WHOLE_SIZE));
        std::memcpy(values.data(), mapped, sizeof(values));
        vmaUnmapMemory(gpu.allocator.allocator, staging.allocation);
        return values;
    };
    const auto logLuminance = [](float r, float g, float b) {
        return std::log2(r * .2126f + g * .7152f + b * .0722f);
    };
    constexpr float tolerance = .00002f;
    const float skyLuminance = logLuminance(4, .5f, 2);
    const auto gameMeter = meter(0);
    Near(gameMeter[0], skyLuminance, tolerance, "Eye adaptation meters Game sky with Rec.709 log luminance");
    Near(gameMeter[3], -100.0f, tolerance, "Eye adaptation excludes Portal alpha markers");
    const auto editorMeter = meter(1);
    Near(editorMeter[1], skyLuminance, tolerance, "Eye adaptation recovers covered editor radiance");
    Near(editorMeter[2], -100.0f, tolerance, "Eye adaptation excludes blank editor paper");
    const auto forwardMeter = meter(2);
    Near(forwardMeter[0], logLuminance(4, 1.5625f, .75f), tolerance, "Forward metering includes late SSAO and SSR");
    Near(forwardMeter[3], -100.0f, tolerance, "Forward metering retains Portal exclusion");
    std::cout << "[PASS] Eye adaptation GPU metering, coverage, Portal exclusion, sky and Forward effects.\n";
}
void TestBake(Gpu& gpu) {
    constexpr uint32_t size = 32;
    std::vector<Pixel> pixels(size * size * 6, {1, 1, 1, 1});
    auto& source = gpu.Image(size, VK_FORMAT_R32G32B32A32_SFLOAT, 6, true);
    const VkImage image = source.image; const VkImageView view = source.view;
    gpu.Upload(image, size, 6, pixels.data(), pixels.size() * sizeof(Pixel));
    IblBakeSettings settings{32, 8, 32, 512, 1024};
    auto ibl = create_ibl_resources(gpu.context, gpu.allocator, gpu.pool, view, gpu.shaders.c_str(), settings);
    Require(ibl.prefilteredMipLevels == 6, "Complete prefilter mip chain");
    for (uint32_t mip = 0; mip < 6; ++mip)
        for (auto& pixel : gpu.Read(ibl.prefilteredEnvMap.image, size >> mip, mip, 6, 6))
            for (uint32_t c = 0; c < 3; ++c) Near(pixel[c], 1, .005f, "Constant environment stays constant at every roughness");
    for (auto& pixel : gpu.Read(ibl.irradianceMap.image, 8, 0, 6))
        for (uint32_t c = 0; c < 3; ++c) Near(pixel[c], 1, .005f, "Diffuse irradiance/pi normalization");
    const auto lut = gpu.Read(ibl.brdfLut.image, 32);
    for (auto& p : lut) Require(std::isfinite(p[0]) && std::isfinite(p[1]) && p[0] >= 0 && p[1] >= 0 && p[0] + p[1] < 1.04f,
        "DFG integral is finite and bounded including grazing/rough endpoints");
    Require(lut.back()[0] < .4f && lut[31][0] > .99f, "DFG captures rough GGX masking loss");
    std::cout << "[PASS] Constant radiance, all mip levels/faces, diffuse normalization, DFG endpoint/finite checks.\n";
    TestShading(gpu, ibl);

    // Asymmetric face colors catch face swaps; the final mip must mix them.
    const Pixel colors[6] = {{1,0,0,1}, {0,1,0,1}, {0,0,1,1}, {1,1,0,1}, {1,0,1,1}, {0,1,1,1}};
    for (uint32_t face = 0; face < 6; ++face) std::fill_n(pixels.begin() + face * size * size, size * size, colors[face]);
    auto& pattern = gpu.Image(size, VK_FORMAT_R32G32B32A32_SFLOAT, 6, true);
    const VkImageView patternView = pattern.view;
    gpu.Upload(pattern.image, size, 6, pixels.data(), pixels.size() * sizeof(Pixel));
    auto blurred = create_ibl_resources(gpu.context, gpu.allocator, gpu.pool, patternView, gpu.shaders.c_str(), settings);
    TestShading(gpu,blurred,false,true);
    const auto smooth = gpu.Read(blurred.prefilteredEnvMap.image, size, 0, 6, 6);
    const auto rough = gpu.Read(blurred.prefilteredEnvMap.image, 1, 5, 6, 6);
    for (uint32_t face = 0; face < 6; ++face) {
        const auto& center = smooth[face * size * size + (size / 2) * size + size / 2];
        for (uint32_t c = 0; c < 3; ++c) Near(center[c], colors[face][c], .01f, "Cube face orientation");
        float distance = 0; for (uint32_t c = 0; c < 3; ++c) distance += std::abs(rough[face][c] - colors[face][c]);
        Require(distance > .3f, "Rough reflections broaden across cube faces instead of darkening");
    }
    std::cout << "[PASS] Cubemap face identity and rough GGX reflection broadening.\n";

    // Feed a real HDR mip chain to both the startup and hot-reload paths.
    // The blue channel stresses the RGBA16F limit, green identifies each face.
    for (uint32_t face = 0; face < 6; ++face)
        std::fill_n(pixels.begin() + face * size * size, size * size, Pixel{4.f, float(face), 65504.f, 1.f});
    auto& hdr = gpu.Image(size, VK_FORMAT_R32G32B32A32_SFLOAT, 6, true);
    gpu.Upload(hdr.image, size, 6, pixels.data(), pixels.size() * sizeof(Pixel));
    auto mips = create_ibl_resources(gpu.context, gpu.allocator, gpu.pool, hdr.view, gpu.shaders.c_str(), settings);
    const auto hdrView = mips.prefilteredEnvMap.view;
    settings.prefilterSize = size / 2;
    auto startup = create_ibl_resources(gpu.context, gpu.allocator, gpu.pool, hdrView, gpu.shaders.c_str(), settings);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    {
        IblBakeJob stale(gpu.context, gpu.allocator, gpu.pool, hdrView, false, gpu.shaders.c_str(), settings);
        while (!stale.CanDiscard()) {
            Require(std::chrono::steady_clock::now() < deadline, "IBL cancellation timed out");
            std::this_thread::yield();
        }
    }
    IblBakeJob reload(gpu.context, gpu.allocator, gpu.pool, hdrView, false, gpu.shaders.c_str(), settings);
    while (!reload.Poll()) {
        Require(std::chrono::steady_clock::now() < deadline, "Asynchronous IBL bake timed out");
        std::this_thread::yield();
    }
    auto replacement = reload.Finish();
    Require(!replacement.brdfLut.view, "Hot reload skips the environment-independent DFG bake");
    replacement.brdfLut = std::move(startup.brdfLut);
    Require(replacement.brdfLut.view && !startup.brdfLut.view, "Hot reload can retain the existing DFG LUT");
    Require(replacement.prefilteredMipLevels == startup.prefilteredMipLevels, "Hot reload preserves the mip count");
    const auto halfSize = gpu.Read(mips.prefilteredEnvMap.image, size / 2, 1, 6, mips.prefilteredMipLevels);
    const auto levels = replacement.prefilteredMipLevels;
    for (uint32_t mip = 0; mip < levels; ++mip) {
        const auto width = settings.prefilterSize >> mip;
        const auto actual = gpu.Read(replacement.prefilteredEnvMap.image, width, mip, 6, levels);
        Require(actual == gpu.Read(startup.prefilteredEnvMap.image, width, mip, 6, levels),
                "Hot reload matches the startup specular bake on all faces");
        if (mip == 0) for (size_t i = 0; i < actual.size(); ++i)
            Near(actual[i][1], halfSize[i][1], .01f, "Smooth reflection selects the matching source mip");
        for (const auto& pixel : actual) {
            Near(pixel[0], 4.f, .02f, "HDR highlights survive IBL hot reload");
            Near(pixel[2], 65504.f, 128.f, "HDR highlights stay finite at the half-float limit");
        }
    }
    const auto irradiance = gpu.Read(replacement.irradianceMap.image, settings.irradianceSize, 0, 6);
    Require(irradiance == gpu.Read(startup.irradianceMap.image, settings.irradianceSize, 0, 6),
            "Hot reload matches the startup diffuse bake on all faces");
    for (const auto& pixel : irradiance) Near(pixel[2], 65504.f, 128.f, "HDR irradiance stays finite");
    std::cout << "[PASS] Asynchronous HDR IBL, BRDF reuse, mip parity and half-float range.\n";
}
void TestProjectSkybox(Gpu& gpu, const char* path) {
    int width{}, height{}, channels{};
    stbi_set_flip_vertically_on_load(0);
    auto* loaded = stbi_load(path,&width,&height,&channels,4);
    Require(loaded != nullptr,"Project skybox PNG loads");
    const uint32_t size = uint32_t(width / 4);
    Require(width % 4 == 0 && height % 3 == 0 && width / 4 == height / 3,"Project skybox has six square cross faces");
    const uint32_t coords[6][2] = {{2,1},{0,1},{1,0},{1,2},{1,1},{3,1}};
    std::vector<uint8_t> pixels(size_t(size) * size * 6 * 4);
    for (uint32_t face = 0; face < 6; ++face) for (uint32_t y = 0; y < size; ++y)
        std::memcpy(pixels.data() + (size_t(face) * size * size + y * size) * 4,
            loaded + (size_t(coords[face][1] * size + y) * width + coords[face][0] * size) * 4, size * 4);
    stbi_image_free(loaded);
    auto& source = gpu.Image(size,VK_FORMAT_R8G8B8A8_SRGB,6,true);
    const VkImageView view = source.view;
    gpu.Upload(source.image,size,6,pixels.data(),pixels.size());
    // Use the exact production format, face extraction and bake resolutions.
    auto ibl = create_ibl_resources(gpu.context,gpu.allocator,gpu.pool,view,gpu.shaders.c_str());
    float minimum = 1.f, maximum = 0.f;
    for (auto& p : gpu.Read(ibl.irradianceMap.image,32,0,6)) {
        const float luminance = .2126f * p[0] + .7152f * p[1] + .0722f * p[2];
        Require(std::isfinite(luminance),"Actual project diffuse convolution is finite");
        minimum = std::min(minimum,luminance); maximum = std::max(maximum,luminance);
    }
    Require(minimum > .005f && maximum < 1.f,"Actual project diffuse cubemap is nonblack in every direction");
    std::cout << "[PASS] Project sRGB PNG convolution luminance: " << minimum << ".." << maximum << ".\n";
    TestShading(gpu,ibl,false);
}
}
int main(int argc, char** argv) try {
    Require(argc == 3, "Usage: PbrGpuTests shader-directory project-skybox");
    {
        Gpu gpu(argv[1]); TestBloomAndEyeMeter(gpu); TestBake(gpu); TestProjectSkybox(gpu,argv[2]);
    }
    Require(Gpu::validationErrors == 0, "No Vulkan validation errors");
    std::cout << "PBR GPU regression passed.\n"; return 0;
} catch (const std::exception& error) { std::cerr << "[FAIL] " << error.what() << '\n'; return 1; }
