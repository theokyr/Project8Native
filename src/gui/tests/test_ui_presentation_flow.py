"""Launcher presentation rows, offscreen (plan M7).

Toggles launcher.ui_scale / launcher.high_contrast / launcher.reduce_motion
through the real Settings screen (pad events) and checks both the bytes written
to config/settings.toml and what the rendered tree did: the density-independent
pixel ratio, the contrast token sheet, and the button transitions. Also proves
the values never reach the launch argv.
"""
from __future__ import annotations

import sys
import tomllib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from test_ui_settings_flow import (ENTER, ENTER_TOP, PLAY, CLEAR, RECORD_ARGV, argv,  # noqa: E402
                                   requested, run)

# The content surface (bg-1) of each theme, as the GUI reports it: from the token source.
_THEMES = tomllib.loads((HERE.parent / 'tools' / 'tokens.toml').read_text())['themes']
SURFACE = _THEMES['default']['bg-1'].lstrip('#').lower()
SURFACE_HC = _THEMES['hc']['bg-1'].lstrip('#').lower()

TO_SCALE = ENTER + ['nav:down'] * 6          # size, monitor, mode, fit, perf, labels -> text size


def last(result):
    return result['steps'][-1]


def test_default_renders_at_100_percent_with_default_colours_and_motion():
    result = run('m7-default', ENTER + ['wait:2'], stub=CLEAR)
    step = last(result)
    assert (step['scale'], step['dpr'], step['hc'], step['calm']) == ('100', '1.00', '0', '0')
    assert step['bg'] == SURFACE and step['trans'] == '1'


def test_text_size_steps_130_150_and_back_and_rescales_the_ui():
    r130 = run('m7-scale130', TO_SCALE + ['nav:right', 'wait:2'], stub=CLEAR)
    assert requested(r130) == {'launcher.ui_scale': '130'}
    assert (last(r130)['scale'], last(r130)['dpr']) == ('130', '1.30')
    assert last(r130)['sel'] == 'launcher.ui_scale'
    r150 = run('m7-scale150', TO_SCALE + ['nav:right', 'nav:right', 'wait:2'], stub=CLEAR)
    assert requested(r150) == {'launcher.ui_scale': '150'}
    assert last(r150)['dpr'] == '1.50'
    back = run('m7-scale-back', TO_SCALE + ['nav:right', 'nav:right', 'nav:right', 'wait:2'],
               stub=CLEAR)
    assert requested(back) == {}, 'stepping back to 100% erases the key'
    assert last(back)['dpr'] == '1.00'


def test_high_contrast_swaps_the_token_sheet_and_toggles_back():
    on = run('m7-hc-on', TO_SCALE + ['nav:down', 'press:a', 'wait:2'], stub=CLEAR)
    assert requested(on) == {'launcher.high_contrast': 'true'}
    assert last(on)['hc'] == '1' and last(on)['bg'] == SURFACE_HC
    assert last(on)['sel'] == 'launcher.high_contrast'
    off = run('m7-hc-off', TO_SCALE + ['nav:down', 'press:a', 'press:a', 'wait:2'], stub=CLEAR)
    assert requested(off) == {} and last(off)['hc'] == '0' and last(off)['bg'] == SURFACE


def test_reduce_motion_removes_button_transitions_and_toggles_back():
    on = run('m7-calm-on', TO_SCALE + ['nav:down', 'nav:down', 'press:a', 'wait:2'], stub=CLEAR)
    assert requested(on) == {'launcher.reduce_motion': 'true'}
    assert last(on)['calm'] == '1' and last(on)['trans'] == '0'
    assert last(on)['sel'] == 'launcher.reduce_motion'
    off = run('m7-calm-off', TO_SCALE + ['nav:down', 'nav:down', 'press:a', 'press:a', 'wait:2'],
              stub=CLEAR)
    assert requested(off) == {} and last(off)['trans'] == '1'


def test_quick_start_toggles_in_settings_and_never_reaches_the_launch_argv():
    # Startup group, the first row of Settings.
    on = run('m8-quick-on', ENTER_TOP + ['press:a', 'wait:2'], stub=CLEAR)
    assert requested(on) == {'launcher.quick_start': 'true'}
    assert last(on)['sel'] == 'launcher.quick_start'
    off = run('m8-quick-off', ENTER_TOP + ['press:a', 'press:a', 'wait:2'],
              stub=CLEAR)
    assert requested(off) == {}
    base = run('m8-quick-argv-base', ENTER + PLAY, stub=CLEAR, stub_other=RECORD_ARGV)
    both = run('m8-quick-argv', ENTER_TOP + ['press:a', 'wait:2'] + PLAY,
               stub=CLEAR, stub_other=RECORD_ARGV)
    assert requested(both) == {'launcher.quick_start': 'true'}
    def norm(result):
        return [a.replace(str(result['case']), '@CASE@') for a in argv(result)]
    assert norm(both) == norm(base)


def test_presentation_values_never_reach_the_launch_argv():
    base = run('m7-argv-base', ENTER + PLAY, stub=CLEAR, stub_other=RECORD_ARGV)
    both = run('m7-argv-both', TO_SCALE + ['nav:right', 'nav:down', 'press:a', 'nav:down',
                                           'press:a', 'wait:2'] + PLAY,
               stub=CLEAR, stub_other=RECORD_ARGV)
    assert requested(both) == {'launcher.ui_scale': '130', 'launcher.high_contrast': 'true',
                               'launcher.reduce_motion': 'true'}
    def norm(result):
        return [a.replace(str(result['case']), '@CASE@') for a in argv(result)]
    assert norm(both) == norm(base)


def test_saved_values_apply_at_the_next_start():
    files = {'config/settings.toml':
             'schema_version = 2\n\n[requested]\n"launcher.ui_scale" = "150"\n"launcher.high_contrast" = "true"\n'}
    result = run('m7-persisted', ['wait:2'], stub=CLEAR, files=files)
    step = last(result)
    assert (step['dpr'], step['hc'], step['bg']) == ('1.50', '1', '000000')
