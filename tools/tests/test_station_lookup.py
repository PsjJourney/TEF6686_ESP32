"""Exercise production C++ matching against a JSON-derived oracle and NVS faults."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def compile_run(work, sources):
    exe = work / 'test'
    subprocess.run([
        'c++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
        '-I', str(ROOT / 'tools/tests/station_mocks'),
        '-I', str(ROOT / 'tools/tests/preset_mocks'), '-I', str(ROOT / 'src'),
        str(ROOT / 'src/station_lookup.cpp'), *map(str, sources), '-o', str(exe),
    ], check=True)
    subprocess.run([str(exe)], check=True)


class StationLookupTest(unittest.TestCase):
    def test_all_regions_and_frequencies(self):
        rows = json.loads((ROOT / 'data/stations/jiangzhehu.json').read_text())['stations']
        regions = {(), *((r['province'],) for r in rows), *((r['province'], r['city']) for r in rows)}
        quote = lambda s: json.dumps(s, ensure_ascii=False)
        cases = []
        for region in sorted(regions):
            key = json.dumps(region, ensure_ascii=False, separators=(',', ':')) if region else ''
            self.assertLess(len(key.encode()), 128)
            selected = [r for r in rows if (r['province'], r['city'])[:len(region)] == region]
            for freq in sorted({r['freq_hz'] for r in rows} | {101200000, 102800001, 65000000, 108000000}):
                names = {r['name'] for r in selected if r['freq_hz'] == freq}
                name = '，'.join(sorted(names))
                cases.append(f'  check({quote(key)}, {freq}, {quote(name)}, {str(len(names) > 1).lower()});')
        source = r'''
#include <cassert>
#include <cstring>
#include "station_lookup.h"
void check(const char* key, uint32_t hz, const char* name, bool ambiguous) {
  int region = StationRegionIndex(key); assert(region >= 0);
  assert(!strcmp(key, StationRegionKey(region)));
  auto match = FindCatalogStation(region, hz);
  assert(match.ambiguous == ambiguous && !strcmp(match.name, name));
  auto cached = FindCatalogStation(region, hz);
  assert(cached.name == match.name && cached.ambiguous == ambiguous && !strcmp(cached.name, name));
}
int main() {
  assert(StationRegionIndex(nullptr) == -1 && StationRegionIndex("bad") == -1);
  assert(!*FindCatalogStation(-1, 103700000).name && !FindCatalogStation(999, 103700000).ambiguous);
  StationMatch unique{"苏州都市音乐广播", false}, multiple{"Love Radio，泰州新闻综合广播", true}, none{"", false};
  auto label = ChooseStationLabel("我的电台", "RDS", true, multiple);
  assert(!strcmp(label.name, "我的电台") && !strcmp(label.tag, "LOC"));
  for (auto match : {unique, multiple, none}) {
    label = ChooseStationLabel("", "RDS", false, match);
    assert(!*label.name && !strcmp(label.tag, "PS:"));
    label = ChooseStationLabel("", "", true, match);
    assert(!*label.name && !strcmp(label.tag, "PS:"));
  }
  label = ChooseStationLabel("", " \t ", false, unique);
  assert(!strcmp(label.name, unique.name) && !strcmp(label.tag, "CAT"));
  label = ChooseStationLabel(nullptr, nullptr, false, multiple);
  assert(!strcmp(label.name, multiple.name) && !strcmp(label.tag, "CAT"));
  label = ChooseStationLabel("", "", false, none);
  assert(!*label.name && !strcmp(label.tag, "PS:"));
'''
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            test = work / 'lookup.cpp'
            test.write_text('#include <initializer_list>\n' + source + '\n'.join(cases) + '\n}\n')
            compile_run(work, [test])

    def test_region_storage_and_http(self):
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            source = (ROOT / 'src/web_station_region.cpp').read_text()
            (work / 'http.cpp').write_text(source.replace('#include "comms.h"', '#include "web_context.h"'))
            compile_run(work, [ROOT / 'src/station_region.cpp', work / 'http.cpp',
                               ROOT / 'tools/tests/test_station_region.cpp'])


if __name__ == '__main__':
    unittest.main()
