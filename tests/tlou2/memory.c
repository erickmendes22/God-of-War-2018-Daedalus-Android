#include "runtime_memory.c"
#include <assert.h>
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *name) { return 0; }
int32_t *runtime_errno(void){return &errno;}
typedef struct {uint64_t address,size,flags;} Segment;
typedef struct {uint64_t target,kind,value,addend;} Reloc;
static int mapped(Segment *s,uint64_t ns,uint64_t at,uint64_t len) {
    return ns==1 && len<=s->size && at<=s->size-len;
}
#include "retail_budget.h"
int main(int argc, char **argv) {
    uint64_t n=0;
    Segment ranges[]={{4*PAGE,1,4},{PAGE,2*PAGE,4},{2*PAGE,3*PAGE,4},{7*PAGE,1,4}};
    assert(resident_image_bytes(ranges,4)==5*PAGE);
    unsetenv("DAEDALUS_TLOU2_GPU");
    assert(runtime_memory_configure_retail(1,1,1)<0);
    assert(runtime_memory_configure_retail(1,1,449*ORBIS_MIB)<0);
    if(argc==1) {
        assert(direct_size()==5056*ORBIS_MIB && FLEXIBLE_SIZE==448*ORBIS_MIB && !neo_mode());
        puts("legacy OK"); return 0;
    }
    int neo=atoi(argv[1]), ext=atoi(argv[2]);
    uint64_t data[64]={96,0x4942524f,ext?0x5000000:0x4000000};
    data[16]=56; data[32]=206*ORBIS_MIB;
    Segment seg={0,sizeof data,4};
    Reloc r[]={{64,0,128,0},{144,0,510,0}};
    assert(retail_budget((unsigned char*)data,&seg,1,r,2,0,neo)<0);
    r[1].value=256;
    assert(!retail_budget((unsigned char*)data,&seg,1,r,2,0,neo));
    assert(runtime_memory_configure_retail(0,1,0)<0);
    assert(neo_mode()==(argc==4 ? 0 : neo) && !base_console());
    const unsigned expected[]={4850,4978,5362,5618};
    assert(direct_size()==expected[2*neo+ext]*ORBIS_MIB);
    assert(runtime_memory_resolve("aNz11fnnzi4#libkernel")== (uintptr_t)available_flex);
    assert(runtime_memory_resolve("aNz11fnnzi4#libkernel_avlfmem")== (uintptr_t)available_flex);
    assert(available_flex(NULL)==INVALID);
    assert(!available_flex(&n) && n==206*ORBIS_MIB);
    uint64_t first=0, span=0;
    int64_t x,y;
    assert(!available_direct(0,direct_size(),0,&first,&span));
    assert(first==0 && span==direct_size());
    assert(!direct_allocate(9*PAGE,10*PAGE,PAGE,0,3,&x));
    assert(!direct_allocate(PAGE,3*PAGE,2*PAGE,0,3,&y));
    assert(!available_direct(0,11*PAGE,2*PAGE,&first,&span));
    assert(first==4*PAGE && span==5*PAGE);
    assert(available_direct(PAGE,3*PAGE,PAGE,&first,&span)==NO_MEMORY);
    assert(available_direct(0,11*PAGE,3*PAGE,NULL,NULL)==INVALID);
    assert(!available_direct(0,PAGE,0,NULL,&span) && span==PAGE);
    void *region=NULL;
    VirtualQueryInfo q;
    assert(direct_map2(&region,PAGE,11,3,0,x,0)==INVALID);
    assert(!direct_map2(&region,PAGE,7,3,0,x,0));
    assert(!virtual_query(region,0,&q,sizeof q) && q.memory_type==7);
    assert(!direct_unmap(region,PAGE));
    assert(!direct_release(x,PAGE) && !direct_release(y,2*PAGE));
    assert(!available_direct(0,direct_size(),0,NULL,&span) && span==direct_size());
    void *a=NULL,*b=NULL;
    assert(!map_flexible(&a,2*PAGE,3,0));
    assert(!available_flex(&n) && n==206*ORBIS_MIB-2*PAGE);
    assert(map_flexible(&b,n+PAGE,3,0)==NO_MEMORY);
    assert(!map_flexible(&b,n,3,0));
    assert(!available_flex(&n) && n==0);
    uint32_t srt_word = 0x12345678u;
    assert(runtime_memory_write_backing((uintptr_t)a + PAGE, &srt_word, sizeof(srt_word)));
    assert(*(const uint32_t*)((uintptr_t)a + PAGE) == srt_word);
    uint32_t snapshot=0;
    assert(runtime_memory_snapshot_srt((uintptr_t)a+PAGE,&snapshot,sizeof snapshot));
    assert(snapshot==srt_word);
    assert(!runtime_memory_snapshot_srt(UINTPTR_MAX-1,&snapshot,sizeof snapshot));
    assert(snapshot==srt_word);
    assert(!release_flexible(a,PAGE));
    assert(!runtime_memory_snapshot_srt((uintptr_t)a,&snapshot,sizeof snapshot));
    assert(snapshot==srt_word);
    assert(!runtime_memory_write_backing((uintptr_t)a, &srt_word, sizeof(srt_word)));
    assert(!available_flex(&n) && n==PAGE);
    assert(!release_flexible((char*)a+PAGE,PAGE));
    assert(!release_flexible(b,206*ORBIS_MIB-2*PAGE));
    assert(!available_flex(&n) && n==206*ORBIS_MIB);
    assert(runtime_charge_image(207*ORBIS_MIB)<0);
    assert(!runtime_charge_image(74*ORBIS_MIB));
    assert(!available_flex(&n) && n==132*ORBIS_MIB);
    assert(206*ORBIS_MIB-n-10*ORBIS_MIB <= 73*ORBIS_MIB);
    assert(direct_size()==expected[2*neo+ext]*ORBIS_MIB);
    assert(map_flexible(&a,n+PAGE,3,0)==NO_MEMORY);
    assert(!map_flexible(&a,n,3,0));
    assert(!release_flexible(a,n));
    assert(!available_flex(&n) && n==132*ORBIS_MIB);
    printf("neo=%d extended=%d direct=%llu flex=%llu OK\n",neo,ext,(unsigned long long)(direct_size()/ORBIS_MIB),(unsigned long long)(n/ORBIS_MIB));
}
