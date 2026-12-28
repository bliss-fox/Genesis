# Windows x64 Release. Keep the GPU dependency tree outside the headless build.
param(
    [ValidateRange(1, 256)][int]$Jobs = 12,
    [switch]$SkipWorld,
    [string]$WindowsSdkVersion = ""
)
$ErrorActionPreference = 'Stop'
$Repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Deps = Join-Path $Repo 'build\viewer-deps'
$Wicked = Join-Path $Deps 'wicked'
$Source = Join-Path $Repo 'apps\world_viewer'

function Resolve-WindowsSdkVersion([string]$Requested) {
    $SdkRoot = "${env:ProgramFiles(x86)}\Windows Kits\10\Include"
    if ($Requested) {
        if (-not (Test-Path (Join-Path $SdkRoot $Requested))) {
            throw "Requested Windows SDK $Requested not found under $SdkRoot"
        }
        return $Requested
    }
    if (Test-Path (Join-Path $SdkRoot '10.0.26100.0')) {
        return '10.0.26100.0'
    }
    $Installed = Get-ChildItem $SdkRoot -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^10\.0\.\d+\.\d+$' } |
        Sort-Object { [version]$_.Name } -Descending |
        Select-Object -First 1 -ExpandProperty Name
    if (-not $Installed) {
        throw "No Windows 10/11 SDK found under $SdkRoot. Install Windows SDK 10.0.26100.0 or newer."
    }
    Write-Host "Using detected Windows SDK $Installed (pinned default 10.0.26100.0 not installed)"
    return $Installed
}
$ResolvedSdk = Resolve-WindowsSdkVersion $WindowsSdkVersion

function Invoke-ViewerTool([string]$Program) {
    & $Program @args
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with code $LASTEXITCODE" }
}

function Get-ViewerAsset([string]$File, [string]$Url, [string]$Sha256) {
    if (Test-Path -LiteralPath $File -PathType Leaf) {
        if ((Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash -ne $Sha256) {
            throw "SHA256 mismatch for cached viewer asset $File"
        }
        return
    }
    $Download = Join-Path ([IO.Path]::GetTempPath()) "genesis-viewer-$([guid]::NewGuid()).part"
    try {
        Invoke-ViewerTool curl.exe -fSL --retry 3 --retry-all-errors -o $Download $Url
        if ((Get-FileHash -LiteralPath $Download -Algorithm SHA256).Hash -ne $Sha256) {
            throw "SHA256 mismatch for $Url"
        }
        Move-Item -LiteralPath $Download -Destination $File
    } finally {
        if (Test-Path -LiteralPath $Download) { Remove-Item -LiteralPath $Download }
    }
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
    # Noto Sans CJK SC Regular 2.004 and its original SIL OFL 1.1 license.
    $NotoCjk = 'https://raw.githubusercontent.com/notofonts/noto-cjk/523d033d6cb47f4a80c58a35753646f5c3608a78'
    Get-ViewerAsset 'NotoSansCJKsc-Regular.otf' "$NotoCjk/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf" `
        '2c76254f6fc379fddfce0a7e84fb5385bb135d3e399294f6eeb6680d0365b74b'
    Get-ViewerAsset 'NotoSansCJK-OFL.txt' "$NotoCjk/LICENSE" `
        '6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2'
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
    if (!(Test-Path 'imgui/.git')) {
        Invoke-ViewerTool git.exe -c http.version=HTTP/1.1 clone --depth 1 --branch v1.91.9-docking `
            https://github.com/ocornut/imgui.git imgui
    }
    if ((Invoke-ViewerTool git.exe -C imgui rev-parse HEAD) -ne '126d004f9e1eef062bf4b044b3b2faaf58d48c51') {
        throw 'Expected Dear ImGui v1.91.9-docking (MIT) at 126d004'
    }
    if (!(Test-Path 'implot/.git')) {
        Invoke-ViewerTool git.exe -c http.version=HTTP/1.1 clone --depth 1 --branch v0.16 `
            https://github.com/epezent/implot.git implot
    }
    if ((Invoke-ViewerTool git.exe -C implot rev-parse HEAD) -ne '18c72431f8265e2b0b5378a3a73d8a883b2175ff') {
        throw 'Expected ImPlot v0.16 (MIT) at 18c7243'
    }
    foreach ($Project in 'WickedEngine_Windows','OfflineShaderCompiler') {
        Invoke-ViewerTool $MsBuild "$Wicked\WickedEngine\$Project.vcxproj" /nologo /v:m `
            /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v143 "/p:WindowsTargetPlatformVersion=$ResolvedSdk" `
            "/p:GenesisJobs=$Jobs" /p:WholeProgramOptimization=false `
            "/p:ForceImportBeforeCppTargets=$Source\wicked.props" "/p:SolutionDir=$Wicked\"
    }
    Push-Location -LiteralPath "$Wicked\WickedEngine"
    try {
        Invoke-ViewerTool '..\BUILD\x64\Release\OfflineShaderCompiler\OfflineShaderCompiler.exe' hlsl6 quiet
    } finally { Pop-Location }

    # Compile Stage 3 Dear ImGui HLSL6 shaders using Windows SDK DXC with Wicked's default root signature.
    $Dxc = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\$ResolvedSdk\x64\dxc.exe"
    if (-not (Test-Path -LiteralPath $Dxc)) { throw "Missing DXC shader compiler at $Dxc" }
    $UiShaderOut = Join-Path $Repo 'build\world_viewer\shaders\hlsl6'
    New-Item -ItemType Directory -Force -Path $UiShaderOut | Out-Null
    Invoke-ViewerTool $Dxc -T vs_6_0 -E main -O3 -I "$Wicked\WickedEngine\shaders" `
        -rootsig-define WICKED_ENGINE_DEFAULT_ROOTSIGNATURE `
        -Fo "$UiShaderOut\imgui_vs.cso" "$Source\shaders\imgui_vs.hlsl"
    Invoke-ViewerTool $Dxc -T ps_6_0 -E main -O3 -I "$Wicked\WickedEngine\shaders" `
        -rootsig-define WICKED_ENGINE_DEFAULT_ROOTSIGNATURE `
        -Fo "$UiShaderOut\imgui_ps.cso" "$Source\shaders\imgui_ps.hlsl"

    # Reuse the pinned archives acquired for the headless target.
    if (!(Test-Path 'info/licenses/LICENSE_LGPL_21.txt')) {
        # OCCT ships its license in the package payload, not the metadata archive.
        $OcctPackage = 'pkg-occt-7.9.3-novtk_h1b358ef_103.tar.zst'
        $OcctLicense = 'info/licenses/LICENSE_LGPL_21.txt'
        if (Test-Path '../world-deps/occt.conda') {
            $TempArchiveDir = Join-Path ([IO.Path]::GetTempPath()) "genesis-occt-$([guid]::NewGuid())"
            $TempArchive = Join-Path $TempArchiveDir $OcctPackage
            New-Item -ItemType Directory -Path $TempArchiveDir | Out-Null
            try {
                Invoke-ViewerTool tar.exe -xf '../world-deps/occt.conda' -C $TempArchiveDir $OcctPackage
                Invoke-ViewerTool tar.exe -xf $TempArchive $OcctLicense
            } finally {
                if (Test-Path -LiteralPath $TempArchive) { Remove-Item -LiteralPath $TempArchive }
                Remove-Item -LiteralPath $TempArchiveDir
            }
        } else {
            Invoke-ViewerTool tar.exe -xf "../world-deps/$OcctPackage" $OcctLicense
        }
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
