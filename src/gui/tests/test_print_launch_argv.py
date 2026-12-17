"""`thps_p8_gui --print-launch-argv` and the Deck wrapper's `game` mode.

Two routes start the game on a Steam Deck: the launcher's Play button (the GUI builds the supervisor argv and
execs it) and `thps-p8-run game` (the Game Mode shortcut that used to carry its own copy of the display and
performance flags). `game` mode asks the launcher binary for the argv, so the flags can never drift.
This file is the proof that the two routes produce the SAME argv, byte for byte:

  route A  the real wrapper in `launcher` mode, the real GUI (THPS_P8_GUI_TEST_HOOKS, SDL offscreen) scripted to
           press Play; the exec target is an sh stub `thps_p8_launch` that records its argv (NUL-separated)
  route B  the real wrapper in `game` mode (a stub supervisor again records the argv it is started with)
  route C  `thps_p8_gui --print-launch-argv` run directly, headless: no SDL video, no window

for the default settings and for every non-default setting (window size, display mode, output fit, performance
preset off, frame pacing classic/smooth), on an emulated stage (no launch.args: the 27 performance flags ride
the argv) and on a native stage (launch.args present: the emulated performance flags are dropped, frame pacing
is the native present mode). Nothing here starts a game, a real supervisor or a translator; the GUI runs only
offscreen under ~/.cache/project8-native/tmp (never /tmp), and the wrapper is run with THPS_P8_GAMESCOPE=0.

Needs a GUI built with THPS_P8_GUI_TEST_HOOKS (`make gui`); skipped when absent unless THPS_P8_GUI_REQUIRE=1.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1] / 'tools' / 'tests'))
import layout_gate_driver as driver  # noqa: E402
import test_ui_prepare_flow as prepare_flow  # noqa: E402
from test_perf_flags import launcher_flags  # noqa: E402

GAME = HERE.parents[2]
WRAPPER = GAME / 'recomp' / 'dist' / 'steamdeck' / 'thps-p8-run'
REQUIRED = os.environ.get('THPS_P8_GUI_REQUIRE') == '1'
SCRATCH = Path.home() / '.cache' / 'project8-native' / 'tmp' / 'print-launch-argv'

CLEAR = driver.SUPERVISOR_STUBS['clear']
STUB = ('#!/bin/sh\nD=$(dirname "$0")\n'
        'if [ "$1" = "--check" ]; then\n  ' + CLEAR + '\n  exit 0\nfi\n'
        'printf \'%s\\0\' "$0" "$@" > "$D/argv.out"\nexit 0\n')

# Each variant is the body of settings.toml's [requested] table ({} = no settings file at all); every
# value is a quoted canonical scalar (display.mode "true" is fullscreen).
VARIANTS = {
    'default': {},
    'size_mode': {'display.window_size': '"720p"', 'display.mode': '"true"'},
    'windowed': {'display.window_size': '"1080p"', 'display.mode': '"false"'},
    'fit_stretch': {'display.output_fit': '"stretch"'},
    'perf_off': {'graphics.performance_preset': '"false"'},
    'pacing_classic': {'graphics.frame_pacing': '"classic"'},
    'pacing_smooth': {'graphics.frame_pacing': '"smooth"'},
    'gap_hold_off': {'graphics.movie_gap_hold': '"false"'},
    'gap_hold_on': {'graphics.movie_gap_hold': '"true"'},
    'combined': {'display.window_size': '"720p"', 'display.mode': '"true"',
                 'graphics.performance_preset': '"false"', 'graphics.frame_pacing': '"classic"'},
}
STAGES = ('native', 'emulated')


def binary() -> Path:
    path = driver.default_binary()
    if not path.exists():
        if REQUIRED:
            pytest.fail(f'GUI binary missing: {path} (run make gui)')
        pytest.skip(f'GUI binary missing: {path}')
    return path


class Sandbox:
    """A throwaway Deck layout: <root>/current -> install dir, a disc tree, a user-data root."""

    def __init__(self, name: str, stage: str, requested: dict):
        self.root = SCRATCH / name
        if self.root.exists():
            shutil.rmtree(self.root)
        self.install = self.root / 'inst'
        self.data = self.root / 'userdata'
        self.game = self.root / 'game'
        for directory in (self.install, self.data, self.game, self.root / 'home'):
            directory.mkdir(parents=True)
        (self.game / 'default.xex').write_bytes(b'synthetic install marker\n')
        (self.root / 'current').symlink_to(self.install)
        # The install marker the wrapper's config/ link resolves to (HasInstalledGame needs it).
        (self.data / 'config').mkdir()
        (self.data / 'config' / 'install.toml').write_text('[install]\ngame_data = "game"\nsource_image = "test"\n')
        try:
            os.link(binary(), self.install / 'thps_p8_gui')
        except OSError:
            shutil.copy2(binary(), self.install / 'thps_p8_gui')
        (self.install / 'assets').symlink_to(driver.GUI_DIR / 'assets')
        stub = self.install / 'thps_p8_launch'
        stub.write_text(STUB)
        stub.chmod(0o755)
        if stage == 'native':
            (self.install / 'launch.args').write_text(driver.NATIVE_LAUNCH_ARGS)
        # Let the first run create the explicit default profile (the copy-only adoption that
        # writes its marker), exactly as a player's first launch does, then add the settings.
        self.print_route()
        if requested:
            config = self.data / 'profiles' / 'default' / 'config'
            config.mkdir(parents=True, exist_ok=True)
            body = ''.join(f'"{key}" = {value}\n' for key, value in requested.items())
            (config / 'settings.toml').write_text('schema_version = 2\n[requested]\n' + body)

    def env(self, **extra) -> dict:
        env = {
            'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'LC_ALL': 'C.UTF-8',
            'HOME': str(self.root / 'home'), 'XDG_DATA_HOME': str(self.root / 'home' / 'xdata'),
            'THPS_P8_ROOT': str(self.root), 'THPS_P8_USER_DATA': str(self.data),
            'THPS_P8_GAME_DATA': str(self.game), 'THPS_P8_GAMESCOPE': '0', 'THPS_P8_TCMALLOC': '0',
            'THPS_P8_RENDERDOC': '1', 'TMPDIR': str(self.root),
        }
        if os.environ.get('LD_LIBRARY_PATH'):
            env['LD_LIBRARY_PATH'] = os.environ['LD_LIBRARY_PATH']
        env.update(extra)
        return env

    def recorded(self) -> list[str]:
        path = self.install / 'argv.out'
        data = path.read_bytes() if path.exists() else b''
        path.unlink(missing_ok=True)
        assert data.endswith(b'\0'), 'the stub supervisor was not started with an argv'
        return [part.decode() for part in data[:-1].split(b'\0')]

    def gui_route(self) -> list[str]:
        """Route A: the launcher's Play button, scripted offscreen."""
        result = subprocess.run(
            ['bash', str(WRAPPER), 'launcher'], cwd=self.root, capture_output=True, text=True, timeout=90,
            env=self.env(SDL_VIDEODRIVER='offscreen', SDL_RENDER_DRIVER='software',
                         THPS_P8_GUI_TEST_SIZE='1280x800',
                         THPS_P8_GUI_TEST_ACTIONS='wait:6,play,waitms:2500,wait:2'))
        assert result.returncode == 0, result.stdout[-600:] + result.stderr[-800:]
        assert 'handing off to' in result.stdout, result.stdout[-600:] + result.stderr[-600:]
        return self.recorded()

    def game_route(self, *extra: str) -> list[str]:
        """Route B: `thps-p8-run game`."""
        result = subprocess.run(['bash', str(WRAPPER), 'game', *extra], cwd=self.root, capture_output=True,
                                text=True, timeout=60, env=self.env())
        assert result.returncode == 0, result.stdout[-600:] + result.stderr[-800:]
        return self.recorded()

    def print_result(self, *extra: str, env: dict | None = None) -> subprocess.CompletedProcess:
        """Route C as a process: the headless printer, run exactly as the wrapper runs it, with no display
        variables (`env` adds to the sandbox environment)."""
        return subprocess.run(
            [str(self.install / 'thps_p8_gui'), f'--game-root={self.game}', f'--profiles-root={self.data / "profiles"}',
             '--profile=default', f'--adopt-launcher-root={self.data}',
             f'--adopt-user-data-root={self.root / "legacy"}', '--print-launch-argv', '--',
             f'--cache_root={self.data / "cache"}', *extra],
            cwd=self.install, capture_output=True, timeout=60, env=self.env(**(env or {})))

    def print_route(self, *extra: str, env: dict | None = None) -> list[str]:
        """Route C: the headless printer, run exactly as the wrapper runs it, with no display variables."""
        result = self.print_result(*extra, env=env)
        assert result.returncode == 0, result.stderr.decode()[-800:]
        assert result.stdout.endswith(b'\0')
        return [part.decode() for part in result.stdout[:-1].split(b'\0')]


@pytest.fixture(scope='module')
def keep():
    yield
    shutil.rmtree(SCRATCH, ignore_errors=True)


def flag_names(argv: list[str]) -> set[str]:
    return {a.split('=', 1)[0] for a in argv if a.startswith('--')}


PERF_NAMES = {f'--{name}' for name, _ in launcher_flags()}


@pytest.mark.parametrize('stage', STAGES)
@pytest.mark.parametrize('variant', list(VARIANTS))
def test_the_two_routes_start_the_game_with_the_same_argv(stage, variant, keep):
    box = Sandbox(f'{stage}-{variant}', stage, VARIANTS[variant])
    via_gui = box.gui_route()
    via_game = box.game_route()
    assert via_gui == via_game, (via_gui, via_game)
    # Byte equality, not just list equality: what the supervisor is exec'd with.
    assert '\0'.join(via_gui).encode() == '\0'.join(via_game).encode()
    assert box.print_route()[0] == via_gui[0] and box.print_route() == via_gui
    assert via_gui[0] == str(box.install / 'thps_p8_launch') or via_gui[0].endswith('/thps_p8_launch')


@pytest.mark.parametrize('variant', ['default', 'perf_off'])
def test_the_performance_preset_decides_the_bundle_on_every_stage(variant, keep):
    """The launcher hands the supervisor the same argv for both stage kinds (the bundle rides along while the
    preset is on); what a native stage drops is decided one hop later, by the supervisor (next test)."""
    for stage in STAGES:
        argv = Sandbox(f'bundle-{stage}-{variant}', stage, VARIANTS[variant]).print_route()
        if variant == 'default':
            assert PERF_NAMES <= flag_names(argv), 'the preset is on by default'
            assert len(PERF_NAMES) >= 27, 'the bundle is Settings::PerformanceFlags(), read from the source'
        else:
            assert not (flag_names(argv) & PERF_NAMES), 'the preset off removes the whole bundle'


def supervisor_binary() -> Path:
    explicit = os.environ.get('THPS_P8_SUPERVISOR')
    candidate = Path(explicit) if explicit else SCRATCH.parent / 'supervisor-build' / 'thps_p8_launch'
    if not candidate.is_file():
        pytest.skip('no standalone supervisor (make deck-verify builds one; or set THPS_P8_SUPERVISOR)')
    return candidate


@pytest.mark.parametrize('stage', STAGES)
def test_a_native_stage_drops_the_emulated_performance_flags_at_the_supervisor(stage, keep):
    """The real supervisor started with the printed argv, in front of a stub game: the emulated stage's game
    receives the bundle, the native stage's game does not (its launch.args is the contract)."""
    box = Sandbox(f'drop-{stage}', stage, {})
    argv = box.print_route()
    assert PERF_NAMES <= flag_names(argv)
    game = box.install / 'thp8_game_stub'
    game.write_text('#!/bin/sh\nfor a in "$@"; do printf "%s\\n" "$a"; done > "$(dirname "$0")/game-argv.out"\n')
    game.chmod(0o755)
    result = subprocess.run(
        [str(supervisor_binary()), f'--launcher-game={game}', '--no-sweep', '--force', *argv[1:]],
        cwd=box.install, capture_output=True, text=True, timeout=60, env=box.env())
    assert result.returncode == 0, result.stderr[-800:]
    received = (box.install / 'game-argv.out').read_text().splitlines()
    if stage == 'native':
        assert not (flag_names(received) & PERF_NAMES), received
        assert '--native_present_mode=1' in received
    else:
        assert PERF_NAMES <= flag_names(received)


def test_frame_pacing_is_the_native_present_mode_and_mailbox_is_the_default(keep):
    flags = {}
    for variant in ('default', 'pacing_smooth', 'pacing_classic'):
        argv = Sandbox(f'pacing-{variant}', 'native', VARIANTS[variant]).print_route()
        flags[variant] = [a for a in argv if a.startswith('--native_present_mode=')]
    assert flags['pacing_smooth'] == ['--native_present_mode=1'] and flags['pacing_classic'] == ['--native_present_mode=0']
    assert flags['default'] == flags['pacing_smooth'], 'MAILBOX is the default'


def test_movie_gap_hold_is_on_by_default_and_off_is_the_original_game(keep):
    flags = {}
    for variant in ('default', 'gap_hold_on', 'gap_hold_off'):
        argv = Sandbox(f'gap-{variant}', 'native', VARIANTS[variant]).print_route()
        flags[variant] = [a for a in argv if a.startswith('--native_movie_gap_hold=')]
    assert flags['gap_hold_on'] == ['--native_movie_gap_hold=true']
    assert flags['gap_hold_off'] == ['--native_movie_gap_hold=false']
    assert flags['default'] == flags['gap_hold_on'], 'the hold is the default'
    emulated = Sandbox('gap-emulated', 'emulated', VARIANTS['gap_hold_off']).print_route()
    assert not any(a.startswith('--native_movie_gap_hold') for a in emulated)


def test_every_non_default_setting_changes_the_argv(keep):
    baseline = Sandbox('delta-default', 'native', {}).print_route()
    for variant, requested in VARIANTS.items():
        if variant in ('default', 'pacing_smooth', 'gap_hold_on'):
            continue
        assert Sandbox(f'delta-{variant}', 'native', requested).print_route() != baseline, variant


def test_extra_game_arguments_follow_the_child_separator_on_both_routes(keep):
    box = Sandbox('extra', 'native', {})
    via_game = box.game_route('--example_flag=1')
    assert via_game == box.print_route('--example_flag=1')
    assert via_game[-1] == '--example_flag=1' and '--' in via_game


def test_unreadable_settings_refuse_and_the_wrapper_opens_the_launcher_instead(keep):
    box = Sandbox('corrupt', 'native', {})
    config = box.data / 'profiles' / 'default' / 'config'
    config.mkdir(parents=True, exist_ok=True)
    (config / 'settings.toml').write_text('schema_version = 2\n[requested]\n"display.mode" = perhaps\n')
    result = subprocess.run(
        [str(box.install / 'thps_p8_gui'), f'--game-root={box.game}', f'--profiles-root={box.data / "profiles"}',
         '--profile=default', '--print-launch-argv', '--', '--cache_root=/x'],
        cwd=box.install, capture_output=True, timeout=60, env=box.env())
    assert result.returncode == 3 and result.stdout == b'', 'nothing is printed when the launcher would not start'
    assert b'would not start the game' in result.stderr


def test_another_versions_settings_never_block_play_and_stay_in_the_file(keep):
    """Side by side: a newer version's setting (unknown ID) or value (unknown to this build) is ignored here,
    the game still starts, and settings.toml is not moved aside or rewritten (the newer version still finds it)."""
    box = Sandbox('foreign', 'native', {})
    baseline = box.print_route()
    config = box.data / 'profiles' / 'default' / 'config'
    config.mkdir(parents=True, exist_ok=True)
    text = ('schema_version = 2\n[requested]\n"display.window_size" = "720p"\n'
            '"graphics.frame_pacing" = "turbo"\n"graphics.some_later_setting" = "on"\n')
    (config / 'settings.toml').write_text(text)
    result = box.print_result()
    assert result.returncode == 0, result.stderr.decode()[-800:]
    argv = [part.decode() for part in result.stdout[:-1].split(b'\0')]
    assert '--resolution=720p' in argv, 'the settings this build knows still apply'
    pacing = [a for a in argv if a.startswith('--native_present_mode=')]
    assert pacing == [a for a in baseline if a.startswith('--native_present_mode=')], 'an unknown value is the default'
    assert b'graphics.frame_pacing' in result.stderr and b'keeping it in the file' in result.stderr
    assert (config / 'settings.toml').read_text() == text
    assert sorted(p.name for p in config.iterdir() if p.name.startswith('settings.toml.')) == ['settings.toml.lock']


NOISY_LOADER_SOURCE = HERE / 'noisy_vulkan_loader.c'


def noisy_loader_dir() -> Path:
    """A directory holding noisy_vulkan_loader.c built as libvulkan.so.1 (a loader whose every entry point
    prints to stdout, like a Vulkan layer that logs there)."""
    compiler = shutil.which('cc') or shutil.which('gcc') or shutil.which('clang')
    if not compiler:
        if REQUIRED:
            pytest.fail('no C compiler for the noisy Vulkan loader')
        pytest.skip('no C compiler for the noisy Vulkan loader')
    out = SCRATCH / 'noisy-vulkan'
    out.mkdir(parents=True, exist_ok=True)
    subprocess.run([compiler, '-shared', '-fPIC', '-O1', '-o', str(out / 'libvulkan.so.1'),
                    str(NOISY_LOADER_SOURCE)], check=True, capture_output=True, timeout=60)
    return out


def test_a_vulkan_layer_printing_to_stdout_cannot_reach_the_printed_argv(keep):
    """A validation layer that logs to a file prints an info line on stdout, and since shader cooking
    the printer opens Vulkan (the cook key's device probe), so the wrapper exec'd that line as part of the argv.
    Here the probe really runs (a native stage whose set is ready and which ships a pipeline recipe and a cook
    tool) against a loader that prints on stdout from every call, through stdio and write(1). The printed argv
    must be byte-identical to the same device's silent run, and the noise must surface on stderr instead."""
    if sys.platform != 'linux':
        pytest.skip('LD_LIBRARY_PATH loader substitution is the Linux route')
    loader = noisy_loader_dir()
    box = Sandbox('noisy-layer', 'native', {})
    install = box.install
    recipe = prepare_flow.recipe_text()
    (install / 'launch.args').write_text(driver.NATIVE_PREP_ARGS)
    (install / 'recipe').mkdir(exist_ok=True)
    (install / 'recipe' / 'native-pair-recipe-v1.tsv').write_text(recipe)
    (install / 'translator').mkdir(exist_ok=True)
    shutil.copy2(driver.STUB_SOURCE, install / 'translator' / 'thps_p8_translate')
    # The cook tool is never started by the printer; it only has to exist for the cook to be required.
    cook = install / 'translator' / 'thps_p8_pipeline_cook'
    cook.write_text('#!/bin/sh\nexit 1\n')
    cook.chmod(0o755)
    (install / 'recipe' / 'native-pipeline-recipe-v1.tsv').write_text('key\n0\n')
    material = box.game / 'DATA' / 'FXFILES' / 'MaterialLibrary.bin.xen'
    material.parent.mkdir(parents=True)
    material.write_text('synthetic material library\n')
    key, files = prepare_flow.valid_set_files(recipe)
    for relative, body in files.items():
        path = box.data / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(body)

    def env(silent: bool, marker: Path) -> dict:
        path = str(loader) + (':' + os.environ['LD_LIBRARY_PATH'] if os.environ.get('LD_LIBRARY_PATH') else '')
        return {'LD_LIBRARY_PATH': path, 'NOISY_VULKAN_MARKER': str(marker),
                'NOISY_VULKAN_SILENT': '1' if silent else '0'}

    quiet_marker, noisy_marker = box.root / 'probe-quiet.log', box.root / 'probe-noisy.log'
    quiet = box.print_result(env=env(True, quiet_marker))
    noisy = box.print_result(env=env(False, noisy_marker))
    for result in (quiet, noisy):
        assert result.returncode == 0, result.stderr.decode()[-800:]
    # The device probe ran in both arms (so the noisy arm really printed while the argv was being built).
    for marker in (quiet_marker, noisy_marker):
        assert 'vkCreateInstance' in marker.read_text().split(), 'the cook-key device probe did not run'
    argv = [part.decode() for part in quiet.stdout[:-1].split(b'\0')]
    assert f'--native_translation_dir={box.data / "native-translations" / key}' in argv, argv
    assert b'NOISY-LAYER' not in noisy.stdout
    assert noisy.stdout == quiet.stdout and noisy.stdout.endswith(b'\0')
    # Both kinds of layer output still reach the user, on stderr.
    assert b'NOISY-LAYER raw vkCreateInstance' in noisy.stderr
    assert b'NOISY-LAYER stdio vkCreateInstance' in noisy.stderr


def test_a_cpu_without_avx2_refuses_and_the_wrapper_opens_the_launcher_instead(keep):
    # THPS_P8_CPU_MISSING forces the missing branch on any machine (it can only take features away).
    box = Sandbox('cpu', 'native', {})
    result = box.print_result(env={'THPS_P8_CPU_MISSING': 'avx2'})
    assert result.returncode == 4 and result.stdout == b'', 'nothing is printed on a CPU the game cannot run on'
    assert b'This CPU lacks AVX2, which Project 8 Native requires.' in result.stderr
