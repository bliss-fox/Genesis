"""Environment & Toolchain Readiness Doctor for Genesis (C++20 OCCT + Chrono + Wicked).

Usage:
    .venv\\Scripts\\python.exe scripts\\check_env.py
"""

from __future__ import annotations

import importlib
import json
import locale
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[1]


def _decode_process_output(raw: bytes) -> str:
    encodings: list[str] = ["utf-8"]
    if sys.platform == "win32":
        try:
            import ctypes

            cp = int(ctypes.windll.kernel32.GetConsoleOutputCP())
            if cp > 0:
                encodings.append(f"cp{cp}")
        except Exception:
            pass
        encodings.extend(["mbcs", "oem"])
    pref = locale.getpreferredencoding(False)
    if pref:
        encodings.append(pref)
    seen: set[str] = set()
    for enc in encodings:
        key = enc.lower()
        if key in seen:
            continue
        seen.add(key)
        try:
            return raw.decode(enc)
        except (LookupError, UnicodeDecodeError):
            continue
    return raw.decode("utf-8", errors="replace")


def _probe_cmd(name: str, version_arg: str = "--version") -> dict[str, Any]:
    path = shutil.which(name)
    if not path:
        return {"installed": False, "path": None, "version": None}
    try:
        raw = subprocess.check_output([path, version_arg], stderr=subprocess.STDOUT, timeout=5)
        out = _decode_process_output(raw).strip()
        first_line = out.splitlines()[0] if out else ""
    except Exception:
        first_line = ""
    return {"installed": True, "path": path, "version": first_line}


def _probe_module(mod_name: str) -> dict[str, Any]:
    try:
        mod = importlib.import_module(mod_name)
        ver = getattr(mod, "__version__", "loaded")
        return {"installed": True, "version": str(ver)}
    except Exception as exc:
        return {"installed": False, "error": str(exc)}


def main() -> int:
    is_windows = sys.platform == "win32"
    toolchains: dict[str, Any] = {
        "msvc_buildtools": {"installed": False, "path": None},
        "msvc_cl": _probe_cmd("cl", "/?") if is_windows else {"installed": False, "path": None, "version": None},
        "cmake": _probe_cmd("cmake"),
        "ninja": _probe_cmd("ninja"),
        "git": _probe_cmd("git"),
        "curl": _probe_cmd("curl"),
        "tar": _probe_cmd("tar"),
    }

    installed_sdks: list[str] = []
    if is_windows:
        program_files_x86 = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
        vswhere = program_files_x86 / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
        if vswhere.exists():
            try:
                vs_raw = subprocess.check_output(
                    [
                        str(vswhere),
                        "-latest",
                        "-products",
                        "*",
                        "-version",
                        "[17.0,18.0)",
                        "-requires",
                        "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                        "-property",
                        "installationPath",
                    ],
                    timeout=5,
                )
                vs_path = _decode_process_output(vs_raw).strip()
                if vs_path and (Path(vs_path) / "VC" / "Tools" / "MSVC").exists():
                    toolchains["msvc_buildtools"] = {"installed": True, "path": vs_path}
                    vs_cmake = (
                        Path(vs_path)
                        / "Common7"
                        / "IDE"
                        / "CommonExtensions"
                        / "Microsoft"
                        / "CMake"
                        / "CMake"
                        / "bin"
                        / "cmake.exe"
                    )
                    vs_ninja = (
                        Path(vs_path)
                        / "Common7"
                        / "IDE"
                        / "CommonExtensions"
                        / "Microsoft"
                        / "CMake"
                        / "Ninja"
                        / "ninja.exe"
                    )
                    if not toolchains["cmake"]["installed"] and vs_cmake.exists():
                        toolchains["cmake"] = {"installed": True, "path": str(vs_cmake), "version": "vs_bundled"}
                    if not toolchains["ninja"]["installed"] and vs_ninja.exists():
                        toolchains["ninja"] = {"installed": True, "path": str(vs_ninja), "version": "vs_bundled"}
            except Exception:
                pass

        sdk_root = program_files_x86 / "Windows Kits" / "10" / "Include"
        if sdk_root.exists():
            installed_sdks = sorted(
                [p.name for p in sdk_root.iterdir() if p.is_dir() and p.name.startswith("10.0.")],
                reverse=True,
            )

    missing_for_build: list[str] = []
    if not (toolchains["msvc_cl"]["installed"] or toolchains["msvc_buildtools"]["installed"]):
        missing_for_build.append("msvc_buildtools")
    if not toolchains["cmake"]["installed"]:
        missing_for_build.append("cmake")
    if not toolchains["ninja"]["installed"]:
        missing_for_build.append("ninja")
    if not installed_sdks:
        missing_for_build.append("windows_sdk")
    for cli in ("git", "curl", "tar"):
        if not toolchains[cli]["installed"]:
            missing_for_build.append(cli)

    genesis_bins = {
        "world_dll": (REPO_ROOT / "build" / "world" / "world.dll").is_file(),
        "world_release_exe": (REPO_ROOT / "build" / "world" / "world_release.exe").is_file(),
        "genesis_exe": (REPO_ROOT / "build" / "world_viewer" / "Genesis.exe").is_file(),
        "world_deps_occt": (
            REPO_ROOT / "build" / "world-deps" / "Library" / "include" / "opencascade" / "BRepGProp.hxx"
        ).is_file(),
        "world_deps_chrono": (REPO_ROOT / "build" / "world-deps" / "chrono-src" / ".git").exists(),
        "viewer_deps_wicked": (
            REPO_ROOT / "build" / "viewer-deps" / "wicked" / "WickedEngine" / "WickedEngine.h"
        ).is_file(),
    }

    genesis_native_build_ready = len(missing_for_build) == 0
    genesis_native_ready = (
        genesis_bins["world_dll"]
        and genesis_bins["world_release_exe"]
        and genesis_bins["genesis_exe"]
    )

    python_test_stack = {
        "numpy": _probe_module("numpy"),
        "scipy": _probe_module("scipy"),
        "pytest": _probe_module("pytest"),
    }
    python_test_ready = all(v["installed"] for v in python_test_stack.values())

    report: dict[str, Any] = {
        "platform": platform.platform(),
        "python": sys.version.split()[0],
        "python_test_stack": python_test_stack,
        "toolchains": toolchains,
        "genesis_native": {
            "windows_sdks": installed_sdks,
            "artifacts": genesis_bins,
            "missing_for_build": missing_for_build,
            "build_toolchain_ready": genesis_native_build_ready,
        },
        "summary": {
            "python_test_ready": python_test_ready,
            "genesis_native_build_ready": genesis_native_build_ready,
            "genesis_native_ready": genesis_native_ready,
        },
    }
    print(json.dumps(report, indent=2, ensure_ascii=True))
    return 0 if (genesis_native_ready or genesis_native_build_ready) else 1


if __name__ == "__main__":
    raise SystemExit(main())
