"""Run with python tests/framegen/run.py. Needs g++, a JDK and ANDROID_HOME or VULKAN_HEADERS."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = here.parents[1]
renderer = root / "app/src/main/cpp/winlator/renderer"
composer = renderer / "effectcomposer"
java = root / "app/src/main/java/com/winlator/cmod/widget"
source = (composer / "effect_composer.cpp").read_text()
motion = (composer / "npu_frame_interpolator.cpp").read_text()
stats = (renderer / "presentation_stats.hpp").read_text()


def section(text, start, end):
    return text[text.index(start):text.index(end, text.index(start))]


def run(*args):
    subprocess.run(list(map(str, args)), check=True)


with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    sdk = Path(os.environ.get("ANDROID_HOME", Path.home() / "AppData/Local/Android/Sdk"))
    folders = list(sdk.glob("ndk/29.*/toolchains/llvm/prebuilt/*/sysroot/usr/include"))
    include = Path(os.getenv("VULKAN_HEADERS", folders[0] if folders else "/usr/include"))
    for folder in ("vulkan", "vk_video"):
        if (include / folder).is_dir():
            shutil.copytree(include / folder, out / folder)
    # Use production method bodies with host stubs for Vulkan and Android.
    (out / "composer.inc").write_text("\n".join([
        section(source, "bool EffectComposer::vulkanInterpolate", "bool EffectComposer::generateFrame"),
        section(source, "bool EffectComposer::submitRecorded", "VkResult EffectComposer::createComposerTexture"),
        section(source, "bool EffectComposer::apply", "void EffectComposer::init()"),
    ]).replace("EffectComposer::", "").replace("std::lock_guard<std::mutex> lock(executionMutex);", ""))
    (out / "motion.inc").write_text(section(motion, "void NPUFrameInterpolator::extractLumaSlice",
        "bool NPUFrameInterpolator::interpolate(").replace("NPUFrameInterpolator::", "").replace("std::clamp", "clip"))
    (out / "stats.inc").write_text(stats[stats.index("struct PresentationStats"):].replace(
        "std::lock_guard<std::mutex> lock(mutex);", "").replace("std::mutex mutex;", ""))
    for name in ("motion", "fences", "presentation"):
        exe = out / (name + (".exe" if os.name == "nt" else ""))
        run(os.getenv("CXX", "g++"), "-std=c++14", "-O2", "-U__ARM_NEON", "-U__ARM_NEON__",
            "-I", out, here / (name + ".cpp"), "-o", exe)
        run(exe)
    run("javac", "-d", out, java / "FrameRateText.java", here / "FrameRateTest.java")
    run("java", "-ea", "-cp", out, "com.winlator.cmod.widget.FrameRateTest")
