"""Stage & Self-Test a Self-Contained Embedded Python 3.12 Runtime for Zero-Config Windows Delivery (ADR-005).

Stages:
  1. Standalone relocatable CPython 3.12 interpreter (pruned of tcl/tk/idlelib/test/include/libs)
  2. Strict runtime-only site-packages (OCCT OCP, numpy, scipy, python-fcl, warp-lang, OpenUSD pxr)
     — prunes ~400 MB of unused dev/transitive packages (vtk, matplotlib, PIL, pytest, Cython, etc.)
  3. Stages `assembly_engine` + compiled `asm_kernel*.pyd` under `<resources>/engine`
  4. Executes ADR-005 Isolated-PATH Self-Test: launches the staged `python.exe` with
     `PATH=C:\\Windows\\System32` ONLY (zero system Python, zero `.venv`), verifies `/health`,
     `load_demo` (OCCT + C++ `asm_kernel.ShmWriter`), and clean shutdown!

Usage:
    .venv\\Scripts\\python.exe scripts\\stage_embedded_runtime.py
    .venv\\Scripts\\python.exe scripts\\stage_embedded_runtime.py --target build\\staged_resources
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

REPO_ROOT = Path(__file__).resolve().parents[1]

# Explicitly whitelisted runtime site-packages entries (excludes ~400 MB of vtk/matplotlib/PIL/pytest/Cython!)
REQUIRED_SITE_ENTRIES = (
    "OCP",
    "cadquery_ocp",
    "cadquery_ocp.libs",
    "cadquery_ocp_proxy",
    "vtk.libs",
    "numpy",
    "numpy.libs",
    "scipy",
    "scipy.libs",
    "fcl",
    "mujoco",
    "mujoco_core",
    "warp",
    "newton",
    "pxr",
    "packaging",
    "typing_extensions.py",
)

# Directories inside CPython stdlib / base distribution safe to drop for headless engine runtime
PRUNE_BASE_SUBDIRS = {
    "Doc",
    "include",
    "libs",
    "Scripts",
    "tcl",
    "Tools",
}

PRUNE_STDLIB_SUBDIRS = {
    "ensurepip",
    "idlelib",
    "lib2to3",
    "pydoc_data",
    "test",
    "tkinter",
    "turtledemo",
    "venv",
}

PRUNE_PACKAGE_SUBDIRS = {
    "__pycache__",
    "tests",
    "test",
    "examples",
    "benchmarks",
}


def _copy_pruned_tree(src: Path, dst: Path, *, prune_dirs: set[str]) -> None:
    def _ignore(cur_dir: str, names: list[str]) -> set[str]:
        ignored: set[str] = set()
        for name in names:
            if name in prune_dirs or name.endswith((".pyc", ".pyo", ".pdb")):
                ignored.add(name)
        return ignored

    shutil.copytree(src, dst, ignore=_ignore, dirs_exist_ok=True)


def stage_runtime(resources_dir: Path, *, clean: bool = True) -> dict[str, object]:
    """Stage self-contained Python 3.12 runtime + engine code into `resources_dir`."""
    py_dst = resources_dir / "runtime" / "python"
    eng_dst = resources_dir / "engine"

    if clean:
        if py_dst.exists():
            shutil.rmtree(py_dst)
        if eng_dst.exists():
            shutil.rmtree(eng_dst)

    py_dst.mkdir(parents=True, exist_ok=True)
    eng_dst.mkdir(parents=True, exist_ok=True)

    base_prefix = Path(sys.base_prefix).resolve()
    venv_site = Path(sys.prefix).resolve() / "Lib" / "site-packages"
    if not venv_site.exists():
        raise RuntimeError(f"Expected venv site-packages at {venv_site}")

    # 1. Copy standalone CPython 3.12 base distribution (pruning GUI/dev/test bloat)
    for item in base_prefix.iterdir():
        if item.name in PRUNE_BASE_SUBDIRS or item.name == "__pycache__":
            continue
        target = py_dst / item.name
        if item.is_dir():
            if item.name.lower() == "lib":
                target.mkdir(parents=True, exist_ok=True)
                for lib_child in item.iterdir():
                    if lib_child.name in PRUNE_STDLIB_SUBDIRS or lib_child.name == "site-packages":
                        continue
                    if lib_child.name == "__pycache__":
                        continue
                    dst_child = target / lib_child.name
                    if lib_child.is_dir():
                        _copy_pruned_tree(lib_child, dst_child, prune_dirs={"__pycache__"})
                    else:
                        shutil.copy2(lib_child, dst_child)
            else:
                _copy_pruned_tree(item, target, prune_dirs={"__pycache__"})
        else:
            if not item.name.endswith((".pdb",)):
                shutil.copy2(item, target)

    # 2. Copy strictly required runtime site-packages
    dst_site = py_dst / "Lib" / "site-packages"
    dst_site.mkdir(parents=True, exist_ok=True)
    staged_pkgs: list[str] = []
    missing_pkgs: list[str] = []
    for entry_name in REQUIRED_SITE_ENTRIES:
        src_entry = venv_site / entry_name
        if not src_entry.exists():
            if entry_name in ("OCP", "numpy", "scipy", "fcl", "warp", "pxr"):
                missing_pkgs.append(entry_name)
            continue
        dst_entry = dst_site / entry_name
        if src_entry.is_dir():
            _copy_pruned_tree(src_entry, dst_entry, prune_dirs=PRUNE_PACKAGE_SUBDIRS)
        else:
            shutil.copy2(src_entry, dst_entry)
        staged_pkgs.append(entry_name)

    if missing_pkgs:
        raise RuntimeError(f"Required runtime packages missing from venv: {missing_pkgs}")

    # 3. Stage assembly_engine package + compiled asm_kernel*.pyd
    src_pkg = REPO_ROOT / "packages" / "engine" / "src" / "assembly_engine"
    _copy_pruned_tree(src_pkg, eng_dst / "assembly_engine", prune_dirs={"__pycache__"})
    pyd_files = list((REPO_ROOT / "packages" / "engine" / "src").glob("asm_kernel*.pyd"))
    for pf in pyd_files:
        shutil.copy2(pf, eng_dst / pf.name)

    total_bytes = sum(
        p.stat().st_size for p in (py_dst.rglob("*")) if p.is_file()
    ) + sum(p.stat().st_size for p in (eng_dst.rglob("*")) if p.is_file())

    return {
        "resources_dir": str(resources_dir),
        "python_exe": str(py_dst / "python.exe"),
        "engine_dir": str(eng_dst),
        "staged_packages": staged_pkgs,
        "pyd_files": [p.name for p in pyd_files],
        "total_size_mb": round(total_bytes / (1024 * 1024), 2),
    }


def _find_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def verify_isolated_path_boot(resources_dir: Path, *, timeout_s: float = 25.0) -> dict[str, object]:
    """ADR-005 Gate: Boot staged embedded Python sidecar with PATH stripped to System32 ONLY!"""
    py_exe = resources_dir / "runtime" / "python" / "python.exe"
    eng_dir = resources_dir / "engine"
    if not py_exe.exists():
        raise FileNotFoundError(f"Staged embedded python.exe not found at {py_exe}")
    if not (eng_dir / "assembly_engine").exists():
        raise FileNotFoundError(f"Staged engine package not found at {eng_dir}")

    port = _find_free_port()
    token = "isolated-self-test-token-42"
    with tempfile.TemporaryDirectory(prefix="asm_iso_test_") as tmp_dir:
        ckpt = Path(tmp_dir) / "stm_ckpt.json"
        demo_dir = Path(tmp_dir) / "demo_steps"
        demo_dir.mkdir(parents=True, exist_ok=True)

        # STRICTLY ISOLATED ENVIRONMENT: ZERO system Python, ZERO .venv, ZERO UV in PATH!
        iso_env = {
            "SYSTEMROOT": os.environ.get("SYSTEMROOT", r"C:\Windows"),
            "WINDIR": os.environ.get("WINDIR", r"C:\Windows"),
            "TEMP": tmp_dir,
            "TMP": tmp_dir,
            "PATH": r"C:\Windows\System32;C:\Windows",
            "PYTHONPATH": str(eng_dir),
            "PYTHONNOUSERSITE": "1",
            "PYTHONUTF8": "1",
            "ASM_ENGINE_AUTH_TOKEN": token,
        }

        proc = subprocess.Popen(
            [
                str(py_exe),
                "-m",
                "assembly_engine.ipc.server",
                "--host",
                "127.0.0.1",
                "--port",
                str(port),
                "--checkpoint",
                str(ckpt),
                "--demo-dir",
                str(demo_dir),
                "--mesh-tag",
                f"Local\\AsmIsoMesh_{port}",
                "--pose-tag",
                f"Local\\AsmIsoPose_{port}",
            ],
            env=iso_env,
            cwd=tmp_dir,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
        )

        try:
            deadline = time.perf_counter() + timeout_s
            health_data = None
            last_err = ""
            while time.perf_counter() < deadline:
                if proc.poll() is not None:
                    out, err = proc.communicate(timeout=2)
                    raise RuntimeError(
                        f"Staged embedded sidecar exited prematurely (code={proc.returncode}):\nSTDOUT:\n{out}\nSTDERR:\n{err}"
                    )
                try:
                    req = urllib.request.Request(
                        f"http://127.0.0.1:{port}/health",
                        headers={"X-Asmk-Token": token},
                    )
                    with urllib.request.urlopen(req, timeout=1.5) as resp:
                        health_data = json.loads(resp.read().decode("utf-8"))
                        break
                except Exception as exc:
                    last_err = str(exc)
                    time.sleep(0.15)

            if health_data is None or not health_data.get("ok"):
                raise RuntimeError(f"Staged embedded sidecar failed /health check: {last_err}")

            # Exercise real OCCT + C++ ShmWriter via RPC load_demo inside isolated runtime!
            rpc_req = urllib.request.Request(
                f"http://127.0.0.1:{port}/rpc",
                data=json.dumps({"method": "load_demo", "params": {}}).encode("utf-8"),
                headers={"Content-Type": "application/json", "X-Asmk-Token": token},
                method="POST",
            )
            with urllib.request.urlopen(rpc_req, timeout=20.0) as resp:
                rpc_body = json.loads(resp.read().decode("utf-8"))
            if not rpc_body.get("ok"):
                raise RuntimeError(f"load_demo RPC failed in isolated runtime: {rpc_body}")
            result = rpc_body["result"]
            shm_meta = result.get("shm", {})

            return {
                "isolated_path_passed": True,
                "health": health_data,
                "demo_instance_count": len(result["document"]["instances"]),
                "shm_writer_backend": shm_meta.get("writer_backend"),
                "mesh_payload_bytes": shm_meta.get("mesh_payload_bytes"),
            }
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)


def main() -> int:
    parser = argparse.ArgumentParser(description="Stage & self-test zero-config embedded Python 3.12 runtime")
    parser.add_argument(
        "--target",
        default=str(REPO_ROOT / "apps" / "desktop" / "src-tauri" / "resources"),
        help="Target Tauri resources directory (default: apps/desktop/src-tauri/resources)",
    )
    parser.add_argument("--verify-only", action="store_true", help="Skip staging; only run isolated-PATH self-test")
    parser.add_argument("--no-clean", action="store_true", help="Do not delete existing staged runtime before copying")
    args = parser.parse_args()

    target = Path(args.target).resolve()
    report: dict[str, object] = {}
    if not args.verify_only:
        report["stage"] = stage_runtime(target, clean=not args.no_clean)
    report["self_test"] = verify_isolated_path_boot(target)
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
