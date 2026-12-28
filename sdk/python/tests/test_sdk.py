"""Integration tests against real Release binaries, never attach to a user's existing GUI."""
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import time
import unittest
from unittest.mock import patch

import easydrc as ed
from easydrc import easydrc_ipc_pb2 as pb

ROOT = Path(__file__).resolve().parents[3]
SDK = ROOT / "sdk/python"
CLI = Path(os.environ.get("EASYDRC_CLI", ROOT / "build/msvc-release/src/automation/Release/easy_drc_cli.exe"))
SAMPLE = ROOT / "data/rk3368_v1_0"
SECOND = ROOT / "data/sailwind_nbiot-1"


class OfflineTests(unittest.TestCase):
    def setUp(self):
        self.engine = self.enterContext(ed.Engine(CLI))

    def test_pages_and_geometry(self):
        with self.engine.open_odb(SAMPLE) as board, board.bind("PCB") as ctx:
            self.assertEqual(ctx.step.lower(), "pcb")
            self.assertTrue(any(l.name == "TOP" for l in ctx.layers()))
            self.assertAlmostEqual(ctx.stackup()[0].thickness_mm, 0.03429)
            self.assertEqual(ctx.nets.list(), list(ctx.nets.iter(page_size=17)))
            power = ctx.nets.one("VCC_IO")
            members = list(ctx.nets.members(power.id, page_size=19))
            self.assertGreater(len(members), 100)
            self.assertEqual(len(members), power.member_count)
            self.assertEqual(members, list(ctx.nets.members(power.id, page_size=2048)))
            self.assertTrue(any(o.type == "pin" for o in members))
            pins = [p for p in members if p.type == "pin"]
            self.assertIn(pins[0].id, [p.id for p in ctx.pins(pins[0].component_id)])
            self.assertIn(pins[0].component_id, [c.id for c in ctx.components()])
            self.assertTrue(any(d.diameter_mm for d in ctx.drills()))
            lines = [m for m in members if m.type == "line_stroke"]
            a = lines[0]
            b = next(m for m in reversed(lines) if m.layer == a.layer and m.id != a.id)
            distance = ctx.centerline_distance(a, b)
            self.assertAlmostEqual(distance.value_mm, math.dist(distance.a_mm, distance.b_mm))
            self.assertAlmostEqual(distance.value_mm, ctx.centerline_distance(b, a).value_mm)
            self.assertEqual(ctx.centerline_distance(a, a).value_mm, 0)
            with self.assertRaisesRegex(ed.EasyDrcError, "OBJECT_NOT_FOUND"):
                ctx.centerline_distance(a, pins[0])
            with self.assertRaisesRegex(ed.EasyDrcError, "NO_SELECTION_SNAPSHOT"):
                ctx.selection()

    def test_lifetime(self):
        with self.assertRaisesRegex(ed.EasyDrcError, "INVALID_ARGUMENT"):
            self.engine.open_odb(SAMPLE / "nonexistent")
        with self.engine.open_odb(SAMPLE) as board:
            with self.assertRaisesRegex(ed.EasyDrcError, "BUSY"):
                self.engine.open_odb(SECOND)
            with self.assertRaisesRegex(ed.EasyDrcError, "STEP_NOT_FOUND"):
                board.bind("missing_step")
            old = board.bind()
            old_net = old.nets.one("VCC_IO")
            current = board.bind()
            with self.assertRaisesRegex(ed.EasyDrcError, "CONTEXT_EXPIRED"):
                old.layers()
            with self.assertRaisesRegex(ed.EasyDrcError, "OBJECT_NOT_FOUND"):
                list(current.nets.members(old_net.id))
            with self.assertRaises(ValueError):
                list(current.nets.iter(page_size=0))
        with self.engine.open_odb(SECOND) as other:
            self.assertNotEqual(other.project.id, board.project.id)
            self.assertTrue(other.bind().layers())
            with self.assertRaisesRegex(ed.EasyDrcError, "CONTEXT_EXPIRED"):
                current.layers()

    def test_report(self):
        with self.engine.open_odb(SAMPLE) as board, tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "检查报告.json"
            path.write_text("{}")
            with self.assertRaisesRegex(ed.EasyDrcError, "INVALID_GROUP"):
                board.run_dfm(path)
            result = board.run_dfm(SDK / "examples/drill.json")
            self.assertTrue(result.complete, result.data["diagnostics"])
            self.assertFalse(result.passed)
            self.assertEqual(result.data["dbu_nm"], 2)
            with self.assertRaises(FileExistsError):
                result.export(path)
            output = path.with_name("钻孔.json")
            result.export(output)
            self.assertEqual(json.loads(output.read_bytes()), result.data)

    def test_worker_loss(self):
        child = self.engine._connection.child
        child.kill()
        child.wait(timeout=10)
        with self.assertRaisesRegex(ed.EasyDrcError, "CONNECTION_LOST"):
            self.engine.open_odb(SAMPLE)


@unittest.skipUnless(os.environ.get("EASYDRC_TEST_GUI"), "set EASYDRC_TEST_GUI to the desktop executable")
class DesktopTests(unittest.TestCase):
    def test_private_desktop(self):
        with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, EASYDRC_IPC_DIR=tmp):
            shot = Path(tmp) / "ipc.png"
            with subprocess.Popen([os.environ["EASYDRC_TEST_GUI"], "--ipc", "--screenshot", shot, SAMPLE]) as gui:
                try:
                    for _ in range(400):
                        targets = [i for i in ed.instances() if i.pid == gui.pid]
                        if targets or gui.poll() is not None:
                            break
                        time.sleep(0.05)
                    self.assertEqual(len(targets), 1)
                    with ed.connect(targets[0].id) as app:
                        p, = app.projects()
                        self.assertTrue(p.active)
                        with app.bind_active(capture_selection=True) as ctx:
                            self.assertEqual(ctx.project_id, p.id)
                            self.assertEqual(ctx.selection(), [])
                            self.assertGreater(ctx.nets.one("VCC_IO").member_count, 100)
                        with self.assertRaisesRegex(ed.EasyDrcError, "ACCESS_DENIED"):
                            app._connection.call("closed", close=pb.Empty())
                        self.assertEqual(app.projects(), [p])
                    self.assertEqual(gui.wait(timeout=30), 0)
                    self.assertTrue(shot.exists())
                    self.assertEqual(ed.instances(), [])
                finally:
                    if gui.poll() is None:
                        gui.terminate()


if __name__ == "__main__":
    unittest.main()
