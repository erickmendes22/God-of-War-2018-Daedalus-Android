"""Private data test. Pass the capture ZIPs, never commit them."""
from pathlib import Path
import sys, tempfile, json, zipfile, shutil, struct
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'scripts'))
import pipelines174 as p, gow_r73 as r
for archive in map(Path,sys.argv[1:]):
    with tempfile.TemporaryDirectory() as tmp,zipfile.ZipFile(archive) as z:
        root=Path(tmp)
        manifest=json.loads(z.read('recipes174.json'))
        title,version=manifest['title'],manifest['version']
        count,identity=p.install(archive,root,title,version)
        src=p.pending(root/identity,title,version)
        dst=root/'out'
        accepted=p.merge(src,dst)
        assert len(accepted)==count and accepted=={n for n in manifest['files'] if n.endswith('.key')}
        r.verify_recipes194(dst,count)
        assert all(p.digest(path)==manifest['files'][path.name] for path in p.files(dst))
        rows=p.index(dst)
        key=next(iter(rows))
        (dst/key).write_bytes(b'invalid')
        assert p.index(dst,False).keys()==accepted-{key}
        assert p.merge(src,dst)==accepted-{key}
        (dst/key).unlink()
        assert p.merge(src,dst)==accepted
        deps=dict(p.dependencies229(dst,rows))
        m=deps[key][1]
        impacted={k for k,files in deps.items() if m in files}
        (dst/m).write_bytes(b'truncated')
        assert p.index(dst,False).keys()==accepted-impacted
        assert p.merge(src,dst)==accepted-impacted
        (dst/m).unlink()
        assert p.merge(src,dst)==accepted
        assert p.index(dst)==rows
        print(archive.name,count,len(accepted)-1,len(impacted),len(p.index(dst)),flush=True)
