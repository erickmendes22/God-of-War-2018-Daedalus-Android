using Sharp=array<L,4>;
struct Material {
 vector<Sharp> raw;
 U count=0, matrix=0;
 bool complete=false;
 L epoch=1;
};
extern "C" L XXH3_64bits_withSeed(const void*,size_t,L);
L descHash(const Sharp& sharp){
 L h=0;
 for(L x:sharp){h=(h^x)*0xFF51AFD7ED558CCDull;h^=h>>32;}
 return h;
}
struct Resolver {
 struct Cached {L key=0;array<L,40> hashes{};array<L,40> views{};};
 vector<Cached> sets=vector<Cached>(16384);
 array<pair<L,L>,256> samplers{};
 array<L,8192> dirty{};
 unsigned materials=0,checks=0,views=0;
 void reset(){materials=checks=views=0;}
 // Warm cache with original T# hash, signature check and sampler lookup.
 void resolve(const Material& m,vector<vk::Image>& out,L layout){
  if(out.empty())return;
  ++materials;views+=m.count;
  array<L,40> hashes;
  for(U i=0;i<m.count;i++)hashes[i]=descHash(m.raw[i]);
  L key=XXH3_64bits_withSeed(hashes.data(),m.count*sizeof(L),layout^m.epoch)|1;
  auto& set=sets[(key>>1)%sets.size()];
  if(set.key!=key||memcmp(hashes.data(),set.hashes.data(),m.count*sizeof(L))){
   set.key=key;
   for(U i=0;i<m.count;i++){set.hashes[i]=hashes[i];set.views[i]=m.raw[i][0];}
  }
  for(U i=0;i<m.count;i++)out[i]={0,set.views[i],1};
  for(U i=m.count;i<out.size();i++){
   auto& s=m.raw[i];L h=XXH3_64bits_withSeed(s.data(),16,s[2]^s[3])|1;
   auto& memo=samplers[h%256];
   if(memo.first!=h)memo={h,h};
   out[i]={memo.second,0,1};
  }
 }
 // Clean, read-only range. Any write or remap must change the epoch.
 bool clean(const vk::Buffer& b){
  ++checks;
  auto lo=(b.offset>>12),hi=(b.offset+b.range-1)>>12;
  for(auto k=lo/64;k<=hi/64;k++){
   L mask=~0ull;
   if(k==lo/64)mask&=~0ull<<(lo%64);
   if(k==hi/64)mask&=~0ull>>(63-hi%64);
   if(dirty[k%dirty.size()]&mask)return false;
  }
  return true;
 }
};
