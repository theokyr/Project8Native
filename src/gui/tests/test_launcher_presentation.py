"""Census for settings/launcher-presentation.tsv (plan M4).

The presentation table says how a launcher row is SHOWN, keyed by stable_id. It
must never become a second source of truth, so this test holds it to the
authority tables, which it only reads:

  * every row the launcher shows (current-launcher-rows.tsv, capability other
    than diagnostic_build) has exactly one presentation row, and nothing else does;
  * every presented id is Proven in the evidence ledger;
  * label / help / detail / effect / dependency keys exist in the English catalog;
  * the effect words follow the authority table's lifecycle;
  * `native_stage` is a known word (inert rows are hidden on native stages, only rows on emulated ones).
"""
from __future__ import annotations

import csv
import re
from pathlib import Path

GUI = Path(__file__).resolve().parents[1]
PRESENTATION = GUI / 'settings' / 'launcher-presentation.tsv'
LAUNCHER_ROWS = GUI / 'settings' / 'current-launcher-rows.tsv'
PRODUCT = GUI / 'settings' / 'product-settings.tsv'
EVIDENCE = GUI / 'settings' / 'product-settings-evidence.tsv'
CATALOG_SOURCE = GUI / 'src' / 'launcher_localization.cpp'

HEADER = ['stable_id', 'label_key', 'help_key', 'detail_key', 'effect_key',
          'dependency_key', 'kind', 'native_stage']
EFFECT_FOR_LIFECYCLE = {'ProcessRestart': 'launcher.settings.effect.restart',
                        'HotApply': 'launcher.settings.effect.now'}


def table(path):
    with path.open(newline='', encoding='utf-8') as handle:
        return list(csv.DictReader(handle, delimiter='\t'))


def catalog_keys():
    text = CATALOG_SOURCE.read_text(encoding='utf-8')
    return set(re.findall(r'\{"([A-Za-z0-9_.]+)",\s*"', text))


def test_header_and_row_shape():
    first = PRESENTATION.read_text(encoding='utf-8').splitlines()[0]
    assert first.split('\t') == HEADER
    for row in table(PRESENTATION):
        assert row['kind'] in ('toggle', 'choice'), row
        assert row['native_stage'] in ('used', 'inert', 'only'), row
        for key in ('stable_id', 'label_key', 'help_key', 'detail_key', 'effect_key'):
            assert row[key], (row['stable_id'], key)


def test_every_visible_row_is_presented_and_nothing_else():
    visible = {r['stable_id'] for r in table(LAUNCHER_ROWS)
               if r['capability_predicate'] != 'diagnostic_build'}
    presented = [r['stable_id'] for r in table(PRESENTATION)]
    assert len(presented) == len(set(presented)), 'duplicate presentation rows'
    assert set(presented) == visible


def test_presented_ids_are_proven_in_the_evidence_ledger():
    proven = {r['accepted_stable_id'] for r in table(EVIDENCE)
              if r['disposition'] == 'Proven'}
    for row in table(PRESENTATION):
        assert row['stable_id'] in proven, row['stable_id']


def test_catalog_keys_exist():
    keys = catalog_keys()
    for row in table(PRESENTATION):
        for column in ('label_key', 'help_key', 'detail_key', 'effect_key'):
            assert row[column] in keys, (row['stable_id'], row[column])
        if row['dependency_key']:
            assert row['dependency_key'] in keys, row['stable_id']


def test_effect_words_follow_the_authority_lifecycle():
    lifecycle = {r['stable_id']: r['lifecycle'] for r in table(PRODUCT)}
    for row in table(PRESENTATION):
        assert row['effect_key'] == EFFECT_FOR_LIFECYCLE[lifecycle[row['stable_id']]], \
            row['stable_id']


def test_authority_tables_carry_no_presentation_columns():
    for path in (PRODUCT, EVIDENCE, LAUNCHER_ROWS):
        header = path.read_text(encoding='utf-8').splitlines()[0].split('\t')
        assert 'native_stage' not in header and 'kind' not in header, path.name
