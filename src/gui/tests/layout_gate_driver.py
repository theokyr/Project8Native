"""Shared driver for the offscreen layout gate and its golden screenshots.

Runs the real thps_p8_gui (built with THPS_P8_GUI_TEST_HOOKS) under
SDL_VIDEODRIVER=offscreen against a throwaway synthetic install and returns the
layout report plus a PNG for one screen at one window size. No window ever
opens on the desktop, no game or worker runs. Scratch lives under one fixed,
user-neutral root (paths appear in the screenshots); THPS_P8_GUI_LAYOUT_SCRATCH
moves it.
"""
from __future__ import annotations

import atexit
import json
import os
import shutil
import subprocess
from pathlib import Path

GUI_DIR = Path(__file__).resolve().parents[1]
SCRATCH = Path(os.environ.get('THPS_P8_GUI_LAYOUT_SCRATCH') or '/tmp/project8native-layout-gate')

SIZES = ('1280x800', '1280x720')

# A stage's launch.args (the native build's launch contract) beside the launcher.
NATIVE_LAUNCH_ARGS = '--guest_native_present=true\n'

# A native product stage: its launch contract names the per-user translated set
# (the placeholder the launcher fills), so Play needs a prepared set.
NATIVE_PREP_ARGS = ('--guest_native_present=true\n'
                    '--native_translation_dir=@TRANSLATIONS@\n'
                    '--native_pair_recipe_file=@STAGE@/recipe/native-pair-recipe-v1.tsv\n')
RECIPE_ROWS = 12
# A device without scalar block layout and the D32S8 depth format (graphics preflight).
GRAPHICS_PROBE_MISSING = 'missing:scalar_block_layout,depth_format'
STUB_SOURCE = Path(__file__).resolve().parent / 'native_translator_stub.sh'
IDENTIFY_SOURCE = Path(__file__).resolve().parent / 'identify_stub.sh'


def native_prepare(mode: str = 'ok', sleep: str = '0', translator: bool = True) -> dict:
    """Spec fragment: a native stage with a recipe, a game-data marker and a stub
    thps_p8_translate whose behaviour is MODE/SLEEP (see native_translator_stub.sh)."""
    recipe = 'vertex_hash\tpixel_hash\tparam_gen\n' + ''.join(
        '%016x\t0000000000000001\t-1\n' % (i + 1) for i in range(RECIPE_ROWS))
    files = {
        'launch.args': NATIVE_PREP_ARGS,
        'recipe/native-pair-recipe-v1.tsv': recipe,
        'game/DATA/FXFILES/MaterialLibrary.bin.xen': 'synthetic material library\n',
    }
    spec = dict(files=files)
    if translator:
        files['translator/stub.conf'] = 'MODE=%s\nSLEEP=%s\n' % (mode, sleep)
        spec['copy_executables'] = {'translator/thps_p8_translate': STUB_SOURCE}
    return spec


# First-run setup. A stub thps_p8_identify answers by FILE NAME (see
# identify_stub.sh) and "copies" by writing a few files. `media/<LABEL>/` stands in
# for a mounted USB drive (THPS_P8_GUI_TEST_MEDIA_ROOT); disc images there are tiny
# real files, the one beside the launcher is a sparse 7 GB file (the nearby scan
# ignores anything under 6 GB).
MEDIA_DISCS = ('a-wrong.iso', 'b-notgame.iso', 'c-notdisc.iso', 'd-exact.iso',
               'e-ioerr.iso', 'slow-exact.iso')


def setup_spec(conf: str = '', nearby: bool = False, native: bool = False, **extra) -> dict:
    """Spec fragment for a not-yet-installed launcher with the stub identify tool.
    `native` makes it a native stage that needs the graphics step after the copy."""
    files = {'identify.conf': conf}
    for index, name in enumerate(MEDIA_DISCS):
        files[f'media/USBDRIVE/{name}'] = 'x' * (1000 * (index + 1))
    files['media/USBDRIVE/Games/readme.txt'] = 'not a disc\n'
    spec = dict(installed=False, files=files, stub='clear',
                copy_executables={'thps_p8_identify': IDENTIFY_SOURCE},
                env={'THPS_P8_GUI_TEST_MEDIA_ROOT': '@CASE@/media',
                     'THPS_P8_GUI_TEST_FREE_BYTES': '38200000000'})
    if nearby:
        spec['sparse'] = {'THPS8-exact.iso': 7_300_000_000}
    if native:
        extra_native = native_prepare()
        spec['files'].update(extra_native['files'])
        spec['copy_executables'].update(extra_native['copy_executables'])
    for key, value in extra.items():
        if key == 'env':
            spec['env'] = {**spec['env'], **value}
        elif key == 'files':
            spec['files'] = {**spec['files'], **value}
        else:
            spec[key] = value
    return spec


# Test-only stand-ins for thps_p8_launch, answering the two calls the launcher
# makes. `live` reports a game with a pid that is never signalled by a screen
# capture; `slow` outlives the screenshot and is stopped by the probe deadline.
_CHECK = ('{"tool": "thps_p8_launch", "command": "check", "schema_version": 1, '
          '"clear": %s, "live_instances": %d, "sweep": {"supported": true, '
          '"dry_run": true, "ran": true, "removed": %d, "bytes": %d, "skipped": 0}, '
          '"processes": {"game": [%s], "launcher": []}}')
SUPERVISOR_STUBS = {
    'clear': "echo '%s'" % (_CHECK % ('true', 0, 0, 0, '')),
    'live': "echo '%s'" % (_CHECK % ('false', 1, 0, 0, '{"pid": 999999}')),
    'debris': "echo '%s'" % (_CHECK % ('false', 0, 2, 4096, '')),
    'slow': 'exec sleep 30',
}
QUICK_START_SETTINGS = 'schema_version = 2\n[requested]\n"launcher.quick_start" = "true"\n'
CRASH_BREADCRUMB = ('{"tool": "thps_p8_launch", "schema_version": 1, '
                    '"exit_status": 139, "signalled": true}\n')


def write_supervisor_stub(case: Path, body: str, sweep: str = '',
                          other: str = '') -> Path:
    """An sh script named thps_p8_launch beside the GUI binary (its program
    root). `body` is the shell for `--check`, `sweep` for `--sweep-only` and
    `other` for anything else (the launch handoff). All default to succeeding."""
    path = case / 'thps_p8_launch'
    path.write_text('#!/bin/sh\nD=$(dirname "$0")\n'
                    'if [ "$1" = "--check" ]; then\n' + body + '\n  exit 0\nfi\n'
                    'if [ "$1" = "--sweep-only" ]; then\n' + sweep + '\n  exit 0\nfi\n'
                    + other + '\nexit 0\n')
    path.chmod(0o755)
    return path


# name -> (installed, extra gui args, scripted actions before the report/shot)
# Every screen is reached through the same OnAction path a click or a pad press
# takes; nothing here pokes launcher state directly.
SCREENS = {
    # The shell skeleton.
    'shell': dict(installed=True, actions=['wait:3']),
    # The navigation core drives the shell. Pad source, tab ring moved once.
    'shell_settings': dict(installed=True,
                           actions=['wait:2', 'press:rb', 'wait:3']),
    # Keyboard source: the prompt bar switches to Enter / Esc / PgUp PgDn.
    'shell_keyboard': dict(installed=True,
                           actions=['wait:2', 'key:pagedown', 'key:pagedown',
                                    'wait:3']),
    # The Stop-copying confirmation, safe choice focused, tabs trapped beneath.
    'shell_modal': dict(installed=True,
                           actions=['wait:2', 'test_modal_stop_copying', 'wait:3']),
    # The Play section in each phase of the home status check. A stub
    # `thps_p8_launch` answers `--check --json` (see SUPERVISOR_STUBS); it never
    # starts a game, and `slow` never answers so "Checking" stays on screen.
    # The Settings section (two-pane). Focus lands on the first row, the
    # picker opens on it, and the native stage / crowded lists are gated too.
    'settings_v1': dict(installed=True, actions=['wait:2', 'press:rb', 'wait:3']),
    'settings_picker': dict(installed=True, actions=['wait:2', 'press:rb', 'wait:2', 'press:a', 'wait:3']),
    'settings_native': dict(installed=True, files={'launch.args': NATIVE_LAUNCH_ARGS},
                            actions=['wait:2', 'press:rb', 'wait:3']),
    **{f'settings_rows{n}': dict(installed=True, env={'THPS_P8_GUI_TEST_SYNTHETIC_ROWS': str(n)},
                                 actions=['wait:2', 'press:rb', 'wait:3'])
       for n in (6, 10, 30)},
    'play_ready': dict(installed=True, stub='clear', actions=['wait:6']),
    'play_ready_notice': dict(installed=True, stub='clear',
                              files={'logs/last_launch.json': CRASH_BREADCRUMB},
                              actions=['wait:6']),
    'play_checking': dict(installed=True, stub='slow', actions=['wait:4']),
    'play_blocked': dict(installed=True, stub='live', actions=['wait:6']),
    'play_debris': dict(installed=True, stub='debris', actions=['wait:6']),
    # Starting is held (test-only env) so the capture is repeatable.
    'play_starting': dict(installed=True, stub='clear',
                          env={'THPS_P8_GUI_STARTING_HOLD_MS': '600000'},
                          actions=['wait:6', 'play', 'wait:4']),
    # The quick-start splash (launcher.quick_start on): held by a test-only env so the
    # capture is repeatable; B inside it opens the launcher (test_ui_play_flow.py).
    'play_quickstart': dict(installed=True, stub='clear',
                            files={'config/settings.toml': QUICK_START_SETTINGS},
                            env={'THPS_P8_GUI_QUICKSTART_MS': '600000'},
                            actions=['wait:6']),
    # First-launch graphics preparation on a native stage. The stub translator
    # (native_translator_stub.sh) speaks the real tool's protocol; `hold` waits
    # after 5 of 12 pairs so the progress screen is capturable and repeatable.
    'prepare_notice': dict(installed=True, stub='clear',
                           **native_prepare(), actions=['wait:6']),
    'prepare_consent': dict(installed=True, stub='clear',
                            **native_prepare(), actions=['wait:6', 'play', 'wait:4']),
    'prepare_running': dict(installed=True, stub='clear',
                            **native_prepare('hold'),
                            actions=['wait:6', 'play', 'wait:3', 'press:a', 'waitms:1500', 'wait:3']),
    'prepare_stop': dict(installed=True, stub='clear',
                         **native_prepare('hold'),
                         actions=['wait:6', 'play', 'wait:3', 'press:a', 'waitms:1500',
                                  'press:b', 'wait:3']),
    'prepare_failed': dict(installed=True, stub='clear',
                           **native_prepare('exit4'),
                           actions=['wait:6', 'play', 'wait:3', 'press:a', 'waitms:2500', 'wait:3']),
    'prepare_blocked': dict(installed=True, stub='clear',
                            **native_prepare(translator=False),
                            actions=['wait:6', 'play', 'wait:4']),
    # Prepare graphics' own space check refuses (a fixed free-space figure): the
    # message says "not enough disk space" and names the folder.
    'prepare_no_space': dict(installed=True, stub='clear',
                             **native_prepare(),
                             env={'THPS_P8_GUI_TEST_PREPARE_FREE_BYTES': '20000000'},
                             actions=['wait:6', 'play', 'wait:3', 'press:a', 'waitms:1500', 'wait:3']),
    # Graphics preflight: the Vulkan device lacks what the renderer needs (a fake
    # probe result). The Play notice, and Play leading to the screen that names it.
    'play_graphics_blocked': dict(installed=True, stub='clear',
                                  **native_prepare(),
                                  env={'THPS_P8_GUI_TEST_GRAPHICS_PROBE': GRAPHICS_PROBE_MISSING},
                                  actions=['wait:6']),
    'prepare_graphics_blocked': dict(installed=True, stub='clear',
                                     **native_prepare(),
                                     env={'THPS_P8_GUI_TEST_GRAPHICS_PROBE': GRAPHICS_PROBE_MISSING},
                                     actions=['wait:6', 'play', 'wait:4']),
}

# First-run setup. Every screen is reached by pad presses through the real
# browser, with the stub identify tool answering by file name. The copy's rate and
# ETA are pinned (THPS_P8_GUI_TEST_PIN_COPY) because wall-clock values are not
# repeatable; the free-space figure is fixed by THPS_P8_GUI_TEST_FREE_BYTES.
_TO_MEDIA = ['wait:2', 'press:a', 'wait:2', 'nav:down', 'press:a', 'wait:2']
_PIN = {'THPS_P8_GUI_TEST_PIN_COPY': '1'}


def _to_media_file(row: int) -> list:
    return _TO_MEDIA + ['nav:down'] * row + ['wait:1']


def _setup_screen(actions, **kwargs) -> dict:
    spec = setup_spec(**kwargs)
    spec['actions'] = actions
    return spec


SCREENS.update({
    'setup_welcome': _setup_screen(['wait:3']),
    'setup_nearby': _setup_screen(['wait:30'], nearby=True),
    'setup_browser_roots': _setup_screen(['wait:2', 'press:a', 'wait:3']),
    'setup_browser': _setup_screen(_TO_MEDIA + ['wait:3']),
    'setup_checking': _setup_screen(_to_media_file(7) + ['press:a', 'wait:6'],
                                    conf='SLEEP=20\n', env=_PIN),
    'setup_copy': _setup_screen(_to_media_file(5) + ['press:a', 'waitms:900', 'wait:4'],
                                conf='COPY_MODE=hold\n', env=_PIN),
    'setup_copy_stop': _setup_screen(_to_media_file(5) + ['press:a', 'waitms:900', 'wait:3',
                                                          'press:a', 'wait:4'],
                                     conf='COPY_MODE=hold\n', env=_PIN),
    'setup_fail_wrong_build': _setup_screen(_to_media_file(2) + ['press:a', 'waitms:700', 'wait:4']),
    'setup_fail_no_space': _setup_screen(
        _to_media_file(5) + ['press:a', 'waitms:700', 'wait:4'],
        conf='BYTES=4700000000\n', env={'THPS_P8_GUI_TEST_FREE_BYTES': '3000000000'}),
    'setup_fail_io': _setup_screen(_to_media_file(6) + ['press:a', 'waitms:700', 'wait:4']),
    'setup_fail_stopped': _setup_screen(
        _to_media_file(5) + ['press:a', 'waitms:900', 'wait:3', 'press:b', 'wait:2',
                             'nav:right', 'wait:1', 'press:a', 'waitms:900', 'wait:4'],
        conf='COPY_MODE=hold\n', env=_PIN),
    # The graphics step chained after the copy (native stage): the consent screen
    # carries the setup caption.
    'setup_graphics': _setup_screen(
        _to_media_file(5) + ['press:a', 'waitms:2500', 'wait:6'],
        conf='COPY_SLEEP=0.02\n', native=True, env=_PIN),
})

# Profiles, Help, Support report, About, Controls, Settings recovery, toast,
# quit confirm. Profiles runs against REAL explicit profile authority (a profiles
# root under the case dir with two descriptor-marked profiles); everything else
# keeps the shared tab strip through THPS_P8_GUI_TEST_PROFILES_TAB.
PROFILE_MARKER = 'thp8_profile = 1\n'


def real_profiles(**extra) -> dict:
    """Spec fragment: explicit --game-root/--profiles-root/--profile authority with
    Profile 1 (active) and Profile 2. Install metadata stays at the program root."""
    spec = dict(
        args=['--game-root=@CASE@/game', '--profiles-root=@CASE@/profiles',
              '--profile=Profile 1'],
        files={'profiles/Profile 1/.thp8-profile': PROFILE_MARKER,
               'profiles/Profile 2/.thp8-profile': PROFILE_MARKER},
        no_profiles_tab=True)
    spec.update(extra)
    return spec


CORRUPT_SETTINGS = 'schema_version = 1\n[display]\nmonitor = nope\nvsync = perhaps\n'
_TO_HELP = ['wait:2', 'press:rb', 'press:rb', 'press:rb', 'wait:2']
_TOAST = {'THPS_P8_GUI_TEST_TOAST_MS': '600000'}

SCREENS.update({
    'profiles_v1': dict(installed=True, stub='clear', **real_profiles(
        actions=['wait:2', 'press:rb', 'press:rb', 'wait:3'])),
    'profiles_switch_modal': dict(installed=True, stub='clear', **real_profiles(
        actions=['wait:2', 'press:rb', 'press:rb', 'wait:2', 'press:a', 'wait:3'])),
    'profiles_new_modal': dict(installed=True, stub='clear', **real_profiles(
        actions=['wait:2', 'press:rb', 'press:rb', 'wait:2', 'nav:down', 'press:a', 'wait:3'])),
    # No authority: the tab is hidden (the real rule), not a dead-end screen.
    'shell_no_profiles': dict(installed=True, stub='clear', no_profiles_tab=True,
                              actions=['wait:6']),
    'help_v1': dict(installed=True, stub='clear', actions=_TO_HELP + ['wait:2']),
    'help_about': dict(installed=True, stub='clear',
                       actions=_TO_HELP + ['nav:down', 'press:a', 'wait:3']),
    'help_controls': dict(installed=True, stub='clear',
                          actions=_TO_HELP + ['nav:down'] * 4 + ['press:a', 'wait:3']),
    # Y from Play: the same screen, with Play's own line first.
    'help_y_play': dict(installed=True, stub='clear',
                        actions=['wait:6', 'press:y', 'wait:3']),
    'support_v1': dict(installed=True, stub='clear',
                       actions=_TO_HELP + ['press:a', 'wait:3']),
    'support_saved': dict(installed=True, stub='clear',
                          env={'THPS_P8_GUI_TEST_CAN_OPEN': '1'},
                          actions=_TO_HELP + ['press:a', 'wait:2', 'press:a', 'wait:3']),
    'recovery_v1': dict(installed=True, stub='clear',
                        files={'config/settings.toml': CORRUPT_SETTINGS},
                        actions=['wait:4']),
    'recovery_details': dict(installed=True, stub='clear',
                             files={'config/settings.toml': CORRUPT_SETTINGS},
                             actions=['wait:3', 'nav:down', 'press:a', 'wait:3']),
    'setup_quit_confirm': _setup_screen(['wait:2', 'nav:down', 'press:a', 'wait:3']),
    'setup_installed_toast': _setup_screen(
        _to_media_file(5) + ['press:a', 'waitms:2500', 'wait:6'],
        conf='COPY_SLEEP=0.02\n', env={**_PIN, **_TOAST}),
})

# "Where are my files?" and Troubleshooting (the two remaining Help screens): a native
# stage on REAL explicit profile authority, so every row (saves, cache, graphics set)
# exists. files_open forces the "can open a folder" environment (offscreen has no
# display, so files_v1 is the gamescope / headless rendering: paths only).
def _help_native(actions, **extra) -> dict:
    native = native_prepare()
    spec = dict(installed=True, stub='clear', **real_profiles(actions=actions))
    # The profiles live under XDG_DATA_HOME/project8native, like the product default,
    # so the data folder is not inside the install folder.
    root = 'xdata/project8native/profiles'
    spec['args'] = ['--game-root=@CASE@/game', f'--profiles-root=@CASE@/{root}',
                    '--profile=Profile 1']
    spec['files'] = {f'{root}/Profile 1/.thp8-profile': PROFILE_MARKER,
                     f'{root}/Profile 2/.thp8-profile': PROFILE_MARKER, **native['files']}
    spec['copy_executables'] = native['copy_executables']
    for key, value in extra.items():
        spec[key] = {**spec.get(key, {}), **value} if key in ('files', 'env') else value
    return spec


TO_FILES = _TO_HELP + ['nav:down'] * 2 + ['press:a', 'wait:3']
TO_TROUBLE = _TO_HELP + ['nav:down'] * 3 + ['press:a', 'wait:3']

# Old graphics files another version left in the shared data root of _help_native:
# a valid set (receipt as native_translation_set.cpp RenderReceipt writes it), a cook
# without its receipt and a cancelled preparation's work directory. The set is stale
# only once nobody used it for 30 days: STALE_CLOCK moves the launcher's clock (test
# hook) instead of the files' times.
STALE_CLOCK = {'THPS_P8_GUI_TEST_CLOCK_SHIFT': str(40 * 24 * 3600)}


def foreign_set(tag: str = '7', pairs: int = 2) -> tuple[str, dict]:
    import hashlib
    inputs = dict(recipe_sha256='a' * 64, translator_sha256=tag * 64, game_data_sha256='c' * 64,
                  sdk_identity='old-sdk', step_version='1')
    text = 'thp8-native-translation-set\n' + ''.join(f'{k}={v}\n' for k, v in inputs.items())
    key = hashlib.sha256(text.encode()).hexdigest()[:32]
    receipt = ('{\n "schema": "thp8.native-translation-receipt/v1",\n "set_key": "%s",\n' % key
               + ''.join(f' "{k}": "{v}",\n' for k, v in inputs.items())
               + ' "manifest_sha256": "%s",\n "pairs": %d,\n "unavailable": 0,\n "bytes": %d,\n'
                 ' "files": %d\n}\n' % ('d' * 64, pairs, pairs * 4 * 250_000, pairs * 4))
    root = 'xdata/project8native/native-translations/' + key
    files = {f'{root}/receipt.json': receipt}
    for i in range(pairs):
        for ext in ('vert.spv', 'frag.spv', 'json', 'abi'):
            files[f'{root}/translated_{i:016x}_0000000000000001.{ext}'] = 'x' * 250_000
    return key, files


def stale_graphics_files() -> dict:
    _, files = foreign_set()
    files['xdata/project8native/native-pipelines/' + 'e' * 32 + '/native-pipelines-v1.bin'] = 'p' * 500_000
    files['xdata/project8native/native-translations/' + 'f' * 32 + '.partial/translated_x'] = 'x' * 300_000
    return files


def ready_set_files(pairs: int = 4) -> dict:
    """This install's own prepared set, valid and selected: no Prepare graphics ahead."""
    import hashlib
    import json
    sha = lambda data: hashlib.sha256(data if isinstance(data, bytes) else data.encode()).hexdigest()
    recipe = native_prepare()['files']['recipe/native-pair-recipe-v1.tsv']
    material = 'synthetic material library\n'
    inputs = dict(recipe_sha256=sha(recipe), translator_sha256=sha(STUB_SOURCE.read_bytes()),
                  game_data_sha256=sha(material), sdk_identity='', step_version='1')
    key = sha('thp8-native-translation-set\n' + ''.join(f'{k}={v}\n' for k, v in inputs.items()))[:32]
    store = 'xdata/project8native/native-translations'
    files, manifest = {}, []
    for i in range(pairs):
        for ext in ('vert.spv', 'frag.spv', 'json', 'abi'):
            name, body = f'translated_{i:016x}_0000000000000000.{ext}', f'x{i}{ext}'
            files[f'{store}/{key}/{name}'] = body
            manifest.append((name, sha(body)))
    manifest_text = ''.join(f'{n}\t{h}\n' for n, h in sorted(manifest))
    files[f'{store}/{key}/manifest.tsv'] = manifest_text
    receipt = dict(schema='thp8.native-translation-receipt/v1', set_key=key, **inputs,
                   manifest_sha256=sha(manifest_text), pairs=pairs, unavailable=0,
                   bytes=pairs * 4, files=pairs * 4)
    files[f'{store}/{key}/receipt.json'] = json.dumps(receipt, indent=1) + '\n'
    files[f'{store}/active.json'] = json.dumps(
        {'schema': 'thp8.native-translation-active/v1', 'set_key': key}, indent=1) + '\n'
    return files


SCREENS.update({
    'files_v1': _help_native(TO_FILES),
    'files_open': _help_native(TO_FILES, env={'THPS_P8_GUI_TEST_CAN_OPEN': '1'}),
    'trouble_v1': _help_native(TO_TROUBLE),
    # Old graphics files to remove: Game Mode (no folders to open), down from the text box
    # lands on Remove, enabled, with the row scrolled into view.
    'files_clean': _help_native(TO_FILES + ['wait:1', 'nav:down', 'wait:2'], env=STALE_CLOCK,
                                files=stale_graphics_files()),
    # Remove asks first: what goes, its size, the note; Cancel focused.
    'files_clean_confirm': _help_native(TO_FILES + ['wait:1', 'nav:down', 'wait:2', 'press:a', 'wait:2'],
                                        env=STALE_CLOCK, files=stale_graphics_files()),
    # An emulated stage has no graphics step: the list is shorter.
    'trouble_emulated': dict(installed=True, stub='clear', actions=TO_TROUBLE),
})

# Presentation variants: the launcher's own text size / contrast / motion
# rows, forced through THPS_P8_GUI_TEST_PRESENTATION so every v1 screen can be
# rendered under them, including ones that cannot reach Settings (recovery).
# The real rows are exercised end to end by test_ui_presentation_flow.py.
PRESENTATIONS = {
    's150': 'scale=150',
    's130hc': 'scale=130,hc=1,calm=1',
}



_CASES: list = []


def _cleanup_cases() -> None:
    """Every case dir this process made is removed at exit: a case holds a copy of
    the GUI binary (~100 MB), and hundreds of them once filled the host disk."""
    for case in _CASES:
        shutil.rmtree(case, ignore_errors=True)


atexit.register(_cleanup_cases)


def _place_binary(binary: Path, target: Path) -> None:
    """A hard link when the filesystem allows (no extra bytes; the exe path, and so
    the program root, is still the case dir), a copy otherwise."""
    try:
        os.link(binary, target)
    except OSError:
        shutil.copy2(binary, target)


def default_binary() -> Path:
    return Path(os.environ.get('THPS_P8_GUI_BIN', GUI_DIR / 'out' / 'thps_p8_gui'))


def run_screen(screen: str, size: str, locale: str | None = None,
               binary: Path | None = None, presentation: str | None = None) -> dict:
    tag = (f"{screen}-{size}" + (f"-{locale}" if locale else '')
           + (f"-{presentation}" if presentation else ''))
    spec = SCREENS[screen]
    if presentation:
        spec = {**spec, 'env': {**spec.get('env', {}),
                                'THPS_P8_GUI_TEST_PRESENTATION': PRESENTATIONS[presentation]}}
    return run_spec(tag, spec, size, locale, binary)


def run_script(name: str, actions: list[str], size: str = '1280x800',
               installed: bool = True, args: list[str] | None = None,
               binary: Path | None = None, **extra) -> dict:
    """Drive an arbitrary scripted traversal (no shot/report) and return the
    process result; stdout carries one `thps_p8_gui_test:` trace line per step."""
    spec = dict(installed=installed, args=args if args is not None else [],
                actions=actions, **extra)
    return run_spec(name, spec, size, None, binary, capture=False)


def run_spec(tag: str, spec: dict, size: str, locale: str | None,
             binary: Path | None, capture: bool = True) -> dict:
    binary = binary or default_binary()
    case = SCRATCH / tag
    if case.exists():
        shutil.rmtree(case)
    (SCRATCH / 'shots' / f'{tag}.png').unlink(missing_ok=True)
    for directory in ('config', 'game', 'home', 'xcfg', 'xdata', 'xcache', 'out'):
        (case / directory).mkdir(parents=True)
    _place_binary(binary, case / 'thps_p8_gui')
    _CASES.append(case)
    # A case is only needed by the test that ran it; keep the last few alive.
    while len(_CASES) > 6:
        shutil.rmtree(_CASES.pop(0), ignore_errors=True)
    (case / 'assets').symlink_to(GUI_DIR / 'assets')
    if spec['installed']:
        (case / 'game' / 'default.xex').write_bytes(b'synthetic install marker\n')
        (case / 'config' / 'install.toml').write_text(
            '[install]\ngame_data = "game"\nsource_image = "layout-gate"\n')
    for relative in spec.get('dirs', []):
        (case / relative).mkdir(parents=True, exist_ok=True)
    for relative, text in spec.get('files', {}).items():
        (case / relative).parent.mkdir(parents=True, exist_ok=True)
        (case / relative).write_text(text)
    for relative, length in spec.get('sparse', {}).items():
        with open(case / relative, 'wb') as handle:
            handle.truncate(length)
    for relative, source in spec.get('copy_executables', {}).items():
        (case / relative).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, case / relative)
        (case / relative).chmod(0o755)
    if spec.get('stub'):
        body = spec['stub']
        write_supervisor_stub(case, SUPERVISOR_STUBS.get(body, body),
                              spec.get('stub_sweep', ''), spec.get('stub_other', ''))
    actions = list(spec['actions'])
    if capture:
        actions += [f'report:{tag}', f'shot:{tag}']
    env = {
        'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'LC_ALL': 'C.UTF-8',
        'HOME': str(case / 'home'), 'XDG_CONFIG_HOME': str(case / 'xcfg'),
        'XDG_DATA_HOME': str(case / 'xdata'), 'XDG_CACHE_HOME': str(case / 'xcache'),
        'SDL_VIDEODRIVER': 'offscreen', 'SDL_RENDER_DRIVER': 'software',
        'THPS_P8_GUI_STRICT': '1', 'THPS_P8_GUI_TEST_SIZE': size,
        'THPS_P8_GUI_TEST_ACTIONS': ','.join(actions),
        'THPS_P8_GUI_TEST_SHOTS': str(case / 'out'),
    }
    if not spec.get('no_profiles_tab'):
        # The Profiles tab exists only with explicit profile authority.
        # Every v1 case keeps one tab strip unless it asks to see the real rule.
        env['THPS_P8_GUI_TEST_PROFILES_TAB'] = '1'
    env.update({key: value.replace('@CASE@', str(case))
                for key, value in spec.get('env', {}).items()})
    if os.environ.get('LD_LIBRARY_PATH'):
        env['LD_LIBRARY_PATH'] = os.environ['LD_LIBRARY_PATH']
    argv = [str(case / 'thps_p8_gui')] + [a.replace('@CASE@', str(case)) for a in spec.get('args', [])]
    # With no root flags the product default is the XDG root. The gate cases were written
    # against the portable layout (config/ beside the executable), so they ask for it explicitly
    # unless they carry their own profile authority or set `xdg` to see the real default.
    if not spec.get('xdg') and not any(a.startswith('--profiles-root=') for a in argv):
        argv.insert(1, '--portable')
    if locale:
        argv.append(f'--ui-locale={locale}')
    proc = subprocess.run(argv, cwd=case, env=env, capture_output=True,
                          text=True, timeout=60)
    report_path = case / 'out' / f'{tag}.json'
    shot_path = case / 'out' / f'{tag}.png'
    result = dict(tag=tag, case=case, returncode=proc.returncode, stdout=proc.stdout,
                  stderr=proc.stderr, shot=shot_path, report=None)
    if report_path.exists():
        result['report'] = json.loads(report_path.read_text())
    # The screenshot and report outlive the case dir (cached results and golden
    # comparisons read them later); they are small. A failing case's are the ones a
    # human wants, so they sit in the same place.
    keep = SCRATCH / 'shots'
    keep.mkdir(parents=True, exist_ok=True)
    for path in (report_path, shot_path):
        if path.exists():
            shutil.copy2(path, keep / path.name)
    if shot_path.exists():
        result['shot'] = keep / shot_path.name
    return result
