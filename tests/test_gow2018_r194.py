import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'scripts'))
import gow187
import gow_r73
import pipelines174


class Persistence194(unittest.TestCase):
    def test_dependency_and_sync(self):
        with tempfile.TemporaryDirectory() as d:
            folder=Path(d)
            key=pipelines174.stage_id(12,0)
            (folder/f'0x{12:016x}_0.spv').write_bytes(struct.pack('<5I',0x07230203,0,0,0,0))
            meta=folder/f'0x{key:016x}.meta'
            meta.write_bytes(struct.pack('<IIQQ',12,142,key,0)+bytes(11000))
            (folder/f'c_0x{key:016x}.key').write_bytes(struct.pack('<IIQ',13,1,key))
            gow_r73.verify_recipes194(folder,1)
            with self.assertRaises(ValueError):
                gow_r73.verify_recipes194(folder,2)
            with patch.object(os,'fsync',side_effect=OSError), self.assertRaises(OSError):
                gow_r73.verify_recipes194(folder,1)
            meta.unlink()
            with self.assertRaises(ValueError):
                gow_r73.verify_recipes194(folder,1)

    def test_cpu_cap(self):
        stamps=[('x',32<<20,0)]*8
        with patch.dict(os.environ,GOW3_PRECOMPILE_ONLY='1',GOW193_SCAN_WORKERS='8'), \
             patch.object(os,'sched_getaffinity',return_value=set(range(8)),create=True):
            for profile,expected in [('8',2),('12',4),('16',8)]:
                with patch.dict(os.environ,GOW138_RAM_PROFILE=profile):
                    self.assertEqual(gow187.scan_workers(stamps),expected)
