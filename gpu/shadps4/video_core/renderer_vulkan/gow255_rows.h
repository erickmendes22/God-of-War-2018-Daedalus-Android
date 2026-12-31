// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <vector>
#include <array>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace Gow255 {
using U=uint32_t;
using Words=std::vector<U>;
// Specialize only the scalar, read-only storage-buffer ABI. Keep every
// original range intact, including aliases with different element widths.
// Each VS binding becomes an array; DrawIndex selects the descriptor. The
// 128-byte push block is represented by a matching read-only SSBO array.
inline Words Rows(const Words& s,U base,U end,U width) {
    if (s.size()<6 || s[0]!=0x07230203 || s[1]<0x00010300 || s[3]>1000000 ||
        (width!=2 && width!=4) || end<=base || end>64) return {};
    U next=s[3],pc=0,uintType=0,inputPtr=0,entry=0,fn=0,labels=0;
    bool cap=false,dynamic=false;
    std::unordered_map<U,U> binding,sets,storage,pointee,variables,element,ptrs;
    std::unordered_set<U> ro,block;
    std::vector<size_t> pos;
    for(size_t i=5;i<s.size();) {
        U n=s[i]>>16,op=s[i]&65535;
        if(!n||n>s.size()-i)return {};
        pos.push_back(i);
        if(op==17 && n==2){cap|=s[i+1]==4427;dynamic|=s[i+1]==30;}
        if(op==15){if(n<5 || s[i+1]!=0 || entry)return {};entry=s[i+2];}
        if(op==54){if(n!=5 || fn)return {};fn=s[i+2];}
        if(op==248)++labels;
        if(op==21 && n==4 && s[i+2]==32 && !s[i+3])uintType=s[i+1];
        if(op==32 && n==4){
            U id=s[i+1],cl=s[i+2],t=s[i+3];
            storage[id]=cl;pointee[id]=t;
            if(cl==1 && t==uintType)inputPtr=id;
            if(cl==12)ptrs[t]=id;
        }
        if(op==59 && n>=4){
            U v=s[i+2],cl=s[i+3];
            if(cl==9 || cl==12){
                if(n!=4)return {};
                variables[v]=s[i+1];
                if(cl==9){if(pc)return {};pc=v;}
            }else if(cl==2)return {};
        }
        if(op==71 && n>=3){
            U id=s[i+1],dec=s[i+2];
            if(dec==24)ro.insert(id);
            if(dec==2)block.insert(id);
            if(n==4){
                if(dec==11 && s[i+3]==4426)return {};
                if(dec==33)binding[id]=s[i+3];
                if(dec==34)sets[id]=s[i+3];
            }
        }
        if(op==68 || op==67 || op==70 || op==66 || op==57)return {};
        i+=n;
    }
    if(!cap||!entry||entry!=fn||!labels||!pc||!uintType||!inputPtr||binding.contains(pc))return {};
    std::array<bool,64> seen{};
    for(auto [v,t]:variables){
        if(!block.contains(pointee[t]))return {};
        if(v==pc)continue;
        if(!binding.contains(v)||!sets.contains(v)||sets[v]!=0||!ro.contains(v)||
           binding[v]<base || binding[v]>=end)return {};
        seen[binding[v]]=true;
    }
    for(U j=base;j<end;j++)if(!seen[j])return {};
    for(auto [id,b]:binding)if(!variables.contains(id))return {};
    // No global variable initializers, direct pointer escapes or storage writes.
    for(auto i:pos){
        U n=s[i]>>16,op=s[i]&65535;
        if(op==65 && n>=4 && variables.contains(s[i+3])){
            if(n!=6)return {};
            if(s[i+3]==pc && (storage[s[i+1]]!=9 || pointee[s[i+1]]!=uintType ||
                             !ptrs.contains(uintType)))return {};
        }
        if((op==61 && n>=4 && variables.contains(s[i+3])) ||
           (op==62 && n>=3 && variables.contains(s[i+1])))return {};
    }
    U draw=next++,idx=next++,len=next++;
    Words out(s.begin(),s.begin()+5);
    auto emit=[&](std::initializer_list<U> w){out.insert(out.end(),w);};
    if(!dynamic)emit({(2u<<16)|17,30});
    bool annotations=false,decl=false,head=false,loaded=false;
    for(auto i:pos){
        U op=s[i]&65535,n=s[i]>>16;
        if(!annotations && op==71){
            emit({(4u<<16)|71,draw,11,4426,(4u<<16)|71,pc,34,0,
                  (4u<<16)|71,pc,33,end,(3u<<16)|71,pc,24});
            annotations=true;
        }
        if(op==15){
            out.push_back(s[i]+(1u<<16));
            out.insert(out.end(),s.begin()+i+1,s.begin()+i+n);
            if(s[1]>=0x00010400 && std::find(s.begin()+i+4,s.begin()+i+n,pc)==s.begin()+i+n)return {};
            out.push_back(draw);continue;
        }
        if(op==59 && !decl){
            if(!annotations || i<6)return {};
            emit({(4u<<16)|43,uintType,len,width,(4u<<16)|59,inputPtr,draw,1});
            decl=true;
        }
        if(op==59 && variables.contains(s[i+2])){
            U old=s[i+1],id=s[i+2];
            if(!element.contains(old)){
                U array=next++,ptr=next++;
                emit({(4u<<16)|28,array,pointee[old],len,(4u<<16)|32,ptr,12,array});
                element[old]=ptr;
            }
            emit({(4u<<16)|59,element[old],id,12});continue;
        }
        if(head && !loaded && op!=59 && op!=8 && op!=317){
            emit({(4u<<16)|61,uintType,idx,draw});loaded=true;
        }
        if(op==248)head=true;
        if(op==65 && n==6 && variables.contains(s[i+3])){
            if(!loaded)return {};
            U type=s[i+3]==pc ? ptrs.at(uintType) : s[i+1];
            emit({(7u<<16)|65,type,s[i+2],s[i+3],idx,s[i+4],s[i+5]});continue;
        }
        out.insert(out.end(),s.begin()+i,s.begin()+i+n);
    }
    if(!loaded||!decl)return {};
    out[3]=next;return out;
}
}
