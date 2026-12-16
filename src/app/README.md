# src/app — 纯 QML 应用壳层

`src/app` 是 EasyDRC 的最外层桌面应用，负责把 ODB++ 文档内核、DFM 检查
内核和 Qt Quick 渲染项组织成可交互的 QML 界面。应用入口使用
`QGuiApplication + QQmlApplicationEngine`，不创建 `QApplication`，也不链接
Qt Widgets / QuickWidgets。

依赖方向保持单向：

```
QML Shell / Panels
        │ 绑定属性、模型和 Q_INVOKABLE
        ▼
src/app/session + src/app/dfm（无界面 ViewModel/Controller）
        │
        ▼
src/view（Canvas 渲染项）+ src/db / src/io / DFM 核心
```

`src/app` 不实现几何、解析或渲染算法；`src/db`、`src/io`、`src/view` 不知道
菜单、停靠面板和 Shell 的存在。QML 不持有 `PcbDocument` 指针，也不直接读实体。

## 分层与职责

| 路径 | 职责 |
| --- | --- |
| `main.cpp` | `QGuiApplication` 入口、命令行、QML 类型注册、打开工程、窗口截图 |
| `qml_types.*` | 应用与测试共用的 QML 类型注册入口 |
| `session/project_workspace.*` | 多工程集合、活动工程、面板显隐和日志 |
| `session/workspace_tree_model.*` | 聚合所有工程根节点，并展开活动工程的树内容 |
| `session/project_session.*` | 单个工程的文档所有权、Step/图层、显示单位、画布绑定、状态和 DFM 操作 |
| `session/layer_list_model.*` | 图层面板的 `QAbstractListModel` |
| `session/project_tree_model.*` | 工程树的扁平 `QAbstractListModel` |
| `dfm/controller.*` | DFM 后台任务、规则组状态和历史记录 |
| `dfm/rule_editor.*` | QML 规则编辑器模型：规则目录、范围、图层、校验和保存 |
| `dfm/results_model.*` | QML 结果面板模型：历史、范围、过滤、排序、定位和导出 |
| `qml/Shell.qml` | `ApplicationWindow` 根窗口和 Shell 布局 |
| `qml/shell/MainMenuBar.qml` | 文件/视图/帮助菜单及右侧工程操作区 |
| `qml/shell/HeaderControls.qml` | 打开工程、显示单位、规则组、执行 DFM、规则管理器 |
| `qml/shell/DocumentTabs.qml` | 多工程标签条和活动工程切换 |
| `qml/shell/DockPanel.qml` | QML 面板容器，标题由业务面板标签条提供 |
| `qml/shell/StatusBar.qml` | Step、对象数、缺失数、DFM 进度和缩放信息 |
| `qml/panels/` | `LeftDock`、工程树、图层、`CanvasView`、日志等业务面板 |
| `qml/features/dfm/` | 纯 QML 的 DFM 规则管理器和结果面板 |
| `qml/components/` | 可复用 QML 控件、树行、图层行和标签条 |
| `qml/Theme.qml` | 颜色、字号、间距等设计令牌（QML singleton） |

## QML Shell 结构

`Shell.qml` 的根是 `ApplicationWindow`，主要区域如下：

- `menuBar`：`MainMenuBar`，菜单动作直接调用 `ProjectWorkspace`/`ProjectSession`
  的属性和 `Q_INVOKABLE`，不再使用 `QMenuBar`/`QAction`。
- 顶部操作区：`HeaderControls` 提供 `+` 打开工程、`mm/mil/inch`、规则组菜单、
  `执行/取消` 和 `规则管理器`。
- 文档区：`DocumentTabs` + 平铺的多个 `CanvasView`。每个已打开工程保留自己的
  画布、相机和图层显隐；点击任一画布会同步活动工程、标签页和左侧面板。
- 左侧：`DockPanel` + `LeftDock`。“工程”聚合显示所有已打开工程并展开活动工程；
  “图层”只显示活动工程的图层。
- 底部：`DockPanel` + `PanelTabs`/`StackLayout`，日志和检查结果共用同一个输出区，
  同一时间只显示其中一个。
- `footer`：`StatusBar`，绑定当前会话的状态、DFM 进度和相机缩放。

根对象暴露 `openMenu(name)`、`openDfmManager()` 和 `selectDfmRule(nameOrIndex)`，
供截图/验收命令行调用；
正常用户交互仍通过菜单和控件完成。

## 数据流

```
ODB++ ─► PcbDocument ─► ProjectSession ─┬─► LayerListModel  ─► LayerPanel
                                        ├─► ProjectTreeModel ─► WorkspaceTreeModel ─► ProjectPanel
                                        ├─► DFM 属性/模型     ─► Header/DFM QML
                                        └─► view::Canvas::bind(step, layer)
```

`ProjectSession` 负责把文档实体转换成 QML 能直接消费的属性、模型角色和文案。
QML 只做展示和用户交互；规则校验、阈值换算、结果过滤和导出仍在 C++ 模型中，
便于单元测试和命令行回归。

## DFM 流程

1. `ProjectWorkspace` 打开工程，`ProjectSession` 创建该工程的 DFM controller 和
   生命周期内的编辑/结果模型。
2. 顶部 `规则管理器` 打开 `DfmRuleManager.qml`；所有规则目录、范围、图层选择和
   参数编辑都通过 `DfmRuleEditorModel` 的属性和 `Q_INVOKABLE` 完成。
3. `执行` 调用 `ProjectSession.toggleDfm()`，controller 在后台线程执行检查；
   `ProjectSession` 暴露 `dfmBusy` 和 `dfmProgress` 驱动 UI。
4. 执行完成由 `ProjectWorkspace` 写入日志并显示结果面板；
   `DfmResultsModel` 提供历史、范围、过滤、排序、定位和导出接口。
5. 结果面板中的定位操作通过会话画布绑定和标记层完成，不依赖任何 Widgets 控件。

## 与旧版 Widgets 壳层的差异

- 旧版 `QMainWindow + QQuickWidget` 改为纯 QML `ApplicationWindow + CanvasView`。
- 旧版 `QMdiArea` 的多文档平铺改为纯 QML `GridLayout` 平铺；每个工程保留独立
  画布、Step、图层显隐和相机状态，活动工程由标签页、画布和左侧面板共同切换。
- 旧版 `QDockWidget` 的浮动、拖拽和停靠改为 `SplitView + DockPanel` 可调整大小、
  通过菜单显隐的面板；当前版本没有实现浮动 dock 或拖拽停靠。如果产品需要完整的
  停靠/浮动能力，应新增 QML docking 子系统，而不是重新引入 Qt Widgets。
- 旧版通过 `QWidget::grab()` 截图改为 `QQuickWindow::grabWindow()`；测试使用
  `QQuickRenderControl` 或 `QQuickWindow`，不再使用 `QQuickWidget`。
- 菜单、状态栏、文件对话框和关于对话框全部由 Qt Quick Controls/Dialogs 提供。

## 构建与运行

仓库只使用 `msvc-debug` 和 `msvc-release` 两个预设：

```powershell
.\scripts\dev.ps1 -Configuration Release -Task Build
.\scripts\dev.ps1 -Configuration Release -Task Run
.\scripts\dev.ps1 -Configuration Release -Task Smoke
```

等价底层命令：

```powershell
cmake --preset msvc-release
cmake --build --preset msvc-release --target easy_drc
```

产物：

```text
build/msvc-release/src/app/Release/easy_drc.exe
build/msvc-debug/src/app/Debug/easy_drc.exe
```

`easydrc_deploy_runtime` 会把 KLayout、ODB 核心和 vcpkg 运行库复制到 exe 旁；
`easydrc_deploy_qt` 使用 `windeployqt` 部署 Qt Core/Gui/Qml/Quick/Controls/Dialogs
及平台插件。不要手动复制 Qt DLL，也不要把 Qt `PATH` 拼进启动器。

Codex 默认沙箱会阻止 vcpkg 配置写入和 KLayout/ODB DLL 初始化；`Build`、
`Test`、`Run`、`Smoke` 都应在 escalated/GUI 权限下执行。若出现
`0xC0000142`，先检查权限，不要通过修改 Qt 路径规避。

## 命令行验收选项

```text
--panel 图层          启动时打开“图层”标签
--step pcb            指定启动时显示的 Step
--layer top           指定启动时显示的图层
--hide-dock           启动时隐藏左侧面板
--show-log            启动时打开日志面板
--run-dfm             启动后执行一次 DFM 检查并显示结果面板
--open-menu file      启动后展开文件/视图/帮助菜单
--open-dfm            启动后打开 DFM 规则管理器（需要先打开工程）
--dfm-rule 最小铜宽   打开规则管理器并选中指定规则（名称或序号）
--screenshot out.png  启动后抓取窗口并退出（普通启动 1.8 秒，--run-dfm 时 5 秒）
--size 1600x930       初始窗口尺寸
```

例如：

```powershell
.\scripts\dev.ps1 -Configuration Release -Task Smoke `
  -Screenshot build\smoke-qml-board.png `
  -AppArguments 'D:\work\easy_drc\data\sailwind_nbiot-1'
```

## 测试策略

- `db_tests`：无 GUI，覆盖池、事务、几何、导入器和 DFM 文件/计划。
- `app_unit_tests`：覆盖应用层纯函数，例如 DFM 文件格式和单位换算。
- `render_tests`：Qt Quick 渲染内核和 QML-facing 应用模型；使用
  `QQuickRenderControl` 做离屏像素测试，并加载 `Shell.qml` 做结构 smoke，
  需要图形会话。
- QML Shell 测试应通过 `QQmlComponent`/`QQmlApplicationEngine` 加载
  `qrc:/app/qml/Shell.qml`，用 `objectName` 或 C++ 属性验证绑定；不要查找
  `QWidget`、`QDockWidget`、`QMdiArea` 或 `QQuickWidget`。

同一时间只运行一个构建或测试任务，避免 MSBuild 和 `windeployqt` 争用输出。

## 扩展约定

- 新面板：在 `qml/panels/` 放纯 QML 组件，在 C++ 会话/模型中增加属性或
  `Q_INVOKABLE`，不要在 QML 里直接读 `PcbDocument`。
- 新菜单动作：在 `MainMenuBar.qml` 或 `HeaderControls.qml` 中注册，调用会话模型；
  不要在应用层新增 Widgets 窗口。
- 新视觉令牌：只改 `Theme.qml`，不要在组件里散落颜色和字号。
- 新 DFM 视图：优先扩展 `DfmRuleEditorModel`/`DfmResultsModel` 的可测试接口，
  QML 只做绑定和布局。
- 新 QML 类型：在 `qml_types.cpp` 注册，不要在 `main.cpp` 和测试入口各维护一份。
- 不要把 `Qt6::Widgets`、`Qt6::QuickWidgets` 或 `QApplication` 加回应用目标；
  CMake 配置和 `dumpbin /DEPENDENTS` 都应保持无 Widgets 依赖。
