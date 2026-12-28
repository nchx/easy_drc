from google.protobuf.internal import containers as _containers
from google.protobuf.internal import enum_type_wrapper as _enum_type_wrapper
from google.protobuf import descriptor as _descriptor
from google.protobuf import message as _message
from collections.abc import Iterable as _Iterable, Mapping as _Mapping
from typing import ClassVar as _ClassVar, Optional as _Optional, Union as _Union

DESCRIPTOR: _descriptor.FileDescriptor

class Empty(_message.Message):
    __slots__ = ()
    def __init__(self) -> None: ...

class Hello(_message.Message):
    __slots__ = ("major", "token")
    MAJOR_FIELD_NUMBER: _ClassVar[int]
    TOKEN_FIELD_NUMBER: _ClassVar[int]
    major: int
    token: str
    def __init__(self, major: _Optional[int] = ..., token: _Optional[str] = ...) -> None: ...

class Welcome(_message.Message):
    __slots__ = ("major", "desktop", "dbu_nm")
    MAJOR_FIELD_NUMBER: _ClassVar[int]
    DESKTOP_FIELD_NUMBER: _ClassVar[int]
    DBU_NM_FIELD_NUMBER: _ClassVar[int]
    major: int
    desktop: bool
    dbu_nm: int
    def __init__(self, major: _Optional[int] = ..., desktop: _Optional[bool] = ..., dbu_nm: _Optional[int] = ...) -> None: ...

class Open(_message.Message):
    __slots__ = ("path",)
    PATH_FIELD_NUMBER: _ClassVar[int]
    path: str
    def __init__(self, path: _Optional[str] = ...) -> None: ...

class Project(_message.Message):
    __slots__ = ("id", "name", "revision", "step", "active", "dirty", "steps", "unknown_records")
    ID_FIELD_NUMBER: _ClassVar[int]
    NAME_FIELD_NUMBER: _ClassVar[int]
    REVISION_FIELD_NUMBER: _ClassVar[int]
    STEP_FIELD_NUMBER: _ClassVar[int]
    ACTIVE_FIELD_NUMBER: _ClassVar[int]
    DIRTY_FIELD_NUMBER: _ClassVar[int]
    STEPS_FIELD_NUMBER: _ClassVar[int]
    UNKNOWN_RECORDS_FIELD_NUMBER: _ClassVar[int]
    id: str
    name: str
    revision: int
    step: str
    active: bool
    dirty: bool
    steps: _containers.RepeatedScalarFieldContainer[str]
    unknown_records: int
    def __init__(self, id: _Optional[str] = ..., name: _Optional[str] = ..., revision: _Optional[int] = ..., step: _Optional[str] = ..., active: _Optional[bool] = ..., dirty: _Optional[bool] = ..., steps: _Optional[_Iterable[str]] = ..., unknown_records: _Optional[int] = ...) -> None: ...

class Projects(_message.Message):
    __slots__ = ("items",)
    ITEMS_FIELD_NUMBER: _ClassVar[int]
    items: _containers.RepeatedCompositeFieldContainer[Project]
    def __init__(self, items: _Optional[_Iterable[_Union[Project, _Mapping]]] = ...) -> None: ...

class Bind(_message.Message):
    __slots__ = ("project_id", "step", "capture_selection")
    PROJECT_ID_FIELD_NUMBER: _ClassVar[int]
    STEP_FIELD_NUMBER: _ClassVar[int]
    CAPTURE_SELECTION_FIELD_NUMBER: _ClassVar[int]
    project_id: str
    step: str
    capture_selection: bool
    def __init__(self, project_id: _Optional[str] = ..., step: _Optional[str] = ..., capture_selection: _Optional[bool] = ...) -> None: ...

class Context(_message.Message):
    __slots__ = ("id", "project_id", "revision", "step", "has_instances")
    ID_FIELD_NUMBER: _ClassVar[int]
    PROJECT_ID_FIELD_NUMBER: _ClassVar[int]
    REVISION_FIELD_NUMBER: _ClassVar[int]
    STEP_FIELD_NUMBER: _ClassVar[int]
    HAS_INSTANCES_FIELD_NUMBER: _ClassVar[int]
    id: str
    project_id: str
    revision: int
    step: str
    has_instances: bool
    def __init__(self, id: _Optional[str] = ..., project_id: _Optional[str] = ..., revision: _Optional[int] = ..., step: _Optional[str] = ..., has_instances: _Optional[bool] = ...) -> None: ...

class Query(_message.Message):
    __slots__ = ("context_id", "kind", "parent_id", "prefix", "offset", "limit")
    class Kind(int, metaclass=_enum_type_wrapper.EnumTypeWrapper):
        __slots__ = ()
        UNKNOWN: _ClassVar[Query.Kind]
        LAYERS: _ClassVar[Query.Kind]
        STACKUP: _ClassVar[Query.Kind]
        NETS: _ClassVar[Query.Kind]
        MEMBERS: _ClassVar[Query.Kind]
        COMPONENTS: _ClassVar[Query.Kind]
        DRILLS: _ClassVar[Query.Kind]
        SELECTION: _ClassVar[Query.Kind]
        PINS: _ClassVar[Query.Kind]
    UNKNOWN: Query.Kind
    LAYERS: Query.Kind
    STACKUP: Query.Kind
    NETS: Query.Kind
    MEMBERS: Query.Kind
    COMPONENTS: Query.Kind
    DRILLS: Query.Kind
    SELECTION: Query.Kind
    PINS: Query.Kind
    CONTEXT_ID_FIELD_NUMBER: _ClassVar[int]
    KIND_FIELD_NUMBER: _ClassVar[int]
    PARENT_ID_FIELD_NUMBER: _ClassVar[int]
    PREFIX_FIELD_NUMBER: _ClassVar[int]
    OFFSET_FIELD_NUMBER: _ClassVar[int]
    LIMIT_FIELD_NUMBER: _ClassVar[int]
    context_id: str
    kind: Query.Kind
    parent_id: str
    prefix: str
    offset: int
    limit: int
    def __init__(self, context_id: _Optional[str] = ..., kind: _Optional[_Union[Query.Kind, str]] = ..., parent_id: _Optional[str] = ..., prefix: _Optional[str] = ..., offset: _Optional[int] = ..., limit: _Optional[int] = ...) -> None: ...

class Layer(_message.Message):
    __slots__ = ("id", "name", "type", "row", "negative")
    ID_FIELD_NUMBER: _ClassVar[int]
    NAME_FIELD_NUMBER: _ClassVar[int]
    TYPE_FIELD_NUMBER: _ClassVar[int]
    ROW_FIELD_NUMBER: _ClassVar[int]
    NEGATIVE_FIELD_NUMBER: _ClassVar[int]
    id: str
    name: str
    type: str
    row: int
    negative: bool
    def __init__(self, id: _Optional[str] = ..., name: _Optional[str] = ..., type: _Optional[str] = ..., row: _Optional[int] = ..., negative: _Optional[bool] = ...) -> None: ...

class Slice(_message.Message):
    __slots__ = ("name", "type", "row", "thickness_mm", "top_z_mm", "bottom_z_mm")
    NAME_FIELD_NUMBER: _ClassVar[int]
    TYPE_FIELD_NUMBER: _ClassVar[int]
    ROW_FIELD_NUMBER: _ClassVar[int]
    THICKNESS_MM_FIELD_NUMBER: _ClassVar[int]
    TOP_Z_MM_FIELD_NUMBER: _ClassVar[int]
    BOTTOM_Z_MM_FIELD_NUMBER: _ClassVar[int]
    name: str
    type: str
    row: int
    thickness_mm: float
    top_z_mm: float
    bottom_z_mm: float
    def __init__(self, name: _Optional[str] = ..., type: _Optional[str] = ..., row: _Optional[int] = ..., thickness_mm: _Optional[float] = ..., top_z_mm: _Optional[float] = ..., bottom_z_mm: _Optional[float] = ...) -> None: ...

class Net(_message.Message):
    __slots__ = ("id", "name", "complete", "member_count")
    ID_FIELD_NUMBER: _ClassVar[int]
    NAME_FIELD_NUMBER: _ClassVar[int]
    COMPLETE_FIELD_NUMBER: _ClassVar[int]
    MEMBER_COUNT_FIELD_NUMBER: _ClassVar[int]
    id: str
    name: str
    complete: bool
    member_count: int
    def __init__(self, id: _Optional[str] = ..., name: _Optional[str] = ..., complete: _Optional[bool] = ..., member_count: _Optional[int] = ...) -> None: ...

class Point(_message.Message):
    __slots__ = ("x", "y")
    X_FIELD_NUMBER: _ClassVar[int]
    Y_FIELD_NUMBER: _ClassVar[int]
    x: int
    y: int
    def __init__(self, x: _Optional[int] = ..., y: _Optional[int] = ...) -> None: ...

class Object(_message.Message):
    __slots__ = ("id", "type", "layer", "name", "net", "position", "end", "center", "width_mm", "clockwise", "diameter_mm", "start_layer", "end_layer", "conflict", "via", "negative", "component_id", "plating", "span_confirmed")
    ID_FIELD_NUMBER: _ClassVar[int]
    TYPE_FIELD_NUMBER: _ClassVar[int]
    LAYER_FIELD_NUMBER: _ClassVar[int]
    NAME_FIELD_NUMBER: _ClassVar[int]
    NET_FIELD_NUMBER: _ClassVar[int]
    POSITION_FIELD_NUMBER: _ClassVar[int]
    END_FIELD_NUMBER: _ClassVar[int]
    CENTER_FIELD_NUMBER: _ClassVar[int]
    WIDTH_MM_FIELD_NUMBER: _ClassVar[int]
    CLOCKWISE_FIELD_NUMBER: _ClassVar[int]
    DIAMETER_MM_FIELD_NUMBER: _ClassVar[int]
    START_LAYER_FIELD_NUMBER: _ClassVar[int]
    END_LAYER_FIELD_NUMBER: _ClassVar[int]
    CONFLICT_FIELD_NUMBER: _ClassVar[int]
    VIA_FIELD_NUMBER: _ClassVar[int]
    NEGATIVE_FIELD_NUMBER: _ClassVar[int]
    COMPONENT_ID_FIELD_NUMBER: _ClassVar[int]
    PLATING_FIELD_NUMBER: _ClassVar[int]
    SPAN_CONFIRMED_FIELD_NUMBER: _ClassVar[int]
    id: str
    type: str
    layer: str
    name: str
    net: str
    position: Point
    end: Point
    center: Point
    width_mm: float
    clockwise: bool
    diameter_mm: float
    start_layer: str
    end_layer: str
    conflict: bool
    via: bool
    negative: bool
    component_id: str
    plating: str
    span_confirmed: bool
    def __init__(self, id: _Optional[str] = ..., type: _Optional[str] = ..., layer: _Optional[str] = ..., name: _Optional[str] = ..., net: _Optional[str] = ..., position: _Optional[_Union[Point, _Mapping]] = ..., end: _Optional[_Union[Point, _Mapping]] = ..., center: _Optional[_Union[Point, _Mapping]] = ..., width_mm: _Optional[float] = ..., clockwise: _Optional[bool] = ..., diameter_mm: _Optional[float] = ..., start_layer: _Optional[str] = ..., end_layer: _Optional[str] = ..., conflict: _Optional[bool] = ..., via: _Optional[bool] = ..., negative: _Optional[bool] = ..., component_id: _Optional[str] = ..., plating: _Optional[str] = ..., span_confirmed: _Optional[bool] = ...) -> None: ...

class Page(_message.Message):
    __slots__ = ("layers", "stackup", "nets", "objects", "next_offset")
    LAYERS_FIELD_NUMBER: _ClassVar[int]
    STACKUP_FIELD_NUMBER: _ClassVar[int]
    NETS_FIELD_NUMBER: _ClassVar[int]
    OBJECTS_FIELD_NUMBER: _ClassVar[int]
    NEXT_OFFSET_FIELD_NUMBER: _ClassVar[int]
    layers: _containers.RepeatedCompositeFieldContainer[Layer]
    stackup: _containers.RepeatedCompositeFieldContainer[Slice]
    nets: _containers.RepeatedCompositeFieldContainer[Net]
    objects: _containers.RepeatedCompositeFieldContainer[Object]
    next_offset: int
    def __init__(self, layers: _Optional[_Iterable[_Union[Layer, _Mapping]]] = ..., stackup: _Optional[_Iterable[_Union[Slice, _Mapping]]] = ..., nets: _Optional[_Iterable[_Union[Net, _Mapping]]] = ..., objects: _Optional[_Iterable[_Union[Object, _Mapping]]] = ..., next_offset: _Optional[int] = ...) -> None: ...

class Check(_message.Message):
    __slots__ = ("project_id", "group_json")
    PROJECT_ID_FIELD_NUMBER: _ClassVar[int]
    GROUP_JSON_FIELD_NUMBER: _ClassVar[int]
    project_id: str
    group_json: bytes
    def __init__(self, project_id: _Optional[str] = ..., group_json: _Optional[bytes] = ...) -> None: ...

class Measure(_message.Message):
    __slots__ = ("context_id", "a", "b")
    CONTEXT_ID_FIELD_NUMBER: _ClassVar[int]
    A_FIELD_NUMBER: _ClassVar[int]
    B_FIELD_NUMBER: _ClassVar[int]
    context_id: str
    a: str
    b: str
    def __init__(self, context_id: _Optional[str] = ..., a: _Optional[str] = ..., b: _Optional[str] = ...) -> None: ...

class Distance(_message.Message):
    __slots__ = ("value_mm", "ax_mm", "ay_mm", "bx_mm", "by_mm")
    VALUE_MM_FIELD_NUMBER: _ClassVar[int]
    AX_MM_FIELD_NUMBER: _ClassVar[int]
    AY_MM_FIELD_NUMBER: _ClassVar[int]
    BX_MM_FIELD_NUMBER: _ClassVar[int]
    BY_MM_FIELD_NUMBER: _ClassVar[int]
    value_mm: float
    ax_mm: float
    ay_mm: float
    bx_mm: float
    by_mm: float
    def __init__(self, value_mm: _Optional[float] = ..., ax_mm: _Optional[float] = ..., ay_mm: _Optional[float] = ..., bx_mm: _Optional[float] = ..., by_mm: _Optional[float] = ...) -> None: ...

class Report(_message.Message):
    __slots__ = ("json", "notice")
    JSON_FIELD_NUMBER: _ClassVar[int]
    NOTICE_FIELD_NUMBER: _ClassVar[int]
    json: bytes
    notice: str
    def __init__(self, json: _Optional[bytes] = ..., notice: _Optional[str] = ...) -> None: ...

class Error(_message.Message):
    __slots__ = ("code", "message")
    CODE_FIELD_NUMBER: _ClassVar[int]
    MESSAGE_FIELD_NUMBER: _ClassVar[int]
    code: str
    message: str
    def __init__(self, code: _Optional[str] = ..., message: _Optional[str] = ...) -> None: ...

class Geometry(_message.Message):
    __slots__ = ("context_id", "op", "a", "b", "layer", "net", "subtract_drills", "box_mm", "delta_mm", "offset", "object_ids")
    class Op(int, metaclass=_enum_type_wrapper.EnumTypeWrapper):
        __slots__ = ()
        UNKNOWN: _ClassVar[Geometry.Op]
        COPPER: _ClassVar[Geometry.Op]
        BOX: _ClassVar[Geometry.Op]
        UNION: _ClassVar[Geometry.Op]
        INTERSECTION: _ClassVar[Geometry.Op]
        DIFFERENCE: _ClassVar[Geometry.Op]
        XOR: _ClassVar[Geometry.Op]
        OFFSET: _ClassVar[Geometry.Op]
        DISTANCE: _ClassVar[Geometry.Op]
        POLYGONS: _ClassVar[Geometry.Op]
        RELEASE: _ClassVar[Geometry.Op]
    UNKNOWN: Geometry.Op
    COPPER: Geometry.Op
    BOX: Geometry.Op
    UNION: Geometry.Op
    INTERSECTION: Geometry.Op
    DIFFERENCE: Geometry.Op
    XOR: Geometry.Op
    OFFSET: Geometry.Op
    DISTANCE: Geometry.Op
    POLYGONS: Geometry.Op
    RELEASE: Geometry.Op
    CONTEXT_ID_FIELD_NUMBER: _ClassVar[int]
    OP_FIELD_NUMBER: _ClassVar[int]
    A_FIELD_NUMBER: _ClassVar[int]
    B_FIELD_NUMBER: _ClassVar[int]
    LAYER_FIELD_NUMBER: _ClassVar[int]
    NET_FIELD_NUMBER: _ClassVar[int]
    SUBTRACT_DRILLS_FIELD_NUMBER: _ClassVar[int]
    BOX_MM_FIELD_NUMBER: _ClassVar[int]
    DELTA_MM_FIELD_NUMBER: _ClassVar[int]
    OFFSET_FIELD_NUMBER: _ClassVar[int]
    OBJECT_IDS_FIELD_NUMBER: _ClassVar[int]
    context_id: str
    op: Geometry.Op
    a: str
    b: str
    layer: str
    net: str
    subtract_drills: bool
    box_mm: _containers.RepeatedScalarFieldContainer[float]
    delta_mm: float
    offset: int
    object_ids: _containers.RepeatedScalarFieldContainer[str]
    def __init__(self, context_id: _Optional[str] = ..., op: _Optional[_Union[Geometry.Op, str]] = ..., a: _Optional[str] = ..., b: _Optional[str] = ..., layer: _Optional[str] = ..., net: _Optional[str] = ..., subtract_drills: _Optional[bool] = ..., box_mm: _Optional[_Iterable[float]] = ..., delta_mm: _Optional[float] = ..., offset: _Optional[int] = ..., object_ids: _Optional[_Iterable[str]] = ...) -> None: ...

class Ring(_message.Message):
    __slots__ = ("xy_dbu",)
    XY_DBU_FIELD_NUMBER: _ClassVar[int]
    xy_dbu: _containers.RepeatedScalarFieldContainer[int]
    def __init__(self, xy_dbu: _Optional[_Iterable[int]] = ...) -> None: ...

class Polygon(_message.Message):
    __slots__ = ("hull", "holes")
    HULL_FIELD_NUMBER: _ClassVar[int]
    HOLES_FIELD_NUMBER: _ClassVar[int]
    hull: Ring
    holes: _containers.RepeatedCompositeFieldContainer[Ring]
    def __init__(self, hull: _Optional[_Union[Ring, _Mapping]] = ..., holes: _Optional[_Iterable[_Union[Ring, _Mapping]]] = ...) -> None: ...

class GeometryResult(_message.Message):
    __slots__ = ("handle", "area_mm2", "count", "layer", "polygons", "next_offset", "distance")
    HANDLE_FIELD_NUMBER: _ClassVar[int]
    AREA_MM2_FIELD_NUMBER: _ClassVar[int]
    COUNT_FIELD_NUMBER: _ClassVar[int]
    LAYER_FIELD_NUMBER: _ClassVar[int]
    POLYGONS_FIELD_NUMBER: _ClassVar[int]
    NEXT_OFFSET_FIELD_NUMBER: _ClassVar[int]
    DISTANCE_FIELD_NUMBER: _ClassVar[int]
    handle: str
    area_mm2: float
    count: int
    layer: str
    polygons: _containers.RepeatedCompositeFieldContainer[Polygon]
    next_offset: int
    distance: Distance
    def __init__(self, handle: _Optional[str] = ..., area_mm2: _Optional[float] = ..., count: _Optional[int] = ..., layer: _Optional[str] = ..., polygons: _Optional[_Iterable[_Union[Polygon, _Mapping]]] = ..., next_offset: _Optional[int] = ..., distance: _Optional[_Union[Distance, _Mapping]] = ...) -> None: ...

class JobRequest(_message.Message):
    __slots__ = ("op", "id", "check")
    class Op(int, metaclass=_enum_type_wrapper.EnumTypeWrapper):
        __slots__ = ()
        UNKNOWN: _ClassVar[JobRequest.Op]
        START: _ClassVar[JobRequest.Op]
        STATUS: _ClassVar[JobRequest.Op]
        CANCEL: _ClassVar[JobRequest.Op]
        RESULT: _ClassVar[JobRequest.Op]
    UNKNOWN: JobRequest.Op
    START: JobRequest.Op
    STATUS: JobRequest.Op
    CANCEL: JobRequest.Op
    RESULT: JobRequest.Op
    OP_FIELD_NUMBER: _ClassVar[int]
    ID_FIELD_NUMBER: _ClassVar[int]
    CHECK_FIELD_NUMBER: _ClassVar[int]
    op: JobRequest.Op
    id: str
    check: Check
    def __init__(self, op: _Optional[_Union[JobRequest.Op, str]] = ..., id: _Optional[str] = ..., check: _Optional[_Union[Check, _Mapping]] = ...) -> None: ...

class JobState(_message.Message):
    __slots__ = ("id", "state", "stage", "done", "total", "error", "report")
    ID_FIELD_NUMBER: _ClassVar[int]
    STATE_FIELD_NUMBER: _ClassVar[int]
    STAGE_FIELD_NUMBER: _ClassVar[int]
    DONE_FIELD_NUMBER: _ClassVar[int]
    TOTAL_FIELD_NUMBER: _ClassVar[int]
    ERROR_FIELD_NUMBER: _ClassVar[int]
    REPORT_FIELD_NUMBER: _ClassVar[int]
    id: str
    state: str
    stage: str
    done: int
    total: int
    error: str
    report: Report
    def __init__(self, id: _Optional[str] = ..., state: _Optional[str] = ..., stage: _Optional[str] = ..., done: _Optional[int] = ..., total: _Optional[int] = ..., error: _Optional[str] = ..., report: _Optional[_Union[Report, _Mapping]] = ...) -> None: ...

class Finding(_message.Message):
    __slots__ = ("target_id", "metric", "value", "unit")
    TARGET_ID_FIELD_NUMBER: _ClassVar[int]
    METRIC_FIELD_NUMBER: _ClassVar[int]
    VALUE_FIELD_NUMBER: _ClassVar[int]
    UNIT_FIELD_NUMBER: _ClassVar[int]
    target_id: str
    metric: str
    value: float
    unit: str
    def __init__(self, target_id: _Optional[str] = ..., metric: _Optional[str] = ..., value: _Optional[float] = ..., unit: _Optional[str] = ...) -> None: ...

class Action(_message.Message):
    __slots__ = ("context_id", "op", "object_id", "title", "findings", "width_mm", "preview_id")
    class Op(int, metaclass=_enum_type_wrapper.EnumTypeWrapper):
        __slots__ = ()
        UNKNOWN: _ClassVar[Action.Op]
        LOCATE: _ClassVar[Action.Op]
        HIGHLIGHT: _ClassVar[Action.Op]
        CLEAR: _ClassVar[Action.Op]
        PUBLISH: _ClassVar[Action.Op]
        PREVIEW_WIDTH: _ClassVar[Action.Op]
        COMMIT: _ClassVar[Action.Op]
        UNDO: _ClassVar[Action.Op]
        REDO: _ClassVar[Action.Op]
    UNKNOWN: Action.Op
    LOCATE: Action.Op
    HIGHLIGHT: Action.Op
    CLEAR: Action.Op
    PUBLISH: Action.Op
    PREVIEW_WIDTH: Action.Op
    COMMIT: Action.Op
    UNDO: Action.Op
    REDO: Action.Op
    CONTEXT_ID_FIELD_NUMBER: _ClassVar[int]
    OP_FIELD_NUMBER: _ClassVar[int]
    OBJECT_ID_FIELD_NUMBER: _ClassVar[int]
    TITLE_FIELD_NUMBER: _ClassVar[int]
    FINDINGS_FIELD_NUMBER: _ClassVar[int]
    WIDTH_MM_FIELD_NUMBER: _ClassVar[int]
    PREVIEW_ID_FIELD_NUMBER: _ClassVar[int]
    context_id: str
    op: Action.Op
    object_id: str
    title: str
    findings: _containers.RepeatedCompositeFieldContainer[Finding]
    width_mm: float
    preview_id: str
    def __init__(self, context_id: _Optional[str] = ..., op: _Optional[_Union[Action.Op, str]] = ..., object_id: _Optional[str] = ..., title: _Optional[str] = ..., findings: _Optional[_Iterable[_Union[Finding, _Mapping]]] = ..., width_mm: _Optional[float] = ..., preview_id: _Optional[str] = ...) -> None: ...

class Receipt(_message.Message):
    __slots__ = ("id", "revision", "previous_width_mm")
    ID_FIELD_NUMBER: _ClassVar[int]
    REVISION_FIELD_NUMBER: _ClassVar[int]
    PREVIOUS_WIDTH_MM_FIELD_NUMBER: _ClassVar[int]
    id: str
    revision: int
    previous_width_mm: float
    def __init__(self, id: _Optional[str] = ..., revision: _Optional[int] = ..., previous_width_mm: _Optional[float] = ...) -> None: ...

class Request(_message.Message):
    __slots__ = ("hello", "open", "close", "projects", "bind", "query", "check", "measure", "geometry", "job", "desktop")
    HELLO_FIELD_NUMBER: _ClassVar[int]
    OPEN_FIELD_NUMBER: _ClassVar[int]
    CLOSE_FIELD_NUMBER: _ClassVar[int]
    PROJECTS_FIELD_NUMBER: _ClassVar[int]
    BIND_FIELD_NUMBER: _ClassVar[int]
    QUERY_FIELD_NUMBER: _ClassVar[int]
    CHECK_FIELD_NUMBER: _ClassVar[int]
    MEASURE_FIELD_NUMBER: _ClassVar[int]
    GEOMETRY_FIELD_NUMBER: _ClassVar[int]
    JOB_FIELD_NUMBER: _ClassVar[int]
    DESKTOP_FIELD_NUMBER: _ClassVar[int]
    hello: Hello
    open: Open
    close: Empty
    projects: Empty
    bind: Bind
    query: Query
    check: Check
    measure: Measure
    geometry: Geometry
    job: JobRequest
    desktop: Action
    def __init__(self, hello: _Optional[_Union[Hello, _Mapping]] = ..., open: _Optional[_Union[Open, _Mapping]] = ..., close: _Optional[_Union[Empty, _Mapping]] = ..., projects: _Optional[_Union[Empty, _Mapping]] = ..., bind: _Optional[_Union[Bind, _Mapping]] = ..., query: _Optional[_Union[Query, _Mapping]] = ..., check: _Optional[_Union[Check, _Mapping]] = ..., measure: _Optional[_Union[Measure, _Mapping]] = ..., geometry: _Optional[_Union[Geometry, _Mapping]] = ..., job: _Optional[_Union[JobRequest, _Mapping]] = ..., desktop: _Optional[_Union[Action, _Mapping]] = ...) -> None: ...

class Response(_message.Message):
    __slots__ = ("error", "welcome", "projects", "context", "page", "report", "closed", "distance", "geometry", "job", "receipt")
    ERROR_FIELD_NUMBER: _ClassVar[int]
    WELCOME_FIELD_NUMBER: _ClassVar[int]
    PROJECTS_FIELD_NUMBER: _ClassVar[int]
    CONTEXT_FIELD_NUMBER: _ClassVar[int]
    PAGE_FIELD_NUMBER: _ClassVar[int]
    REPORT_FIELD_NUMBER: _ClassVar[int]
    CLOSED_FIELD_NUMBER: _ClassVar[int]
    DISTANCE_FIELD_NUMBER: _ClassVar[int]
    GEOMETRY_FIELD_NUMBER: _ClassVar[int]
    JOB_FIELD_NUMBER: _ClassVar[int]
    RECEIPT_FIELD_NUMBER: _ClassVar[int]
    error: Error
    welcome: Welcome
    projects: Projects
    context: Context
    page: Page
    report: Report
    closed: Empty
    distance: Distance
    geometry: GeometryResult
    job: JobState
    receipt: Receipt
    def __init__(self, error: _Optional[_Union[Error, _Mapping]] = ..., welcome: _Optional[_Union[Welcome, _Mapping]] = ..., projects: _Optional[_Union[Projects, _Mapping]] = ..., context: _Optional[_Union[Context, _Mapping]] = ..., page: _Optional[_Union[Page, _Mapping]] = ..., report: _Optional[_Union[Report, _Mapping]] = ..., closed: _Optional[_Union[Empty, _Mapping]] = ..., distance: _Optional[_Union[Distance, _Mapping]] = ..., geometry: _Optional[_Union[GeometryResult, _Mapping]] = ..., job: _Optional[_Union[JobState, _Mapping]] = ..., receipt: _Optional[_Union[Receipt, _Mapping]] = ...) -> None: ...
