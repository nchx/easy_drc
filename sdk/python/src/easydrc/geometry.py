"""Materialized geometry stays in the service until release or rebind."""
from contextlib import AbstractContextManager
from dataclasses import dataclass
from typing import Iterator

from . import easydrc_ipc_pb2 as pb
from .transport import EasyDrcError

Ring = tuple[tuple[float, float], ...]


@dataclass(frozen=True, slots=True)
class Polygon:
    """Unclosed rings in Step coordinates (mm)."""
    hull: Ring
    holes: tuple[Ring, ...]


@dataclass(frozen=True, slots=True)
class Distance:
    value_mm: float
    a_mm: tuple[float, float]
    b_mm: tuple[float, float]

    @classmethod
    def _read(cls, d):
        return cls(d.value_mm, (d.ax_mm, d.ay_mm), (d.bx_mm, d.by_mm))


def _ring(ring):
    points = iter(ring.xy_dbu)
    return tuple((x / 500_000, y / 500_000) for x, y in zip(points, points))


class Region(AbstractContextManager):
    def __init__(self, context, result):
        self._ctx = context
        self._id = result.handle
        self.layer = result.layer
        self.area_mm2 = result.area_mm2
        self.count = result.count

    def _call(self, op, other=None, **kwargs):
        if not self._id:
            raise EasyDrcError("REGION_EXPIRED", "Region already released")
        if other is not None:
            if other._ctx is not self._ctx:
                raise EasyDrcError("CONTEXT_EXPIRED", "Regions require the same binding")
            kwargs["b"] = other._id
        return self._ctx._geometry(op, a=self._id, **kwargs)

    def union(self, other: "Region") -> "Region":
        return Region(self._ctx, self._call(pb.Geometry.UNION, other))

    def intersection(self, other: "Region") -> "Region":
        return Region(self._ctx, self._call(pb.Geometry.INTERSECTION, other))

    def difference(self, other: "Region") -> "Region":
        return Region(self._ctx, self._call(pb.Geometry.DIFFERENCE, other))

    def xor(self, other: "Region") -> "Region":
        return Region(self._ctx, self._call(pb.Geometry.XOR, other))

    def offset(self, delta_mm: float) -> "Region":
        return Region(self._ctx, self._call(pb.Geometry.OFFSET, delta_mm=delta_mm))

    def distance(self, other: "Region") -> Distance:
        return Distance._read(self._call(pb.Geometry.DISTANCE, other).distance)

    def polygons(self) -> Iterator[Polygon]:
        offset = 0
        while True:
            page = self._call(pb.Geometry.POLYGONS, offset=offset)
            for p in page.polygons:
                yield Polygon(_ring(p.hull), tuple(_ring(h) for h in p.holes))
            if not page.HasField("next_offset"):
                return
            if page.next_offset <= offset:
                raise EasyDrcError("PROTOCOL_ERROR", "Invalid polygon page")
            offset = page.next_offset

    def close(self):
        if self._id:
            try:
                self._call(pb.Geometry.RELEASE)
            except EasyDrcError as exc:
                if exc.code not in {"DOCUMENT_CLOSED", "CONTEXT_EXPIRED", "REVISION_CONFLICT", "CONNECTION_LOST"}:
                    raise
            self._id = ""

    def __exit__(self, *args):
        self.close()
