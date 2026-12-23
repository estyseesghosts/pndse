"""Host differential checks against a git revision; no game assets required.
Run: python tests/native/check_hotpaths.py [--reference REV] [--cc gcc]

The default reference is the PR base when KJ_REFERENCE or GITHUB_BASE_SHA is
set, otherwise the previous commit when it exists (a push compares against
what was there before), otherwise HEAD (working-tree checks only). CI checks
out full history so the base SHA is present.
"""
import argparse
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile

from reference_tree import engine_prefix

root = Path(__file__).resolve().parents[2]


def run(args):
    return subprocess.check_output([str(x) for x in args], cwd=root, text=True).strip()


def resolve_reference(spec):
    """Resolve a reference to a commit SHA; a missing reference is an error.

    A differential that silently compares the tree with itself proves nothing
    (Coffeepot §17), so never turn a failed lookup into a default.
    """
    try:
        return run(["git", "rev-parse", "--verify", f"{spec}^{{commit}}"])
    except subprocess.CalledProcessError as exc:
        raise SystemExit(f"error: reference {spec!r} is not a commit in this checkout") from exc


def verify_reference_runtime(ref):
    """The 'before' side needs the reference's own G3 sources and headers."""
    try:
        names = run(["git", "ls-tree", "-r", "--name-only", ref, "--",
                     f"{engine_prefix(root, ref)}/runtime"]).splitlines()
    except subprocess.CalledProcessError as exc:
        raise SystemExit(f"error: cannot read src/runtime from reference {ref!r}") from exc
    if not any(name.endswith("kj_g3.c") for name in names):
        raise SystemExit(f"error: reference {ref!r} has no src/runtime/kj_g3.c")


def require_equal(name, left, right):
    """A comparison gate that cannot be compiled away with -O."""
    if left != right:
        raise SystemExit(f"FAIL {name}: {left!r} != {right!r}")


def default_reference():
    explicit = os.environ.get("KJ_REFERENCE") or os.environ.get("GITHUB_BASE_SHA")
    if explicit:
        return explicit
    try:
        subprocess.check_output(["git", "rev-parse", "--verify", "HEAD^"], cwd=root,
                                stderr=subprocess.DEVNULL)
        return "HEAD^"
    except (subprocess.CalledProcessError, OSError):
        if os.environ.get("CI") == "true":
            raise RuntimeError(
                "no previous commit and no reference set; refusing to compare the tree with itself"
            )
        print("warning: no previous commit; comparing the tree with itself", file=sys.stderr)
        return "HEAD"


a = argparse.ArgumentParser()
a.add_argument('--reference', default=default_reference())
a.add_argument('--cc', default=shutil.which('gcc') or 'C:/devkitPro/msys2/usr/bin/gcc.exe')
a.add_argument('--expect-hash', nargs=2, metavar=('MODE', 'HASH'), default=None,
               help='fail unless MODE prints this hash (used by the gate tests)')
a = a.parse_args()

reference_sha = resolve_reference(a.reference)
verify_reference_runtime(a.reference)
print(f"reference {reference_sha} ({a.reference}) current {run(['git', 'rev-parse', 'HEAD'])} "
      f"cc {a.cc}", flush=True)
print("modes: sound, g3 cached/uncached/verify/profile, matrix_diff, dl_dependencies, "
      "capture, lit plans, GPU lighting, cull, pure state lists", flush=True)

with tempfile.TemporaryDirectory(prefix='pndse-test-') as tmp:
    tmp = Path(tmp)
    (tmp/'3ds.h').write_text('#include <stdint.h>\n#define SYSCLOCK_ARM11 268111856u\nuint64_t svcGetSystemTick(void);\n')
    (tmp/'citro3d.h').write_text('#include <stdint.h>\nuint32_t C3D_FrameCounter(int);\n')
    (tmp/'nitro.h').write_text('#include <stdint.h>\ntypedef uint64_t u64; typedef uint32_t u32;\n')
    (tmp/'nitro_port.h').write_text('#include <stddef.h>\n#include <stdint.h>\nvoid NitroPort_Log(const char *, ...);\n')
    shutil.copy(root/'src/compat/nitro/include/nitro_port_gx3d.h',tmp)
    # A "before" build must use the reference revision's private G3 sources and
    # headers too; otherwise a rename in a private header breaks the build
    # instead of a differential check (§17). tarfile reads git archive's bytes
    # directly, so this works on Windows as well as in the Linux CI container.
    before_src = engine_prefix(root, reference_sha)
    before_runtime = tmp/'before_tree'/before_src/'runtime'
    # src/diagnostics rides along: kj_g3.c includes ../diagnostics/perf.h,
    # which must resolve inside the reference tree, not the current one.
    archive = subprocess.check_output(['git','archive',reference_sha,f'{before_src}/runtime',
                                       f'{before_src}/diagnostics',
                                       f'{before_src}/compat/nitro/src'], cwd=root)
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        tar.extractall(tmp/'before_tree')
    common=[a.cc,'-O2','-fwrapv','-fno-strict-aliasing','-DKJ_G3_CPU_LIGHTING','-DKJ_G3_NO_CULL','-I',tmp,'-I',root/'src','-I',root/'src/runtime','-I',root/'src/compat/nitro/include',root/'tests/native/field_view_stubs.c',root/'src/runtime/kj_g3_matrix.c',root/'src/runtime/kj_g3_arena.c',root/'src/runtime/kj_g3_dl_store.c',root/'src/runtime/kj_g3_dl_trust.c',root/'src/runtime/kj_g3_vertex_reuse.c']
    common_before=[]
    i=0
    while i < len(common):
        item=common[i]
        if item == '-I' and common[i+1] == root/'src/runtime':
            common_before += ['-I',before_runtime,'-I',root/'src']
            i += 2
            continue
        if item == '-I' and common[i+1] == root/'src':
            i += 2
            continue
        if isinstance(item,Path) and item.parent == root/'src/runtime' and item.suffix == '.c':
            referenced = before_runtime/item.name
            if referenced.is_file():
                common_before.append(referenced)
            i += 1
            continue
        common_before.append(item)
        i += 1
    dl_source = before_runtime/'kj_g3_dl.c'
    if dl_source.is_file():
        common_before.append(dl_source)
    # The reference mixer is compiled from a copy, with its own revision's
    # private headers.
    sound_before=[*common,'-I',tmp/'before_tree'/before_src/'compat/nitro/src']
    for name,path in [('sound','src/compat/nitro/src/port_sound_chip.c'),('g3','src/runtime/kj_g3.c')]:
        before=tmp/(name+'_before.c')
        before.write_text(run(['git','show',
                               f'{reference_sha}:{before_src}/{path.removeprefix("src/")}'])+'\n')
        results=[]
        for variant,source in [('before',before),('after',root/path)]:
            exe=tmp/(name+'_'+variant+'.exe')
            flags = common
            if variant == 'before':
                flags = common_before if name == 'g3' else sound_before
            run([*flags,'-DHGSS_PROFILE_OFF',f'-DSOURCE="{source.as_posix()}"',root/f'tests/native/{name}_diff.c','-o',exe])
            results.append(run([exe]))
        require_equal(name, results[0], results[1])
        if a.expect_hash is not None and a.expect_hash[0] == name:
            require_equal(f'{name} expected hash', a.expect_hash[1], results[1])
        print(f'PASS {name}: {results[0]}',flush=True)
    exe=tmp/'g3_verify.exe'
    source=root/'src/runtime/kj_g3.c'
    run([*common,'-DHGSS_PROFILE_OFF','-DKJ_DL_VERIFY',f'-DSOURCE="{source.as_posix()}"',root/'tests/native/g3_diff.c','-o',exe])
    assert run([exe])==results[1], 'cached/live geometry mismatch'
    print('PASS g3: live decode verification',flush=True)
    exe=tmp/'g3_profile.exe'
    run([*common,f'-DSOURCE="{source.as_posix()}"',root/'tests/native/g3_diff.c','-o',exe])
    assert run([exe])==results[1], 'profiled geometry changed output'
    print('PASS g3: sampled attribution, nested totals, table overflow/reset, unchanged output',flush=True)
    exe=tmp/'g3_opprofile.exe'
    run([*common,'-DKJ_G3_PROFILE',f'-DSOURCE="{source.as_posix()}"',root/'tests/native/g3_diff.c','-o',exe])
    assert run([exe])==results[1], 'KJ_G3_PROFILE opcode wrapper changed output'
    print('PASS g3: KJ_G3_PROFILE opcode-profile wrapper leaves output unchanged',flush=True)
    for fixture in ('matrix_diff', 'dl_dependencies_test'):
        hashes=[]
        for variant,source in [('before',tmp/'g3_before.c'),('after',root/'src/runtime/kj_g3.c')]:
            exe=tmp/(fixture+'_'+variant+'.exe')
            flags = common_before if variant == 'before' else common
            run([*flags,'-DHGSS_PROFILE_OFF',f'-DSOURCE="{source.as_posix()}"',root/f'tests/native/{fixture}.c','-o',exe])
            hashes.append(run([exe]))
        if fixture == 'matrix_diff':
            assert hashes[0]==hashes[1], (fixture,hashes)
            print(f'PASS {fixture}: {hashes[1]}',flush=True)
        if fixture == 'dl_dependencies_test':
            for variant,source in [('before',tmp/'g3_before.c'),('after',root/'src/runtime/kj_g3.c')]:
                exe=tmp/(fixture+'_uncached_'+variant+'.exe')
                flags = common_before if variant == 'before' else common
                run([*flags,'-DHGSS_PROFILE_OFF','-DKJ_DL_NO_CACHE',f'-DSOURCE="{source.as_posix()}"',root/f'tests/native/{fixture}.c','-o',exe])
                oracle=run([exe])
                print(f'{fixture} {variant} uncached {oracle}, cached {hashes[0 if variant == "before" else 1]}',flush=True)
                assert oracle==hashes[1], (fixture,variant,'uncached oracle differs',oracle,hashes[1])
            print(f'PASS {fixture}: cached output matches both uncached decoders',flush=True)
            exe=tmp/'dependencies_verify.exe'
            source=root/'src/runtime/kj_g3.c'
            run([*common,'-DHGSS_PROFILE_OFF','-DKJ_DL_VERIFY',f'-DSOURCE="{source.as_posix()}"',root/f'tests/native/{fixture}.c','-o',exe])
            assert run([exe])==hashes[1], 'lit-normal cache replay changed geometry'
            print('PASS lit-normal dependencies: replay/live verification',flush=True)
    exe=tmp/'dl_key_test.exe'
    run([*common,'-DHGSS_PROFILE_OFF',f'-DSOURCE="{source.as_posix()}"',root/'tests/native/dl_key_test.c','-o',exe])
    print(run([exe]), flush=True)
    capture_hash = None
    for mode in ([], ['-DKJ_DL_NO_CACHE'], ['-DKJ_DL_VERIFY']):
        exe=tmp/'g3_capture_test.exe'
        run([*common,'-DHGSS_PROFILE_OFF',*mode,f'-DSOURCE="{source.as_posix()}"',root/'tests/native/g3_capture_test.c','-o',exe])
        full, dry = run([exe]), run([exe, 'discard'])
        assert full == dry, ('discard changed DS state/next picture', mode, full, dry)
        if capture_hash is not None:
            assert capture_hash == dry, ('cache mode changed capture', mode, capture_hash, dry)
        capture_hash = dry
    print(f'PASS capture: {capture_hash}, unchanged DS tests/counts and following pictures; no discarded vertex writes', flush=True)
    plan_hash = None
    for variant, source, mode in [
        ('before', tmp/'g3_before.c', []),
        ('cached', root/'src/runtime/kj_g3.c', ['-DTEST_COMMAND_PLAN']),
        ('uncached', root/'src/runtime/kj_g3.c', ['-DKJ_DL_NO_CACHE']),
        ('verify', root/'src/runtime/kj_g3.c', ['-DKJ_DL_VERIFY', '-DTEST_COMMAND_PLAN']),
    ]:
        exe=tmp/'dl_plan_test.exe'
        flags = common_before if variant == 'before' else common
        run([*flags,'-DHGSS_PROFILE_OFF',*mode,f'-DSOURCE="{source.as_posix()}"',root/'tests/native/dl_plan_test.c','-o',exe])
        value = run([exe])
        if plan_hash is not None:
            assert plan_hash == value, ('lit plan/shading changed output', variant, plan_hash, value)
        plan_hash = value
    print(f'PASS lit plans: {plan_hash}, changing matrices/materials/shininess/content/layout against original and uncached', flush=True)
    lighting_hash = None
    for variant, source, mode in [
        ('original', tmp/'g3_before.c', ['-DKJ_G3_CPU_LIGHTING']),
        ('CPU', root/'src/runtime/kj_g3.c', ['-DKJ_G3_CPU_LIGHTING']),
        ('GPU', root/'src/runtime/kj_g3.c', []),
        ('GPU uncached', root/'src/runtime/kj_g3.c', ['-DKJ_DL_NO_CACHE']),
        ('GPU verify', root/'src/runtime/kj_g3.c', ['-DKJ_DL_VERIFY']),
    ]:
        exe=tmp/'g3_lighting_test.exe'
        base = common_before if variant == 'original' else common
        flags = [x for x in base if x != '-DKJ_G3_CPU_LIGHTING']
        run([*flags,'-DHGSS_PROFILE_OFF',*mode,f'-DSOURCE="{source.as_posix()}"',root/'tests/native/g3_lighting_test.c','-o',exe])
        value = run([exe])
        if lighting_hash is not None:
            assert lighting_hash == value, ('NORMAL-time lighting context changed output', variant, lighting_hash, value)
        lighting_hash = value
    print(f'PASS GPU lighting inputs: {lighting_hash}, canonical triangles/colours/texgen match original CPU oracle', flush=True)
    cull = {}
    for variant, mode in [('cull', ['-DHGSS_PROFILE_OFF']), ('cull profile', []),
                          ('cull verify', ['-DHGSS_PROFILE_OFF', '-DKJ_DL_VERIFY']),
                          ('uncached', ['-DHGSS_PROFILE_OFF', '-DKJ_DL_NO_CACHE']),
                          ('no cull', ['-DHGSS_PROFILE_OFF', '-DKJ_G3_NO_CULL'])]:
        exe=tmp/'g3_cull_test.exe'
        flags = [x for x in common if x not in ('-DKJ_G3_NO_CULL', '-DKJ_G3_CPU_LIGHTING')]
        run([*flags,*mode,f'-DSOURCE="{source.as_posix()}"',root/'tests/native/g3_cull_test.c','-o',exe])
        cull[variant] = subprocess.run([str(exe)], cwd=root, text=True, capture_output=True, check=True)
    assert len({r.stdout for r in cull.values()}) == 1, ('culling changed visible triangles', cull)
    assert cull['cull'].stderr != cull['uncached'].stderr, 'no retained block was culled'
    print(f"PASS cull: {cull['cull'].stdout.strip()}; {cull['cull'].stderr.strip()} against uncached {cull['uncached'].stderr.strip()}", flush=True)
    state = {}
    for variant, mode in [('cached', []), ('CPU lighting', ['-DKJ_G3_CPU_LIGHTING']),
                          ('verify', ['-DKJ_DL_VERIFY']), ('uncached', ['-DKJ_DL_NO_CACHE'])]:
        exe=tmp/'g3_state_test.exe'
        flags = [x for x in common if x != '-DKJ_G3_CPU_LIGHTING']
        run([*flags,'-DHGSS_PROFILE_OFF',*mode,f'-DSOURCE="{source.as_posix()}"',root/'tests/native/g3_state_test.c','-o',exe])
        state[variant] = run([exe])
    assert len(set(state.values())) == 1, ('pure state-list snapshot changed DS state or pictures', state)
    print(f"PASS pure state lists: {state['cached']}, snapshot restores match execution (cached/CPU/verify/uncached)", flush=True)
    box = {}
    for variant, mode in [('cached', []), ('CPU lighting', ['-DKJ_G3_CPU_LIGHTING']),
                          ('verify', ['-DKJ_DL_VERIFY']), ('uncached', ['-DKJ_DL_NO_CACHE'])]:
        exe=tmp/'g3_box_test.exe'
        flags = [x for x in common if x != '-DKJ_G3_CPU_LIGHTING']
        run([*flags,'-DHGSS_PROFILE_OFF',*mode,f'-DSOURCE="{source.as_posix()}"',root/'tests/native/g3_box_test.c','-o',exe])
        for how in ('commands', 'direct'):
            box[variant, how] = run([exe, how])
    assert len(set(box.values())) == 1, ('a direct box test differs from its commands', box)
    print(f"PASS direct box tests: {box['cached', 'direct']}, same answers, state and pictures as the commands", flush=True)
    texgen = {}
    for variant, mode in [('cached', ['-DHGSS_PROFILE_OFF']), ('profile', []),
                          ('verify', ['-DHGSS_PROFILE_OFF', '-DKJ_DL_VERIFY']),
                          ('uncached', ['-DHGSS_PROFILE_OFF', '-DKJ_DL_NO_CACHE'])]:
        exe=tmp/'g3_texgen_test.exe'
        run([*common,*mode,f'-DSOURCE="{source.as_posix()}"',root/'tests/native/g3_texgen_test.c','-o',exe])
        texgen[variant] = run([exe])
    assert len(set(texgen.values())) == 1, ('texgen source capture changed replayed texcoords', texgen)
    print(f"PASS texgen sources: {texgen['cached']}", flush=True)
    exe=tmp/'perf_test.exe'
    run([*common,'-I',root/'src',root/'tests/native/perf_test.c','-o',exe])
    print(run([exe]))

print(run([sys.executable, root/'tests/native/pica_lighting_test.py']), flush=True)
