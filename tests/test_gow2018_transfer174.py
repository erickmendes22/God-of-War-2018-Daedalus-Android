from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'scripts'))
import pipelines174 as p


class Transfer(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def test_all_regions(self):
        for old in p.SUPPORTED:
            for new in p.SUPPORTED - {old}:
                user = self.root/old/new/'savedata'/'1'
                for slot in (old+'/Slot',old+'/Slot.sce_sys',old+'.memory'):
                    folder=user/slot
                    folder.mkdir(parents=True)
                    (folder/'data').write_text(slot)
                self.assertTrue(p.migrate(user,new))
                for slot in (old+'/Slot',old+'/Slot.sce_sys',old+'.memory'):
                    self.assertEqual((user/slot.replace(old,new)/'data').read_text(),slot)
                    self.assertEqual((user/slot/'data').read_text(),slot)
                self.assertFalse(p.migrate(user,new))

    def test_ambiguous(self):
        user=self.root/'savedata'/'1'
        for name in ('CUSA07410','CUSA07411'):
            (user/name).mkdir(parents=True)
            (user/name/'slot').write_text('old')
        self.assertFalse(p.migrate(user,p.TITLE))
        self.assertFalse(p.migrate(user,'CUSA00000'))
        self.assertFalse((user/p.TITLE).exists())

    def fixture(self):
        folder=self.root/p.TITLE
        folder.mkdir()
        seed=317
        value=p.stage_id(seed,0)
        (folder/'profile.bin').write_bytes(bytes(38)+b'a'*64+bytes(42))
        (folder/f'0x{seed:016x}_0.spv').write_bytes(struct.pack('<5I',0x07230203,0,0,0,0))
        (folder/f'0x{value:016x}.meta').write_bytes(struct.pack('<IIQQ',12,142,value,0)+bytes(11000))
        (folder/f'c_0x{value:016x}.key').write_bytes(struct.pack('<IIQ',13,1,value))
        (folder/'driver-v1').mkdir()
        (folder/'driver-v1'/'0.bin').write_bytes(b'private')
        return folder

    def test_exchange(self):
        src=self.fixture()
        dest=self.root/'out.zip'
        store=self.root/'gpu-r106'
        self.assertEqual(p.export_zip(src,dest,p.TITLE,'01.35'),(1,'a'*64))
        with zipfile.ZipFile(dest) as z:
            self.assertFalse(any('driver' in s for s in z.namelist()))
        for title,version in [('CUSA07411','01.35'),(p.TITLE,'01.36')]:
            with self.assertRaises(ValueError):
                p.install(dest,store,title,version)
        self.assertEqual(p.install(dest,store,p.TITLE,'01.35'),(1,'a'*64))
        saved=p.pending(store/('a'*64),p.TITLE,'01.35')
        dst=self.root/'cache'
        p.merge(saved,dst)
        self.assertEqual(p.index(dst),p.index(src))
        (dst/'profile.bin').write_bytes(b'preserve')
        with self.assertRaises(ValueError):
            p.merge(saved,dst)
        self.assertEqual((dst/'profile.bin').read_bytes(),b'preserve')
        with zipfile.ZipFile(dest,'a') as z:
            z.writestr(p.TITLE+'/../escape','bad')
        with self.assertRaises(ValueError):
            p.install(dest,store,p.TITLE,'01.35')
        self.assertFalse((store/'escape').exists())

    def test_order(self):
        rows={'a':(11,42),'b':(16,),'c':(19,),'d':(16,19)}
        self.assertEqual(p.rank(rows,[16,42]),(['b','d','a','c'],[1,2,1]))
        self.assertEqual(p.rank(rows,[])[1],[0,0,4])

    def test_wad(self):
        path=self.root/'stages'
        path.write_bytes(struct.pack('<5IQII2I',0x137c0001,8,1,0,6,123,1,1,12,4))
        self.assertEqual(p.catalog(path),[123])
        path.write_bytes(path.read_bytes()[:-1])
        with self.assertRaises(ValueError):
            p.catalog(path)
