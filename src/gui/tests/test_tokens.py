"""Design-token tests (plan M1): contrast pairs, type floor, no alpha text,
generated sheets in sync with tools/tokens.toml. Pure Python, no GUI binary."""
from __future__ import annotations

import re
import sys
import tomllib
from pathlib import Path

import pytest

GUI = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(GUI / 'tools'))
import gen_tokens  # noqa: E402

UI = GUI / 'assets' / 'ui'
V1_SHEETS = ('tokens-default.rcss', 'tokens-hc.rcss', 'components.rcss', 'layout.rcss')
DATA = tomllib.loads((GUI / 'tools' / 'tokens.toml').read_text())
CASES = [(theme, p['fg'], p['bg'], p['min_hc'] if theme == 'hc' else p['min'])
         for theme in DATA['themes'] for p in DATA['pair']]


def rules(text):
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    return re.findall(r'([^{}]+)\{([^{}]*)\}', text)


@pytest.mark.parametrize('theme,fg,bg,need', CASES,
                         ids=[f'{t}:{f}/{b}' for t, f, b, _ in CASES])
def test_declared_pair_meets_ratio(theme, fg, bg, need):
    colours = DATA['themes'][theme]
    assert gen_tokens.ratio(colours[fg], colours[bg]) >= need


def test_every_theme_defines_the_same_tokens():
    names = [set(t) for t in DATA['themes'].values()]
    assert names[0] == names[1]


def test_generator_validation_passes_and_sheets_are_current():
    assert gen_tokens.validate(DATA) == []
    assert gen_tokens.main(['--check']) == 0


def test_generator_rejects_a_failing_pair():
    broken = tomllib.loads((GUI / 'tools' / 'tokens.toml').read_text())
    broken['themes']['default']['text-2'] = '#202a3c'
    assert any('text-2 on bg-1' in p for p in gen_tokens.validate(broken))


def test_type_classes_never_go_below_18dp():
    seen = 0
    for sheet in V1_SHEETS:
        for selector, body in rules((UI / sheet).read_text()):
            if re.search(r'\.t-[a-z]+', selector):
                size = re.search(r'font-size:\s*([\d.]+)dp', body)
                assert size, f'{sheet}: {selector.strip()} has no dp font-size'
                assert float(size.group(1)) >= 18, selector
                seen += 1
    assert seen >= 7


def test_no_font_size_below_18dp_in_v1_sheets():
    for sheet in V1_SHEETS:
        for size in re.findall(r'font-size:\s*([\d.]+)dp', (UI / sheet).read_text()):
            assert float(size) >= 18, sheet


@pytest.mark.parametrize('sheet', V1_SHEETS)
def test_no_alpha_colours_in_v1_sheets_text(sheet):
    for selector, body in rules((UI / sheet).read_text()):
        for decl in body.split(';'):
            if re.match(r'\s*color\s*:', decl):
                assert 'rgba' not in decl, f'{sheet}: alpha text colour in {selector.strip()}'


def test_shell_document_is_well_formed_and_links_v1_sheets():
    import xml.etree.ElementTree as ET
    tree = ET.fromstring((UI / 'shell.rml').read_text())
    hrefs = [link.get('href') for link in tree.iter('link')]
    assert hrefs == ['tokens-default.rcss', 'tokens-hc.rcss', 'layout.rcss', 'components.rcss']
    ids = [e.get('id') for e in tree.iter() if e.get('id')]
    assert len(ids) == len(set(ids))


def test_project_mark_assets_exist():
    for name in ('project-mark.svg', 'project-mark-64.png', 'project-mark-128.png'):
        assert (UI / 'icons' / name).stat().st_size > 0


HC = DATA['themes']['hc']


def test_high_contrast_text_pairs_reach_seven_to_one_and_focus_ring_is_visible():
    surfaces = ('bg-0', 'bg-1', 'bg-2')
    for text in ('text-1', 'text-2', 'text-3', 'accent-text', 'ok', 'warn', 'danger'):
        for surface in surfaces:
            assert gen_tokens.ratio(HC[text], HC[surface]) >= 7.0, (text, surface)
    for surface in surfaces:
        assert gen_tokens.ratio(HC['focus-ring'], HC[surface]) >= 7.0, surface
        assert gen_tokens.ratio(HC['line'], HC[surface]) >= 7.0, surface
    assert gen_tokens.ratio(HC['text-1'], HC['bg-0']) >= 14.0


def test_high_contrast_never_weakens_a_declared_pair():
    for pair in DATA['pair']:
        default = gen_tokens.ratio(DATA['themes']['default'][pair['fg']], DATA['themes']['default'][pair['bg']])
        hc = gen_tokens.ratio(HC[pair['fg']], HC[pair['bg']])
        assert hc >= default - 1e-9, pair


def test_high_contrast_sheet_is_scoped_under_body_hc_and_only_carries_colours():
    for selector, body in rules((UI / 'tokens-hc.rcss').read_text()):
        for part in selector.split(','):
            assert part.strip().startswith('body.hc'), part
        assert not re.search(r'font-size|padding|gap|border-radius', body), body


def test_shell_links_the_high_contrast_sheet_after_the_default_one():
    text = (UI / 'shell.rml').read_text()
    assert text.index('tokens-default.rcss') < text.index('tokens-hc.rcss') < text.index('components.rcss')


def test_reduce_motion_class_removes_the_transition():
    assert re.search(r'body\.calm button\.tab, body\.calm button\.btn \{ transition: none; \}',
                     (UI / 'components.rcss').read_text())


def test_accent_fill_and_accent_text_are_separate_tokens():
    """Direction A: brand crimson is a fill (white label on it); text in the
    accent colour uses the lighter accent-text token, never the fill."""
    default = DATA['themes']['default']
    assert default['accent'] == '#e5000b'
    assert gen_tokens.ratio(default['accent'], default['bg-1']) < 4.5  # why the split exists
    sheet = (UI / 'tokens-default.rcss').read_text()
    assert f".fg-accent {{ color: {default['accent-text']}; }}" in sheet
    assert f"button.btn.primary {{ background-color: {default['accent']}; color: {default['on-accent']}; }}" in sheet


def test_type_roles_use_shipped_faces_and_weights():
    """Every family/weight a type role asks for is a static face main.cpp loads."""
    shipped = {('Inter', 400), ('Inter', 600), ('Space Grotesk', 600), ('Space Grotesk', 700),
               ('Noto Sans Mono', 400)}
    for name, spec in DATA['type'].items():
        assert (spec.get('family', 'Inter'), spec['weight']) in shipped, name
    fonts = UI / 'fonts'
    for f in ('Inter-Regular.ttf', 'Inter-SemiBold.ttf', 'SpaceGrotesk-SemiBold.ttf',
              'SpaceGrotesk-Bold.ttf', 'NotoSans-Regular.ttf', 'NotoSansMono-Regular.ttf'):
        assert (fonts / f).stat().st_size > 0, f
        assert f'"fonts/{f}"' in (GUI / 'src' / 'main.cpp').read_text(), f
    assert 'font-family: "Inter";' in (UI / 'layout.rcss').read_text()
