"""Use private trained data. Fixture has only WAD ids, no guest code or Vulkan."""
import hashlib,os,sys,tempfile,struct,subprocess,base64,zlib
from pathlib import Path
base=Path(__file__).resolve().parents[2]
sys.path[:0]=[sys.argv[1],str(base/'scripts')]
import pipelines174 as p, gow175_model as m
shell=(base/'tools/android/bionic/run-bionic.sh').read_text()
gate=shell[shell.index('    case "$driver_key:${library123%% *}"'):shell.index('    if [ "$companion135" = 135 ]; then')]
banks=[p.learned176(entry=b[2:]) for b in m.BANKS229]
seeds={seed for _,stages,_ in banks for seed,_ in stages.values()}
union=set().union(*(keys for _,_,keys in banks))
expected=sum(len(keys) for _,_,keys in banks)
print('banks',len(banks),'keys',expected,'names',len(union),'seeds',len(seeds))
presets=['360p','480p','540p','720p','native','gsr720u','gsr720q','gsr720p','gsr1080q','gsr1080p']
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    wad=root/'index'
    wad.write_bytes(struct.pack('<5I',0x137c0001,328,len(seeds),0,6*len(seeds))+
                    b''.join(struct.pack('<Q4I',s,1,1,0,0) for s in sorted(seeds)))
    for preset in presets:
        os.environ['GOW229_PRESET']=preset
        code='companion135=0; selection='+preset+'; driver_key=1eca44a476b99fac62eaa96a7122479d845922bed57c23509fa0521e4c81b1ed; library123=8253395062fa4af49591a5deaa4a89359ec68cb614dfcc901c7e25136773004f; '+gate+'echo "$companion135"'
        assert subprocess.check_output(['sh','-c',code]).strip()==b'135'
        assert subprocess.check_output(['sh','-c',code.replace('82533950','82533951',1)]).strip()==b'0'
        folder=root/hashlib.sha256(preset.encode()).hexdigest()
        folder.mkdir()
        path=p.prepare175(folder,'CUSA07410','01.36',wad)
        raw=path.read_bytes()
        assert raw==b''.join(zlib.decompress(base64.b64decode(row[2])) for row in m.BANKS229)
        target=folder/'cache'
        target.mkdir()
        profile=banks[0][0]
        (target/'profile.bin').write_bytes(profile[:38]+folder.name.encode()+profile[102:])
        for name in union:
            (target/name).touch()
        # Only test name-based incremental planning; disk validation runs separately.
        assert not p.prepare175(folder,'CUSA07410','01.36',wad,target)
        key=next(iter(union))
        (target/key).unlink()
        retry=p.prepare175(folder,'CUSA07410','01.36',wad,target)
        assert retry and struct.unpack_from('<I',retry.read_bytes(),8)[0]==1
        print(preset,'cold',expected,'warm 0 missing 1',flush=True)
