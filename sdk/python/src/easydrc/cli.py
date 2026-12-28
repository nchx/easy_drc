"""JSON commands over a single SDK binding. No eval, shell or arbitrary attribute access."""
import argparse
from contextlib import ExitStack
from dataclasses import fields, is_dataclass
from itertools import islice
import json
from pathlib import Path
import re
import sys

from . import (EasyDrcError, Engine, Finding, Job, Net, Object, Receipt, Region, Report,
               connect, instances)


def encode(value):
    if isinstance(value, Region):
        return dict(layer=value.layer, area_mm2=value.area_mm2, count=value.count)
    if isinstance(value, Job):
        return dict(id=value.id)
    if is_dataclass(value):
        # Let json traverse report data and polygon coordinates without a deep copy.
        return {field.name: getattr(value, field.name) for field in fields(value)}
    raise TypeError("Unknown response type")


def dump(value):
    return json.dumps(value, default=encode, allow_nan=False, ensure_ascii=False, separators=(",", ":"))


def write(value):
    print(dump(value), flush=True)


def failure(exc):
    code = exc.code if isinstance(exc, EasyDrcError) else type(exc).__name__
    return {"error": {"code": code, "message": str(exc)}}


def exit_status(result):
    if isinstance(result, Report):
        if result.data["state"] == "取消":
            return 3
        if not result.complete:
            return 4
        return 0 if result.passed else 1
    return 0


def parse_bool(value):
    if type(value) is bool:
        return value
    if value in ("true", "false"):
        return value == "true"
    raise ValueError("Use true or false")


# A trailing '?' marks optional arguments. All geometry dimensions are mm.
COMMANDS = {
    "instances": "", "projects": "", "info": "", "bind": "step? capture?",
    "layers": "", "stackup": "", "nets": "prefix? limit? offset?", "net": "net",
    "members": "net layer? kind? limit? offset?", "components": "limit? offset?",
    "pins": "component limit? offset?", "drills": "limit? offset?", "selection": "",
    "centerline-distance": "a b", "copper-distance": "a b", "net-distance": "layer a b subtract_drills?",
    "copper": "layer net? objects? subtract_drills?", "box": "box_mm",
    "union": "a b", "intersection": "a b", "difference": "a b", "xor": "a b",
    "offset": "a delta_mm", "distance": "a b", "polygons": "a limit? offset?", "release": "a",
    "check": "rules output?", "submit": "rules", "status": "job", "cancel": "job",
    "wait": "job timeout? output?", "locate": "target", "highlight": "target", "clear": "",
    "publish": "title findings", "preview-width": "target width_mm", "commit": "preview",
    "undo": "", "redo": "",
}
TYPES = {"box_mm": json.loads, "objects": json.loads, "findings": json.loads,
         "width_mm": float, "delta_mm": float, "timeout": float, "limit": int, "offset": int,
         "subtract_drills": parse_bool, "capture": parse_bool}
REF = re.compile(r"\$([a-zA-Z_]\w*)(?:\.(\d+))?")
ARGUMENTS = {op: {field.rstrip("?"): not field.endswith("?") for field in spec.split()}
             for op, spec in COMMANDS.items()}


def page(values, args):
    start = args.get("offset", 0)
    limit = args.get("limit")
    if start < 0 or limit is not None and limit < 1:
        raise ValueError("Expected offset >= 0 and limit >= 1")
    return list(islice(values, start, None if limit is None else start + limit))


class Session(ExitStack):
    def __init__(self, args):
        super().__init__()
        self.board = self.app = self.ctx = None
        self.saved = {}
        self.args = args

    def bind(self, **options):
        args = self.args
        step = options.get("step", args.step)
        capture = options.get("capture", args.capture_selection)
        if self.app:
            project = args.project
            if not project and step:
                project = next((p.id for p in self.app.projects() if p.active), "")
                if not project:
                    raise ValueError("No active project")
            ctx = (self.app.bind(project, step, capture_selection=capture) if project
                   else self.app.bind_active(capture_selection=capture))
        elif self.board and not capture:
            ctx = self.board.bind(step)
        else:
            raise ValueError("Supply --input or --instance. Selection needs a desktop instance")
        self.ctx = ctx
        self.saved = {k: v for k, v in self.saved.items() if isinstance(v, Job)}
        return self.info()

    def info(self):
        ctx = self.ctx
        return dict(project_id=ctx.project_id, revision=ctx.revision, step=ctx.step, has_instances=ctx.has_instances)

    def ref(self, key, expected):
        if isinstance(key, str) and not key.startswith("$") and expected == (Net, Object):
            return self.ctx.nets.one(key)
        match = REF.fullmatch(key) if isinstance(key, str) else None
        if not match or match[1] not in self.saved:
            raise ValueError(f"Expected a saved reference such as $name or $name.0, got {key!r}")
        value = self.saved[match[1]]
        if match[2] is not None:
            if not isinstance(value, list) or int(match[2]) >= len(value):
                raise ValueError("Invalid list reference")
            value = value[int(match[2])]
        if not isinstance(value, expected):
            raise ValueError(f"Wrong object type for {key}")
        return value

    def run(self, command):
        if not isinstance(command, dict):
            raise ValueError("Expected a JSON object")
        args = dict(command)
        op = args.pop("op", None)
        name = args.pop("as", None)
        if name is not None and (not isinstance(name, str) or not re.fullmatch(r"[a-zA-Z_]\w*", name)
                                 or name in self.saved):
            raise ValueError("Choose a unique reference name")
        if not isinstance(op, str) or op not in ARGUMENTS:
            raise ValueError(f"Unknown command {op!r}")
        spec = ARGUMENTS[op]
        for field, required in spec.items():
            if required and field not in args:
                raise ValueError(f"Missing {field}")
        for key, value in args.items():
            if key not in spec:
                raise ValueError(f"Unexpected argument {key}")
            kind = TYPES.get(key, str)
            if kind is json.loads:
                valid = isinstance(value, list)
            elif kind is parse_bool:
                valid = type(value) is bool
            else:
                valid = type(value) is kind or (kind is float and type(value) is int)
            if not valid:
                raise ValueError(f"Invalid value for {key}")
        if op != "instances" and not (self.app or self.board):
            if self.args.instance:
                self.app = self.enter_context(connect(self.args.instance))
            elif self.args.input:
                # A failed open in an interactive session must not leave a worker running.
                with ExitStack() as opening:
                    engine = opening.enter_context(Engine())
                    self.board = opening.enter_context(engine.open_odb(self.args.input))
                    self.enter_context(opening.pop_all())
            else:
                raise ValueError("Supply --input or --instance")
        result = self.execute(op, args)
        if name is not None:
            self.saved[name] = result
        elif isinstance(result, Region):
            # Only named regions can be referenced again. Their summary is already local.
            with result:
                return encode(result)
        return result

    def execute(self, op, p):
        if op == "instances":
            return instances()
        if op == "projects":
            return self.app.projects() if self.app else [self.board.project]
        if op == "bind":
            return self.bind(**p)
        if op in ("check", "submit", "status", "cancel", "wait"):
            if not self.board:
                raise ValueError("DFM requires --input")
            if op == "submit":
                return self.board.submit_dfm(p["rules"])
            if op == "check":
                report = self.board.run_dfm(p["rules"])
            else:
                job = self.ref(p["job"], Job)
                if op == "status":
                    return job.status()
                if op == "cancel":
                    return job.cancel()
                report = job.wait(p.get("timeout"))
            if "output" in p:
                report.export(p["output"])
            return report
        if not self.ctx:
            self.bind()
        c = self.ctx
        if op == "info":
            return self.info()
        if op in ("layers", "stackup", "selection", "undo", "redo"):
            return getattr(c, op)()
        if op == "nets":
            return page(c.nets.iter(p.get("prefix", "")), p)
        if op == "net":
            return c.nets.one(p["net"])
        if op == "members":
            rows = c.nets.members(c.nets.one(p["net"]).id)
            return page((o for o in rows if ("kind" not in p or o.type == p["kind"])
                         and ("layer" not in p or o.layer == p["layer"])), p)
        if op in ("components", "drills"):
            return page(getattr(c, op)(), p)
        if op == "pins":
            name = p["component"]
            if name.startswith("$"):
                part = self.ref(name, Object)
            else:
                matches = [o for o in c.components() if o.name == name]
                if len(matches) != 1:
                    raise ValueError("Expected a unique component reference")
                part = matches[0]
            return page(c.pins(part.id), p)
        if op in ("centerline-distance", "copper-distance"):
            measure = c.copper_distance if op == "copper-distance" else c.centerline_distance
            return measure(self.ref(p["a"], Object), self.ref(p["b"], Object))
        if op == "net-distance":
            def copper(net):
                if not net:
                    raise ValueError("Net name cannot be empty")
                return c.copper(p["layer"], net=net, subtract_drills=p.get("subtract_drills", False))
            with copper(p["a"]) as a, copper(p["b"]) as b:
                return a.distance(b)
        if op == "copper":
            if "objects" in p:
                p["objects"] = [self.ref(k, Object) for k in p["objects"]]
            return c.copper(**p)
        if op == "box":
            return c.box(*p["box_mm"])
        if op == "polygons":
            return page(self.ref(p["a"], Region).polygons(), p)
        if op == "release":
            return self.ref(p["a"], Region).close()
        if op == "offset":
            return self.ref(p["a"], Region).offset(p["delta_mm"])
        if op in ("union", "intersection", "difference", "xor", "distance"):
            return getattr(self.ref(p["a"], Region), op)(self.ref(p["b"], Region))
        if op in ("locate", "highlight"):
            return getattr(c, op)(self.ref(p["target"], (Net, Object)))
        if op == "clear":
            return c.clear_highlight()
        if op == "publish":
            rows = []
            for row in p["findings"]:
                if not isinstance(row, dict):
                    raise ValueError("Expected a finding object")
                target = self.ref(row["target"], (Net, Object))
                rows.append(Finding(target.id, row["metric"], row["value"], row["unit"]))
            return c.publish(p["title"], rows)
        if op == "preview-width":
            return c.preview_width(self.ref(p["target"], Object), p["width_mm"])
        if op == "commit":
            return c.commit(self.ref(p["preview"], Receipt))
        raise ValueError(op)


ERRORS = (EasyDrcError, OSError, KeyError, TypeError, ValueError, OverflowError)


class Parser(argparse.ArgumentParser):
    def error(self, message):
        self.exit(2, dump({"error": {"code": "INVALID_ARGUMENT", "message": message}})+"\n")


def main():
    parser = Parser(prog="easydrc", description="EasyDRC JSON CLI. Use batch or session for saved references.",
                    epilog="Use COMMAND --help for arguments. Native IPC worker: easy_drc_cli serve --stdio")
    sub = parser.add_subparsers(dest="op", required=True)
    for op, spec in {**ARGUMENTS, "batch": {}, "session": {}}.items():
        description = None
        if op == "session":
            description = 'Read one JSON object per line, e.g. {"op":"net","net":"GND","as":"ground"}'
        elif op == "batch":
            description = 'Run a JSON array. Save values with "as" and reuse via "$name" or "$name.0".'
        elif op in {"union", "intersection", "difference", "xor", "offset", "distance", "polygons", "release",
                    "centerline-distance", "copper-distance", "status", "cancel", "wait", "submit",
                    "preview-width", "commit"}:
            description = "Requires batch or session for connection-scoped references."
        cmd = sub.add_parser(op, description=description)
        source = cmd.add_mutually_exclusive_group()
        source.add_argument("--input", help="ODB++ directory or archive")
        source.add_argument("--instance", help="desktop instance ID")
        cmd.add_argument("--project")
        cmd.add_argument("--step", default="")
        cmd.add_argument("--capture-selection", action="store_true")
        if op == "batch":
            cmd.add_argument("file", help="JSON command array, or - for stdin")
        for key, required in spec.items():
            if key == "step":
                continue
            cmd.add_argument("--"+key.replace("_", "-"), type=TYPES.get(key, str),
                             required=required, default=argparse.SUPPRESS)
    args = parser.parse_args()
    for stream in (sys.stdin, sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")
    try:
        if (args.project or args.capture_selection) and not args.instance:
            raise ValueError("Use --instance for desktop options")
        with Session(args) as session:
            if args.op == "session":
                for line in sys.stdin:
                    try:
                        write({"result": session.run(json.loads(line))})
                    except ERRORS as exc:
                        write(failure(exc))
                return 0
            if args.op == "batch":
                commands = json.load(sys.stdin) if args.file == "-" else json.loads(Path(args.file).read_bytes())
                if not isinstance(commands, list):
                    raise ValueError("Expected a JSON array")
                results = []
                status = 0
                for item in commands:
                    result = session.run(item)
                    results.append(result)
                    status = max(status, exit_status(result))
                write(results)
                return status
            if args.op == "submit":
                raise ValueError("Use batch or session to retain an asynchronous job")
            result = session.run({"op": args.op, **{k: v for k, v in vars(args).items() if k in ARGUMENTS[args.op]}})
            write(result)
            return exit_status(result)
    except ERRORS as exc:
        print(dump(failure(exc)), file=sys.stderr)
        return 4 if isinstance(exc, (OSError, EasyDrcError)) else 2
    except KeyboardInterrupt:
        return 3
