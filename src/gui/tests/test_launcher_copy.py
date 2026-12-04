"""Catalog and copy gate for the launcher (plan M7 catalog diff + copy review).

Pure Python over the checked-in sources; needs no GUI binary.

  * every catalog key is reached by some consumer (a literal in src/ or an
    assets/ui document, a settings TSV cell, or a literal prefix a caller
    composes from), so a retired screen cannot leave dead copy behind;
  * every key literal a consumer names exists in the catalog;
  * the product is called "Project 8 Native" and nothing claims affiliation:
    only the About disclaimer may name the rights holders, and only to deny a
    connection.
"""
from __future__ import annotations

import re
from pathlib import Path

GUI = Path(__file__).resolve().parents[1]
CATALOG = GUI / 'src' / 'launcher_localization.cpp'
KEY = r'[A-Za-z0-9_]+\.[A-Za-z0-9_.]+'
ENTRY = re.compile(r'\{"(' + KEY + r')",\s*"((?:[^"\\]|\\.)*)"\}')


def entries() -> dict[str, str]:
    text = CATALOG.read_text()
    return dict(ENTRY.findall(text[text.index('LauncherEnglishCatalog'):]))


def consumer_text() -> str:
    parts = []
    for path in list((GUI / 'src').glob('*')) + list((GUI / 'assets' / 'ui').glob('*.rml')):
        if path != CATALOG and path.is_file():
            parts.append(path.read_text(errors='replace'))
    # The catalog file's own code (binding tables) consumes keys too.
    parts.append(ENTRY.sub('', CATALOG.read_text()))
    for tsv in (GUI / 'settings').glob('*.tsv'):
        parts.append(tsv.read_text())
    return '\n'.join(parts)


def test_every_catalog_key_has_a_consumer():
    text = consumer_text()
    literals = set(re.findall(r'"([A-Za-z0-9_.]*)"', text))
    cells = set(re.findall(KEY, '\n'.join(
        p.read_text() for p in (GUI / 'settings').glob('*.tsv'))))
    dead = []
    for key in entries():
        if key in literals or key in cells:
            continue
        if any(lit.endswith('.') and key.startswith(lit) for lit in literals):
            continue
        dead.append(key)
    assert not dead, 'catalog keys nobody reads (retire them): ' + ', '.join(dead)


def test_every_key_a_consumer_names_is_in_the_catalog():
    known = set(entries()) | set(re.findall(
        r'"((?:launcher|settings)\.[A-Za-z0-9_.]+)"', CATALOG.read_text()))
    missing = {}
    for path in list((GUI / 'src').glob('*.cpp')) + list((GUI / 'src').glob('*.h')):
        if path == CATALOG or path.name in ('setting_schema.cpp', 'settings_evidence_ledger.cpp'):
            continue  # schema/ledger strings are fixture and evidence ids, not copy
        for literal in re.findall(r'"(launcher\.[a-z0-9_]+(?:\.[a-z0-9_]+)+)"', path.read_text()):
            if literal not in known:
                missing.setdefault(literal, path.name)
    assert not missing, f'keys with no catalog entry: {missing}'


def test_the_product_name_and_no_affiliation_claims():
    copy = entries()
    assert copy['launcher.about.product_name'] == 'Project 8 Native'
    banned = re.compile(r'\b(official(ly)?|licen[sc]ed by|endorsed|partner(ed|ship)|authori[sz]ed by)\b', re.I)
    rights_holders = re.compile(r'Activision|Neversoft|Microsoft|Tony Hawk(?!\'s Project 8)')
    for key, value in copy.items():
        if key == 'launcher.about.disclaimer':
            assert value.startswith('Not affiliated with, endorsed by, or connected to')
            continue
        assert not banned.search(value), f'{key}: {value}'
        assert not rights_holders.search(value), f'{key} names a rights holder: {value}'


def test_launcher_rml_titles_use_the_product_name():
    shell = (GUI / 'assets' / 'ui' / 'shell.rml').read_text()
    assert '<title>Project 8 Native</title>' in shell
    assert 'SDL_CreateWindow("Project 8 Native"' in (GUI / 'src' / 'main.cpp').read_text()
