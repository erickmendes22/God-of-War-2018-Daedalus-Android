#!/usr/bin/env python3
"""Test the actual IR3 predicate using a minimal NIR fixture."""
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]) / "src/freedreno/ir3/ir3_nir_lower_tex_prefetch.c"
code = source.read_text()
start = code.index("static bool\nhas_src(")
end = code.index("static bool\nlower_tex_prefetch_block(", start)
fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
enum { ACCESS_CAN_SPECULATE=1 };
enum nir_tex_src_type { nir_tex_src_texture_handle, nir_tex_src_sampler_handle,
    nir_tex_src_texture_offset, nir_tex_src_sampler_offset };
typedef struct { unsigned value; bool constant; } nir_src;
typedef struct { nir_src src[1]; unsigned access; } nir_intrinsic_instr;
typedef struct { nir_intrinsic_instr *src; } source_slot;
typedef struct { bool can_speculate, bindless; unsigned texture_index,sampler_index;
    source_slot src[2]; } nir_tex_instr;
int nir_tex_instr_src_index(nir_tex_instr *tex,enum nir_tex_src_type type) {
    return tex->bindless && type<2 ? type : -1;
}
nir_intrinsic_instr *ir3_bindless_resource(nir_intrinsic_instr *resource) {return resource;}
unsigned nir_intrinsic_access(nir_intrinsic_instr *resource) {return resource->access;}
bool nir_src_is_const(nir_src src) {return src.constant;}
unsigned nir_src_as_uint(nir_src src) {return src.value;}
"""
checks = r"""
int main(void) {
    nir_intrinsic_instr tex={{ {2,true} },1}, samp={{ {3,true} },1};
    nir_tex_instr sample={true,true,0,0,{{&tex},{&samp}}};
    assert(ok_tex_samp(&sample));
    for(unsigned mask=0;mask<8;mask++) {
        sample.can_speculate=!!(mask&1); tex.access=!!(mask&2); samp.access=!!(mask&4);
        assert(ok_tex_samp(&sample)==(mask==7));
    }
    tex.src[0].constant=false; assert(!ok_tex_samp(&sample));
    tex.src[0].constant=true; tex.src[0].value=65536; assert(!ok_tex_samp(&sample));
    sample.bindless=false; sample.can_speculate=false; assert(ok_tex_samp(&sample));
    sample.texture_index=32; assert(!ok_tex_samp(&sample));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/"check"
    subprocess.run(["cc","-std=c11","-Wall","-Werror","-x","c","-","-o",str(exe)],
                   input=fixture+code[start:end].replace("nir_tex_src_type type","enum nir_tex_src_type type")+checks,
                   text=True,check=True)
    subprocess.run([str(exe)],check=True)
print("FS prefetch: 8 proof combinations, dynamic index, limit and legacy path OK")
