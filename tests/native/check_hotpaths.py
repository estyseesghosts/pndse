"""Host differential checks against a git revision; no game assets required.
Run: python tests/native/check_hotpaths.py [--reference REV] [--cc gcc]
The comparisons are independent and run in parallel.

The default reference is the PR base when KJ_REFERENCE or GITHUB_BASE_SHA is
set, otherwise the previous commit when it exists (a push compares against
what was there before), otherwise HEAD (working-tree checks only). CI checks
out full history so the base SHA is present.
"""
import argparse
import functools
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile

import case_pool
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
      "capture, lit plans, GPU lighting, cull, pure state lists, "
      "direct box tests, restored matrices", flush=True)

class Build:
    """The flags and reference sources every comparison shares."""

    def __init__(self, tmp):
        self.tmp = tmp
        self._prepare()

    def _prepare(self):
        tmp = self.tmp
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
            (tmp/(name+'_before.c')).write_text(run(['git','show',
                f'{reference_sha}:{before_src}/{path.removeprefix("src/")}'])+'\n')
        self.common = common
        self.common_before = common_before
        self.sound_before = sound_before


def program(log, build, exe, flags, source, fixture, mode=()):
    """Compiles a fixture around a source and returns the program's path."""
    path = build.tmp/exe
    case_pool.command(log, [*flags, *mode, f'-DSOURCE="{source.as_posix()}"',
                            root/f'tests/native/{fixture}.c', '-o', path], root, quiet=True)
    return path


def output(log, *args):
    return case_pool.command(log, args, root, quiet=True)


OFF = '-DHGSS_PROFILE_OFF'
G3 = root/'src/runtime/kj_g3.c'
SOUND = root/'src/compat/nitro/src/port_sound_chip.c'


def compare_sound(log, build):
    results = []
    for variant, source, flags in [('before', build.tmp/'sound_before.c', build.sound_before),
                                   ('after', SOUND, build.common)]:
        exe = program(log, build, f'sound_{variant}.exe', flags, source, 'sound_diff', [OFF])
        results.append(output(log, exe))
    require_equal('sound', results[0], results[1])
    if a.expect_hash is not None and a.expect_hash[0] == 'sound':
        require_equal('sound expected hash', a.expect_hash[1], results[1])
    log.append(f'PASS sound: {results[0]}')


def compare_g3(log, build):
    results = []
    for variant, source, flags in [('before', build.tmp/'g3_before.c', build.common_before),
                                   ('after', G3, build.common)]:
        exe = program(log, build, f'g3_{variant}.exe', flags, source, 'g3_diff', [OFF])
        results.append(output(log, exe))
    require_equal('g3', results[0], results[1])
    if a.expect_hash is not None and a.expect_hash[0] == 'g3':
        require_equal('g3 expected hash', a.expect_hash[1], results[1])
    log.append(f'PASS g3: {results[0]}')
    exe = program(log, build, 'g3_verify.exe', build.common, G3, 'g3_diff', [OFF, '-DKJ_DL_VERIFY'])
    assert output(log, exe) == results[1], 'cached/live geometry mismatch'
    log.append('PASS g3: live decode verification')
    exe = program(log, build, 'g3_profile.exe', build.common, G3, 'g3_diff')
    assert output(log, exe) == results[1], 'profiled geometry changed output'
    log.append('PASS g3: sampled attribution, nested totals, table overflow/reset, unchanged output')
    exe = program(log, build, 'g3_opprofile.exe', build.common, G3, 'g3_diff', ['-DKJ_G3_PROFILE'])
    assert output(log, exe) == results[1], 'KJ_G3_PROFILE opcode wrapper changed output'
    log.append('PASS g3: KJ_G3_PROFILE opcode-profile wrapper leaves output unchanged')


def before_and_after(log, build, fixture):
    hashes = []
    for variant, source, flags in [('before', build.tmp/'g3_before.c', build.common_before),
                                   ('after', G3, build.common)]:
        exe = program(log, build, f'{fixture}_{variant}.exe', flags, source, fixture, [OFF])
        hashes.append(output(log, exe))
    return hashes


def compare_matrix(log, build):
    hashes = before_and_after(log, build, 'matrix_diff')
    assert hashes[0] == hashes[1], ('matrix_diff', hashes)
    log.append(f'PASS matrix_diff: {hashes[1]}')


def compare_dependencies(log, build):
    fixture = 'dl_dependencies_test'
    hashes = before_and_after(log, build, fixture)
    for variant, source, flags in [('before', build.tmp/'g3_before.c', build.common_before),
                                   ('after', G3, build.common)]:
        exe = program(log, build, f'{fixture}_uncached_{variant}.exe', flags, source, fixture,
                      [OFF, '-DKJ_DL_NO_CACHE'])
        oracle = output(log, exe)
        log.append(f'{fixture} {variant} uncached {oracle}, '
                   f'cached {hashes[0 if variant == "before" else 1]}')
        assert oracle == hashes[1], (fixture, variant, 'uncached oracle differs', oracle, hashes[1])
    log.append(f'PASS {fixture}: cached output matches both uncached decoders')
    exe = program(log, build, 'dependencies_verify.exe', build.common, G3, fixture,
                  [OFF, '-DKJ_DL_VERIFY'])
    assert output(log, exe) == hashes[1], 'lit-normal cache replay changed geometry'
    log.append('PASS lit-normal dependencies: replay/live verification')


def check_dl_key(log, build):
    exe = program(log, build, 'dl_key_test.exe', build.common, G3, 'dl_key_test', [OFF])
    log.append(output(log, exe))


def compare_capture(log, build):
    capture_hash = None
    for mode in ([], ['-DKJ_DL_NO_CACHE'], ['-DKJ_DL_VERIFY']):
        exe = program(log, build, 'g3_capture_test.exe', build.common, G3, 'g3_capture_test',
                      [OFF, *mode])
        full, dry = output(log, exe), output(log, exe, 'discard')
        assert full == dry, ('discard changed DS state/next picture', mode, full, dry)
        if capture_hash is not None:
            assert capture_hash == dry, ('cache mode changed capture', mode, capture_hash, dry)
        capture_hash = dry
    log.append(f'PASS capture: {capture_hash}, unchanged DS tests/counts and following pictures; '
               'no discarded vertex writes')


def compare_plans(log, build):
    plan_hash = None
    for variant, source, mode in [
        ('before', build.tmp/'g3_before.c', []),
        ('cached', G3, ['-DTEST_COMMAND_PLAN']),
        ('uncached', G3, ['-DKJ_DL_NO_CACHE']),
        ('verify', G3, ['-DKJ_DL_VERIFY', '-DTEST_COMMAND_PLAN']),
    ]:
        flags = build.common_before if variant == 'before' else build.common
        exe = program(log, build, 'dl_plan_test.exe', flags, source, 'dl_plan_test', [OFF, *mode])
        value = output(log, exe)
        if plan_hash is not None:
            assert plan_hash == value, ('lit plan/shading changed output', variant, plan_hash, value)
        plan_hash = value
    log.append(f'PASS lit plans: {plan_hash}, changing matrices/materials/shininess/content/layout '
               'against original and uncached')


def compare_lighting(log, build):
    lighting_hash = None
    for variant, source, mode in [
        ('original', build.tmp/'g3_before.c', ['-DKJ_G3_CPU_LIGHTING']),
        ('CPU', G3, ['-DKJ_G3_CPU_LIGHTING']),
        ('GPU', G3, []),
        ('GPU uncached', G3, ['-DKJ_DL_NO_CACHE']),
        ('GPU verify', G3, ['-DKJ_DL_VERIFY']),
    ]:
        base = build.common_before if variant == 'original' else build.common
        flags = [x for x in base if x != '-DKJ_G3_CPU_LIGHTING']
        exe = program(log, build, 'g3_lighting_test.exe', flags, source, 'g3_lighting_test',
                      [OFF, *mode])
        value = output(log, exe)
        if lighting_hash is not None:
            assert lighting_hash == value, ('NORMAL-time lighting context changed output', variant,
                                            lighting_hash, value)
        lighting_hash = value
    log.append(f'PASS GPU lighting inputs: {lighting_hash}, canonical triangles/colours/texgen '
               'match original CPU oracle')


def compare_cull(log, build):
    cull = {}
    for variant, mode in [('cull', [OFF]), ('cull profile', []),
                          ('cull verify', [OFF, '-DKJ_DL_VERIFY']),
                          ('uncached', [OFF, '-DKJ_DL_NO_CACHE']),
                          ('no cull', [OFF, '-DKJ_G3_NO_CULL'])]:
        flags = [x for x in build.common if x not in ('-DKJ_G3_NO_CULL', '-DKJ_G3_CPU_LIGHTING')]
        exe = program(log, build, 'g3_cull_test.exe', flags, G3, 'g3_cull_test', mode)
        cull[variant] = case_pool.run(log, [exe], root, quiet=True)
    assert len({r.stdout for r in cull.values()}) == 1, ('culling changed visible triangles', cull)
    assert cull['cull'].stderr != cull['uncached'].stderr, 'no retained block was culled'
    log.append(f"PASS cull: {cull['cull'].stdout.strip()}; {cull['cull'].stderr.strip()} "
               f"against uncached {cull['uncached'].stderr.strip()}")


def compare_state(log, build):
    state = {}
    for variant, mode in [('cached', []), ('CPU lighting', ['-DKJ_G3_CPU_LIGHTING']),
                          ('verify', ['-DKJ_DL_VERIFY']), ('uncached', ['-DKJ_DL_NO_CACHE'])]:
        flags = [x for x in build.common if x != '-DKJ_G3_CPU_LIGHTING']
        exe = program(log, build, 'g3_state_test.exe', flags, G3, 'g3_state_test', [OFF, *mode])
        state[variant] = output(log, exe)
    assert len(set(state.values())) == 1, ('pure state-list snapshot changed DS state or pictures',
                                           state)
    log.append(f"PASS pure state lists: {state['cached']}, snapshot restores match execution "
               '(cached/CPU/verify/uncached)')


def compare_box(log, build):
    box = {}
    for variant, mode in [('cached', []), ('CPU lighting', ['-DKJ_G3_CPU_LIGHTING']),
                          ('verify', ['-DKJ_DL_VERIFY']), ('uncached', ['-DKJ_DL_NO_CACHE'])]:
        flags = [x for x in build.common if x != '-DKJ_G3_CPU_LIGHTING']
        exe = program(log, build, 'g3_box_test.exe', flags, G3, 'g3_box_test', [OFF, *mode])
        for how in ('commands', 'direct'):
            box[variant, how] = output(log, exe, how)
    assert len(set(box.values())) == 1, ('a direct box test differs from its commands', box)
    log.append(f"PASS direct box tests: {box['cached', 'direct']}, same answers, state and "
               'pictures as the commands')


def check_bones(log, build):
    counts = {}
    for variant, mode in [('cached', []), ('verify', ['-DKJ_DL_VERIFY']),
                          ('uncached', ['-DKJ_DL_NO_CACHE'])]:
        exe = program(log, build, 'g3_bones_test.exe', build.common, G3, 'g3_bones_test',
                      [OFF, *mode])
        counts[variant] = output(log, exe)
    assert len(set(counts.values())) == 1, ('restored matrices differ between modes', counts)
    flags = [x for x in build.common if x != '-DKJ_G3_NO_CULL']
    exe = program(log, build, 'g3_bones_test.exe', flags, G3, 'g3_bones_test', [OFF])
    log.append(f"PASS restored matrices, culling: {output(log, exe)}")
    log.append(f"PASS restored matrices: {counts['cached']}")


def check_clip_memo(log, build):
    hashes = before_and_after(log, build, 'g3_clip_memo_test')
    assert hashes[0] == hashes[1], ('clip memo changed clip products', hashes)
    for variant, mode in [('cached', []), ('verify', ['-DKJ_DL_VERIFY']),
                          ('uncached', ['-DKJ_DL_NO_CACHE'])]:
        exe = program(log, build, 'g3_clip_memo_test.exe', build.common, G3,
                      'g3_clip_memo_test', [OFF, *mode])
        assert output(log, exe) == hashes[1], ('clip memo mode differs', variant)
    log.append(f"PASS clip memo: {hashes[1]}")


def check_local_copy(log, build):
    counts = {}
    for variant, mode in [('cached', []), ('verify', ['-DKJ_DL_VERIFY']),
                          ('uncached', ['-DKJ_DL_NO_CACHE'])]:
        exe = program(log, build, 'g3_local_copy_test.exe', build.common, G3,
                      'g3_local_copy_test', [OFF, *mode])
        counts[variant] = output(log, exe)
    assert len(set(counts.values())) == 1, ('local copy replay differs between modes', counts)
    log.append(f"PASS local copy imports: {counts['cached']}")


def check_imports(log, build):
    counts = {}
    for variant, mode in [('cached', []), ('verify', ['-DKJ_DL_VERIFY']),
                          ('uncached', ['-DKJ_DL_NO_CACHE'])]:
        exe = program(log, build, 'g3_import_test.exe', build.common, G3, 'g3_import_test',
                      [OFF, *mode])
        counts[variant] = output(log, exe, 'expect')
    assert len(set(counts.values())) == 1, ('cross-batch import replay differs between modes',
                                           counts)
    hashes = before_and_after(log, build, 'g3_import_test')
    assert hashes[0] == hashes[1], ('cross-batch imports changed output', hashes)
    assert hashes[1] == counts['cached'], ('import fixture hash differs', hashes, counts)
    log.append(f"PASS cross-batch imports: {counts['cached']}; reference output matches")


def compare_texgen(log, build):
    texgen = {}
    for variant, mode in [('cached', [OFF]), ('profile', []),
                          ('verify', [OFF, '-DKJ_DL_VERIFY']),
                          ('uncached', [OFF, '-DKJ_DL_NO_CACHE'])]:
        exe = program(log, build, 'g3_texgen_test.exe', build.common, G3, 'g3_texgen_test', mode)
        texgen[variant] = output(log, exe)
    assert len(set(texgen.values())) == 1, ('texgen source capture changed replayed texcoords',
                                            texgen)
    log.append(f"PASS texgen sources: {texgen['cached']}")


def check_perf(log, build):
    exe = build.tmp/'perf_test.exe'
    case_pool.command(log, [*build.common, '-I', root/'src', root/'tests/native/perf_test.c',
                            '-o', exe], root, quiet=True)
    log.append(output(log, exe))


def check_pica(log):
    log.append(output(log, sys.executable, root/'tests/native/pica_lighting_test.py'))


COMPARISONS = (
    ('sound', compare_sound), ('g3', compare_g3), ('matrix_diff', compare_matrix),
    ('dl_dependencies', compare_dependencies), ('dl_key', check_dl_key),
    ('capture', compare_capture), ('lit plans', compare_plans),
    ('GPU lighting', compare_lighting), ('cull', compare_cull),
    ('pure state lists', compare_state), ('direct box tests', compare_box),
    ('restored matrices', check_bones), ('clip memo', check_clip_memo),
    ('local copy imports', check_local_copy),
    ('cross-batch imports', check_imports), ('texgen', compare_texgen), ('perf', check_perf),
)

with tempfile.TemporaryDirectory(prefix='pndse-test-') as tmp:
    build = Build(Path(tmp))
    cases = [(name, functools.partial(compare, build=build)) for name, compare in COMPARISONS]
    cases.append(('pica_lighting', check_pica))
    case_pool.run_cases(cases, 'differential')
