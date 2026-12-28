from contextlib import AbstractContextManager
from dataclasses import dataclass
import json
import time
import math
from pathlib import Path
from typing import Iterable, Iterator
from .geometry import Distance, Region

from . import easydrc_ipc_pb2 as pb
from .models import Layer, Net, Object, Slice, optional, read_object
from .transport import Connection, EasyDrcError


@dataclass(frozen=True, slots=True)
class Project:
    id: str
    name: str
    revision: int
    step: str
    active: bool
    dirty: bool
    steps: tuple[str, ...]
    unknown_records: int

    @classmethod
    def _read(cls, p):
        return cls(p.id, p.name, p.revision, p.step, p.active, p.dirty, tuple(p.steps), p.unknown_records)


@dataclass(frozen=True)
class Report:
    data: dict
    notice: str

    @classmethod
    def _read(cls, report):
        return cls(json.loads(report.json), report.notice)

    @property
    def complete(self) -> bool:
        return self.data["complete"]

    @property
    def passed(self) -> bool:
        return self.data["passed"]

    def export(self, path: str | Path):
        """Create a new JSON report. Existing files are never overwritten."""
        raw = json.dumps(self.data, ensure_ascii=False, separators=(",", ":"), allow_nan=False)
        with Path(path).open("x", encoding="utf-8") as f:
            f.write(raw)


@dataclass(frozen=True, slots=True)
class Finding:
    target_id: str
    metric: str
    value: float
    unit: str


@dataclass(frozen=True, slots=True)
class Receipt:
    id: str
    revision: int
    previous_width_mm: float


@dataclass(frozen=True, slots=True)
class Progress:
    state: str
    stage: str
    done: int
    total: int
    error: str


class Job:
    def __init__(self, connection: Connection, job_id: str):
        self._connection = connection
        self.id = job_id

    def _call(self, op):
        return self._connection.call("job", job=pb.JobRequest(id=self.id, op=op))

    def _progress(self, op):
        r = self._call(op)
        return Progress(r.state, r.stage, r.done, r.total, r.error)

    def status(self) -> Progress:
        return self._progress(pb.JobRequest.STATUS)

    def cancel(self) -> Progress:
        return self._progress(pb.JobRequest.CANCEL)

    def wait(self, timeout: float | None = None) -> Report:
        """Return the final report, including cancelled and blocked reports."""
        if timeout is not None and (not math.isfinite(timeout) or timeout < 0):
            raise ValueError("Expected a finite nonnegative timeout")
        deadline = None if timeout is None else time.monotonic() + timeout
        while self.status().state in ("running", "cancelling"):
            delay = 0.025 if deadline is None else min(0.025, deadline - time.monotonic())
            if delay <= 0:
                raise TimeoutError("DFM job still running")
            time.sleep(delay)
        return Report._read(self._call(pb.JobRequest.RESULT).report)


class Networks:
    def __init__(self, context: "Context"):
        self._ctx = context

    def iter(self, prefix: str = "", page_size: int = 256) -> Iterator[Net]:
        for page in self._ctx._pages(pb.Query.NETS, prefix=prefix, page_size=page_size):
            for n in page.nets:
                yield Net(n.id, n.name, n.complete, n.member_count)

    def list(self, prefix: str = "") -> list[Net]:
        return list(self.iter(prefix))

    def one(self, name: str) -> Net:
        matches = [n for n in self.iter(prefix=name) if n.name == name]
        if len(matches) != 1:
            code = "AMBIGUOUS_TARGET" if matches else "OBJECT_NOT_FOUND"
            raise EasyDrcError(code, f"Expected one net named {name!r}, got {len(matches)}")
        return matches[0]

    def members(self, net_id: str, page_size: int = 256) -> Iterator[Object]:
        return self._ctx._objects(pb.Query.MEMBERS, net_id, page_size)


class Context(AbstractContextManager):
    """One pinned Step and revision. Binding again on the same connection expires it."""
    def __init__(self, connection: Connection, project_id: str, step: str, capture_selection: bool):
        bound = connection.call("context", bind=pb.Bind(project_id=project_id, step=step,
                                                       capture_selection=capture_selection))
        self._connection = connection
        self._id = bound.id
        self.project_id = bound.project_id
        self.step = bound.step
        self.revision = bound.revision
        self.has_instances = bound.has_instances
        self.nets = Networks(self)

    def __exit__(self, *args):
        self._id = ""

    def _pages(self, kind, *, parent_id="", prefix="", page_size=256):
        if not 1 <= page_size <= 2048:
            raise ValueError("page_size must be 1..2048")
        offset = 0
        while True:
            if not self._id:
                raise EasyDrcError("CONTEXT_EXPIRED", "Context already released")
            page = self._connection.call("page", query=pb.Query(
                context_id=self._id, kind=kind, prefix=prefix, parent_id=parent_id,
                limit=page_size, offset=offset))
            yield page
            if not page.HasField("next_offset"):
                break
            if page.next_offset <= offset:
                raise EasyDrcError("PROTOCOL_ERROR", "Invalid page offset")
            offset = page.next_offset

    def _objects(self, kind, parent_id="", page_size=256) -> Iterator[Object]:
        for page in self._pages(kind, parent_id=parent_id, page_size=page_size):
            for item in page.objects:
                yield read_object(item)

    def layers(self) -> list[Layer]:
        layers = [Layer(l.id, l.name, l.type, l.row, l.negative)
                  for page in self._pages(pb.Query.LAYERS) for l in page.layers]
        return sorted(layers, key=lambda l: l.row)

    def stackup(self) -> list[Slice]:
        return [Slice(s.name, s.type, s.row, optional(s, "thickness_mm"),
                      optional(s, "top_z_mm"), optional(s, "bottom_z_mm"))
                for page in self._pages(pb.Query.STACKUP) for s in page.stackup]

    def components(self, page_size: int = 256) -> Iterator[Object]:
        return self._objects(pb.Query.COMPONENTS, page_size=page_size)

    def pins(self, component_id: str, page_size: int = 256) -> Iterator[Object]:
        return self._objects(pb.Query.PINS, component_id, page_size)

    def drills(self, page_size: int = 256) -> Iterator[Object]:
        return self._objects(pb.Query.DRILLS, page_size=page_size)

    def selection(self) -> list[Object]:
        return list(self._objects(pb.Query.SELECTION))

    def centerline_distance(self, a: Object, b: Object) -> Distance:
        """Distance between two same-layer straight centerlines, excluding stroke widths."""
        measure = pb.Measure(context_id=self._id, a=a.id, b=b.id)
        d = self._connection.call("distance", measure=measure)
        return Distance._read(d)

    def _geometry(self, op, **kwargs):
        return self._connection.call("geometry", geometry=pb.Geometry(context_id=self._id, op=op, **kwargs))

    def box(self, left: float, bottom: float, right: float, top: float) -> Region:
        return Region(self, self._geometry(pb.Geometry.BOX, box_mm=[left, bottom, right, top]))

    def copper(self, layer: str, *, net: str = "", objects: Iterable[Object] | None = None,
               subtract_drills: bool = False) -> Region:
        ids = [] if objects is None else [obj.id for obj in objects]
        if objects is not None and not ids:
            raise ValueError("Empty object filter")
        return Region(self, self._geometry(pb.Geometry.COPPER, layer=layer, net=net,
                                           object_ids=ids, subtract_drills=subtract_drills))

    def copper_distance(self, a: Object, b: Object) -> Distance:
        if not a.layer or a.layer != b.layer:
            raise EasyDrcError("UNSUPPORTED_SCOPE", "Expected same-layer copper objects")
        with self.copper(a.layer, objects=[a]) as x, self.copper(b.layer, objects=[b]) as y:
            return x.distance(y)

    def _control(self, op, **kwargs):
        r = self._connection.call("receipt", desktop=pb.Action(context_id=self._id, op=op, **kwargs))
        return Receipt(r.id, r.revision, r.previous_width_mm)

    def locate(self, target: Object | Net) -> Receipt:
        return self._control(pb.Action.LOCATE, object_id=target.id)

    def highlight(self, target: Object | Net) -> Receipt:
        return self._control(pb.Action.HIGHLIGHT, object_id=target.id)

    def clear_highlight(self) -> Receipt:
        return self._control(pb.Action.CLEAR)

    def publish(self, title: str, findings: Iterable[Finding]) -> Receipt:
        rows = [pb.Finding(target_id=f.target_id, metric=f.metric, value=f.value, unit=f.unit) for f in findings]
        return self._control(pb.Action.PUBLISH, title=title, findings=rows)

    def preview_width(self, line: Object, width_mm: float) -> Receipt:
        return self._control(pb.Action.PREVIEW_WIDTH, object_id=line.id, width_mm=width_mm)

    def commit(self, preview: Receipt) -> Receipt:
        return self._control(pb.Action.COMMIT, preview_id=preview.id)

    def undo(self) -> Receipt:
        return self._control(pb.Action.UNDO)

    def redo(self) -> Receipt:
        return self._control(pb.Action.REDO)


class Board(AbstractContextManager):
    def __init__(self, connection: Connection, project: Project):
        self._connection = connection
        self.project = project
        self._closed = False

    def __exit__(self, *args):
        self.close()

    def close(self):
        if not self._closed:
            self._closed = True
            if not self._connection.writer.closed:
                self._connection.call("closed", close=pb.Empty())

    def bind(self, step: str = "") -> Context:
        return Context(self._connection, self.project.id, step, False)

    def _check(self, group_file: str | Path):
        return pb.Check(project_id=self.project.id, group_json=Path(group_file).read_bytes())

    def run_dfm(self, group_file: str | Path) -> Report:
        """Run a GUI-exported rule group at its own declared scope, across Steps if required."""
        return Report._read(self._connection.call("report", check=self._check(group_file)))

    def submit_dfm(self, group_file: str | Path) -> Job:
        request = pb.JobRequest(op=pb.JobRequest.START, check=self._check(group_file))
        r = self._connection.call("job", job=request)
        return Job(self._connection, r.id)


class Engine(AbstractContextManager):
    def __init__(self, executable: str | Path | None = None):
        self._connection = Connection.offline(executable)

    def open_odb(self, path: str | Path) -> Board:
        reply = self._connection.call("projects", open=pb.Open(path=str(Path(path).resolve())))
        return Board(self._connection, Project._read(reply.items[0]))

    def __exit__(self, *args):
        self._connection.close()


class Application(AbstractContextManager):
    def __init__(self, instance_id: str):
        self._connection = Connection.desktop(instance_id)

    def projects(self) -> list[Project]:
        return [Project._read(p) for p in self._connection.call("projects", projects=pb.Empty()).items]

    def bind(self, project_id: str, step: str = "", *, capture_selection=False) -> Context:
        if not project_id:
            raise ValueError("Use bind_active() to bind the active project")
        return Context(self._connection, project_id, step, capture_selection)

    def bind_active(self, *, capture_selection=False) -> Context:
        return Context(self._connection, "", "", capture_selection)

    def __exit__(self, *args):
        self._connection.close()


def connect(instance_id: str) -> Application:
    return Application(instance_id)
