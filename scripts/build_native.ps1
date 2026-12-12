<#
.SYNOPSIS
    Reproducible Windows Native Build & Packaging Script for Assembly Engine Client.
    Builds:
      1. C++20 `native/asm_kernel` -> `asm_kernel.pyd` (CMake + Ninja + MSVC 2022 + vcpkg, dynamic LGPL-2.1 OCCT)
      2. React + Three.js production bundle (`apps/desktop/dist`)
      3. Tauri v2 Windows desktop executable & MSI/NSIS installer (`apps/desktop/src-tauri/target/release`)

.EXAMPLE
    .\scripts\build_native.ps1 -BuildKernel -BuildDesktop
    .\scripts\build_native.ps1 -BuildDesktop -VcpkgRoot "C:\vcpkg"
#>
param(
    [switch]$BuildKernel,
    [switch]$BuildDesktop,
    [string]$VcpkgRoot = $env:VCPKG_ROOT,
    [switch]$EnableOcct,
    [switch]$EnableEigen,
    [switch]$EnableOndsel,
    [switch]$EnableCoal,
    [switch]$EnableChrono,
    [switch]$StageEmbeddedRuntime,
    [string]$StagePythonRuntime = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")

if (-not $BuildKernel -and -not $BuildDesktop) {
    $BuildKernel = $true
    $BuildDesktop = $true
}

if ($BuildKernel) {
    Write-Host "=== [1/2] Building C++20 Native Kernel (native/asm_kernel) ===" -ForegroundColor Cyan

    # Auto-bootstrap VS 2022 Build Tools (vcvars64 + bundled cmake & ninja) when run outside Dev Prompt!
    $VsWhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $VsWhere) {
        $VsPath = (& $VsWhere -products * -property installationPath | Select-Object -First 1).Trim()
        if ($VsPath) {
            $VsCmakeBin = Join-Path $VsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
            $VsNinjaBin = Join-Path $VsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
            if (Test-Path $VsCmakeBin) { $env:PATH = "$VsCmakeBin;$env:PATH" }
            if (Test-Path $VsNinjaBin) { $env:PATH = "$VsNinjaBin;$env:PATH" }
            $VcVars = Join-Path $VsPath "VC\Auxiliary\Build\vcvars64.bat"
            if ((-not (Get-Command cl -ErrorAction SilentlyContinue)) -and (Test-Path $VcVars)) {
                $EnvDump = & cmd /c "`"$VcVars`" >nul 2>&1 && set"
                foreach ($line in $EnvDump) {
                    if ($line -match "^([^=]+)=(.*)$") {
                        [System.Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], "Process")
                    }
                }
            }
        }
    }

    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
        throw "CMake not found in PATH or VS 2022 Build Tools. Install Visual Studio 2022 Build Tools (Desktop C++ + CMake)."
    }
    $BuildDir = Join-Path $RepoRoot "build\asm_kernel"
    $PyExe = Join-Path $RepoRoot ".venv\Scripts\python.exe"
    $NanobindDir = Join-Path $RepoRoot ".venv\Lib\site-packages\nanobind\cmake"

    $UseEigen = if ($PSBoundParameters.ContainsKey("EnableEigen")) { [bool]$EnableEigen } else { $true }

    $CMakeArgs = @(
        "-S", (Join-Path $RepoRoot "native\asm_kernel"),
        "-B", $BuildDir,
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DPython_EXECUTABLE=$PyExe",
        "-Dnanobind_DIR=$NanobindDir",
        "-DASM_KERNEL_WITH_OCCT=$(if ($EnableOcct -or $VcpkgRoot) {'ON'} else {'OFF'})",
        "-DASM_KERNEL_WITH_EIGEN=$(if ($UseEigen -or $VcpkgRoot) {'ON'} else {'OFF'})",
        "-DASM_KERNEL_WITH_ONDSEL=$(if ($EnableOndsel) {'ON'} else {'OFF'})",
        "-DASM_KERNEL_WITH_COAL=$(if ($EnableCoal) {'ON'} else {'OFF'})",
        "-DASM_KERNEL_WITH_CHRONO=$(if ($EnableChrono) {'ON'} else {'OFF'})"
    )
    if ($VcpkgRoot) {
        $Toolchain = Join-Path $VcpkgRoot "scripts\buildsystems\vcpkg.cmake"
        if (Test-Path $Toolchain) {
            $CMakeArgs += "-DCMAKE_TOOLCHAIN_FILE=$Toolchain"
        }
    }

    & cmake @CMakeArgs
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed!" }
    & cmake --build $BuildDir --config Release
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed!" }
    & cmake --install $BuildDir --prefix $RepoRoot
    if ($LASTEXITCODE -ne 0) { throw "CMake install failed!" }
    Write-Host "Native asm_kernel.pyd built & installed to packages/engine/src." -ForegroundColor Green
}

if ($BuildDesktop) {
    Write-Host "=== [2/2] Building Frontend & Tauri v2 Desktop Release ===" -ForegroundColor Cyan
    $DesktopDir = Join-Path $RepoRoot "apps\desktop"
    $ResDir = Join-Path $DesktopDir "src-tauri\resources"
    $EngineResDir = Join-Path $ResDir "engine"
    if (Test-Path $EngineResDir) {
        Remove-Item -Recurse -Force $EngineResDir
    }
    New-Item -ItemType Directory -Force -Path $EngineResDir | Out-Null
    Copy-Item -Recurse -Force (Join-Path $RepoRoot "packages\engine\src\assembly_engine") $EngineResDir
    Get-ChildItem -Path $EngineResDir -Directory -Recurse -Filter "__pycache__" -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
    $PydFile = Get-ChildItem (Join-Path $RepoRoot "packages\engine\src") -Filter "asm_kernel*.pyd" -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($PydFile) {
        Copy-Item -Force $PydFile.FullName $EngineResDir
    }
    if ($StageEmbeddedRuntime) {
        $PyExe = Join-Path $RepoRoot ".venv\Scripts\python.exe"
        Write-Host "Staging trimmed standalone Python 3.12 runtime + isolated-PATH self-test (ADR-005)..." -ForegroundColor Cyan
        & $PyExe (Join-Path $RepoRoot "scripts\stage_embedded_runtime.py") --target $ResDir
        if ($LASTEXITCODE -ne 0) {
            throw "Embedded Python runtime staging or isolated-PATH self-test failed!"
        }
    } elseif ($StagePythonRuntime -and (Test-Path $StagePythonRuntime)) {
        Write-Host "Staging embedded Python runtime from $StagePythonRuntime -> $ResDir\runtime\python" -ForegroundColor Cyan
        New-Item -ItemType Directory -Force -Path (Join-Path $ResDir "runtime") | Out-Null
        Copy-Item -Recurse -Force $StagePythonRuntime (Join-Path $ResDir "runtime\python")
        $PyExe = Join-Path $RepoRoot ".venv\Scripts\python.exe"
        & $PyExe (Join-Path $RepoRoot "scripts\stage_embedded_runtime.py") --target $ResDir --verify-only
        if ($LASTEXITCODE -ne 0) {
            throw "Staged Python runtime failed isolated-PATH self-test!"
        }
    } elseif (-not (Test-Path (Join-Path $ResDir "runtime\python\python.exe"))) {
        Write-Warning "No embedded Python runtime staged under $ResDir\runtime\python! Pass -StageEmbeddedRuntime to produce a true zero-config green installer (AGENTS.md §2.4)."
    }
    Push-Location $DesktopDir
    try {
        & npm run build
        if (Get-Command cargo -ErrorAction SilentlyContinue) {
            & npx @tauri-apps/cli build
            Write-Host "Tauri v2 Windows desktop release built under apps/desktop/src-tauri/target/release/bundle." -ForegroundColor Green
        } else {
            Write-Warning "Rust/Cargo not installed yet — frontend dist/ built cleanly; install rustup to bundle Tauri .msi/.exe."
        }
    } finally {
        Pop-Location
    }
}
