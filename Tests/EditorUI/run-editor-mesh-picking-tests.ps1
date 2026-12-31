$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$out = Join-Path $root 'Intermediate/Diagnostics/editor-mesh-picking'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$source = Join-Path $PSScriptRoot 'EditorMeshPickingTests.cpp'
$exe = Join-Path $out 'EditorMeshPickingTests.exe'
$build = "call `"$vcvars`" && cl /nologo /std:c++20 /EHsc /utf-8 /I`"$root\Source`" /I`"$root\ThirdParty\glm\include`" /Fo`"$out\EditorMeshPickingTests.obj`" /Fe`"$exe`" `"$source`""
& $env:ComSpec /d /c "set `"TEMP=$out`" && set `"TMP=$out`" && $build"
if ($LASTEXITCODE -ne 0) { throw 'Editor mesh picking test build failed.' }
& $exe
if ($LASTEXITCODE -ne 0) { throw 'Editor mesh picking tests failed.' }
