"""Environment & Toolchain Readiness Doctor for Assembly Engine Client (Dev Mode + Native Release Build).

Usage:
    .venv\\Scripts\\python.exe scripts\\check_env.py
"""

from __future__ import annotations

import importlib
import json
import platform
import shutil
import subprocess
import sys
from typing import Any


def _probe_cmd(name: str, version_arg: str = "--version") -> dict[str, Any]:
    path = shutil.which(name)
    if not path:
        return {"installed": False, "path": None, "version": None}
    try:
        out = subprocess.check_output([path, version_arg], stderr=subprocess.STDOUT, text=True, timeout=5)
        first_line = out.strip().splitlines()[0] if out.strip() else ""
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
    report: dict[str, Any] = {
        "platform": platform.platform(),
        "python": sys.version.split()[0],
        "runtime_stack": {
            "occt_ocp": _probe_module("OCP.BRepPrimAPI"),
            "numpy": _probe_module("numpy"),
            "scipy": _probe_module("scipy"),
            "python_fcl": _probe_module("fcl"),
            "mujoco": _probe_module("mujoco"),
            "warp_lang": _probe_module("warp"),
            "newton": _probe_module("newton"),
            "openusd_pxr": _probe_module("pxr.Usd"),
            "asm_kernel_cpp": _probe_module("asm_kernel"),
        },
        "gpu": {"cuda_available": False, "device": "cpu"},
        "toolchains": {
            "node": _probe_cmd("node"),
            "npm": _probe_cmd("npm"),
            "cargo": _probe_cmd("cargo"),
            "rustc": _probe_cmd("rustc"),
            "cmake": _probe_cmd("cmake"),
            "ninja": _probe_cmd("ninja"),
            "msvc_cl": _probe_cmd("cl", "/?"),
            "vcpkg": _probe_cmd("vcpkg", "version"),
        },
    }

    try:
        import warp as wp

        wp.init()
        if wp.is_cuda_available():
            dev = wp.get_device("cuda:0")
            report["gpu"] = {
                "cuda_available": True,
                "device": f"cuda:0 ({dev.name})",
                "arch": getattr(dev, "arch", None),
            }
    except Exception as exc:
        report["gpu"]["error"] = str(exc)

    # Also probe VS 2022 Build Tools (including bundled cmake & ninja auto-used by build_native.ps1!)
    from pathlib import Path
    vswhere = Path(r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe")
    vs_buildtools_found = False
    if vswhere.exists():
        try:
            vs_path = subprocess.check_output(
                [str(vswhere), "-products", "*", "-property", "installationPath"],
                text=True,
                timeout=5,
            ).strip()
            if vs_path and (Path(vs_path) / "VC" / "Tools" / "MSVC").exists():
                vs_buildtools_found = True
                report["toolchains"]["msvc_buildtools"] = {"installed": True, "path": vs_path}
                vs_cmake = Path(vs_path) / "Common7" / "IDE" / "CommonExtensions" / "Microsoft" / "CMake" / "CMake" / "bin" / "cmake.exe"
                vs_ninja = Path(vs_path) / "Common7" / "IDE" / "CommonExtensions" / "Microsoft" / "CMake" / "Ninja" / "ninja.exe"
                if not report["toolchains"]["cmake"]["installed"] and vs_cmake.exists():
                    report["toolchains"]["cmake"] = {"installed": True, "path": str(vs_cmake), "version": "vs_bundled"}
                if not report["toolchains"]["ninja"]["installed"] and vs_ninja.exists():
                    report["toolchains"]["ninja"] = {"installed": True, "path": str(vs_ninja), "version": "vs_bundled"}
        except Exception:
            pass

    dev_ready = all(
        report["runtime_stack"][k]["installed"]
        for k in ("occt_ocp", "numpy", "scipy", "python_fcl", "mujoco", "warp_lang", "newton", "openusd_pxr")
    ) and report["toolchains"]["node"]["installed"]

    missing_native_cpp: list[str] = []
    if not report["toolchains"]["cmake"]["installed"]:
        missing_native_cpp.append("cmake")
    if not report["toolchains"]["ninja"]["installed"]:
        missing_native_cpp.append("ninja")
    if not (report["toolchains"]["msvc_cl"]["installed"] or vs_buildtools_found):
        missing_native_cpp.append("msvc_buildtools")

    native_cpp_ready = len(missing_native_cpp) == 0
    tauri_release_ready = (
        report["toolchains"]["cargo"]["installed"]
        or (Path.home() / ".cargo" / "bin" / "cargo.exe").exists()
    )

    report["summary"] = {
        "local_dev_workbench_ready": dev_ready,
        "native_cpp_asm_kernel_build_ready": native_cpp_ready,
        "missing_for_native_cpp_build": missing_native_cpp,
        "tauri_v2_installer_build_ready": tauri_release_ready,
    }
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0 if dev_ready else 1


if __name__ == "__main__":
    raise SystemExit(main())
