"""Serial Release benchmark. Run from the repository root, after building render_tests."""
import argparse
import csv
import os
from pathlib import Path
import statistics as stats
import subprocess

BOARDS = {'hqv6s_gf_vup_gcv02_05141330': 25, 'fpga_logic_pi': 4, 'demo2': 6,
          'odb++_pcb_2026-12-18.tgz': 12, 'rk3368_v1_0': 4, 'sailwind_nbiot-1': 4,
          'returns': 16}


def read(folder, count):
    with (folder / 'external.csv').open(encoding='utf-8-sig') as f:
        rows = list(csv.DictReader(f))
    if len(rows) != count or any(int(r['filled']) == 0 for r in rows):
        raise ValueError(f'Incomplete run in {folder}')
    return rows


def run_board(folder, samples, board):
    folder.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, EASYDRC_ODB_SAMPLES=str(samples), EASYDRC_SPATIAL_REPORT=str(folder),
               EASYDRC_SINGLE_BOARD='fpga_logic_pi' if board == 'returns' else board,
               GTEST_FILTER='Render.ExternalCopperLoad')
    env.pop('EASYDRC_FPGA_PROFILE', None)
    if board == 'returns':
        env['EASYDRC_FPGA_PROFILE'] = '1'
    print(board, flush=True)
    with (folder / 'test.log').open('w') as log:
        subprocess.run(['ctest', '--preset', 'msvc-release', '-R', '^render_tests$', '-V'],
                       env=env, stdout=log, stderr=subprocess.STDOUT, check=True)


def compare(folder, baseline, rows, reference):
    from PIL import Image
    for a, b in zip(rows, reference):
        if any(a[k] != b[k] for k in ('board', 'row', 'layer', 'filled')):
            raise ValueError((a['board'], a['layer'], b['layer']))
        if folder.name == 'returns':
            continue
        for view in ('full', 'mirror'):
            path = f"{a['board']}-{a['row']}-{view}.png"
            with Image.open(folder / path) as im, Image.open(baseline / path) as ref:
                if im.size != (1280, 720) or im.size != ref.size or im.convert('RGBA').tobytes() != ref.convert('RGBA').tobytes():
                    raise ValueError(f'RGBA mismatch in {path}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--samples', type=Path, default=Path('D:/data/ODB++'))
    parser.add_argument('--baseline', type=Path, help='Previous result directory containing one folder per board')
    parser.add_argument('--report-only', action='store_true')
    args = parser.parse_args()
    root = args.output.resolve()
    if args.baseline and root == args.baseline.resolve():
        parser.error('Choose an output directory distinct from the baseline')
    layers = []
    for board, count in BOARDS.items():
        folder = root / board
        if not args.report_only:
            run_board(folder, args.samples.resolve(), board)
        rows = read(folder, count)
        if args.baseline:
            previous = args.baseline / board
            compare(folder, previous, rows, read(previous, count))
        if any(int(r['pool_bytes']) > 4*1024**2 or int(r['peak_bytes']) > 2*1024**2 for r in rows):
            raise ValueError(f'Buffer budget exceeded for {board}')
        if board == 'returns':
            tops = [r for r in rows if r['layer'] == 'top_layer']
            print('Top return median ms', stats.median(float(r['full_ms']) for r in tops))
        else:
            layers.extend(rows)
    with (root / 'layers.csv').open('w', encoding='utf-8-sig', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=layers[0].keys())
        writer.writeheader()
        writer.writerows(layers)
    print(len(layers), 'layers, mean full ms', stats.mean(float(r['full_ms']) for r in layers))
    if args.baseline:
        print(len(layers)*2, 'RGBA pairs matched')


if __name__ == '__main__':
    main()
