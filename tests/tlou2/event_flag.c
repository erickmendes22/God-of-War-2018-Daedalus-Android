/* Hold a waiter in the queue between wake and reacquisition of the flag mutex. */
#include <assert.h>
#include "runtime_evf.c"
int main(void) {
    EventFlag *e=NULL;
    assert(!evf_create(&e,"wake",0,0,NULL));
    Waiter first={.bits=1,.clear_mode=2};
    assert(!pthread_cond_init(&first.cv,NULL));
    uint64_t got=0;
    int32_t canceled=-1;
    for (int i=0;i<10000;++i) {
        first.ready=first.canceled=0;
        queue_add(e,&first);
        assert(!evf_cancel(e,0,&canceled) && canceled==1);
        assert(!evf_set(e,1));
        assert(!first.ready && first.canceled && e->bits==1);
        assert(!evf_poll(e,1,EVF_WAIT_OR|EVF_CLEAR_BITS,&got) && got==1);
        queue_remove(e,&first);
        first.canceled=0;
        queue_add(e,&first);
        assert(!evf_set(e,1) && first.ready && first.result==1);
        assert(!evf_cancel(e,0,&canceled) && canceled==0);
        assert(first.ready && !first.canceled && first.result==1);
        queue_remove(e,&first);
    }
    pthread_cond_destroy(&first.cv);
    assert(!evf_delete(e));
    puts("20000 cancel/set interleavings preserved pending bits and delivered results");
}
