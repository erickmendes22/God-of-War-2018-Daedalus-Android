"""Exercise renderer selection, including upgrades from manual R41/R42 groups."""
import itertools
import pathlib
import subprocess
import tempfile
import unittest


class Experiments(unittest.TestCase):
    def test_selection(self):
        root = pathlib.Path(__file__).resolve().parents[1]
        source = (root / "tools/android/bionic/run-bionic.sh").read_text()
        section = source[source.index("export GOW3_READBACK_LINEAR="):
                         source.index("export GOW2018_FILTER_GEOMETRY=")]
        timing = source[source.index("export GOW3_DIRECT_MEMORY_ACCESS="):
                        source.index("export GOW3_COPY_GPU_BUFFERS=")]
        script = """set -eu
runtime=$1
GOW3_UBO=2
chip=0x43030b00
GOW138_RAM_PROFILE=8
shift
action=$1
shift
setting() {
  case "$1" in
    gow2018_readback_mode) echo "$mode" ;;
    gow2018_test_pipe) echo "$pipe" ;;
    gow2018_material_vrs) echo "$vrs" ;;
    gow2018_gpu_timing) echo "$profile" ;;
    gow2018_dma) [ "$legacy" = missing ] || echo "$legacy" ;;
    gow2018_light_mask) echo "$old" ;;
    *) echo 1 ;;
  esac
}
while read mode pipe vrs profile use_tu old legacy; do
LD_LIBRARY_PATH=$runtime/lib
""" + section + timing + """
[ "$GOW3_AFFINITY_PROFILE" = 5 ] && [ "$GOW155_STAGING" = 1 ] || exit 1
echo "result ${LD_LIBRARY_PATH%%:*} $GOW2018_CONST1K $GOW2018_UPLOAD $GOW2018_BATCH4 $GOW3_DRAW_PIPE $GOW2018_LABELS $GOW2018_IB $GOW2018_URGENT $GOW3_READBACKS $GOW3_READBACK_LINEAR $GOW2018_ASYNC_FAULT $GOW2018_PREFETCH $GOW2018_BALANCED $GOW2018_LIGHT_MASK $GOW2018_HDR_PIPELINE $GOW2018_MATERIAL_VRS $GOW3_GPU_PROFILE $GOW3_DIRECT_MEMORY_ACCESS"
done
"""
        with tempfile.TemporaryDirectory() as temp:
            variant = pathlib.Path(temp) / "parallel"
            variant.mkdir()
            (variant / "libgow3gpu.so").touch()
            cases = list(itertools.product((0, 1, 2, 3, 4, 5, 9), (0, 1), (0, 1),
                                           (0, 1), (0, 1), (0, 1, 3, 14, 15), (0, 1, "missing")))
            for action in ("game", "precompile", "vulkan"):
                out = subprocess.check_output(["sh", "-c", script, "test", temp, action],
                                              text=True, input="".join(" ".join(map(str, c))+"\n" for c in cases))
                results = [x.split()[1:] for x in out.splitlines() if x.startswith("result ")]
                self.assertEqual(len(results), len(cases))
                for case, result in zip(cases, results):
                    mode, pipe, vrs, profile, tu, old, legacy = case
                    b = 0  # obsolete manual modes cannot change the Android HDR path
                    game = int(action == "game")
                    expected = [0, 0, 0, 1, game*(1-b), game, 0, b, 0, b, b, b, 1-b, 1-b, 0, game*profile, 0]
                    self.assertEqual(result, [str(variant), *map(str, expected)], case)

    def test_turnip_uses_driver_depth_default(self):
        source = (pathlib.Path(__file__).resolve().parents[1] / "tools/android/bionic/run-bionic.sh").read_text()
        self.assertNotIn("setting gow2018_depth_fix", source)
        self.assertNotIn("nolrz", source)

    def test_lighting_matrix(self):
        root = pathlib.Path(__file__).resolve().parents[1]
        source = (root / "tools/android/bionic/run-bionic.sh").read_text()
        def section(start, stop):
            pos = source.index(start)
            return source[pos:source.index(stop, pos)]
        script = "\n".join([
            "set -eu", "action=$1", "GOW3_CONFIG=$2", "identity=base",
            section("setting() {", "unset GOW208_ZEROFG"),
            section('    identity="$identity-gow131', '    if [ -f "${base:-}/scripts/gow_r73.py"'),
            section("export GOW3_READBACK_LINEAR=", "export GOW2018_CONST1K="),
            section("export GOW3_DIRECT_MEMORY_ACCESS=", "echo \"GOW259"),
            'echo "$GOW3_READBACKS $GOW2018_ASYNC_FAULT $GOW3_DIRECT_MEMORY_ACCESS $GOW2018_LIGHT_MASK $GOW2018_HDR_PIPELINE $identity"'
        ])
        with tempfile.TemporaryDirectory() as tmp:
            cfg = pathlib.Path(tmp) / "gow3.ini"
            for action, p, a, d in itertools.product(("game", "precompile", "vulkan"), (0,1), (0,1), (0,1)):
                cfg.write_text(f"gow259_precise={p}\ngow259_async={a}\ngow259_dma={d}\n")
                actual = subprocess.check_output(["sh", "-c", script, "test", action, str(cfg)], text=True)
                mode = (2 if p else a) if action == "game" else 0
                dma = d if action != "vulkan" else 0
                async_fault = a if action == "game" else 0
                hdr = int(mode == 0)
                identity = "base-gow131-ubo2" + ("-dma259" if dma else "")
                self.assertEqual(actual.strip(), f"{mode} {async_fault} {dma} {hdr} {hdr} {identity}")
