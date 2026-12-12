"""First-run setup flows, offscreen.

Drives the real thps_p8_gui (THPS_P8_GUI_TEST_HOOKS, SDL_VIDEODRIVER=offscreen,
the shell) through a not-yet-installed synthetic launcher. `thps_p8_identify` is
identify_stub.sh: it answers by the image's file name (EXACT / WRONG_BUILD /
NOT_GAME / NOT_A_DISC / IO_ERROR), can sleep, and "copies" by streaming PROGRESS
lines and writing a handful of tiny files. `thps_p8_launch` is an sh stub for the
home status check. No disc is read, no 4.7 GB is copied, no game starts.

It proves code paths and wiring (the in-app browser reachable by D-pad, verify on
a worker so frames keep being drawn, every cause's screen and actions, the Stop
confirm and the removal it promises, the chain into the graphics step and Ready).
It cannot prove a player can reach any of it on a real controller, nor that the
system file picker appears in Game Mode.
"""
from __future__ import annotations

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
(WELCOME, PICKING, VERIFYING, EXTRACTING, FAIL_NOT_DISC, FAIL_WRONG_BUILD,
 FAIL_NOT_GAME, FAIL_IO, FAIL_NO_SPACE, CANCELLED, READY) = range(11)
CHECKING = 15  # launcher_state.h: ... kReady, kStarting, kDebris, kBlocked, kSettingsRecovery, kChecking

# Row indices in the media folder listing (Up, Games/, then the images by name).
ROW = {'Games': 1, 'a-wrong.iso': 2, 'b-notgame.iso': 3, 'c-notdisc.iso': 4,
       'd-exact.iso': 5, 'e-ioerr.iso': 6, 'slow-exact.iso': 7}

# Welcome -> browser (roots) -> the USB volume (roots: launcher folder, media, home, picker).
TO_MEDIA = ['wait:2', 'press:a', 'wait:2', 'nav:down', 'press:a', 'wait:2']


def to_file(name):
    return TO_MEDIA + ['nav:down'] * ROW[name] + ['wait:1']


def run(name, actions, size='1280x800', **kwargs):
    binary = driver.default_binary()
    if not binary.exists():
        if REQUIRED:
            pytest.fail(f'GUI binary missing: {binary} (run make gui)')
        pytest.skip(f'GUI binary missing: {binary}')
    spec = driver.setup_spec(**kwargs)
    spec['actions'] = actions
    result = driver.run_spec(name, spec, size, None, binary, capture=False)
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
    assert result['returncode'] == 0, result['stderr'][-600:]
    return result


def last(result):
    """The last scripted step. The driver ends every run with its own `quit`."""
    steps = [s for s in result['steps'] if s['action'] != 'quit']
    return steps[-1]


def setup_of(step):
    phase, cause, number, rows, sort = step['setup'].split(':')
    return phase, cause, int(number), int(rows), sort


# --------------------------------------------------------------------- welcome

def test_welcome_is_reachable_and_focus_lands_on_browse():
    result = run('setup-welcome', ['wait:3'])
    step = last(result)
    assert step['nav'] == 'setup_welcome' and step['state'] == WELCOME
    assert step['focus'] == 'setup_browse'
    assert setup_of(step)[0] == 'welcome' and setup_of(step)[2] == 1
    assert 'A>select' in step['prompts'] or 'select' in step['prompts']


def test_nearby_disc_appears_after_the_first_frame_and_takes_focus():
    # The startup probe runs on the worker: the first frame is drawn without it,
    # then the shortcut appears and the pad lands on it.
    result = run('setup-nearby', ['wait:30'], nearby=True)
    assert last(result)['focus'] == 'setup_install_nearby'
    assert 'thps_p8_gui: found a supported disc image beside the launcher' in result['stderr']


def test_b_on_welcome_arms_then_quits():
    result = run('setup-quit', ['wait:2', 'press:b', 'wait:2', 'press:b', 'wait:2', 'wait:2'])
    steps = result['steps']
    armed = next(s for s in steps if s['action'] == 'wait:2' and s['armed'] == '1')
    assert armed['quit'] == '0' or armed['quit'] == 0
    # The second B quit the launcher on its own: the driver never reached its own
    # closing `quit` step.
    assert steps[-1]['action'] != 'quit'


# --------------------------------------------------------------------- browser

def test_browser_walk_up_down_and_back_by_pad():
    result = run('setup-browser', TO_MEDIA + [
        'press:b', 'wait:2',      # up one folder: the roots list again
        'press:b', 'wait:2',      # roots -> welcome
        'press:b', 'wait:2'])     # welcome: arms the quit, does not quit
    steps = result['steps']
    names = [(s['action'], s['setup'].split(':')[0], s['focus']) for s in steps]
    media = next(s for s in steps if s['action'] == 'wait:2' and s['focus'] == 'db_row_0'
                 and int(s['setup'].split(':')[3]) > 4)
    assert setup_of(media)[3] == 8                      # Up + Games + 6 images
    # B in the folder: back to the roots (4 rows: launcher, media, home, picker)
    after_up = steps[steps.index(media) + 2]
    assert setup_of(after_up)[:1] == ('browse',) and setup_of(after_up)[3] == 4, names
    # B in the roots: the welcome step
    assert last(result)['setup'].startswith('welcome:')
    assert last(result)['armed'] == '1' and last(result)['quit'] == 0


def test_browser_sort_toggle_and_files_are_listed_with_sizes():
    result = run('setup-sort', TO_MEDIA + ['nav:up', 'wait:1', 'press:a', 'wait:2'])
    step = last(result)
    assert setup_of(step)[4] == 'size'
    assert step['focus'] == 'db_sort'                   # focus stays on the sort row
    assert setup_of(step)[3] == 8


def test_picking_a_file_in_the_browser_verifies_that_file():
    result = run('setup-pick', to_file('c-notdisc.iso') + ['press:a', 'wait:2'])
    step = last(result)
    assert step['disc'] == 'c-notdisc.iso'


# --------------------------------------------------------------- the four verdicts

@pytest.mark.parametrize('name,state,cause', [
    ('a-wrong.iso', FAIL_WRONG_BUILD, 'wrong_build'),
    ('b-notgame.iso', FAIL_NOT_GAME, 'not_this_game'),
    ('c-notdisc.iso', FAIL_NOT_DISC, 'not_a_disc'),
    ('e-ioerr.iso', FAIL_IO, 'io'),
])
def test_each_verdict_lands_on_its_failure_screen_with_the_right_primary(name, state, cause):
    result = run(f'setup-verdict-{cause}', to_file(name) + ['press:a', 'waitms:700', 'wait:2'])
    step = last(result)
    assert step['state'] == state, result['stdout'][-800:]
    phase, got_cause, _, _, _ = setup_of(step)
    assert (phase, got_cause) == ('failed', cause)
    assert step['focus'] == 'setup_fail_primary'


def test_failure_actions_choose_another_and_back():
    result = run('setup-fail-actions', to_file('c-notdisc.iso') + [
        'press:a', 'waitms:700', 'wait:2',
        'press:a', 'wait:3',        # primary: Choose another file -> the browser, same folder
        'press:b', 'wait:2'])       # ... B goes up a level
    steps = result['steps']
    browser = [s for s in steps if s['action'] == 'wait:3'][-1]
    assert setup_of(browser)[0] == 'browse' and setup_of(browser)[3] == 8
    assert setup_of(last(result))[0] == 'browse' and setup_of(last(result))[3] == 4


def test_io_failure_try_again_verifies_the_same_file_again():
    result = run('setup-try-again', to_file('e-ioerr.iso') + [
        'press:a', 'waitms:700', 'wait:2', 'press:a', 'waitms:700', 'wait:2'])
    step = last(result)
    assert step['state'] == FAIL_IO and step['disc'] == 'e-ioerr.iso'


# ------------------------------------------------- a frame is drawn during verify

def test_frames_are_drawn_while_a_slow_disc_is_being_checked():
    result = run('setup-slow-verify',
                 to_file('slow-exact.iso') + ['press:a'] + ['wait:1'] * 8 + ['waitms:2600', 'wait:2'],
                 conf='SLEEP=2\nCOPY_SLEEP=0.02\n')
    steps = result['steps']
    pressed = next(i for i, s in enumerate(steps) if s['action'] == 'press:a'
                   and s['disc'] == 'none' or s['action'] == 'press:a'
                   and s['state'] == VERIFYING)
    verifying = [s for s in steps[pressed:] if s['state'] == VERIFYING]
    assert len(verifying) >= 6, [s['action'] + ':' + str(s['state']) for s in steps[pressed:]]
    span_ms = int(verifying[-1]['t']) - int(verifying[0]['t'])
    # The stub sleeps 2 s. A blocked UI thread would show a single ~2000 ms gap
    # between two consecutive trace lines and no state==VERIFYING lines at all.
    gaps = [int(b['t']) - int(a['t']) for a, b in zip(verifying, verifying[1:])]
    assert max(gaps) < 700, gaps
    assert span_ms < 1900
    assert setup_of(verifying[-1])[0] == 'verifying'
    # ... and the answer still arrives: the copy begins.
    assert any(s['state'] in (EXTRACTING, CHECKING, READY) for s in steps[pressed:])


def test_b_during_the_check_returns_to_the_browser_and_drops_the_answer():
    result = run('setup-cancel-verify',
                 to_file('slow-exact.iso') + ['press:a', 'wait:3', 'press:b', 'waitms:2600', 'wait:2'],
                 conf='SLEEP=1\n')
    step = last(result)
    assert setup_of(step)[0] == 'browse'                # the late EXACT did not start a copy
    assert step['state'] == WELCOME


# ----------------------------------------------------------------- the full run

def installed(result):
    case = result['case']
    return ((case / 'config' / 'install.toml').exists() and
            (case / 'game' / 'default.xex').exists())


def test_first_run_by_pad_reaches_ready_without_a_done_screen():
    result = run('setup-full', to_file('d-exact.iso') + [
        'press:a', 'waitms:500', 'wait:3',
        'waitms:2500', 'wait:3', 'wait:6'],
        conf='COPY_SLEEP=0.1\n')
    steps = result['steps']
    states = [s['state'] for s in steps]
    assert VERIFYING in states and EXTRACTING in states
    final = last(result)
    assert final['state'] == READY, result['stdout'][-900:]
    assert final['nav'] == 'play' and final['section'] == 'play'
    assert installed(result)
    toml = (result['case'] / 'config' / 'install.toml').read_text()
    assert 'd-exact.iso' in toml
    # Setup's own steps were walked in order.
    phases = []
    for s in steps:
        if 'setup' in s and (not phases or phases[-1] != s['setup'].split(':')[0]):
            phases.append(s['setup'].split(':')[0])
    assert phases[:5] == ['welcome', 'browse', 'verifying', 'copying', 'ready'], phases


def test_discs_beside_the_appimage_are_each_offered():
    # --disc-search-dir (the AppImage's folder): every supported image there gets a
    # button, the first takes focus; an unsupported one is not offered.
    big = 7_300_000_000
    # Three probes of 7.3 GB images run one after another on the worker: wait for all of them in real time (offscreen frames
    # are unpaced, so a frame count passes in well under a second on a loaded machine), then one frame for the focus.
    result = run('setup-beside', ['waitms:15000', 'wait:1', 'nav:down', 'wait:2', 'nav:down', 'wait:2'],
                 args=['--disc-search-dir=@CASE@/beside'], dirs=['beside'],
                 sparse={'beside/THPS8-exact.iso': big, 'beside/THPS8-exact-2.iso': big,
                         'beside/other-notdisc.iso': big})
    focus = {s['action'] + str(i): s['focus'] for i, s in enumerate(result['steps'])}
    assert focus['wait:12'] == 'setup_install_nearby'
    assert focus['wait:24'] == 'setup_install_nearby_1'
    assert focus['wait:26'] == 'setup_browse'
    assert result['stderr'].count('found a supported disc image beside the launcher') == 2


def test_first_run_from_the_nearby_shortcut_reaches_ready():
    result = run('setup-nearby-full', ['wait:30', 'press:a', 'waitms:1500', 'wait:10'],
                 nearby=True, conf='COPY_SLEEP=0.02\n')
    assert last(result)['state'] == READY and installed(result)


def test_native_stage_chains_the_graphics_step_after_the_copy_and_ends_ready():
    result = run('setup-native', to_file('d-exact.iso') + [
        'press:a', 'waitms:2500', 'wait:6', 'report:setup-native-graphics',
        'press:a', 'waitms:2500', 'wait:6'],
        native=True, conf='COPY_SLEEP=0.02\nNATIVE_DATA=1\n', stub_other='')
    steps = result['steps']
    chained = next(s for s in steps if s['nav'] == 'shader_review')
    assert chained['setup'].startswith('graphics:-:4:'), chained
    assert chained['prep'].startswith('review')          # consent still required
    import json
    report = json.loads((result['case'] / 'out' / 'setup-native-graphics.json').read_text())
    assert any('Step 4 of 4' in e['text'] for e in report['elements'])
    final = last(result)
    assert final['nav'] == 'play' and final['state'] == READY
    assert final['setup'].startswith('ready')
    assert (result['case'] / 'native-translations').exists()


# ------------------------------------------------------------- stop, with a confirm

def test_stop_during_the_copy_goes_through_the_confirm_and_removes_game_files():
    result = run('setup-stop', to_file('d-exact.iso') + [
        'press:a', 'waitms:700', 'wait:3',               # copying, held at 8/20
        'press:b', 'wait:2',                             # B: asks, never stops
        'press:b', 'wait:2',                             # B again closes the question
        'press:a', 'wait:2',                             # A on Stop setup: asks too
        'nav:right', 'wait:1', 'press:a', 'waitms:800', 'wait:3'],
        conf='COPY_MODE=hold\n')
    steps = result['steps']
    copying = [s for s in steps if s['state'] == EXTRACTING]
    assert copying and copying[0]['focus'] == 'setup_stop'
    asked = [s for s in steps if s['modal'] == 'stop_copying']
    assert asked and all(s['state'] == EXTRACTING for s in asked[:2])
    first_close = next(i for i, s in enumerate(steps) if s['modal'] == 'stop_copying')
    reopened = [s for s in steps[first_close:] if s['modal'] == 'none' and s['state'] == EXTRACTING]
    assert reopened, 'the first B must leave the copy running'
    final = last(result)
    assert final['state'] == CANCELLED
    assert setup_of(final)[:2] == ('failed', 'stopped')
    assert not (result['case'] / 'game').exists(), 'partial files must be removed'
    assert not (result['case'] / 'config' / 'install.toml').exists()
    # Start over returns to the welcome step.
    again = run('setup-stop-start-over', to_file('d-exact.iso') + [
        'press:a', 'waitms:700', 'wait:3', 'press:b', 'wait:2', 'nav:right', 'wait:1',
        'press:a', 'waitms:800', 'wait:3', 'press:a', 'wait:3'],
        conf='COPY_MODE=hold\n')
    assert setup_of(last(again))[0] == 'welcome'


def test_copy_failure_maps_to_io_with_try_again():
    result = run('setup-copy-fail', to_file('d-exact.iso') + ['press:a', 'waitms:1500', 'wait:3'],
                 conf='COPY_MODE=fail\n')
    step = last(result)
    assert step['state'] == FAIL_IO and setup_of(step)[:2] == ('failed', 'io')
    assert not (result['case'] / 'config' / 'install.toml').exists()


# ---------------------------------------------------------------------- no space

def test_no_space_offers_check_again_which_proceeds_once_space_is_freed():
    result = run('setup-no-space', to_file('d-exact.iso') + [
        'press:a', 'waitms:700', 'wait:2',                # no room: the failure screen
        'press:a', 'wait:3',                              # Check again: still no room
        'test_space_freed', 'press:a', 'waitms:700', 'wait:3'],
        conf='BYTES=4700000000\nCOPY_SLEEP=0.3\n',
        env={'THPS_P8_GUI_TEST_FREE_BYTES': '3000000000'})
    steps = result['steps']
    short = [s for s in steps if s['state'] == FAIL_NO_SPACE]
    assert len(short) >= 2 and setup_of(short[0])[:2] == ('failed', 'no_space')
    assert short[0]['focus'] == 'setup_fail_primary'
    assert last(result)['state'] == EXTRACTING           # the same disc, no new pick
    assert last(result)['disc'] == 'd-exact.iso'
