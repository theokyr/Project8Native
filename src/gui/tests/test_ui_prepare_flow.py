"""First-launch graphics preparation flows, offscreen (plan M5).

Drives the real thps_p8_gui (THPS_P8_GUI_TEST_HOOKS, SDL_VIDEODRIVER=offscreen)
against a throwaway synthetic *native* install: its launch.args names the
per-user translated set, a recipe and a game-data marker sit where the launcher
looks, and `translator/thps_p8_translate` is native_translator_stub.sh, which
speaks the real tool's stdout protocol and exit codes and writes real files and a
real manifest. `thps_p8_launch` is an sh stub that records the handoff argv; no
game, no real supervisor, no game data.

It proves code paths and wiring (the gate, the consent screen, progress, cancel
through a confirm modal, every exit code, set key agreement between the C++ and
an independent Python implementation, stale/tampered sets). It
cannot prove a player can reach any of it on a pad.
"""
from __future__ import annotations

import hashlib
import json
import os
import re
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import layout_gate_driver as driver  # noqa: E402

REQUIRED = os.environ.get('THPS_P8_GUI_REQUIRE') == '1'
LINE = re.compile(r'thps_p8_gui_test: step=(\d+) action=(\S+) state=(\d+) '
                  r'launch=([01]) quit=([01]) focus=(\S+)(?: (.*))?$')
FIELD = re.compile(r'(\w+)=(\S+)')
READY, STARTING = 10, 11
# TranslationStatus numbers in the trace's prep= field.
ST_READY, ST_NEEDED, ST_STALE, ST_DAMAGED, ST_UNAVAILABLE = 0, 1, 2, 3, 4

CLEAR = "echo '%s'" % (driver._CHECK % ('true', 0, 0, 0, ''))
HANDOFF = ('printf \'{"argv": "%s"}\\n\' "$*" > "$D/handoff.json"\n'
           'echo "stub: handoff captured; no game"')


def run(name, actions, **kwargs):
    binary = driver.default_binary()
    if not binary.exists():
        if REQUIRED:
            pytest.fail(f'GUI binary missing: {binary} (run make gui)')
        pytest.skip(f'GUI binary missing: {binary}')
    result = driver.run_script(name, actions, binary=binary, stub=CLEAR,
                               stub_other=HANDOFF, **kwargs)
    steps = []
    for line in result['stdout'].splitlines():
        m = LINE.match(line)
        if not m:
            continue
        step = dict(step=int(m[1]), action=m[2], state=int(m[3]), launch=int(m[4]),
                    quit=int(m[5]), focus=m[6])
        step.update(dict(FIELD.findall(m[7] or '')))
        steps.append(step)
    result['steps'] = steps
    return result


def prep(step):
    """(state, failure, phase, progress, status) from the trace's prep= field."""
    state, failure, phase, progress, status = step['prep'].split(':')
    return state, failure, phase, progress, int(status)


def native(mode='ok', sleep='0', **kwargs):
    spec = driver.native_prepare(mode, sleep, **kwargs)
    return spec


def after(steps, action):
    """The trace line of the step AFTER `action`: a waitms is traced when it is
    issued, so what the wait produced shows on the next line."""
    index = next(i for i, s in enumerate(steps) if s['action'] == action)
    return steps[index + 1]


def store(result):
    return result['case'] / 'native-translations'


def leftovers(result):
    """Anything in the store other than the lock: sets, work dirs, selectors."""
    root = store(result)
    if not root.exists():
        return []
    return sorted(p.name for p in root.iterdir() if p.name != '.lock')


def handoff_argv(result):
    path = result['case'] / 'handoff.json'
    assert path.exists(), 'no handoff was recorded'
    return json.loads(path.read_text())['argv'].split()


# --- an independent implementation of the set key and a valid set ---------------

def sha(data):
    return hashlib.sha256(data if isinstance(data, bytes) else data.encode()).hexdigest()


def set_key(recipe, translator, material, sdk=''):
    text = ('thp8-native-translation-set\n'
            f'recipe_sha256={sha(recipe)}\ntranslator_sha256={sha(translator)}\n'
            f'game_data_sha256={sha(material)}\nsdk_identity={sdk}\nstep_version=1\n')
    return sha(text)[:32]


def valid_set_files(recipe, pairs=12, material='synthetic material library\n'):
    """The files of a correct set for the synthetic install, as a `files` map.
    `recipe` is the recipe text the set claims to be built from."""
    translator = driver.STUB_SOURCE.read_bytes()
    key = set_key(recipe, translator, material)
    root = f'native-translations/{key}'
    files, manifest = {}, []
    for i in range(pairs):
        for ext in ('vert.spv', 'frag.spv', 'json', 'abi'):
            name = f'translated_{i:016x}_0000000000000000.{ext}'
            body = f'x{i}{ext}'
            files[f'{root}/{name}'] = body
            manifest.append((name, sha(body)))
    manifest_text = ''.join(f'{n}\t{h}\n' for n, h in sorted(manifest))
    files[f'{root}/manifest.tsv'] = manifest_text
    receipt = {
        'schema': 'thp8.native-translation-receipt/v1', 'set_key': key,
        'recipe_sha256': sha(recipe), 'translator_sha256': sha(translator),
        'game_data_sha256': sha(material), 'sdk_identity': '', 'step_version': '1',
        'manifest_sha256': sha(manifest_text), 'pairs': pairs, 'unavailable': 0,
        'bytes': pairs * 4, 'files': pairs * 4,
    }
    body = '{\n' + ',\n'.join(
        f' "{k}": {json.dumps(v)}' for k, v in receipt.items()) + '\n}\n'
    files[f'{root}/receipt.json'] = body
    files['native-translations/active.json'] = (
        '{\n "schema": "thp8.native-translation-active/v1",\n'
        f' "set_key": "{key}"\n}}\n')
    return key, files


def recipe_text(rows=driver.RECIPE_ROWS):
    return 'vertex_hash\tpixel_hash\tparam_gen\n' + ''.join(
        '%016x\t0000000000000001\t-1\n' % (i + 1) for i in range(rows))


# --- the gate ------------------------------------------------------------------

def test_play_without_a_prepared_set_opens_the_consent_screen_and_runs_nothing():
    result = run('prep-gate', ['wait:6', 'play', 'wait:3', 'press:b', 'wait:3'], **native())
    assert result['returncode'] == 0, result['stderr'][-500:]
    steps = {s['action']: s for s in result['steps']}
    gate = steps['play']
    assert gate['nav'] == 'shader_review' and gate['pushed'] == '1'
    assert gate['focus'] == 'prep_start' and gate['launch'] == 0 and gate['quit'] == 0
    assert prep(gate)[0] == 'review' and prep(gate)[4] == ST_NEEDED
    assert 'handing off' not in result['stdout']
    assert not (result['case'] / 'translator' / 'ran').exists(), 'consent starts nothing'
    back = result['steps'][-2]
    assert back['nav'] == 'play' and back['pushed'] == '0' and back['focus'] == 'play_primary'
    assert prep(back)[0] == 'idle'
    assert leftovers(result) == [], 'declining writes nothing'
    assert not (result['case'] / 'handoff.json').exists()


def test_prepare_runs_publishes_and_then_play_hands_off_with_the_set():
    result = run('prep-full',
                 ['wait:6', 'play', 'wait:3', 'press:a', 'waitms:3000', 'wait:3',
                  'play', 'waitms:3500'],
                 **native(sleep='0.05'))
    assert result['returncode'] == 0, result['stderr'][-500:]
    steps = result['steps']
    consent = next(s for s in steps if s['action'] == 'play')
    assert consent['nav'] == 'shader_review'
    running = [s for s in steps if prep(s)[0] == 'running']
    assert running, [s['prep'] for s in steps]
    assert any(prep(s)[2] == 'translate' for s in running)
    finished = after(steps, 'waitms:3000')
    assert finished['nav'] == 'play' and finished['focus'] == 'play_primary', finished
    assert prep(finished)[0] == 'idle' and prep(finished)[4] == ST_READY
    root = store(result)
    key = json.loads(re.sub(r'\s+', ' ', (root / 'active.json').read_text()).replace(
        '", }', '" }'))['set_key']
    assert (root / key / 'receipt.json').is_file() and (root / key / 'manifest.tsv').is_file()
    assert sorted(leftovers(result)) == sorted(['active.json', key])
    # Play now goes to Starting and hands off, with the set in the argv.
    play = [s for s in steps if s['action'] == 'play'][-1]
    assert play['state'] == STARTING
    argv = handoff_argv(result)
    assert f'--native_translation_dir={root}/{key}' in argv
    assert f'--native_pair_recipe_file={result["case"]}/recipe/native-pair-recipe-v1.tsv' in argv
    assert 'handing off' in result['stdout']


def test_cancel_goes_through_a_confirm_modal_and_leaves_nothing():
    actions = ['wait:6', 'play', 'wait:3', 'press:a', 'waitms:1500',
               'press:b', 'wait:3',     # B asks
               'press:b', 'wait:3',     # B on the modal keeps going
               'press:a', 'wait:3',     # A on Stop preparing asks the same question
               'nav:right', 'wait:2', 'press:a', 'waitms:2500', 'wait:3']
    result = run('prep-cancel', actions, **native('hold'))
    assert result['returncode'] == 0, result['stderr'][-500:]
    steps = result['steps']
    actions_seen = [s['action'] for s in steps]
    b = [i for i, a in enumerate(actions_seen) if a == 'press:b']
    a = [i for i, a in enumerate(actions_seen) if a == 'press:a']
    asked = steps[b[0] + 1]
    assert asked['modal'] == 'stop_preparing' and asked['focus'] == 'shell_modal_safe'
    assert prep(asked)[0] == 'running', 'asking stops nothing'
    kept = steps[b[1] + 1]
    assert kept['modal'] == 'none' and prep(kept)[0] == 'running', 'B on the modal keeps going'
    assert kept['focus'] == 'prep_stop', 'focus returns to the pusher'
    again = steps[a[1] + 1]
    assert again['modal'] == 'stop_preparing' and again['focus'] == 'shell_modal_safe', \
        'A on Stop preparing asks the same question'
    assert any(s['focus'] == 'shell_modal_danger' for s in steps)
    final = steps[-2]
    assert final['nav'] == 'play' and prep(final)[0] == 'idle' and final['modal'] == 'none'
    assert prep(final)[4] == ST_NEEDED, 'still not prepared'
    assert leftovers(result) == [], 'the tool and the launcher removed everything'


@pytest.mark.parametrize('mode,failure', [
    ('exit2', 'bad_input'), ('exit3', 'refused'), ('exit4', 'write_error'),
    ('sigkill', 'tool_failed')])
def test_every_tool_exit_is_a_message_and_leaves_nothing(mode, failure):
    result = run(f'prep-{mode}', ['wait:6', 'play', 'wait:3', 'press:a', 'waitms:2500',
                                  'wait:3', 'press:b', 'wait:3'], **native(mode))
    assert result['returncode'] == 0, result['stderr'][-500:]
    steps = result['steps']
    failed = after(steps, 'waitms:2500')
    assert prep(failed)[0] == 'failed' and prep(failed)[1] == failure
    assert failed['nav'] == 'shader_review' and failed['focus'] == 'prep_start', \
        'the failure stays on the screen with Try again focused'
    assert leftovers(result) == []
    last = steps[-2]
    assert last['nav'] == 'play' and prep(last)[0] == 'idle', 'Not now leaves'
    assert 'handing off' not in result['stdout']


def test_a_missing_translator_is_a_blocked_screen_not_a_crash():
    result = run('prep-blocked', ['wait:6', 'play', 'wait:3', 'press:a', 'wait:3'],
                 **native(translator=False))
    assert result['returncode'] == 0, result['stderr'][-500:]
    gate = next(s for s in result['steps'] if s['action'] == 'play')
    assert gate['nav'] == 'shader_review' and gate['focus'] == 'prep_back'
    assert prep(gate)[4] == ST_UNAVAILABLE
    # A on Not now leaves; nothing starts.
    last = result['steps'][-2]
    assert last['nav'] == 'play'


def test_the_play_banner_says_why_play_will_lead_to_the_step():
    result = run('prep-notice', ['wait:6'], **native())
    last = result['steps'][-1]
    assert prep(last)[4] == ST_NEEDED


# --- sets made outside the launcher: key agreement, stale, tampered -------------

def with_set(files_extra, recipe=None, tamper=None):
    spec = native()
    recipe = recipe or recipe_text()
    key, files = valid_set_files(recipe)
    spec['files'].update(files)
    if tamper:
        tamper(spec['files'], key)
    return key, spec


def test_a_valid_set_skips_the_step_and_the_key_matches_an_independent_python_one():
    key, spec = with_set({})
    result = run('prep-ready', ['wait:6', 'play', 'waitms:4000'], **spec)
    assert result['returncode'] == 0, result['stderr'][-500:]
    play = next(s for s in result['steps'] if s['action'] == 'play')
    assert play['state'] == STARTING, 'Python and C++ agree on the key, so the set is Ready'
    assert prep(play)[4] == ST_READY
    argv = handoff_argv(result)
    assert f'--native_translation_dir={result["case"]}/native-translations/{key}' in argv
    assert not (result['case'] / 'translator' / 'ran').exists(), 'no work was done'


def test_a_set_for_an_older_recipe_is_stale_and_leads_to_the_consent_screen():
    old = recipe_text(10)
    _, spec = with_set({}, recipe=old)
    result = run('prep-stale', ['wait:6', 'play', 'wait:3'], **spec)
    gate = next(s for s in result['steps'] if s['action'] == 'play')
    assert gate['nav'] == 'shader_review' and prep(gate)[4] == ST_STALE
    assert 'handing off' not in result['stdout']


def test_a_tampered_receipt_or_a_missing_file_is_damaged_and_blocks_play():
    def break_receipt(files, key):
        path = f'native-translations/{key}/receipt.json'
        files[path] = files[path].replace('"pairs": 12', '"pairs": 13')

    def drop_file(files, key):
        del files[f'native-translations/{key}/translated_0000000000000000_0000000000000000.abi']

    for name, tamper in (('receipt', break_receipt), ('file', drop_file)):
        _, spec = with_set({}, tamper=tamper)
        result = run(f'prep-damaged-{name}', ['wait:6', 'play', 'wait:3'], **spec)
        gate = next(s for s in result['steps'] if s['action'] == 'play')
        assert gate['nav'] == 'shader_review', name
        assert prep(gate)[4] == ST_DAMAGED, name
        assert 'handing off' not in result['stdout'], name


# --- the real tool (opt-in: writes ~420 MB, so it is off unless asked) ----------

REAL_TOOL = HERE.parents[2] / 'recomp' / 'tmp' / 'thps-p8-translate' / 'thps_p8_translate'
DISC_DATA = HERE.parents[2] / 'sources' / 'install-media' / 'derived' / 'disc' / 'DATA'


@pytest.mark.skipif(os.environ.get('THPS_P8_REAL_TRANSLATE') != '1',
                    reason='set THPS_P8_REAL_TRANSLATE=1 (and LD_LIBRARY_PATH to the SDK lib) to run '
                           'the real thps_p8_translate against the disc data')
def test_real_translator_end_to_end_with_the_real_supervisor_preflight():
    """GUI -> real thps_p8_translate (read-only disc DATA) -> published set -> Play ->
    the real thps_p8_launch (built from build/src/launcher) preflights it -> a stub game
    records its argv. THPS_P8_SUPERVISOR points at the built supervisor."""
    supervisor = os.environ.get('THPS_P8_SUPERVISOR')
    assert REAL_TOOL.is_file() and DISC_DATA.is_dir() and supervisor, 'inputs missing'
    stub_game = HERE / 'native_game_argv_stub.sh'
    spec = dict(installed=True, files={'launch.args': driver.NATIVE_PREP_ARGS},
                copy_executables={
                    'thps_p8': stub_game,
                    'translator/thps_p8_translate': REAL_TOOL,
                    'recipe/native-pair-recipe-v1.tsv':
                        HERE.parents[1] / 'config' / 'native-pair-recipe-v1.tsv',
                    'game/DATA/FXFILES/MaterialLibrary.bin.xen':
                        DISC_DATA / 'FXFILES' / 'MaterialLibrary.bin.xen',
                    'thps_p8_launch': Path(supervisor)},
                actions=['wait:6', 'play', 'wait:3', 'press:a', 'waitms:20000', 'wait:3',
                         'play', 'waitms:6000'])
    result = driver.run_spec('real-e2e', spec, '1280x800', None, None, capture=False)
    try:
        assert result['returncode'] == 0, result['stderr'][-500:]
        root = result['case'] / 'native-translations'
        key = next(p.name for p in root.iterdir() if re.fullmatch('[0-9a-f]{32}', p.name))
        receipt = json.loads((root / key / 'receipt.json').read_text())
        assert receipt['files'] == 4 * receipt['pairs'] == len(list((root / key).glob('translated_*')))
        assert receipt['manifest_sha256'] == \
            '2c1c49816d4ec2973743304e0a11c724c0b6f12473517ed0acb8031df3f42ef0', \
            "the M2/M1 oracle manifest for the shipped recipe"
        argv = (result['case'] / 'game-argv.out').read_text().splitlines()
        assert f'--native_translation_dir={root}/{key}' in argv
    finally:
        import shutil
        shutil.rmtree(result['case'], ignore_errors=True)
