$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/deferred-gpu'
$shaderDirectory = Join-Path $outputDirectory 'shaders'
New-Item -ItemType Directory -Force -Path $shaderDirectory | Out-Null
$compiler = Join-Path $repoRoot 'glslc.exe'
foreach ($shader in @('fullscreen.vert', 'ibl_bake.frag', 'default.vert', 'default.frag', 'gbuffer.frag', 'deferred_lighting.frag', 'deferred_gi_lighting.frag', 'transparent.frag', 'scene_effects.frag', 'temporal_reactive.frag', 'portal.vert', 'portal.frag', 'skybox.vert', 'skybox.frag', 'composite.vert', 'composite.frag', 'ssgi_trace.frag', 'ssgi_temporal.frag', 'ssgi_spatial.frag', 'ssgi_composite.frag', 'ssr_deferred.frag',
    'rc_trace.frag', 'rc_resolve.frag', 'volumetric_integrate.frag', 'volumetric_composite.frag', 'ssao.frag', 'ssao_upsample.frag', 'gtao.frag')) {
    & $compiler --target-env=vulkan1.3 ('-I' + (Join-Path $repoRoot 'Assets/Shaders')) (Join-Path $repoRoot "Assets/Shaders/$shader") -o (Join-Path $shaderDirectory "$shader.spv")
    if ($LASTEXITCODE -ne 0) { throw "Production shader compilation failed: $shader" }
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
$sources = @('Tests/Rendering/DeferredGpuTests.cpp', 'Source/Runtime/Renderer/RenderUtilities/Ibl.cpp',
    'Source/Runtime/Rhi/allocator.cpp', 'Source/Runtime/Rhi/vkimage.cpp', 'Source/Runtime/Rhi/vkbuffer.cpp',
    'Source/Runtime/Rhi/commands.cpp', 'Source/Runtime/Rhi/synch.cpp', 'Source/Runtime/Rhi/error.cpp',
    'Source/Runtime/Rhi/to_string.cpp', 'Source/Runtime/Rhi/load.cpp', 'ThirdParty/volk/src/volk.c',
    'ThirdParty/VulkanMemoryAllocator/src/vk_mem_alloc.cpp', 'ThirdParty/stb/src/stb_image.c')
$arguments = @('/nologo', '/std:c++latest', '/EHsc', '/MDd', '/Od', '/utf-8', '/MP2', '/DNOMINMAX', '/D_CRT_SECURE_NO_WARNINGS')
foreach ($include in @('Source', 'ThirdParty/volk/include', 'ThirdParty/volk/include/volk', 'ThirdParty/vulkan/include',
    'ThirdParty/glm/include', 'ThirdParty/stb/include', 'ThirdParty/VulkanMemoryAllocator/include', 'ThirdParty/reflect/include')) {
    $arguments += '/I"' + (Join-Path $repoRoot $include) + '"'
}
$arguments += $sources | ForEach-Object { '"' + (Join-Path $repoRoot $_) + '"' }
$arguments += '/Fo"' + $outputDirectory + '\\"'
$arguments += '/Fe"' + (Join-Path $outputDirectory 'DeferredGpuTests.exe') + '"'
$buildScript = Join-Path $outputDirectory 'build-tests.cmd'
$buildCommand = @"
@echo off
setlocal
call "$vcvars"
if errorlevel 1 exit /b %errorlevel%
cd /d "$repoRoot"
cl $($arguments -join ' ')
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($buildScript, $buildCommand, [Text.UTF8Encoding]::new($false))
$buildLog = Join-Path $outputDirectory 'build.log'
& $env:ComSpec /d /c "`"$buildScript`"" 2>&1 | Out-File -LiteralPath $buildLog -Encoding utf8
if ($LASTEXITCODE -ne 0) { Get-Content -LiteralPath $buildLog -Tail 40; throw "Deferred GPU test build failed. See $buildLog" }
& (Join-Path $outputDirectory 'DeferredGpuTests.exe') $shaderDirectory (Join-Path $repoRoot 'Assets/Skybox/StandardCubeMap.png') | Tee-Object -FilePath (Join-Path $outputDirectory 'results.txt')
if ($LASTEXITCODE -ne 0) { throw 'Deferred GPU regression failed.' }

