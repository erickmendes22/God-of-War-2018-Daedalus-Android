#!/usr/bin/env python3
import hashlib, json, subprocess, sys, zipfile
from pathlib import Path
so,out=Path(sys.argv[1]),Path(sys.argv[2]);out.mkdir(parents=True,exist_ok=True)
data=so.read_bytes()
dynamic=subprocess.check_output(['readelf','-d',str(so)],text=True)
assert 'RUNPATH' not in dynamic and 'RPATH' not in dynamic and 'libc++_shared.so' not in dynamic
assert '[libc.so]' in dynamic and '[libc.so.6]' not in dynamic
meta={'schemaVersion':1,'name':'Turnip TLOU2 R63','description':'Mesa V41 reconstructed source + TLOU2 descriptor/prefetch/UBO range fixes','author':'Mesa contributors; StevenMXZ; TLOU2 port','packageVersion':'TLOU2-R63','vendor':'Mesa','driverVersion':'Mesa 27.0-devel','minApi':30,'libraryName':'libvulkan_freedreno.so'}
archive=out/'Turnip-TLOU2-R63.zip'
with zipfile.ZipFile(archive,'w',compression=zipfile.ZIP_DEFLATED,compresslevel=9) as z:
    for name,payload in [('meta.json',(json.dumps(meta,indent=2)+'\n').encode()),('libvulkan_freedreno.so',data)]:
        info=zipfile.ZipInfo(name,(2027,1,1,0,0,0));info.compress_type=zipfile.ZIP_DEFLATED
        z.writestr(info,payload)
sha=lambda b:hashlib.sha256(b).hexdigest()
spec={'id':'turnip-tlou2-r63','name':meta['name'],'author':meta['author'],'family':'adreno','archive':archive.name,'archive_sha256':sha(archive.read_bytes()),'library':meta['libraryName'],'library_sha256':sha(data),'entry':'HMI','min_api':30,'source':'https://github.com/erickmendes22/God-of-War-2018-Daedalus-Android/tree/tlou2-android/tools/android/bionic/turnip-tlou2'}
(out/'driver.json').write_text(json.dumps(spec,indent=2)+'\n')
print(spec['library_sha256'],spec['archive_sha256'])
