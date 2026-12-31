import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'scripts'))
import gow_r73 as cache
import pipelines174


class OfflineResume(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.legacy = Path(tmp.name)/('a'*64)
        self.home = self.legacy/'r73'/'test'
        self.old = self.home/'gen-cold'
        self.folder = cache.recipes(self.old)
        driver = self.folder/'driver-v1'/'device'
        driver.mkdir(parents=True)
        (self.old/'building').touch()
        (self.old/'saved').touch()
        (self.old/'title').write_text(cache.TITLE)
        (self.folder/'profile.bin').write_bytes(bytes(38)+b'a'*64+bytes(42))
        key = pipelines174.stage_id(12,0)
        (self.folder/f'0x{12:016x}_0.spv').write_bytes(struct.pack('<5I',0x07230203,0,0,0,0))
        (self.folder/f'0x{key:016x}.meta').write_bytes(struct.pack('<IIQQ',12,142,key,0)+bytes(11000))
        (self.folder/f'c_0x{key:016x}.key').write_bytes(struct.pack('<IIQ',13,1,key))
        (driver/'0.bin').write_bytes(struct.pack('<4I16sQQ4I16s',0x31434447,1,2,3,b'u',33,7,32,1,1,2,b'u')+b'x')
        self.side = driver/'completed196'
        check = (((7^8)*1099511628211 ^ 9)*1099511628211) % (1<<64)
        self.side.write_text(f'7 8 1\n9\n{check}\n')

    def test_offline_only(self):
        self.assertIsNone(cache.begin(self.home,self.legacy,'game'))
        dest = cache.begin(self.home,self.legacy,'precompile')
        self.assertTrue((dest/'seed137').is_file())
        self.assertEqual(cache.slot(dest),cache.slot(self.old))
        self.assertEqual((cache.recipes(dest)/'driver-v1/device/completed196').read_bytes(),
                         self.side.read_bytes())
        self.assertIsNone(cache.begin(self.home,self.legacy,'game'))
        self.assertEqual(cache.current(self.home,refs=('resume196',)),self.old)

    def test_invalid(self):
        for invalid in ('checksum','profile','missing_stage','snapshot','duplicate'):
            with self.subTest(invalid=invalid), tempfile.TemporaryDirectory() as tmp:
                import shutil
                folder = Path(tmp)/'gen-other'
                shutil.copytree(self.old,folder)
                side = folder/self.side.relative_to(self.old)
                if invalid=='checksum':
                    side.write_text('7 8 1 9 0')
                elif invalid=='profile':
                    (cache.recipes(folder)/'profile.bin').write_bytes(bytes(38)+b'b'*64+bytes(42))
                elif invalid=='missing_stage':
                    next(cache.recipes(folder).glob('*.meta')).unlink()
                elif invalid=='snapshot':
                    side.write_text('8 8 1 9 9895604653899')
                else:
                    side.write_text('7 8 2 9 9 0')
                self.assertIsNone(cache.begin(Path(tmp),self.legacy,'precompile'))
                self.assertFalse((Path(tmp)/'resume196').exists())
