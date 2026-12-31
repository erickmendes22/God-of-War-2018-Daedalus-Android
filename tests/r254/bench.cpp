#include "stubs.h"
#include "gow252_direct.h"
#include <iostream>
#include <fstream>
#include <map>
#include <memory>
using namespace std;
using U=uint32_t;
using L=uint64_t;
namespace Gow3Toggle {constexpr int RecordPrefetch=0;bool Disabled(int){return false;}}
namespace vk {using CommandBuffer=unsigned*;}
#include "chunk.inc"
struct Layout{
 vector<Binding61> defs;
 Gow252::Plan plan;
 L joins;
};
struct Indexed{U count,instances,first;int base;U instance;};
static_assert(sizeof(Indexed)==20);
using Push=array<U,32>;
#include "material.h"
struct Draw {
 Material mat;
 U group=0,depth=0;
 // Synthetic pipeline handle, dynamic-state epoch, index binding and render scope.
 array<L,4> scope{};
 Layout* layout=nullptr;
 Indexed args{};
 Push push{};
 vector<vk::Buffer> b;
 vector<vk::Image> im;
};
vector<Draw> trace;
map<vector<U>,Layout> layouts;
void load(){
 ifstream f("trace.txt"),inputs("inputs.txt");
 U g,n,k,bindings;
 while(f>>g){
  auto& d=trace.emplace_back();
  unsigned len;inputs>>len;vector<L> names(len);for(auto& id:names)inputs>>id;
  if(!g)continue;
  f>>d.depth>>d.args.count>>n;d.group=g;d.scope={g,d.depth,1,g};
  vector<U> types(n);
  for(auto& t:types)f>>t;
  auto& l=layouts[types];
  if(l.defs.empty()){
   for(U i=0;i<n;i++)l.defs.push_back({i,types[i]%256,1,types[i]/256});
   assert(l.plan.init(l.defs));l.joins=Gow208::Joins(l.defs);
  }
  d.layout=&l;
  f>>bindings;
  U index=trace.size();
  d.args.instances=1;d.args.first=index*128;d.args.base=int(index%7)-3;d.args.instance=index%4;
  for(U i=0;i<32;i++)d.push[i]=i<4?g:index+i;
  for(auto t:types){
   if(t%256>=6)d.b.push_back({1,index*256ull+32*d.b.size(),128});
   else d.im.push_back({g+11,g*64ull+d.im.size(),1});
  }
  unsigned start=count_if(types.begin(),types.end(),[](U t){return t>=4096&&t%256>=6;});
  assert(start+bindings<=d.b.size());
  auto& m=d.mat;m.matrix=start+1;
  for(auto t:types)if(t%256==2){
   unsigned i=m.count++;
   m.raw.push_back({i<len?names[i]:1000000ull+g*64+i,1024,0,1});
  }
  m.complete=m.count==len;
  for(auto t:types)if(t%256==0)m.raw.push_back({m.raw.size()%11+1,g%4,1,0});
  assert(m.raw.size()==d.im.size()&&m.raw.size()<=40);
  for(unsigned j=0;j<bindings;j++){
   L a,s;f>>a>>s;
   d.b[start+j]={1,a,s};
  }
 }
 assert(trace.size()==8395);
}
struct Row{Push push;array<vk::Buffer,12> buffers;};
struct Packet{Push push;span<const W> descriptors;Indexed args;};
struct Stat{int eligible=0,batches=0,covered=0,recorded=0,tablebytes=0;};
inline void consume(const void* p,unsigned n){asm volatile(""::"r"(p),"r"(n):"memory");}
bool compatible(const Draw& a,const Draw& b,bool strict){
 if(a.group!=b.group || a.layout!=b.layout || a.scope!=b.scope ||
    a.im.size()!=b.im.size() || a.b.size()!=b.b.size())return false;
 for(unsigned j=0;j<a.im.size();j++){
  auto x=a.im[j],y=b.im[j];
  if(x.sampler!=y.sampler||x.imageView!=y.imageView||x.imageLayout!=y.imageLayout)return false;
 }
 if(strict && (memcmp(a.b.data(),b.b.data(),a.b.size()*sizeof(vk::Buffer)) || a.push!=b.push))return false;
 return true;
}
bool same(const Draw& d,const Draw& p,bool conservative){
 const auto& m=d.mat;
 return d.group==p.group && d.scope==p.scope && d.layout==p.layout &&
        m.epoch==p.mat.epoch && (!conservative || (m.complete&&p.mat.complete)) &&
        m.raw.size()==p.mat.raw.size() && (m.raw.empty()||
        !memcmp(m.raw.data(),p.mat.raw.data(),m.raw.size()*sizeof(Sharp)));
}
struct Host{
 Resolver resolver;

 RecordChunk chunk;
 Desc61 cache{};
 vector<Row> table;
 vector<Indexed> args;
 Stat stats;
 unsigned emitted=0;
 Host():table(8400),args(8400){}
 void reserve(size_t size){
  if(chunk.Size()+size>chunk.Capacity)chunk.Execute(&emitted);
 }
 void submit(auto fn){bool ok=chunk.Push(fn);assert(ok);}
 span<const W> pack(const Draw& d){
  auto& l=*d.layout;
  Gow252::Sources<W,vector<Binding61>,vector<vk::Buffer>,vector<vk::Image>> src{l.plan,l.defs,d.b,d.im};
  cache.begin(l.defs,true);
  auto delta=cache.compatible?src.update<true>(cache):src.update<false>(cache);
  auto w=src.pack(delta.mask,l.joins,[&](size_t n,size_t a){return chunk.Allocate(n,a);});
  assert(!delta.mask||!w.empty());
  return w;
 }
 void single(const Draw& d){
  reserve(4096);
  submit([p=d.push](unsigned*){consume(&p,sizeof p);});
  auto w=pack(d);
  if(!w.empty())submit([w](unsigned*){consume(w.data(),w.size());});
  submit([a=d.args](unsigned* calls){consume(&a,sizeof a);++*calls;});
  ++stats.recorded;
 }
 template<bool verify>
 void indirect(span<const Draw> list,unsigned at){
  reserve(4096);
  auto& first=list[0];
  // One common material plus a per-draw table, resolved addresses represented
  // by buffer/offset/range triples. No guest data is dereferenced.
  cache.clear();
  auto shared=pack(first);
  unsigned k=at;
  for(const auto& d:list){
   auto& dst=table[k];dst.push=d.push;
   assert(d.b.size()<=dst.buffers.size());
   memcpy(dst.buffers.data(),d.b.data(),d.b.size()*sizeof(vk::Buffer));
   args[k]=d.args;
   if constexpr(verify){
    assert(compatible(first,d,false));
    assert(d.group==first.group && d.layout==first.layout && d.im.size()==first.im.size());
    for(unsigned j=0;j<d.im.size();j++){
     auto u=d.im[j],v=first.im[j];
     assert(u.imageView==v.imageView&&u.sampler==v.sampler&&u.imageLayout==v.imageLayout);
    }
    assert(!memcmp(&args[k],&d.args,20)&&dst.push==d.push);
    assert(!memcmp(dst.buffers.data(),d.b.data(),d.b.size()*sizeof(vk::Buffer)));
   }
   ++k;
  }
  auto count=list.size();
  stats.tablebytes+=count*(sizeof(Row)+sizeof(Indexed));
  submit([shared,rows=table.data()+at,cmd=args.data()+at,count](unsigned* calls){
   consume(shared.data(),shared.size());consume(rows,count);consume(cmd,count);++*calls;
  });
  ++stats.recorded;
  cache.clear();
 }
 template<int mode,bool verify=false>
 Stat frame(span<Draw> draws,unsigned boundary){
  resolver.reset();
  unsigned run=0;bool clean=false;
  const unsigned limit=boundary==8?8:32;
  for(unsigned j=0;j<draws.size();j++){
   auto& d=draws[j];
   if(!d.group){run=0;continue;}
   const bool prior=run && j%limit!=0;
   bool shared=(mode==2 || mode==3) && prior && !d.im.empty() && same(d,draws[j-1],boundary==1);
   if(shared){
    if(!d.im.empty())memcpy(d.im.data(),draws[j-1].im.data(),d.im.size()*sizeof(vk::Image));
    ++run;
   }else{
    if constexpr(mode!=6)resolver.resolve(d.mat,d.im,d.group);
    run=1;
   }
   const auto& matrix=d.b[d.mat.matrix];
   bool reuse=false;
   if((mode==3 || mode==4) && prior && clean){
    auto& prev=draws[j-1];
    auto& old=prev.b[prev.mat.matrix];
    reuse=d.scope==prev.scope && d.mat.epoch==prev.mat.epoch && matrix.buffer==old.buffer && matrix.offset==old.offset && matrix.range==old.range;
   }
   if constexpr(mode!=5){if(!reuse)clean=resolver.clean(matrix);}
   consume(&clean,1);
   if constexpr(verify){
    auto ref=d.im;resolver.resolve(d.mat,ref,d.group);
    for(U k=0;k<ref.size();k++)assert(ref[k].imageView==d.im[k].imageView && ref[k].sampler==d.im[k].sampler && ref[k].imageLayout==d.im[k].imageLayout);
    assert(clean==resolver.clean(matrix));
   }
  }
  stats={};emitted=0;cache.clear();
  for(unsigned i=0;i<draws.size();){
   const auto& d=draws[i];
   if(!d.group){cache.clear();++i;continue;}
   unsigned n=1;
   if constexpr(mode!=0){
    auto end=min<size_t>(draws.size(),i+32);
    if(boundary==8)end=min<size_t>(end,i+boundary-i%boundary);
    while(i+n<end && d.mat.epoch==draws[i+n].mat.epoch &&
     (boundary!=1||(d.mat.complete&&draws[i+n].mat.complete))&&compatible(d,draws[i+n],false))++n;
    if(n<4)n=1;
   }
   stats.eligible+=n;
   if(n==1)single(d);
   else{
    ++stats.batches;stats.covered+=n;

    if constexpr(mode!=0)indirect<verify>(draws.subspan(i,n),i);
   }
   i+=n;
  }
  chunk.Execute(&emitted);assert(emitted==stats.recorded);
  return stats;
 }
};
double cpu(){timespec t;clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);return t.tv_sec*1e3+t.tv_nsec*1e-6;}
int main(){
 load();Host h;
 assert(!trace.empty());
 auto x=*find_if(trace.begin(),trace.end(),[](auto& d){return d.group && !d.im.empty();});
 auto y=x;assert(compatible(x,y,true));
 y.b.back().offset++;assert(!compatible(x,y,true)&&compatible(x,y,false));
 y.im[0].imageView++;assert(!compatible(x,y,false));
 y=x;y.scope[1]++;assert(!compatible(x,y,false));
 y=x;y.push[0]++;assert(!compatible(x,y,true)&&compatible(x,y,false));

 y=x;y.mat.epoch++;assert(!same(x,y,false));
 y=x;y.mat.raw[0][2]++;assert(!same(x,y,false));
 y=x;y.mat.raw.back()[0]++;assert(!same(x,y,false));
 y=x;y.mat.complete=false;assert(!same(x,y,true));
 auto b=x.b[x.mat.matrix];assert(h.resolver.clean(b));
 h.resolver.dirty[(b.offset>>18)%8192]|=1ull<<((b.offset>>12)%64);
 assert(!h.resolver.clean(b));h.resolver.dirty.fill(0);
 unsigned n;
 while(cin>>n)for(unsigned seed=0;seed<(n==trace.size()?1:5);seed++){
  auto draws=span<Draw>(trace).subspan((trace.size()-n)*seed/4,n);
  for(unsigned boundary:{0,8,1}){
   auto s=h.frame<3,true>(draws,boundary);
   auto ref=h.frame<1>(draws,boundary);assert(s.recorded==ref.recorded);
   auto prev=h.resolver.materials,views=h.resolver.views,checks=h.resolver.checks;
   for(int j=0;j<23;j++){
    double t[7];
    for(int k=0;k<7;k++){
     int mode=(k+j)%7;
     double start=cpu();
     for(int rep=0;rep<3;rep++){
      if(mode==0)h.frame<0>(draws,boundary);
      if(mode==1)h.frame<1>(draws,boundary);
      if(mode==2)h.frame<2>(draws,boundary);
      if(mode==3)h.frame<3>(draws,boundary);
      if(mode==4)h.frame<4>(draws,boundary);
      if(mode==5)h.frame<5>(draws,boundary);
      if(mode==6)h.frame<6>(draws,boundary);
     }
     t[mode]=(cpu()-start)/3;
    }
    if(j>=2)cout<<n<<' '<<seed<<' '<<boundary<<' '<<s.eligible<<' '<<n-s.eligible+s.recorded<<' '<<prev<<' '<<views<<' '<<checks<<' '<<t[0]<<' '<<t[1]<<' '<<t[2]<<' '<<t[3]<<' '<<t[4]<<' '<<t[5]<<' '<<t[6]<<'\n';
   }
   h.frame<3>(draws,boundary);
   cerr<<n<<" "<<seed<<" "<<boundary<<" "<<h.resolver.materials<<" "<<h.resolver.views<<" "<<h.resolver.checks<<endl;
  }
 }
}
