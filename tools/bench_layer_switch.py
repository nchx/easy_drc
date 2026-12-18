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
MODES = ['stream', 'reuse']


def run(root, samples, selected, reverse):
    for i, (board, count) in enumerate(BOARDS.items()):
        for mode in (MODES[::-1] if (i%2) != reverse else MODES):
            if selected in ('both', mode):
                run_board(root, samples, mode, board, count)


def run_board(root, samples, mode, board, count):
    folder = root / mode / board
    folder.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, EASYDRC_ODB_SAMPLES=str(samples), EASYDRC_SPATIAL_REPORT=str(folder),
               EASYDRC_SINGLE_BOARD='fpga_logic_pi' if board == 'returns' else board,
               GTEST_FILTER='Render.ExternalCopperLoad')
    for name, enabled in [('EASYDRC_REUSE', mode in ('reuse', 'fast')), ('EASYDRC_FAST_LOAD', mode == 'fast'), ('EASYDRC_FPGA_PROFILE', board == 'returns')]:
        env.pop(name, None)
        if enabled:
            env[name] = '1'
    print(mode, board, flush=True)
    with (folder / 'test.log').open('w') as log:
        subprocess.run(['ctest', '--preset', 'msvc-release', '-R', '^render_tests$', '-V'],
                       env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
    read(folder, mode, count)


def read(folder, mode, count):
    with (folder / 'external.csv').open(encoding='utf-8-sig') as f:
        rows = list(csv.DictReader(f))
    if len(rows) != count or any(r['mode'] != mode or int(r['filled']) == 0 for r in rows):
        raise ValueError(f'Incomplete run in {folder}')
    return rows


def report(root):
    from PIL import Image
    mb = 1024 * 1024
    lines = ['# 六板独立进程对比', '', ('V1 → 快速加载。' if 'fast' in MODES else '第四阶段 → 第五阶段。') +  '各层等权均值，耗时单位 ms，容量单位 MiB。峰值取进程高水位。', '',
             '| 板 | 层数 | 完整显示 | 最长阻塞均值 | 镜像 P95 | 网格 | 导入工作集峰值 | 全程工作集峰值 | 全程提交峰值 |',
             '|---|---:|---:|---:|---:|---:|---:|---:|---:|']
    detail = ['## 逐层对比', '', '| 板 | 层 | 完整显示 | 最长阻塞 | 镜像 P95 | CPU 网格 | 活动 GPU 缓冲 | 新版池占用 | 命中数 |',
              '|---|---|---:|---:|---:|---:|---:|---:|---:|']
    all_rows = [[], []]
    output = []
    def pair(runs, name, func=stats.mean, unit=1):
        return ' → '.join(f'{func([float(r[name]) for r in rows])/unit:.3f}' for rows in runs)
    for board, count in BOARDS.items():
        runs = [read(root / m / board, m, count) for m in MODES]
        if board == 'returns':
            tops = [[r for r in run if r['layer'] == 'top_layer'] for run in runs]
            warm = [run[1:] for run in tops]
            lines += ['', '## 内层切回 FPGA 顶层', '',
                      '八次完整显示中位数 ' + pair(tops, 'full_ms', stats.median) + '，最长阻塞中位数 ' + pair(tops, 'stall_ms', stats.median) + '，最坏单帧 ' + pair(tops, 'stall_ms', max) + '。',
                      '后七次完整显示中位数 ' + pair(warm, 'full_ms', stats.median) + '，CPU 命中次数 ' + pair(tops, 'cache_hits', sum) + '。']
            continue
        for index, run in enumerate(runs):
            all_rows[index].extend(run)
        short = board.split('_gf')[0]
        fields = [pair(runs, key) for key in ('full_ms', 'stall_ms', 'mirror_p95_ms')]
        fields += [pair(runs, 'cpu_mesh_bytes', unit=mb)]
        fields += [pair(runs, key, max, mb) for key in ('import_ws_peak', 'process_ws_peak', 'process_commit_peak')]
        lines.append('| ' + ' | '.join([short, str(count)] + fields) + ' |')
        for a, b in zip(*runs):
            if any(a[k] != b[k] for k in ('board', 'row', 'layer', 'filled')) or a['board'] != board:
                raise ValueError((a, b))
            for view in ('full', 'mirror'):
                path = f"{board}-{a['row']}-{view}.png"
                pixels = []
                for mode in MODES:
                    with Image.open(root / mode / board / path) as im:
                        if im.size != (1280, 720):
                            raise ValueError(path)
                        pixels.append(im.convert('RGBA').tobytes())
                if pixels[0] != pixels[1]:
                    raise ValueError(f'RGBA difference in {path}')
            if int(b['pool_bytes']) > 4*mb or int(b['peak_bytes']) > 2*mb:
                raise ValueError(b)
            output.extend([a, b])
            values = [pair([[a], [b]], k) for k in ('full_ms', 'stall_ms', 'mirror_p95_ms')]
            values += [pair([[a], [b]], k, unit=mb) for k in ('cpu_mesh_bytes', 'gpu_bytes')]
            detail.append('| ' + ' | '.join([short, a['layer']] + values + [f"{int(b['pool_bytes'])/mb:.3f}", b['pool_hits']]) + ' |')
    lines += ['', '## 全部 55 层', '', '110 对全板与镜像 PNG 逐像素 RGBA 一致。']
    for key in ['full_ms', 'stall_ms', 'mirror_p95_ms', 'capture_ms', 'compile_ms', 'upload_ms', 'bind_ms']:
        lines.append(f'- {key} ' + pair(all_rows, key))
    for key in ['cpu_mesh_bytes', 'gpu_bytes', 'pool_bytes']:
        lines.append(f'- {key} ' + pair(all_rows, key, unit=mb))
    lines += ['', '计时从销毁旧图层开始，至新层无待处理任务且离屏绘制同步完成。导入和截图另计。GPU 仅统计缓冲申请容量。', '']
    (root / 'comparison.md').write_text('\n'.join(lines + detail) + '\n', encoding='utf-8')
    with (root / 'layers.csv').open('w', encoding='utf-8-sig', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=output[0].keys())
        writer.writeheader()
        writer.writerows(output)
    print('\n'.join(lines))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--samples', type=Path, default=Path('D:/data/ODB++'))
    parser.add_argument('--v1', action='store_true', help='Compare V1 with fused capture and compilation')
    parser.add_argument('--mode', choices=MODES + ['fast'] + ['both', 'report'], default='both')
    parser.add_argument('--reverse', action='store_true')
    args = parser.parse_args()
    if args.v1:
        MODES = ['reuse','fast']
    if args.mode not in MODES + ['both','report']:
        parser.error('Mode incompatible with comparison')
    root = args.output.resolve()
    run(root, args.samples.resolve(), args.mode, args.reverse)
    if args.mode in ('both', 'report'):
        report(root)
