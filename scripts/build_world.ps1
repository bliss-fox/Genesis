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
    $PkgTar = "pkg-$Package.tar.zst"
    Invoke-WorldTool tar.exe -xf $File $PkgTar
    try {
        Invoke-WorldTool tar.exe -xf $PkgTar @Patterns
    } finally {
        Remove-Item -LiteralPath $PkgTar -Force -ErrorAction SilentlyContinue
    }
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
    # Dynamic runtime DLLs required by OCCT TKService.dll (pulled by TKDESTEP/TKXCAF/TKDEGLTF/TKDESTL).
    # Zero GPLv3: FreeImage (FIPL-1.0), FreeType (FTL), LibRaw (LGPL-2.1 dynamic), rest BSD/MIT/Apache/Zlib.
    $OcctRuntimeConda = @(
        @('freeimage.conda',     'freeimage-3.18.0-h17567e8_27',     '532b2ee17e2ccff72e8f7a7c6e608ab6a4dd2b61626dbbe0dc2987687e5557bc', 'FreeImage.dll'),
        @('libfreetype6.conda',  'libfreetype6-2.14.3-hdbac1cb_2',   'cbc650854003e434d4ff6c7b1a2667e38a4242ad8a391a1c5ff89721624065ce', 'freetype.dll'),
        @('imath.conda',         'imath-3.2.3-h1608b31_1',           '0f1adaeaa4a9e0137fc61340f2d8389b87060a877d1c18186f1410ffb9f2fa92', 'Imath.dll'),
        @('lcms2.conda',         'lcms2-2.19.1-hf2c6c5f_3',          '7c5f96b473b721a4279708b448591dc3d89ed274280ff480dea1b4f9b13e1fcd', 'lcms2.dll'),
        @('lerc.conda',          'lerc-4.3.0-hd936e49_0',            'e96230bcb2e65df55c14c52ef2cbd5b688482fbb8760de59688879edcdfa3679', 'Lerc.dll'),
        @('libdeflate.conda',    'libdeflate-1.27-h22eda64_0',       '818c63ac4d871eacfbe36db93d65e1cc6a9f2faff2f020c15965918a799aa01d', 'deflate.dll'),
        @('libjpeg-turbo.conda', 'libjpeg-turbo-3.2.2-h7a3f0e1_2',   '9cc01c78d6aa053098b77700645da3d0630036677dc842374c0b37c4b9a721a1', 'jpeg8.dll'),
        @('liblzma.conda',       'liblzma-5.8.5-h6590445_0',         'c8704a72b5f515d1d952fcc0b9ded8c1b525b67443dd3968c7b382aecede0345', 'liblzma.dll'),
        @('libpng.conda',        'libpng-1.6.59-hdc8cecf_0',         '36050852deae6edc98d7b71489b8d07254e2753c69bd524bf5784927cd1f0b2c', 'libpng16.dll'),
        @('libraw.conda',        'libraw-0.22.3-h345c428_0',         '714fe0773e45283575b3d3ccee67a0d3a3e792950e78da22503a84a3e9fb76aa', 'raw.dll'),
        @('libtiff.conda',       'libtiff-4.7.2-h6a3b6d3_4',         'fc42f52a57c2c246d75fe0f749bc65a90977e1cf110ff817fdd281bb0e314fbd', 'tiff.dll'),
        @('libwebp-base.conda',  'libwebp-base-1.6.0-h4d5522a_1',    '4470d98d3178b0d45492eed4808afe421d2e7808352b8d06c2dc29166b75d94d', 'libwebp.dll'),
        @('libzlib.conda',       'libzlib-1.3.2-h6590445_4',         '49fabae8c6e54e79121eebd0e627f564c6680ae7b7c8bf8c49a604f3002a8a42', 'zlib.dll'),
        @('openexr.conda',       'openexr-3.5.5-h455ad1b_2',         'f140f58a8ed15db08499da7370e590879b45774bcf0ef7d8b52b1800f893f961', 'OpenEXR.dll'),
        @('openjpeg.conda',      'openjpeg-2.5.4-h90fa87c_2',        'd1c630ccd9ae0898b48d84e986f4c330f66a25e535f99efe8cbf03f042b33da5', 'openjp2.dll'),
        @('openjph.conda',       'openjph-0.33.0-hf13a347_0',        '0df9d040a87995d644a08761306cfc28298b9e4ae78ef6c42bca982915fe5581', 'openjph.dll'),
        @('zstd.conda',          'zstd-1.6.0-h49982e4_0',            '695ba7625e42c1daf7d8bc1182ffa323c3792c56bda054bf29a2a4536b40b039', 'zstd.dll')
    )
    foreach ($Entry in $OcctRuntimeConda) {
        if (-not (Test-Path "Library/bin/$($Entry[3])")) {
            Expand-WorldConda $Entry[0] $Entry[1] $Entry[2] @('Library/bin/*.dll')
        }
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
        -DBUILD_DEMOS=OFF -DBUILD_TESTING=OFF -DCH_USE_SIMD=OFF -DCH_ENABLE_OPENMP=OFF -DCH_USE_BULLET_DOUBLE=ON `
        "-DEIGEN3_INCLUDE_DIR=$Deps/eigen-3.4.0"
    Invoke-WorldTool cmake.exe --build chrono-build --target Chrono_core --parallel $Jobs

    Invoke-WorldTool cmake.exe -S "$Repo/native/world" -B $World -G Ninja `
        -DCMAKE_BUILD_TYPE=Release "-DWORLD_DEPS=$Deps"
    Invoke-WorldTool cmake.exe --build $World --parallel $Jobs
} finally {
    [Console]::OutputEncoding = $SavedEncoding
    Pop-Location
}
