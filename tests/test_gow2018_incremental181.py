import subprocess as sp,sys,unittest,tempfile
from pathlib import Path
root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root/'scripts'))
import pipelines174 as p
class Incremental(unittest.TestCase):
    def test_transfer(self):
        import struct,zipfile
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            folder=root/p.TITLE
            folder.mkdir()
            tag=p.stage_id(7,0)
            (folder/'profile.bin').write_bytes(bytes(38)+b'a'*64+bytes(42))
            (folder/'0x0000000000000007_0.spv').write_bytes(struct.pack('<5I',0x07230203,0,0,0,0))
            (folder/f'0x{tag:016x}.meta').write_bytes(struct.pack('<IIQQ',12,142,tag,0)+bytes(11000))
            (folder/f'c_0x{tag:016x}.key').write_bytes(struct.pack('<IIQ',13,1,tag))
            archive=root/'recipes.zip'
            p.export_zip(folder,archive,p.TITLE,'1.35')
            eu='CUSA07410'
            self.assertEqual(p.install(archive,root,eu,'01.36'),(1,'a'*64))
            saved=p.pending(root/('a'*64),eu,'1.36')
            self.assertEqual(p.index(saved),p.index(folder))
            self.assertIsNone(p.pending(root/('a'*64),eu,'1.35'))
            with self.assertRaises(ValueError):
                p.install(archive,root,eu,'01.00')
            with zipfile.ZipFile(archive,'a') as z:
                z.writestr(p.TITLE+'/driver-v1/0.bin',b'foreign')
            with self.assertRaises(ValueError):
                p.install(archive,root,eu,'01.36')

    def test_model(self):
        _,stages,keys=p.learned176()
        base=p.broad180(keys)
        full=p.expand181(stages,keys)
        self.assertTrue(full.startswith(base))
        self.assertGreater(len(full),len(base))
        self.assertLessEqual(len(full),16384*24)
        self.assertEqual(len(full)%24,0)
    def test_incremental(self):
        with tempfile.TemporaryDirectory() as d:
            exe=Path(d)/'check'
            sp.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-I',
                root/'gpu/shadps4/video_core/renderer_vulkan',root/'tests/r181/check.cpp','-o',exe],check=True)
            sp.run([exe,d],check=True)
