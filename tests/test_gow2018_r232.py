import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'scripts'))
import gow_r73 as cache

DRIVER='1eca44a476b99fac62eaa96a7122479d845922bed57c23509fa0521e4c81b1ed'
LIB='8253395062fa4af49591a5deaa4a89359ec68cb614dfcc901c7e25136773004f'
IDENTITY=f'custom-{DRIVER}-{LIB}  /data/user/0/com.daedalus.gow2018/files/gpu-drivers/{DRIVER}/libvulkan_freedreno.so-gow131-ubo2'
PERF='8dff007d15a39ee331bd5312a1c0877d1501f974b8b50a0deb5a5da6076d653d'
QUALITY='32427097c0124650e0587195ca9d496a2fdabfec33b4143981c57a462e2d655f'


class Shared(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root=Path(tmp.name)

    def legacy(self,key,count,ref='active'):
        home=self.root/key/'r73'/('b'*64)
        gen=home/('gen-'+ref)
        folder=cache.recipes(gen,'CUSA07410')
        driver=folder/'driver-v1'/'device'
        driver.mkdir(parents=True)
        (driver/'0.bin').write_bytes(b'placeholder')
        (gen/'title').write_text('CUSA07410')
        profile=bytes(38)+key.encode()+bytes(42)
        (folder/'profile.bin').write_bytes(profile)
        (gen/'manifest').write_text(json.dumps(dict(profile_id=home.name,count=count,
            slot=dict(profile=hashlib.sha256(profile).hexdigest()))))
        (home/ref).write_text(gen.name)
        return gen

    def test_elite(self):
        self.legacy(PERF,24884)
        self.legacy(QUALITY,3140)
        self.legacy(QUALITY,5663,'resume196')
        self.legacy('f'*64,50000)
        self.assertEqual(cache.shared232(self.root,IDENTITY,'0'),PERF)
        self.legacy(QUALITY,30000,'previous')
        self.assertEqual(cache.shared232(self.root,IDENTITY,'0'),PERF)
        self.assertNotIn(cache.shared232(self.root,IDENTITY,'1'),(PERF,QUALITY))
        self.assertNotIn(cache.shared232(self.root,IDENTITY+'1','0'),(PERF,QUALITY))

    def test_failed_and_partial(self):
        (self.legacy(PERF,24884)/'failed').touch()
        self.legacy(PERF,20000,'resume196')
        self.legacy(QUALITY,3140)
        self.assertEqual(cache.shared232(self.root,IDENTITY,'0'),QUALITY)

    def test_bionic_paths(self):
        script=(ROOT/'tools/android/bionic/run-bionic.sh').read_text()
        block=script[script.index('# R106: all persistent'):script.index('export GOW3_PRESENT_SOCKET')]
        paths=set()
        for mode,internal,output in [('gsr720q','480p','1280x720'),('gsr720p','360p','1280x720'),
              ('gsr720u','540p','1280x720'),('gsr1080q','720p','1920x1080'),
              ('720p','720p','native'),('native','native','native')]:
            for action in ('game','precompile'):
                env=dict(os.environ,base=str(ROOT),python=sys.executable,files=str(self.root),
                         selection=mode,resolution=internal,GOW3_OUTPUT_RES=output,
                         turnip='system',action=action,level='0')
                lines=subprocess.check_output(['sh','-eu','-c','getprop(){ echo fingerprint; }\n'+block+
                    '\necho "$GOW131_CACHE_ID $GOW3_GPU_USER_DIR $MESA_SHADER_CACHE_DIR"'],env=env,text=True)
                paths.add(lines.splitlines()[-1])
        self.assertEqual(len(paths),1)
