import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

import easydrc as ed
from test_sdk import SAMPLE, SDK, CLI

RULES = SDK / "examples/drill.json"
LONG_RULES = SDK / "examples/clearance.json"


def tracks(ctx):
    return [o for o in ctx.nets.members(ctx.nets.one("VCC_IO").id)
            if o.type == "line_stroke" and o.layer == "TOP"]


class RegionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        engine = cls.enterClassContext(ed.Engine(CLI))
        cls.board = cls.enterClassContext(engine.open_odb(SAMPLE))

    def setUp(self):
        self.ctx = self.board.bind()

    def test_boolean_offset_and_clearance(self):
        a = self.ctx.box(0, 0, 4, 4)
        b = self.ctx.box(2, 2, 6, 6)
        self.assertEqual(a.union(b).area_mm2, 28)
        self.assertEqual(a.intersection(b).area_mm2, 4)
        self.assertEqual(a.difference(b).area_mm2, 12)
        self.assertEqual(a.xor(b).area_mm2, 24)
        self.assertEqual(a.offset(1).area_mm2, 36)
        self.assertEqual(a.distance(b).value_mm, 0)
        inside = a.offset(-1)
        self.assertEqual(a.distance(inside).value_mm, 0)
        ring = a.difference(inside)
        p, = ring.polygons()
        self.assertEqual(len(p.hull), 4)
        self.assertEqual(len(p.holes), 1)
        self.assertEqual(len(p.holes[0]), 4)
        self.assertAlmostEqual(ring.distance(inside.offset(-.25)).value_mm, .25)
        self.assertEqual(a.distance(self.ctx.box(4, 1, 5, 2)).value_mm, 0)
        outside = self.ctx.box(7, 8, 10, 10)
        d = a.distance(outside)
        self.assertEqual(d.value_mm, 5)
        self.assertAlmostEqual(math.dist(d.a_mm, d.b_mm), 5)
        with self.assertRaisesRegex(ed.EasyDrcError, "EMPTY_REGION"):
            a.difference(a).distance(a)

    def test_invalid_and_expiry(self):
        c = self.ctx
        for x in [0, -1, math.nan, math.inf, 1e10]:
            with self.assertRaisesRegex(ed.EasyDrcError, "INVALID_ARGUMENT"):
                c.box(0, 0, x, 1)
        with self.assertRaises(ValueError):
            c.copper("TOP", objects=[])
        with self.assertRaisesRegex(ed.EasyDrcError, "INVALID_ARGUMENT"):
            c.copper("missing")
        with self.assertRaisesRegex(ed.EasyDrcError, "OBJECT_NOT_FOUND"):
            c.copper("TOP", net="missing")
        r = c.box(0, 0, 2, 2)
        r.close()
        r.close()
        with self.assertRaisesRegex(ed.EasyDrcError, "REGION_EXPIRED"):
            list(r.polygons())
        old = c.box(0, 0, 2, 2)
        other = self.board.bind().box(0, 0, 2, 2)
        with self.assertRaisesRegex(ed.EasyDrcError, "CONTEXT_EXPIRED"):
            old.distance(other)
        with self.assertRaisesRegex(ed.EasyDrcError, "CONTEXT_EXPIRED"):
            old.offset(1)

    def test_real_material(self):
        c = self.ctx
        lines = tracks(c)
        a, b = lines[0], lines[-1]
        self.assertGreater(a.width_mm, 0)
        center = c.centerline_distance(a, b)
        d = c.copper_distance(a, b)
        self.assertAlmostEqual(d.value_mm, math.dist(d.a_mm, d.b_mm))
        self.assertAlmostEqual(center.value_mm - (a.width_mm + b.width_mm) / 2, d.value_mm, delta=.00006)
        self.assertEqual(c.copper_distance(a, a).value_mm, 0)
        power = c.copper("TOP", net="VCC_IO")
        drilled = c.copper("TOP", net="VCC_IO", subtract_drills=True)
        self.assertGreater(power.area_mm2, drilled.area_mm2)
        self.assertGreater(drilled.area_mm2, 0)
        self.assertEqual(power.count, len(list(power.polygons())))
        self.assertLess(c.copper("TOP", objects=[a]).area_mm2, power.area_mm2)

    def test_jobs(self):
        with self.assertRaisesRegex(ed.EasyDrcError, "INVALID_GROUP"):
            self.board.submit_dfm(SDK / "examples/geometry.json")
        job = self.board.submit_dfm(RULES)
        result = job.wait(timeout=60)
        self.assertTrue(result.complete)
        self.assertFalse(result.passed)
        self.assertEqual(job.cancel().state, "completed")
        other = self.board.submit_dfm(LONG_RULES)
        for _ in range(200):
            progress = other.status()
            if progress.stage:
                break
            time.sleep(.005)
        self.assertTrue(progress.stage)
        self.assertLessEqual(progress.done, progress.total)
        other.cancel()
        self.assertFalse(other.wait(60).complete)
        self.assertEqual(other.status().state, "cancelled")
        with self.assertRaisesRegex(ed.EasyDrcError, "JOB_NOT_FOUND"):
            job.status()

    def test_job_busy_timeout_and_close(self):
        with ed.Engine(CLI) as engine:
            with engine.open_odb(SAMPLE) as board:
                job = board.submit_dfm(LONG_RULES)
                with self.assertRaises(ValueError):
                    job.wait(math.nan)
                with self.assertRaises(TimeoutError):
                    job.wait(0)
                with self.assertRaisesRegex(ed.EasyDrcError, "BUSY"):
                    board.submit_dfm(RULES)
            with self.assertRaisesRegex(ed.EasyDrcError, "JOB_NOT_FOUND"):
                job.status()


class CliTests(unittest.TestCase):
    def invoke(self, *args, stdin="", code=0):
        result = subprocess.run([CLI, *args], input=stdin, text=True, encoding="utf-8",
                                capture_output=True, timeout=90, env=dict(os.environ, EASYDRC_PYTHON=sys.executable))
        self.assertEqual(result.returncode, code, result.stderr)
        return result

    def test_commands(self):
        bad = self.invoke("net", code=2)
        self.assertEqual(json.loads(bad.stderr)["error"]["code"], "INVALID_ARGUMENT")
        self.assertEqual(json.loads(self.invoke("net", "--input", SAMPLE, "--net", "VCC_IO").stdout)["name"], "VCC_IO")
        rows = json.loads(self.invoke("batch", "--input", SAMPLE, SDK / "examples/geometry.json").stdout)
        self.assertGreaterEqual(rows[1]["value_mm"], rows[2]["value_mm"])
        self.assertGreater(rows[4]["area_mm2"], rows[3]["area_mm2"])
        self.assertTrue(rows[-1][0]["hull"])
        report = self.invoke("check", "--input", SAMPLE, "--rules", RULES, code=1)
        self.assertFalse(json.loads(report.stdout)["data"]["passed"])

    def test_session_errors_do_not_close_session(self):
        commands = ['bad json', '{"op":"bad-op"}', '{"op":"info"}', '{"op":"box","box_mm":[0,0,1,1],"as":"a"}',
                    '{"op":"release","a":"$a"}', '{"op":"offset","a":"$a","delta_mm":1}']
        result = self.invoke("session", "--input", SAMPLE, stdin="\n".join(commands))
        rows = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertIn("error", rows[0])
        self.assertIn("error", rows[1])
        self.assertEqual(rows[2]["result"]["step"].lower(), "pcb")
        self.assertEqual(rows[3]["result"]["area_mm2"], 1)
        self.assertIsNone(rows[4]["result"])
        self.assertEqual(rows[5]["error"]["code"], "REGION_EXPIRED")

    def test_transient_regions_do_not_exhaust_session(self):
        commands = [{"op": "box", "box_mm": [0, 0, 2, 2], "as": "base"}]
        commands += [{"op": "offset", "a": "$base", "delta_mm": 1}] * 130
        commands += [{"op": "polygons", "a": "$base"}, {"op": "release", "a": "$base"}]
        result = self.invoke("session", "--input", SAMPLE, stdin="\n".join(map(json.dumps, commands)))
        rows = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertEqual(len(rows), len(commands))
        for row in rows[1:-2]:
            self.assertNotIn("error", row)
            self.assertEqual(row["result"]["area_mm2"], 16)
        self.assertEqual(len(rows[-2]["result"][0]["hull"]), 4)
        self.assertIsNone(rows[-1]["result"])

    def test_region_limit_preserves_reads_and_release(self):
        boxes = [{"op": "box", "box_mm": [0, 0, 1, 1], "as": f"r{i}"} for i in range(128)]
        commands = boxes + [{"op": "box", "box_mm": [0, 0, 1, 1]},
                            {"op": "distance", "a": "$r0", "b": "$r1"},
                            {"op": "polygons", "a": "$r0"}, {"op": "release", "a": "$r0"},
                            {"op": "box", "box_mm": [0, 0, 1, 1]}]
        result = self.invoke("session", "--input", SAMPLE, stdin="\n".join(map(json.dumps, commands)))
        rows = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertEqual(rows[128]["error"]["code"], "LIMIT_EXCEEDED")
        self.assertEqual(rows[129]["result"]["value_mm"], 0)
        self.assertEqual(len(rows[130]["result"]), 1)
        self.assertIsNone(rows[131]["result"])
        self.assertEqual(rows[132]["result"]["area_mm2"], 1)


@unittest.skipUnless(os.environ.get("EASYDRC_TEST_GUI"), "requires a desktop session")
class DesktopControlTests(unittest.TestCase):
    def exercise(self, flag):
        tmp = self.enterContext(tempfile.TemporaryDirectory())
        self.enterContext(patch.dict(os.environ, EASYDRC_IPC_DIR=tmp))
        shot = Path(tmp) / "desktop.png"
        if flag == "--ipc-control" and os.getenv("EASYDRC_TEST_SCREENSHOT"):
            shot = Path(os.environ["EASYDRC_TEST_SCREENSHOT"])
        gui = self.enterContext(subprocess.Popen([os.environ["EASYDRC_TEST_GUI"], flag, "--layer", "TOP",
                                                  "--screenshot", shot, SAMPLE]))
        self.addCleanup(lambda: gui.terminate() if gui.poll() is None else None)
        for _ in range(500):
            found = [i for i in ed.instances() if i.pid == gui.pid]
            if found or gui.poll() is not None:
                break
            time.sleep(.05)
        self.assertTrue(found)
        with ed.connect(found[0].id) as app:
            p, = app.projects()
            ctx = app.bind(p.id)
            a = tracks(ctx)[0]
            if flag == "--ipc":
                with self.assertRaisesRegex(ed.EasyDrcError, "ACCESS_DENIED"):
                    ctx.highlight(a)
            else:
                self.assertEqual(ctx.locate(a).revision, p.revision)
                ctx.highlight(ctx.nets.one("VCC_IO"))
                ctx.clear_highlight()
                self.assertEqual(ctx.box(0, 0, 1, 1).area_mm2, 1)
                with self.assertRaisesRegex(ed.EasyDrcError, "INVALID_ARGUMENT"):
                    ctx.publish("test", [ed.Finding(a.id, "Z", math.nan, "Ω")])
                with self.assertRaisesRegex(ed.EasyDrcError, "LIMIT_EXCEEDED"):
                    ctx.publish("test", [ed.Finding(a.id, "Z", 50, "Ω" * 65536)])
                ctx.publish("阻抗", [ed.Finding(a.id, "Z", 49.9, "Ω")])
                ctx.locate(a)
                if flag == "--ipc-control":
                    with self.assertRaisesRegex(ed.EasyDrcError, "ACCESS_DENIED"):
                        ctx.preview_width(a, .21)
                else:
                    stale = ctx.preview_width(a, .22)
                    preview = ctx.preview_width(a, .21)
                    with self.assertRaisesRegex(ed.EasyDrcError, "PREVIEW_EXPIRED"):
                        ctx.commit(stale)
                    self.assertEqual(preview.previous_width_mm, a.width_mm)
                    self.assertEqual(preview.revision, p.revision)
                    self.assertGreater(ctx.commit(preview).revision, p.revision)
                    with self.assertRaisesRegex(ed.EasyDrcError, "REVISION_CONFLICT"):
                        ctx.undo()
                    ctx = app.bind_active()
                    self.assertEqual(tracks(ctx)[0].width_mm, .21)
                    ctx.undo()
                    ctx = app.bind_active()
                    self.assertEqual(tracks(ctx)[0].width_mm, a.width_mm)
                    ctx.redo()
                    self.assertEqual(tracks(app.bind_active())[0].width_mm, .21)
        self.assertEqual(gui.wait(timeout=30), 0)
        self.assertTrue(shot.exists())

    def test_read_only(self):
        self.exercise("--ipc")

    def test_control(self):
        self.exercise("--ipc-control")

    def test_edit(self):
        self.exercise("--ipc-edit")
