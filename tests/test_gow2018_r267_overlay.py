"""Ensure Android's ordered native overlays still apply to the R267 sources."""
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
RENDERER = "gpu/shadps4/video_core/renderer_vulkan/"
SOURCES = [
    RENDERER + "vk_temporal_upscaler.cpp",
    RENDERER + "vk_temporal_upscaler.h",
    RENDERER + "gow129_gsr.inc",
    RENDERER + "gow129_record.inc",
    RENDERER + "gow208_zerofg.h",
    RENDERER + "gow211_pacing.h",
    RENDERER + "gow267_gsr.inc",
    RENDERER + "gow267_record.inc",
    "gpu/CMakeLists.txt",
    "gpu/shadps4/video_core/host_shaders/gsr2/sgsr2_upscale.comp",
    "gpu/shadps4/video_core/host_shaders/gsr2/sgsr2_observation.comp",
]


class R267AndroidOverlays(unittest.TestCase):
    def test_ordered_native_overlays(self):
        build = (ROOT / "tools/android/bionic/build_gpu.sh").read_text()
        patches = list(dict.fromkeys(re.findall(
            r"\b\w+=(tools/android/bionic/[^\s;\"']+\.patch)", build)))
        self.assertIn("tools/android/bionic/gow2018-r234.patch", patches)
        self.assertIn("tools/android/bionic/gow2018-r252.patch", patches)
        with tempfile.TemporaryDirectory() as tmp:
            for path in SOURCES:
                target = pathlib.Path(tmp) / path
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / path, target)
            for path in patches:
                args = ["git", "apply"]
                if path.endswith("parallel.patch"):
                    args.append("--recount")
                args.extend("--include=" + source for source in SOURCES)
                args.append(str(ROOT / path))
                result = subprocess.run(args, cwd=tmp, capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, path + "\n" + result.stderr)


if __name__ == "__main__":
    unittest.main()
