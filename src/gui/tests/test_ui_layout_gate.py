"""Offscreen layout gate for the launcher GUI (plan M0).

Drives each reachable screen at 1280x800 and 1280x720 (plus a pseudo-locale
pass at 1280x720), reads the layout report the GUI itself emits, and asserts:

(Plan M7) every screen is additionally rendered at 150% text size, at 150%
under qps-ploc, under the mirrored/marker pseudo-locale qps-plocm, and at 130%
with high contrast and reduced motion on. There is NO allowlist: any violation
fails (the legacy screens and their layout_allowlist.json were deleted in M8).

  viewport  no focusable element outside the viewport (inside a scrolling
            container only vertical overflow is allowed, and the container
            itself must be on screen)
  min_text  every text-bearing element is at least 18 dp
  min_target every focusable element is at least 56 x 56 dp
  contrast  text contrast is at least 4.5:1 where the background is known

Golden screenshots (tests/golden/*.png) are compared through
tools/compare_screens.py. The first set needs the owner's approval; refresh with
THPS_P8_GUI_UPDATE_GOLDEN=1.

Needs a GUI built with THPS_P8_GUI_TEST_HOOKS (`make gui`). Skipped when the
binary is absent unless THPS_P8_GUI_REQUIRE=1 (set by `make gui-layout-check`).
"""
from __future__ import annotations

import json
import os
import shutil
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / 'tools'))
import layout_gate_driver as driver  # noqa: E402

GOLDEN = HERE / 'golden'
RULES = ('viewport', 'min_text', 'min_target', 'contrast')
MIN_TEXT_DP = 18.0
MIN_TARGET_DP = 56.0
MIN_CONTRAST = 4.5

REQUIRED = os.environ.get('THPS_P8_GUI_REQUIRE') == '1'

# (screen, size, locale, presentation)
VARIANTS = ([(s, size, None, None) for s in driver.SCREENS for size in driver.SIZES]
            + [(s, '1280x720', 'qps-ploc', None) for s in driver.SCREENS]
            # M7: 150% is the hard case on the smaller window.
            + [(s, '1280x720', None, 's150') for s in driver.SCREENS]
            + [(s, '1280x800', None, 's150') for s in driver.SCREENS]
            + [(s, '1280x720', 'qps-ploc', 's150') for s in driver.SCREENS]
            + [(s, '1280x720', 'qps-plocm', None) for s in driver.SCREENS]
            + [(s, '1280x800', None, 's130hc') for s in driver.SCREENS])

_cache: dict = {}


def variant_id(screen, size, locale, presentation=None):
    return (f'{screen}@{size}' + (f'@{locale}' if locale else '')
            + (f'@{presentation}' if presentation else ''))


def run(screen, size, locale, presentation=None):
    key = (screen, size, locale, presentation)
    if key not in _cache:
        binary = driver.default_binary()
        if not binary.exists():
            if REQUIRED:
                pytest.fail(f'GUI binary missing: {binary} (run make gui)')
            pytest.skip(f'GUI binary missing: {binary}')
        result = driver.run_screen(screen, size, locale, binary, presentation)
        if result['report'] is None:
            message = (f"no layout report from {variant_id(*key)} "
                       f"(rc={result['returncode']}); built without "
                       f"THPS_P8_GUI_TEST_HOOKS?\n{result['stderr'][-400:]}")
            if REQUIRED:
                pytest.fail(message)
            pytest.skip(message)
        assert result['returncode'] == 0, result['stderr']
        _cache[key] = result
    return _cache[key]


def element_key(element):
    name = element['id'] or element['path']
    text = element['text'][:40]
    return f'{name}~{text}' if text and not element['id'] else name


def violations(report):
    found = {rule: [] for rule in RULES}
    for e in report['elements']:
        key = element_key(e)
        r = e['rect']
        if e['focusable']:
            if e['in_scroll_container']:
                on_screen = e['inside_viewport_x']
            else:
                on_screen = e['inside_viewport']
            if not on_screen or not e['scroller_inside_viewport']:
                found['viewport'].append(key)
            if r['w'] < MIN_TARGET_DP or r['h'] < MIN_TARGET_DP:
                found['min_target'].append(key)
        if e['text']:
            if e['font_size_dp'] < MIN_TEXT_DP:
                found['min_text'].append(key)
            if e['contrast'] is not None and e['contrast'] < MIN_CONTRAST:
                found['contrast'].append(key)
    return found


def current_violations():
    table = {rule: [] for rule in RULES}
    for variant in VARIANTS:
        found = violations(run(*variant)['report'])
        for rule in RULES:
            table[rule] += [f'{variant_id(*variant)}::{k}' for k in found[rule]]
    return {rule: sorted(set(v)) for rule, v in table.items()}


def test_no_layout_violations_and_no_allowlist():
    """The allowlist is gone: every screen, at 100% and 150%, under qps-ploc and
    qps-plocm, and with high contrast, must pass every rule outright."""
    assert not (HERE / 'layout_allowlist.json').exists(), \
        'screens cannot be allowlisted: fix the cause'
    current = current_violations()
    problems = [f'{rule}: {item}' for rule in RULES for item in current[rule]]
    assert not problems, '\n'.join(problems)


BIG_PROMPT_CASES = ([(s, '1280x800', None, 's130hc') for s in driver.SCREENS]
                    + [(s, '1280x720', None, 's150') for s in driver.SCREENS])


@pytest.mark.parametrize('screen,size,locale,presentation', BIG_PROMPT_CASES,
                         ids=[variant_id(*v) for v in BIG_PROMPT_CASES])
def test_the_prompt_bar_stays_on_one_line_at_large_text(screen, size, locale, presentation):
    """M8: at 130% and 150% the prompt bar is compacted (the Sections hint is dropped: the tab strip carries
    the LB / RB chips), not wrapped. Every chip and label in it shares one row."""
    report = run(screen, size, locale, presentation)['report']
    items = [e for e in report['elements'] if '#shell_prompts' in (e['path'] or '')]
    if not items:
        return  # a screen without a prompt bar (the Starting screen)
    tops = {round(e['rect']['y'] + e['rect']['h'] / 2) for e in items}
    assert max(tops) - min(tops) <= 2, f'the prompt bar wraps: row centres {sorted(tops)}'


@pytest.mark.parametrize('screen,size,locale,presentation', VARIANTS,
                         ids=[variant_id(*v) for v in VARIANTS])
def test_report_is_well_formed(screen, size, locale, presentation):
    report = run(screen, size, locale, presentation)['report']
    w, h = map(int, size.split('x'))
    assert report['schema'] == 'thps-layout-report/v1'
    assert (report['viewport']['w'], report['viewport']['h']) == (w, h)
    assert any(e['focusable'] for e in report['elements']), 'no focusable element visible'


GOLDEN_VARIANTS = ([(s, size, None, None) for s in driver.SCREENS for size in driver.SIZES]
                   # M7: the accessibility renderings that matter most.
                   + [(s, '1280x720', None, 's150') for s in
                      ('play_ready', 'settings_v1', 'settings_picker', 'setup_welcome',
                       'prepare_running', 'help_v1', 'trouble_v1', 'files_open')]
                   + [(s, '1280x800', None, 's130hc') for s in
                      ('play_ready', 'settings_v1', 'prepare_consent', 'setup_copy',
                       'help_v1', 'play_starting', 'play_quickstart', 'trouble_v1')])


def golden_name(screen, size, presentation):
    return f'{screen}-{size}' + (f'-{presentation}' if presentation else '') + '.png'


@pytest.mark.parametrize('screen,size,locale,presentation', GOLDEN_VARIANTS,
                         ids=[variant_id(*v) for v in GOLDEN_VARIANTS])
def test_golden_screenshot(screen, size, locale, presentation):
    pytest.importorskip('PIL')
    pytest.importorskip('numpy')
    import compare_screens

    shot = run(screen, size, locale, presentation)['shot']
    golden = GOLDEN / golden_name(screen, size, presentation)
    if os.environ.get('THPS_P8_GUI_UPDATE_GOLDEN') == '1':
        GOLDEN.mkdir(exist_ok=True)
        shutil.copy2(shot, golden)
    assert golden.exists(), f'missing golden {golden.name}; owner approval needed'
    result = compare_screens.compare(shot, golden)
    assert result['ok'], f"{golden.name}: {result['reason']}; diff {result['diff_image']}"
