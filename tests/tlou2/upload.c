#include "runtime_memory.c"
#include <assert.h>
#include <signal.h>
#include <sys/wait.h>
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *name){return 0;}
int32_t *runtime_errno(void){return &errno;}

static uintptr_t guest;
static unsigned char bytes[5*PAGE+64];
static void *snapshot(void *unused) {
    runtime_memory_snapshot_upload(guest-32,bytes,sizeof bytes);
    return NULL;
}

static void expect_protected(void) {
    pid_t child=fork();
    assert(child>=0);
    if (!child) {
        signal(SIGSEGV,SIG_DFL);
        volatile unsigned char value=*(volatile unsigned char*)guest;
        (void)value;
        _exit(0);
    }
    int status;
    assert(waitpid(child,&status,0)==child);
    assert(WIFSIGNALED(status) && WTERMSIG(status)==SIGSEGV);
}

int main(void) {
    assert(!runtime_memory_configure_retail(1,1,206*ORBIS_MIB));
    void *heap=(void*)0x1400000000ull;
    assert(!map_flexible(&heap,5*PAGE,0x33,0));
    guest=(uintptr_t)heap;
    for(size_t i=0;i<5*PAGE;++i) ((unsigned char*)heap)[i]=1+i%251;
    assert(!direct_unmap((void*)(guest+2*PAGE),PAGE));
    runtime_memory_gpu_protect(guest,5*PAGE,0,0);
    expect_protected();
    memset(bytes,0xad,sizeof bytes);
    pthread_t worker;
    assert(!pthread_create(&worker,NULL,snapshot,NULL));
    assert(!pthread_join(worker,NULL));
    for(size_t i=0;i<sizeof bytes;++i) {
        size_t off=i-32;
        int hole=off>=5*PAGE || (off>=2*PAGE && off<3*PAGE);
        assert(bytes[i]==(hole ? 0 : 1+off%251));
    }
    expect_protected();
    runtime_memory_gpu_protect(guest,5*PAGE,1,1);
    assert(*(volatile unsigned char*)heap==1);
    // Fences use shared backing publication without changing guest permissions.
    uint64_t fence=UINT64_C(0xa501dead12345678);
    uint32_t low=0x31415926;
    assert(runtime_memory_write_backing(guest+8,&fence,8));
    assert(__atomic_load_n((uint64_t*)(guest+8),__ATOMIC_ACQUIRE)==fence);
    assert(runtime_memory_write_backing(guest+8,&low,4));
    assert(__atomic_load_n((uint64_t*)(guest+8),__ATOMIC_ACQUIRE)==UINT64_C(0xa501dead31415926));
    puts("TLOU2 upload: guest read faults before and after snapshot, split mapping and holes OK");
}
