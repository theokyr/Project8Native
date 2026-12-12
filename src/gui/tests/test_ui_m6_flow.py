"""Profiles, Help, Support report, About, Settings recovery, toast and the
quit-launcher confirm, offscreen.

Drives the real thps_p8_gui (THPS_P8_GUI_TEST_HOOKS, SDL_VIDEODRIVER=offscreen,
the shell) through the scripted M0 driver against throwaway synthetic installs.
Profiles runs against REAL explicit profile authority (a profiles root under the
case dir); a profile switch never re-executes the launcher in a scripted run, it
prints the handoff argv instead. No game, no supervisor, no disc.

It proves code paths and wiring; it cannot prove a player can reach any of it on
a real controller, nor how the Deck's Game Mode treats the screens.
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
TO_PROFILES = ['wait:2', 'press:rb', 'press:rb', 'wait:2']
TO_HELP = ['wait:2', 'press:rb', 'press:rb', 'press:rb', 'wait:2']


def fnv1a(data: bytes) -> int:
    h = 14695981039346656037
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def run(name, actions, size='1280x800', **spec):
    binary = driver.default_binary()
    if not binary.exists():
        if REQUIRED:
            pytest.fail(f'GUI binary missing: {binary} (run make gui)')
        pytest.skip(f'GUI binary missing: {binary}')
    spec.setdefault('installed', True)
    spec.setdefault('stub', 'clear')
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


def profiles(name, actions, **extra):
    spec = driver.real_profiles()
    spec.update(extra)
    return run(name, actions, **spec)


def last(result):
    return [s for s in result['steps'] if s['action'] != 'quit'][-1]


def listing(result):
    root = result['case'] / 'profiles'
    return sorted(p.name for p in root.iterdir()) if root.exists() else []


# -------------------------------------------------------------------- Profiles

def test_profiles_tab_is_real_authority_and_focus_lands_on_the_other_profile():
    step = last(profiles('m6-prof-list', TO_PROFILES))
    assert step['nav'] == 'profiles' and step['section'] == 'profiles'
    assert step['prof'] == '2:1:1:tab'          # 2 profiles, Profile 2 selected, available
    assert step['focus'] == 'profile_row_1'     # not the active one
    assert 'Y>help' in step['prompts'] and 'A>open' in step['prompts']


def test_without_authority_the_tab_is_hidden_and_the_ring_skips_it():
    result = run('m6-no-tab', ['wait:6', 'press:rb', 'press:rb', 'wait:2'],
                 no_profiles_tab=True)
    step = last(result)
    assert step['section'] == 'help' and step['prof'].endswith(':notab')


def test_switching_asks_first_and_b_changes_nothing():
    result = profiles('m6-prof-cancel', TO_PROFILES + ['press:a', 'wait:2'])
    step = last(result)
    assert step['modal'] == 'switch_profile' and step['focus'] == 'shell_modal_safe'
    assert 'A>confirm' not in step['prompts'] and 'B>cancel' in step['prompts']
    result = profiles('m6-prof-cancel2', TO_PROFILES + ['press:a', 'wait:2', 'press:b', 'wait:2'])
    step = last(result)
    assert step['modal'] == 'none' and step['quit'] == 0 and step['focus'] == 'profile_row_1'
    assert listing(result) == ['Profile 1', 'Profile 2']
    assert 'profile switch handoff' not in result['stdout']


def test_confirming_hands_off_to_the_launcher_under_the_other_profile():
    result = profiles('m6-prof-switch', TO_PROFILES + ['press:a', 'wait:2', 'nav:right',
                                                       'press:a', 'wait:3'])
    assert 'profile switch handoff' in result['stdout']
    handoff = next(l for l in result['stdout'].splitlines() if 'profile switch handoff' in l)
    assert '[--profile=Profile 2]' in handoff
    assert '[--game-root=' in handoff and '[--profiles-root=' in handoff
    assert listing(result) == ['Profile 1', 'Profile 2']      # switching creates nothing


def test_new_profile_is_a_confirmed_create_then_switch():
    result = profiles('m6-prof-new', TO_PROFILES + ['nav:down', 'wait:1', 'press:a', 'wait:2'])
    step = last(result)
    assert step['modal'] == 'switch_profile' and step['prof'].split(':')[1] == '2'
    assert listing(result) == ['Profile 1', 'Profile 2']      # nothing created by asking
    result = profiles('m6-prof-new2', TO_PROFILES + ['nav:down', 'press:a', 'wait:2', 'nav:right',
                                                     'press:a', 'wait:3'])
    assert listing(result) == ['Profile 1', 'Profile 2', 'Profile 3']
    marker = result['case'] / 'profiles' / 'Profile 3' / '.thp8-profile'
    assert marker.read_text() == 'thp8_profile = 1\n'
    assert '[--profile=Profile 3]' in result['stdout']


def test_pressing_the_active_profile_does_nothing():
    # nav:up from Profile 2 reaches the active row; A on it opens no modal.
    result = profiles('m6-prof-active', TO_PROFILES + ['nav:up', 'press:a', 'wait:2'])
    step = last(result)
    assert step['focus'] == 'profile_row_0' and step['modal'] == 'none'


# ------------------------------------------------------------------------ Help

def test_help_lists_five_items_and_y_opens_controls_for_the_screen_you_are_on():
    step = last(run('m6-help', TO_HELP))
    assert step['section'] == 'help' and step['focus'] == 'help_support'
    assert 'Y>help' in step['prompts']
    # Y from Play: the controls screen (pushed), B returns focus to where it was.
    result = run('m6-y-play', ['wait:6', 'press:y', 'wait:2', 'press:b', 'wait:2'])
    steps = result['steps']
    topic = next(s for s in steps if s['nav'] == 'help_topic')
    assert topic['pushed'] == '1' and topic['focus'] == 'topic_body'
    assert last(result)['nav'] == 'play' and last(result)['focus'] == 'play_primary'


def test_controls_screen_scrolls_with_the_pad_and_b_returns_to_help():
    result = run('m6-topic', TO_HELP + ['nav:down'] * 4 + ['press:a', 'wait:2', 'press:b',
                                       'wait:2'])
    opened = [s for s in result['steps'] if s['nav'] == 'help_topic']
    assert opened and opened[0]['focus'] == 'topic_body'
    assert opened[0]['prompts'].startswith('R')          # "R Stick  Scroll" leads the bar
    assert last(result)['nav'] == 'help' and last(result)['focus'] == 'help_controls'


def test_about_names_the_product_and_makes_no_affiliation_claim():
    result = driver.run_screen('help_about', '1280x800', None)
    assert result['report'] is not None
    text = {e['id']: e['text'] for e in result['report']['elements'] if e['id']}
    assert text['about_title'] == 'Project 8 Native'
    assert "Tony Hawk's Project 8" in text['about_tagline']
    assert text['about_build'].startswith('Version')
    assert text['about_disclaimer_v1'].startswith('Not affiliated with')
    assert 'NOTICE' in text['about_credits_v1'] or 'Built with' in text['about_credits_v1']


# -------------------------------------------------------------- Support report

def find_saved_report(case):
    found = sorted(case.rglob('report.json'))
    return found[0] if found else None


def test_support_report_preview_save_is_byte_identical_and_local_only():
    result = run('m6-sup', TO_HELP + ['press:a', 'wait:3'])
    opened = last(result)
    assert opened['nav'] == 'support_report' and opened['pushed'] == '1'
    assert opened['focus'] == 'sup_save' and opened['supsaved'] == '0'
    assert find_saved_report(result['case']) is None          # previewing writes nothing
    result = run('m6-sup2', TO_HELP + ['press:a', 'wait:2', 'press:a', 'wait:3'])
    step = last(result)
    assert step['supsaved'] == '1'
    saved = find_saved_report(result['case'])
    assert saved is not None
    data = saved.read_bytes()
    length, digest = step['sup'].split(':')
    assert int(length) == len(data) and int(digest, 16) == fnv1a(data), \
        'the saved bytes are exactly the previewed bytes'
    text = data.decode()
    assert str(result['case']) not in text and str(Path.home()) not in text
    assert 'upload' not in result['stdout'].lower()


def test_support_back_pops_to_help_and_forgets_the_preview():
    result = run('m6-sup-back', TO_HELP + ['press:a', 'wait:2', 'press:b', 'wait:2'])
    step = last(result)
    assert step['nav'] == 'help' and step['focus'] == 'help_support' and step['sup'] == 'none'


def test_support_preview_scrolls_with_dpad_pages_with_bumpers_and_does_not_trap_focus():
    result = run('m6-sup-scroll', TO_HELP + ['press:a', 'wait:2', 'nav:up', 'wait:2',
                                             'nav:down', 'nav:down', 'wait:2'])
    steps = result['steps']
    at_top = next(s for s in steps if s['focus'] == 'sup_preview')
    assert at_top['suppct'] == '0'
    assert int(last(result)['suppct']) > 0 and last(result)['focus'] == 'sup_preview'
    paged = run('m6-sup-page', TO_HELP + ['press:a', 'wait:2', 'press:rb', 'wait:2'])
    assert int(last(paged)['suppct']) > 0
    # Scrolling to the end hands the key back to navigation (Save is below).
    many = run('m6-sup-end', TO_HELP + ['press:a', 'wait:2', 'nav:up'] + ['nav:down'] * 60 +
               ['wait:2'])
    end = last(many)
    assert end['suppct'] == '100' and end['focus'] == 'sup_save'


def test_open_folder_is_offered_only_when_it_can_work():
    def open_visible(result):
        el = {e['id']: e for e in result['report']['elements'] if e['id']}
        return 'sup_open' in el
    gate = driver.run_screen('support_saved', '1280x800', None)     # CAN_OPEN forced on
    assert open_visible(gate)
    no = dict(installed=True, stub='clear',
              actions=TO_HELP + ['press:a', 'wait:2', 'press:a', 'wait:3'])
    result = driver.run_spec('m6-sup-noopen', no, '1280x800', None, driver.default_binary())
    assert not open_visible(result)       # headless offscreen env: no display session


def test_play_notice_action_opens_the_support_report():
    crash = driver.CRASH_BREADCRUMB
    result = run('m6-notice', ['wait:6', 'nav:down', 'nav:down', 'nav:down', 'wait:1'],
                 files={'logs/last_launch.json': crash})
    focus = last(result)['focus']
    assert focus == 'play_notice_action', focus
    result = run('m6-notice2', ['wait:6', 'nav:down', 'nav:down', 'nav:down', 'press:a', 'wait:3',
                                'press:b', 'wait:2'],
                 files={'logs/last_launch.json': crash})
    opened = [s for s in result['steps'] if s['nav'] == 'support_report']
    assert opened
    assert last(result)['nav'] == 'play' and last(result)['focus'] == 'play_notice_action'


# ------------------------------------------------- Where are my files? / Troubleshooting

TO_FILES = TO_HELP + ['nav:down'] * 2 + ['press:a', 'wait:3']
TO_TROUBLE = TO_HELP + ['nav:down'] * 3 + ['press:a', 'wait:3']


def help_native(name, actions, **extra):
    spec = driver._help_native(actions, **extra)
    return run(name, spec.pop('actions'), **spec)


def text_of(result):
    return [e['text'] for e in result['report']['elements'] if e['text']]


def test_files_screen_shows_the_resolved_paths_and_no_open_buttons_without_a_display():
    result = help_native('m6-files', TO_FILES)
    step = last(result)
    assert step['nav'] == 'files' and step['pushed'] == '1' and step['focus'] == 'files_body'
    assert step['prompts'].startswith('R')                  # only the text box to scroll
    rows, opens, opened = step['files'].split(':', 2)
    assert rows == '10' and opens == '0' and opened == 'none'
    # Every path is the one the launcher resolved for this run, nothing typed in.
    data = result['case'] / 'xdata' / 'project8native'
    profile = data / 'profiles' / 'Profile 1'
    expected = {'data': data, 'saves': profile / 'saves',
                'settings': profile / 'config' / 'settings.toml',
                'graphics': data / 'native-translations', 'cache': data / 'cache',
                # The game's own log folder: no THPS_P8_LOG_DIR here, so the SDK default beside the
                # executable (the install folder); the launcher's per-profile logs are their own row.
                'game_logs': result['case'] / 'logs',
                'logs': profile / 'logs', 'reports': profile / 'logs' / 'support',
                'game': result['case'] / 'game', 'install': result['case']}
    shown = dict(item.split('=', 1) for item in step['filepaths'].split(','))
    assert set(shown) == set(expected)
    for key, path in expected.items():
        text = shown[key].replace('_', ' ')
        # the graphics set is <store>/<key>; every other row is exactly the path
        assert text == str(path) or (key == 'graphics' and text.startswith(str(path) + '/')), key
    shot = driver.run_screen('files_v1', '1280x800', None)
    texts = text_of(shot)
    ids = {e['id'] for e in shot['report']['elements'] if e['id']}
    assert not any(i.startswith('files_open_') for i in ids)
    assert any('cannot be opened' in t for t in texts)
    assert any(t.startswith('What is safe') for t in texts)       # what is safe, and what is not
    assert any(t.startswith('Caches are safe to delete') and 'Do not delete your saves' in t
               or t.startswith('Caches are safe') for t in texts)
    # In this fixture the data root sits under the install folder (the case dir holds
    # both), so the install warning is shown; the unit test covers the other layouts.
    assert any(t.startswith('Your data is inside the install folder') for t in texts)


def test_game_logs_row_follows_thps_p8_log_dir():
    # thps-p8-run exports THPS_P8_LOG_DIR=<user data>/logs and the game honours it: that is the row's folder.
    result = help_native('m6-files-logdir', TO_FILES,
                         env={'THPS_P8_LOG_DIR': '@CASE@/xdata/project8native/logs'})
    shown = dict(item.split('=', 1) for item in last(result)['filepaths'].split(','))
    data = result['case'] / 'xdata' / 'project8native'
    assert shown['game_logs'].replace('_', ' ') == str(data / 'logs')
    assert shown['logs'].replace('_', ' ') == str(data / 'profiles' / 'Profile 1' / 'logs')


def test_open_folder_exists_only_where_the_environment_allows_and_opens_the_resolved_folder():
    result = help_native('m6-files-open', TO_FILES, env={'THPS_P8_GUI_TEST_CAN_OPEN': '1'})
    step = last(result)
    rows, opens, _ = step['files'].split(':', 2)
    assert int(opens) >= 2 and step['focus'] == 'files_open_data'
    assert 'A>open' in step['prompts']
    case = result['case']
    result = help_native('m6-files-open2', TO_FILES + ['press:a', 'wait:2', 'nav:down', 'wait:1'],
                         env={'THPS_P8_GUI_TEST_CAN_OPEN': '1'})
    step = last(result)
    assert Path(step['files'].split(':', 2)[2]) == result['case'] / 'xdata' / 'project8native'
    assert step['focus'].startswith('files_open_') and step['focus'] != 'files_open_data'
    back = help_native('m6-files-back', TO_FILES + ['press:b', 'wait:2'],
                       env={'THPS_P8_GUI_TEST_CAN_OPEN': '1'})
    step = last(back)
    assert step['nav'] == 'help' and step['focus'] == 'help_files' and step['quit'] == 0


def test_files_open_pressed_with_no_environment_support_does_nothing():
    result = help_native('m6-files-noopen', TO_FILES + ['press:a', 'wait:2'])
    step = last(result)
    assert step['nav'] == 'files' and step['files'].endswith(':none')


# ----------------------------------------------------------- Old graphics files

STALE = dict(env=driver.STALE_CLOCK, files=driver.stale_graphics_files())
# Remove asks first; Cancel has the focus, so right then A confirms.
CONFIRM = ['press:a', 'wait:2', 'nav:right', 'press:a', 'wait:3', 'wait:1']
GRAPHICS = 'xdata/project8native/native-translations'
PIPELINES = 'xdata/project8native/native-pipelines'


def stale_on_disk(case: Path) -> list[str]:
    names = []
    for store in (GRAPHICS, PIPELINES):
        if (case / store).is_dir():
            names += sorted(p.name for p in (case / store).iterdir() if not p.name.startswith('.'))
    return names


def test_old_graphics_nothing_to_remove_keeps_remove_disabled():
    result = help_native('m6-clean-none', TO_FILES + ['nav:down', 'wait:1'])
    step = last(result)
    assert step['clean'] == '0:0:none'
    assert step['focus'] == 'files_body'                       # down scrolls; Remove is not a stop
    shot = driver.run_screen('files_v1', '1280x800', None)
    clean = [e for e in shot['report']['elements'] if e['id'] == 'files_clean']
    assert clean and not clean[0]['focusable']
    assert any(t == 'Nothing to remove.' for t in text_of(shot))
    assert not any(t.startswith('Another version you keep') for t in text_of(shot))


def test_old_graphics_are_found_on_their_own_and_shown_inline():
    result = help_native('m6-clean-found', TO_FILES + ['wait:1'], **STALE)
    step = last(result)
    # A cancelled preparation's folder, a cook without its receipt, and a set nobody used for 30 days.
    assert step['clean'].startswith('3:') and step['clean'].endswith(':none')
    assert step['focus'] == 'files_body'                       # never lands on Remove
    assert 'modal' not in step or step['modal'] == 'none'
    shot = driver.run_screen('files_clean', '1280x800', None)
    texts = text_of(shot)
    assert any(t.startswith('About ') and 'no version has used in 30 days' in t for t in texts)
    assert any(t.startswith('Another version you keep prepares its graphics again') for t in texts)
    clean = [e for e in shot['report']['elements'] if e['id'] == 'files_clean']
    assert clean and clean[0]['focusable']
    # Without the clock moved the set is recent: only the two unfinished entries are offered.
    recent = last(help_native('m6-clean-recent', TO_FILES + ['wait:1'], files=driver.stale_graphics_files()))
    assert recent['clean'].startswith('2:')


def test_remove_is_reachable_by_pad_and_keyboard_and_removes_inline():
    result = help_native('m6-clean-pad', TO_FILES + ['nav:down', 'wait:1'], **STALE)
    step = last(result)
    assert step['focus'] == 'files_clean' and 'A>select' in step['prompts']
    keys = help_native('m6-clean-keys', TO_FILES + ['key:down', 'wait:1', 'key:return', 'wait:2', 'key:right',
                                                    'key:return', 'wait:3', 'wait:1'], **STALE)
    assert last(keys)['clean'] == '0:0:removed', last(keys)['clean']
    result = help_native('m6-clean-remove', TO_FILES + ['nav:down', 'wait:1'] + CONFIRM, **STALE)
    step = last(result)
    assert step['clean'] == '0:0:removed' and step['modal'] == 'none' and step['nav'] == 'files'
    assert step['focus'] == 'files_body'                       # Remove went dim under the focus
    assert stale_on_disk(result['case']) == []
    profile = result['case'] / 'xdata' / 'project8native' / 'profiles' / 'Profile 1'
    assert (profile / '.thp8-profile').exists()                # nothing outside the two stores


def test_after_remove_the_row_says_what_was_freed():
    actions = TO_FILES + ['nav:down', 'wait:1'] + CONFIRM + ['report:m6-clean-after']
    result = help_native('m6-clean-after', actions, **STALE)
    elements = result['report']['elements']
    texts = [e['text'] for e in elements if e['text']]
    assert any(t.startswith('Removed.') and t.endswith('freed.') for t in texts), texts
    assert 'Nothing to remove.' in texts
    clean = [e for e in elements if e['id'] == 'files_clean']
    assert clean and not clean[0]['focusable']


def test_nothing_is_removed_while_a_game_runs():
    result = help_native('m6-clean-live', TO_FILES + ['nav:down', 'wait:1'] + CONFIRM, stub='live', **STALE)
    step = last(result)
    assert step['clean'].startswith('3:') and step['clean'].endswith(':running')
    assert len(stale_on_disk(result['case'])) == 3
    # A supervisor that cannot answer is treated the same: nothing removed.
    silent = help_native('m6-clean-silent', TO_FILES + ['nav:down', 'wait:1'] + CONFIRM, stub='exit 0', **STALE)
    assert last(silent)['clean'].endswith(':nocheck')
    assert len(stale_on_disk(silent['case'])) == 3


def test_remove_asks_first_with_cancel_focused_and_cancel_removes_nothing():
    opened = help_native('m6-clean-ask', TO_FILES + ['nav:down', 'wait:1', 'press:a', 'wait:2'], **STALE)
    step = last(opened)
    assert step['modal'] == 'remove_old_graphics' and step['focus'] == 'shell_modal_safe'
    assert step['clean'].startswith('3:') and step['clean'].endswith(':none')
    assert len(stale_on_disk(opened['case'])) == 3                     # asking removed nothing
    shot = driver.run_screen('files_clean_confirm', '1280x800', None)
    texts = text_of(shot)
    # The report keeps the first 80 characters of a text; the golden shows the size and the note.
    assert 'To remove: prepared graphics not used in 30 days (1), unfinished preparations (2' in texts, texts
    # B, Esc and Cancel each close it with nothing removed and the focus back on Remove.
    for tag, way in (('b', ['press:b']), ('esc', ['key:escape']), ('cancel', ['press:a'])):
        closed = help_native(f'm6-clean-no-{tag}', TO_FILES + ['nav:down', 'wait:1', 'press:a', 'wait:2'] + way
                             + ['wait:2'], **STALE)
        step = last(closed)
        assert step['modal'] == 'none' and step['nav'] == 'files' and step['focus'] == 'files_clean', (tag, step)
        assert step['clean'].endswith(':none') and len(stale_on_disk(closed['case'])) == 3, tag


def test_after_remove_the_focus_stays_where_the_player_was():
    # A desktop (Open folder buttons) with this version's own set damaged (one file short): Prepare graphics
    # is needed, its folder has a button, and Remove sits right under it.
    own = {k: v for k, v in driver.ready_set_files().items()
           if not k.endswith('_0000000000000000.abi') or '/translated_0000000000000000_' not in k}
    actions = TO_FILES + ['wait:1', 'nav:down', 'wait:1', 'nav:down', 'wait:1'] + CONFIRM
    result = help_native('m6-clean-refocus', actions, env={**driver.STALE_CLOCK, 'THPS_P8_GUI_TEST_CAN_OPEN': '1'},
                         files={**driver.stale_graphics_files(), **own})
    steps = result['steps']
    assert any(s['focus'] == 'files_clean' for s in steps)
    step = last(result)
    assert step['clean'] == '0:0:removed' and step['focus'] == 'files_open_graphics', step


def test_ready_graphics_offer_nothing_even_with_old_files():
    files = {**driver.stale_graphics_files(), **driver.ready_set_files()}
    result = help_native('m6-clean-ready', TO_FILES + ['wait:1', 'nav:down', 'wait:1', 'report:m6-clean-ready'],
                         env=driver.STALE_CLOCK, files=files)
    step = last(result)
    assert step['clean'] == 'ready', step['clean']
    assert step['focus'] == 'files_body'                               # Remove is not a stop
    elements = result['report']['elements']
    assert "This version's graphics are ready. Nothing to remove." in [e['text'] for e in elements]
    clean = [e for e in elements if e['id'] == 'files_clean']
    assert clean and not clean[0]['focusable']
    assert len(stale_on_disk(result['case'])) == 5                     # three old, the own set, its selector


def test_an_emulated_stage_has_no_old_graphics_row():
    step = last(run('m6-clean-emulated', TO_FILES))
    assert step['clean'] == 'hidden'


def test_troubleshooting_lists_the_problems_with_one_action_each_and_marks_the_current_one():
    step = last(help_native('m6-ts', TO_TROUBLE))
    assert step['nav'] == 'troubleshooting' and step['pushed'] == '1'
    assert step['ts'] == 'prepare!,stale,start,perf,reset', step['ts']   # not prepared: marked
    assert step['focus'] == 'ts_prepare' and 'A>open' in step['prompts']
    plain = last(run('m6-ts-plain', TO_TROUBLE))
    assert plain['ts'] == 'start,perf,reset' and plain['focus'] == 'ts_start'


def test_troubleshooting_is_navigable_by_pad_and_b_returns_to_help():
    result = help_native('m6-ts-nav', TO_TROUBLE + ['nav:down', 'nav:down', 'nav:down',
                                                    'nav:down', 'nav:down', 'wait:1'])
    assert last(result)['focus'] == 'ts_reset'               # the end of the list, no overshoot
    back = help_native('m6-ts-back', TO_TROUBLE + ['press:b', 'wait:2'])
    step = last(back)
    assert step['nav'] == 'help' and step['focus'] == 'help_trouble' and step['quit'] == 0


def test_troubleshooting_wont_start_opens_the_support_report_and_returns():
    result = help_native('m6-ts-start', TO_TROUBLE + ['nav:down', 'nav:down', 'press:a', 'wait:3'])
    step = last(result)
    assert step['nav'] == 'support_report' and step['pushed'] == '2'
    back = help_native('m6-ts-start2', TO_TROUBLE + ['nav:down', 'nav:down', 'press:a', 'wait:3',
                                                     'press:b', 'wait:2'])
    step = last(back)
    assert step['nav'] == 'troubleshooting' and step['focus'] == 'ts_start'
    assert find_saved_report(back['case']) is None            # opening it writes nothing


def test_troubleshooting_graphics_goes_to_the_prepare_review_and_back():
    result = help_native('m6-ts-prep', TO_TROUBLE + ['press:a', 'wait:3'])
    step = last(result)
    assert step['nav'] == 'shader_review' and step['pushed'] == '2'
    assert step['prep'].startswith('review')
    back = help_native('m6-ts-prep2', TO_TROUBLE + ['press:a', 'wait:3', 'nav:right', 'press:a',
                                                    'wait:3'])
    step = last(back)                                          # "Not now" on the consent screen
    assert step['nav'] == 'troubleshooting', step
    assert step['prep'].startswith('idle')


def test_prepared_graphics_show_their_size_and_a_second_prepare_is_a_fresh_review():
    spec = driver._help_native(TO_TROUBLE + ['press:a', 'wait:3', 'press:a', 'wait:4', 'press:b',
                                             'wait:2', 'nav:up', 'press:a', 'wait:3'])
    spec['actions'] += ['report:m6-size', 'shot:m6-size']
    result = driver.run_spec('m6-size', spec, '1280x800', None, driver.default_binary())
    assert result['returncode'] == 0, result['stderr'][-400:]
    texts = text_of(result)
    assert any(t.startswith('About ') and 'Safe to delete' in t for t in texts), texts
    assert not any(t.startswith('Not prepared yet') for t in texts)


def test_troubleshooting_frame_pacing_lands_on_the_row_in_settings():
    result = help_native('m6-ts-perf', TO_TROUBLE + ['nav:down', 'nav:down', 'nav:down',
                                                     'press:a', 'wait:3'])
    step = last(result)
    assert step['nav'] == 'settings' and step['pushed'] == '0' and step['section'] == 'settings'
    assert step['sel'] == 'graphics.frame_pacing'
    assert step['focus'] == 'setting_graphics_2eframe_5fpacing_action', step['focus']


def test_troubleshooting_reset_asks_first_and_changes_only_settings():
    settings = 'xdata/project8native/profiles/Profile 1/config/settings.toml'
    actions = TO_TROUBLE + ['nav:down'] * 4 + ['press:a', 'wait:2']
    result = help_native('m6-ts-reset', actions, files={settings: driver.QUICK_START_SETTINGS})
    step = last(result)
    assert step['modal'] == 'reset_settings' and step['focus'] == 'shell_modal_safe'
    stored = (result['case'] / settings).read_text()
    assert 'quick_start' in stored                           # asking changed nothing
    kept = help_native('m6-ts-reset2', actions + ['press:b', 'wait:2'],
                       files={settings: driver.QUICK_START_SETTINGS})
    assert last(kept)['modal'] == 'none' and last(kept)['focus'] == 'ts_reset'
    assert 'quick_start' in (kept['case'] / settings).read_text()
    done = help_native('m6-ts-reset3', actions + ['nav:right', 'press:a', 'wait:3'],
                       files={settings: driver.QUICK_START_SETTINGS})
    step = last(done)
    assert step['nav'] == 'troubleshooting' and step['toast'] == 'settings_reset'
    path = done['case'] / settings
    assert 'quick_start' not in (path.read_text() if path.exists() else '')
    assert (done['case'] / 'xdata' / 'project8native' / 'profiles' / 'Profile 1' / '.thp8-profile').exists()   # profile intact


# -------------------------------------------------------------------- Recovery

CORRUPT = dict(files={'config/settings.toml': driver.CORRUPT_SETTINGS})


def test_recovery_is_one_recommended_action_and_b_is_not_a_way_out():
    result = run('m6-rec', ['wait:4'], **CORRUPT)
    step = last(result)
    assert step['nav'] == 'recovery' and step['rec'].startswith('1')
    assert step['focus'] == 'rec_continue'
    assert 'tabs' not in step['prompts'] and 'A>select' in step['prompts']
    result = run('m6-rec-b', ['wait:4', 'press:b', 'wait:2', 'press:b', 'wait:2'], **CORRUPT)
    step = last(result)
    assert step['quit'] == 0 and step['rec'].startswith('1') and step['toast'] == 'choose_option'
    assert 'B>' not in step['prompts']


def test_recovery_details_are_behind_y_and_continue_resumes_startup():
    result = run('m6-rec-y', ['wait:4', 'press:y', 'wait:2'], **CORRUPT)
    assert last(result)['rec'] == '1d'
    result = run('m6-rec-go', ['wait:4', 'press:a', 'wait:6'], **CORRUPT)
    step = last(result)
    assert step['rec'].startswith('0') and step['nav'] == 'play' and step['quit'] == 0
    case = result['case']
    quarantined = case / 'config' / 'settings.toml.corrupt'
    assert quarantined.read_text() == driver.CORRUPT_SETTINGS         # nothing was lost


# ------------------------------------------------------------- Setup additions

def test_not_now_asks_before_quitting():
    spec = driver.setup_spec()
    result = run('m6-notnow', ['wait:2', 'nav:down', 'press:a', 'wait:2'], **spec)
    step = last(result)
    assert step['modal'] == 'quit_launcher' and step['focus'] == 'shell_modal_safe'
    assert step['quit'] == 0
    result = run('m6-notnow2', ['wait:2', 'nav:down', 'press:a', 'wait:2', 'press:b', 'wait:2'],
                 **spec)
    step = last(result)
    assert step['modal'] == 'none' and step['quit'] == 0 and step['focus'] == 'setup_not_now'
    result = run('m6-notnow3', ['wait:2', 'nav:down', 'press:a', 'wait:2', 'nav:right', 'press:a',
                               'wait:2'], **spec)
    # The confirm quit the launcher by itself: the driver never reached its own `quit`.
    assert result['steps'][-1]['action'] != 'quit'


def test_game_installed_toast_shows_then_goes_away():
    to_media = ['wait:2', 'press:a', 'wait:2', 'nav:down', 'press:a', 'wait:2']
    actions = to_media + ['nav:down'] * 5 + ['wait:1', 'press:a', 'waitms:2500', 'wait:6']
    spec = driver.setup_spec(conf='COPY_SLEEP=0.02\n', env={'THPS_P8_GUI_TEST_PIN_COPY': '1'})
    result = run('m6-toast', actions + ['waitms:5000', 'wait:3'], **spec)
    shown = [s for s in result['steps'] if s['toast'] == 'installed']
    assert shown, 'the installed toast never appeared'
    assert last(result)['toast'] == 'none'
