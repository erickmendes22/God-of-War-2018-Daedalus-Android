"""Exercise the Android affinity code on a Linux host with CPUs 0 through 7."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r"""
#include "gpu/shim/gow3_copy.h"
#include <atomic>
#include <cassert>
#include <barrier>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <sched.h>
#include <cstdint>
extern "C" {std::uint64_t runtime_disabled_optimizations=0;void init();}
#ifndef HOST_CPUS
#define HOST_CPUS 8
#define PIN_CPU 6
#define POOL_CPUS 6
#endif
int main(int argc, char** argv){
 cpu_set_t m{};for(int i=0;i<HOST_CPUS;i++)CPU_SET(i,&m);assert(!sched_setaffinity(0,sizeof(m),&m));
 init();
 auto count=atoi(getenv("GOW3_COPY_THREADS"));
 assert(argc==2 && count==atoi(argv[1]));
 std::barrier gate(count+1);
 std::atomic<int> finished{};
 std::jthread producer([&]{
 cpu_set_t pin{};CPU_SET(PIN_CPU,&pin);assert(!sched_setaffinity(0,sizeof(pin),&pin));
 for(int i=0;i<count;i++)Gow3Copy::Async([&]{
 cpu_set_t w{};assert(!sched_getaffinity(0,sizeof(w),&w));
 assert(CPU_COUNT(&w)==POOL_CPUS);
 for(int cpu=0;cpu<POOL_CPUS;cpu++) assert(CPU_ISSET(cpu,&w));
 gate.arrive_and_wait();++finished;});
 gate.arrive_and_wait();
 Gow3Copy::AfterCopies([&]{assert(finished==count);++finished;});
 Gow3Copy::WaitAsync();assert(finished==count+1);assert(sched_getcpu()==PIN_CPU);
 });
}
"""


class CopyIsolation(unittest.TestCase):
    @unittest.skipUnless(hasattr(os, "sched_getaffinity") and
                         set(range(8)) <= os.sched_getaffinity(0) and
                         shutil.which("gcc") and shutil.which("g++"),
                         "requires CPUs 0-7 and GCC with C++20")
    def test_pinned_creator(self):
        source = (ROOT / "src/probe.c").read_text()
        start = source.index("static void setup_affinity79")
        setup = source[start:source.index("#endif", start)]
        setup = setup.replace("sysconf(_SC_NPROCESSORS_CONF)", "8").replace(
            '"/sys/devices/system/cpu"', '"."')
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "setup.c").write_text(
                "#define _GNU_SOURCE\n#include <stdio.h>\n#include <stdlib.h>\n"
                "#include <sched.h>\n#include <errno.h>\n"
                '#include <unistd.h>\n#include "gow241_android.h"\n' + setup +
                "\nvoid init(void){setup_affinity79();}\n")
            (tmp / "common").mkdir()
            (tmp / "common/thread.h").write_text(
                "namespace Common {inline void SetCurrentThreadName(const char*){}}")
            (tmp / "pool.cpp").write_text(HARNESS)
            subprocess.run(["gcc", "-I", ROOT / "src", "-c", "setup.c"], cwd=tmp, check=True)
            subprocess.run(["g++", "-std=c++20", "-pthread", "-D__ANDROID__",
                            "-I.", "-I", ROOT, ROOT / "gpu/shim/gow3_copy.cpp",
                            "setup.o", "pool.cpp", "-o", "pool"], cwd=tmp, check=True)
            for profile in "12345":
                env = dict(os.environ, GOW3_AFFINITY_PROFILE=profile)
                env.pop("GOW3_COPY_THREADS", None)
                for expected in ("2", "1"):
                    if expected == "1":
                        env["GOW3_COPY_THREADS"] = "1"
                    with self.subTest(profile=profile, count=expected):
                        subprocess.run(["./pool", expected], cwd=tmp, env=env,
                                       check=True, timeout=10)
