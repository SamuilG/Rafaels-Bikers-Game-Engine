newoption {
    trigger = "dlss-sdk",
    value = "PATH",
    description = "Use an extracted NVIDIA DLSS SDK at this path for Windows Vulkan."
}

newoption {
    trigger = "no-dlss",
    description = "Build without DLSS even when a local SDK is available."
}

local function dlssFiles(sdk)
    local library = path.join(sdk, "lib/Windows_x86_64/x64")
    local runtime = path.join(sdk, "lib/Windows_x86_64/rel/nvngx_dlss.dll")
    if os.isfile(path.join(sdk, "include/nvsdk_ngx_helpers_vk.h")) and
       os.isfile(path.join(library, "nvsdk_ngx_d.lib")) and
       os.isfile(path.join(library, "nvsdk_ngx_d_dbg.lib")) and os.isfile(runtime) then
        return library, runtime
    end
end

local dlssSdk, dlssLibrary, dlssRuntime
local explicitDlssSdk = _OPTIONS["dlss-sdk"]
if explicitDlssSdk and _OPTIONS["no-dlss"] then
    error("--dlss-sdk and --no-dlss cannot be combined.")
elseif explicitDlssSdk then
    dlssSdk = path.getabsolute(explicitDlssSdk)
    dlssLibrary, dlssRuntime = dlssFiles(dlssSdk)
    if not dlssLibrary then error("Invalid --dlss-sdk directory: " .. dlssSdk) end
elseif os.target() == "windows" and not _OPTIONS["no-dlss"] then
    local candidates = os.matchdirs("Intermediate/ThirdParty/DLSS-*")
    table.sort(candidates)
    table.insert(candidates, 1, "Intermediate/ThirdParty/DLSS")
    for _, candidate in ipairs(candidates) do
        local sdk = path.getabsolute(candidate)
        dlssLibrary, dlssRuntime = dlssFiles(sdk)
        if dlssLibrary then
            dlssSdk = sdk
            break
        end
    end
end
if os.target() == "windows" then
    if dlssSdk then
        print("Vulkan DLSS enabled using " .. dlssSdk)
    else
        print("Vulkan DLSS disabled (" .. (_OPTIONS["no-dlss"] and "--no-dlss" or "local SDK not found") .. ")")
    end
end

newoption {
    trigger = "player",
    description = "Build the standalone Windows game player without editor tools."
}

newoption {
    trigger = "bikers-demo",
    description = "Build the standalone player with the legacy BikersDemo target name."
}

-- Keep the player ABI, static CRT and generated projects separate from the editor.
local player = _OPTIONS["player"] or _OPTIONS["bikers-demo"]
local playerName = _OPTIONS["player"] and "SteerPlayer" or "BikersDemo"
local intermediate = _OPTIONS["player"] and "Intermediate/Player" or
                     (player and "Intermediate/BikersDemo" or "Intermediate")
local projects = intermediate .. "/Projects"
local libraries = intermediate .. "/Bin/%{cfg.buildcfg}-%{cfg.platform}/%{prj.name}"

workspace (player and playerName or "EngineWorkspace")
    -- Keep the solution file (.sln / Makefile) in the root directory
    location "." 
    language "C++"
    cppdialect "C++23"
    platforms { "x64" }
    configurations { "Debug", "Release" }

    flags { "NoPCH", "MultiProcessorCompile" }

    -- [Garbage] Route all intermediate build files (.obj, .pdb) to the Intermediate folder
    objdir (intermediate .. "/Obj/%{prj.name}/%{cfg.buildcfg}-%{cfg.platform}")

    startproject (player and playerName or "Demo")
    if player then
        staticruntime "On"
        defines { "STEER_PLAYER_ONLY", "IMGUI_DISABLE_DEMO_WINDOWS", "IMGUI_DISABLE_DEBUG_TOOLS" }
    end

    -- ==========================================
    -- Global Compiler and System Settings
    -- ==========================================
    filter "toolset:gcc or toolset:clang"
        linkoptions { "-pthread" }
        buildoptions { "-march=native", "-Wall", "-pthread" }

    filter "toolset:gcc"
        links { "stdc++exp" }

    filter "toolset:msc-*"
        cppdialect "C++latest"
        defines { "_CRT_SECURE_NO_WARNINGS=1", "_SCL_SECURE_NO_WARNINGS=1" }
        buildoptions { "/utf-8" } 
    
    filter "system:linux"
        links { "dl", "pthread", "m" }

    filter "configurations:Debug"
        symbols "On"
        defines { "_DEBUG=1", "DEBUG=1" }

    filter "configurations:Release"
        optimize "On"
        defines { "NDEBUG=1" }

    filter "*"

    -- ==========================================
    -- Project 1: GLFW Static Library
    -- ==========================================
    project "GLFW"
        -- [Garbage] Hide the GLFW project file in the Intermediate folder
        location (projects)
        kind "StaticLib"
        language "C"
        
        -- Route the generated static library to the Intermediate folder
        targetdir (libraries)

        includedirs { "ThirdParty/glfw/include" }
        
        files {
            "ThirdParty/glfw/src/context.c",
            "ThirdParty/glfw/src/init.c",
            "ThirdParty/glfw/src/input.c",
            "ThirdParty/glfw/src/monitor.c",
            "ThirdParty/glfw/src/vulkan.c",
            "ThirdParty/glfw/src/window.c",
            "ThirdParty/glfw/src/osmesa_context.c",
            "ThirdParty/glfw/src/egl_context.c",
            "ThirdParty/glfw/src/platform.c",
            "ThirdParty/glfw/src/null_*.c"
        }

        filter "system:windows"
            defines { "_GLFW_WIN32" }
            files {
                "ThirdParty/glfw/src/win32_init.c",   "ThirdParty/glfw/src/win32_joystick.c",
                "ThirdParty/glfw/src/win32_monitor.c","ThirdParty/glfw/src/win32_time.c",
                "ThirdParty/glfw/src/win32_thread.c", "ThirdParty/glfw/src/win32_window.c",
                "ThirdParty/glfw/src/wgl_context.c",  "ThirdParty/glfw/src/win32_module.c"
            }
            
        filter "system:linux"
            defines { "_GLFW_X11" }
            files {
                "ThirdParty/glfw/src/x11_init.c",     "ThirdParty/glfw/src/x11_monitor.c",
                "ThirdParty/glfw/src/x11_window.c",   "ThirdParty/glfw/src/xkb_unicode.c",
                "ThirdParty/glfw/src/posix_time.c",   "ThirdParty/glfw/src/posix_thread.c",
                "ThirdParty/glfw/src/posix_module.c", "ThirdParty/glfw/src/posix_poll.c",
                "ThirdParty/glfw/src/glx_context.c",  "ThirdParty/glfw/src/linux_joystick.c"
            }
        filter "*"

    -- ==========================================
    -- Project 2: JoltPhysics Static Library
    -- ==========================================
    project "JoltPhysics"
        location (projects)
        kind "StaticLib"
        language "C++"
        
        targetdir (libraries)

        defines {
            "JPH_CROSS_PLATFORM_DETERMINISTIC"
        }

        includedirs { "ThirdParty/JoltPhysics" }

        files {
            "ThirdParty/JoltPhysics/Jolt/**.cpp",
            "ThirdParty/JoltPhysics/Jolt/**.h",
            "ThirdParty/JoltPhysics/Jolt/**.inl",
            "ThirdParty/JoltPhysics/Jolt/**.natvis"
        }
  -- ==========================================
    -- Project 3: Dear ImGui Static Library
    -- ==========================================
    project "ImGui"
    location (projects)
    kind "StaticLib"
    language "C++"
    cppdialect "C++latest"

    targetdir (libraries)

    defines {
        "IMGUI_IMPL_VULKAN_USE_VOLK"
    }

    includedirs {
        "ThirdParty/imgui",
        "ThirdParty/imgui/backends",
        "ThirdParty/glfw/include",
        "ThirdParty/volk/include",
        "ThirdParty/vulkan/include"
    }

    files {
        "ThirdParty/imgui/imgui.cpp",
        "ThirdParty/imgui/imgui_draw.cpp",
        "ThirdParty/imgui/imgui_tables.cpp",
        "ThirdParty/imgui/imgui_widgets.cpp",
		"ThirdParty/imgui/imgui_demo.cpp",
        "ThirdParty/imgui/imgui.h",
        "ThirdParty/imgui/imconfig.h",
        "ThirdParty/imgui/imgui_internal.h",
        "ThirdParty/imgui/imstb_rectpack.h",
        "ThirdParty/imgui/imstb_textedit.h",
        "ThirdParty/imgui/imstb_truetype.h",

        "ThirdParty/imgui/backends/imgui_impl_glfw.cpp",
        "ThirdParty/imgui/backends/imgui_impl_glfw.h",
        "ThirdParty/imgui/backends/imgui_impl_vulkan.cpp",
        "ThirdParty/imgui/backends/imgui_impl_vulkan.h"
    }

    filter "system:windows"
        systemversion "latest"

    filter "configurations:Debug"
        symbols "On"

    filter "configurations:Release"
        optimize "On"

    filter "*"
    -- ==========================================
    -- Shared compile contract for the engine and both application hosts.
    -- Renderer implementation is currently header-heavy, so these targets must
    -- use the same definitions rather than selecting behavior with GAME_ONLY.
    -- ==========================================
    local function engineCompileSettings()
        defines {
            "GLM_ENABLE_EXPERIMENTAL",
            "GLM_FORCE_RADIANS",
            "NOMINMAX",
            "flecs_STATIC",
            "JPH_CROSS_PLATFORM_DETERMINISTIC",
            "ZSTD_DISABLE_ASM=1"
        }

        includedirs {
            ".",
            "Source",                      
            "Source/Runtime/Rhi",          
            "ThirdParty/glfw/include",
            "ThirdParty/glm/include",
            "ThirdParty/vulkan/include",
            "ThirdParty/stb/include",
            "ThirdParty/volk/include",
            "ThirdParty/rapidobj/include",
            "ThirdParty/VulkanMemoryAllocator/include",
            "ThirdParty/zstd/include",
            "ThirdParty/tgen/include",
            "ThirdParty/reflect/include",
            "ThirdParty/flecs-4.1.4/include",
            "ThirdParty/JoltPhysics",
            "ThirdParty/imgui",
			"ThirdParty/imgui/backends",
            "ThirdParty/imgui/ImGuizmo",
        }

        filter "system:windows"
            defines { "VK_USE_PLATFORM_WIN32_KHR" }

        filter "system:linux"
            defines { "VK_USE_PLATFORM_XLIB_KHR" }
        filter "*"
    end

    local bikersFiles = {
        "Source/Runtime/Scene/level1.cpp", "Source/Runtime/Scene/level1.hpp",
        "Source/Runtime/Scene/TestScene.cpp", "Source/Runtime/Scene/TestScene.hpp",
        "Source/Runtime/Physics/bikeController.cpp", "Source/Runtime/Physics/bikeController.hpp",
        "Source/Runtime/UI/GameUi.cpp", "Source/Runtime/UI/GameUi.hpp",
    }

    local demoFiles = {
        "Source/Runtime/LoadEngineSplash/**",
    }

    -- ==========================================
    -- Project 4: Shared Engine Static Library
    -- Existing editor facilities still belong to this shared library; moving
    -- their implementation behind an editor module is a separate boundary.
    -- ==========================================
    project "Engine"
        location (projects)
        kind "StaticLib"
        targetdir (libraries)
        engineCompileSettings()
        if dlssSdk then
            filter "system:windows"
                includedirs { path.join(dlssSdk, "include") }
                defines { "STEER_ENABLE_DLSS" }
                libdirs { dlssLibrary }
            filter { "system:windows", "configurations:Release" }
                links { "nvsdk_ngx_d" }
            filter { "system:windows", "configurations:Debug" }
                links { "nvsdk_ngx_d_dbg" }
            filter "*"
        end

        files {
            "Source/Runtime/**.hpp", "Source/Runtime/**.cpp",
            "Source/Runtime/**.h", "Source/Runtime/**.c",
            
            "ThirdParty/volk/src/volk.c",
            "ThirdParty/VulkanMemoryAllocator/src/*.cpp",
            "ThirdParty/tgen/src/*.cpp",
            "ThirdParty/meshoptimizer/src/simplifier.cpp",
            "ThirdParty/zstd/src/common/*.c",
            "ThirdParty/zstd/src/decompress/*.c",
            "ThirdParty/flecs-4.1.4/distr/flecs.c",
            "ThirdParty/flecs-4.1.4/distr/flecs.h",
			"ThirdParty/imgui/ImGuizmo/ImGuizmo.cpp",
			"ThirdParty/imgui/ImGuizmo/ImGuizmo.h",
        }
        removefiles(bikersFiles)
        removefiles(demoFiles)
        if player then
            removefiles {
                "ThirdParty/imgui/ImGuizmo/ImGuizmo.cpp",
                "Source/Runtime/UI/FrameGraphPanel.cpp",
                "Source/Runtime/UI/PlayerCameraGizmo.cpp",
                "Source/Runtime/UI/MousePicker.cpp",
                "Source/Runtime/UI/VisualUIEditor/UIEditorWindow.cpp",
                "Source/Runtime/UI/VisualUIEditor/RuntimeUIDebugPanel.cpp",
            }
        end

        filter "files:ThirdParty/flecs-4.1.4/distr/flecs.c"
            flags { "NoPCH" }
            compileas "C"
        filter "*"

    -- Native project content shares the host's Engine/ImGui/Flecs instances.
    project "BikersProject"
        location (projects)
        kind "StaticLib"
        targetdir (libraries)
        engineCompileSettings()
        files { "Source/Projects/Bikers/**.cpp", "Source/Projects/Bikers/**.hpp" }
        files(bikersFiles)

    project "BadmintonProject"
        location (projects)
        kind "StaticLib"
        targetdir (libraries)
        engineCompileSettings()
        files { "Source/Projects/Badminton/**.cpp", "Source/Projects/Badminton/**.hpp" }

    local function applicationSettings()
        location (projects)
        kind "ConsoleApp"
        targetdir "Bin/%{cfg.buildcfg}-%{cfg.platform}"
        debugdir "%{wks.location}"
        files { "Source/Applications/ApplicationPaths.hpp" }
        files { "Source/Applications/SceneProjectOptions.hpp" }
        engineCompileSettings()

        links { "BikersProject", "BadmintonProject", "Engine", "GLFW", "JoltPhysics", "ImGui" }
        dependson { "Shaders" }

        filter "system:windows"
            links { "opengl32", "comdlg32", "shell32", "ws2_32" }
            if dlssSdk then
                postbuildcommands {
                    '{COPYFILE} "' .. dlssRuntime .. '" "%{cfg.targetdir}/nvngx_dlss.dll"'
                }
            end

        filter "system:linux"
            links { "vulkan", "X11", "Xrandr", "Xi", "Xcursor", "Xinerama", "pthread", "GL" }
        filter "*"
    end

    -- ==========================================
    -- Projects 6-7: Editor and Demo Application Hosts
    -- ==========================================
    if player then
        project (playerName)
            applicationSettings()
            kind "WindowedApp"
            targetdir (intermediate .. "/Bin/%{cfg.buildcfg}-%{cfg.platform}")
            files { "Source/Applications/Player/Main.cpp" }
            files(demoFiles)
    else
        project "Editor"
            applicationSettings()
            files { "Source/Applications/Editor/**.cpp", "Source/Applications/Editor/**.hpp" }

        project "Demo"
            applicationSettings()
            files { "Source/Applications/Demo/**.cpp", "Source/Applications/Demo/**.hpp" }
            files(demoFiles)
    end

    -- ==========================================
    -- Project 8: Automatic Shader Compilation
    -- ==========================================
    project "Shaders"
        -- [Garbage] Hide the Shaders project file in the Intermediate folder
        location (projects)
        kind "Utility" 
        
        -- Target shader files
        files { 
            "Assets/Shaders/*.vert", 
            "Assets/Shaders/*.frag",
            "Assets/Shaders/*.comp",
            "Assets/Shaders/*.geom",
            "Assets/Shaders/*.glsl"
        }

        -- Custom build commands for compiling shaders
        local shader_filter = "files:Assets/Shaders/*.vert or files:Assets/Shaders/*.frag or files:Assets/Shaders/*.comp or files:Assets/Shaders/*.geom"
        filter (shader_filter)
            buildmessage "Compiling shader %{file.name}..."

            -- Enable fast incremental builds
            buildoutputs { "%{wks.location}/Assets/Shaders/spirv/%{file.name}.spv" }

        -- Filters select Premake settings; they do not condition Lua assignments.
        filter { "system:windows", shader_filter, "files:not Assets/Shaders/path_trace*.frag", "files:not Assets/Shaders/ray_query.comp", "files:not Assets/Shaders/ray_skin.comp", "files:not Assets/Shaders/contact_shadow.frag", "files:not Assets/Shaders/deferred_local*.frag", "files:not Assets/Shaders/rtgi_trace*.frag", "files:not Assets/Shaders/rtgi_guided*.frag", "files:not Assets/Shaders/ddgi_trace.comp", "files:not Assets/Shaders/ddgi_placement.comp", "files:not Assets/Shaders/ddgi_emitters.comp", "files:not Assets/Shaders/ddgi_restir.comp", "files:not Assets/Shaders/ddgi_restir_v2.comp", "files:not Assets/Shaders/reflection_trace.frag", "files:not Assets/Shaders/reflection_ddgi.frag", "files:not Assets/Shaders/reflection_quality*.frag", "files:not Assets/Shaders/reflection_textured*.frag" }
            buildcommands {
                "{MKDIR} \"%{wks.location}/Assets/Shaders/spirv\"",
                "\"%{wks.location}/glslc.exe\" \"%{file.abspath}\" -o \"%{wks.location}/Assets/Shaders/spirv/%{file.name}.spv\""
            }

        filter { "system:linux", shader_filter, "files:not Assets/Shaders/path_trace*.frag", "files:not Assets/Shaders/ray_query.comp", "files:not Assets/Shaders/ray_skin.comp", "files:not Assets/Shaders/contact_shadow.frag", "files:not Assets/Shaders/deferred_local*.frag", "files:not Assets/Shaders/rtgi_trace*.frag", "files:not Assets/Shaders/rtgi_guided*.frag", "files:not Assets/Shaders/ddgi_trace.comp", "files:not Assets/Shaders/ddgi_placement.comp", "files:not Assets/Shaders/ddgi_emitters.comp", "files:not Assets/Shaders/ddgi_restir.comp", "files:not Assets/Shaders/ddgi_restir_v2.comp", "files:not Assets/Shaders/reflection_trace.frag", "files:not Assets/Shaders/reflection_ddgi.frag", "files:not Assets/Shaders/reflection_quality*.frag", "files:not Assets/Shaders/reflection_textured*.frag" }
            buildcommands {
                "{MKDIR} \"%{wks.location}/Assets/Shaders/spirv\"",
                "glslc \"%{file.abspath}\" -o \"%{wks.location}/Assets/Shaders/spirv/%{file.name}.spv\""
            }

        -- RayQueryKHR needs a newer SPIR-V target than glslc's default.
        local advanced_reflections = "files:Assets/Shaders/reflection_quality*.frag or files:Assets/Shaders/reflection_textured*.frag"
        local reflection_rays = "files:Assets/Shaders/reflection_trace.frag or files:Assets/Shaders/reflection_ddgi.frag or " .. advanced_reflections
        local ray_filter = "files:Assets/Shaders/path_trace*.frag or files:Assets/Shaders/ray_query.comp or files:Assets/Shaders/ray_skin.comp or files:Assets/Shaders/contact_shadow.frag or files:Assets/Shaders/deferred_local*.frag or files:Assets/Shaders/rtgi_trace*.frag or files:Assets/Shaders/rtgi_guided*.frag or files:Assets/Shaders/ddgi_trace.comp or files:Assets/Shaders/ddgi_placement.comp or files:Assets/Shaders/ddgi_emitters.comp or files:Assets/Shaders/ddgi_restir.comp or files:Assets/Shaders/ddgi_restir_v2.comp or " .. reflection_rays
        filter { "system:windows", ray_filter }
            buildcommands {
                "{MKDIR} \"%{wks.location}/Assets/Shaders/spirv\"",
                "\"%{wks.location}/glslc.exe\" --target-env=vulkan1.3 \"%{file.abspath}\" -o \"%{wks.location}/Assets/Shaders/spirv/%{file.name}.spv\""
            }
        filter { "system:linux", ray_filter }
            buildcommands {
                "{MKDIR} \"%{wks.location}/Assets/Shaders/spirv\"",
                "glslc --target-env=vulkan1.3 \"%{file.abspath}\" -o \"%{wks.location}/Assets/Shaders/spirv/%{file.name}.spv\""
            }
        filter (reflection_rays .. " or files:Assets/Shaders/reflection_resolve.frag or files:Assets/Shaders/reflection_filter*.frag or files:Assets/Shaders/reflection_spatial.frag")
            buildinputs { "Assets/Shaders/reflection_common.glsl", "Assets/Shaders/reflection_view.glsl", "Assets/Shaders/pbr_scene.glsl", "Assets/Shaders/sky_clouds.glsl", "Assets/Shaders/pbr_common.glsl", "Assets/Shaders/pbr_specular_ibl.glsl", "Assets/Shaders/environment.glsl" }
        filter (ray_filter)
            buildinputs { "Assets/Shaders/ray_cutout.glsl" }
        filter (reflection_rays)
            buildinputs { "Assets/Shaders/reflection_trace.glsl", "Assets/Shaders/reflection_hit.glsl", "Assets/Shaders/ddgi_material.glsl" }
        filter (advanced_reflections)
            buildinputs { "Assets/Shaders/reflection_ggx.glsl", "Assets/Shaders/reflection_surface.glsl" }
        filter (advanced_reflections .. " or files:Assets/Shaders/reflection_filter*.frag or files:Assets/Shaders/reflection_spatial.frag")
            buildinputs { "Assets/Shaders/reflection_sample.glsl" }
        filter "files:Assets/Shaders/reflection_filter.frag or files:Assets/Shaders/reflection_filter_stable.frag"
            buildinputs { "Assets/Shaders/reflection_reprojection.glsl" }
        filter "files:Assets/Shaders/reflection_resolve.frag or files:Assets/Shaders/reflection_filtered.frag"
            buildinputs { "Assets/Shaders/reflection_output.glsl" }
        filter "files:Assets/Shaders/reflection*ddgi.frag"
            buildinputs { "Assets/Shaders/ddgi_common.glsl", "Assets/Shaders/ddgi_sampling.glsl", "Assets/Shaders/ddgi_surface.glsl", "Assets/Shaders/ddgi_reflection.glsl" }
        filter "files:Assets/Shaders/rtgi_trace*.frag or files:Assets/Shaders/rtgi_guided*.frag"
            buildinputs { "Assets/Shaders/rtgi_trace.glsl", "Assets/Shaders/rtgi_local.glsl", "Assets/Shaders/rtgi_sampling.glsl", "Assets/Shaders/ssgi_common.glsl", "Assets/Shaders/pbr_scene.glsl", "Assets/Shaders/sky_clouds.glsl", "Assets/Shaders/reflection_view.glsl", "Assets/Shaders/ddgi_material.glsl" }
        filter "files:Assets/Shaders/rtgi_*_cache.frag"
            buildinputs { "Assets/Shaders/ddgi_common.glsl", "Assets/Shaders/ddgi_sampling.glsl" }
        filter "files:Assets/Shaders/rtgi_guided_restir*.frag"
            buildinputs { "Assets/Shaders/rtgi_reservoir.glsl" }
        filter "files:Assets/Shaders/rtgi_guided_restir_hybrid*.frag or files:Assets/Shaders/rtgi_guided_hybrid_resolve.frag"
            buildinputs { "Assets/Shaders/rtgi_bounce_history.glsl", "Assets/Shaders/packed_radiance.glsl" }
        filter "files:Assets/Shaders/rtgi_guided_restir_hybrid*.frag"
            buildinputs { "Assets/Shaders/rtgi_hybrid.glsl", "Assets/Shaders/rtgi_bounce_proposal.glsl", "Assets/Shaders/environment.glsl" }
        filter "files:Assets/Shaders/path_trace*.frag"
            buildinputs { "Assets/Shaders/path_layers.glsl", "Assets/Shaders/pbr_sheen.glsl", "Assets/Shaders/sky_background.glsl",
                "Assets/Shaders/sun_view.glsl", "Assets/Shaders/atmosphere.glsl" }
            buildinputs { "Assets/Shaders/path_trace.glsl", "Assets/Shaders/path_bsdf.glsl", "Assets/Shaders/pbr_common.glsl",
                "Assets/Shaders/pbr_scene.glsl", "Assets/Shaders/pbr_specular_ibl.glsl", "Assets/Shaders/environment.glsl",
                "Assets/Shaders/sky_clouds.glsl", "Assets/Shaders/ray_cutout.glsl", "Assets/Shaders/reflection_hit.glsl",
                "Assets/Shaders/reflection_surface.glsl", "Assets/Shaders/reflection_ggx.glsl", "Assets/Shaders/ddgi_material.glsl" }
        filter "files:Assets/Shaders/ddgi_trace.comp"
            buildinputs { "Assets/Shaders/ddgi_common.glsl", "Assets/Shaders/sky_clouds.glsl", "Assets/Shaders/ddgi_material.glsl", "Assets/Shaders/ddgi_emitters.glsl", "Assets/Shaders/ddgi_sampling.glsl", "Assets/Shaders/environment.glsl" }
        filter "files:Assets/Shaders/ddgi_integrate.comp or files:Assets/Shaders/ddgi_filter.comp or files:Assets/Shaders/ddgi_placement.comp or files:Assets/Shaders/ddgi_probes.vert or files:Assets/Shaders/ddgi_scroll.comp"
            buildinputs { "Assets/Shaders/ddgi_common.glsl", "Assets/Shaders/sky_clouds.glsl" }
        filter "files:Assets/Shaders/ddgi_emitters.comp or files:Assets/Shaders/ddgi_restir.comp or files:Assets/Shaders/ddgi_restir_v2.comp"
            buildinputs { "Assets/Shaders/ddgi_common.glsl", "Assets/Shaders/sky_clouds.glsl", "Assets/Shaders/ddgi_emitters.glsl", "Assets/Shaders/ddgi_receivers.glsl", "Assets/Shaders/ddgi_load_receiver.glsl", "Assets/Shaders/ddgi_reservoir.glsl", "Assets/Shaders/pbr_common.glsl", "Assets/Shaders/ray_cutout.glsl" }
        filter "files:Assets/Shaders/ddgi_composite.frag"
            buildinputs { "Assets/Shaders/ddgi_surface.glsl", "Assets/Shaders/ddgi_common.glsl", "Assets/Shaders/sky_clouds.glsl", "Assets/Shaders/ddgi_receivers.glsl", "Assets/Shaders/ddgi_sampling.glsl", "Assets/Shaders/deferred_screen_effects.glsl", "Assets/Shaders/pbr_common.glsl", "Assets/Shaders/environment.glsl" }
        filter "files:Assets/Shaders/debug_mip.frag or files:Assets/Shaders/debug_depth.frag or files:Assets/Shaders/debug_deriv.frag or files:Assets/Shaders/overdraw.frag or files:Assets/Shaders/debug_albedo.frag or files:Assets/Shaders/debug_shadow.frag or files:Assets/Shaders/debug_wireframe.frag or files:Assets/Shaders/restricted_player_depth.frag"
            buildinputs { "Assets/Shaders/debug_common.glsl" }
        filter "files:Assets/Shaders/default.frag or files:Assets/Shaders/debug_shadow.frag"
            buildinputs { "Assets/Shaders/shadow_sampling.glsl" }
        filter "files:Assets/Shaders/default.frag or files:Assets/Shaders/ibl_bake.frag or files:Assets/Shaders/ssgi_composite.frag"
            buildinputs { "Assets/Shaders/pbr_common.glsl" }
        filter "files:Assets/Shaders/default.frag or files:Assets/Shaders/gbuffer.frag or files:Assets/Shaders/gbuffer_local.frag or files:Assets/Shaders/transparent.frag or files:Assets/Shaders/deferred_lighting.frag or files:Assets/Shaders/deferred_gi_lighting.frag or files:Assets/Shaders/deferred_contact*lighting.frag or files:Assets/Shaders/deferred_local*.frag"
            buildinputs { "Assets/Shaders/pbr_common.glsl", "Assets/Shaders/pbr_scene.glsl", "Assets/Shaders/sky_clouds.glsl",
                "Assets/Shaders/pbr_fragment.glsl", "Assets/Shaders/pbr_lighting.glsl", "Assets/Shaders/pbr_specular_ibl.glsl",
                "Assets/Shaders/pbr_layers.glsl", "Assets/Shaders/pbr_sheen.glsl", "Assets/Shaders/pbr_optics.glsl",
                "Assets/Shaders/shadow_sampling.glsl", "Assets/Shaders/environment.glsl",
                "Assets/Shaders/tonemap.glsl", "Assets/Shaders/checkpoint_wave.glsl" }
        filter "files:Assets/Shaders/deferred_lighting.frag or files:Assets/Shaders/deferred_gi_lighting.frag or files:Assets/Shaders/deferred_contact*lighting.frag or files:Assets/Shaders/deferred_local*.frag"
            buildinputs { "Assets/Shaders/deferred_lighting.glsl" }
        filter "files:Assets/Shaders/contact_shadow.frag or files:Assets/Shaders/deferred_contact*lighting.frag or files:Assets/Shaders/deferred_local*.frag"
            buildinputs { "Assets/Shaders/pbr_scene.glsl", "Assets/Shaders/sky_clouds.glsl", "Assets/Shaders/reflection_view.glsl" }
        filter "files:Assets/Shaders/ddgi_restir_v2.comp or files:Assets/Shaders/gbuffer_local.frag or files:Assets/Shaders/deferred_local*.frag"
            buildinputs { "Assets/Shaders/packed_radiance.glsl" }
        filter "files:Assets/Shaders/ddgi_restir_v2.comp or files:Assets/Shaders/ddgi_composite.frag or files:Assets/Shaders/deferred_local*.frag"
            buildinputs { "Assets/Shaders/local_shadow_common.glsl" }
        filter "files:Assets/Shaders/deferred_local*.frag"
            buildinputs { "Assets/Shaders/local_visibility.glsl", "Assets/Shaders/ray_cutout.glsl" }
        filter "files:Assets/Shaders/deferred_contact*lighting.frag or files:Assets/Shaders/deferred_local_contact*.frag"
            buildinputs { "Assets/Shaders/contact_shadow_resolve.glsl" }
        filter "files:Assets/Shaders/ssao.frag or files:Assets/Shaders/gtao.frag or files:Assets/Shaders/ssao_upsample.frag"
            buildinputs { "Assets/Shaders/ssao_geometry.glsl" }
        filter "files:Assets/Shaders/ssao.frag or files:Assets/Shaders/gtao.frag"
            buildinputs { "Assets/Shaders/ao_trace_parameters.glsl" }
        filter "files:Assets/Shaders/rtgi_temporal.frag or files:Assets/Shaders/ssgi_trace.frag or files:Assets/Shaders/ssgi_temporal.frag or files:Assets/Shaders/ssgi_spatial.frag or files:Assets/Shaders/ssgi_composite.frag"
            buildinputs { "Assets/Shaders/ssgi_common.glsl" }
        filter "files:Assets/Shaders/rc_trace.frag or files:Assets/Shaders/rc_resolve.frag"
            buildinputs { "Assets/Shaders/rc_common.glsl", "Assets/Shaders/ssgi_common.glsl" }
        filter "files:Assets/Shaders/scene_effects.frag or files:Assets/Shaders/ssgi_composite.frag"
            buildinputs { "Assets/Shaders/deferred_screen_effects.glsl" }
        filter "files:Assets/Shaders/ssgi_composite.frag"
            buildinputs { "Assets/Shaders/pbr_scene.glsl", "Assets/Shaders/sky_clouds.glsl", "Assets/Shaders/environment.glsl" }
        filter "files:Assets/Shaders/volumetric_integrate.frag or files:Assets/Shaders/volumetric_composite.frag or files:Assets/Shaders/volumetric_portal_composite.frag"
            buildinputs { "Assets/Shaders/volumetric_common.glsl", "Assets/Shaders/pbr_scene.glsl", "Assets/Shaders/sky_clouds.glsl" }
        filter "files:Assets/Shaders/ssr.frag or files:Assets/Shaders/ssr_deferred.frag"
            buildinputs { "Assets/Shaders/ssr_trace.glsl", "Assets/Shaders/reflection_view.glsl" }
        filter "files:Assets/Shaders/ssr_deferred.frag"
            buildinputs { "Assets/Shaders/pbr_specular_ibl.glsl", "Assets/Shaders/pbr_scene.glsl", "Assets/Shaders/sky_clouds.glsl",
                "Assets/Shaders/pbr_common.glsl", "Assets/Shaders/environment.glsl" }
        filter "files:Assets/Shaders/default.frag or files:Assets/Shaders/composite.frag or files:Assets/Shaders/speed_postprocess.frag or files:Assets/Shaders/focus_volume.frag or files:Assets/Shaders/portal_ground_wave.frag or files:Assets/Shaders/scan_overlay.frag or files:Assets/Shaders/restricted_player_view.frag or files:Assets/Shaders/scene_scan_capture.comp"
            buildinputs { "Assets/Shaders/tonemap.glsl" }
        filter "files:Assets/Shaders/scan_drone.vert or files:Assets/Shaders/scan_drone.frag"
            buildinputs { "Assets/Shaders/scan_drone.glsl" }
        filter "files:Assets/Shaders/scan_drone.frag"
            buildinputs { "Assets/Shaders/scan_drone_model.glsl", "Assets/Shaders/tonemap.glsl" }
        filter "files:Assets/Shaders/scan_drone.frag or files:Assets/Shaders/restricted_player_view.frag"
            buildinputs { "Assets/Shaders/scan_marker.glsl" }
        filter "files:Assets/Shaders/static_stream_cull.comp"
            buildinputs { "Assets/Shaders/occlusion_test.glsl" }
        filter "files:Assets/Shaders/scan_overlay.vert or files:Assets/Shaders/scene_scan_capture.comp"
            buildinputs { "Assets/Shaders/scan_surface.glsl" }
        filter "files:Assets/Shaders/scan_gaussian_resolve.frag"
            buildinputs { "Assets/Shaders/tonemap.glsl", "Assets/Shaders/scan_gaussian_common.glsl",
                "Assets/Shaders/scan_gaussian_raster.glsl" }
        filter "files:Assets/Shaders/scan_gaussian_closure.frag"
            buildinputs { "Assets/Shaders/scan_gaussian_common.glsl", "Assets/Shaders/scan_gaussian_raster.glsl" }
        filter "files:Assets/Shaders/scan_gaussian_filter.frag or files:Assets/Shaders/scan_gaussian_accumulate.frag"
            buildinputs { "Assets/Shaders/scan_gaussian_common.glsl" }
        filter "files:Assets/Shaders/speed_postprocess.frag or files:Assets/Shaders/portal_ground_wave.frag"
            buildinputs { "Assets/Shaders/portal_grade.glsl" }
        filter "files:Assets/Shaders/speed_postprocess.frag or files:Assets/Shaders/portal_wave_surface.frag"
            buildinputs { "Assets/Shaders/portal_wave_mask.glsl" }
        filter "files:Assets/Shaders/portal.frag or files:Assets/Shaders/portal_backface.frag or files:Assets/Shaders/portal_backface.vert or files:Assets/Shaders/portal_backface_depth.frag"
            buildinputs { "Assets/Shaders/portal_aperture.glsl" }
        filter "files:Assets/Shaders/skybox.frag"
            buildinputs { "Assets/Shaders/sky_background.glsl" }
        filter "files:Assets/Shaders/skybox.frag or files:Assets/Shaders/atmosphere_cube.comp"
            buildinputs { "Assets/Shaders/atmosphere.glsl", "Assets/Shaders/sky_clouds.glsl" }
        filter "files:Assets/Shaders/skybox.frag or files:Assets/Shaders/composite.vert"
            buildinputs { "Assets/Shaders/sun_view.glsl", "Assets/Shaders/atmosphere.glsl",
                "Assets/Shaders/sky_clouds.glsl", "Assets/Shaders/environment.glsl" }
        filter "files:Assets/Shaders/composite.frag"
            buildinputs { "Assets/Shaders/lens_flare.glsl" }
        filter "files:Assets/Shaders/default.frag or files:Assets/Shaders/skybox.frag"
            buildinputs { "Assets/Shaders/environment.glsl" }
        filter "files:Assets/Shaders/taa_motion.vert or files:Assets/Shaders/taa_motion_skinned.vert or files:Assets/Shaders/taa_motion_static.vert"
            buildinputs { "Assets/Shaders/taa_common.glsl", "Assets/Shaders/checkpoint_wave.glsl" }
        filter "files:Assets/Shaders/default.vert or files:Assets/Shaders/default_instanced.vert"
            buildinputs { "Assets/Shaders/rigid_vertex.glsl", "Assets/Shaders/checkpoint_wave.glsl" }
        filter "files:Assets/Shaders/skinned.vert or files:Assets/Shaders/default.frag or files:Assets/Shaders/checkpoint_surface.vert"
            buildinputs { "Assets/Shaders/checkpoint_wave.glsl" }
        filter "*"
