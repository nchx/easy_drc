# EasyDRC Python SDK 与 CLI 0.2

Windows x64 本机客户端。Python SDK 与 JSON 命令共用同一套工程查询、有效铜、布尔运算和测距接口。离线引擎负责导入和 DFM，桌面实例提供未保存的工程、选区、定位、结果显示和受控编辑。

[命令行](#命令行) · [离线脚本](#离线模式) · [连接桌面](#桌面模式) · [几何](#有效铜和几何) · [权限与回传](#桌面操作) · [开发与测试](#开发与测试) · [性能记录](PERFORMANCE.md)

## 快速开始

在仓库根目录的 PowerShell 中运行。使用已有 Release 预设。桌面目标会同时构建 `easy_drc_cli.exe`。按仓库约定在允许加载 KLayout、ODB DLL 的环境中运行，构建、测试串行执行。

```powershell
.\scripts\dev.ps1 -Configuration Release -Task Build
python -m pip install .\sdk\python
$env:EASYDRC_CLI = (Resolve-Path .\build\msvc-release\src\automation\Release\easy_drc_cli.exe).Path
$env:EASYDRC_PYTHON = (Get-Command python).Source
& $env:EASYDRC_CLI nets --input data/rk3368_v1_0 --prefix HDMI_TX_ --limit 8
python .\sdk\python\examples\inspect_board.py .\data\rk3368_v1_0 --net VCC_IO
```

SDK 需要 Python 3.10+ 和 `protobuf>=6.33.4,<8`，自动化测试使用 Python 3.11+。wheel 只含客户端。使用离线功能时将原生程序连同其部署目录一起保留。可通过 `ed.Engine(executable=...)` 覆盖环境变量。系统临时目录不可写时可设置当前 PowerShell 的 `TEMP` 和 `TMP` 到个人可写目录。

## 离线模式

```python
import easydrc as ed

with ed.Engine() as engine:
    with engine.open_odb("data/rk3368_v1_0") as board:
        print(board.project.name, board.project.steps)
        with board.bind(step="PCB") as ctx:
            print(ctx.step, ctx.revision, ctx.has_instances)
            for layer in ctx.stackup():
                print(layer.name, layer.thickness_mm)
            net = ctx.nets.one("VCC_IO")
            members = list(ctx.nets.members(net.id))
            print(net.complete, len(members))
            tracks = [m for m in members if m.type == "line_stroke" and m.layer == "TOP"]
            if len(tracks) >= 2:
                d = ctx.centerline_distance(tracks[0], tracks[1])
                print(d.value_mm, d.a_mm, d.b_mm)
        report = board.run_dfm("sdk/python/examples/drill.json")
        print(report.complete, report.passed, report.notice)
        report.export("drill-report.json")
```

`open_odb` 支持现有导入器接受的目录和归档。单个 Engine 同时只拥有一块板，退出 Board 后可继续打开下一块。`run_dfm` 使用规则组自身指定的范围，在整个工程上运行，支持 GUI 导出的规则组。输出为原生 DFM JSON，可通过 `report.data` 获取。`complete` 和 `passed` 分别表示检查是否完整及是否通过。`export` 只创建新文件。示例检查使用 0.20 mm 最小成品圆孔径，与实际生产规范无关。

## 桌面模式

```powershell
.\scripts\dev.ps1 -Configuration Release -Task Run -AppArguments @('--ipc', 'data/rk3368_v1_0')
python .\sdk\python\examples\inspect_board.py --instances
# 用上一步返回的实例 ID 替换占位符
python .\sdk\python\examples\inspect_board.py --instance <实例ID> --net VCC_IO
```

```python
import easydrc as ed

for instance in ed.instances():
    print(instance.id, instance.pid)

# 仅在明确只有一个目标实例时使用单元素解包。
instance, = ed.instances()
with ed.connect(instance.id) as app:
    print(app.projects())
    with app.bind_active(capture_selection=True) as ctx:
        print(ctx.selection())
        print(ctx.nets.list(prefix="HDMI_TX_"))
```

- 桌面服务默认关闭。`--ipc` 启用当前 Windows 用户可访问的只读命名管道。实例记录和临时令牌位于 `%LOCALAPPDATA%\EasyDRC\ipc`。若该路径不可写，可将桌面与客户端的 `EASYDRC_IPC_DIR` 设为同一个仅本人可访问的绝对目录。仅在信任本机同账户进程时启用，令牌与目录不可对外共享。正常关闭桌面时删除记录，异常退出后的不可用端点由发现逻辑过滤。
- `app.bind(project_id, step=...)` 可指定工程。`bind_active` 固定调用瞬间的活动工程和 Step。选区需要显式捕获。网络选中对应一个网络引用。子板实例路径暂不支持，返回 `UNSUPPORTED_SCOPE`。同一连接再次绑定会使旧上下文失效。工程修改后重新绑定，禁止复用旧 ID。
- SDK 断开连接不会关闭用户工程。导入、关闭工程和 DFM 只在离线引擎提供。桌面几何在后台计算，同一连接按请求顺序返回。网络或进程异常时不会自动重放。

## 有效铜和几何

```python
with ed.Engine() as engine, engine.open_odb("data/rk3368_v1_0") as board, board.bind() as ctx:
    with ctx.copper("TOP", net="DDR_D0") as a, ctx.copper("TOP", net="VCC_IO") as b:
        print(a.area_mm2, a.count, a.distance(b))
        with a.offset(.1) as outer, outer.difference(a) as band:
            for polygon in band.polygons():
                print(polygon.hull, polygon.holes)
    job = board.submit_dfm("sdk/python/examples/drill.json")
    print(job.status())
    result = job.wait(timeout=60)
    print(result.complete, result.passed)
```

- `copper(layer)` 返回该 Step 的铜层曝光结果。可传唯一且完整的 `net` 名，或传同一绑定下的 `objects=[a,b]`，二选一。会按顺序扣除负曝光。负片层用板框求补，只支持整层。默认保留孔位铜，`subtract_drills=True` 按加工跨度扣成品孔和槽。无法可靠恢复时返回错误。缺失或被完全擦除的指定对象不作为有效铜。
- `ctx.box(left,bottom,right,top)` 生成无层限制的矩形。Region 的 `union/intersection/difference/xor/offset` 返回新句柄。正偏置外扩，负偏置内缩。最多同时保留 128 个句柄。用 `with` 或 `close()` 释放，重新绑定或断开会销毁该连接的全部几何。按需遍历 `polygons()`，每个多边形含不重复尾点的外环和内孔。
- `ctx.copper_distance(a,b)` 计算两个同层图元的曝光铜间距。网络间距使用两个 Region 的 `distance`。相交、相切或包含返回零，空 Region 拒绝测量。坐标单位 mm，沿用 DFM 的 2 nm 网格和圆弧离散策略。结果为二维几何近似值，不包括加工公差、镀层或跨层电气距离。
- `Board.submit_dfm` 返回连接内的任务。通过 `status()` 取阶段及完成量，`cancel()` 请求协作取消，`wait(timeout)` 等待并读取报告。超时仅停止轮询，单个 IPC 读写没有硬超时。每个引擎同时运行一个任务，下一个异步任务替换上一个任务记录。关闭工程会取消并等待运行中的任务。必须检查报告的 complete 和 passed。

## 桌面操作

| 启动参数 | 允许操作 |
|---|---|
| `--ipc` | 查询、选区快照、几何计算 |
| `--ipc-control` | 另可定位、显示对象包围框、回传外部结果 |
| `--ipc-edit` | 另可预览和提交线宽、执行工程撤销或重做 |

仅在可信环境开启控制或写入。控制操作限当前活动工程、Step 和版本。示例中的 `app` 为显式连接的测试窗口。先激活可编辑的 TOP 层。

```python
ctx = app.bind_active()
line = next(x for x in ctx.nets.members(ctx.nets.one("VCC_IO").id)
            if x.layer == "TOP" and x.type == "line_stroke")
ctx.locate(line)
ctx.highlight(line)
ctx.clear_highlight()
ctx.publish("示例数据", [ed.Finding(line.id, "Z", 49.9, "Ω")])
preview = ctx.preview_width(line, .21)
print(preview.previous_width_mm, preview.revision)
# 确认目标和宽度后执行
ctx.commit(preview)
app.bind_active().undo()
app.bind_active().redo()
```

独立的「外部仿真」页展示最新一批结果，点击一行定位目标。工程修改、切换 Step 或关闭会清空结果。每批 1 到 256 条，必须带有效目标、指标、有限值和单位。样例数值仅演示回传。CAM 目前支持圆形光圈直线的线宽，预览校验并返回原宽度与一次性凭据，提交后需重新绑定。撤销与重做使用工程共享历史，可能影响其他操作。不会自动保存到源文件。

## 命令行

构建会将命令模块部署到原生工具旁的 python 目录。原生业务命令需要带 protobuf 依赖的 Python，可用 `EASYDRC_PYTHON` 指定解释器。安装 wheel 后还可运行 `easydrc` 或 `python -m easydrc`。离线模式通过 `EASYDRC_CLI` 找原生程序。原生 `serve --stdio` 保留二进制协议入口。

```powershell
& $env:EASYDRC_CLI --help
easydrc layers --input data/rk3368_v1_0 --step PCB
easydrc members --input data/rk3368_v1_0 --net VCC_IO --layer TOP --kind line_stroke --limit 5
easydrc net-distance --input data/rk3368_v1_0 --layer TOP --a DDR_D0 --b VCC_IO
easydrc check --input data/rk3368_v1_0 --rules sdk/python/examples/drill.json --output drill.json
easydrc batch --input data/rk3368_v1_0 sdk/python/examples/geometry.json
easydrc instances
easydrc locate --instance <实例ID> --target VCC_IO
easydrc session --instance <实例ID> --capture-selection
```

| 调用方式 | 输入与输出 | 生命周期 |
| --- | --- | --- |
| 单条命令 | 成功输出 UTF-8 JSON，参数和执行错误写入标准错误 | 退出即关闭连接 |
| `batch` | 从文件读取 JSON 数组，文件名 `-` 表示标准输入。成功时输出结果数组 | 共用一次连接，首个异常中止，已提交的编辑保留 |
| `session` | 每行一个 JSON 对象，每行回复 `result` 或 `error` | 单条命令出错后继续，到 EOF 关闭 |

单条命令和批处理的退出码为 0 成功、1 检查完成但未通过、2 命令参数错误、3 取消、4 服务或文件错误或报告不完整。批处理取各报告退出码的最大值。报告只写入新文件。会话逐行检查返回内容，正常读到 EOF 时进程返回 0。

在批处理和会话中用 `as` 保存引用，再用 `$name` 或 `$name.0` 取回对象或列表元素。名称以英文字母或下划线开头，同一绑定中不可重复。JSON 参数使用下划线，例如 `subtract_drills` 对应命令行的 `--subtract-drills`。

- 未命名 Region 返回面积、图形数和层名后自动释放。保存的 Region 用 `release` 释放，同一绑定最多保留 128 个。重新 `bind` 清除对象、几何和预览引用，保留任务引用。
- `submit` 需通过 `batch` 或 `session` 使用，并用 `as` 保存，以便 `status`、`wait` 或 `cancel` 取得同一任务。提交新的异步任务会使上一个任务 ID 失效。
- `--limit` 和 `--offset` 控制列表输出，按筛选后的条目计数。频繁查询同一块板时优先使用 `session`，可避免重复导入。

以下三行可分别输入以 `--ipc-control` 权限连接的桌面会话。

```json
{"op":"members","net":"VCC_IO","layer":"TOP","kind":"line_stroke","limit":1,"as":"traces"}
{"op":"locate","target":"$traces.0"}
{"op":"publish","title":"示例","findings":[{"target":"$traces.0","metric":"Z","value":49.9,"unit":"Ω"}]}
```

| 类别 | 操作名 |
|---|---|
| 连接与工程 | instances, projects, info, bind |
| 原始数据 | layers, stackup, nets, net, members, components, pins, drills, selection |
| 几何 | box, copper, union, intersection, difference, xor, offset, polygons, release |
| 距离 | centerline-distance, copper-distance, net-distance, distance |
| 离线检查 | check, submit, status, wait, cancel |
| 桌面控制 | locate, highlight, clear, publish, preview-width, commit, undo, redo |

## 接口与限制

| 调用 | 返回 |
|---|---|
| `ctx.layers()` / `ctx.stackup()` | 工程矩阵层 / 当前 Step 的层叠切片。未确认厚度或 Z 坐标为 None |
| `ctx.copper(layer, net=...)` / `ctx.box(...)` | 服务端 Region。用 `polygons()` 遍历外环和孔洞 |
| `ctx.copper_distance(a, b)` / `region.distance(other)` | 有效铜或区域的二维最近点及距离 |
| `ctx.nets.iter(prefix=..., page_size=...)` | 网络迭代器。`list` 显式物化，`one(name)` 要求唯一匹配 |
| `ctx.nets.members(net.id)` | 按导入的网络意图返回原始成员。检查 `complete`、`conflict`。不证明物理连通性 |
| `ctx.components()` / `ctx.pins(component.id)` / `ctx.drills()` | 元件、引脚、孔槽迭代器，成品孔径与未知值分开 |
| `ctx.selection()` | 绑定时的选区对象摘要。后续选区变化不改变此结果 |
| `ctx.centerline_distance(a, b)` | 同层直线段二维中心线最小距离与最近点，单位 mm。未扣线宽，不能作为实际铜间距或阻抗的判定依据 |

对象只提供摘要。线、弧的 `position_mm` 是起点，另有 `end_mm` 和圆弧的 `center_mm`。坐标为 Step 原始坐标，1 DBU = 2 nm。查询按 Step 定义执行，不展开拼板。每页默认 256 条，上限 2048。出现 `ed.EasyDrcError` 时根据 `exc.code` 区分 `REVISION_CONFLICT`、`CONTEXT_EXPIRED`、`OBJECT_NOT_FOUND`、`INVALID_GROUP`、`CONNECTION_LOST` 等情况。连接断开后显式重建连接。

层叠切片目前只提供名称、类型、行号、厚度和 Z 坐标。计算阻抗所需的介电常数、阻焊参数和参考面假设需由调用方补充。外部工具可用 `ctx.publish` 回传数值，需自行保存完整仿真报告。

## 开发与测试

从仓库根目录执行。协议与资源上限见 [服务实现](../../src/automation/README.md)。仅在协议变化时执行下面的绑定生成命令，C++ 绑定由 CMake 生成。

```powershell
.\vcpkg_installed\x64-windows\tools\protobuf\protoc.exe -I src/automation --python_out=sdk/python/src/easydrc --pyi_out=sdk/python/src/easydrc src/automation/easydrc_ipc.proto
```

使用 Python 3.11 或更高版本，按顺序运行原生测试、Python 集成测试和性能基准。构建时会刷新原生 CLI 旁的 Python 模块。

```powershell
.\scripts\dev.ps1 -Configuration Release -Task Test
$env:PYTHONPATH = (Resolve-Path sdk/python/src).Path
$env:EASYDRC_CLI = (Resolve-Path build/msvc-release/src/automation/Release/easy_drc_cli.exe).Path
$env:TEMP = (Resolve-Path build/msvc-release/temp).Path
$env:TMP = $env:TEMP
# 若有图形会话，可启用桌面测试。测试使用独立实例目录和自动退出截图窗口。
$env:EASYDRC_TEST_GUI = (Resolve-Path build/msvc-release/src/app/Release/easy_drc.exe).Path
python -m unittest discover -s sdk/python/tests -v
python sdk/python/tests/bench.py --out build/msvc-release/temp/sdk-review.json
```

集成测试依赖本地 `data/rk3368_v1_0` 和 `data/sailwind_nbiot-1`。桌面测试只连接它自己启动的 PID。配置 EASYDRC_TEST_GUI 后，基准脚本核对公开 SDK 方法和 CLI 业务命令清单，按接口输出采样数、P50、P95 和最大耗时。CLI 使用持续会话，计时包含 JSON 编码和响应读取。
