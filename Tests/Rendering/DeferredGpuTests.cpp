#define GLM_ENABLE_EXPERIMENTAL
#include "PbrGpuHarness.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include "Runtime/Renderer/RenderUtilities/Transparency.hpp"

namespace {
struct Image { VkImage image; VkImageView view; };
struct Scene {
    glm::mat4 camera{1}, projection{1}, projCam{1}; glm::vec4 cameraPos{0,0,3,1}, lights[64]{}, lightPos{}, lightColor{};
    uint32_t lightCount{}, renderMode{}, iblEnabled{}, pad{};
    glm::mat4 lightVP[4]{glm::mat4(1),glm::mat4(1),glm::mat4(1),glm::mat4(1)};
    glm::vec4 cascadeSplits{10,20,40,0}, clip{};
    glsl::EnvironmentParameters environment;
    glm::vec4 shadowSampling{.00005f,2.5f,.12f,1}, shadowRaster{1.5f,1.85f,1,0};
    glsl::CheckpointWaveParameters checkpointWave;
};
struct Object {
    glm::mat4 transform{1}; glm::vec4 base{.8f,.9f,.7f,1}, emissive{.2f,.5f,.7f,1};
    float metallic=.5f, roughness=.8f, cutoff=.5f; uint32_t flags=0; glm::vec4 clip{};
};
static_assert(sizeof(Scene) == 1664 && sizeof(Object) == 128);
void TestParity(Gpu& gpu) {
    constexpr uint32_t size=16;
    const auto device = gpu.context.device;
    auto image = [&](VkFormat format) { auto& i=gpu.Image(size,format); return Image{i.image,i.view}; };
    auto texture = [&](Pixel color) { auto& i=gpu.Image(1,VK_FORMAT_R32G32B32A32_SFLOAT); const auto view=i.view; gpu.Upload(i.image,1,1,&color,sizeof(color)); return view; };
    const auto base=texture({.65f,.4f,.2f,1}), orm=texture({1,.45f,.7f,1}), normal=texture({.5f,.5f,1,1}),
        bumped=texture({.6f,.4f,.9f,1}), ao=texture({.7f,.7f,.7f,1}), emission=texture({.1f,.05f,.02f,1}), cutout=texture({1,1,1,.1f});
    auto& cubeImage=gpu.Image(4,VK_FORMAT_R32G32B32A32_SFLOAT,6,true); const auto cubeView=cubeImage.view;
    std::vector<Pixel> cube(4*4*6,Pixel{.4f,.6f,.9f,1}); gpu.Upload(cubeImage.image,4,6,cube.data(),cube.size()*sizeof(Pixel));
    IblBakeSettings bake; bake.prefilterSize=4; bake.irradianceSize=4; bake.brdfSize=16; bake.environmentSamples=64; bake.brdfSamples=64;
    auto ibl=create_ibl_resources(gpu.context,gpu.allocator,gpu.pool,cubeView,gpu.shaders.c_str(),bake);
    auto& shadowImage=gpu.Image(1,VK_FORMAT_D32_SFLOAT,4); const auto shadow=Image{shadowImage.image,shadowImage.view};
    const float shadowDepth[]{1,1,1,1}; gpu.Upload(shadow.image,1,4,shadowDepth,sizeof(shadowDepth),VK_IMAGE_ASPECT_DEPTH_BIT);
    auto layout = [&](uint32_t count, bool scene) {
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        for(uint32_t i=0;i<count;++i) bindings.push_back({i, scene&&i==0?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            1, VkShaderStageFlags(scene&&i==0?VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_FRAGMENT_BIT),nullptr});
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; info.bindingCount=count; info.pBindings=bindings.data();
        VkDescriptorSetLayout result{}; VK_CHECK(vkCreateDescriptorSetLayout(device,&info,nullptr,&result)); return labut2::DescriptorSetLayout(device,result);
    };
    auto sceneLayout=layout(5,true), materialLayout=layout(6,false), gbufferLayout=layout(5,false);
    auto pipelineLayout = [&](VkDescriptorSetLayout second,uint32_t bytes,VkShaderStageFlags stages) {
        const VkDescriptorSetLayout sets[]{sceneLayout.handle,second}; const VkPushConstantRange push{stages,0,bytes};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; info.setLayoutCount=2;info.pSetLayouts=sets;info.pushConstantRangeCount=1;info.pPushConstantRanges=&push;
        VkPipelineLayout result{};VK_CHECK(vkCreatePipelineLayout(device,&info,nullptr,&result));return labut2::PipelineLayout(device,result);
    };
    auto geometryLayout=pipelineLayout(materialLayout.handle,128,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
    auto lightingLayout=pipelineLayout(gbufferLayout.handle,80,VK_SHADER_STAGE_FRAGMENT_BIT);
    VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,20}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};poolInfo.maxSets=3;poolInfo.poolSizeCount=2;poolInfo.pPoolSizes=sizes;
    VkDescriptorPool rawPool{};VK_CHECK(vkCreateDescriptorPool(device,&poolInfo,nullptr,&rawPool));labut2::DescriptorPool pool(device,rawPool);
    auto allocate=[&](VkDescriptorSetLayout layout){VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};info.descriptorPool=rawPool;info.descriptorSetCount=1;info.pSetLayouts=&layout;VkDescriptorSet set{};VK_CHECK(vkAllocateDescriptorSets(device,&info,&set));return set;};
    const auto sceneSet=allocate(sceneLayout.handle),materialSet=allocate(materialLayout.handle),gbufferSet=allocate(gbufferLayout.handle);
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};samplerInfo.magFilter=samplerInfo.minFilter=VK_FILTER_NEAREST;samplerInfo.addressModeU=samplerInfo.addressModeV=samplerInfo.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler{};VK_CHECK(vkCreateSampler(device,&samplerInfo,nullptr,&sampler));labut2::Sampler samplerOwner(device,sampler);
    samplerInfo.compareEnable=VK_TRUE;samplerInfo.compareOp=VK_COMPARE_OP_LESS;
    VkSampler comparison{};VK_CHECK(vkCreateSampler(device,&samplerInfo,nullptr,&comparison));labut2::Sampler comparisonOwner(device,comparison);
    auto bind=[&](VkDescriptorSet set,uint32_t binding,VkImageView view,VkSampler sampler){VkDescriptorImageInfo image{sampler,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=set;write.dstBinding=binding;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;write.pImageInfo=&image;vkUpdateDescriptorSets(device,1,&write,0,nullptr);};
    const auto ubo=gpu.Buffer(sizeof(Scene),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT).buffer;
    VkDescriptorBufferInfo bufferInfo{ubo,0,sizeof(Scene)};VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=sceneSet;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;write.pBufferInfo=&bufferInfo;vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    bind(sceneSet,1,shadow.view,comparison);bind(sceneSet,2,ibl.prefilteredEnvMap.view,ibl.sampler.handle);bind(sceneSet,3,ibl.irradianceMap.view,ibl.sampler.handle);bind(sceneSet,4,ibl.brdfLut.view,ibl.sampler.handle);
    bind(materialSet,0,base,sampler);bind(materialSet,1,orm,sampler);bind(materialSet,2,orm,sampler);bind(materialSet,3,emission,sampler);bind(materialSet,4,normal,sampler);bind(materialSet,5,ao,sampler);
    const float vertices[]{-1,-1,.5f,0,0,0,0,1, -1,3,.5f,0,2,0,0,1, 3,-1,.5f,2,0,0,0,1};
    const auto vbo=gpu.Buffer(sizeof(vertices),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,vertices).buffer;
    auto forwardPipeline=gpu.Pipeline(geometryLayout.handle,true,false,false,false,false,false,true);
    auto geometryPipeline=gpu.Pipeline(geometryLayout.handle,true,false,false,false,true);
    auto lightingPipeline=gpu.Pipeline(lightingLayout.handle,false,false,false,false,false,true);
    std::array<Image,3> forward;std::array<Image,4> gbuffer;std::array<Image,2> lit;
    for(auto& target:forward)target=image(VK_FORMAT_R16G16B16A16_SFLOAT);
    for(auto& target:gbuffer)target=image(VK_FORMAT_R16G16B16A16_SFLOAT);
    for(auto& target:lit)target=image(VK_FORMAT_R16G16B16A16_SFLOAT);
    const auto forwardDepth=image(VK_FORMAT_D32_SFLOAT),deferredDepth=image(VK_FORMAT_D32_SFLOAT);
    for(uint32_t i=0;i<4;++i)bind(gbufferSet,i,gbuffer[i].view,sampler);bind(gbufferSet,4,deferredDepth.view,sampler);
    const VkViewport viewport{0,0,float(size),float(size),0,1};const VkRect2D scissor{{0,0},{size,size}};
    auto begin=[&](auto& colors,const Image* depth,VkClearColorValue clear){
        std::vector<VkRenderingAttachmentInfo> attachments;
        for(size_t i=0;i<colors.size();++i){gpu.Barrier(colors[i].image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};a.imageView=colors[i].view;a.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;a.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;a.clearValue.color=i==0?clear:VkClearColorValue{};attachments.push_back(a);}
        VkRenderingAttachmentInfo d{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        if(depth){gpu.Barrier(depth->image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);d.imageView=depth->view;d.imageLayout=VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;d.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;d.storeOp=VK_ATTACHMENT_STORE_OP_STORE;d.clearValue.depthStencil={1,0};}
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};info.renderArea.extent={size,size};info.layerCount=1;info.colorAttachmentCount=uint32_t(attachments.size());info.pColorAttachments=attachments.data();info.pDepthAttachment=depth?&d:nullptr;
        vkCmdBeginRendering(gpu.command,&info);vkCmdSetViewport(gpu.command,0,1,&viewport);vkCmdSetScissor(gpu.command,0,1,&scissor);
    };
    auto drawGeometry=[&](VkPipeline pipeline,const Object& object,bool draw){
        vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);const VkDescriptorSet sets[]{sceneSet,materialSet};vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,geometryLayout.handle,0,2,sets,0,nullptr);
        const VkDeviceSize zero=0;vkCmdBindVertexBuffers(gpu.command,0,1,&vbo,&zero);vkCmdPushConstants(gpu.command,geometryLayout.handle,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(object),&object);
        if(draw)vkCmdDraw(gpu.command,3,1,0,0);vkCmdEndRendering(gpu.command);
    };
    auto readDepth=[&](const Image& image,VkImageLayout layout){
        auto& staging=gpu.Buffer(size*size*sizeof(float),VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        gpu.Begin();gpu.Barrier(image.image,layout,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);
        VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,0,0,1};copy.imageExtent={size,size,1};
        vkCmdCopyImageToBuffer(gpu.command,image.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,staging.buffer,1,&copy);
        gpu.Barrier(image.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,layout,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);gpu.Submit();
        void* mapped{};VK_CHECK(vmaMapMemory(gpu.allocator.allocator,staging.allocation,&mapped));
        vmaInvalidateAllocation(gpu.allocator.allocator,staging.allocation,0,VK_WHOLE_SIZE);
        std::vector<float> result(size*size);std::memcpy(result.data(),mapped,result.size()*sizeof(float));
        vmaUnmapMemory(gpu.allocator.allocator,staging.allocation);return result;
    };
    float maximumError=0;
    for(int test=0;test<14;++test){
        Scene scene;Object object;scene.cameraPos={.1f,-.15f,3,1};scene.camera=glm::lookAt(glm::vec3(scene.cameraPos),glm::vec3(.2f,.1f,0),glm::vec3(0,1,0));
        scene.projection=glm::perspectiveRH_ZO(glm::radians(60.f),1.f,.1f,50.f);scene.projection[1][1]*=-1;scene.projCam=scene.projection*scene.camera;
        scene.iblEnabled=test==1?0:1;scene.lightCount=3;
        scene.lights[0]={0,0,1,0};scene.lights[1]={1,.7f,.4f,.8f};scene.lights[3]={0,0,1,1};
        scene.lights[4]={1,1,2,1};scene.lights[5]={.2f,.5f,1,.7f};scene.lights[6]={0,0,-1,10};scene.lights[7]={0,0,.8f,0};
        scene.lights[8]={0,0,3,2};scene.lights[9]={.4f,1,.4f,.5f};scene.lights[10]={0,0,-1,10};scene.lights[11]={.95f,.5f,.7f,2};
        if(test==2)object.metallic=0;
        if(test==3)object.metallic=1;
        if(test==4)object.roughness=.05f;
        if(test==5)object.roughness=1;
        if(test==6)object.emissive={10,8,6,1};
        if(test==7)object.base.a=.75f;
        if(test==9)object.emissive.w=.5f;
        if(test==10)object.clip={-1,0,0,0};
        if(test==11){scene.environment.scalesRotation={.4f,.2f,.7f,1.1f};scene.environment.tintSaturation={.7f,1,.6f,.3f};}
        if(test==12){const float dark[]{0,0,0,0};gpu.Upload(shadow.image,1,4,dark,sizeof(dark),VK_IMAGE_ASPECT_DEPTH_BIT);}
        bind(materialSet,0,test==8?cutout:base,sampler);bind(materialSet,4,test==5?bumped:normal,sampler);
        auto buffer=std::find_if(gpu.buffers.begin(),gpu.buffers.end(),[&](const auto& value){return value.buffer==ubo;});void* mapped{};VK_CHECK(vmaMapMemory(gpu.allocator.allocator,buffer->allocation,&mapped));std::memcpy(mapped,&scene,sizeof(scene));vmaFlushAllocation(gpu.allocator.allocator,buffer->allocation,0,sizeof(scene));vmaUnmapMemory(gpu.allocator.allocator,buffer->allocation);
        const VkClearColorValue clear=test==13?VkClearColorValue{.12f,.22f,.32f,0}:VkClearColorValue{};
        gpu.Begin();begin(forward,&forwardDepth,clear);drawGeometry(forwardPipeline.handle,object,test!=13);
        begin(gbuffer,&deferredDepth,{});drawGeometry(geometryPipeline.handle,object,test!=13);
        for(const auto& target:gbuffer)gpu.Barrier(target.image,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        gpu.Barrier(deferredDepth.image,VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);
        begin(lit,nullptr,{});vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,lightingPipeline.handle);const VkDescriptorSet sets[]{sceneSet,gbufferSet};vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,lightingLayout.handle,0,2,sets,0,nullptr);
        struct Parameters{glm::mat4 inverse;VkClearColorValue clear;};const Parameters parameters{glm::inverse(scene.projCam),clear};vkCmdPushConstants(gpu.command,lightingLayout.handle,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(parameters),&parameters);vkCmdDraw(gpu.command,3,1,0,0);vkCmdEndRendering(gpu.command);gpu.Submit();
        const auto a=gpu.Read(forward[0].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),b=gpu.Read(lit[0].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const auto an=gpu.Read(forward[2].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),bn=gpu.Read(gbuffer[1].image,size);
        const auto ab=gpu.Read(forward[1].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),bb=gpu.Read(lit[1].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const auto ad=readDepth(forwardDepth,VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL),bd=readDepth(deferredDepth,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        for(size_t i=0;i<ad.size();++i)Require(std::isfinite(bd[i])&&std::abs(ad[i]-bd[i])<1e-7f,"Forward / G-buffer depth mismatch");
        for(size_t i=0;i<a.size();++i)for(int c=0;c<4;++c){
            const float error=std::abs(a[i][c]-b[i][c]);maximumError=std::max(maximumError,error);
            if(!std::isfinite(b[i][c])||error>.02f*std::max(1.f,std::abs(a[i][c]))){std::cerr<<"Case "<<test<<", pixel "<<i<<", channel "<<c<<": "<<a[i][c]<<" vs "<<b[i][c]<<'\n';throw std::runtime_error("Forward / Deferred HDR mismatch");}
            if (!(std::abs(an[i][c]-bn[i][c])<.002f)) {
                std::cerr<<"Normal case "<<test<<", pixel "<<i<<", channel "<<c<<": "<<an[i][c]<<" vs "<<bn[i][c]<<'\n';
                throw std::runtime_error("Forward / G-buffer normals or roughness mismatch");
            }
            if(c<3)Require(std::abs(ab[i][c]-bb[i][c])<.03f,"Forward / Deferred Bloom mismatch");
        }
        if(test==0)Require(std::count_if(b.begin(),b.end(),[](const auto& pixel){return pixel[3]>.5f;})>size,
            "Parity fixture did not render visible geometry");
        if(test==6)Require(std::any_of(b.begin(),b.end(),[](const auto& pixel){return pixel[0]>1 && pixel[3]>.5f;}),
            "Deferred lighting lost HDR emission");
        if(test==8)for(const auto& pixel:b)Require(pixel[3]==0,"G-buffer alpha cutout did not discard");
        std::cout<<"PASS Forward / Deferred pixel parity case "<<test<<'\n';
    }
    std::cout<<"PASS G-buffer material/normal packing and depth, PBR/IBL/CSM/spot lighting, cutout/dither/clip, HDR/Bloom and background; max absolute HDR error="<<maximumError<<'\n';
    Scene transparentScene;
    auto buffer=std::find_if(gpu.buffers.begin(),gpu.buffers.end(),[&](const auto& value){return value.buffer==ubo;});
    void* mapped{};VK_CHECK(vmaMapMemory(gpu.allocator.allocator,buffer->allocation,&mapped));std::memcpy(mapped,&transparentScene,sizeof(transparentScene));
    vmaFlushAllocation(gpu.allocator.allocator,buffer->allocation,0,sizeof(transparentScene));vmaUnmapMemory(gpu.allocator.allocator,buffer->allocation);
    bind(materialSet,0,base,sampler);bind(materialSet,4,normal,sampler);
    const TransparencyAttachments alphaContract;
    auto alphaPipe=gpu.Pipeline(geometryLayout.handle,true,false,false,false,false,false,true,"transparent.frag.spv",&alphaContract);
    const std::array<Image,3> alphaTargets{image(VK_FORMAT_R16G16B16A16_SFLOAT),image(VK_FORMAT_R16G16B16A16_SFLOAT),image(VK_FORMAT_R8_UNORM)};
    auto targets=alphaTargets;
    auto drawAlpha=[&](const Object& object){
        vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,alphaPipe.handle);
        const VkDescriptorSet sets[]{sceneSet,materialSet};vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,geometryLayout.handle,0,2,sets,0,nullptr);
        const VkDeviceSize zero=0;vkCmdBindVertexBuffers(gpu.command,0,1,&vbo,&zero);
        vkCmdPushConstants(gpu.command,geometryLayout.handle,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(object),&object);
        vkCmdDraw(gpu.command,3,1,0,0);
    };
    const size_t center=8*size+8;
    for(int occlusion=0;occlusion<3;++occlusion){
        gpu.Begin();begin(targets,&forwardDepth,{1,1,1,1});
        VkClearAttachment depthClear{};depthClear.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;depthClear.clearValue.depthStencil={occlusion==0?.75f:occlusion==1?.55f:.25f,0};
        VkClearRect rect{{{0,0},{size,size}},0,1};vkCmdClearAttachments(gpu.command,1,&depthClear,1,&rect);
        Object far,near;far.cutoff=near.cutoff=0;far.transform[3][2]=.1f;far.base.a=.25f;near.base.a=.5f;
        far.emissive={4,0,0,1};near.emissive={0,0,20,1};
        drawAlpha(far);drawAlpha(near);vkCmdEndRendering(gpu.command);gpu.Submit();
        const auto pixels=gpu.Read(targets[0].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const Pixel expected=occlusion==0?Pixel{.625f,.375f,1.375f,1}:occlusion==1?Pixel{.5f,.5f,1.5f,1}:Pixel{1,1,1,1};
        for(int c=0;c<4;++c)Require(std::abs(pixels[center][c]-expected[c])<.004f,"Premultiplied HDR transparency or opaque occlusion is incorrect");
        const auto depths=readDepth(forwardDepth,VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        Require(std::abs(depths[center]-depthClear.clearValue.depthStencil.depth)<1e-7f,"Transparent draws changed opaque depth");
        auto& readback=gpu.Buffer(size*size,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        gpu.Begin();gpu.Barrier(targets[2].image,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={size,size,1};
        vkCmdCopyImageToBuffer(gpu.command,targets[2].image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.buffer,1,&copy);gpu.Submit();
        VK_CHECK(vmaMapMemory(gpu.allocator.allocator,readback.allocation,&mapped));vmaInvalidateAllocation(gpu.allocator.allocator,readback.allocation,0,VK_WHOLE_SIZE);
        Require(static_cast<uint8_t*>(mapped)[center]==(occlusion<2?255:0),"Transparent reactivity does not match visible depth coverage");
        vmaUnmapMemory(gpu.allocator.allocator,readback.allocation);
    }
    std::vector<EngineMaterial> materials(2);materials[0].alphaBlend=true;
    std::vector<EngineMesh> meshes(1);meshes[0].localAabbMin={-1,-1,1};meshes[0].localAabbMax={1,1,3};
    RenderBatch near{},far{},opaque{};near.meshIndex=far.meshIndex=opaque.meshIndex=0;near.materialIndex=far.materialIndex=0;opaque.materialIndex=1;
    near.transform=glm::translate(glm::mat4(1),glm::vec3(0,0,-3));far.transform=glm::translate(glm::mat4(1),glm::vec3(0,0,-7));opaque.transform=glm::mat4(1);
    const std::vector<RenderBatch> rigid{near,opaque},skinned{far};
    const auto sorted=engine::SortTransparency(rigid,skinned,materials,meshes,glm::mat4(1));
    Require(sorted.size()==2&&sorted[0].skinned&&sorted[0].batch==&skinned[0]&&sorted[1].batch==&rigid[0],"Rigid and skinned transparency were not sorted together");
    std::cout<<"PASS HDR premultiplied transparency, low alpha, opaque occlusion, unchanged depth, reactive coverage and mixed rigid/skinned sorting\n";
}
void TestHdrEffects(Gpu& gpu) {
    const auto device=gpu.context.device;
    constexpr uint32_t size=4;
    auto texture=[&](Pixel color){auto& i=gpu.Image(1,VK_FORMAT_R32G32B32A32_SFLOAT);Image image{i.image,i.view};gpu.Upload(i.image,1,1,&color,sizeof(color));return image;};
    const auto scene=texture({4,2,1,.5f}),reflection=texture({10,6,2,.25f}),ao=texture({.5f,0,0,0}),bright=texture({0,0,0,1}),reactive=texture({0,0,0,0});
    auto& target=gpu.Image(size,VK_FORMAT_R16G16B16A16_SFLOAT);const Image output{target.image,target.view};
    VkDescriptorSetLayoutBinding bindings[5]{};
    for(uint32_t i=0;i<5;++i)bindings[i]={i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};setInfo.bindingCount=5;setInfo.pBindings=bindings;
    VkDescriptorSetLayout rawSetLayout{};VK_CHECK(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&rawSetLayout));labut2::DescriptorSetLayout setLayout(device,rawSetLayout);
    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(float)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layoutInfo.setLayoutCount=1;layoutInfo.pSetLayouts=&rawSetLayout;layoutInfo.pushConstantRangeCount=1;layoutInfo.pPushConstantRanges=&push;
    VkPipelineLayout rawLayout{};VK_CHECK(vkCreatePipelineLayout(device,&layoutInfo,nullptr,&rawLayout));labut2::PipelineLayout layout(device,rawLayout);
    VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,5};VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};poolInfo.maxSets=1;poolInfo.poolSizeCount=1;poolInfo.pPoolSizes=&poolSize;
    VkDescriptorPool rawPool{};VK_CHECK(vkCreateDescriptorPool(device,&poolInfo,nullptr,&rawPool));labut2::DescriptorPool pool(device,rawPool);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=rawPool;allocate.descriptorSetCount=1;allocate.pSetLayouts=&rawSetLayout;
    VkDescriptorSet set{};VK_CHECK(vkAllocateDescriptorSets(device,&allocate,&set));
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};samplerInfo.minFilter=samplerInfo.magFilter=VK_FILTER_NEAREST;
    samplerInfo.addressModeU=samplerInfo.addressModeV=samplerInfo.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler rawSampler{};VK_CHECK(vkCreateSampler(device,&samplerInfo,nullptr,&rawSampler));labut2::Sampler sampler(device,rawSampler);
    const Image images[]{scene,reflection,ao,bright,reactive};
    for(uint32_t i=0;i<5;++i){VkDescriptorImageInfo image{rawSampler,images[i].view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=set;write.dstBinding=i;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;write.pImageInfo=&image;vkUpdateDescriptorSets(device,1,&write,0,nullptr);}
    auto effects=gpu.Pipeline(rawLayout,false,false,false,false,false,false,false,"scene_effects.frag.spv");
    auto seed=gpu.Pipeline(rawLayout,false,false,false,false,false,false,false,"temporal_reactive.frag.spv");
    auto bloom=gpu.Pipeline(rawLayout,false,false,false,false,false,false,false,"bloom_extract.frag.spv",nullptr,VK_FORMAT_UNDEFINED,7);
    auto draw=[&](VkPipeline pipeline,float parameter,Pixel clear=Pixel{0,0,0,0}){
        gpu.Begin();gpu.Barrier(output.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};attachment.imageView=output.view;attachment.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;attachment.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;attachment.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        std::copy(clear.begin(),clear.end(),attachment.clearValue.color.float32);
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};info.renderArea.extent={size,size};info.layerCount=info.colorAttachmentCount=1;info.pColorAttachments=&attachment;
        vkCmdBeginRendering(gpu.command,&info);const VkViewport viewport{0,0,float(size),float(size),0,1};const VkRect2D scissor{{0,0},{size,size}};
        vkCmdSetViewport(gpu.command,0,1,&viewport);vkCmdSetScissor(gpu.command,0,1,&scissor);vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
        vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,rawLayout,0,1,&set,0,nullptr);vkCmdPushConstants(gpu.command,rawLayout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(float),&parameter);
        vkCmdDraw(gpu.command,3,1,0,0);vkCmdEndRendering(gpu.command);gpu.Submit();
        return gpu.Read(output.image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)[0];
    };
    auto check=[&](Pixel actual,Pixel expected,const char* what){for(int c=0;c<4;++c)Require(std::abs(actual[c]-expected[c])<.004f,what);};
    check(draw(effects.handle,1),{2.75f,1.5f,.625f,.5f},"HDR SSAO/SSR composition lost coverage or tone-mapped radiance");
    Pixel portalBright{0,0,0,2};gpu.Upload(bright.image,1,1,&portalBright,sizeof(portalBright));
    check(draw(effects.handle,1),{4,2,1,.5f},"Main-camera SSR/SSAO contaminated Portal radiance");
    Require(draw(seed.handle,0)[0]==1,"Portal coverage did not seed the reactive mask");
    portalBright[3]=1;gpu.Upload(bright.image,1,1,&portalBright,sizeof(portalBright));
    Require(draw(seed.handle,0)[0]==0&&draw(seed.handle,1)[0]==1,"Reactive seed did not distinguish normal coverage and forced invalidation");
    Pixel hdr{8,4,2,1};gpu.Upload(scene.image,1,1,&hdr,sizeof(hdr));
    check(draw(bloom.handle,0,{.2f,.4f,.6f,2}),{7,3,1,2},"Bloom extraction lost HDR or overwrote Portal coverage alpha");
    Pixel mask{1,0,0,0};gpu.Upload(reactive.image,1,1,&mask,sizeof(mask));
    check(draw(bloom.handle,0,{.2f,.4f,.6f,2}),{.2f,.4f,.6f,2},"Reactive Portal/transparent Bloom was overwritten");
    std::cout<<"PASS HDR SSR/SSAO composition, Portal exclusion, reactive seed, resolved-HDR Bloom and preserved coverage\n";
}
}
int main(int argc,char** argv)try{
    Require(argc==3,"Usage: DeferredGpuTests shaders project-skybox");
    {Gpu gpu(argv[1]);TestParity(gpu);TestHdrEffects(gpu);}
    Require(Gpu::validationErrors==0,"Deferred rendering has Vulkan validation errors");
    return 0;
}catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}
