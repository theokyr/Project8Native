"""Scripted pad/keyboard traversals of the v1 shell (plan M2).

Each test drives the real thps_p8_gui (built with THPS_P8_GUI_TEST_HOOKS) under
SDL_VIDEODRIVER=offscreen through the M0 `press:` / `key:` driver and reads the
`thps_p8_gui_test:` trace the app prints after every step. It proves code paths
(bumpers move the ring, B never destroys, a modal traps focus, the prompt bar
follows the input source); it cannot prove a player can reach them on a real
pad - that is the owner's Deck pass.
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


def trace(name, actions, **kwargs):
    binary = driver.default_binary()
    if not binary.exists():
        if REQUIRED:
            pytest.fail(f'GUI binary missing: {binary} (run make gui)')
        pytest.skip(f'GUI binary missing: {binary}')
    result = driver.run_script(name, actions, binary=binary, **kwargs)
    assert result['returncode'] == 0, result['stderr'][-600:]
    steps = []
    for line in result['stdout'].splitlines():
        m = LINE.match(line)
        if not m:
            continue
        step = dict(step=int(m[1]), action=m[2], quit=int(m[5]), focus=m[6])
        # prompts= is the last token and may hold no spaces; the rest are k=v.
        step.update({k: v for k, v in FIELD.findall(m[7] or '')})
        steps.append(step)
    assert steps, result['stdout'][-400:]
    return steps


def after(steps, action_index):
    """State after the Nth scripted action (1-based, skipping 'initial')."""
    return steps[action_index]


def test_bumpers_walk_the_ring_and_wrap():
    steps = trace('nav-ring', ['wait:2', 'press:rb', 'press:rb', 'press:rb',
                               'press:rb', 'press:lb', 'press:lb'])
    # Walk RB x4 from Play: Settings, Profiles, Help, Play; then LB x2: Help, Profiles.
    visited = []
    for s in steps:
        if not visited or visited[-1] != s['section']:
            visited.append(s['section'])
    assert visited[:5] == ['play', 'settings', 'profiles', 'help', 'play']
    assert visited[5:7] == ['help', 'profiles']


def test_focus_follows_the_selected_tab():
    steps = trace('nav-focus', ['wait:2', 'press:rb', 'wait:2', 'press:rb', 'wait:2'])
    by_section = {s['section']: s['focus'] for s in steps}
    # M4: Settings names its first row as the initial focus (LB/RB are intents,
    # so the bumpers keep working from there).
    assert by_section['settings'] == 'setting_launcher_2equick_5fstart_action'
    assert by_section['profiles'] == 'tab_profiles'


def test_b_from_a_section_goes_home_and_does_not_quit():
    steps = trace('nav-home', ['wait:2', 'press:rb', 'wait:2', 'press:b', 'wait:2'])
    last = steps[-2]  # the 'wait:2' after press:b (final step is the auto-quit)
    assert last['section'] == 'play'
    assert all(s['quit'] == 0 for s in steps[:-1])
    assert last['armed'] == '0'


def test_double_b_on_play_arms_then_quits():
    steps = trace('nav-quit', ['wait:2', 'press:b', 'wait:2', 'press:b', 'wait:2'])
    armed = [s for s in steps if s['armed'] == '1']
    assert armed, 'first B on Play arms the quit window'
    assert 'quit_again' in armed[0]['prompts'], armed[0]['prompts']
    # The second B ends the loop inside the event pump, so the driver never gets
    # to trace its own end-of-script 'quit' step: the trace stops at the press.
    assert steps[-1]['action'] == 'press:b', steps[-1]


def test_single_b_alone_never_quits():
    # A lone B arms and the driver's own end-of-script quit is the only exit.
    steps = trace('nav-single-b', ['wait:2', 'press:b', 'wait:2'])
    assert steps[-1]['action'] == 'quit'  # only the driver's own end-of-script exit
    assert steps[-2]['quit'] == 0 and steps[-2]['armed'] == '1'


def test_other_input_between_the_two_bs_disarms():
    steps = trace('nav-disarm', ['wait:2', 'press:b', 'wait:2', 'nav:down',
                                 'wait:2', 'press:b', 'wait:2'])
    # nav:down is a non-Back press: the second B must re-arm, not quit.
    assert steps[-1]['action'] == 'quit'
    assert all(s['quit'] == 0 for s in steps[:-1])
    assert steps[-2]['armed'] == '1'


def test_modal_traps_focus_and_b_cancels_it():
    steps = trace('nav-modal', [
        'wait:2', 'press:rb', 'wait:2', 'test_modal_stop_copying', 'wait:2',
        'press:rb', 'nav:right', 'nav:down', 'wait:2', 'press:b', 'wait:2'])
    opened = next(s for s in steps if s['modal'] == 'stop_copying')
    assert opened['focus'] == 'shell_modal_safe', 'safe choice is focused first'
    assert opened['prompts'].startswith('A>select'), opened['prompts']
    trapped = [s for s in steps if s['modal'] == 'stop_copying']
    # Bumpers and d-pad cannot move the section or pull focus out of the modal.
    assert all(s['section'] == 'settings' for s in trapped)
    assert all(s['focus'].startswith('shell_modal_') for s in trapped)
    closed = steps[-2]
    assert closed['modal'] == 'none' and closed['section'] == 'settings'
    assert closed['quit'] == 0
    # The pusher was the Settings list's first row (M4 initial focus: Startup's Quick start).
    assert closed['focus'] == 'setting_launcher_2equick_5fstart_action', \
        'focus is restored to the pusher'


def test_modal_danger_choice_prompts_confirm():
    steps = trace('nav-modal-danger', [
        'wait:2', 'test_modal_stop_copying', 'wait:2', 'nav:right', 'wait:2'])
    s = steps[-2]
    assert s['focus'] == 'shell_modal_danger'
    assert s['prompts'].startswith('A>confirm'), s['prompts']
    assert 'B>cancel' in s['prompts']


def test_xy_are_semantic_intents_not_keys():
    steps = trace('nav-xy', ['wait:2', 'press:x', 'wait:2', 'press:y', 'wait:2'])
    seen = [s['intent'] for s in steps]
    assert 'reset' in seen and seen[-2] == 'help'
    assert all(s['section'] == 'play' for s in steps)


def test_prompt_bar_follows_the_input_source():
    pad = trace('nav-prompts-pad', ['wait:2'])
    assert pad[-2]['prompts'] == 'A>select|LB+RB>sections|B>quit', pad[-2]['prompts']
    kb = trace('nav-prompts-key', ['wait:2', 'key:pageup', 'wait:2'])
    last = kb[-2]
    assert last['section'] == 'help'
    assert last['prompts'] == 'Enter>open|H>help|PgUp+PgDn>sections|Esc>back', last['prompts']


def test_keyboard_semantics_match_the_pad():
    steps = trace('nav-keys', ['wait:2', 'key:pagedown', 'wait:2', 'key:r', 'wait:2',
                               'key:escape', 'wait:2'])
    assert any(s['section'] == 'settings' for s in steps)
    assert any(s['intent'] == 'reset' for s in steps)
    assert steps[-2]['section'] == 'play' and steps[-2]['quit'] == 0


def test_setup_mode_has_no_tabs():
    steps = trace('nav-setup', ['wait:2', 'press:rb', 'wait:2', 'press:b', 'wait:2'],
                  installed=False)
    assert all(s['nav'] == 'setup_welcome' for s in steps)
    assert steps[-3]['armed'] == '0' and steps[-2]['armed'] == '1'
