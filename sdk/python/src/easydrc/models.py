from dataclasses import dataclass


@dataclass(frozen=True, slots=True)
class Layer:
    id: str
    name: str
    type: str
    row: int
    negative: bool


@dataclass(frozen=True, slots=True)
class Slice:
    name: str
    type: str
    row: int
    thickness_mm: float | None
    top_z_mm: float | None
    bottom_z_mm: float | None


@dataclass(frozen=True, slots=True)
class Net:
    id: str
    name: str
    complete: bool
    member_count: int


@dataclass(frozen=True, slots=True)
class Object:
    """A read-only Step object summary, not an effective copper polygon."""
    id: str
    type: str
    layer: str
    name: str
    net: str | None
    position_mm: tuple[float, float] | None
    end_mm: tuple[float, float] | None
    center_mm: tuple[float, float] | None
    width_mm: float | None
    clockwise: bool | None
    diameter_mm: float | None
    start_layer: str
    end_layer: str
    conflict: bool
    via: bool
    negative: bool | None
    component_id: str
    plating: str
    span_confirmed: bool


def optional(item, field):
    return getattr(item, field) if item.HasField(field) else None


def read_object(item) -> Object:
    def point(field):
        p = optional(item, field)
        return None if p is None else (p.x / 500_000, p.y / 500_000)

    return Object(item.id, item.type, item.layer, item.name, optional(item, "net"),
                  point("position"), point("end"), point("center"), optional(item, "width_mm"),
                  optional(item, "clockwise"), optional(item, "diameter_mm"), item.start_layer,
                  item.end_layer, item.conflict, item.via, optional(item, "negative"),
                  item.component_id, item.plating, item.span_confirmed)
