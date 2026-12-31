"""Private per-profile R73 generations. The shell owns the open lock across execs."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import sys
import tempfile

TITLE = 'CUSA07408'
SUPPORTED = {TITLE, 'CUSA07410', 'CUSA07411', 'CUSA07412'}
POLICY = 'r73-offline-v1'


def atomic(path, text):
    tmp = path.with_name(path.name + '.tmp')
    with tmp.open('w') as out:
        out.write(text)
        out.flush()
        os.fsync(out.fileno())
    os.replace(tmp, path)
    fd = os.open(path.parent, os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda: f.read(1048576), b''):
            h.update(block)
    return h.hexdigest()


def recipes(root, title=TITLE):
    if title not in SUPPORTED:
        raise ValueError('invalid cache title')
    return root / 'runtime' / 'cache' / title


def slot(root, title=TITLE):
    files = list((recipes(root, title) / 'driver-v1').glob('*/0.bin'))
    if len(files) != 1:
        raise ValueError('missing or ambiguous primary cache')
    f = files[0]
    if f.is_symlink() or not f.is_file() or f.stat().st_size <= 80:
        raise ValueError('invalid slot size')
    with f.open('rb') as inp:
        magic, vendor, device, driver, uuid, size, _ = struct.unpack('<4I16sQQ', inp.read(48))
        header, version, vid, did, cache_uuid = struct.unpack('<4I16s', inp.read(32))
    # DriverCacheFile also verifies the payload checksum and current Vulkan identity.
    if (magic != 0x31434447 or size + 48 != f.stat().st_size or
            not 32 <= header < size or version != 1 or
            (vid, did, cache_uuid) != (vendor, device, uuid)):
        raise ValueError('invalid Vulkan header')
    return dict(sha=digest(f), vendor=vendor, device=device, driver=driver, uuid=uuid.hex(),
                profile=digest(recipes(root, title) / 'profile.bin'))


def current(home, title=TITLE, repair=True, refs=('active', 'previous'), salvage=False):
    for name in refs:
        ref = home / name
        if not ref.is_file():
            continue
        try:
            generation = ref.read_text().strip()
            if not re.fullmatch(r'gen-[a-z0-9_]+', generation):
                raise ValueError('invalid reference')
            path = home / generation
            if path.is_symlink() or (path/'booting').exists() or (path/'failed').exists():
                raise ValueError('incomplete boot or failed restore')
            manifest = json.loads((path/'manifest').read_text())
            if manifest['profile_id'] != home.name or manifest['slot'] != slot(path, title):
                raise ValueError('cache changed')
            if sum(1 for _ in recipes(path, title).glob('*.key')) < manifest['count']:
                if not salvage:
                    raise ValueError('missing recipes')
                print('GOW229 salvage remaining offline recipes',file=sys.stderr)
            return path
        except (OSError, ValueError, KeyError, TypeError) as err:
            print('GOW123 rollback', name, err, file=sys.stderr)
            if repair:
                ref.unlink(missing_ok=True)
    return None


def recover_checkpoint(home, legacy, path, title):
    """Recover a cold offline snapshot only. Native restore verifies payload and hardware."""
    from pipelines174 import profile, check_cancel
    if not re.fullmatch(r'gen-[a-z0-9_]+', path.name) or path.is_symlink():
        return False
    if any((path/name).exists() for name in ('failed','booting','manifest')):
        return False
    if not all((path/name).is_file() and not (path/name).is_symlink()
               for name in ('building','saved','title')):
        return False
    folder = recipes(path,title)
    if ((path/'title').read_text()!=title or folder.resolve()!=recipes(path.resolve(),title)
            or (folder/'profile.bin').is_symlink() or profile(folder)!=legacy.name):
        return False
    binary, = (folder/'driver-v1').glob('*/0.bin')
    side = binary.with_name('completed196')
    if (binary.resolve() != path.resolve() / binary.relative_to(path) or side.is_symlink() or
            not side.is_file() or side.stat().st_size > 16 << 20):
        return False
    snapshot, signature, count, *tags, check = map(int,side.read_bytes().split())
    with binary.open('rb') as stream:
        stream.seek(40)
        if not snapshot or struct.unpack('<Q',stream.read(8))[0]!=snapshot:
            return False
    if not count or count!=len(tags) or len(set(tags))!=count:
        return False
    # Same checksum as Gow196::Progress::Restore. Native code additionally
    # compares the signature with the active profile before skipping any key.
    total = snapshot
    for tag in [signature, *tags]:
        if not 0 <= tag < 1 << 64:
            return False
        total = ((total ^ tag)*1099511628211) & ((1 << 64)-1)
    keys = sum(1 for _ in folder.glob('*.key'))
    if check!=total or not keys or count<keys:
        return False
    verify_recipes194(folder,keys)
    manifest = dict(profile_id=home.name,count=keys,slot=slot(path,title),loaded=keys,total=keys)
    check_cancel()
    atomic(path/'manifest',json.dumps(manifest))
    atomic(home/'resume196',path.name)
    (path/'building').unlink(missing_ok=True)
    print('GOW222 recovered offline checkpoint keys=%d' % count,file=sys.stderr)
    return True


def begin(home, legacy, action, title=TITLE):
    prior = current(home, title, salvage=action=='precompile')
    if action == 'game':
        if prior:
            atomic(prior/'booting', 'pending')
        return prior
    # Partial generations seed offline work only. Gameplay retains its last complete snapshot.
    resume = current(home, title, refs=('resume196',))
    if resume:
        prior = resume
    for stale in home.glob('gen-*'):
        if (stale/'building').is_file() and not stale.is_symlink():
            if stale == prior:
                continue
            if not prior and action == 'precompile' and (stale/'saved').is_file():
                try:
                    if recover_checkpoint(home,legacy,stale,title):
                        prior = resume = stale
                        continue
                except (ValueError,struct.error,FileNotFoundError) as exc:
                    print('GOW222 invalid checkpoint',exc,file=sys.stderr)
                except OSError as exc:
                    # Leave a potentially recoverable snapshot intact on transient I/O failure.
                    print('GOW222 checkpoint deferred',exc,file=sys.stderr)
                    continue
            shutil.rmtree(stale)
    donor = recipes(prior or legacy, title)
    incoming = os.getenv('GOW174_INCOMING')
    if incoming and not any(donor.glob('*.key')):
        donor = Path(incoming)
    cold175 = (not any(donor.glob("*.key")) and not incoming and not prior and title in SUPPORTED and
               action == 'precompile' and os.getenv('GOW175_MODEL'))
    if not any(donor.glob('*.key')) and not cold175:
        # Let the standard cache seed from compatible buckets or compile the
        # renderer's built-in pipelines without creating an empty generation.
        return None
    dest = Path(tempfile.mkdtemp(prefix='gen-', dir=home))
    (dest/'building').touch()
    atomic(dest/'title', title)
    target = recipes(dest, title)
    target.mkdir(parents=True)
    (dest/'mesa').mkdir()
    if prior and (resume or os.getenv('GOW137_INCREMENTAL') == '1' or
                  any((donor/'driver-v1').glob('*/completed196'))):
        # Only import the primary of a verified offline generation. Never
        # restore unverified gameplay state into the serial IR3 search.
        src, = (donor/'driver-v1').glob('*/0.bin')
        dst = target / src.relative_to(donor)
        dst.parent.mkdir(parents=True)
        shutil.copyfile(src, dst)
        if digest(dst) != slot(prior, title)['sha']:
            raise ValueError('offline primary changed')
        side = src.with_name('completed196')
        if side.is_file() and not side.is_symlink():
            try:
                shutil.copyfile(side,dst.with_name(side.name))
            except OSError as exc:
                print('GOW_CACHE_WARNING phase=index-copy errno=%s' % exc.errno,file=sys.stderr)
        atomic(dest/'seed137', 'verified')
    # Keep gameplay bytes separate from verified generations. Pass only
    # a private path. Native checks the device, driver, UUID and profile.
    if os.getenv('GOW137_INCREMENTAL')=='1' and not cold175 and donor==recipes(prior or legacy,title):
        if (donor/'driver-v1').is_dir() and not (donor/'driver-v1').is_symlink():
            atomic(dest/'played181',str(donor/'driver-v1'))
    if cold175:
        atomic(dest/'cold175','pending')
        if (donor/'profile.bin').is_file() and not (donor/'profile.bin').is_symlink():
            from pipelines174 import seed_orphans177
            seed_orphans177(donor,target)
    if donor.is_dir() and not cold175:
        for src in donor.iterdir():
            if src.name != 'profile.bin' and src.suffix not in ('.meta','.spv','.key'):
                continue
            if src.is_symlink() or not src.is_file() or not src.stat().st_size:
                if src.name=='profile.bin':
                    raise ValueError('invalid profile')
                print('GOW229 invalid donor file',src.name,file=sys.stderr)
                continue
            shutil.copyfile(src, target/src.name)
    print('GOW123 donor', (prior.name if prior else 'legacy'), 'keys',
          sum(1 for _ in target.glob('*.key')), file=sys.stderr)
    return dest


def verify_recipes194(folder, expected):
    from pipelines174 import index,check_cancel
    rows=index(folder,strict=False)
    if len(rows)!=expected:
        raise ValueError('offline recipe dependencies missing')
    files=0
    for path in folder.iterdir():
        if path.suffix not in ('.spv','.meta','.key') and path.name!='profile.bin':
            continue
        check_cancel()
        if path.is_symlink() or not path.is_file():
            raise ValueError('invalid recipe path')
        with path.open('rb') as stream:
            os.fsync(stream.fileno())
        files+=1
    fd=os.open(folder,os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)
    print('GOW194 recipes_verified=%d files_synced=%d' % (len(rows),files),file=sys.stderr)


def optional229(dest,folder):
    """Admit only completed graphics builds with every stage on this disk."""
    from pipelines174 import _scan229, NAME, check_cancel
    pending=dest/'optional229'
    if pending.is_symlink() or not pending.is_dir():
        return 0
    _,stages=_scan229(folder,False)
    accepted=conflicts=missing=0
    for src in pending.glob('*.key'):
        check_cancel()
        if not NAME.fullmatch(src.name) or not src.name.startswith('g_') or src.is_symlink():
            continue
        out=folder/src.name
        if out.is_symlink() or out.exists():
            conflicts+=1
            continue
        if not src.is_file() or src.stat().st_size!=1612:
            missing+=1
            continue
        data=src.read_bytes()
        version,kind,*ids=struct.unpack_from('<II6Q',data)
        if (version!=13 or kind or not any(ids) or any(i and i not in stages for i in ids)
                or any(struct.unpack_from('<Q',data,i)[0]>32 for i in (872,1264,1528))
                or any(data[1584:1600])):
            missing+=1
            continue
        try:
            with src.open('rb') as f:
                os.fsync(f.fileno())
            src.rename(out)
        except OSError as exc:
            print('GOW229 deferred',src.name,exc,file=sys.stderr)
            missing+=1
            continue
        if out.read_bytes()!=data:
            out.rename(src)
            missing+=1
            continue
        accepted+=1
    print('GOW229 optional restored-ready=%d occupied=%d deferred=%d' %
          (accepted,conflicts,missing),file=sys.stderr)
    return accepted


def promote(dest, result):
    home = dest.parent
    if not (dest/'building').is_file() and not (dest/'saved').is_file():
        raise ValueError('not a pending generation')
    title = (dest/'title').read_text()
    source = result if result.is_file() else dest/'result196'
    report = dict(line.split('=',1) for line in source.read_text().splitlines())
    n = int(report['total'])
    loaded = int(report['loaded'])
    if report['status'] not in ('complete','partial') or not 0 < loaded <= n:
        raise ValueError('incomplete offline result')
    folder = recipes(dest,title)
    count = sum(1 for _ in folder.glob('*.key'))
    expected = dest/'expected195'
    if expected.is_symlink():
        raise ValueError('invalid expected count')
    required = int(expected.read_text()) if expected.exists() else n
    if required != n and not count:
        raise ValueError('offline reconstructed recipes missing before promotion')
    mandatory229=loaded
    extra=0
    partial = report['status']=='partial' or loaded != n or count != n or required != n
    if os.getenv('GOW3_PRECOMPILE_ONLY')=='1':
        if not partial:
            extra=optional229(dest,folder)
            count+=extra
            loaded+=extra
            n+=extra
        try:
            verify_recipes194(folder,count)
        except (ValueError,struct.error,OSError) as exc:
            print('GOW_CACHE_WARNING phase=recipes',exc,file=sys.stderr)
            partial = True
    manifest = dict(profile_id=home.name, count=count, slot=slot(dest, title), loaded=loaded,
                    mandatory229=mandatory229,optional229=extra,
                    total=max(n,count,required))
    if not (dest/'saved').is_file():
        print('GOW_CACHE_WARNING phase=marker verified slot',file=sys.stderr)
    atomic(dest/'manifest', json.dumps(manifest))
    # Reopen the committed manifest and cache before switching generations.
    if json.loads((dest/'manifest').read_text()) != manifest or slot(dest, title) != manifest['slot']:
        raise ValueError('offline cache changed before promotion')
    cancel = os.getenv('GOW111_CANCEL')
    if cancel and Path(cancel).exists():
        raise SystemExit(80)
    if partial:
        try:
            atomic(result,'status=partial\nloaded=%d\ntotal=%d\n' % (loaded,manifest['total']))
        except OSError as exc:
            print('GOW_CACHE_WARNING phase=report errno=%s' % exc.errno,file=sys.stderr)
        (dest/'building').unlink(missing_ok=True)
        old_resume = current(home,title,refs=('resume196',))
        atomic(home/'resume196',dest.name)
        if old_resume and old_resume != dest and old_resume != current(home,title):
            shutil.rmtree(old_resume,ignore_errors=True)
        print('GOW196 progress saved %d/%d' % (loaded,manifest['total']),file=sys.stderr)
        return
    old = current(home, title)
    if old:
        atomic(home/'previous', old.name)
    (dest/'building').unlink(missing_ok=True)
    atomic(home/'active', dest.name)
    (home/'resume196').unlink(missing_ok=True)
    print('GOW194 verified generation=%s keys=%d bytes=%d sha256=%s' %
          (dest.name,n,next((recipes(dest,title)/'driver-v1').glob('*/0.bin')).stat().st_size,
           manifest['slot']['sha']),file=sys.stderr)
    print('GOW123 published', dest.name, 'keys', n, 'uuid', manifest['slot']['uuid'],
          file=sys.stderr)
    # Only retire our own completed generations after a successful switch.
    for p in home.glob('gen-*'):
        if p not in (old, dest) and not p.is_symlink() and (p/'manifest').is_file():
            shutil.rmtree(p, ignore_errors=True)


def starter170(folder, game, helper):
    # This catalog is optional and private. The companion commits by rename.
    # It cannot overwrite the manually prepared full catalog.
    import subprocess
    folder = folder / 'start170'
    folder.mkdir(exist_ok=True)
    target = folder / 'starter'
    if not target.exists():
        subprocess.Popen([helper, game, str(target), '--starter'],
                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL, close_fds=True)
    return target


# Only a pinned recipe archive may enter the native deserializer. No
# driver binaries, old generations or files selected by archive paths.
RECIPE173 = '11e28417814a4026a73ecaec3d2c4ac203d7958b0d749239acdb02e81b6a5862'


def seed173(source, root, title, version):
    import zipfile
    import fcntl
    if title != TITLE or version != '01.35' or not re.fullmatch('[0-9a-f]{64}', root.name):
        return False
    target = recipes(root, title)
    if target.exists() or not source.is_file() or source.stat().st_size > 64 << 20:
        return False
    with (root/'import173.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if target.exists() or shutil.disk_usage(root).free < 384 << 20:
            return False
        # Snapshot before verification to exclude replacement on shared storage.
        with tempfile.TemporaryFile(dir=root) as tmp, source.open('rb') as inp:
            sha = hashlib.sha256()
            for chunk in iter(lambda: inp.read(1 << 20), b''):
                if tmp.tell()+len(chunk) > 64 << 20:
                    return False
                sha.update(chunk)
                tmp.write(chunk)
            if sha.hexdigest() != RECIPE173:
                return False
            tmp.seek(0)
            with zipfile.ZipFile(tmp) as z:
                profile = z.read(title+'/profile.bin')
                if root.name.encode() not in profile:
                    return False
                target.parent.mkdir(parents=True, exist_ok=True)
                with tempfile.TemporaryDirectory(dir=target.parent) as scratch:
                    dest = Path(scratch)/title
                    dest.mkdir()
                    for entry in z.infolist():
                        name = entry.filename.removeprefix(title+'/')
                        if not re.fullmatch(r'profile[.]bin|[gc]_0x[0-9a-f]{16}[.]key|0x[0-9a-f]{16}([.]meta|_[0-9]+[.]spv)', name):
                            continue
                        with z.open(entry) as src, (dest/name).open('xb') as out:
                            shutil.copyfileobj(src, out)
                    if target.exists():
                        return False
                    dest.rename(target)
                    return True


def learned_title179(title,version):
    return (title in SUPPORTED and version in ('01.35','1.35') or
            title=='CUSA07410' and version in ('01.36','1.36'))


def embedded178(game,env,stamps,title=TITLE,version='01.35'):
    # Only scan the installed reference image. Never use the patched runner,
    # a downloaded cache or an executable selected by an environment variable.
    from gow2018 import SHA, EU138
    if not learned_title179(title,version):
        return
    expected = EU138 if title=='CUSA07410' and version in ('01.36','1.36') else SHA
    exe=game/'eboot.bin'
    try:
        if (not exe.is_symlink() and exe.is_file() and exe.stat().st_size<=128<<20
                and digest(exe)==expected):
            env['GOW178_EMBEDDED']='1'
            stamps.append(('eboot.bin',expected))
    except OSError:
        pass


def viewport_keys232(identity, level):
    """Enumerate the old R106 names for this exact library, UBO ABI and recovery level."""
    driver, sep, ubo = identity.rpartition('-gow131-ubo')
    if not sep or not ubo.isdigit():
        raise ValueError('missing UBO identity')
    def old(preset, internal, output):
        suffix = '-viewport129' if preset in ('360p','480p','540p') else ''
        lines = (driver+suffix+sep+ubo,preset,internal,output,level)
        return hashlib.sha256(('\n'.join(lines)+'\n').encode()).hexdigest()
    for mode in ('native','720p','540p','480p','424p','360p'):
        yield old(mode,mode,'native')
    for prefix in ('gsr','fsr'):
        for mode,internal in [('720u','540p'),('720q','480p'),('720q','540p'),
                              ('720b','480p'),('720e','424p'),('720p','360p'),
                              ('1080q','720p'),('1080p','540p')]:
            output = '1280x720' if mode.startswith('720') else '1920x1080'
            yield old(prefix+mode,internal,output)


def shared232(storage, identity, level):
    """Pin one existing bucket in place, keeping native profile bytes and snapshots intact."""
    import fcntl
    shared = hashlib.sha256(f'{identity}\nmulti232\n{level}\n'.encode()).hexdigest()
    keys = {shared, *viewport_keys232(identity,level)}
    storage.mkdir(parents=True,exist_ok=True)
    marker = storage/('.shared-'+shared)
    with (storage/'.select232.lock').open('a') as lock:
        fcntl.flock(lock,fcntl.LOCK_EX)
        if marker.is_file() and not marker.is_symlink():
            selected = marker.read_text().strip()
            if selected in keys and not (storage/selected).is_symlink() and (storage/selected).is_dir():
                return selected
        choices = [(0,0,shared)]
        for key in sorted(keys):
            root = storage/key
            if root.is_symlink() or not root.is_dir():
                continue
            # Selection runs once. Normal restore still checks the manifest,
            # profile, device UUID and driver checksum before using a cache.
            for home in (root/'r73').glob('*'):
                if home.is_symlink() or not re.fullmatch('[0-9a-f]{64}',home.name):
                    continue
                for ref,rank in [('active',4),('previous',3),('resume196',2)]:
                    try:
                        gen=(home/ref).read_text().strip()
                        if not re.fullmatch('gen-[a-z0-9_]+',gen):
                            continue
                        path=home/gen
                        if path.is_symlink() or (path/'failed').exists() or (path/'booting').exists():
                            continue
                        title=(path/'title').read_text().strip()
                        folder=recipes(path,title)
                        data=(folder/'profile.bin').read_bytes()
                        manifest=json.loads((path/'manifest').read_text())
                        if (len(data)==144 and data[38:102]==key.encode() and
                                manifest['profile_id']==home.name and
                                manifest['slot']['profile']==hashlib.sha256(data).hexdigest() and
                                any((folder/'driver-v1').glob('*/0.bin'))):
                            choices.append((rank,int(manifest['count']),key))
                    except (OSError,ValueError,KeyError,TypeError):
                        continue
            for title in SUPPORTED:
                folder=recipes(root,title)
                if (folder/'profile.bin').is_file():
                    choices.append((1,sum(1 for _ in folder.glob('*.key')),key))
                if (root/'incoming174'/title/'selected').is_file():
                    choices.append((1,1,key))
        selected=max(choices)[2]
        if (storage/selected).is_symlink():
            raise ValueError('invalid shared cache path')
        (storage/selected).mkdir(exist_ok=True)
        atomic(marker,selected)
        print('GOW232 shared bucket',selected,'existing recipes',max(choices)[1],file=sys.stderr)
        return selected


def main():
    if sys.argv[1]=='shared232':
        print(shared232(Path(sys.argv[2]),sys.argv[3],sys.argv[4]))
        return
    if sys.argv[1] == 'seed173':
        from prepare import read_sfo
        game, root, *paths = map(Path, sys.argv[2:])
        sfo=read_sfo(game/'sce_sys/param.sfo') or {}
        for source in paths:
            try:
                if seed173(source,root,sfo.get('TITLE_ID'),sfo.get('APP_VER')):
                    print('seeded')
                    break
            except (OSError,ValueError,KeyError) as err:
                print('GOW173 optional recipe import skipped',type(err).__name__,file=sys.stderr)
        return
    if sys.argv[1] == 'wad137':
        import subprocess, fcntl
        from prepare import read_sfo
        _, _, action, game, base, helper = sys.argv
        sfo=read_sfo(Path(game)/'sce_sys/param.sfo') or {}
        title=sfo.get('TITLE_ID')
        if title not in SUPPORTED:
            return
        key=hashlib.sha256(json.dumps([title,sfo.get('APP_VER'),digest(Path(helper))]).encode()).hexdigest()
        folder=Path(base)/'wad137'/key
        folder.mkdir(parents=True,exist_ok=True)
        with (folder/'lock').open('a') as lock:
            fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
            data=folder/'stages'
            manifest=folder/'sha'
            if action=='precompile':
                source=Path(game)
                for part in ('exec','wad','orbis_le'):
                    source=next(x for x in source.iterdir() if x.name.lower()==part)
                stamps=sorted((str(f.relative_to(source)),st.st_size,st.st_mtime_ns) for f in source.rglob('*')
                              if f.suffix.lower()=='.wad' and not f.is_symlink() and f.is_file() and (st:=f.stat()))
                env=os.environ.copy()
                env.pop('GOW176_TARGETS',None)
                env.pop('GOW178_EMBEDDED',None)
                if learned_title179(title,sfo.get('APP_VER')) and Path(__file__).with_name('gow175_model.py').exists():
                    from pipelines174 import learned176
                    _,stages,keys187=learned176()
                    kinds={seed:{0:65,1:69,6:81}[row[56]] for seed,row in stages.values()}
                    if os.getenv('GOW187_DISABLE')!='1':
                        try:
                            from gow187 import prepare
                            runtime=os.getenv('GOW3_GPU_USER_DIR')
                            reference=Path(runtime)/'cache'/title if runtime else None
                            extra=prepare(source,stamps,folder,stages,keys187,
                                          os.getenv('GOW186_REGION',''),reference)
                            kinds.update(extra)
                            print('GOW187 regional sources',len(extra),file=sys.stderr)
                        except (ImportError,ValueError,OSError,struct.error) as err:
                            (folder/'selected187').unlink(missing_ok=True)
                            print('GOW187 exact sources only',type(err).__name__,file=sys.stderr)
                    from pipelines174 import targets230
                    targets230(kinds)
                    print('GOW230 reserved programs',len(kinds),file=sys.stderr)
                    targets=''.join(f'{seed} {kind}\n' for seed,kind in sorted(kinds.items()))
                    atomic(folder/'wanted176',targets)
                    env['GOW176_TARGETS']=str(folder/'wanted176')
                    stamps.append(targets)
                    embedded178(Path(game),env,stamps,title,sfo.get("APP_VER"))
                tag=hashlib.sha256(json.dumps(stamps).encode()).hexdigest()
                meta=folder/'sources'
                if data.is_file() and manifest.is_file() and meta.is_file():
                    fields=meta.read_text().split()
                    if len(fields)==3 and fields[0]==tag and fields[1]==manifest.read_text()==digest(data):
                        if marker:=os.getenv('GOW174_WAD_PATH'):
                            atomic(Path(marker),str(data))
                        print(int(fields[2]))
                        return
                n=int(subprocess.check_output([helper,game,str(data)],text=True,env=env))
                if not 0<n<=183500:
                    raise ValueError('invalid WAD count')
                sha=digest(data)
                atomic(manifest,sha)
                atomic(meta,f'{tag} {sha} {n}')
                if marker:=os.getenv('GOW174_WAD_PATH'):
                    atomic(Path(marker),str(data))
                print(n)
            elif data.is_file() and manifest.is_file() and data.stat().st_size<=192<<20 and digest(data)==manifest.read_text():
                print(data)
            elif action=='game' and os.getenv('GOW170_STARTER')=='1':
                print(starter170(folder, game, helper))
        return
    if sys.argv[1] == 'publish':
        try:
            promote(Path(sys.argv[2]), Path(os.environ['GOW3_PRECOMPILE_RESULT']))
        except (OSError,ValueError,KeyError,struct.error,MemoryError) as exc:
            code = 12 if isinstance(exc,MemoryError) else getattr(exc,'errno',0) or 0
            print('GOW_CACHE_ERROR phase=publish bytes=0 errno=%d vk=0' % code,exc,file=sys.stderr)
            raise
        return
    from prepare import read_sfo
    action, game, root = sys.argv[1:]
    sfo = read_sfo(Path(game)/'sce_sys/param.sfo') or {}
    title = sfo.get('TITLE_ID')
    if title not in SUPPORTED:
        return
    import fcntl
    # This descriptor belongs to the parent shell. A crash releases the lock.
    fcntl.flock(0, fcntl.LOCK_EX | fcntl.LOCK_NB)
    legacy = Path(root)
    options = [os.getenv(k,'') for k in ('GOW111_NO_TAA','GOW62_ANISO_CAP',
               'GOW62_MIP_BIAS','GOW2018_SINGLE_MIP','GOW2018_HDR_PIPELINE')]
    # Low mode switches the TAA algorithm. Its width and height are runtime
    # parameters, so keep the old 720p name for the whole low-mode family.
    if options[0]:
        options[0]='1280x720'
    # Keep existing US profiles. EU updates must never restore US pipelines.
    if title != TITLE:
        options.append(sfo.get('APP_VER', ''))
    identity = hashlib.sha256(json.dumps([POLICY,legacy.name,title,options]).encode()).hexdigest()
    home = legacy/'r73'/identity
    home.mkdir(parents=True, exist_ok=True)
    os.environ.pop('GOW174_INCOMING',None)
    if action == 'precompile' and (legacy/'incoming174'/title/'selected').is_file():
        from pipelines174 import pending
        source = pending(legacy,title,sfo.get('APP_VER'))
        if source:
            os.environ['GOW174_INCOMING'] = str(source)
    path = begin(home, legacy, action, title)
    if path:
        print(path)


if __name__ == '__main__':
    main()
