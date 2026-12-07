"""Expose the P4 toolchain, target firmware contract, and portable project root."""

Import("env")

import os
import re
import atexit
from pathlib import Path
import subprocess
import sys

project_dir = env.subst("$PROJECT_DIR")
# Keep exact per-environment SDK compilation contexts available to host checks.
env.Replace(COMPILATIONDB_INCLUDE_TOOLCHAIN=True,
            COMPILATIONDB_PATH=os.path.join(env.subst("$BUILD_DIR"), "platformio_compile_commands.json"))
env["ENV"]["PET_P4_PROJECT_DIR"] = project_dir
env["ENV"]["PET_P4_CHIP_FAMILY"] = env.GetProjectOption("custom_p4_chip_family", "v1")
env["ENV"]["PET_P4_PROJECT_VER_OVERRIDE"] = env.GetProjectOption(
    "custom_p4_project_version", "0.7.57-p4"
)
env["ENV"]["PET_P4_UART_BAUD_OVERRIDE"] = env.GetProjectOption(
    "custom_p4_uart_baud", "4000000"
)

# Expose pinned WAMR source tree for hachi_wamr component.
wamr_root = os.environ.get("WAMR_ROOT", "")
if not wamr_root:
    default_wamr = os.path.join(
        project_dir, ".pio", "wamr-cache",
        "wasm-micro-runtime-47c7c85ac21f240a878026af603e032065d183fb"
    )
    if os.path.isdir(default_wamr):
        wamr_root = default_wamr
if wamr_root:
    os.environ["WAMR_ROOT"] = wamr_root
    env["ENV"]["WAMR_ROOT"] = wamr_root

toolchain_dir = env.PioPlatform().get_package_dir("toolchain-riscv32-esp")
mirui_stack_archive = ""
if os.environ.get("PET_P4_MIRUI_STACK", env.GetProjectOption("custom_p4_mirui_stack", "0")) == "1":
    mirui_stack_archive = os.environ.get("PET_P4_MIRUI_STACK_ARCHIVE", "")
    if not mirui_stack_archive:
        suffix = ".exe" if os.name == "nt" else ""
        archive_tool = f"riscv32-esp-elf-ar{suffix}"
        if toolchain_dir:
            archive_tool = os.path.join(toolchain_dir, "bin", archive_tool)
        cache = os.environ.get("PETUI_MIRUI_CACHE") or os.path.join(env.subst("$PROJECT_BUILD_DIR"), "mirui-stack")
        mirui_env = dict(os.environ)
        mirui_env.setdefault("PETUI_MIRUI_TOOLCHAIN", "stable")
        mirui_stack_archive = subprocess.check_output(
            [sys.executable, os.path.join(project_dir, "native/sprite-stack/build.py"),
             "--ensure", cache, "--archive-tool", archive_tool],
            text=True, cwd=project_dir, env=mirui_env,
        ).strip()
if mirui_stack_archive:
    if not os.path.isabs(mirui_stack_archive) or not os.path.isfile(mirui_stack_archive):
        raise RuntimeError("PET_P4_MIRUI_STACK_ARCHIVE must point to the built RISC-V archive")
    env.AppendUnique(CPPDEFINES=[("HACHI_STACK_ENABLED", 1)])
os.environ["PET_P4_MIRUI_STACK_ARCHIVE"] = mirui_stack_archive
env["ENV"]["PET_P4_MIRUI_STACK_ARCHIVE"] = mirui_stack_archive


def normalize_component_lock(source, target, env):
    """Restore only this project's local component source paths, not versions."""
    lock_name = "dependencies.v3.lock" if env.GetProjectOption("custom_p4_chip_family", "v1") == "v3" else "dependencies.lock"
    lock_path = os.path.join(project_dir, lock_name)
    if not os.path.isfile(lock_path):
        return
    with open(lock_path, "r", encoding="utf-8") as lock_file:
        current = lock_file.read()
    portable_root = "$PET_P4_PROJECT_DIR"
    prefix=project_dir.replace("\\","/").rstrip("/")+"/components/"
    def portable_path(match):
        value=match.group(2).strip()
        if len(value)>1 and value[0]==value[-1] and value[0] in ("'",'"'):
            value=value[1:-1]
        value=value.replace("\\","/")
        if not value.startswith(prefix):return match.group(0)
        component=value[len(prefix):]
        if not component or component in (".","..") or "/" in component or not os.path.isdir(os.path.join(project_dir,"components",component)):
            raise RuntimeError("Unexpected project-local component dependency path")
        return match.group(1)+portable_root+"/components/"+component
    normalized=re.sub(r"(?m)^([ \t]+path:[ \t]+)([^\r\n]+)$",portable_path,current)
    if normalized != current:
        with open(lock_path, "w", encoding="utf-8", newline="\n") as lock_file:
            lock_file.write(normalized)


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", normalize_component_lock)
# ESP-IDF also rewrites the lock when an incremental build decides the binary
# is already up to date; its .bin post-action is then skipped. Restore generated
# local paths at graceful SCons exit as well. Idempotent, and versions/hashes stay
# unchanged. Interrupted/abrupt exits still require the normal source hash gate.
atexit.register(normalize_component_lock,None,None,env)

toolchain_dir = env.PioPlatform().get_package_dir("toolchain-riscv32-esp")
if toolchain_dir:
    candidates = [
        os.path.join(toolchain_dir, "bin"),
        os.path.join(toolchain_dir, "riscv32-esp-elf", "bin"),
    ]
    for candidate in candidates:
        if os.path.isdir(candidate):
            env.PrependENVPath("PATH", candidate)
            break
