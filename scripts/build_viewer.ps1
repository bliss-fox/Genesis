# Windows x64 Release. Keep the GPU dependency tree outside the headless build.
param([ValidateRange(1, 256)][int]$Jobs = 12, [switch]$SkipWorld)
$ErrorActionPreference = 'Stop'
$Repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Deps = Join-Path $Repo 'build\viewer-deps'
$Wicked = Join-Path $Deps 'wicked'
$Source = Join-Path $Repo 'apps\world_viewer'

function Invoke-ViewerTool([string]$Program) {
    & $Program @args
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with code $LASTEXITCODE" }
}

if (!$SkipWorld) { & "$PSScriptRoot\build_world.ps1" -Jobs $Jobs }
$VsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$Vs = Invoke-ViewerTool $VsWhere -latest -products '*' -version '[17.0,18.0)' `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$Vs) { throw 'Install VS 2022 Desktop C++ with CMake and Windows SDK 10.0.26100.0.' }
$MsBuild = Join-Path $Vs 'MSBuild\Current\Bin\amd64\MSBuild.exe'
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    $VcVars = Join-Path $Vs 'VC\Auxiliary\Build\vcvars64.bat'
    $Variables = Invoke-ViewerTool cmd.exe /d /c "`"$VcVars`" >nul && set"
    foreach ($Line in $Variables) {
        if ($Line -match '^([^=]+)=(.*)$') {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
        }
    }
}

New-Item -ItemType Directory -Path $Deps -Force | Out-Null
$SavedEncoding = [Console]::OutputEncoding
Push-Location -LiteralPath $Deps
try {
    # Ninja and CMake must agree on the localized MSVC /showIncludes prefix.
    $CodePage = Get-ItemPropertyValue 'HKLM:\SYSTEM\CurrentControlSet\Control\Nls\CodePage' -Name ACP
    [Console]::OutputEncoding = [Text.Encoding]::GetEncoding([int]$CodePage)
    if (!(Test-Path 'wicked/.git')) {
        Invoke-ViewerTool git.exe -c http.version=HTTP/1.1 clone --depth 1 --filter=blob:none --sparse `
            --branch v0.72.156 https://github.com/turanszkij/WickedEngine.git wicked
    }
    if ((Invoke-ViewerTool git.exe -C wicked rev-parse HEAD) -ne 'accaa68f838f95ec4b381f877cc86fcee9f4b60b') {
        throw 'Expected Wicked Engine v0.72.156 at accaa68'
    }
    if (!(Test-Path 'wicked/WickedEngine/WickedEngine.h')) {
        Invoke-ViewerTool git.exe -C wicked sparse-checkout set WickedEngine
    }
    Invoke-ViewerTool git.exe -C wicked diff --quiet HEAD -- WickedEngine LICENSE.txt third_party_software.txt
    foreach ($Project in 'WickedEngine_Windows','OfflineShaderCompiler') {
        Invoke-ViewerTool $MsBuild "$Wicked\WickedEngine\$Project.vcxproj" /nologo /v:m `
            /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v143 /p:WindowsTargetPlatformVersion=10.0.26100.0 `
            "/p:GenesisJobs=$Jobs" /p:WholeProgramOptimization=false `
            "/p:ForceImportBeforeCppTargets=$Source\wicked.props" "/p:SolutionDir=$Wicked\"
    }
    Push-Location -LiteralPath "$Wicked\WickedEngine"
    try {
        Invoke-ViewerTool '..\BUILD\x64\Release\OfflineShaderCompiler\OfflineShaderCompiler.exe' hlsl6 quiet
    } finally { Pop-Location }

    # Reuse the pinned archives acquired for the headless target.
    if (!(Test-Path 'info/licenses/LICENSE_LGPL_21.txt')) {
        Invoke-ViewerTool tar.exe -xf '../world-deps/pkg-occt-7.9.3-novtk_h1b358ef_103.tar.zst' info/licenses/LICENSE_LGPL_21.txt
    }
    if (!(Test-Path 'info/licenses/LICENSE.MIT')) {
        $Info = 'info-nlohmann_json-3.12.0-h5112557_2.tar.zst'
        Invoke-ViewerTool tar.exe -xf '../world-deps/nlohmann.conda' $Info
        Invoke-ViewerTool tar.exe -xf $Info info/licenses/LICENSE.MIT
    }
    Invoke-ViewerTool cmake.exe -S $Source -B cmake -G Ninja -DCMAKE_BUILD_TYPE=Release
    Invoke-ViewerTool cmake.exe --build cmake --parallel $Jobs
    Write-Host "Run $Repo\build\world_viewer\Genesis.exe"
} finally {
    [Console]::OutputEncoding = $SavedEncoding
    Pop-Location
}
