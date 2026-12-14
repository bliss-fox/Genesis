# Windows x64, VS 2022 Desktop C++ with CMake + Ninja. No Python runtime needed.
param([ValidateRange(1, 256)][int]$Jobs = 12)

$ErrorActionPreference = 'Stop'
$Repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Deps = Join-Path $Repo 'build\world-deps'
$World = Join-Path $Repo 'build\world'

function Invoke-WorldTool([string]$Program) {
    & $Program @args
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with code $LASTEXITCODE" }
}

function Invoke-ChronoFetch {
    for ($Attempt = 1; $Attempt -le 3; $Attempt++) {
        try {
            Invoke-WorldTool git.exe @args
            return
        } catch {
            if ($Attempt -eq 3) { throw "Chrono download failed. Check Git connectivity and rerun build_world.ps1. $_" }
            Start-Sleep -Seconds 2
        }
    }
}

function Get-WorldArchive($File, $Url, $Sha256) {
    if (-not (Test-Path -LiteralPath $File)) {
        Invoke-WorldTool curl.exe -fSL --retry 3 --retry-all-errors -o "$File.part" $Url
        if ((Get-FileHash "$File.part" -Algorithm SHA256).Hash -ne $Sha256) {
            throw "SHA256 mismatch for $Url"
        }
        Move-Item -LiteralPath "$File.part" -Destination $File
    } elseif ((Get-FileHash $File -Algorithm SHA256).Hash -ne $Sha256) {
        throw "SHA256 mismatch for cached file $Deps\$File"
    }
}

function Expand-WorldConda($File, $Package, $Sha256, $Patterns) {
    Get-WorldArchive $File "https://conda.anaconda.org/conda-forge/win-64/$Package.conda" $Sha256
    Invoke-WorldTool tar.exe -xf $File "pkg-$Package.tar.zst"
    Invoke-WorldTool tar.exe -xf "pkg-$Package.tar.zst" @Patterns
}

if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    $VsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $Vs = Invoke-WorldTool $VsWhere -latest -products '*' -version '[17.0,18.0)' `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $Vs) { throw 'Install Visual Studio 2022 Build Tools with Desktop C++ and CMake.' }
    $VcVars = Join-Path $Vs 'VC\Auxiliary\Build\vcvars64.bat'
    $Variables = Invoke-WorldTool cmd.exe /d /c "`"$VcVars`" >nul && set"
    foreach ($Line in $Variables) {
        if ($Line -match '^([^=]+)=(.*)$') {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
        }
    }
}
Get-Command cl.exe, cmake.exe, ninja.exe, git.exe | Out-Null

New-Item -ItemType Directory -Force -Path $Deps | Out-Null
$SavedEncoding = [Console]::OutputEncoding
Push-Location -LiteralPath $Deps
try {
    # CMake probes /showIncludes in the Windows code page. Ninja must see the
    # same localized prefix or header changes will not trigger a rebuild.
    $CodePage = Get-ItemPropertyValue 'HKLM:\SYSTEM\CurrentControlSet\Control\Nls\CodePage' -Name ACP
    [Console]::OutputEncoding = [Text.Encoding]::GetEncoding([int]$CodePage)
    if (-not ((Test-Path Library/include/opencascade/BRepGProp.hxx) -and
              (Test-Path Library/lib/TKernel.lib) -and (Test-Path Library/bin/TKernel.dll))) {
        Expand-WorldConda 'occt.conda' 'occt-7.9.3-novtk_h1b358ef_103' `
            '8ea162476f44a6aa1396f1a446e79bece507de6e88d477e9437dfd0d8f59cd7a' `
            @('Library/include/*', 'Library/lib/*.lib', 'Library/bin/*.dll')
    }
    if (-not (Test-Path Library/include/nlohmann/json.hpp)) {
        Expand-WorldConda 'nlohmann.conda' 'nlohmann_json-3.12.0-h5112557_2' `
            '460d5a644bd7f195784f7e17d550274986ddffa1d534b18195322de1f81cf42d' @('Library/include/*')
    }
    if (-not (Test-Path eigen-3.4.0/Eigen/Core)) {
        Get-WorldArchive 'eigen-3.4.0.tar.gz' `
            'https://gitlab.com/libeigen/eigen/-/archive/3.4.0/eigen-3.4.0.tar.gz' `
            '8586084f71f9bde545ee7fa6d00288b264a2b7ac3607b974e54d13e7162c1c72'
        Invoke-WorldTool tar.exe -xf eigen-3.4.0.tar.gz
    }

    if (-not (Test-Path chrono-src/.git)) {
        Invoke-ChronoFetch clone -b 10.0.0 --depth 1 --filter=blob:none --sparse `
            https://github.com/projectchrono/chrono.git chrono-src
    }
    $Revision = Invoke-WorldTool git.exe -C chrono-src rev-parse HEAD
    if ($Revision -ne '9faf13dd8f1128dd75ed233a9627027b0422c3f7') {
        throw "Unexpected Chrono revision $Revision"
    }
    Invoke-ChronoFetch -C chrono-src sparse-checkout set --no-cone `
        '/src/*' '!/src/demos' '!/src/tests' '/cmake/' '/CMakeLists.txt' '/template_project/' '/LICENSE' '/README.md'
    # Chrono's CMake copies data/ even when no demos or example models are built.
    New-Item -ItemType Directory -Force -Path chrono-src/data | Out-Null

    Invoke-WorldTool cmake.exe -S chrono-src -B chrono-build -G Ninja -DCMAKE_BUILD_TYPE=Release `
        -DBUILD_DEMOS=OFF -DBUILD_TESTING=OFF -DCH_USE_SIMD=OFF -DCH_ENABLE_OPENMP=OFF `
        "-DEIGEN3_INCLUDE_DIR=$Deps/eigen-3.4.0"
    Invoke-WorldTool cmake.exe --build chrono-build --target Chrono_core --parallel $Jobs

    Invoke-WorldTool cmake.exe -S "$Repo/native/world" -B $World -G Ninja `
        -DCMAKE_BUILD_TYPE=Release "-DWORLD_DEPS=$Deps"
    Invoke-WorldTool cmake.exe --build $World --parallel $Jobs
} finally {
    [Console]::OutputEncoding = $SavedEncoding
    Pop-Location
}
