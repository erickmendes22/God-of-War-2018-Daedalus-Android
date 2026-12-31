"""GoW offline recipe exchange and deterministic WAD prioritization. Never transfer device binaries."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import sys
import tempfile
import zipfile

from gow_r73 import learned_title179, RECIPE173, SUPPORTED, TITLE, atomic, digest, current, recipes

NAME = re.compile(r'profile\.bin|[gc]_0x[0-9a-f]{16}\.key|0x[0-9a-f]{16}(?:\.meta|_[0-9]{1,6}\.spv)')
BUCKET = re.compile('[0-9a-f]{64}')
MAX = 512 << 20


def need(ok, reason):
    if not ok:
        raise ValueError(reason)


def profile(folder):
    data = (folder/'profile.bin').read_bytes()
    need(len(data) == 144, 'profile ABI')
    key = data[38:102].decode('ascii')
    need(BUCKET.fullmatch(key), 'profile identity')
    return key


def stage_id(seed, perm):
    return (seed ^ (perm + 0x9e3779b9 + (seed << 12) + (seed >> 4))) & ((1 << 64)-1)


def _scan229(folder, strict=True):
    # PipelineKeyVersion 13: stage_hashes starts immediately after version and kind.
    stages = {}
    for p in folder.glob('*.spv'):
        check_cancel()
        if not NAME.fullmatch(p.name):
            continue
        try:
            need(not p.is_symlink() and p.is_file(), 'recipe path')
            name, perm = p.stem.split('_')
            seed, perm = int(name, 16), int(perm)
            need(p.name==f"0x{seed:016x}_{perm}.spv","noncanonical stage")
            key = stage_id(seed, perm)
            meta = folder/f'0x{key:016x}.meta'
            if not meta.is_file() and not strict:
                continue
            need(not meta.is_symlink() and meta.is_file() and meta.stat().st_size>=10652, "metadata extent")
            with meta.open('rb') as f:
                version, binary, stored, n = struct.unpack('<IIQQ', f.read(24))
            need(version == 12 and 140 <= binary <= 191 and stored == key and n == perm,
                 'stage metadata')
            with p.open('rb') as f:
                need(f.read(4) == b'\x03\x02#\x07' and p.stat().st_size >= 20 and
                     p.stat().st_size % 4 == 0, 'SPIR-V')
            need(key not in stages, 'ambiguous stage')
            stages[key] = seed
        except (ValueError, struct.error, FileNotFoundError) as exc:
            if strict:
                raise
            print('GOW229 rejected',p.name,exc,file=sys.stderr)
    rows = {}
    for p in sorted(folder.glob('*.key')):
        check_cancel()
        if not NAME.fullmatch(p.name):
            continue
        try:
            need(not p.is_symlink() and p.is_file(), 'recipe path')
            with p.open('rb') as f:
                header = f.read(56)
            version, compute = struct.unpack_from('<II', header)
            need(version == 13 and compute == int(p.name.startswith('c_')), 'pipeline ABI')
            need(p.stat().st_size == 16 if compute else p.stat().st_size >= 1612, 'key size')
            ids = tuple(i for i in struct.unpack_from('<Q' if compute else '<6Q', header, 8) if i)
            if not ids or any(i not in stages for i in ids):
                need(not strict, 'incomplete recipe')
                continue
            rows[p.name] = tuple(stages[i] for i in ids)
        except (ValueError, struct.error, FileNotFoundError) as exc:
            if strict:
                raise
            print('GOW229 rejected',p.name,exc,file=sys.stderr)
    return rows, stages


def index(folder, strict=True):
    rows, _ = _scan229(folder, strict)
    need(rows, 'no complete pipeline')
    return rows


def check_cancel():
    flag = os.getenv('GOW111_CANCEL')
    if flag and Path(flag).exists():
        raise SystemExit(80)


def files(folder):
    return sorted(p for p in folder.iterdir() if NAME.fullmatch(p.name)
                  and p.is_file() and not p.is_symlink())


def canonical181(version):
    return {'1.35':'01.35','1.36':'01.36'}.get(version,version)


def compatible181(src, ver, title, version):
    a,b=(src,canonical181(ver)),(title,canonical181(version))
    # Only the validated US / EU update family. Never translate driver caches.
    return a==b or {a,b} <= {(TITLE,'01.35'),('CUSA07410','01.35'),('CUSA07410','01.36')}


def install(source, storage, title, version):
    need(title in SUPPORTED and source.stat().st_size <= MAX, 'unsupported title or size')
    archive_id = digest(source)
    # Pre-manifest training snapshots. Keep the same allowlist policy as R173.
    known = archive_id in (RECIPE173,'35632dbc408f9356101177e9418b7e8147d6eef24960eaa6644db787dbb3fa1d')
    storage.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=storage) as tmp, zipfile.ZipFile(source) as z:
        stage = Path(tmp)/title
        stage.mkdir()
        if known:
            origin, revision = TITLE, '01.35'
            hashes = None
        else:
            need('recipes174.json' in z.namelist(), 'missing recipes174.json')
            need(z.getinfo('recipes174.json').file_size <= 8<<20, 'manifest size')
            manifest = json.loads(z.read('recipes174.json'))
            origin, revision = manifest['title'], manifest['version']
            hashes = manifest['files']
        need(compatible181(origin,revision,title,version),
             f'game version {origin} {revision} -> {title} {version}')
        total = 0
        seen = set()
        actual = {}
        need(len(z.infolist()) <= 65536, 'archive entry count')
        for item in z.infolist():
            name = item.filename.removeprefix(origin+'/')
            if item.is_dir() or item.filename == 'recipes174.json':
                continue
            if known and name.startswith('driver-v1/'):
                continue
            need(item.filename == origin+'/'+name and NAME.fullmatch(name), 'unexpected file')
            total += item.file_size
            need(total <= MAX and item.file_size <= 16<<20, 'recipe size')
            dest = stage/name
            need(name not in seen, 'duplicate archive entry')
            seen.add(name)
            if item.file_size==0 and name!='profile.bin':
                print('GOW229 empty entry',name,file=sys.stderr)
                continue
            try:
                with z.open(item) as src, dest.open('xb') as out:
                    shutil.copyfileobj(src, out)
                if not known:
                    need(hashes.get(name) == digest(dest), 'checksum')
            except (ValueError,zipfile.BadZipFile) as exc:
                dest.unlink(missing_ok=True)
                print('GOW229 damaged',name,exc,file=sys.stderr)
                continue
            actual[name] = digest(dest)
        if not known:
            need(hashes.get('profile.bin') and 'profile.bin' in actual, 'profile checksum')
        key = profile(stage)
        rows = index(stage,False)
        wanted = sum(k.endswith('.key') for k in (actual if known else hashes))
        print('GOW229 archive=%d valid=%d pending=%d'%(wanted,len(rows),wanted-len(rows)),file=sys.stderr)
        retain229(stage,rows)
        root = storage/key
        root.mkdir(exist_ok=True)
        # Keep imports isolated from active and rollback generations until offline preparation.
        slot = root/'incoming174'/title
        slot.mkdir(parents=True, exist_ok=True)
        saved = slot/archive_id
        if not saved.exists():
            stage.rename(saved)
        atomic(slot/'selected', saved.name+' '+version)
        return len(rows), key


def pending(root, title, version):
    slot = root/'incoming174'/title
    if not (slot/'selected').is_file():
        return None
    name, ver = (slot/'selected').read_text().split()
    if canonical181(ver) != canonical181(version):
        return None
    need(BUCKET.fullmatch(name) and profile(slot/name) == root.name,
         'pending version or profile')
    return slot/name


def dependencies229(folder, rows):
    names={}
    for p in files(folder):
        if p.suffix=='.spv':
            h,n=p.stem.split('_')
            key=stage_id(int(h,16),int(n))
            names[key]=(p.name,f'0x{key:016x}.meta')
    for name in rows:
        with (folder/name).open('rb') as stream:
            ids=struct.unpack_from('<Q' if name.startswith('c_') else '<6Q',stream.read(56),8)
        yield name,tuple(path for key in ids if key for path in names[key])


def retain229(folder,rows):
    # Only called on an unpublished staging copy.
    keep={'profile.bin',*rows}
    for _,deps in dependencies229(folder,rows):
        keep.update(deps)
    for p in files(folder):
        if p.name not in keep:
            p.unlink()


def merge(source, target):
    if not source:
        return
    rows=index(source,False)
    target.mkdir(parents=True,exist_ok=True)
    checked={}
    def put(name):
        check_cancel()
        if name in checked:
            return checked[name]
        src,dst=source/name,target/name
        need(src.is_file() and not src.is_symlink(),'invalid source')
        if not dst.exists() and not dst.is_symlink():
            # This is the locked unpublished generation. No hard links on Android.
            with tempfile.NamedTemporaryFile(dir=target,delete=False) as temp:
                tmp=Path(temp.name)
                try:
                    with src.open('rb') as inp:
                        shutil.copyfileobj(inp,temp)
                    temp.flush()
                    os.fsync(temp.fileno())
                    if not dst.exists() and not dst.is_symlink():
                        tmp.rename(dst)
                finally:
                    tmp.unlink(missing_ok=True)
        checked[name]=not dst.is_symlink() and dst.is_file() and digest(src)==digest(dst)
        return checked[name]
    need(put('profile.bin'),'incompatible profile')
    accepted=set()
    for name,deps in dependencies229(source,rows):
        if all(put(d) for d in deps) and put(name):
            accepted.add(name)
        else:
            print('GOW229 pending conflict',name,file=sys.stderr)
    if accepted:
        need(accepted<=index(target,False).keys(),'missing after merge')
    print('GOW229 requested=%d verified=%d pending=%d' %
          (len(rows),len(accepted),len(rows)-len(accepted)), file=sys.stderr)
    return accepted


def export_zip(folder, dest, title, version):
    need(title in SUPPORTED and folder.name == title, 'title')
    key = profile(folder)
    rows = index(folder, False)
    hashes = {}
    total = 0
    with zipfile.ZipFile(dest, 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as z:
        for p in files(folder):
            if p.suffix == '.key' and p.name not in rows:
                continue
            if p.suffix == '.spv':
                a,b=p.stem.split('_')
                if not (folder/f'0x{stage_id(int(a,16),int(b)):016x}.meta').is_file():
                    continue
            total += p.stat().st_size
            need(total <= MAX and p.stat().st_size <= 16<<20, 'export size')
            data = p.read_bytes()
            hashes[p.name] = hashlib.sha256(data).hexdigest()
            z.writestr(title+'/'+p.name, data)
        z.writestr('recipes174.json', json.dumps(dict(title=title,version=version,files=hashes)))
    return len(rows), key


def latest(storage, title, version):
    candidates = []
    for root in storage.iterdir():
        if not BUCKET.fullmatch(root.name) or not root.is_dir():
            continue
        marker = root/'last174'
        if marker.is_file() and marker.read_text() not in (title+' '+version,title+' '+canonical181(version),title+' '+canonical181(version).lstrip('0')):
            continue
        folders = [recipes(root,title)]
        for home in (root/'r73').glob('*'):
            if BUCKET.fullmatch(home.name) and (active:=current(home,title,repair=False)):
                folders.append(recipes(active,title))
        for folder in folders:
            if (folder/'profile.bin').is_file() and any(folder.glob('*.key')):
                candidates.append((marker.stat().st_mtime_ns if marker.exists() else 0,
                                   folder.stat().st_mtime_ns,folder))
    need(candidates, 'no local recipes')
    return max(candidates)[-1]


def catalog(path):
    with path.open('rb') as f:
        magic, stride, count, words, size = struct.unpack('<5I',f.read(20))
        need(magic == 0x137c0001 and count <= 183500 and
             20+stride*words+size*4 == path.stat().st_size <= 192<<20, 'WAD catalog')
        f.seek(stride*words,1)
        ids = []
        for _ in range(count):
            seed, code, stream = struct.unpack('<QII',f.read(16))
            ids.append(seed)
            f.seek(4*(code+stream),1)
        need(f.tell()==path.stat().st_size,'WAD bounds')
        return ids


def rank(rows, ids):
    # Exact 64-bit IDs only. Preserve every recipe and permutation.
    pos = {h:i for i,h in enumerate(dict.fromkeys(ids))}
    def score(name):
        hits = [pos[h] for h in rows[name] if h in pos]
        return (0 if len(hits)==len(rows[name]) else 1 if hits else 2,
                max(hits,default=len(pos)),name)
    ordered = sorted(rows,key=score)
    return ordered, [sum(score(n)[0]==i for n in ordered) for i in range(3)]


def migrate(owner, target):
    """Only seed an empty region from one unambiguous local source."""
    if target not in SUPPORTED or not owner.is_dir() or owner.is_symlink():
        return False
    suffixes = ('', '.memory')
    if any((owner/(target+s)).exists() for s in suffixes):
        return False
    candidates = [t for t in SUPPORTED if (owner/t).is_dir()
                  and any(f.is_file() for f in (owner/t).rglob('*'))]
    if len(candidates) != 1:
        return False
    source, = candidates
    with tempfile.TemporaryDirectory(dir=owner.parent.parent) as tmp:
        moves = []
        for suffix in suffixes:
            old = owner/(source+suffix)
            if not old.exists():
                continue
            need(not old.is_symlink() and not any(f.is_symlink() for f in old.rglob('*')),
                 'linked save')
            copy = Path(tmp)/(target+suffix)
            shutil.copytree(old,copy)
            moves.append((copy,owner/copy.name))
        committed = []
        try:
            for src,dst in moves:
                need(not dst.exists(),'save changed')
                src.rename(dst)
                committed.append((src,dst))
        except Exception:
            for src,dst in reversed(committed):
                dst.rename(src)
            raise
    print('GOW174 copied save',source,target,file=sys.stderr)
    return True


def learned176(trained=False,entry=None):
    import base64, zlib
    from gow175_model import TABLE, SHA256
    if trained:
        import gow175_model as model
        if hasattr(model,'TABLE229'):
            TABLE,SHA256=model.TABLE229,model.SHA229
    if entry is not None:
        TABLE,SHA256=entry
    raw=zlib.decompress(base64.b64decode(TABLE,validate=True))
    need(hashlib.sha256(raw).hexdigest()==SHA256,'learned state integrity')
    magic,n,count=struct.unpack_from('<III',raw)
    need(magic==176 and 0<n<=183500 and 0<count<=183500,'model')
    offset=156
    stages={}
    for _ in range(n):
        key,seed,_,_,perm,words=struct.unpack_from('<QQQQII',raw,offset)
        need(key==stage_id(seed,perm) and 16<=words<=65536 and key not in stages,'stage')
        end=offset+332+4*words
        stages[key]=(seed,raw[offset:end])
        offset=end
    keys={}
    for _ in range(count):
        name,size=struct.unpack_from('<QI',raw,offset)
        need(size in (16,1604,1612),'key')
        ids=set(struct.unpack_from('<Q' if size==16 else '<6Q',raw,offset+20))-{0}
        filename=('c' if size==16 else 'g')+f'_0x{name:016x}.key'
        need(ids and all(k in stages for k in ids) and filename not in keys,'dependency')
        end=offset+12+size
        keys[filename]=(ids,raw[offset:end])
        offset=end
    need(offset==len(raw),'model extent')
    return raw[12:156],stages,keys


def targets230(kinds):
    """Reserve exact WAD and executable programs even when the regional scan is off."""
    import gow175_model as model
    extra={}
    for title,version,table,sha in getattr(model,'BANKS229',()):
        _,stages,_=learned176(entry=(table,sha))
        for seed,row in stages.values():
            kind={0:65,1:69,6:81}[row[56]]
            need(extra.setdefault(seed,kind)==kind,'conflicting shader kinds')
    kinds.update(extra)
    return kinds


def seed_orphans177(donor,target):
    # A stopped session may have written stage pairs before the first key.
    # Only the private, matching runtime bucket is a donor. Never move the originals.
    if not os.getenv('GOW137_WAD') or donor.is_symlink():
        return
    src=donor/'profile.bin'
    if src.stat().st_size!=144:
        return
    data=src.read_bytes()
    profile,stages,_=learned176()
    bucket=os.getenv('GOW131_CACHE_ID','')
    if (not BUCKET.fullmatch(bucket) or data[:38]!=profile[:38] or
            data[38:102]!=bucket.encode() or data[102:]!=profile[102:]):
        return
    known=set(catalog(Path(os.environ['GOW137_WAD'])))
    count=0
    for key,(seed,row) in stages.items():
        if seed in known:
            continue
        perm=struct.unpack_from('<I',row,32)[0]
        meta=donor/f'0x{key:016x}.meta'
        binary=donor/f'0x{seed:016x}_{perm}.spv'
        if any(p.is_symlink() or not p.is_file() or not 0<p.stat().st_size<=16<<20
               for p in (meta,binary)):
            continue
        check_cancel()
        with meta.open('rb') as f:
            if f.read(316)!=struct.pack('<IIQQ',12,142,key,perm)+row[40:332]:
                continue
        if not count:
            shutil.copyfile(src,target/src.name)
        for path in (meta,binary):
            shutil.copyfile(path,target/path.name)
        count+=1
    print('GOW177 retained local stage pairs',count,file=sys.stderr)


def source_profiles229(root,title,version):
    # Resolve only committed app-private generations of the same title/update.
    # The renderer rechecks the compiler profile and each module fingerprint.
    if not BUCKET.fullmatch(root.name) or root.is_symlink():
        return
    for other in sorted(root.parent.iterdir()):
        if other==root or other.is_symlink() or not BUCKET.fullmatch(other.name):
            continue
        try:
            stamp=other/'last174'
            if stamp.is_symlink() or stamp.read_text().split()!=[title,version]:
                continue
            for home in (other/'r73').glob('*'):
                if not BUCKET.fullmatch(home.name) or home.resolve()!=home:
                    continue
                gen=current(home,title,repair=False,refs=('active',))
                if gen:
                    folder=recipes(gen,title)
                    if folder.resolve()==folder and profile(folder)==other.name:
                        yield folder
        except (ValueError, OSError, KeyError, TypeError):
            continue


def register_sources229(root,target,title,version):
    dest=target.parents[2]
    if (dest.parent.parent!=root/'r73' or not (dest/'building').is_file()
            or str(dest)!=os.getenv('GOW123_ROOT')):
        return
    dirs=list(source_profiles229(root,title,version))
    atomic(dest/'sources229',''.join(str(src)+'\n' for src in dirs))
    print('GOW229 local profile sources',len(dirs),file=sys.stderr)


def prepare175(root,title,version,wad,target=None,output=None):
    if not learned_title179(title,version) or not wad.is_file():
        return
    if target is None and (root/'incoming174'/title/'selected').exists():
        return
    import gow175_model as model
    known=set(catalog(wad))
    siblings=False
    if target is None:
        siblings=next(source_profiles229(root,title,version),None) is not None
    elif os.getenv('GOW123_ROOT'):
        sources=Path(os.environ['GOW123_ROOT'])/'sources229'
        siblings=sources.is_file() and sources.stat().st_size>0
    banks=getattr(model,'BANKS229',()) if os.getenv('GOW229_PRESET') else ()
    if banks:
        # Prefer the matching title. Each bank retains its original profile,
        # fingerprint, specialization and slot namespace until native validation.
        records=sorted(banks,key=lambda b:(b[0]!=title,canonical181(b[1])!=canonical181(version)))
        models=(learned176(entry=row[2:]) for row in records)
    else:
        models=(learned176(),)
    parts=[]
    for profile,stages,keys in models:
        chunk=select229(known,target,profile,stages,keys,siblings)
        if chunk:
            parts.append(chunk)
    if not parts:
        return
    raw=b''.join(parts)
    print('GOW229 preset=%s internal=%s banks=%d candidates=%d' %
          (os.getenv('GOW229_PRESET','unknown'),os.getenv('GOW229_INTERNAL','unknown'),
           len(parts),sum(struct.unpack_from('<I',x,8)[0] for x in parts)),file=sys.stderr)
    sha=hashlib.sha256(raw).hexdigest()
    path=output or wad.parent/('state176-'+sha)
    if not path.is_file() or digest(path)!=sha:
        with tempfile.NamedTemporaryFile(dir=path.parent,delete=False) as f:
            f.write(raw)
            f.flush()
            os.fsync(f.fileno())
        Path(f.name).replace(path)
    need(digest(path)==sha,'offline model readback')
    return path


def select229(known,target,profile,stages,keys,siblings=False):
    hit={k for k,(seed,_) in stages.items() if seed in known}
    local=set()
    names=set()
    if target is not None:
        # Use the selected generation only. Never mix profiles or dereference
        # guest pointers. Native replay verifies each binary and specialization.
        if not (target/'profile.bin').is_file():
            return
        saved=(target/'profile.bin').read_bytes()
        # This only selects candidates. Native replay compares the saved
        # profile to the active GPU before reading local modules. Check
        # the ABI and nonzero SPIR-V version, independent of the reference.
        if len(saved)!=144 or not struct.unpack_from("<I",saved,12)[0]:
            return
        names={p.name for p in target.iterdir() if not p.is_symlink() and p.is_file()}
        for k,(seed,row) in stages.items():
            perm=struct.unpack_from('<I',row,32)[0]
            if f'0x{k:016x}.meta' in names and f'0x{seed:016x}_{perm}.spv' in names:
                local.add(k)
    available=set(stages) if siblings else hit|local
    selected=[]
    used=set()
    mixed=0
    for name,(ids,record) in keys.items():
        if name not in names and ids<=available:
            mixed+=int(not ids<=hit)
            used.update(ids)
            selected.append(record)
    if not selected:
        return
    raw=struct.pack('<III',176,len(used),len(selected))+profile
    raw+=b''.join(stages[k][1] for k in sorted(used))+b''.join(selected)
    print('GOW177 candidate keys',len(selected),'stages',len(used),'requireLocal',mixed,file=sys.stderr)
    return raw


def broad180(keys):
    # Emit witnesses only. The renderer must find all three in the active
    # profile and reconstruct the recipe from those local records.
    groups={}
    for _,row in keys.values():
        if len(row)!=1624 or row[12:20]!=struct.pack('<II',13,0):
            continue
        ps,tc,te,vs,gs,cs=struct.unpack_from('<6Q',row,20)
        if ps and vs and not (tc or te or gs or cs):
            groups.setdefault(row[68:],{}).setdefault(ps,{})[vs]=row[:8]
    votes={}
    for index180,group in enumerate(groups.values()):
        for ps,vertices in group.items():
            for other,neighbors in group.items():
                if ps==other:
                    continue
                for vs in sorted(vertices.keys() & neighbors.keys()):
                    for new in sorted(neighbors.keys()-vertices.keys()):
                        witnesses=votes.setdefault((index180,ps,new),[])
                        witnesses.append(vertices[vs]+neighbors[vs]+neighbors[new])
    return b''.join(w for paths in sorted(votes.values(),key=len,reverse=True) for w in paths)


def expand181(stages,keys):
    # Keep all original witnesses. Only extend within a VS family whose
    # runtime and binding layout match, using two real local records.
    base=broad180(keys)
    groups={}
    for _,row in keys.values():
        if len(row)!=1624 or row[12:20]!=struct.pack('<II',13,0):
            continue
        ps,tc,te,vs,gs,cs=struct.unpack_from('<6Q',row,20)
        if ps and vs and not (tc or te or gs or cs):
            groups.setdefault(row[68:],{}).setdefault(ps,{})[vs]=row[:8]
    extra=[]
    for g in groups.values():
        family={}
        for edges in g.values():
            for vs,key in edges.items():
                seed,row=stages[vs]
                family.setdefault((seed,row[40:332]),{})[vs]=key
        for ps,edges in g.items():
            linked=set().union(*(e.keys() for e in g.values() if not edges.keys().isdisjoint(e)))
            seen=set(linked)
            for vs,key in edges.items():
                seed,row=stages[vs]
                for new,witness in family[seed,row[40:332]].items():
                    if new not in seen:
                        extra.append(key+bytes(8)+witness)
                        seen.add(new)
    return base+b''.join(extra[:max(0,183500-len(base)//24)])


def material_mask193(index,stages,keys,paths):
    """Return only a removal mask for optional, locally witnessed candidates."""
    from collections import Counter,defaultdict
    vertices=defaultdict(set)
    for n,(ps,vs,_,_) in enumerate(index.groups()):
        if n%256==0:
            check_cancel()
        for h in ps:
            vertices[h].update(vs)
    ids={}
    for _,row in keys.values():
        if len(row)==1624:
            ids[row[:8]]=struct.unpack_from('<Q16xQ',row,20)
    pairs=[(ids[paths[i:i+8]][0],ids[paths[i+16:i+24]][1])
           for i in range(0,min(len(paths),183500*24),24)]
    votes=Counter(pairs)
    keep=bytearray((len(pairs)+7)//8)
    for i,(ps,vs) in enumerate(pairs):
        h,j=stages[ps][0],stages[vs][0]
        # Keep shared programs supported by independent paths. Incomplete
        # material data must never suppress a source we could not inspect.
        if (not vertices.get(h) or j not in index.info or j in vertices[h]
                or votes[ps,vs]>1):
            keep[i//8]|=1<<(i%8)
    return [hashlib.sha256(paths).hexdigest(),keep.hex()]


def compact193(paths,wad):
    # Only filter records already inside the native reader's original window.
    # A missing mask, a foreign model or a stale plan falls back to all paths.
    if not wad or os.getenv('GOW193_FULL')=='1':
        return paths
    try:
        path=Path(wad).parent/'selected187'
        if path.is_symlink() or path.stat().st_size>183500*40:
            return paths
        _,_,(expected,encoded)=json.loads(path.read_text())[:3]
        if expected!=hashlib.sha256(paths).hexdigest():
            return paths
        keep=bytes.fromhex(encoded)
        n=min(len(paths)//24,183500)
        if len(keep)!=(n+7)//8:
            return paths
        return b''.join(paths[i*24:i*24+24] for i in range(n)
                        if keep[i//8]&(1<<(i%8)))
    except (OSError,ValueError,TypeError,RecursionError):
        return paths


def plan_size202(stages, budget):
    # Each PS table comes from a frozen record. Bound allocations by
    # the largest legal donor, with space for every proposal.
    largest=max((len(row)-332 for _,row in stages.values() if not row[56]),default=0)
    return 20+(324+328+largest)*budget


def predicted201(wad, stages=None):
    # The hash binds the ranked stream to the selection, including the WAD
    # timestamps, profile reference, region and frozen model identity.
    if not wad or os.getenv('GOW187_DISABLE')=='1':
        return b''
    folder=Path(wad).parent
    meta=folder/'selected187'
    path=folder/'predictions201'
    try:
        if (path.is_symlink() or meta.is_symlink() or meta.stat().st_size>183500*40
                or path.stat().st_size>plan_size202(stages if stages is not None else learned176()[1],183500)):
            return b''
        sha=json.loads(meta.read_text())[3]
        data=path.read_bytes()
        if hashlib.sha256(data).hexdigest()!=sha:return b''
        magic,states,n=struct.unpack_from('<8sII',data)
        if not 0<states<=n<=183500:return b''
        end=16+states*304
        if magic==b'GOW202V1':
            count=struct.unpack_from('<I',data,end)[0]
            if count>n:return b''
            end+=4
            for j in range(count):
                words=struct.unpack_from('<I',data,end+44)[0]
                if not 16<=words<=65536:return b''
                end+=328+4*words
            print('GOW180 WAD fragmentTemplates=%d'%count,file=sys.stderr)
        elif magic!=b'GOW201V1':return b''
        if len(data)!=end+n*20:return b''
        print('GOW180 WAD proposals=%d states=%d'%(n,states),file=sys.stderr)
        return data
    except (OSError,IndexError,KeyError,ValueError,TypeError,struct.error):
        return b''


def main(args):
    action = args[0]
    if action in ('import','export'):
        _, storage, archive, title, version = args
        storage, archive = Path(storage),Path(archive)
        need(title in SUPPORTED and re.fullmatch(r'[0-9.]{1,12}',version), 'game')
        result = (install(archive,storage,title,version) if action=='import' else
                  export_zip(latest(storage,title,version),archive,title,version))
        print(result[0],result[1][:12])
        return
    from prepare import read_sfo
    _,game,root,cache,wad,plan=args
    sfo=read_sfo(Path(game)/'sce_sys/param.sfo') or {}
    title,version=sfo.get('TITLE_ID'),sfo.get('APP_VER')
    if action=='game':
        migrate(Path(cache)/'savedata'/'1',sfo.get('INSTALL_DIR_SAVEDATA') or title)
    need(title in SUPPORTED and version, 'game')
    root=Path(root)
    if action=='train':
        model=prepare175(root,title,version,Path(wad))
        if model:
            print(model)
        return
    atomic(root/'last174', title+' '+version)
    if action=='game':
        return
    if action=='complete':
        selected = root/'incoming174'/title/'selected'
        if selected.is_file() and pending(root,title,version) and not (selected.parent/"retry229").exists():
            selected.replace(selected.parent/'applied')
        return
    if (action=='precompile' and plan and os.getenv('GOW165_TURNIP') and
            learned_title179(title,version) and Path(__file__).with_name('gow175_model.py').is_file()):
        try:
            _,stages,keys=learned176()
            paths=compact193(expand181(stages,keys),wad)
            Path(plan+'.broad').write_bytes(predicted201(wad,stages)+paths)
        except (OSError,ValueError,struct.error) as err:
            print('GOW180 optional plan skipped',type(err).__name__,file=sys.stderr)
    target=Path(cache)/'cache'/title
    if action=='precompile' and os.getenv('GOW123_ROOT') and target.is_dir():
        dest=Path(os.environ['GOW123_ROOT'])
        if target==recipes(dest,title) and (dest/'building').is_file():
            register_sources229(root,target,title,version)
            rows,_=_scan229(target,False)
            for key in target.glob('*.key'):
                if key.name not in rows:
                    print('GOW229 invalid donor',key.name,file=sys.stderr)
                    key.unlink()
    source=pending(root,title,version)
    if source:
        try:
            good=merge(source,target)
            if len(good)!=len(index(source,False)):
                atomic(source.parent/'retry229',source.name)
            else:
                (source.parent/'retry229').unlink(missing_ok=True)
        except ValueError:
            # Preserve the live cache and allow a subsequent normal precompile.
            marker = source.parent/'selected'
            if marker.read_text().split()[0] == source.name:
                marker.replace(source.parent/'conflict')
            raise
        print('GOW174 offline import',title,root.name[:12],file=sys.stderr)
    if target.is_dir() and Path(wad).is_file():
        # Re-select after generation choice and import. No new keys is a normal warm hit.
        if (target/'profile.bin').is_file() and Path(__file__).with_name('gow175_model.py').is_file():
            try:
                output=Path(plan+'.state')
                output.unlink(missing_ok=True)
                if not prepare175(root,title,version,Path(wad),target,output):
                    output.touch()
            except (ValueError,OSError,struct.error) as err:
                print('GOW177 optional join skipped',type(err).__name__,file=sys.stderr)
        try:
            rows=index(target,False)
            names, counts=rank(rows,catalog(Path(wad)))
        except (ValueError, OSError, struct.error) as err:
            print('GOW174 no priority plan',type(err).__name__,file=sys.stderr)
            return
        atomic(Path(plan),'\n'.join(names)+'\n')
        print('GOW174 WAD complete=%d partial=%d other=%d'%tuple(counts),file=sys.stderr)


if __name__=='__main__':
    main(sys.argv[1:])
