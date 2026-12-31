"""Fit stage specializations to validated WAD code. Output contains no shader programs."""
import collections, ctypes, json, struct, sys, zlib, base64
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[3]/'scripts'))
from pipelines174 import stage_id,index,catalog,need

xx=ctypes.CDLL('libxxhash.so.0').XXH3_64bits
xx.argtypes=[ctypes.c_char_p,ctypes.c_size_t]
xx.restype=ctypes.c_uint64

def fingerprint(data):
    return xx(data,len(data))

def codes(path):
    ids=catalog(path)
    with path.open('rb') as f:
        _,stride,_,words,_=struct.unpack('<5I',f.read(20))
        f.seek(stride*words,1)
        for seed in ids:
            h,n,m=struct.unpack('<QII',f.read(16))
            need(h==seed,'WAD index')
            yield seed,fingerprint(f.read(n*4))
            f.seek(m*4,1)

def lesson(meta,seed):
    # Android LP64 v12. Extract only fixed binding counts, runtime configuration
    # and descriptor words used by SharpFetch. Discard SRT code, unused storage,
    # pointers, padding, draw constants and program instructions.
    end=meta.find(b'SRTB')
    if end<0:end=len(meta)
    n=struct.unpack_from('<I',meta,end-8)[0]
    a=end-24-4*n-8
    need(16<=n<=65536 and struct.unpack_from('<Q',meta,a)[0]==n,'flat')
    need(struct.unpack_from('<Q',meta,a-32)[0]==seed,'identity')
    need(struct.unpack_from('<II',meta)==(12,142),'ABI')
    need(not any(meta[452:468]),'guest fetch')
    sw,hw=struct.unpack_from('<II',meta,36)
    need((hw,sw) in ((0,0),(1,3),(6,5)) and
         struct.unpack_from('<II',meta,a-16)==(hw,sw),'stage')
    r=meta[a-10336:a]
    flat=struct.unpack_from('<%dI'%n,meta,a+8)
    masked=[0]*n
    for base,stride,cap,words in ((0,56,40,4),(2248,112,64,8),(9424,52,16,4)):
        count=struct.unpack_from('<Q',r,base+stride*cap)[0]
        need(count<=cap,'descriptor count')
        for j in range(count):
            start=base+stride*j
            if base==0 and r[start+48]!=0:continue
            off=struct.unpack_from('<%dH'%words,r,start+4*words)
            mask=r[start+10*words]
            for k,idx in enumerate(off):
                if not mask>>k&1 or idx==65535:continue
                need(idx<n,'descriptor index')
                value=flat[idx]
                if base==0:
                    if k==0:value=4096 if value else 0
                    if k==1:value&=0xfffff000
                if base==2248 and k==0:value=16 if value else 0
                if base==2248 and k==1:value&=0xffffffc0
                masked[idx]=value
            if base==9424 and r[start+44]==5:
                idx=struct.unpack_from('<H',r,start+46)[0]
                if idx<n:masked[idx]|=flat[idx]&0xff000
    need(not any(r[10280:10288]),'fmask')
    return meta[24:316],masked

def fit(folder,path):
    code=dict(codes(path)) if path else {}
    rows=index(folder,strict=False)
    stages={}
    for spv in folder.glob('*.spv'):
        try:
            h,p=spv.stem.split('_')
            seed,perm=int(h,16),int(p)
            # Keep the reference output even when training lacks its source WAD.
            k=stage_id(seed,perm)
            if h+'_'+p+'.spv' != f'0x{seed:016x}_{perm}.spv':continue
            meta=(folder/f'0x{k:016x}.meta').read_bytes()
            state,flat=lesson(meta,seed)
            stages[k]=struct.pack('<QQQQII',k,seed,code.get(seed,0),fingerprint(spv.read_bytes()),perm,len(flat))+state+struct.pack('<%dI'%len(flat),*flat)
        except (ValueError,struct.error,FileNotFoundError) as exc:
            print('GOW229 excluded', spv.name,exc,file=sys.stderr)
    keys=[]
    used=set()
    for name,shaders in rows.items():
        try:
            data=(folder/name).read_bytes()
            compute=name.startswith('c_')
            need(len(data)==16 if compute else len(data)>=1612,'key size')
            ids=[k for k in struct.unpack_from('<Q' if compute else '<6Q',data,8) if k]
            if not all(k in stages for k in ids):continue
            if not compute:
                need(all(not any(data[x:x+8]) for x in (872,1264,1528,1544,1568)),'dynamic key')
                if len(data)>1612:
                    # Store only a digest for the two locally generated auxiliary shaders.
                    t=struct.unpack_from('<Q',data,1584)[0]
                    e=struct.unpack_from('<Q',data,1592+4*t)[0]
                    need(t and e and len(data)==1612+4*(t+e) and data[352]&31 in (17,19),'auxiliary key')
                    data=data[:1584]+struct.pack('<Q',fingerprint(data[1584:-12]))+data[-12:]
                else:
                    need(not any(data[1584:1600]),'embedded shader')
                data=data[:360]+bytes(1176)+data[1536:1540]+bytes(4)+data[1544:]
            used.update(ids)
            keys.append(struct.pack('<QI',int(name[2:-4],16),len(data))+data)
        except (ValueError,struct.error,FileNotFoundError) as exc:
            print('GOW229 excluded', name,exc,file=sys.stderr)
    need(keys and used,"no trainable recipes")
    # The device must have an equivalent shader profile; the path tag is local.
    profile=(folder/'profile.bin').read_bytes()
    raw=struct.pack('<III',176,len(used),len(keys))+profile[:38]+bytes(64)+profile[102:]
    raw+=b''.join(stages[k] for k in sorted(used))+b''.join(keys)
    print('stages',len(used),'keys',len(keys),'compute',sum(len(x)==28 for x in keys))
    return base64.b64encode(zlib.compress(raw,9))

def private229(archive,out,wad=None):
    import hashlib,tempfile,zipfile
    from pipelines174 import install, pending, learned176, atomic
    with tempfile.TemporaryDirectory() as tmp:
        with zipfile.ZipFile(archive) as z:
            info=json.loads(z.read('recipes174.json'))
        title,ver=info['title'],info['version']
        count,bucket=install(archive,Path(tmp),title,ver)
        folder=pending(Path(tmp)/bucket,title,ver)
        data=fit(folder,wad)
        raw=zlib.decompress(base64.b64decode(data))
        need(b'\x03\x02#\x07' not in raw,'unexpected SPIR-V header')
        sha=hashlib.sha256(raw).hexdigest()
        model=(Path(__file__).resolve().parents[3]/'scripts/gow175_model.py')
        base=model.read_text().split('# R231 numeric recipe banks')[0].split('# R229 private')[0]
        text=base+'\n# R229 private training, do not publish\nTABLE229=(\n'+''.join(
            '    '+repr(data[i:i+120])+'\n' for i in range(0,len(data),120))+')\nSHA229='+repr(sha)+'\n'
        # Reopen the generated Python data and exercise the actual app decoder.
        import types
        module=types.ModuleType('gow175_model')
        previous=sys.modules.get('gow175_model')
        try:
            exec(compile(text,'model229','exec'),module.__dict__)
            sys.modules['gow175_model']=module
            _,stages,keys=learned176(trained=True)
            expected=index(folder,False)
            need(keys.keys()<=expected.keys(),'unexpected key')
            for name,(ids,record) in keys.items():
                src=(folder/name).read_bytes()
                got=record[12:]
                if len(src)>1612:
                    src=src[:1584]+struct.pack('<Q',fingerprint(src[1584:-12]))+src[-12:]
                if len(src)>16:
                    src=src[:360]+bytes(1176)+src[1536:1540]+bytes(4)+src[1544:]
                need(src==got,'pipeline mismatch')
                for k in ids:
                    seed,row=stages[k]
                    perm=struct.unpack_from('<I',row,32)[0]
                    need(fingerprint((folder/f'0x{seed:016x}_{perm}.spv').read_bytes())==
                         struct.unpack_from('<Q',row,24)[0],'stage fingerprint')
            atomic(out,text)
            need(out.read_text()==text,'model readback')
            print('R229 verified',len(keys),'of',count,'pending',len(expected.keys()-keys.keys()))
        finally:
            if previous is None:sys.modules.pop('gow175_model',None)
            else:sys.modules['gow175_model']=previous


def banks229(out,archives,wad=None):
    import tempfile,zipfile
    from pipelines174 import atomic
    base=(Path(__file__).resolve().parents[3]/'scripts/gow175_model.py').read_text().split('# R231 numeric recipe banks')[0].split('# R229 private')[0]
    content=[base,'# R229 private training, do not publish','BANKS229=[]']
    with tempfile.TemporaryDirectory() as tmp:
        single=Path(tmp)/'single.py'
        for path in archives:
            private229(path,single,wad)
            with zipfile.ZipFile(path) as z:
                meta=json.loads(z.read('recipes174.json'))
            content.append(single.read_text().split('# R229 private training, do not publish')[-1])
            content.append('BANKS229.append((%r,%r,TABLE229,SHA229))'%(meta['title'],meta['version']))
    atomic(out,'\n'.join(content)+'\n')


if __name__=='__main__' and sys.argv[1:2]==['--banks230']:
    banks229(Path(sys.argv[2]),list(map(Path,sys.argv[4:])),Path(sys.argv[3]))
elif __name__=='__main__' and sys.argv[1:2]==['--banks229']:
    banks229(Path(sys.argv[2]),list(map(Path,sys.argv[3:])))
elif __name__=='__main__' and sys.argv[1:2]==['--private229']:
    private229(*map(Path,sys.argv[2:]))
elif __name__=='__main__':
    folder,wad,out=map(Path,sys.argv[1:])
    data=fit(folder,wad)
    import hashlib
    raw=zlib.decompress(base64.b64decode(data))
    need(b'\x03\x02#\x07' not in raw,'unexpected SPIR-V header')
    out.write_text('# Generated by train175.py. Numeric pipeline state, descriptors and fingerprints.\n'
                   'TABLE=(\n'+''.join('    '+repr(data[i:i+120])+'\n' for i in range(0,len(data),120))+
                   ')\nSHA256='+repr(hashlib.sha256(raw).hexdigest())+'\n')
