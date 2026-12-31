"""Run the launch probe and Android affinity workers against synthetic CPU layouts."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PROBE = r"""
#define _GNU_SOURCE
#include <errno.h>
#include <sched.h>
#include <unistd.h>
#include <assert.h>
#include "src/gow241_android.h"
static cpu_set_t current;
static int get_mask(int tid, size_t n, cpu_set_t *out) {
    (void)tid; (void)n; *out=current; return 0;
}
static int set_mask(int tid, size_t n, const cpu_set_t *in) {
    (void)tid; (void)n; current=*in;
    CPU_CLR(0,&current); CPU_CLR(1,&current);
    return 0;
}
#define sched_getaffinity get_mask
#define sched_setaffinity set_mask
"""
MAIN = r"""
int main(void) {
    for(int i=2;i<8;i++) CPU_SET(i,&current);
    setenv("GOW3_AFFINITY_PROFILE","5",1);
    setup_affinity79();
    Gow241Plan p=gow241_read();
    for(int i=0;i<8;i++) assert(!!CPU_ISSET(i,&current)==!!(p.pool & 0xfc & (1u<<i)));
    puts(getenv("GOW241_PLAN"));
}
"""
WORKER = r"""
#include <sched.h>
#include <unistd.h>
#include <cassert>
static cpu_set_t current;
static int writes;
static int get_mask(int,size_t,cpu_set_t *out){*out=current;return 0;}
static int set_mask(int,size_t,const cpu_set_t *in){current=*in;++writes;return 0;}
#define __ANDROID__ 1
#define sched_getaffinity get_mask
#define sched_setaffinity set_mask
#include "gpu/shadps4/video_core/renderer_vulkan/gow3_affinity.h"
using namespace Gow3Affinity;
void check(unsigned mask){
    for(int i=0;i<32;i++) assert(!!CPU_ISSET(i,&current)==!!(mask&(1u<<i)));
}
int main(int argc,char** argv){
    assert(argc==2);
    setenv("GOW3_AFFINITY_PROFILE","5",1);
    setenv("GOW241_PLAN",argv[1],1);
    Gow241Plan p{};
    assert(sscanf(argv[1],"%x/%x/%x",&p.draw,&p.gpu,&p.pool)==3);
    Apply(Worker::DrawRec); check(p.draw);
    Apply(Worker::VkRecorder); check(p.pool);
    Apply(Worker::GpuComm); check(p.gpu);
    AuditRetry retry{};
    CPU_ZERO(&current); CPU_SET(__builtin_ctz(p.draw),&current);
    Audit(gettid(),"gpu",0,false,retry); check(p.gpu);
    if (__builtin_popcount(p.gpu)>1) {
        CPU_ZERO(&current); CPU_SET(__builtin_ctz(p.gpu),&current);
        writes=0;
        Audit(gettid(),"gpu",0,false,retry); check(p.gpu);
        CPU_ZERO(&current); CPU_SET(__builtin_ctz(p.gpu),&current);
        for(int i=0;i<31;i++) Audit(gettid(),"gpu",0,false,retry);
        assert(writes==1);
        Audit(gettid(),"gpu",0,false,retry); check(p.gpu);
    }
    Audit(12345678,"general",0,false,retry);
    if (!(p.gpu & p.pool)) check(p.pool);
}
"""


class Topology(unittest.TestCase):
    def test_launch_and_workers(self):
        source = (ROOT / "src/probe.c").read_text()
        start = source.index("static void setup_affinity79")
        setup = source[start:source.index("#endif", start)]
        setup = setup.replace("sysconf(_SC_NPROCESSORS_CONF)", "8").replace(
            '"/sys/devices/system/cpu"', '"."')
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for compiler, name, code in [
                (["gcc"], "probe.c", PROBE + setup + MAIN),
                (["g++", "-std=c++20", "-pthread"], "worker.cpp", WORKER)
            ]:
                (root / name).write_text(code)
                subprocess.run(compiler + ["-I", ROOT, "-Wall", "-Wextra", "-Werror",
                                           name, "-o", Path(name).stem], cwd=root, check=True)
            for field, scores, expected in [
                ("cpu_capacity", [0]*8, "80/40/3f"),
                ("cpufreq/cpuinfo_max_freq", [2,2,3,3,4,4,4,5], "80/7c/7f"),
                ("cpu_capacity", [400,400,700,700,800,800,800,1024], "80/7c/7f"),
                ("cpu_capacity", [2]*6+[3,3], "80/40/3f"),
                ("cpu_capacity", [3,2,1,2,2,1,2,2], "1/da/fe"),
                ("cpu_capacity", [3,2,2,2,3,2,2,2], "10/1/ee"),
                ("cpu_capacity", [1]*4+[2]*3+[3], "80/70/7f"),
            ]:
                with self.subTest(scores=scores):
                    for i, score in enumerate(scores):
                        path = root / f"cpu{i}" / field
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_text(str(score))
                    plan = subprocess.check_output(["./probe"], cwd=root, text=True).strip()
                    self.assertEqual(plan, expected)
                    subprocess.run(["./worker", plan], cwd=root, check=True)

    def test_copy_worker_on_five_host_cpus(self):
        import os
        from test_gow2018_copy_isolation import HARNESS
        if not hasattr(os, "sched_getaffinity") or not set(range(5)) <= os.sched_getaffinity(0):
            self.skipTest("Requires host CPUs 0 through 4")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "common").mkdir()
            (root / "common/thread.h").write_text(
                "namespace Common {inline void SetCurrentThreadName(const char*){}}")
            code = HARNESS + r"""
extern "C" void init(){
    setenv("GOW3_AFFINITY_PROFILE","5",1);
    setenv("GOW241_PLAN","10/e/f",1);
    setenv("GOW3_COPY_THREADS","1",1);
}
"""
            (root / "pool.cpp").write_text(code)
            subprocess.run(["g++", "-std=c++20", "-pthread", "-D__ANDROID__", "-DHOST_CPUS=5",
                            "-DPIN_CPU=4", "-DPOOL_CPUS=4", "-I.", "-I",
                            ROOT, ROOT / "gpu/shim/gow3_copy.cpp", "pool.cpp", "-o", "pool"],
                           cwd=root, check=True)
            subprocess.run(["./pool", "1"], cwd=root, check=True, timeout=10)
