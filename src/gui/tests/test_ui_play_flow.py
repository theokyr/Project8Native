"""Play section flows, offscreen.

Drives the real thps_p8_gui (THPS_P8_GUI_TEST_HOOKS, SDL_VIDEODRIVER=offscreen)
through the scripted M0 driver against a throwaway synthetic install whose
`thps_p8_launch` is an sh stub. The stub answers `--check --json` and, for any
other argv, records the handoff instead of starting anything: no game, no real
supervisor, no game data. It proves code paths (the async check, the 1 s
self-refresh, the Stop and Clean up flows, Play -> Starting -> handoff, the
Launch-problem modal); it cannot prove a player can reach them on a pad.

The one process this file signals is a `sleep` it spawns itself.
"""
from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import layout_gate_driver as driver  # noqa: E402

REQUIRED = os.environ.get('THPS_P8_GUI_REQUIRE') == '1'
LINE = re.compile(r'thps_p8_gui_test: step=(\d+) action=(\S+) state=(\d+) '
                  r'launch=([01]) quit=([01]) focus=(\S+)(?: (.*))?$')
FIELD = re.compile(r'(\w+)=(\S+)')
CHECKING, READY, STARTING, DEBRIS, BLOCKED, QUICKSTART = 15, 10, 11, 12, 13, 16
HELD = re.compile(r'starting screen held (\d+) ms over (\d+) frames')

CHECK = driver._CHECK


def clear_json():
    return CHECK % ('true', 0, 0, 0, '')


def run(name, actions, **kwargs):
    binary = driver.default_binary()
    if not binary.exists():
        if REQUIRED:
            pytest.fail(f'GUI binary missing: {binary} (run make gui)')
        pytest.skip(f'GUI binary missing: {binary}')
    result = driver.run_script(name, actions, binary=binary, **kwargs)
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


def alive(pid):
    try:
        with open(f'/proc/{pid}/stat') as stat:
            return stat.read().rsplit(') ', 1)[1][0] != 'Z'
    except OSError:
        return False


def spawn_sleeper():
    """A `sleep` we own, orphaned so init reaps it once it is signalled."""
    out = subprocess.run(['sh', '-c', 'sleep 120 >/dev/null 2>&1 & echo $!'],
                         capture_output=True, text=True, check=True)
    return int(out.stdout.strip())


def test_checking_is_visible_then_ready_without_blocking_the_ui():
    # The probe sleeps 1 s then answers clear: the first frames must say
    # Checking (state 22, Play not focusable) and the loop keeps running.
    stub = 'sleep 1\necho \'%s\'' % clear_json()
    result = run('play-async', ['wait:2', 'waitms:2500', 'wait:1'], stub=stub)
    assert result['returncode'] == 0, result['stderr'][-500:]
    states = [s['state'] for s in result['steps']]
    assert states[0] == CHECKING
    assert CHECKING in states[:3], states
    assert states[-2] == READY, states
    during = [s for s in result['steps'] if s['state'] == CHECKING]
    assert all(s['focus'] == 'tab_play' for s in during), \
        'Play is not focusable while checking'
    assert result['steps'][-2]['focus'] == 'play_primary', 'Play takes focus when ready'


def test_blocked_self_refreshes_to_ready_and_play_takes_focus():
    # Live for the first two checks (initial + one repoll), then clear.
    stub = ('N=$(cat "$D/count" 2>/dev/null || echo 0); N=$((N+1)); echo $N > "$D/count"\n'
            'if [ $N -le 2 ]; then echo \'%s\'; else echo \'%s\'; fi'
            % (CHECK % ('false', 1, 0, 0, '{"pid": 999999}'), clear_json()))
    result = run('play-selfrefresh', ['waitms:400', 'waitms:3500', 'wait:1'], stub=stub)
    assert result['returncode'] == 0, result['stderr'][-500:]
    steps = result['steps']
    blocked = [s for s in steps if s['state'] == BLOCKED]
    assert blocked, [s['state'] for s in steps]
    assert blocked[0]['focus'] == 'play_stop', 'Stop is the safe-ish first choice'
    assert steps[-2]['state'] == READY, [s['state'] for s in steps]
    assert steps[-2]['focus'] == 'play_primary'
    count = int((result['case'] / 'count').read_text())
    assert 3 <= count <= 8, f'repoll cadence is ~1/s, saw {count} probes'


def test_stop_confirms_in_a_modal_then_stops_only_the_listed_pid():
    pid = spawn_sleeper()
    try:
        stub = ('if [ -d /proc/%d ] && ! grep -q ") Z" /proc/%d/stat; then echo \'%s\'; '
                'else echo \'%s\'; fi' % (
                    pid, pid, CHECK % ('false', 1, 0, 0, '{"pid": %d}' % pid),
                    clear_json()))
        result = run('play-stop', ['waitms:500', 'press:a', 'wait:2',
                                    'nav:right', 'wait:2'], stub=stub)
        steps = result['steps']
        opened = next(s for s in steps if s['modal'] == 'stop_game')
        assert opened['focus'] == 'shell_modal_safe', 'Cancel is the default focus'
        assert alive(pid), 'opening the confirmation stops nothing'
        assert any(s['focus'] == 'shell_modal_danger' for s in steps)
        # Second run: actually confirm.
        result = run('play-stop-confirm', ['waitms:500', 'press:a', 'wait:2',
                                            'nav:right', 'press:a', 'waitms:2500', 'wait:1'],
                     stub=stub)
        assert result['returncode'] == 0, result['stderr'][-500:]
        deadline = time.time() + 3
        while alive(pid) and time.time() < deadline:
            time.sleep(0.05)
        assert not alive(pid), 'the listed game pid was asked to stop'
        assert result['steps'][-2]['state'] == READY, 'status flips to Ready after'
    finally:
        if alive(pid):
            os.kill(pid, 15)


def test_b_on_the_stop_modal_cancels_without_stopping():
    pid = spawn_sleeper()
    try:
        stub = 'echo \'%s\'' % (CHECK % ('false', 1, 0, 0, '{"pid": %d}' % pid))
        result = run('play-stop-b', ['waitms:500', 'press:a', 'wait:2', 'press:b',
                                      'wait:2'], stub=stub)
        last = result['steps'][-2]
        assert last['modal'] == 'none' and last['state'] == BLOCKED
        assert last['focus'] == 'play_stop', 'focus returns to the pusher'
        assert alive(pid), 'Back never stops the game'
    finally:
        if alive(pid):
            os.kill(pid, 15)


def test_clean_up_sweeps_and_returns_to_ready_on_the_same_screen():
    stub = ('if [ -f "$D/swept" ]; then echo \'%s\'; else echo \'%s\'; fi'
            % (clear_json(), CHECK % ('false', 0, 2, 4096, '')))
    result = run('play-cleanup', ['waitms:500', 'press:a', 'waitms:1500', 'wait:1'],
                 stub=stub, stub_sweep='touch "$D/swept"')
    assert result['returncode'] == 0, result['stderr'][-500:]
    steps = result['steps']
    assert any(s['state'] == DEBRIS and s['focus'] == 'play_cleanup' for s in steps)
    assert (result['case'] / 'swept').exists(), '--sweep-only ran'
    assert steps[-2]['state'] == READY and steps[-2]['section'] == 'play'
    assert steps[-2]['focus'] == 'play_primary'


def test_play_shows_starting_at_least_400ms_then_hands_off_to_the_supervisor():
    other = ('printf \'{"argv": "%s", "t": %s}\\n\' "$*" "$(date +%s%3N)" > "$D/handoff.json"\n'
             'echo "stub: handoff captured; no game"')
    result = run('play-handoff', ['wait:3', 'play', 'waitms:4000'],
                 stub='echo \'%s\'' % clear_json(), stub_other=other)
    assert result['returncode'] == 0, result['stderr'][-500:]
    steps = result['steps']
    play = next(s for s in steps if s['action'] == 'play')
    assert play['state'] == STARTING and play['quit'] == 0, \
        'Play shows Starting; the loop does not leave in the same call'
    held = HELD.search(result['stdout'])
    assert held, result['stdout'][-600:]
    assert int(held[1]) >= 400 and int(held[2]) >= 3, held[0]
    handoff = json.loads((result['case'] / 'handoff.json').read_text())
    assert '--game_data_root=' in handoff['argv'] and '--mnk_mode=true' in handoff['argv']
    assert handoff['t'] - int(play['t']) >= 400, 'handoff came after the hold'
    assert 'handing off to' in result['stdout']


def test_starting_ignores_input_and_a_second_play():
    other = 'echo "{}" > "$D/handoff.json"'
    result = run('play-starting-input', ['wait:3', 'play', 'press:b', 'press:rb',
                                          'play', 'waitms:4000'],
                 stub='echo \'%s\'' % clear_json(), stub_other=other)
    steps = result['steps']
    during = [s for s in steps if s['state'] == STARTING]
    assert during and all(s['section'] == 'play' for s in during)
    assert all(s['modal'] == 'none' for s in during)
    assert (result['case'] / 'handoff.json').exists()


def test_empty_launch_argv_is_a_modal_not_a_silent_quit():
    result = run('play-empty-argv', ['wait:3', 'play', 'wait:3', 'press:a', 'wait:3'],
                 stub='echo \'%s\'' % clear_json(),
                 env={'THPS_P8_GUI_TEST_EMPTY_ARGV': '1'})
    assert result['returncode'] == 0, result['stderr'][-500:]
    steps = result['steps']
    opened = next(s for s in steps if s['modal'] == 'launch_problem')
    assert opened['state'] == READY and opened['quit'] == 0 and opened['launch'] == 0
    assert opened['focus'] == 'shell_modal_safe'
    closed = steps[-2]
    assert closed['modal'] == 'none' and closed['state'] == READY
    assert closed['quit'] == 0 and closed['focus'] == 'play_primary'
    assert not (result['case'] / 'handoff.json').exists()
    assert 'handing off' not in result['stdout']


def test_change_in_settings_moves_to_the_settings_section():
    result = run('play-to-settings', ['waitms:400', 'nav:down', 'nav:down', 'wait:2',
                                       'press:a', 'wait:2'],
                 stub='echo \'%s\'' % clear_json())
    steps = result['steps']
    assert any(s['focus'] == 'play_settings' for s in steps), \
        [(s['action'], s['focus']) for s in steps]
    assert steps[-2]['section'] == 'settings'


def test_play_with_no_supervisor_stub_still_reaches_ready():
    # The v1 default install in the other gates has no thps_p8_launch at all.
    result = run('play-nostub', ['waitms:400', 'wait:1'])
    assert result['returncode'] == 0, result['stderr'][-500:]
    assert result['steps'][-2]['state'] == READY


def test_play_requested_before_the_first_answer_waits_for_ready():
    # `--play` / THPS_P8_GUI_TEST_ACTION=play fire before the async check has
    # answered; the intent is kept and honoured once the verdict is Ready.
    other = 'echo "{}" > "$D/handoff.json"'
    result = run('play-early', ['waitms:4000'], stub='sleep 1\necho \'%s\'' % clear_json(),
                 stub_other=other, env={'THPS_P8_GUI_TEST_ACTION': 'play'})
    assert result['returncode'] == 0, result['stderr'][-500:]
    assert result['steps'][0]['state'] == CHECKING, 'nothing started during the check'
    assert (result['case'] / 'handoff.json').exists()
    assert HELD.search(result['stdout'])


# --- quick start (launcher.quick_start, M8) ---------------------------------------------------

QS_ON = {'config/settings.toml': driver.QUICK_START_SETTINGS}
QS_SHORT = {'THPS_P8_GUI_QUICKSTART_MS': '1200'}
HANDOFF = 'printf \'{"argv": "%s"}\\n\' "$*" > "$D/handoff.json"\necho "stub: handoff captured; no game"'


def qs_run(name, actions, env=None, stub=None, native=False):
    spec = driver.native_prepare() if native else {}
    return run(name, actions, stub=stub or ('echo \'%s\'' % clear_json()), stub_other=HANDOFF,
               files={**spec.get('files', {}), **QS_ON}, env={**QS_SHORT, **(env or {})},
               **({'copy_executables': spec['copy_executables']} if native else {}))


def test_quick_start_is_off_by_default_the_play_screen_stays():
    result = run('qs-off', ['wait:6', 'waitms:2500', 'wait:2'], stub='echo \'%s\'' % clear_json(),
                 stub_other=HANDOFF, env=QS_SHORT)
    assert result['returncode'] == 0, result['stderr'][-500:]
    assert QUICKSTART not in [s['state'] for s in result['steps']]
    assert not (result['case'] / 'handoff.json').exists() and 'handing off' not in result['stdout']
    assert result['steps'][-2]['state'] == READY


def test_quick_start_shows_the_splash_then_starts_play_by_itself():
    result = qs_run('qs-on', ['wait:3', 'waitms:3500', 'wait:2'])
    assert result['returncode'] == 0, result['stderr'][-500:]
    states = [s['state'] for s in result['steps']]
    assert QUICKSTART in states, states
    assert 'starting screen held' in result['stdout'], 'the splash hands over to the ordinary Starting screen'
    assert 'handing off to' in result['stdout'] and (result['case'] / 'handoff.json').exists()


def test_b_inside_the_splash_opens_the_launcher_and_nothing_starts():
    result = qs_run('qs-back', ['wait:6', 'press:b', 'wait:2', 'waitms:2500', 'wait:2'],
                    env={'THPS_P8_GUI_QUICKSTART_MS': '3000'})
    assert result['returncode'] == 0, result['stderr'][-500:]
    steps = result['steps']
    assert any(s['state'] == QUICKSTART for s in steps)
    left = next(s for s in steps if s['action'] == 'press:b')
    assert steps[steps.index(left) + 1]['state'] == READY, 'B leaves the splash for the Play screen'
    assert steps[-2]['state'] == READY and steps[-2]['focus'] == 'play_primary'
    assert 'handing off' not in result['stdout'] and not (result['case'] / 'handoff.json').exists()


def test_other_buttons_do_not_leave_or_start_through_the_splash():
    result = qs_run('qs-ignore', ['wait:6', 'press:a', 'nav:down', 'press:x', 'wait:2'],
                    env={'THPS_P8_GUI_QUICKSTART_MS': '600000'})
    assert result['returncode'] == 0, result['stderr'][-500:]
    assert result['steps'][-2]['state'] == QUICKSTART and result['steps'][-2]['launch'] == 0


def test_quick_start_never_skips_a_closed_play_gate():
    # A running game: the launcher shows Blocked, never the splash.
    blocked = qs_run('qs-blocked', ['wait:6', 'waitms:2000', 'wait:2'],
                     stub='echo \'%s\'' % (CHECK % ('false', 1, 0, 0, '{"pid": 999999}')))
    assert QUICKSTART not in [s['state'] for s in blocked['steps']] and blocked['steps'][-2]['state'] == BLOCKED
    # Graphics that still need preparing: the launcher opens as usual (no splash, no consent screen by itself).
    needed = qs_run('qs-needed', ['wait:6', 'waitms:2000', 'wait:2'], native=True)
    assert QUICKSTART not in [s['state'] for s in needed['steps']]
    assert needed['steps'][-2]['state'] == READY and 'handing off' not in needed['stdout']


def test_quick_start_only_fires_for_the_first_verdict_of_a_launch():
    # Cancelled once, a later "ready" verdict (the 1 s repoll) must not start the splash again.
    result = qs_run('qs-once', ['wait:6', 'press:b', 'waitms:3000', 'wait:2'],
                    env={'THPS_P8_GUI_QUICKSTART_MS': '1500'})
    states = [s['state'] for s in result['steps']]
    assert states.count(QUICKSTART) >= 1
    after = states[[i for i, s in enumerate(result['steps']) if s['action'] == 'press:b'][0] + 1:]
    assert QUICKSTART not in after and 'handing off' not in result['stdout']


# ------------------------------------------- the XDG save root (G1.1, desktop)

def run_xdg(name, files=None, env=None, actions=None):
    binary = driver.default_binary()
    if not binary.exists():
        if REQUIRED:
            pytest.fail(f'GUI binary missing: {binary} (run make gui)')
        pytest.skip(f'GUI binary missing: {binary}')
    spec = dict(installed=True, stub='clear', xdg=True, files=files or {}, env=env or {},
                actions=actions or ['wait:6'])
    return driver.run_spec(name, spec, '1280x800', None, binary)


def test_no_flags_keeps_everything_under_the_xdg_root():
    result = run_xdg('xdg-default')
    assert result['returncode'] == 0, result['stderr'][-500:]
    root = result['case'] / 'xdata' / 'project8native'
    assert (root / 'profiles' / 'default').is_dir()
    assert (root / 'cache').is_dir()
    assert (root / '.adopted-desktop-v1').is_file()
    # Nothing the player owns is written beside the (replaceable) install.
    assert not (result['case'] / 'config' / 'settings.toml').exists()
    assert not (result['case'] / 'saves').exists()
    text = {e['id']: e['text'] for e in result['report']['elements'] if e['id']}
    assert not text.get('play_adopt_body')


def test_earlier_saves_are_copied_once_and_the_player_is_told():
    result = run_xdg('xdg-adopt', files={
        'xdata/thps_p8/saves/slot1': 'legacy save',
        'saves/slot2': 'portable save'})
    assert result['returncode'] == 0, result['stderr'][-500:]
    case = result['case']
    saved = case / 'xdata' / 'project8native' / 'profiles' / 'default' / 'saves'
    assert (saved / 'slot1').read_text() == 'legacy save'
    # The originals are left exactly where they were.
    assert (case / 'xdata' / 'thps_p8' / 'saves' / 'slot1').read_text() == 'legacy save'
    assert (case / 'saves' / 'slot2').read_text() == 'portable save'
    text = {e['id']: e['text'] for e in result['report']['elements'] if e['id']}
    body = text['play_adopt_body']
    # The report clips element text, so the wording's tail is pinned by the catalog test, not here.
    assert body.startswith('Your saves from /') and str(case).startswith(body[16:][:40]), body


def test_an_unwritable_xdg_root_stops_with_a_clear_message():
    result = run_xdg('xdg-unwritable', files={'blocker': 'a file, not a folder'},
                     env={'XDG_DATA_HOME': '@CASE@/blocker/data'})
    assert result['returncode'] != 0
    assert 'cannot write to its save folder' in result['stderr']
    assert 'XDG_DATA_HOME' in result['stderr']


# A CPU without x86-64-v3 (THPS_P8_CPU_MISSING forces the branch on any machine; it can only take features away).
CPU_SENTENCE = 'This CPU lacks AVX2, which Project 8 Native requires.'
NO_AVX2 = {'THPS_P8_CPU_MISSING': 'avx2'}


def test_a_cpu_without_avx2_keeps_play_closed_and_says_why():
    result = run('cpu-no-avx2', ['wait:6', 'play', 'waitms:1500', 'wait:2'], stub='echo \'%s\'' % clear_json(),
                 stub_other=HANDOFF, env=NO_AVX2)
    assert result['returncode'] == 0, result['stderr'][-500:]
    assert CPU_SENTENCE in result['stderr'], 'the sentence goes to the log (stderr)'
    assert STARTING not in [s['state'] for s in result['steps']], 'Play does not start'
    assert 'handing off' not in result['stdout'] and not (result['case'] / 'handoff.json').exists()


def test_a_cpu_without_avx2_shows_the_sentence_on_the_play_screen():
    binary = driver.default_binary()
    if not binary.exists():
        pytest.skip(f'GUI binary missing: {binary}')
    result = driver.run_spec('play_cpu_unsupported-1280x800',
                             dict(installed=True, stub='clear', actions=['wait:6'], env=NO_AVX2),
                             '1280x800', None, binary)
    assert result['returncode'] == 0, result['stderr'][-500:]
    shown = json.dumps(result['report'], ensure_ascii=False)
    assert CPU_SENTENCE in shown, 'the Play screen names the reason'
    assert 'Play — unavailable on this processor' in shown


def test_quick_start_never_starts_on_a_cpu_without_avx2():
    result = qs_run('qs-cpu', ['wait:3', 'waitms:2500', 'wait:2'], env=NO_AVX2)
    assert result['returncode'] == 0, result['stderr'][-500:]
    assert QUICKSTART not in [s['state'] for s in result['steps']]
    assert 'handing off' not in result['stdout'] and not (result['case'] / 'handoff.json').exists()
