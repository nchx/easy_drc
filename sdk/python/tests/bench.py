"""Serial benchmarks against real binaries. Checks run outside the timed sections."""
import argparse
import json
import math
import os
import platform
import statistics
import tempfile
import time
from pathlib import Path

import easydrc as ed
from bench_commands import commands
from easydrc.client import Networks

ROOT = Path(__file__).resolve().parents[3]
SAMPLE = ROOT / 'data/rk3368_v1_0'
RULES = ROOT / 'sdk/python/examples/drill.json'


class Bench:
    def __init__(self, repeats):
        self.repeats = repeats
        self.results = {}

    def measure(self, name, run, check=bool, *, cleanup=None, repeats=None):
        samples = []
        for i in range((repeats or self.repeats) + 1):
            start = time.perf_counter_ns()
            value = run()
            elapsed = (time.perf_counter_ns() - start) / 1e6
            if not check(value):
                raise AssertionError(f'{name}: wrong result')
            if cleanup:
                cleanup(value)
            if i:
                samples.append(elapsed)
        self.record(name, samples)
        return value

    def record(self, name, samples):
        if name in self.results:
            raise AssertionError(name)
        ordered = sorted(samples)
        self.results[name] = dict(n=len(samples), p50_ms=statistics.median(samples),
                                  p95_ms=ordered[math.ceil(len(samples)*.95)-1], max_ms=max(samples))
        print(name, round(statistics.median(samples), 4), flush=True)


def queries(b, ctx, prefix):
    m = b.measure
    m(prefix+'layers', ctx.layers, lambda rows: len(rows) == 18)
    m(prefix+'stackup', ctx.stackup, lambda rows: len(rows) == 7)
    m(prefix+'nets.iter', lambda: list(ctx.nets.iter('HDMI_TX_')), lambda rows: len(rows) >= 6)
    m(prefix+'nets.list', ctx.nets.list)
    net = m(prefix+'nets.one', lambda: ctx.nets.one('VCC_IO'), lambda n: n.name == 'VCC_IO')
    items = m(prefix+'nets.members', lambda: list(ctx.nets.members(net.id)),
              lambda rows: len(rows) == net.member_count and len(rows) > 100)
    a, c = [o for o in items if o.type == 'line_stroke' and o.layer == 'TOP'][:2]
    m(prefix+'centerline_distance', lambda: ctx.centerline_distance(a, c),
      lambda d: math.isclose(d.value_mm, math.dist(d.a_mm, d.b_mm), abs_tol=1e-9))
    components = m(prefix+'components', lambda: list(ctx.components()))
    part = next(p for p in components if list(ctx.pins(p.id)))
    m(prefix+'pins', lambda: list(ctx.pins(part.id)))
    m(prefix+'drills', lambda: list(ctx.drills()), lambda rows: len(rows) > 100)


def geometry(b, ctx):
    m = b.measure
    lines = [o for o in ctx.nets.members(ctx.nets.one("VCC_IO").id) if o.type == "line_stroke" and o.layer == "TOP"]
    first = time.perf_counter_ns()
    with ctx.copper("TOP", net="VCC_IO") as region:
        b.record("offline.copper.cold", [(time.perf_counter_ns()-first)/1e6])
        if region.count <= 1:
            raise AssertionError("Expected multiple copper islands")
    m("offline.copper", lambda: ctx.copper("TOP", net="DDR_D0"), lambda x: x.count > 0,
      cleanup=lambda x: x.close())
    m("offline.copper_distance", lambda: ctx.copper_distance(lines[0], lines[-1]), lambda x: x.value_mm > 0)
    m("offline.box", lambda: ctx.box(0, 0, 4, 4), lambda r: r.area_mm2 == 16, cleanup=lambda r: r.close())
    with ctx.box(0, 0, 4, 4) as a, ctx.box(2, 2, 6, 6) as c:
        for op, area in [("union", 28), ("intersection", 4), ("difference", 12), ("xor", 24), ("offset", 36)]:
            m("Region."+op, lambda: getattr(a, op)(1 if op == "offset" else c),
              lambda r: r.area_mm2 == area, cleanup=lambda r: r.close())
        m("Region.distance", lambda: a.distance(c), lambda d: d.value_mm == 0)
        m("Region.polygons", lambda: list(a.polygons()), lambda rows: len(rows[0].hull) == 4)
    samples = []
    for _ in range(b.repeats):
        r = ctx.box(0, 0, 1, 1)
        start = time.perf_counter_ns()
        r.close()
        samples.append((time.perf_counter_ns()-start)/1e6)
    b.record("Region.close", samples)


def jobs(b, board):
    samples = {k: [] for k in ("Board.submit_dfm", "Job.status", "Job.cancel", "Job.wait")}
    for _ in range(4):
        start = time.perf_counter_ns()
        job = board.submit_dfm(RULES)
        submit = time.perf_counter_ns()
        status = job.status()
        progress = time.perf_counter_ns()
        cancel = job.cancel()
        end = time.perf_counter_ns()
        report = job.wait(60)
        assert not report.passed and status.state and cancel.state
        samples["Board.submit_dfm"].append((submit-start)/1e6)
        samples["Job.status"].append((progress-submit)/1e6)
        samples["Job.cancel"].append((end-progress)/1e6)
        job = board.submit_dfm(RULES)
        while job.status().state == "running":
            time.sleep(.005)
        start = time.perf_counter_ns()
        report = job.wait(60)
        samples["Job.wait"].append((time.perf_counter_ns()-start)/1e6)
        assert report.complete
    for name, times in samples.items():
        b.record(name, times[1:])


def offline(b, folder):
    m = b.measure
    m('Engine', ed.Engine, cleanup=lambda e: e.__exit__(None, None, None), repeats=3)
    with ed.Engine() as engine:
        times = []
        for _ in range(4):
            start = time.perf_counter_ns()
            board = engine.open_odb(SAMPLE)
            split = time.perf_counter_ns()
            board.close()
            end = time.perf_counter_ns()
            times.append(((split-start)/1e6, (end-split)/1e6))
        b.record('Engine.open_odb', [t[0] for t in times[1:]])
        b.record('Board.close', [t[1] for t in times[1:]])
        with engine.open_odb(SAMPLE) as board:
            ctx = m('Board.bind', board.bind, lambda x: x.step.lower() == 'pcb')
            queries(b, ctx, 'offline.')
            geometry(b, ctx)
            jobs(b, board)
            result = m('Board.run_dfm', lambda: board.run_dfm(RULES), lambda r: r.complete, repeats=5)
            path = folder / 'bench.json'
            m('Report.export', lambda: result.export(path), lambda _: json.loads(path.read_bytes()) == result.data,
              cleanup=lambda _: path.unlink(), repeats=5)
            for field in ('complete', 'passed'):
                m('Report.'+field, lambda: getattr(result, field), lambda v: type(v) is bool)


def verify_coverage(results):
    """Fail on any new public SDK method without a corresponding measurement."""
    expected = {"Engine", "connect", "instances"}
    for cls in (ed.Engine, ed.Board, ed.Context, ed.Application, Networks, ed.Report, ed.Region, ed.Job):
        for name, method in vars(cls).items():
            if name.startswith("_") or not (callable(method) or isinstance(method, property)):
                continue
            if cls is ed.Context:
                prefix = "desktop" if name in {"selection", "locate", "highlight", "clear_highlight", "publish",
                                               "preview_width", "commit", "undo", "redo"} else "offline"
            else:
                prefix = "offline.nets" if cls is Networks else cls.__name__
            expected.add(prefix+"."+name)
    missing = expected.difference(results)
    if missing:
        raise AssertionError(f"Missing SDK benchmarks: {sorted(missing)}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', required=True, type=Path)
    parser.add_argument('--repeats', type=int, default=30)
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error('repeats must be positive')
    b = Bench(args.repeats)
    with tempfile.TemporaryDirectory() as tmp:
        offline(b, Path(tmp))
        if os.getenv("EASYDRC_TEST_GUI"):
            commands(b, SAMPLE, RULES, Path(tmp))
            verify_coverage(b.results)
    data = dict(platform=platform.platform(), python=platform.python_version(), cpu=platform.processor(),
                board=SAMPLE.name, results=b.results)
    args.out.write_text(json.dumps(data, indent=2), encoding='utf-8')


if __name__ == '__main__':
    main()
