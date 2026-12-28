// Separate process per launch. Keep live physics, camera, material, reflection
// and GI settings identical to the Phase 11.1 level 2 comparison.
struct RtgiMemoryTest {
    struct Pending {
        FrameGraph graph;
        RayQueryStatistics rays;
        int sample{};
        float speed{};
        glm::vec3 eye{};
        uint64_t budget{};
        std::ostream* stream{};
    };
    fs::path output;
    std::ofstream motion, frames, heaps;
    std::vector<Pending> pending;
    size_t cursor{};
    FrameGraphProfiling timing;
    int liveRows{}, stillRows{};
    bool driverBudget{};
    VkExtent2D extent{};

    void Begin(RenderSystem& renderer, const fs::path& directory, VkExtent2D size) {
        extent = size;
        ConfigureRtgiComparison(RayQueryTestAccess::State(renderer).render, RtgiPath::Rtgi);
        output = directory;
        fs::create_directories(output);
        motion.open(output / "motion.csv");
        frames.open(output / "frames.csv");
        heaps.open(output / "heaps.csv");
        for (auto* csv : {&motion, &frames}) {
            csv->precision(10);
            *csv << "game_frame,frame,bike_speed,camera_x,camera_y,camera_z,frame_ms,rtgi_ms,trace_ms,"
                    "temporal_ms,spatial_ms,composite_ms,as_ms,tlas_ms,blas_ms,skin_blas_ms,skinning_ms,"
                    "reflections_ms,ray_budget,as_bytes,skin_bytes,cutout_bytes,instances,blas_count,"
                    "triangles,blas_builds,blas_updates,tlas_builds,tlas_updates,tlas_upload_bytes,rigid_revision\n";
        }
        heaps << "stage,sample,frame,heap,device_local,size_bytes,block_bytes,allocation_bytes,block_count,"
                 "allocation_count,driver_usage_bytes,driver_budget_bytes\n";
        Require(motion.good() && frames.good() && heaps.good(), "Cannot open memory telemetry");
    }

    void RecordHeaps(RenderSystem& renderer, const char* stage, int sample, uint64_t frame) {
        const auto allocator = RayQueryTestAccess::Allocator(renderer);
        const auto physical = RayQueryTestAccess::PhysicalDevice(renderer);
        if (sample == 1 && !cursor) {
            uint32_t count{};
            Check(vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr), "Count extensions");
            std::vector<VkExtensionProperties> available(count);
            Check(vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, available.data()), "Read extensions");
            for (const auto& extension : available)
                if (std::string_view(extension.extensionName) == VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)
                    driverBudget = true;
        }
        // VMA can estimate usage without VK_EXT_memory_budget. Keep allocator
        // and driver counters separate, leaving unavailable driver values blank.
        VkPhysicalDeviceMemoryBudgetPropertiesEXT driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
        VkPhysicalDeviceMemoryProperties2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
        if (driverBudget) info.pNext = &driver;
        vkGetPhysicalDeviceMemoryProperties2(physical, &info);
        VmaBudget vma[VK_MAX_MEMORY_HEAPS]{};
        vmaGetHeapBudgets(allocator, vma);
        for (uint32_t i = 0; i < info.memoryProperties.memoryHeapCount; ++i) {
            const auto& h = info.memoryProperties.memoryHeaps[i];
            const auto& s = vma[i].statistics;
            heaps << stage << ',' << sample << ',' << frame << ',' << i << ','
                  << bool(h.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) << ',' << h.size << ','
                  << s.blockBytes << ',' << s.allocationBytes << ',' << s.blockCount << ',' << s.allocationCount << ',';
            if (driverBudget) heaps << driver.heapUsage[i] << ',' << driver.heapBudget[i];
            else heaps << ',';
            heaps << '\n';
        }
    }

    // Pair each submitted graph and its counters with the completed GPU
    // timestamps for that exact flight slot, even across the stop at frame 140.
    void Sample(RenderSystem& renderer, const char* stage, int number, std::ostream* csv, float speed = 0.f) {
        const auto& state = RayQueryTestAccess::State(renderer);
        const auto& graph = RayQueryTestAccess::SubmittedGraph(renderer);
        RecordHeaps(renderer, stage, number, graph.frame);
        if (number < 12 && !cursor) return;
        CheckRtgiPath(renderer, "level2", RtgiPath::Rtgi, false, extent);
        Require(graph.warnings.empty() && graph.profileContext.width == extent.width && graph.profileContext.height == extent.height &&
            !state.capabilities.dlssActive && !state.render.eyeAdaptation.enabled, "Unexpected memory test configuration");
        if (pending.empty()) {
            const int lag = RayQueryTestAccess::FlightCount(renderer);
            Require(lag > 0, "Missing memory test timestamp slots");
            pending.resize(lag);
        }
        auto& row = pending[cursor++ % pending.size()];
        if (row.stream) {
            const RtgiTimes t(row.graph, timing, renderer, RtgiPath::Rtgi);
            const ReflectionTimings rt(row.graph);
            const auto& s = row.rays;
            *row.stream << row.sample << ',' << row.graph.frame << ',' << row.speed << ',' << row.eye.x << ','
                << row.eye.y << ',' << row.eye.z << ',' << *row.graph.gpu.milliseconds << ',' << t.rtgi << ','
                << t.trace << ',' << t.temporal << ',' << t.spatial << ',' << t.composite << ',' << rt.builds << ','
                << rt.tlas << ',' << rt.rigidBlas << ',' << rt.skinBlas << ',' << rt.skinning << ',' << rt.Total()
                << ',' << row.budget << ',' << s.bytes << ',' << s.skinnedBytes << ',' << s.cutoutBytes << ','
                << s.instanceCount << ',' << s.blasCount << ',' << s.triangleCount << ',' << s.blasBuilds << ','
                << s.blasUpdates << ',' << s.tlasBuilds << ',' << s.tlasUpdates << ',' << s.tlasUploadBytes << ','
                << s.rigidRevision << '\n';
            if (row.stream == &motion) ++liveRows;
            else ++stillRows;
        }
        row.stream = csv;
        if (!csv) return;
        row.graph.frame = graph.frame;
        row.graph.passes = graph.passes;
        row.graph.profileContext = graph.profileContext;
        row.rays = state.capabilities.rayQuery;
        row.sample = number;
        row.speed = speed;
        row.eye = glm::vec3(renderer.GetGameCameraState().camera2world[3]);
        row.budget = state.capabilities.rtgi.rayBudget;
    }

    void Live(RenderSystem& renderer, int played, const PlayerState& player) {
        Sample(renderer, "live", played, played >= 40 && played < 140 ? &motion : nullptr, player.bikeSpeed);
        // Keep the first 60 samples free from synchronous image readbacks.
        if (played == 100 || played == 108 || played == 128)
            RayQueryTestAccess::Read(renderer, output / ("motion-" + std::to_string(played) + ".png"), extent);
    }

    void Finish(RenderSystem& renderer) {
        auto& state = RayQueryTestAccess::State(renderer);
        auto tick = [&] {
            glfwPollEvents();
            renderer.BeginGameFrame();
            renderer.Update(0.f);
            Require(renderer.HasPresentedFrame(), "Missing RTGI memory test frame");
        };
        const auto pose = renderer.GetGameCameraState().camera2world;
        const auto end = 160 + int(pending.size());
        for (int i = 0; i < end; ++i) {
            tick();
            Require(renderer.GetGameCameraState().camera2world == pose, "Stationary camera moved");
            Sample(renderer, "still", i - 80, i >= 80 && i < 160 ? &frames : nullptr);
        }
        motion.flush();
        frames.flush();
        heaps.flush();
        Require(motion.good() && frames.good() && heaps.good() && liveRows == 100 && stillRows == 80,
            "Missing RTGI memory samples");
#if VMA_STATS_STRING_ENABLED
        const auto allocator = RayQueryTestAccess::Allocator(renderer);
        char* dump{};
        vmaBuildStatsString(allocator, &dump, VK_TRUE);
        Require(dump != nullptr, "Missing VMA statistics");
        std::ofstream stats(output / "vma.json");
        stats << dump << std::endl;
        vmaFreeStatsString(allocator, dump);
        Require(stats.good(), "Cannot save VMA statistics");
#endif
        auto capture = [&](const char* prefix) {
            const auto stem = std::string(prefix);
            RayQueryTestAccess::Read(renderer, output / (stem + "-lit.png"), extent);
            state.render.giLighting.debugView = GiDebugView::Indirect;
            for (int i = 0; i < 64; ++i) tick();
            RayQueryTestAccess::Read(renderer, output / (stem + "-indirect.png"), extent);
            state.render.giLighting.debugView = GiDebugView::Off;
        };
        capture("unified-rtgi");
        // The live bike can travel farther on a slower launch. An independent
        // city view beyond the starting bike avoids comparing different poses.
        const auto street = glm::inverse(glm::lookAt(glm::vec3(0,1.5f,53), glm::vec3(0,1.5f,70), glm::vec3(0,1,0)));
        Require(state.camera.BeginCinematic() && state.camera.SetCinematicTransform(street, 85.f), "Invalid street camera");
        for (int i = 0; i < 80; ++i) tick();
        Require(renderer.GetGameCameraState().camera2world == street, "Street camera changed");
        capture("fixed");
        state.camera.EndCinematic();
        std::cout << "PASS RTGI memory level2 live=" << liveRows << " still=" << stillRows
                  << " driver budget=" << driverBudget << std::endl;
    }
};
