"""Compare actual IR3 prefetch eligibility in two Mesa source revisions."""
import argparse
from pathlib import Path
import subprocess
import tempfile

parser=argparse.ArgumentParser()
parser.add_argument('current',type=Path,help='Current ir3_nir_lower_tex_prefetch.c')
parser.add_argument('--reference',type=Path,action='append',default=[])
args=parser.parse_args()
fixture=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
enum { ACCESS_CAN_SPECULATE=1 };
typedef enum { nir_tex_src_texture_handle, nir_tex_src_sampler_handle,
               nir_tex_src_texture_offset, nir_tex_src_sampler_offset } nir_tex_src_type;
typedef struct { bool constant; unsigned value; } nir_src;
typedef struct { unsigned access; nir_src src[1]; } nir_intrinsic_instr;
typedef struct { nir_intrinsic_instr* src; } mock_src;
typedef struct { bool bindless,can_speculate; mock_src src[2];
                 unsigned texture_index,sampler_index; } nir_tex_instr;
static int nir_tex_instr_src_index(nir_tex_instr* t,nir_tex_src_type type) {
    return t->bindless && type<=nir_tex_src_sampler_handle ? (int)type : -1;
}
static nir_intrinsic_instr* ir3_bindless_resource(nir_intrinsic_instr* p){ return p; }
static bool nir_src_is_const(nir_src s){return s.constant;}
static unsigned nir_src_as_uint(nir_src s){return s.value;}
static unsigned nir_intrinsic_access(nir_intrinsic_instr* i){return i->access;}
'''
checks=r'''
int main() {
    unsigned safe=0, unsafe=0, rejected_safe=0;
    for(unsigned t=0;t<2;t++) for(unsigned s=0;s<2;s++)
    for(unsigned valid=0;valid<2;valid++) for(unsigned ct=0;ct<2;ct++)
    for(unsigned cs=0;cs<2;cs++) for(unsigned bounds=0;bounds<2;bounds++){
        nir_intrinsic_instr texture={t,{{ct,bounds?65535:65536}}};
        nir_intrinsic_instr sampler={s,{{cs,7}}};
        nir_tex_instr tex={true,valid,{{&texture},{&sampler}},0,0};
        bool expect=t&&s&&valid&&ct&&cs&&bounds;
        bool result=ok_tex_samp(&tex);
        if(result&&expect)safe++;
        else if(result&&!expect)unsafe++;
        else if(!result&&expect)rejected_safe++;
    }
    nir_tex_instr indexed={false,false,{{0},{0}},31,15};
    assert(ok_tex_samp(&indexed));
    indexed.texture_index=32; assert(!ok_tex_samp(&indexed));
    printf("safe=%u unsafe=%u rejected_safe=%u\n",safe,unsafe,rejected_safe);
#ifndef REFERENCE
    assert(safe==1 && unsafe==0 && rejected_safe==0);
#endif
}
'''
def run(path,reference):
    source=path.read_text()
    start=source.index('static bool\nhas_src(')
    end=source.index('static bool\nlower_tex_prefetch_block(',start)
    with tempfile.TemporaryDirectory() as tmp:
        c=Path(tmp)/'fixture.c'; exe=Path(tmp)/'fixture'
        c.write_text(fixture+source[start:end]+checks)
        cmd=['cc','-std=c11','-O2',str(c),'-o',str(exe)]
        if reference:cmd.insert(1,'-DREFERENCE')
        subprocess.run(cmd,check=True)
        print(path,flush=True)
        subprocess.run([str(exe)],check=True)
for reference in args.reference:run(reference,True)
run(args.current,False)
