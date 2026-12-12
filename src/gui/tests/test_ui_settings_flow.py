"""Settings section flows, offscreen.

Drives the real thps_p8_gui (THPS_P8_GUI_TEST_HOOKS, SDL_VIDEODRIVER=offscreen)
through the scripted M0 driver against a throwaway synthetic install whose
`thps_p8_launch` is an sh stub. The scripts press real pad events (D-pad, A, B,
X, Y), so Left/Right, the value picker, reset and reset-all all travel the same
path a player's controller takes. Each test then asserts the bytes written to
config/settings.toml and, through the stub's recorded argv, what the launcher
would hand the game (BuildLaunchArgv).

Headless proof only: it shows the code paths run, not that a person can reach
them on a pad (project memory: "Headless UI verification limit").
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import layout_gate_driver as driver  # noqa: E402
import os  # noqa: E402

REQUIRED = os.environ.get('THPS_P8_GUI_REQUIRE') == '1'
LINE = re.compile(r'thps_p8_gui_test: step=(\d+) action=(\S+) state=(\d+) '
                  r'launch=([01]) quit=([01]) focus=(\S+)(?: (.*))?$')
FIELD = re.compile(r'(\w+)=(\S+)')

CLEAR = driver.SUPERVISOR_STUBS['clear']
RECORD_ARGV = 'printf \'%s\\n\' "$*" > "$D/argv.txt"\necho captured'

ENTER_TOP = ['waitms:400', 'press:rb', 'wait:2']      # Settings, first row (Startup: Quick start) focused
ENTER = ENTER_TOP + ['nav:down']                     # past Quick start: the first game setting (window size)
PLAY = ['wait:2', 'play', 'waitms:3000']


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
    assert result['returncode'] == 0, result['stderr'][-500:]
    return result


def settings_text(result):
    path = result['case'] / 'config' / 'settings.toml'
    return path.read_text() if path.exists() else ''


def requested(result):
    """The [requested] table as a dict of id -> value."""
    return dict(re.findall(r'^"([^"]+)" = "([^"]*)"$', settings_text(result), re.M))


def argv(result):
    path = result['case'] / 'argv.txt'
    assert path.exists(), 'the supervisor stub never received a launch'
    return path.read_text().split()


def row_focus(step):
    return step['sel']


def test_every_value_changes_with_the_dpad_and_reaches_settings_toml_and_argv():
    # window size, (monitor skipped), mode, output fit, performance, button labels.
    acts = (ENTER + ['nav:right', 'nav:down', 'nav:down', 'nav:right',
                     'nav:down', 'nav:right', 'nav:down', 'nav:right',
                     'nav:down', 'nav:right'] + PLAY)
    result = run('m4-values', acts, stub=CLEAR, stub_other=RECORD_ARGV)
    assert requested(result) == {
        'display.window_size': '720p',
        'display.mode': 'true',
        'display.output_fit': 'stretch',
        'graphics.performance_preset': 'false',
        'controls.gamepad_prompt_labels': 'a_b',
    }
    flags = argv(result)
    assert '--resolution=720p' in flags and '--fullscreen=true' in flags
    assert '--present_letterbox=false' in flags
    assert not any(f.startswith('--gpu_cp_fastpath') for f in flags), \
        'Performance boost Off emits none of the performance bundle'
    assert '--gpu_plugin=xenos' in flags and '--mnk_mode=true' in flags
    # The trace follows the focused row through the list.
    sels = [s['sel'] for s in result['steps']]
    for expected in ('display.window_size', 'display.monitor', 'display.mode',
                     'display.output_fit', 'graphics.performance_preset',
                     'controls.gamepad_prompt_labels'):
        assert expected in sels, sels


def test_left_wraps_backwards_and_back_to_default_erases_the_key():
    result = run('m4-wrap', ENTER + ['nav:left', 'wait:2'] + PLAY, stub=CLEAR,
                 stub_other=RECORD_ARGV)
    assert requested(result) == {'display.window_size': '1280x800'}, \
        'Left from Game default wraps to the last size'
    assert '--window_width=1280' in argv(result)
    result = run('m4-wrap-round', ENTER + ['nav:left', 'wait:2', 'nav:right', 'wait:2'],
                 stub=CLEAR)
    assert requested(result) == {}, 'stepping back onto Game default removes the key'


def test_two_state_rows_keep_default_erase_and_a_toggles_them():
    # performance is the 5th row (monitor present): down x4 then A toggles Off, A again On.
    acts = ENTER + ['nav:down'] * 4 + ['press:a', 'wait:2']
    off = run('m4-perf-off', acts, stub=CLEAR)
    assert requested(off) == {'graphics.performance_preset': 'false'}
    on = run('m4-perf-on', acts + ['press:a', 'wait:2'], stub=CLEAR)
    assert requested(on) == {}, 'turning it back On erases the key (default-erase)'
    assert any(s['sel'] == 'graphics.performance_preset' for s in on['steps'])


def test_x_resets_the_focused_row_and_y_toggles_help():
    result = run('m4-reset', ENTER + ['nav:right', 'wait:2', 'nav:down', 'nav:down',
                                       'nav:right', 'wait:2', 'nav:up', 'nav:up',
                                       'press:x', 'wait:2', 'press:y', 'wait:2'],
                 stub=CLEAR)
    assert requested(result) == {'display.mode': 'true'}, \
        'X removed only the focused row (window size), mode stayed'
    last = result['steps'][-2]
    assert last['intent'] == 'help'


def test_picker_modal_picks_by_list_and_b_leaves_the_value_alone():
    # A on Render resolution opens the picker on the current value (index 0).
    opened = run('m4-picker-open', ENTER + ['press:a', 'wait:2'], stub=CLEAR)
    step = opened['steps'][-2]
    assert step['modal'] == 'value_picker' and step['focus'] == 'picker_item_0'
    assert requested(opened) == {}
    # Move to the third entry (1080p) and pick it.
    picked = run('m4-picker-pick', ENTER + ['press:a', 'wait:2', 'nav:down', 'nav:down',
                                             'press:a', 'wait:2'] + PLAY,
                 stub=CLEAR, stub_other=RECORD_ARGV)
    assert requested(picked) == {'display.window_size': '1080p'}
    assert '--resolution=1080p' in argv(picked)
    after = picked['steps'][-4]
    assert after['modal'] == 'none' and after['focus'].startswith('setting_'), \
        'the picker closes and the row regains focus'
    # B cancels: nothing is written.
    cancelled = run('m4-picker-cancel', ENTER + ['press:a', 'wait:2', 'nav:down',
                                                  'press:b', 'wait:2'], stub=CLEAR)
    assert requested(cancelled) == {}
    assert cancelled['steps'][-2]['modal'] == 'none'


def test_reset_all_asks_first_and_only_the_danger_choice_resets():
    # Set two values, then walk to the footer's Reset all.
    seed = ENTER + ['nav:right', 'wait:2', 'nav:down', 'nav:down', 'nav:right', 'wait:2']
    # Rows 2-6 (monitor ... labels), the 3 Launcher rows, then past the last row onto Reset all.
    walk = seed + ['nav:down'] * 7 + ['nav:down']
    asked = run('m4-reset-all-ask', walk + ['press:a', 'wait:2'], stub=CLEAR)
    step = asked['steps'][-2]
    assert step['modal'] == 'reset_settings' and step['focus'] == 'shell_modal_safe', step
    assert requested(asked) == {'display.window_size': '720p', 'display.mode': 'true'}
    kept = run('m4-reset-all-keep', walk + ['press:a', 'wait:2', 'press:a', 'wait:2'],
               stub=CLEAR)
    assert kept['steps'][-2]['modal'] == 'none'
    assert requested(kept) == {'display.window_size': '720p', 'display.mode': 'true'}, \
        'the safe choice keeps every setting'
    backed = run('m4-reset-all-b', walk + ['press:a', 'wait:2', 'press:b', 'wait:2'],
                 stub=CLEAR)
    assert requested(backed) == {'display.window_size': '720p', 'display.mode': 'true'}
    reset = run('m4-reset-all-do', walk + ['press:a', 'wait:2', 'nav:right', 'press:a',
                                            'wait:2'], stub=CLEAR)
    assert requested(reset) == {}, settings_text(reset)


def test_native_stage_hides_rows_the_native_renderer_does_not_use():
    plain = run('m4-plain-rows', ENTER, stub=CLEAR)
    native = run('m4-native-rows', ENTER, stub=CLEAR,
                 files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    assert plain['steps'][-2]['rows'] == '10'
    assert native['steps'][-2]['rows'] == '11', \
        'Performance boost and Picture shape are not offered on a native stage; Aspect and Smooth video transitions are'
    # Walking the native list never lands on a hidden row.
    walk = run('m4-native-walk', ENTER + ['nav:down'] * 5, stub=CLEAR,
               files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    sels = {s['sel'] for s in walk['steps']}
    assert 'graphics.performance_preset' not in sels
    assert 'display.output_fit' not in sels


def test_the_prompt_bar_names_toggle_and_picker_rows_differently():
    toggle = run('m4-prompt-toggle', ENTER + ['nav:down'] * 4 + ['wait:2'], stub=CLEAR)
    picker = run('m4-prompt-picker', ENTER + ['wait:2'], stub=CLEAR)
    assert 'a>toggle' in toggle['steps'][-2]['prompts'].lower()
    assert 'a>open' in picker['steps'][-2]['prompts'].lower()
    assert 'x>reset' in picker['steps'][-2]['prompts'].lower()
    assert 'y>help' in picker['steps'][-2]['prompts'].lower()


def test_frame_pacing_is_native_only_defaults_to_mailbox_and_maps_to_the_cvar():
    # Native stage rows: size, monitor, mode, aspect, frame pacing, button labels.
    default = run('m4-pacing-default', ENTER + PLAY, stub=CLEAR, stub_other=RECORD_ARGV,
                  files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    assert requested(default) == {}
    assert '--native_present_mode=1' in argv(default), 'MAILBOX is the native default'
    classic = run('m4-pacing-classic', ENTER + ['nav:down'] * 4 + ['press:a', 'wait:2'] + PLAY,
                  stub=CLEAR, stub_other=RECORD_ARGV, files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    assert requested(classic) == {'graphics.frame_pacing': 'classic'}
    assert classic['steps'][-2]['sel'] == 'graphics.frame_pacing' or \
        any(s['sel'] == 'graphics.frame_pacing' for s in classic['steps'])
    flags = argv(classic)
    assert '--native_present_mode=0' in flags and '--native_present_mode=1' not in flags
    back = run('m4-pacing-back', ENTER + ['nav:down'] * 4 + ['press:a', 'wait:2', 'press:a', 'wait:2'],
               stub=CLEAR, files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    assert requested(back) == {}, 'Smooth is the default: the key is erased'
    # The emulated stage never shows the row and never gets the flag.
    plain = run('m4-pacing-plain', ENTER + PLAY, stub=CLEAR, stub_other=RECORD_ARGV)
    assert not any(f.startswith('--native_present_mode') for f in argv(plain))
    assert not any(s.get('sel') == 'graphics.frame_pacing' for s in plain['steps'])


def test_aspect_is_native_only_and_maps_to_native_aspect():
    # Native stage rows: size, monitor, mode, aspect (4th), frame pacing, button labels.
    default = run('m4-aspect-default', ENTER + PLAY, stub=CLEAR, stub_other=RECORD_ARGV,
                  files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    assert requested(default) == {}
    flags = argv(default)
    assert '--native_aspect=fill' in flags and sum(f.startswith('--native_aspect=') for f in flags) == 1, \
        'Fill screen is the native default'
    # A opens the picker on the default; the next entry is the first other shape.
    picked = run('m4-aspect-pick', ENTER + ['nav:down'] * 3 + ['press:a', 'wait:2', 'nav:down',
                                                                'press:a', 'wait:2'] + PLAY,
                 stub=CLEAR, stub_other=RECORD_ARGV, files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    chosen = requested(picked).get('display.aspect')
    assert chosen in ('fill', 'letterbox', 'stretch'), requested(picked)
    assert f'--native_aspect={chosen}' in argv(picked)
    assert any(s['sel'] == 'display.aspect' for s in picked['steps'])
    # The emulated stage never shows the row and never gets the flag.
    plain = run('m4-aspect-plain', ENTER + PLAY, stub=CLEAR, stub_other=RECORD_ARGV)
    assert not any(f.startswith('--native_aspect') for f in argv(plain))
    assert not any(s.get('sel') == 'display.aspect' for s in plain['steps'])


def test_movie_gap_hold_is_native_only_defaults_on_and_off_is_the_original_game():
    # Native stage rows: size, monitor, mode, aspect, frame pacing, smooth video transitions (6th).
    default = run('m4-gap-default', ENTER + PLAY, stub=CLEAR, stub_other=RECORD_ARGV,
                  files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    assert requested(default) == {}
    flags = argv(default)
    assert '--native_movie_gap_hold=true' in flags and \
        sum(f.startswith('--native_movie_gap_hold=') for f in flags) == 1, 'the hold is the native default'
    off = run('m4-gap-off', ENTER + ['nav:down'] * 5 + ['press:a', 'wait:2'] + PLAY,
              stub=CLEAR, stub_other=RECORD_ARGV, files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    assert requested(off) == {'graphics.movie_gap_hold': 'false'}
    assert any(s.get('sel') == 'graphics.movie_gap_hold' for s in off['steps'])
    flags = argv(off)
    assert '--native_movie_gap_hold=false' in flags and '--native_movie_gap_hold=true' not in flags
    back = run('m4-gap-back', ENTER + ['nav:down'] * 5 + ['press:a', 'wait:2', 'press:a', 'wait:2'],
               stub=CLEAR, files={'launch.args': driver.NATIVE_LAUNCH_ARGS})
    assert requested(back) == {}, 'On is the default: the key is erased'
    # The emulated stage never shows the row and never gets the flag.
    plain = run('m4-gap-plain', ENTER + PLAY, stub=CLEAR, stub_other=RECORD_ARGV)
    assert not any(f.startswith('--native_movie_gap_hold') for f in argv(plain))
    assert not any(s.get('sel') == 'graphics.movie_gap_hold' for s in plain['steps'])
