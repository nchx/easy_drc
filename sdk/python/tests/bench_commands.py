"""Serial end-to-end measurements for the CLI and desktop. Only use our own GUI PID."""
from collections import defaultdict
from contextlib import contextmanager
import json
import os
import subprocess
import sys
import time
from unittest.mock import patch

import easydrc as ed
from easydrc.cli import COMMANDS


@contextmanager
def desktop(folder, board):
    with patch.dict(os.environ, EASYDRC_IPC_DIR=str(folder)):
        gui = subprocess.Popen([os.environ["EASYDRC_TEST_GUI"], "--ipc-edit", "--layer", "TOP", board])
        try:
            for _ in range(600):
                match = next((i for i in ed.instances() if i.pid == gui.pid), None)
                if match:
                    yield match
                    return
                if gui.poll() is not None:
                    break
                time.sleep(.05)
            raise RuntimeError("Test GUI unavailable")
        finally:
            if gui.poll() is None:
                gui.terminate()
            gui.wait(timeout=30)


def desktop_sdk(b, instance):
    m = b.measure
    m("instances", ed.instances, lambda rows: instance in rows)
    m("connect", lambda: ed.connect(instance.id), cleanup=lambda a: a.__exit__(None, None, None), repeats=3)
    with ed.connect(instance.id) as app:
        project = m("Application.projects", app.projects, lambda rows: len(rows) == 1)[0]
        m("Application.bind", lambda: app.bind(project.id))
        ctx = m("Application.bind_active", lambda: app.bind_active(capture_selection=True))
        m("desktop.selection", ctx.selection, lambda rows: isinstance(rows, list))
        net = ctx.nets.one("VCC_IO")
        line = next(o for o in ctx.nets.members(net.id) if o.layer == "TOP" and o.type == "line_stroke")
        m("desktop.locate", lambda: ctx.locate(line))
        m("desktop.highlight", lambda: ctx.highlight(line))
        m("desktop.clear_highlight", ctx.clear_highlight)
        m("desktop.publish", lambda: ctx.publish("Z", [ed.Finding(line.id, "Z", 50, "Ω")]))
        samples = defaultdict(list)
        for _ in range(4):
            ctx = app.bind_active()
            net = ctx.nets.one("VCC_IO")
            line = next(o for o in ctx.nets.members(net.id) if o.layer == "TOP" and o.type == "line_stroke")
            start = time.perf_counter_ns()
            preview = ctx.preview_width(line, .211)
            end = time.perf_counter_ns()
            assert preview.previous_width_mm == line.width_mm
            samples["preview_width"].append((end-start)/1e6)
            for op in ("commit", "undo", "redo"):
                start = time.perf_counter_ns()
                receipt = ctx.commit(preview) if op == "commit" else getattr(ctx, op)()
                samples[op].append((time.perf_counter_ns()-start)/1e6)
                assert receipt.revision > ctx.revision
                ctx = app.bind_active()
            ctx.undo()
        for key, values in samples.items():
            b.record("desktop."+key, values[1:])


@contextmanager
def session(samples, *args):
    worker = subprocess.Popen([os.environ["EASYDRC_CLI"], "session", *args], text=True,
                              encoding="utf-8", stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              env=dict(os.environ, EASYDRC_PYTHON=sys.executable))
    try:
        def invoke(op, save=None, **p):
            data = {"op": op, **p}
            if save:
                data["as"] = save
            start = time.perf_counter_ns()
            worker.stdin.write(json.dumps(data)+"\n")
            worker.stdin.flush()
            raw = worker.stdout.readline()
            elapsed = (time.perf_counter_ns()-start)/1e6
            reply = json.loads(raw)
            if "error" in reply:
                raise AssertionError((op, reply))
            samples[op].append(elapsed)
            return reply["result"]
        yield invoke
    finally:
        worker.stdin.close()
        worker.stdout.close()
        if worker.wait(timeout=30):
            raise RuntimeError("CLI session failed")


def commands(b, board, rules, folder):
    samples = defaultdict(list)
    def expect(value, predicate):
        # Keep the check outside the timer and run the command even with python -O.
        if not predicate(value):
            raise AssertionError(f"Unexpected CLI result: {str(value)[:300]}")
        return value

    def launch(*args):
        return subprocess.run([os.environ["EASYDRC_CLI"], *args], input=b"", stdout=subprocess.PIPE,
                              timeout=60, check=True, env=dict(os.environ, EASYDRC_PYTHON=sys.executable)).stdout
    b.measure("cli.batch", lambda: launch("batch", "--input", board, rules.parent / "geometry.json"),
              lambda raw: len(json.loads(raw)) == 7, repeats=3)
    b.measure("cli.session", lambda: launch("session", "--input", board), lambda raw: not raw, repeats=3)
    with session(samples, "--input", board) as run:
        initial = run("info")
        for i in range(4):
            expect(run("bind"), lambda c: c == initial)
            expect(run("info"), lambda c: c == initial)
            expect(run("projects"), lambda rows: len(rows) == 1 and rows[0]["id"] == initial["project_id"])
            expect(run("layers"), lambda rows: len(rows) == 18)
            expect(run("stackup"), lambda rows: len(rows) == 7)
            expect(run("nets", prefix="HDMI"), lambda rows: rows and all(n["name"].startswith("HDMI") for n in rows))
            expect(run("net", net="VCC_IO"), lambda net: net["name"] == "VCC_IO" and net["member_count"] > 100)
            part, = run("components", "parts", limit=1)
            expect(run("pins", component="$parts.0"), lambda rows: all(p["component_id"] == part["id"] for p in rows))
            expect(run("drills", limit=10), lambda rows: len(rows) == 10)
            expect(run("members", "lines", net="VCC_IO", layer="TOP", kind="line_stroke", limit=2),
                   lambda rows: len(rows) == 2 and all(o["layer"] == "TOP" and o["type"] == "line_stroke" for o in rows))
            for op in ("centerline-distance", "copper-distance"):
                expect(run(op, a="$lines.0", b="$lines.1"), lambda d: d["value_mm"] >= 0)
            expect(run("net-distance", layer="TOP", a="DDR_D0", b="VCC_IO"), lambda d: d["value_mm"] >= 0)
            expect(run("copper", layer="TOP", net="DDR_D0"), lambda r: r["area_mm2"] > 0)
            expect(run("box", "a", box_mm=[0, 0, 4, 4]), lambda r: r["area_mm2"] == 16)
            expect(run("box", "b", box_mm=[2, 2, 6, 6]), lambda r: r["area_mm2"] == 16)
            for op, area in (("union", 28), ("intersection", 4), ("difference", 12), ("xor", 24)):
                expect(run(op, a="$a", b="$b"), lambda r: r["area_mm2"] == area)
            expect(run("distance", a="$a", b="$b"), lambda d: d["value_mm"] == 0)
            expect(run("offset", a="$a", delta_mm=1), lambda r: r["area_mm2"] == 36)
            expect(run("polygons", a="$a"), lambda rows: len(rows) == 1 and len(rows[0]["hull"]) == 4)
            expect(run("release", a="$a"), lambda result: result is None)
            expect(run("check", rules=str(rules)), lambda r: r["data"]["complete"] and not r["data"]["passed"])
            expect(run("submit", "job"+str(i), rules=str(rules)), lambda j: j["id"])
            job = "$job"+str(i)
            expect(run("status", job=job), lambda j: j["state"] in ("running", "completed"))
            expect(run("cancel", job=job), lambda j: j["state"] in ("cancelling", "completed"))
            expect(run("wait", job=job, timeout=60), lambda r: not r["data"]["passed"])
    with desktop(folder, board) as instance:
        desktop_sdk(b, instance)
        with session(samples, "--instance", instance.id, "--capture-selection") as run:
            for i in range(4):
                expect(run("instances"), lambda rows: any(row["id"] == instance.id for row in rows))
                revision = run("bind")["revision"]
                expect(run("selection"), lambda rows: isinstance(rows, list))
                line, = run("members", "lines", net="VCC_IO", layer="TOP", kind="line_stroke", limit=1)
                for op in ("locate", "highlight"):
                    expect(run(op, target="$lines.0"), lambda r: r["revision"] == revision)
                expect(run("clear"), lambda r: r["revision"] == revision)
                finding = dict(target="$lines.0", metric="Z", value=50, unit="Ω")
                expect(run("publish", title="Z", findings=[finding]), lambda r: r["revision"] == revision)
                expect(run("preview-width", "preview", target="$lines.0", width_mm=.22),
                       lambda r: r["previous_width_mm"] == line["width_mm"])
                expect(run("commit", preview="$preview"), lambda r: r["revision"] > revision)
                for op in ("undo", "redo", "undo"):
                    revision = run("bind")["revision"]
                    expect(run(op), lambda r: r["revision"] > revision)
    if set(COMMANDS) != set(samples):
        raise AssertionError(set(COMMANDS) ^ set(samples))
    for name, times in samples.items():
        b.record("cli."+name, times[1:])
