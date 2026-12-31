"""Run with median draw counts on stdin. Uses the Android overlay, no APK."""
from pathlib import Path
import sys, tempfile, subprocess
here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent))
from test_gow2018_r131 import fixture, overlay

with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    overlay(root)
    src = fixture(root).split('int main()')[0] + (here/'lookup.cpp.in').read_text()
    exe = root/'lookup'
    subprocess.run(['g++','-std=c++20','-O3','-I',here.parents[1]/'gpu/shadps4/video_core/renderer_vulkan',
                    '-x','c++','-', '-o',exe], input=src, text=True, check=True)
    subprocess.run([exe], check=True)
