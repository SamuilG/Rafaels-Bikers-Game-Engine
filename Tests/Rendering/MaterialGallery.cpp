// Headless, deterministic material comparisons. All displayed pixels come
// from the engine shaders, including the HDR resolve, ACES and sRGB encoding.
#define GLM_ENABLE_EXPERIMENTAL
#include "PbrGpuHarness.hpp"
#include "Runtime/Renderer/RenderUtilities/setup.hpp"
#include "Runtime/Scene/model_loader/engine_model.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <filesystem>
#include <numbers>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace {
using namespace glm;
constexpr float pi = std::numbers::pi_v<float>;
constexpr VkExtent2D output{1536, 576};
constexpr VkExtent2D hdr{2 * output.width, 2 * output.height};
constexpr VkFormat f16 = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat rgba = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat z32 = VK_FORMAT_D32_SFLOAT;
constexpr auto colorAttachment = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto depthAttachment = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
constexpr auto stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr float spacing = 2.38f;
constexpr float radius = .958f;
const vec3 eye{0,1.74f,11.8f};
using Screenshot = std::vector<uint8_t>;

struct Vertex { vec3 p; vec2 uv; vec3 n; };
struct Mesh { VkBuffer vertices, indices; uint32_t count; };
static_assert(sizeof(Vertex) == 32 && sizeof(PushConstants) == 128);

// Parametric mesh in the same position/UV/normal format as the game.
template<class F>
Mesh Surface(Gpu& gpu, int nx, int ny, F vertex) {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    for (int y = 0; y <= ny; ++y) for (int x = 0; x <= nx; ++x) {
        vertices.push_back(vertex(float(x)/nx, float(y)/ny));
        if (!x || !y) continue;
        const uint32_t d = uint32_t(vertices.size()-1), b = d-nx-1;
        indices.insert(indices.end(), {b-1, d-1, d, d, b, b-1});
    }
    return {gpu.Buffer(vertices.size()*sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertices.data()).buffer,
        gpu.Buffer(indices.size()*sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indices.data()).buffer,
        uint32_t(indices.size())};
}

vec3 Circle(float u) { return {sin((u-.5f)*2*pi), 0, cos((u-.5f)*2*pi)}; }

Mesh Sphere(Gpu& gpu) {
    return Surface(gpu, 224, 112, [](float u, float v) {
        const vec3 N = Circle(u) * sin(pi*v) + vec3(0,cos(pi*v),0);
        return Vertex{radius*N, {u,v}, N};
    });
}

template<class F>
Mesh Patch(Gpu& gpu, F position) {
    return Surface(gpu,224,132,[&](float u,float v) {
        const float a = clamp(v,.001f,.999f);
        const vec3 tangent = position(u+.0001f,a)-position(u-.0001f,a);
        const vec3 bitangent = position(u,a+.0001f)-position(u,a-.0001f);
        return Vertex{position(u,v),{u,v},normalize(cross(bitangent,tangent))};
    });
}

// Static procedural maps are generated once and reused in both captures.
template<class F>
VkImageView Texture(Gpu& gpu, uint32_t size, F sample) {
    std::vector<u8vec4> pixels;
    pixels.reserve(size_t(size)*size);
    for (uint32_t j = 0; j < size; ++j) for (uint32_t i = 0; i < size; ++i)
        pixels.emplace_back(clamp(sample((i+.5f)/size, (j+.5f)/size), 0.f, 1.f)*255.f+.5f);
    auto& image = gpu.Image(size, rgba);
    gpu.Upload(image.image, size, 1, pixels.data(), pixels.size()*4);
    return image.view;
}

// Ray directions follow ibl_bake.frag. The single procedural HDR environment
// is convolved and prefiltered by the production baker for every comparison.
IblResources StudioLights(Gpu& gpu) {
    constexpr int size = 256;
    std::vector<vec4> pixels;
    pixels.reserve(6*size*size);
    const auto strip = [](vec3 d, vec3 center, float width, float height, float angle = 0.f) {
        const vec3 n = normalize(center);
        const vec3 x = normalize(cross(vec3(0,1,0), n)), y = cross(n,x);
        if (dot(d,n) <= .05f) return 0.f;
        const vec2 uv = vec2(dot(d,x), dot(d,y)) / dot(n,d);
        const vec2 p = abs(mat2(cos(angle),sin(angle),-sin(angle),cos(angle))*uv) / vec2(width,height);
        return (1.f - smoothstep(.90f,1.03f,max(p.x,p.y))) * (1.f-.22f*p.y);
    };
    for (int face = 0; face < 6; ++face) for (int j = 0; j < size; ++j) for (int i = 0; i < size; ++i) {
        const float x = 2.f*(i+.5f)/size-1, y = 2.f*(j+.5f)/size-1;
        const vec3 faces[] = {{1,-y,-x},{-1,-y,x},{x,1,y},{x,-1,-y},{x,-y,1},{-x,-y,-1}};
        const auto d = normalize(faces[face]);
        vec3 light = mix(vec3(.055f,.065f,.09f),vec3(.30f,.38f,.52f),smoothstep(.05f,.95f,d.y));
        light += strip(d, {-1,1.1f,.8f}, .80f,.31f, .12f)*vec3(13,12,11);
        light += strip(d, {1,.4f,-.25f}, .105f,.97f)*vec3(4,7,12);
        light += strip(d, {-1,.1f,-1.2f}, .14f,.99f)*vec3(11,6,3);
        light += strip(d, {.1f,.85f,-1.f}, 1.7f,.23f)*vec3(3,4,6);
        light += strip(d, {.4f,-.43f,.84f}, .51f,.037f, -.12f)*vec3(.8f,.7f,.6f);
        pixels.emplace_back(light,1);
    }
    auto& cube = gpu.Image(size,VK_FORMAT_R32G32B32A32_SFLOAT,6,true);
    gpu.Upload(cube.image,size,6,pixels.data(),pixels.size()*sizeof(vec4));
    return create_ibl_resources(gpu.context,gpu.allocator,gpu.pool,cube.view,gpu.shaders.c_str(),{256,32,128,1024,1024});
}

lut::ImageWithView Target(Gpu& gpu, VkExtent2D extent, VkFormat format) {
    const bool depth = format == z32;
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = format;
    image.extent = {extent.width,extent.height,1};
    image.mipLevels = image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.usage = depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT :
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo info{};
    info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkImage raw{};
    VmaAllocation allocation{};
    VK_CHECK(vmaCreateImage(gpu.allocator.allocator,&image,&info,&raw,&allocation,nullptr));
    lut::Image owned(gpu.allocator.allocator,raw,allocation);
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = raw;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT),0,1,0,1};
    VkImageView rawView{};
    VK_CHECK(vkCreateImageView(gpu.context.device,&view,nullptr,&rawView));
    return lut::ImageWithView(std::move(owned), rawView);
}

struct Sample {
    Mesh mesh;
    PushConstants pc{};
    MaterialProperties p = MaterialProperties::Legacy();
    bool transparent = false;
    std::array<VkImageView, engine::kMaterialTextureCount> maps{};
    Sample(Mesh geometry, float x, vec3 color, float metallic, float roughness) : mesh(geometry) {
        pc.transform = translate(mat4(1),vec3(x,0,0));
        pc.baseColorFactor = vec4(color,1);
        pc.metallicFactor = metallic;
        pc.roughnessFactor = roughness;
        pc.emissiveFactor = {0,0,0,1};
    }
};

class Studio {
    Gpu& gpu;
    VkDevice device;
    IblResources ibl;
    lut::DescriptorSetLayout sceneLayout, materialLayout, compositeLayout, bones, background, gBufferLayout;
    lut::PipelineLayout pbrLayout, postLayout, transmissionLayout, lightingLayout;
    lut::Pipeline pbrPipeline, compositePipeline, transmissionPipeline, geometryPipeline, lightingPipeline;
    lut::Sampler linear, comparison, nearest;
    lut::DescriptorPool pool;
    VkDescriptorSet frame{}, post{}, sceneCopySet{}, gBufferSet{};
    lut::ImageWithView color, mask, normal, depth, display, reactive, sceneCopy;
    lut::ImageWithView albedo, emission, materialInfo;
    struct LightParameters { mat4 inverse; vec4 clear; } lighting{};
    VkImageView white{}, flat{};
    Mesh sphere;
    std::vector<Sample> stage;

    lut::DescriptorSetLayout Layout(int uniformIndex, uint32_t count = 5) {
        std::array<VkDescriptorSetLayoutBinding, 5> b{};
        for (uint32_t i = 0; i < b.size(); ++i)
            b[i] = {i, i == uniformIndex ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                1, VkShaderStageFlags(i == 0 && uniformIndex == 0 ? stages : VK_SHADER_STAGE_FRAGMENT_BIT), nullptr};
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = count;
        info.pBindings = b.data();
        VkDescriptorSetLayout out{};
        VK_CHECK(vkCreateDescriptorSetLayout(device,&info,nullptr,&out));
        return lut::DescriptorSetLayout(device,out);
    }
    lut::PipelineLayout PipelineLayout(std::initializer_list<VkDescriptorSetLayout> sets, VkShaderStageFlags flags, uint32_t size) {
        VkPushConstantRange push{flags,0,size};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = uint32_t(sets.size());
        info.pSetLayouts = sets.begin();
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &push;
        VkPipelineLayout raw{};
        VK_CHECK(vkCreatePipelineLayout(device,&info,nullptr,&raw));
        return lut::PipelineLayout(device,raw);
    }
    lut::Sampler Sampler(bool shadow, VkFilter filter = VK_FILTER_LINEAR) {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter = info.minFilter = filter;
        info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.compareEnable = shadow;
        info.compareOp = VK_COMPARE_OP_LESS;
        VkSampler raw{};
        VK_CHECK(vkCreateSampler(device,&info,nullptr,&raw));
        return lut::Sampler(device,raw);
    }
    VkDescriptorSet Allocate(VkDescriptorSetLayout layout) {
        VkDescriptorSetAllocateInfo a{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        a.descriptorPool = pool.handle;
        a.descriptorSetCount = 1;
        a.pSetLayouts = &layout;
        VkDescriptorSet set{};
        VK_CHECK(vkAllocateDescriptorSets(device,&a,&set));
        return set;
    }
    void Bind(VkDescriptorSet set, uint32_t slot, VkImageView view, VkSampler sampler = VK_NULL_HANDLE) {
        VkDescriptorImageInfo image{sampler ? sampler : linear.handle,view,sampled};
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,slot,0,1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&image,nullptr,nullptr};
        vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    }
    template<class T>
    void Uniform(VkDescriptorSet set, uint32_t slot, const T& data) {
        const auto buffer = gpu.Buffer(sizeof(data),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,&data).buffer;
        const VkDescriptorBufferInfo info{buffer,0,sizeof(data)};
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,slot,0,1,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,nullptr,&info,nullptr};
        vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    }
    void Prepare() {
        glsl::SceneUniform scene{};
        scene.cameraPos = vec4(eye,1);
        scene.camera = lookAtRH(eye,vec3(0,-.175f,0),vec3(0,1,0));
        scene.projection = perspectiveRH_ZO(radians(12.8f),float(hdr.width)/hdr.height,.1f,40.f);
        scene.projection[1][1] *= -1;
        scene.projCam = scene.projection*scene.camera;
        lighting.inverse = inverse(scene.projCam);
        scene.iblEnabled = 1;
        scene.environment.scalesRotation = {1,.28f,.59f,0};
        const auto light = [&](vec3 direction, vec3 tint, float intensity, float specular) {
            auto& l = scene.lights[scene.lightCount++];
            l.position = vec4(normalize(direction),0);
            l.color = vec4(tint,intensity);
            l.params.z = specular;
        };
        light({-.72f,1,.79f}, {1,.88f,.79f}, 2.45f, .40f);
        light({1,.43f,-.48f}, {.54f,.72f,1}, 1.7f, .24f);
        light({-.34f,.28f,-1}, {1,.77f,.53f}, 3.f, .22f);
        frame = Allocate(sceneLayout.handle);
        Uniform(frame,0,scene);
        const float shadowData[4]{1,1,1,1};
        auto& shadow = gpu.Image(1,z32,4);
        gpu.Upload(shadow.image,1,4,shadowData,sizeof(shadowData),VK_IMAGE_ASPECT_DEPTH_BIT);
        Bind(frame,1,shadow.view,comparison.handle);
        Bind(frame,2,ibl.prefilteredEnvMap.view,ibl.sampler.handle);
        Bind(frame,3,ibl.irradianceMap.view,ibl.sampler.handle);
        Bind(frame,4,ibl.brdfLut.view,ibl.sampler.handle);
        white = Texture(gpu,1,[](float,float){return vec4(1);});
        flat = Texture(gpu,1,[](float,float){return vec4(.5f,.5f,1,1);});
        post = Allocate(compositeLayout.handle);
        for (uint32_t i : {0,1,3,4}) Bind(post,i,i ? white : color.view);
        Uniform(post,2,vec4(0));
        Bind(post,5,depth.view,nearest.handle);
        Uniform(post,6,scene);
        sceneCopySet = Allocate(background.handle);
        Bind(sceneCopySet,0,sceneCopy.view);
        gBufferSet = Allocate(gBufferLayout.handle);
        const VkImageView inputs[]{albedo.view,normal.view,emission.view,materialInfo.view,depth.view};
        for (uint32_t i = 0; i < 5; ++i) Bind(gBufferSet,i,inputs[i],nearest.handle);
    }
    void Viewport(VkExtent2D size) {
        const VkViewport viewport{0,0,float(size.width),float(size.height),0,1};
        const VkRect2D scissor{{0,0},size};
        vkCmdSetViewport(gpu.command,0,1,&viewport);
        vkCmdSetScissor(gpu.command,0,1,&scissor);
    }
    VkRenderingAttachmentInfo Attachment(const lut::ImageWithView& image, bool z = false) {
        gpu.Barrier(image.image,VK_IMAGE_LAYOUT_UNDEFINED,z ? depthAttachment : colorAttachment,1,1,
            z ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
        VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        a.imageView = image.view;
        a.imageLayout = z ? depthAttachment : colorAttachment;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        if (z) a.clearValue.depthStencil = {1,0};
        return a;
    }
    void Draw(const Sample& object) {
        Require(object.p.Valid(),"Out-of-range gallery parameters");
        const auto material = Allocate(materialLayout.handle);
        gpu.BindMaterialProperties(material,object.p);
        for (uint32_t i = 0; i < object.maps.size(); ++i)
            Bind(material,i,object.maps[i] ? object.maps[i] : (i==4 || i==10) ? flat : white);
        VkDescriptorSet sets[]{frame,material};
        const auto layout = object.transparent ? transmissionLayout.handle : pbrLayout.handle;
        vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,2,sets,0,nullptr);
        vkCmdPushConstants(gpu.command,layout,stages,0,sizeof(object.pc),&object.pc);
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(gpu.command,0,1,&object.mesh.vertices,&offset);
        vkCmdBindIndexBuffer(gpu.command,object.mesh.indices,0,VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(gpu.command,object.mesh.count,1,0,0,0);
    }
    void DeferredLighting() {
        // Run production depth/normal-guided diffusion before copying the
        // opaque result for the transparent lens. No CPU approximation.
        for (auto image : {albedo.image,normal.image,emission.image,materialInfo.image})
            gpu.Barrier(image,colorAttachment,sampled);
        gpu.Barrier(depth.image,depthAttachment,sampled,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);
        std::array targets{Attachment(color),Attachment(mask)};
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea.extent = hdr;
        info.layerCount = 1;
        info.colorAttachmentCount = uint32_t(targets.size());
        info.pColorAttachments = targets.data();
        vkCmdBeginRendering(gpu.command,&info);
        vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,lightingPipeline.handle);
        const VkDescriptorSet sets[]{frame,gBufferSet};
        vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,lightingLayout.handle,0,2,sets,0,nullptr);
        vkCmdPushConstants(gpu.command,lightingLayout.handle,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(lighting),&lighting);
        vkCmdDraw(gpu.command,3,1,0,0);
        vkCmdEndRendering(gpu.command);
        gpu.Barrier(depth.image,sampled,depthAttachment,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    void Glass(const std::vector<Sample>& samples) {
        // Reproduce the production transparent pass's read-only background.
        gpu.Barrier(color.image,colorAttachment,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        gpu.Barrier(sceneCopy.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        region.extent = {hdr.width,hdr.height,1};
        vkCmdCopyImage(gpu.command,color.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            sceneCopy.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
        gpu.Barrier(sceneCopy.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,sampled);
        gpu.Barrier(color.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,colorAttachment);
        gpu.Barrier(mask.image,colorAttachment,colorAttachment);
        gpu.Barrier(depth.image,depthAttachment,depthAttachment,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);
        const auto load = [](VkImageView view,VkImageLayout layout) {
            VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            a.imageView = view;
            a.imageLayout = layout;
            a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            return a;
        };
        const std::array attachments{load(color.view,colorAttachment),load(mask.view,colorAttachment),Attachment(reactive)};
        const auto z = load(depth.view,depthAttachment);
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea.extent = hdr;
        info.layerCount = 1;
        info.colorAttachmentCount = uint32_t(attachments.size());
        info.pColorAttachments = attachments.data();
        info.pDepthAttachment = &z;
        vkCmdBeginRendering(gpu.command,&info);
        vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,transmissionPipeline.handle);
        vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,transmissionLayout.handle,3,1,
            &sceneCopySet,0,nullptr);
        for (const auto& s : samples) if (s.transparent) Draw(s);
        vkCmdEndRendering(gpu.command);
    }
    Screenshot Capture() {
        // The production compositor performs a bilinear 2x2 HDR resolve
        // before applying the same fixed exposure and ACES curve to each shot.
        gpu.Barrier(color.image,colorAttachment,sampled);
        gpu.Barrier(depth.image,depthAttachment,sampled,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);
        auto ldr = Attachment(display);
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea.extent = output;
        rendering.layerCount = rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &ldr;
        vkCmdBeginRendering(gpu.command,&rendering);
        Viewport(output);
        glsl::CompositeParameters params{};
        params.bloomStrength = 0;
        params.acesOptions.z = 1;
        params.srgbOutput = 0;
        vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,compositePipeline.handle);
        vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,postLayout.handle,0,1,&post,0,nullptr);
        vkCmdPushConstants(gpu.command,postLayout.handle,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(params),&params);
        vkCmdDraw(gpu.command,3,1,0,0);
        vkCmdEndRendering(gpu.command);
        gpu.Barrier(display.image,colorAttachment,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        const size_t size = size_t(output.width)*output.height*4;
        auto& readback = gpu.Buffer(size,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.imageExtent = {output.width,output.height,1};
        vkCmdCopyImageToBuffer(gpu.command,display.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.buffer,1,&copy);
        gpu.Submit();
        void* mapping{};
        VK_CHECK(vmaMapMemory(gpu.allocator.allocator,readback.allocation,&mapping));
        VK_CHECK(vmaInvalidateAllocation(gpu.allocator.allocator,readback.allocation,0,VK_WHOLE_SIZE));
        Screenshot shot(size);
        std::memcpy(shot.data(),mapping,size);
        vmaUnmapMemory(gpu.allocator.allocator,readback.allocation);
        return shot;
    }
    void SetDesign() {
        // Seamless cyclorama. A fixed contact-occlusion map under the plinths
        // is part of the set dressing, identical in all captures.
        const auto sweep = Surface(gpu, 2, 128, [](float u,float v) {
            const float x = 12*u-6;
            if (v<.25f) return Vertex{{x, .04f+16*(.25f-v),-3.2f},{u,v},{0,0,1}};
            if (v<.5f) {
                const float a = (v-.25f)*2*pi;
                return Vertex{{x,.04f-1.2f*sin(a),-2.f-1.2f*cos(a)},{u,v},{0,sin(a),cos(a)}};
            }
            return Vertex{{x,-1.16f,12*(v-.5f)-2},{u,v},{0,1,0}};
        });
        Sample room(sweep,0,{.09f,.116f,.168f},0,.85f);
        room.p.specularFactor = .11f;
        room.maps[0] = Texture(gpu,1024,[](float u,float v) {
            float x = u*12-6, z = (v-.5f)*12-2;
            float value = .15f + .52f*smoothstep(.09f,.46f,v);
            value *= 1.f-.45f*smoothstep(0.f,5.f,abs(x));
            for (float center : {-spacing,0.f,spacing}) {
                const float d = length(vec2(x-center,z));
                value *= .055f+.945f*smoothstep(.89f,1.39f,d);
            }
            return vec4(vec3(value),1);
        });
        stage.push_back(room);
        const auto disk = Surface(gpu,192,2,[](float u,float v) {
            const vec3 p = .91f*v*Circle(u);
            return Vertex{p-vec3(0,radius,0),{u,v},{0,1,0}};
        });
        const auto edge = Surface(gpu,192,16,[](float u,float v) {
            const vec3 r = Circle(u);
            const float b = min(1.f,2*v)*pi*.5f;
            return Vertex{(.91f+.032f*sin(b))*r-vec3(0,radius+.032f*(1-cos(b))+.108f*max(0.f,2*v-1),0),
                {u,v},r*sin(b)+vec3(0,cos(b),0)};
        });
        const auto band = Surface(gpu,192,1,[](float u,float v) {
            return Vertex{.927f*Circle(u)-vec3(0,radius+.14f+.015f*v,0),{u,v},Circle(u)};
        });
        const auto foot = Surface(gpu,192,1,[](float u,float v) {
            return Vertex{.90f*Circle(u)-vec3(0,radius+.155f+.047f*v,0),{u,v},Circle(u)};
        });
        const auto contact = Texture(gpu,256,[](float,float v) {
            return vec4(vec3(.015f+.98f*smoothstep(.1f,1.f,v)),1);
        });
        for (float x : {-spacing,0.f,spacing}) {
            const vec3 slate(.048f,.06f,.078f);
            Sample top(disk,x,slate,0,.58f);
            top.p.specularFactor = .05f;
            top.maps[0] = contact;
            stage.push_back(top);
            stage.emplace_back(edge,x,slate,.44f,.31f);
            stage.emplace_back(band,x,vec3(.56f,.37f,.19f),.9f,.33f);
            stage.emplace_back(foot,x,vec3(.01f),.44f,.5f);
        }
    }

public:
    explicit Studio(Gpu& g) : gpu(g), device(g.context.device), ibl(StudioLights(g)),
        sceneLayout(Layout(0)),materialLayout(g.MaterialLayout()),compositeLayout(g.CompositeLayout()),
        bones(Layout(-1,0)),background(Layout(-1,1)),gBufferLayout(Layout(-1)),
        pbrLayout(PipelineLayout({sceneLayout.handle,materialLayout.handle}, stages,128)),
        postLayout(PipelineLayout({compositeLayout.handle}, VK_SHADER_STAGE_FRAGMENT_BIT,sizeof(glsl::CompositeParameters))),
        transmissionLayout(PipelineLayout({sceneLayout.handle,materialLayout.handle,bones.handle,background.handle},stages,128)),
        lightingLayout(PipelineLayout({sceneLayout.handle,gBufferLayout.handle},VK_SHADER_STAGE_FRAGMENT_BIT,sizeof(lighting))),
        pbrPipeline(g.Pipeline(pbrLayout.handle,true,false,false,false,false,false,true)),
        compositePipeline(g.Pipeline(postLayout.handle,false,false,false,false,false,false,false,nullptr,nullptr,rgba)),
        geometryPipeline(g.Pipeline(pbrLayout.handle,true,false,false,false,true)),
        lightingPipeline(g.Pipeline(lightingLayout.handle,false,false,false,false,false,true)),
        linear(Sampler(false)),comparison(Sampler(true)),nearest(Sampler(false,VK_FILTER_NEAREST)),
        color(Target(g,hdr,f16)),mask(Target(g,hdr,f16)),normal(Target(g,hdr,f16)),depth(Target(g,hdr,z32)),
        display(Target(g,output,rgba)),reactive(Target(g,hdr,VK_FORMAT_R8_UNORM)),sceneCopy(Target(g,hdr,f16)),
        albedo(Target(g,hdr,f16)),emission(Target(g,hdr,f16)),materialInfo(Target(g,hdr,f16)),sphere(Sphere(g)) {
        const TransparencyAttachments attachments;
        transmissionPipeline = gpu.Pipeline(transmissionLayout.handle,true,false,false,false,false,false,true,
            "transparent.frag.spv",&attachments);
        constexpr uint32_t maxSets = 192;
        const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,maxSets},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,maxSets*engine::kMaterialTextureCount}};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = maxSets;
        info.poolSizeCount = 2;
        info.pPoolSizes = sizes;
        VkDescriptorPool raw{};
        VK_CHECK(vkCreateDescriptorPool(device,&info,nullptr,&raw));
        pool = lut::DescriptorPool(device,raw);
        Prepare();
        SetDesign();
    }
    Screenshot Render(const std::vector<Sample>& samples, bool deferred) {
        gpu.Begin();
        std::array<VkRenderingAttachmentInfo,4> attachments{};
        if (deferred) attachments = {Attachment(albedo),Attachment(normal),Attachment(emission),Attachment(materialInfo)};
        else attachments = {Attachment(color),Attachment(mask),Attachment(normal)};
        auto z = Attachment(depth,true);
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea.extent = hdr;
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = deferred ? 4 : 3;
        rendering.pColorAttachments = attachments.data();
        rendering.pDepthAttachment = &z;
        vkCmdBeginRendering(gpu.command,&rendering);
        Viewport(hdr);
        vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,deferred ? geometryPipeline.handle : pbrPipeline.handle);
        for (const auto& sample : stage) Draw(sample);
        for (const auto& sample : samples) if (!sample.transparent) Draw(sample);
        vkCmdEndRendering(gpu.command);
        if (deferred) DeferredLighting();
        if (std::any_of(samples.begin(),samples.end(),[](const auto& s){return s.transparent;})) Glass(samples);
        return Capture();
    }
    void Compare(const std::filesystem::path& directory, int phase,
        const std::vector<Sample>& before, const std::vector<Sample>& after) {
        const auto a = Render(before,phase==4);
        const auto b = Render(after,phase==4);
        std::array<size_t,3> changes{};
        for (size_t i = 0; i < a.size(); i+=4) {
            Require(a[i+3] == 255 && b[i+3] == 255,"Unresolved display alpha");
            const int delta = abs(int(a[i])-b[i])+abs(int(a[i+1])-b[i+1])+abs(int(a[i+2])-b[i+2]);
            const size_t row = i/4/output.width;
            if (row < 12 || row >= output.height-12)
                Require(delta == 0,"Background changed outside the sample area");
            if (delta>9) ++changes[(i/4)%output.width/(output.width/3)];
        }
        std::cout << "Phase " << phase << " changed pixels L/C/R: "
            << changes[0] << " / " << changes[1] << " / " << changes[2] << '\n';
        const auto save = [&](const Screenshot& image, const char* suffix) {
            const auto path = directory / ("phase"+std::to_string(phase)+suffix+".png");
            Require(stbi_write_png(path.string().c_str(),output.width,output.height,4,image.data(),4*output.width) != 0,
                "Cannot save screenshot");
        };
        for (auto changed : changes) Require(changed > 2000,"Gallery sample lost its material response");
        save(a,"-before");
        save(b,"-after");
    }
    void Gallery(const std::filesystem::path& directory) {
        // Phase 1. Isolated IOR + tint, normal + AO, and emissive strength.
        Sample enamel(sphere,-spacing,{.015f,.12f,.26f},0,.24f);
        Sample relief(sphere,0,{.21f,.44f,.32f},.24f,.46f);
        Sample lamp(sphere,spacing,{.026f,.029f,.039f},.65f,.22f);
        relief.maps[4] = Texture(gpu,1024,[](float u,float v) {
            const float a = 2*pi*(30*u+10*v), b = 2*pi*(30*u-10*v);
            vec3 n = normalize(vec3(.18f*(cos(a)+cos(b)),.18f*(cos(a)-cos(b)),1));
            return vec4(n*.5f+.5f,1);
        });
        relief.maps[5] = Texture(gpu,1024,[](float u,float v) {
            return vec4(.45f+.4f*cos(60*pi*u)*cos(20*pi*v));
        });
        lamp.maps[3] = Texture(gpu,1024,[](float u,float v) {
            float wave = v+.076f*sin(6*pi*u+.9f)*sin(v*pi);
            float ring = abs(fract(wave*16)-.5f);
            return vec4(vec3(1.f-smoothstep(.071f,.087f,ring)),1);
        });
        lamp.pc.emissiveFactor = {.046f,.012f,.003f,1};
        auto before = std::vector{enamel,relief,lamp};
        enamel.p.ior = 2.32f;
        enamel.p.specularColorFactor = {1.75f,.74f,.23f};
        relief.p.normalScale = .32f;
        relief.p.occlusionStrength = .3f;
        lamp.p.emissiveStrength = 33;
        Compare(directory,1,before,{enamel,relief,lamp});

        // Phase 2. Automotive topcoat, a fluted fabric drape and both layers.
        const auto drape = Patch(gpu,[](float u,float v) {
            const float t = 2*pi*u;
            const float fold = t*10+.75f*sin(3*t+5*v);
            const float ripple = sin(fold)+.25f*sin(2*fold+1.6f);
            const float r = .74f*sin(min(1.f,v*2.3f)*pi*.5f)
                + v*v*(.13f+.16f*ripple) + .04f*sin(3*t)*v;
            const float h = .84f-1.765f*pow(v,1.6f)+.016f*v*ripple+.009f*v*sin(3*t);
            return Circle(u)*r+vec3(0,h,0);
        });
        Sample lacquer(sphere,-spacing,{.45f,.011f,.006f},.55f,.54f);
        Sample velvet(drape,0,{.10f,.009f,.074f},0,.84f);
        Sample midnight(sphere,spacing,{.009f,.018f,.067f},.18f,.68f);
        velvet.maps[0] = Texture(gpu,1024,[](float u,float v) {
            return vec4(vec3(.88f+.09f*cos(152*pi*u)*cos(248*pi*v)),1);
        });
        before = {lacquer,velvet,midnight};
        lacquer.p.clearcoatFactor = 1;
        lacquer.p.clearcoatRoughness = .095f;
        velvet.p.sheenColor = {.76f,.29f,.72f};
        velvet.p.sheenRoughness = .48f;
        midnight.p.sheenColor = {.06f,.37f,.65f};
        midnight.p.sheenRoughness = .32f;
        midnight.p.clearcoatFactor = .91f;
        midnight.p.clearcoatRoughness = .15f;
        Compare(directory,2,before,{lacquer,velvet,midnight});

        // Phase 3. Tangent-space GGX, diffuse backlighting and POM.
        Sample brushed(sphere,-spacing,{.75f,.39f,.16f},1,.29f);
        const auto leafMesh = Patch(gpu,[](float u,float v) {
            float s = u*2-1;
            float w = pow(max(0.f,sin(v*pi)),.74f)*(.85f-.15f*cos(pi*v));
            float x = s*w*(1.f+.014f*cos(54*pi*v)) + .22f*pow(1-v,3.f);
            float y = radius*(1-2*v);
            float z = w*(.24f*abs(s)+.065f*cos(8*pi*v)*s*s)+.3f*y*y+.17f*x;
            return vec3(x,y,z);
        });
        Sample leaf(leafMesh,0,{.11f,.36f,.043f},0,.60f);
        const auto vein = [](float u,float v) {
            const float s = abs(u*2-1);
            const float uv = v+s*.17f-.035f*s*s;
            const float branch = abs(fract(uv*13.f)-.5f);
            return max(1.f-smoothstep(.004f,.026f,s),.75f*(1.f-smoothstep(.013f,.053f,branch)));
        };
        leaf.maps[0] = Texture(gpu,1024,[&](float u,float v) {
            const float s = abs(u*2-1);
            const float ribs = .025f*cos(43*pi*s+7*v)+.06f*sin(26*pi*(v+s*.17f));
            const vec3 pigment = vec3(.39f,.69f,.41f)*(.92f+ribs-.35f*s*s);
            return vec4(mix(pigment,vec3(.82f,.94f,.65f),vein(u,v)),1);
        });
        leaf.maps[14] = Texture(gpu,1024,[&](float u,float v) {
            // A thicker rim and vein network scatter less of the backlight.
            const float s = abs(u*2-1);
            const float furrow = 26*pi*(v+s*.17f-.035f*s*s);
            const float thinness = .39f-.23f*s*s+.07f*cos(furrow)+.035f*sin(63*pi*s+3*v);
            return vec4(1,1,1,thinness*(1-.96f*vein(u,v)));
        });
        const auto wall = Patch(gpu,[](float u,float v) {
            return vec3(1.57f*(u-.5f),1.84f*(1-v)-radius,-1.15f*(u-.5f)+.28f*(v-.5f));
        });
        Sample tiles(wall,spacing,vec3(1),.08f,.42f);
        const auto brick = [](float u,float v) {
            const float row = floor(v*9);
            const float t = u*5+mod(row,2.f)*.5f;
            const vec2 p = abs(fract(vec2(t,v*9.f))-.5f)-vec2(.39f,.34f);
            const float d = length(max(p,vec2(0)))+min(max(p.x,p.y),0.f);
            return vec2(smoothstep(-.048f,.067f,-d),fract(sin(17.f*floor(t)+3.f*row)*45.f));
        };
        tiles.maps[0] = Texture(gpu,1024,[&](float u,float v) {
            const auto b = brick(u,v);
            const vec3 color = mix(vec3(.43f,.1f,.045f),vec3(.91f,.41f,.16f),b.y);
            return vec4(mix(vec3(.026f,.023f,.022f),color,smoothstep(.13f,.36f,b.x)),1);
        });
        tiles.maps[16] = Texture(gpu,1024,[&](float u,float v) {
            return vec4(brick(u,v).x);
        });
        tiles.maps[4] = Texture(gpu,1024,[&](float u,float v) {
            constexpr float d = .001f;
            const vec3 n = normalize(vec3(brick(u-d,v).x-brick(u+d,v).x,
                brick(u,v-d).x-brick(u,v+d).x,.12f));
            return vec4(.5f*n+.5f,1);
        });
        tiles.p.normalScale = .73f;
        before = {brushed,leaf,tiles};
        brushed.p.anisotropyStrength = .97f;
        brushed.p.anisotropyRotation = .36f;
        leaf.p.diffuseTransmissionFactor = .85f;
        leaf.p.diffuseTransmissionColor = {.52f,1,.16f};
        tiles.p.parallaxScale = .038f;
        tiles.p.parallaxSteps = 64;
        Compare(directory,3,before,{brushed,leaf,tiles});

        // Phase 4. The glass sample is a single front surface with a
        // thickness map. A real opaque striped panel sits behind the lens.
        const auto panel = Surface(gpu,1,1,[](float u,float v) {
            return Vertex{{(u-.5f)*2.3f,1.92f*(1-v)-.96f,-1.35f},{u,v},{0,0,1}};
        });
        Sample reference(panel,-spacing*1.11f,vec3(.47f),0,.84f);
        reference.maps[0] = Texture(gpu,1024,[](float u,float v) {
            const float t = fract(9*u+.8f*v);
            const float line = smoothstep(.44f,.48f,t)*(1.f-smoothstep(.96f,1.f,t));
            return vec4(mix(vec3(.04f,.10f,.18f),vec3(.94f,.86f,.56f),line),1);
        });
        const vec3 view = eye+vec3(spacing,0,0);
        const float arc = acos(radius/length(view));
        const vec3 front = normalize(view);
        const vec3 right = normalize(cross(vec3(0,1,0),front));
        const vec3 up = cross(front,right);
        const auto lens = Surface(gpu,224,72,[&](float u,float v) {
            const vec3 dir = right*cos(2*pi*u)+up*sin(2*pi*u);
            const vec3 n = front*cos(arc*v)+dir*sin(arc*v);
            return Vertex{n*radius,{u,v},n};
        });
        Sample glass(lens,-spacing,{.7f,.94f,.95f},0,.09f);
        glass.transparent = true;
        glass.maps[18] = Texture(gpu,128,[&](float,float v) { return vec4(1,cos(v*arc),1,1); });
        const auto flutes = Patch(gpu,[](float u,float v) {
            const float r = radius*pow(max(0.f,sin(v*pi)),.65f)*(.88f+.073f*cos(2*pi*(14*u-.58f*v)));
            return Circle(u)*r+vec3(0,radius*cos(pi*v),0);
        });
        Sample wax(flutes,0,{.71f,.27f,.165f},0,.51f);
        Sample pearl(sphere,spacing,{.13f,.14f,.17f},.78f,.28f);
        pearl.maps[20] = Texture(gpu,512,[](float u,float v) {
            return vec4(1,.5f+.37f*sin(13*u+10*v+2.3f*cos(4.2f*u-6*v)),1,1);
        });
        before = {reference,glass,wax,pearl};
        glass.p.transmissionFactor = 1;
        glass.p.thickness = 2*radius;
        glass.p.attenuationColor = {.21f,.87f,.78f};
        glass.p.attenuationDistance = 1.35f;
        wax.p.subsurfaceFactor = .93f;
        wax.p.subsurfaceColor = {1,.44f,.23f};
        wax.p.subsurfaceRadius = .18f;
        pearl.p.iridescenceFactor = 1;
        pearl.p.iridescenceIor = 1.47f;
        pearl.p.iridescenceThicknessMin = 95;
        pearl.p.iridescenceThicknessMax = 440;
        Compare(directory,4,before,{reference,glass,wax,pearl});
    }
};
}

int main(int argc, char** argv) try {
    Require(argc==3,"MaterialGallery <shader directory> <PNG directory>");
    {
        Gpu gpu(argv[1]);
        Studio studio(gpu);
        studio.Gallery(argv[2]);
    }
    Require(Gpu::validationErrors==0,"Vulkan validation errors");
    return 0;
} catch(const std::exception& error) {
    std::cerr << "Gallery failed: " << error.what() << '\n';
    return 1;
}
