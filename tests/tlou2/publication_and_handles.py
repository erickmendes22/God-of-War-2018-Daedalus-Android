"""Exercise production fence and handle functions with stand-in scheduler and AV objects."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
temp = tempfile.TemporaryDirectory()
work = Path(temp.name)


def execute(name, source):
    cpp = work / (name + '.cpp')
    cpp.write_text(source)
    subprocess.run([os.getenv('CXX', 'c++'), '-std=c++20','-O2',
                    '-I', str(root / 'gpu/shadps4/video_core'), str(cpp),
                    '-o', str(work/name)],check=True)
    subprocess.run([str(work/name)],check=True)


def body(name,prefix):
 s=(root/'gpu/shadps4/video_core'/name).read_text()
 a=s.index(prefix)
 return s[a:s.index('\n}',a)+2]
fn=body('texture_cache/texture_cache.cpp','void TextureCache::PublishFenceReadbacks()').replace('TextureCache::','')
execute('publication','''
#include "texture_cache/readback_queue.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <mutex>
using u64=uint64_t;
bool deferred_readbacks=true;
std::atomic_bool has_pending_readbacks{};
VideoCore::ReadbackQueue<int> pending_readbacks;
struct Lock {bool held{};void lock(){assert(!held);held=true;} void unlock(){assert(held);held=false;}} readback_mutex;
int ram=0;
struct Scheduler {
 u64 tick{};int waits{};bool cancel{};
 bool IsFree(u64 t){return t<=tick;}
 void Wait(u64 t){assert(!readback_mutex.held);waits++;tick=t;
 if(cancel)pending_readbacks.Cancel(0x2000,4,[](auto&){});}
} scheduler;
void RetireReadbacks(){
 assert(readback_mutex.held);
 pending_readbacks.Retire([](u64 t){return scheduler.IsFree(t);},[](auto& e){if(e.valid)ram=e.payload;});
 has_pending_readbacks=pending_readbacks.Bytes()!=0;
}
'''+fn+'''
int main(){
 PublishFenceReadbacks();assert(!scheduler.waits);
 for(int i=1;i<=4096;i++){
  int previous=ram;
  pending_readbacks.Push(0x2000,4,i,i);
  has_pending_readbacks=true;
  scheduler.cancel=i%4==0;
  if(i%2) scheduler.tick=i;
  PublishFenceReadbacks();
  assert(!has_pending_readbacks && !readback_mutex.held);
  assert(ram==(scheduler.cancel?previous:i));
 }
 assert(scheduler.waits==2048);
 puts("4096 fence publications, 2048 waits outside lock, 1024 cancellations OK");
}''')

s=(root/'gpu/shadps4/core/libraries/avplayer/avplayer.cpp').read_text()
code='''#include <mutex>
#include <unordered_set>
#include <cassert>
#include <cstdio>
using AvPlayerHandle=int*;
using s32=int;
using u32=unsigned;
constexpr s32 ORBIS_AVPLAYER_ERROR_INVALID_PARAMS=s32(0x806a0001u), ORBIS_OK=0;
#define LOG_TRACE(...)
#define LOG_ERROR(...)
#define PS4_SYSV_ABI
'''
code+=s[s.index('namespace {'):s.index('} // namespace')+1]+'\n'
for n in ['Close','DisableStream','SetTrickSpeed']:
 a=s.index('s32 PS4_SYSV_ABI sceAvPlayer'+n+'(')
 code+=s[a:s.index('\n}',a)+2]+'\n'
code+='''
int main(){
 int other=0;
 for(int i=0;i<1000;i++){
    auto h=RegisterPlayer(new int(i));
    for(auto p:{(int*)nullptr,&other,h}){
      const s32 expected=p==h?0:ORBIS_AVPLAYER_ERROR_INVALID_PARAMS;
      assert(sceAvPlayerDisableStream(p,1)==expected);
      assert(sceAvPlayerSetTrickSpeed(p,0)==expected);
    }
    assert(sceAvPlayerClose(h)==0);
    assert(sceAvPlayerClose(h)==ORBIS_AVPLAYER_ERROR_INVALID_PARAMS);
    assert(sceAvPlayerDisableStream(h,0)==ORBIS_AVPLAYER_ERROR_INVALID_PARAMS);
    assert(sceAvPlayerSetTrickSpeed(h,0)==ORBIS_AVPLAYER_ERROR_INVALID_PARAMS);
 }
 assert(active_handles.empty());
 puts("1000 handle lifetimes OK");
}'''
execute('handles',code)
temp.cleanup()
