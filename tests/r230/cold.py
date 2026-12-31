"""Supply the private scripts directory, R227 targets, WAD-only and full catalogs.
No shader, pipeline capture, live cache or driver files are loaded here."""
from pathlib import Path
import sys,struct,tempfile,os,hashlib
root=Path(__file__).resolve().parents[2]
sys.path[:0]=[sys.argv[1],str(root/'scripts'),str(root/'tools/android/bionic')]
import gow175_model as m,pipelines174 as p,train175 as t
banks=[p.learned176(entry=x[2:]) for x in m.BANKS229]
expected=set().union(*(c.keys() for a,b,c in banks))
for path in map(Path,sys.argv[2:]):
    hashes=dict(t.codes(path))
    found=set()
    absent=set()
    total=0
    for _,stages,keys in banks:
        good=set()
        for k,(seed,row) in stages.items():
            ref=struct.unpack_from('<Q',row,16)[0]
            assert ref
            if hashes.get(seed)==ref:good.add(k)
            else:absent.add(seed)
        ready={k for k,(ids,row) in keys.items() if ids<=good}
        found.update(ready)
        total+=len(ready)
        print(path.name,'stages',len(good),len(stages),'recipes',len(ready),len(keys))
    print(path.name,'available',total,'unique',len(found),'missing programs',len(absent))
assert not absent and found==expected
with tempfile.TemporaryDirectory() as tmp:
    for preset,internal in [('360p','360p'),('480p','480p'),('540p','540p'),('720p','720p'),
                            ('native','native'),('gsr720u','540p'),('gsr720q','480p'),('gsr720p','360p'),
                            ('gsr1080q','720p'),('gsr1080p','540p')]:
        os.environ.update(GOW229_PRESET=preset,GOW229_INTERNAL=internal)
        bucket=Path(tmp)/hashlib.sha256(preset.encode()).hexdigest()
        bucket.mkdir()
        model=p.prepare175(bucket,'CUSA07410','01.36',path,None,bucket/'state')
        assert model and model.is_file()
        data=model.read_bytes()
        pos=0
        names=set()
        for _,stages,keys in banks:
            magic,n,count=struct.unpack_from('<III',data,pos)
            assert (magic,n,count)==(176,len(stages),len(keys))
            pos+=156
            ids=set()
            for _ in range(n):
                k,seed,code,output,perm,words=struct.unpack_from('<QQQQII',data,pos)
                assert output and hashes[seed]==code and p.stage_id(seed,perm)==k
                ids.add(k)
                pos+=332+4*words
            for _ in range(count):
                name,length=struct.unpack_from('<QI',data,pos)
                entry=data[pos:pos+12+length]
                key=('c' if length==16 else 'g')+f'_0x{name:016x}.key'
                assert keys[key][1]==entry and keys[key][0]<=ids
                names.add(key)
                pos+=12+length
        assert pos==len(data) and names==expected
        print(preset,len(names),'planned, decoded, dependencies checked')
