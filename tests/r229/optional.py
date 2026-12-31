import os,sys,subprocess,tempfile,shutil
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'scripts'))
import pipelines174 as p, gow_r73 as r
src=Path(sys.argv[1])
with tempfile.TemporaryDirectory() as tmp:
    dest=Path(tmp)
    target=dest/'target'
    target.mkdir()
    (dest/'building').touch()
    for f in p.files(src):
        if f.suffix!='.key':
            shutil.copyfile(f,target/f.name)
    os.environ.update(GOW123_ROOT=str(dest),GOW3_PRECOMPILE_ONLY='1')
    subprocess.run([sys.argv[2],src],check=True)
    wanted={f.name for f in src.glob('g_*.key') if f.stat().st_size==1612}
    staged=dest/'optional229'
    assert wanted=={f.name for f in staged.glob('*.key')}
    bad=next(iter(wanted))
    (staged/bad).write_bytes(b'damaged')
    count=r.optional229(dest,target)
    assert count==len(wanted)-1
    assert p.index(target).keys()==wanted-{bad}
    assert all((target/f).read_bytes()==(src/f).read_bytes() for f in wanted-{bad})
    shutil.copyfile(src/bad,staged/bad)
    assert r.optional229(dest,target)==1
    r.verify_recipes194(target,len(wanted))
    assert r.optional229(dest,target)==0
    print('disk',len(wanted),'damaged',count,'recovered',len(p.index(target)))
