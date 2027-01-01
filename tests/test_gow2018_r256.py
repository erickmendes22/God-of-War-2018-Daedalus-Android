import contextlib
import io
import itertools
import os
from pathlib import Path
import struct
import subprocess
import unittest
from unittest.mock import patch
from scripts import gow2018 as g

ROOT = Path(__file__).resolve().parents[1]
RATES = (30, 40, 45, 60, 90, 120)


class Presentation256(unittest.TestCase):
    def test_launcher_clocks(self):
        script = (ROOT/'tools/android/bionic/run-bionic.sh').read_text()
        clocks = script[script.index('fps=$(setting fps_limit)'):script.index('# Scope the startup probe')]
        exports = next(s for s in script.splitlines() if s.startswith('export GOW3_DMEM_MB='))
        for fps in (*RATES, 0, 240, 'invalid'):
            args = f'setting(){{ echo "{fps}"; }}\n'
            out = subprocess.check_output(['sh','-c',args+clocks+exports+
                '\necho "$GOW3_VBLANK_HZ $GOW3_ENGINE_FPS $GOW3_FPS_LIMIT"'],text=True)
            hz,engine,cap = map(int,out.split())
            self.assertEqual(cap,fps if fps in RATES else 60)
            self.assertEqual(hz % cap,0)
            self.assertTrue(cap <= engine <= 120)
            self.assertEqual(sum(t % (hz//cap)==0 for t in range(hz)),cap)

    def test_alternate_patch_ranges(self):
        with patch.dict(os.environ, GOW109_SURFACES='1'):
            for fps,res,lod,shadow in itertools.product(RATES,(*g.MODES,'native'),'0123',('all','sun','off')):
                rows=list(g.plan(str(fps),res,'1','1',shadow,'auto','0','0','0',lod))
                rows.extend(g.reflections_off92())
                out=list(g.adapt256(rows,lod))
                ends=0
                for at,old,new in sorted(out):
                    self.assertGreaterEqual(at,ends)
                    self.assertEqual(len(old),len(new))
                    self.assertNotEqual(old,new)
                    ends=at+len(new)
                targets={at for at,_,_ in out}
                self.assertTrue(targets.isdisjoint(g.patch_catalog()))
                self.assertEqual(0x133a88 in targets,res!='native')
                self.assertEqual(0x2f7002 in targets,lod!='0')
                self.assertEqual(0x3114ec in targets,shadow=='sun')
                self.assertEqual(0x3114e2 in targets,shadow=='off')

    def test_alternate_temporal_width(self):
        width_sites = (0x4208cc, 0x420984, 0x423e4a, 0x4287ee)
        correction_sites = set(width_sites) | {0xcb399c, 0x420914, 0x420919}
        for res, (w, h) in g.MODES.items():
            rows = {a:(old, new) for a, old, new in
                    g.adapt256(g.plan('60', res, '0'), '0')}
            for a in width_sites:
                self.assertEqual(rows[a], (struct.pack('<I', 1920), struct.pack('<I', w)))
            self.assertEqual(rows[0xcb399c], (struct.pack('<f',1920.),struct.pack('<f',float(w))))
            self.assertEqual(struct.unpack('<I', rows[0x420914][1])[0], (w+7)//8)
            self.assertEqual(struct.unpack('<I', rows[0x420919][1])[0], (w+15)//16)
            # Native mode and original 1.35 patch catalog remain unaffected.
            self.assertTrue(correction_sites.isdisjoint(
                a for a, _, _ in g.plan('60',res,'0')))
        self.assertTrue(correction_sites.isdisjoint(a for a, _, _ in
            g.adapt256(g.plan('60','native','0'), '0')))

    def test_alternate_dual_validation(self):
        rows=list(g.adapt256(g.plan('120','720p','1','1','sun'),'0'))
        def image(start):
            f=io.BytesIO()
            for at,old,_ in rows:
                f.seek(start+at)
                f.write(old)
            f.seek(start+0xc36f00)
            f.write(bytes.fromhex('ff256aa72100'))
            return f
        a,b=image(104),image(0x4000)
        with contextlib.redirect_stdout(io.StringIO()):
            g.audit256(a,104,b,rows,'0')
        for f,start in ((a,104),(b,0x4000)):
            f.seek(start+0xcd01d)
            f.write(b'X')
            with self.assertRaises(ValueError):
                g.audit256(a,104,b,rows,'0')
            f.seek(start+0xcd01d)
            f.write(bytes(1))
        with self.assertRaises(ValueError):
            list(g.adapt256([(1,b'a',b'b')],'0'))

    def test_alternate_lod_control_flow(self):
        for level,(scale,_) in g.ALT_SCALES.items():
            (a,_,x),(b,_,y)=g.lod256(level)
            def dest(origin,code,pos):
                return origin+pos+5+struct.unpack_from('<i',code,pos+1)[0]
            self.assertEqual(dest(a,x,0),a+10)
            self.assertEqual(dest(b,y,0),a+10)
            self.assertEqual(dest(a,x,5),0x2f7117)
            self.assertEqual(dest(b,y,5),0x2f7a1a)
            self.assertEqual(dest(a,x,39),b+10)
            for code,offsets in [(x,[18,34]),(y,[14,23])]:
                for pos in offsets:
                    self.assertEqual(code[pos+2+code[pos+1]],0xc3)
            self.assertEqual(b+33+struct.unpack_from('<i',y,29)[0],scale)
