# EasyDRC 本机自动化服务

[使用 SDK 与 CLI](../../sdk/python/README.md) · [桌面集成](../app/README.md) · [接口定义](easydrc_ipc.proto) · [基准数据](../../sdk/python/PERFORMANCE.md)

## 选择进程

| 任务 | 连接方式 | 数据来源 |
| --- | --- | --- |
| 批量读取 ODB++、运行 DFM | `Engine` 或 `--input` | 独立进程导入的工程，每个引擎同时打开一份 |
| 获取未保存的编辑、读取选区 | `connect(instance_id)` 或 `--instance` | 已启用 IPC 的桌面进程 |
| 定位或显示外部结果 | 桌面加 `--ipc-control` | 当前活动工程与 Step |
| 预览或提交直线宽度、撤销与重做 | 桌面加 `--ipc-edit` | 当前活动工程的共享编辑历史 |

桌面默认关闭服务。`--ipc` 开启只读查询与几何计算。控制权限包含只读权限，编辑权限包含控制权限。
客户端断开不会关闭桌面工程。离线关闭工程会请求取消并等待后台任务结束。

## 调用路径

1. [原生入口](main.cpp) 收到 `serve --stdio` 后通过标准输入输出交换二进制消息。其他参数由它启动部署在旁边的 Python 模块处理。安装 SDK 后也可直接运行 `python -m easydrc`。
2. [JSON 命令](../../sdk/python/src/easydrc/cli.py) 和 Python 调用共用 [SDK 客户端](../../sdk/python/src/easydrc/client.py)。[传输层](../../sdk/python/src/easydrc/transport.py) 负责离线子进程或 Windows 命名管道、握手、分帧和错误转换。
3. [服务入口](service.cpp) 校验连接和上下文，分派查询、几何、任务与桌面操作。[桌面适配](../app/ipc_server.cpp) 从工作区取得工程和选区，将几何计算交给后台线程，在 GUI 线程执行视图和编辑操作。
4. [几何服务](geometry.cpp) 复用 [DFM 材料解析](../dfm/ops/material.cpp)，按曝光顺序计算有效铜。按对象查询可仅解析指定的正曝光对象，同时保留负曝光的影响。整层解析后缓存最近一层材料，按类型和实体 ID 索引对象。
5. [离线任务](jobs.cpp) 复用 [规则读取与报告编码](../app/dfm/files.cpp)。每个引擎最多一个运行中任务。新的异步任务替换先前记录，需在提交下一任务前取回报告。

## 协议与生命周期

- IPC v1 采用 4 字节小端长度和一个 Protobuf 消息。首条请求为 `Hello`，桌面还校验实例令牌。离线请求最多 4 MiB，桌面请求最多 64 KiB，响应最多 64 MiB。同一连接按顺序处理，断开后不自动重试写操作。
- 绑定固定工程、Step 和修订号。切换绑定后旧上下文、对象 ID、选区、预览和 Region 失效。编辑后先重新绑定，再按名称或业务条件重新取得对象。不要解析或跨会话保存对象 ID。
- 几何与距离使用 mm，面积使用 mm²。协议中的整数坐标单位为 2 nm。一次查询最多返回 2,048 条，带筛选的分页可返回空页。以 `next_offset` 是否存在判断结束。
- Region 在服务端保存，每个绑定最多同时持有 128 个。达到上限仍可测距、遍历和释放。多边形按完整外环和内孔分页。负片铜层只支持整层求补。
- 外部结果按批次替换，每批 1 至 256 条，标题最多 256 个 UTF-8 字节，整条请求还受桌面帧限制。结果只在工程会话中展示，不会自动写入源文件。

## 维护与验证

修改消息时同步更新 [协议](easydrc_ipc.proto) 和 Python 绑定，保留已有字段编号。CMake 生成 C++ 绑定，并在构建 `easy_drc_cli` 时同步 Python 命令模块。运行已部署的 CLI 前应先重新构建。

| 范围 | 检查入口 |
| --- | --- |
| 握手、选择快照、版本冲突、曝光与对象身份 | [原生 IPC 测试](../../tests/test_ipc.cpp) |
| 查询、上下文、报告、进程退出 | [SDK 集成测试](../../sdk/python/tests/test_sdk.py) |
| 几何、任务、CLI 会话与三种桌面权限 | [扩展集成测试](../../sdk/python/tests/test_extended.py) |
| 公开方法与命令采样 | [基准入口](../../sdk/python/tests/bench.py) 和 [CLI 用例](../../sdk/python/tests/bench_commands.py) |

按 [开发与测试](../../sdk/python/README.md#开发与测试) 串行执行，先跑原生测试，再跑 Python 集成测试和性能采样。桌面测试仅连接测试自己启动的进程。
