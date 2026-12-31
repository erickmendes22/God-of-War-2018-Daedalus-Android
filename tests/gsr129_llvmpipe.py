"""Optional software execution of the production SGSR2 passes. Requires EGL, GL 4.5 and numpy.
Use std140 instead of Vulkan push constants and declare the FP16 test output explicitly.
Test a poisoned history, jittered edge, signed UV and NDC, odd workgroup tails and a hard cut.
Run from the repository root with python3 tests/gsr129_llvmpipe.py.
"""
import os
os.environ.setdefault('EGL_PLATFORM', 'surfaceless')
os.environ.setdefault('LIBGL_ALWAYS_SOFTWARE', '1')
os.environ.setdefault('LP_NUM_THREADS', '4')
os.environ.setdefault('MESA_SHADER_CACHE_DISABLE', 'true')
import ctypes as c
from ctypes import c_int as I, c_uint as U, c_void_p as P, c_char_p as S
egl = c.CDLL('libEGL.so.1')
gl = c.CDLL('libGL.so.1')

def fun(name, ret, *args):
    f = getattr(egl if name.startswith('egl') else gl, name)
    f.restype = ret
    f.argtypes = args
    globals()[name] = f
    return f

def ar(*a):
    return (I * len(a))(*a)
fun('eglGetDisplay', P, P)
fun('eglInitialize', U, P, P, P)
fun('eglBindAPI', U, U)
fun('eglCreateContext', P, P, P, P, P)
fun('eglMakeCurrent', U, P, P, P, P)
fun('glGetString', S, U)
fun('glGetStringi', S, U, U)
fun('glGetIntegerv', None, U, P)
fun('glGetError', U)
d = eglGetDisplay(None)
assert eglInitialize(d, None, None)
assert eglBindAPI(0x30a2)

def context():
    ctx = eglCreateContext(d, None, None, ar(0x3098, 4, 0x30fb, 5, 0x30fd, 1, 0x3038))
    assert ctx
    assert eglMakeCurrent(d, None, None, ctx)
    return ctx
ctx = context()
fun('glCreateShader', U, U)
fun('glGetShaderiv', None, U, U, P)
fun('glGetShaderInfoLog', None, U, I, P, P)
fun('glCreateProgram', U)
fun('glAttachShader', None, U, U)
fun('glLinkProgram', None, U)
fun('glGetProgramiv', None, U, U, P)
fun('glGetProgramInfoLog', None, U, I, P, P)
fun('glDeleteShader', None, U)
fun('glDeleteProgram', None, U)

def check():
    err = glGetError()
    if err:
        raise ValueError(hex(err))
import numpy as np, struct
from pathlib import Path
for name, args in dict(GenTextures=[I, P], BindTexture=[U, U], TexStorage2D=[U, I, U, I, I], TexSubImage2D=[U, I, I, I, I, I, U, U, P], GetTexImage=[U, I, U, U, P], ActiveTexture=[U], TexParameteri=[U, U, I], BindImageTexture=[U, U, I, U, I, U, U], ClearTexImage=[U, I, U, U, P], DeleteTextures=[I, P], GenBuffers=[I, P], BindBuffer=[U, U], BufferData=[U, c.c_ssize_t, P, U], BindBufferBase=[U, U, U], DispatchCompute=[U, U, U], UseProgram=[U], MemoryBarrier=[U], Finish=[], DeleteBuffers=[I, P]).items():
    globals()['gl' + name] = fun('gl' + name, None, *args)
T = 0xde1
F = 0x1406
RGBA = 0x1908
Source = fun('glShaderSource', None, U, I, P, P)
Compile = fun('glCompileShader', None, U)

def program(name, reference=None, gaussian_only=False):
    path = reference or Path('gpu/shadps4/video_core/host_shaders/gsr2/sgsr2_' + name + '.comp')
    code = path.read_text().replace('push_constant, std430', 'binding=0, std140').replace('layout(binding = 0) uniform writeonly', 'layout(binding = 0, rgba16f) uniform writeonly').encode()
    if gaussian_only:
        # Isolate the R237 arithmetic test from R243 temporal history
        # change. The full shader is tested separately on the same frames.
        code = code.replace(b'Upsampledcw.x += clamp(0.8 * (historyY - Upsampledcw.x), -margin, margin);', b'')
    v = S(code)
    sid = glCreateShader(0x91b9)
    Source(sid, 1, c.byref(v), None)
    Compile(sid)
    ok = I()
    log = c.create_string_buffer(4096)
    glGetShaderiv(sid, 0x8b81, c.byref(ok))
    if not ok.value:
        glGetShaderInfoLog(sid, len(log), None, log)
        raise ValueError(log.value)
    pid = glCreateProgram()
    glAttachShader(pid, sid)
    glLinkProgram(pid)
    glGetProgramiv(pid, 0x8b82, c.byref(ok))
    if not ok.value:
        glGetProgramInfoLog(pid, len(log), None, log)
        raise ValueError(log.value)
    return pid
os.chdir(Path(__file__).resolve().parents[1])
programs = list(map(program, ['convert', 'upscale']))
# Optional R155 baseline, supplied as a local path to sgsr2_upscale.comp.
# R237 factors the normalized Gaussian. Compare both FP16 targets to R236.
gaussian_reference = os.environ.get('GOW236_REFERENCE')
reference = gaussian_reference or os.environ.get('GOW156_REFERENCE')
original = program('upscale', Path(reference)) if reference else None
gaussian = program('upscale', gaussian_only=True) if gaussian_reference else None
for w, h, ow, oh in [(854,480,1280,720), (754,424,1280,720), (640,360,1280,720),
                     (960,540,1280,720), (960,540,1920,1080), (1280,720,1920,1080)]:
    t = (U * 8)()
    glGenTextures(8, t)
    formats = [0x881a, 0x822e, 0x822f, 0x881a, 0x8236, 0x881a, 0x881a, 0x881a]

    def bind(k, unit=0):
        glActiveTexture(0x84c0 + unit)
        glBindTexture(T, t[k])

    def store(k, a):
        bind(k)
        glTexSubImage2D(T, 0, 0, 0, a.shape[1], a.shape[0], RGBA, F, a.ctypes.data)
        check()

    def read(k):
        bind(k)
        W, H = (w, h) if k < 5 else (ow, oh)
        a = np.empty((H, W, 4), 'f')
        glGetTexImage(T, 0, RGBA, F, a.ctypes.data)
        check()
        return a
    for k, fmt in enumerate(formats):
        bind(k)
        W, H = (w, h) if k < 5 else (ow, oh)
        glTexStorage2D(T, 1, fmt, W, H)
        for key in (0x2801, 0x2800):
            glTexParameteri(T, key, 0x2601 if k >= 5 else 0x2600)
        for key in (0x2802, 0x2803):
            glTexParameteri(T, key, 0x812f)
        check()
    cb = U()
    glGenBuffers(1, c.byref(cb))
    glBindBuffer(0x8a11, cb)
    glBindBufferBase(0x8a11, 0, cb)
    a = np.zeros((h, w, 4), 'f')
    a[:] = 0.5
    store(1, a)
    poison = np.full((oh, ow, 4), np.nan, 'f')
    store(5, poison)
    store(7, poison)

    def run(frame, jx, jy, mode, reset):
        s = struct.pack('<4I9fI8x', w, h, ow, oh, 1 / w, 1 / h, 1 / ow, 1 / oh, jx, jy, *mode, 1.026, reset)
        glBufferData(0x8a11, len(s), s, 0x88e4)
        prev = 5 + frame % 2
        for i, prog in enumerate(programs):
            glUseProgram(prog)
            for j, k in enumerate([[0, 1, 2], [prev, 3, 4]][i]):
                bind(k, j + 2)
            for j, k in enumerate([[3, 4], [7, 11 - prev]][i]):
                glBindImageTexture(j, t[k], 0, 0, 0, 0x88ba, formats[k])
            glDispatchCompute(*([(w + 7) // 8, (h + 7) // 8] if not i else [(ow + 7) // 8, (oh + 7) // 8]), 1)
            glMemoryBarrier(4294967295)
            check()
        img = read(7)
        assert np.isfinite(img).all() and (img[:, :, 3] == 1).all() and (img.min() >= 0) and (img.max() <= 1)
        return img
    a[:] = [0.3, 0.5, 0.8, 1]
    store(0, a)
    a[:] = 0
    store(2, a)
    img = run(0, 0.499, -0.499, (1, 1), 1)
    err = np.max(abs(img[:, :, :3] - [0.3, 0.5, 0.8]))
    assert err < 0.004, err
    # A damaged history between two ordinary frames must heal without a reset.
    store(6, poison)
    img = run(1, 0, 0, (1, 1), 0)
    assert np.isfinite(read(5)).all()
    assert np.max(abs(img[:, :, :3] - [0.3, 0.5, 0.8])) < 0.004
    # SDR overshoot must saturate before 11-bit packing, never wrap.
    a[:] = [1.125, 1.125, 1.125, 1]
    store(0, a)
    img = run(0, 0, 0, (1, 1), 1)
    assert img[:, :, :3].min() > 0.995
    centers = []
    for i, (jx, jy) in enumerate([(-0.499, 0.499), (0.25, -0.125), (-0.25, 0.375), (0.375, 0.125)], 1):
        a[:] = 0
        a[:, :, 0] = np.clip((np.arange(w) + 0.5 - w / 2 - jx) / 3 + 0.5, 0, 1)
        store(0, a)
        im = run(i, jx, jy, (1, 1), int(i == 1))
        centers.append(ow - im[oh // 2, :, 0].sum())
    assert max(centers) - min(centers) < 0.55, centers
    for i, (scale, mv) in enumerate([((1, 1), (-0.125, 0.0625)), ((-0.5, 0.5), (0.25, 0.125))], 5):
        a[:] = [*mv, 0, 0]
        store(2, a)
        im = run(i, 0, 0, scale, int(i == 6))
        assert np.all(read(3)[:, :, :2] == [-0.125, 0.0625])
    a[:] = [0, 1, 0, 1]
    store(0, a)
    im = run(7, 0, 0, (1, 1), 1)
    assert np.max(abs(im - [0, 1, 0, 1])) < 0.004
    # Subpixel highlights on a flat stationary surface. Alternate their
    # sampling phase while keeping reprojection and depth constant.
    a[:] = 0
    store(2, a)
    a[:] = 0.5
    store(1, a)
    sparkle = []
    for frame in range(9):
        a[:] = [0.32, 0.42, 0.50, 1]
        a[3::8, 3+frame%2::8] = [1, 1, 1, 1]
        store(0, a)
        tile = run(frame, 0, 0, (1, 1), int(frame==0))[16:144,16:144,:3]
        sparkle.append(tile.copy())
    delta = np.abs(sparkle[-1] - sparkle[-2])
    # Upper bounds from the same fixture on R234, with rounding margin.
    baseline = {(854,1280):.00111,(754,1280):.00058,(640,1280):.00033,
                (960,1280):.00127,(960,1920):.00033,(1280,1920):.00129}
    assert delta.mean() < .65 * baseline[w,ow], (w, ow, delta.mean())
    assert .42 < sparkle[-1].mean() < .43 and sparkle[-1].max() > .55
    # A disappearing highlight must leave no trail on a uniform surface.
    a[:] = [0.32, 0.42, 0.50, 1]
    store(0, a)
    cleared = run(9, 0, 0, (1, 1), 0)
    assert np.max(abs(cleared[:,:,:3] - [.32,.42,.50])) < .004
    print("highlight delta",w,ow,delta.mean(),delta.max(),sparkle[-1].mean())
    # Optional device replay. Colour and jitter are captured. Depth is
    # constant and motion zero to isolate the stationary-surface response.
    capture = os.environ.get('GOW240_CAPTURE')
    if capture and w==854 and h==480:
        root = Path(capture)
        jitter = [(0.4375,-0.2407),(-0.4688,0.0926),(0.0312,0.4259)]
        # The first GSR output seeds the next history in YCoCg space.
        ref = next(root.glob('fsr106_gsr2_1_seq5911_1280x720_vk97_64bpp.raw'))
        rgb = np.fromfile(ref,'<f2').reshape(oh,ow,4).astype('f')
        r,g,b = rgb[:,:,0],rgb[:,:,1],rgb[:,:,2]
        seed = np.zeros_like(rgb)
        seed[:,:,0] = .25*(r+2*g+b)
        seed[:,:,1] = .5*(r-b)
        seed[:,:,2] = g-seed[:,:,0]
        store(6,seed)
        snow = []
        for frame,(jx,jy) in enumerate(jitter[1:],1):
            raw = next(root.glob(f'fsr106_input_{frame+1}_seq{5911+frame}_854x480_vk97_64bpp.raw'))
            store(0,np.fromfile(raw,'<f2').reshape(h,w,4).astype('f'))
            tile = run(frame,jx,jy,(1,1),int(frame==0))[388:490,838:995,:3]
            snow.append(tile.mean(axis=2))
        delta = abs(snow[0]-snow[1])
        # R241 on this fixture averaged .002230, p99 .02669.
        assert delta.mean()<.0018 and np.percentile(delta,99)<.027
        assert abs(np.mean(snow)-.59329)<.001
        print("snow",delta.mean(),np.percentile(delta,99),delta.max(),np.mean(snow))
    if original is not None:
        rng = np.random.default_rng(156)
        candidate = programs[1]
        store(0, rng.random(a.shape, dtype='f'))
        store(1, rng.random(a.shape, dtype='f'))
        store(5, rng.random((oh, ow, 4), dtype='f') - 0.15)
        for case in ('reset', 'moving', 'static', 'out_of_bounds'):
            scale = {'static': 0., 'out_of_bounds': 3.}.get(case, 0.05)
            store(2, (rng.random(a.shape, dtype='f') - 0.5) * scale)
            results = []
            for variant in ((original, gaussian, candidate) if gaussian_reference else (original, candidate)):
                programs[1] = variant
                output = run(0, .25, -.13, (1, 1), int(case == 'reset'))
                results.append((output, read(6)))
            if gaussian_reference:
                current = results.pop()
                for channel,(before,after) in enumerate(zip(results[1],current)):
                    # Luma only. No change on cuts, no history chroma edits.
                    if case=='reset': assert np.array_equal(before,after)
                    if channel: assert np.array_equal(before[:,:,1:],after[:,:,1:])
                    assert np.max(abs(before-after)) <= 3/255 + 2**-11
            for before, after in zip(*results):
                if gaussian_reference:
                    error = np.abs(before-after)
                    assert error.max() <= 2**-11 and error.mean() < 1e-6, (w,case,error.max(),error.mean())
                else:
                    assert np.array_equal(before, after), (w, case, np.max(abs(before-after)))
    print(w, h, ow, oh, 'OK', flush=True)
    glDeleteTextures(8, t)
    glDeleteBuffers(1, c.byref(cb))
