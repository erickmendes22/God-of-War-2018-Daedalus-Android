/* Sample independently of the renderer and the Java HUD. Only stop this guest process on a sustained dual Adreno boot stall. */
#include <dirent.h>
#include <pthread.h>
#include <stdatomic.h>
#include "tlou2_wait.h"

// The observer must never take the mutex of a blocked guest thread.
typedef struct {
    _Atomic int tid;
    _Atomic unsigned serial;
    _Atomic(const char *) kind;
    _Atomic uintptr_t object;
    _Atomic uint64_t mask;
} TlouWait;
static TlouWait tlou_waits[256];
static _Thread_local TlouWait *local_wait;
static _Thread_local int local_tid;
static _Atomic int trace_waits;

void tlou_wait_begin(const char *kind, uintptr_t object, uint64_t mask) {
    if (!atomic_load_explicit(&trace_waits, memory_order_relaxed)) return;
    if (!local_tid) local_tid=gettid();
    for (unsigned i=0; i<256; ++i) {
        TlouWait *w=&tlou_waits[(local_tid+i)&255];
        int unused=0;
        if (!atomic_compare_exchange_strong(&w->tid,&unused,-1)) continue;
        w->object=object;
        w->mask=mask;
        w->kind=kind;
        ++w->serial;
        local_wait=w;
        w->tid=local_tid;
        return;
    }
}
void tlou_wait_end(void) {
    if (local_wait) {
        local_wait->tid=0;
        local_wait=NULL;
    }
}
static void tlou_report_waits(void) {
    for (unsigned i=0;i<256;i++) {
        TlouWait *w=&tlou_waits[i];
        int tid=w->tid;
        if (tid<=0) continue;
        unsigned seq=w->serial;
        const char *kind=w->kind;
        uintptr_t key=w->object;
        uint64_t mask=w->mask;
        if (w->tid!=tid || w->serial!=seq) continue;
        // A process-local correlation key suffices. Do not print host pointers.
        unsigned id=(unsigned)((key^(key>>21))*2654435761u);
        fprintf(stderr,"TLOU2 blocked tid=%d kind=%s key=%08x mask=%#llx slot=%u seq=%u\n",
                tid,kind,id,(unsigned long long)mask,i,seq);
    }
}
static int tlou_read(const char *path,char *out,size_t len) {
    int fd=open(path,O_RDONLY|O_CLOEXEC);
    if (fd<0) return 0;
    ssize_t n=read(fd,out,len-1);
    close(fd);
    if (n<1) return 0;
    if (out[n-1]=='\n') --n;
    out[n]=0;
    return 1;
}
static void tlou_sample(unsigned seconds) {
    char buf[768],path[96],wait[96];
    unsigned long pages=0;
    if (tlou_read("/proc/self/statm",buf,sizeof buf)) {
        char *p;
        (void)strtoul(buf,&p,10);
        pages=strtoul(p,NULL,10);
    }
    fprintf(stderr,"TLOU2 progress t=%us residentKiB=%lu\n",seconds,pages*((unsigned long)sysconf(_SC_PAGESIZE)/1024));
    void (*report)(void)=(void (*)(void))dlsym(RTLD_DEFAULT,"tlou2_report_progress");
    if (report) report();
    tlou_report_waits();
    DIR *d=opendir("/proc/self/task");
    if (!d) return;
    struct dirent *e;
    while ((e=readdir(d))) {
        int tid=atoi(e->d_name);
        if (tid<=0 || tid==gettid()) continue;
        snprintf(path,sizeof path,"/proc/self/task/%d/stat",tid);
        if (!tlou_read(path,buf,sizeof buf)) continue;
        char *name=strchr(buf,'('),*end=strrchr(buf,')');
        if (!name || !end || end<=name || end[1]!=' ' || !end[2] || end[3]!=' ') continue;
        *end=0;
        char *pos=end+4;
        for (int i=4;i<14;i++) (void)strtoll(pos,&pos,10);
        unsigned long long ticks=strtoull(pos,&pos,10);
        ticks+=strtoull(pos,NULL,10);
        snprintf(path,sizeof path,"/proc/self/task/%d/wchan",tid);
        if (!tlou_read(path,wait,sizeof wait)) strcpy(wait,"?");
        fprintf(stderr,"TLOU2 task tid=%d name=%.24s state=%c cpuTicks=%llu wait=%.48s\n",
                tid,name+1,end[2],ticks,wait);
    }
    closedir(d);
}
// Count only consecutive observations of both driver waits at the same
// Vulkan submission. Compiling, loading and ordinary guest waits do not qualify.
static int tlou_adreno_stuck(unsigned long long tick, int both,
                             unsigned long long *last, unsigned *seconds) {
    *seconds = tick && tick == *last && both ? *seconds + 1 : 0;
    *last = both ? tick : 0;
    return *seconds >= 5;
}
static int tlou_driver_waits(void) {
    DIR *d=opendir("/proc/self/task");
    if (!d) return 0;
    int bits=0;
    struct dirent *e;
    char path[96],buf[64];
    while ((e=readdir(d))) {
        const int tid=atoi(e->d_name);
        if (tid<=0) continue;
        snprintf(path,sizeof path,"/proc/self/task/%d/comm",tid);
        if (!tlou_read(path,buf,sizeof buf)) continue;
        const int bit=!strcmp(buf,"shadPS4:GpuComm") ? 1 : !strcmp(buf,"shadPS4:GpuSche") ? 2 : 0;
        if (!bit) continue;
        snprintf(path,sizeof path,"/proc/self/task/%d/wchan",tid);
        if (tlou_read(path,buf,sizeof buf) && !strcmp(buf,"adreno_drawctxt_wait")) bits|=bit;
        if (bits==3) break;
    }
    closedir(d);
    return bits==3;
}
static void *tlou_sampler(void *unused) {
    (void)unused;
    const unsigned times[]={5,9,12,18,25,29,33,37,41,45,55,65,75,90,105,125,150};
    unsigned long long (*tick)(void)=NULL,last=0;
    unsigned seconds=0;
    size_t i=0;
    for (unsigned t=1;t<=150;++t) {
        sleep(1);
        if (!tick) tick=(unsigned long long (*)(void))dlsym(RTLD_DEFAULT,"tlou2_boot_tick");
        const unsigned long long now=tick ? tick() : 0;
        if (tlou_adreno_stuck(now,now && tlou_driver_waits(),&last,&seconds)) {
            char line[140];
            const int n=snprintf(line,sizeof line,"TLOU2 Adreno boot stall tick=%llu dual_wait_s=%u exit=124\n",now,seconds);
            if (n>0 && (size_t)n<sizeof line) (void)write(2,line,(size_t)n);
            _exit(124);
        }
        if (i<sizeof times/sizeof times[0] && t==times[i]) tlou_sample(times[i++]);
    }
    trace_waits=0;
    return NULL;
}
static void tlou_progress_start(void) {
    trace_waits=1;
    pthread_t thread;
    if (!pthread_create(&thread,NULL,tlou_sampler,NULL)) pthread_detach(thread);
}
