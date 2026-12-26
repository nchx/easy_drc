"""Check the recorded D:/data/ODB++ batch against directory source evidence."""
from pathlib import Path
import hashlib
import json
from zipfile import ZipFile
from check_fabrication import ROOT, exported_hits, source_hits


def check():
    folder = ROOT / 'build' / 'fab-external'
    rows = json.loads((folder/'results.json').read_text(encoding='utf8'))
    results = []
    reference = {}
    for local in json.loads((ROOT/'build/fab-local/results.json').read_text(encoding='utf8')):
        with ZipFile(local['package']) as z:
            reference[Path(local['source']).name.lower()] = {
                f['file']:f['sha256'] for f in json.loads(z.read('fabrication.json'))['files']}
    for item in rows:
        src = Path(item['source'])
        row = dict(item)
        results.append(row)
        if 'blocked' in row:
            continue
        with ZipFile(item['package']) as z:
            manifest = json.loads(z.read('fabrication.json'))
            members = {f['file']: f['sha256'] for f in manifest['files']}
            assert set(z.namelist()) == set(members) | {'fabrication.json'}
            for name, sha in members.items():
                assert hashlib.sha256(z.read(name)).hexdigest() == sha
            job = json.loads(z.read('board.gbrjob'))
            images = {f['Path'] for f in job['FilesAttributes']}
            assert images == {name for name in members if name.endswith('.gbr')}
            for f in job['FilesAttributes']:
                with z.open(f['Path']) as data:
                    assert data.readline().strip().decode() == '%TF.FileFunction,' + f['FileFunction'] + '*%'
                    assert data.readline().strip().decode() == '%TF.FilePolarity,' + f['FilePolarity'] + '*%'
            assert len([n for n in images if '-Copper-' in n]) == job['GeneralSpecs']['LayerNumber']
            nc = manifest['drill_files']
            hits = exported_hits(z, nc)
            assert hits.total() == row['drills']
            row['drill_files'] = nc
            row['gerbers'] = len(images)
            key = src.stem.lower()
            if key in reference:
                assert members == reference[key], f'{src} archive/directory manufacturing data differs'
            reference[key] = members
            if src.is_dir():
                assert hits == source_hits(src), src
                row['source_drill_check'] = 'matched'
            row['sha256'] = hashlib.sha256(Path(item['package']).read_bytes()).hexdigest()
            print(src, row['gerbers'], 'images', row['drills'], 'holes/slots', nc)
    for r in results:
        if 'package' in r:
            src = Path(r['source'])
            r['matching_inputs'] = [x['source'] for x in results if 'package' in x and
                                    Path(x['source']).stem.lower() == src.stem.lower()]
    (folder/'verification.json').write_text(json.dumps(results, ensure_ascii=False, indent=2), encoding='utf8')
    print(len(rows), 'inputs,', len(reference), 'distinct package names')


if __name__ == '__main__':
    check()
