#!/usr/bin/env python3
"""Compile the actual old and new range functions with synthetic metadata."""
import subprocess, sys, tempfile
from pathlib import Path
mesa=Path(sys.argv[1])
name='src/freedreno/ir3/ir3_nir_analyze_ubo_ranges.c'
old=subprocess.check_output(['git','-C',str(mesa),'show','HEAD:'+name],text=True)
new=(mesa/name).read_text()
def extract(s,start,end):
    begin=s.index(start)
    return s[begin:s.index(end,begin)]
header=r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#define MIN2(a,b) ((a)<(b)?(a):(b))
#define MAX2(a,b) ((a)>(b)?(a):(b))
#define ROUND_DOWN_TO(x,a) ((x)&~((a)-1))
static uint32_t align(uint32_t a,uint32_t b){return (a+b-1)&~(b-1);}
typedef struct {uint32_t offset,size,shift,src[2];bool constant;} nir_intrinsic_instr;
typedef struct {} nir_shader;
#define nir_intrinsic_has_range_base(i) true
#define nir_intrinsic_range_base(i) ((i)->offset)
#define nir_intrinsic_range(i) ((i)->size)
#define nir_src_is_const(i) (instr->constant)
#define nir_src_as_uint(i) (i)
#define nir_intrinsic_has_offset_shift(i) true
#define nir_intrinsic_offset_shift(i) ((i)->shift)
#define nir_intrinsic_dest_components(i) ((i)->size/4)
struct ir3_ubo_range {uint32_t ubo,start,end;bool can_speculate;};
struct ir3_ubo_analysis_state {struct ir3_ubo_range range[8];int num_enabled;};
'''
def functions(s,tag):
    a=extract(s,'static inline bool\nget_ubo_load_range','\nstatic bool\nget_ubo_info')
    b=extract(s,'static void\nmerge_neighbors','\n/**')
    return (a+b).replace('get_ubo_load_range','range_'+tag).replace('merge_neighbors','merge_'+tag)
main=r'''
int main(void){
  struct ir3_ubo_analysis_state a={.range={{0,0,32,true},{0,32,48,false},{0,48,64,true}},.num_enabled=3},b=a;
  merge_old(&a,0); merge_new(&b,0);
  assert(a.range[0].can_speculate && a.num_enabled==2);
  assert(!b.range[0].can_speculate && b.num_enabled==1 && b.range[0].end==64);
  nir_intrinsic_instr i={.offset=0xfffffffcu,.size=8};
  struct ir3_ubo_range r={};
  assert(range_old(0,&i,1,&r)); assert(!range_new(0,&i,1,&r));
  for(uint32_t j=0;j<100000;++j) {
    i.offset=j*4;i.size=4+(j%4)*4;
    struct ir3_ubo_range x={},y={};
    assert(range_old(0,&i,1,&x)==range_new(0,&i,1,&y));
    assert(x.start==y.start && x.end==y.end);
  }
  puts("R53 merges unsafe range as safe and misses neighbor; R63 preserves proof; 100000 normal cases unchanged.");
}
'''
with tempfile.TemporaryDirectory() as t:
    p=Path(t)/'test.c';p.write_text(header+functions(old,'old')+functions(new,'new')+main)
    subprocess.run(['cc','-std=gnu11','-O2',str(p),'-o',str(Path(t)/'test')],check=True)
    subprocess.run([str(Path(t)/'test')],check=True)
