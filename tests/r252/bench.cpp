#include "stubs.h"
#include "gow252_direct.h"
#include <iostream>
#include <fstream>
using namespace std;
struct Layout {
 vector<Binding61> defs;
 Gow252::Plan plan;
 uint64_t joins{};
};
struct Draw{Layout* l;uint64_t changes;};
struct State {
 Desc61 cache{};
 Scheduler scheduler;
 vector<W> scratch;
 vk::Buffer b[64]{};
 vk::Image im[64]{};
 Desc61::Delta delta;
 template<bool fast>
 __attribute__((noinline)) span<const W> step(Draw d){
  auto& [defs,p,j]=*d.l;
  auto alloc=[&](size_t n,size_t a){return scheduler.AllocatePacket125(n,a);};
  if constexpr(!fast)scratch.resize(defs.size());
  unsigned nb=0,ni=0;
  for(unsigned i=0;i<defs.size();i++){
   unsigned t=defs[i][1];
   const bool change=(d.changes>>i)&1;
   if(t>=6){auto& x=b[nb++];x.buffer=i+11;x.offset+=change;x.range=1024;}
   else {auto& x=im[ni++];x.imageView+=change;x.sampler+=change;x.imageLayout=1;}
   if constexpr(!fast){
    auto& w=scratch[i];w.dstSet=0;w.dstBinding=i;w.dstArrayElement=0;
    w.descriptorCount=1;w.descriptorType=vk::DescriptorType(t);
    w.pBufferInfo=t>=6?&b[nb-1]:nullptr;
    w.pImageInfo=t>=6?nullptr:&im[ni-1];
   }
  }
  asm volatile(""::"r"(b),"r"(im):"memory");
  cache.begin(defs,true);
  if constexpr(fast){
   Gow252::Sources<W,decltype(defs),decltype(b),decltype(im)> src{p,defs,b,im};
   delta=cache.compatible?src.update<true>(cache):src.update<false>(cache);
   return src.pack(delta.mask,j,alloc);
  }else{
   assert(Gow208::Scalars(cache,defs,scratch,delta));
   return Gow208::Pack<true>(span<const W>(scratch),delta.mask,alloc,j);
  }
 }
};
void compare(State& x,State& y,Draw d){
 auto a=x.step<false>(d),b=y.step<true>(d);
 assert(a.size()==b.size()&&x.cache.key==y.cache.key&&x.cache.old_end==y.cache.old_end);
 assert(x.delta.mask==y.delta.mask&&x.delta.saved_words==y.delta.saved_words&&x.delta.omitted==y.delta.omitted);
 for(unsigned i=0;i<a.size();i++){
  auto& u=a[i];auto& v=b[i];assert(u.descriptorCount==v.descriptorCount&&u.dstBinding==v.dstBinding&&u.descriptorType==v.descriptorType);
  size_t bytes=u.descriptorCount*sizeof(vk::Buffer);
  if(u.pBufferInfo)assert(v.pBufferInfo&&!memcmp(u.pBufferInfo,v.pBufferInfo,bytes));
  else assert(v.pImageInfo&&!memcmp(u.pImageInfo,v.pImageInfo,bytes));
 }
}
double now(){timespec t;clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);return t.tv_sec*1000.+1e-6*t.tv_nsec;}
template<bool fast>
double run(vector<Draw>& draws,uint64_t& sum){
 State s{};s.scratch.reserve(64);sum=0;
 auto start=now();
 for(int r=0;r<6;r++)for(auto d:draws){
  auto packet=s.step<fast>(d);
  sum=sum*31+s.delta.mask+packet.size()+s.delta.saved_words;
  asm volatile(""::"r"(packet.data()):"memory");
 }
 return (now()-start)/6;
}
int main(int argc,char**argv){
 ifstream in(argv[1]);vector<Layout> layouts;vector<int> valid;
 State x{},y{};unsigned n,k;mt19937_64 rng(252);
 while(in>>n){
  auto& l=layouts.emplace_back();
  for(unsigned j=0;j<n;j++){in>>k;l.defs.push_back({j,k%256,1,k/256});}
  if(!l.plan.init(l.defs))continue;
  l.joins=Gow208::Joins(l.defs);
  valid.push_back(layouts.size()-1);
  for(auto m:array<uint64_t,5>{0,~0ull,0,rng(),rng()})compare(x,y,{&l,m});
 }
 cerr<<valid.size()<<"/"<<layouts.size()<<endl;
 assert(valid.size());
 double repeat,change,target;unsigned window;
 while(cin>>n>>repeat>>change>>target>>window){
  // Exponential tilt to match the observed mean without fixing one layout.
  vector<double> weights;
  double lo=-1,hi=1;
  for(int k=0;k<22;k++){
   double beta=(lo+hi)/2,err=0;
   weights.clear();
   for(auto i:valid){
    double delta=layouts[i].defs.size()-target;
    weights.push_back(exp(beta*delta));err+=weights.back()*delta;
   }
   if(err>0)hi=beta;else lo=beta;
  }
  discrete_distribution<int> choose(weights.begin(),weights.end());
  for(unsigned seed=0;seed<5;seed++){
  rng.seed(252+seed);

  vector<Draw> draws;Layout* l=nullptr;uniform_real_distribution<> rand;
  unsigned slots=0,omitted=0;
  for(unsigned j=0;j<n;j++){
   if(!l||rand(rng)>repeat)l=&layouts[valid[choose(rng)]];
   uint64_t mask=0;for(unsigned k=0;k<l->defs.size();k++)if(rand(rng)<change)mask|=1ull<<k;
   draws.push_back({l,mask});compare(x,y,draws.back());
   slots+=l->defs.size();omitted+=x.delta.omitted;
  }
  for(int j=0;j<13;j++){
   uint64_t a,b;double t,u;
   if(j%2){t=run<false>(draws,a);u=run<true>(draws,b);}
   else {u=run<true>(draws,b);t=run<false>(draws,a);}
   assert(a==b);
   if(j>=2)cout<<window<<" "<<n<<' '<<double(slots)/n<<' '<<double(omitted)/slots<<' '<<t<<' '<<u<<'\n';
  }
 }
}
}
