"""Validate provenance, generated assets, CSV export and device glyph coverage."""
import csv
import gzip
import io
import json
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from gen_station_catalog import CATALOG, artifacts, index_header, validate
from update_chs_fonts import read_font, station_characters


class StationCatalogTest(unittest.TestCase):
    def test_provenance_and_coverage(self):
        db = validate(json.loads(CATALOG.read_text()))
        self.assertEqual(len(db['stations']), 336)
        self.assertEqual({r['province'] for r in db['stations']}, {'江苏', '浙江', '上海'})
        self.assertEqual(len({r['city'] for r in db['stations'] if r['province'] == '江苏'}), 13)
        self.assertEqual(len({r['city'] for r in db['stations'] if r['province'] == '浙江'}), 12) # 11 cities plus provincial entries.
        self.assertTrue(all(r['verified_on'] is None for r in db['stations']))
        sources = {s['id']: s for s in db['sources']}
        for r in db['stations']:
            self.assertTrue(sources[r['source_id']]['url'].startswith('https://'))
            self.assertEqual(r['status'] == 'official_list', sources[r['source_id']]['kind'] == 'official')
        love = [r for r in db['stations'] if r['province'] == '上海' and r['freq_hz'] == 103700000]
        self.assertEqual([r['name'] for r in love], ['Love Radio'])
        # A common frequency must not be deduplicated across different transmitter districts.
        self.assertGreater(len([r for r in db['stations'] if r['freq_hz'] == 93700000]), 1)

    def test_generated_assets_and_csv(self):
        db = json.loads(CATALOG.read_text())
        header, csv_text = artifacts(db)
        self.assertEqual((ROOT / 'src/station_catalog_data.h').read_text(), header)
        self.assertEqual((ROOT / 'src/station_catalog_index.h').read_text(), index_header(db))
        self.assertEqual((CATALOG.parent / 'jiangzhehu.csv').read_bytes(), csv_text.encode())
        packed = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-f]{2})', header))
        self.assertEqual(json.loads(gzip.decompress(packed)), db)
        self.assertLess(len(packed), 25000)
        rows = list(csv.DictReader(io.StringIO(csv_text.lstrip('\ufeff'))))
        self.assertEqual(len(rows), len(db['stations']))
        self.assertTrue(all(r['source_url'] and r['retrieved_on'] and not r['verified_on'] for r in rows))

    def test_all_catalog_names_have_device_glyphs(self):
        self.assertFalse(station_characters() - read_font(ROOT / 'src/FONT16_CHS.h')[4].keys())


if __name__ == '__main__':
    unittest.main()
