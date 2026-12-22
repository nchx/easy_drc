# src/app — 纯 QML 应用壳层

`src/app` 是 EasyDRC 的最外层桌面应用，负责把 ODB++ 文档内核、DFM 检查
内核、二维渲染项和 Qt Quick 3D 板体组织成可交互的 QML 界面。应用入口使用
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
src/view（Canvas / BoardGeometry）+ src/board3d / src/db / src/io / DFM 核心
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
| `../view/board_geometry.*` | 把 `board3d::BoardMesh` 原位上传为 `QQuick3DGeometry`，保留 UV 和顶面、底面、外壁、孔壁材质分组 |
| `dfm/controller.*` | DFM 后台任务、规则组状态和历史记录 |
| `dfm/rule_editor.*` | QML 规则编辑器模型：规则目录、范围、图层、校验和保存 |
| `dfm/results_model.*` | QML 结果面板模型：历史、范围、过滤、排序、定位和导出 |
| `qml/Shell.qml` | `ApplicationWindow` 根窗口和 Shell 布局 |
| `qml/shell/MainMenuBar.qml` | 文件/视图/工具/帮助菜单及右侧工程操作区 |
| `qml/shell/HeaderControls.qml` | 打开工程、显示单位、规则组、执行 DFM、规则管理器 |
| `qml/shell/DocumentTabs.qml` | 直接消费 `ProjectWorkspace.documentViews`，页签与文档区窗格一一对应 |
| `qml/shell/DockPanel.qml` | QML 面板容器，标题由业务面板标签条提供 |
| `qml/shell/StatusBar.qml` | Step、对象数、缺失数、DFM 进度和缩放信息 |
| `qml/panels/` | `LeftDock`、工程树、图层、`CanvasView`、`Board3DView`、日志等业务面板 |
| `qml/features/dfm/` | 纯 QML 的 DFM 规则管理器和结果面板 |
| `qml/components/` | 可复用 QML 控件、树行、图层行和标签条 |
| `qml/Theme.qml` | 颜色、字号、间距等设计令牌（QML singleton） |

## QML Shell 结构

`Shell.qml` 的根是 `ApplicationWindow`，主要区域如下：

- `menuBar`：`MainMenuBar`，菜单动作直接调用 `ProjectWorkspace`/`ProjectSession`
  的属性和 `Q_INVOKABLE`，不再使用 `QMenuBar`/`QAction`。`工具 → 创建3D模型`
  使用真实的 QML `Action`，无工程、没有有效 Step 或目标正在构建时禁用。
- 顶部操作区：`HeaderControls` 提供 `+` 打开工程、`mm/mil/inch`、规则组菜单、
  `执行/取消` 和 `规则管理器`。
- 文档区：`DocumentTabs` + 按视图平铺的窗格，二者都直接绑定同一份
  `ProjectWorkspace.documentViews`。每个工程有一个 2D 视图，生成并打开板体后
  为每个模型增加独立的 3D 视图；页签与窗格一一对应。2D 与多个 3D 模型可以
  并列平铺，`视图 → 平铺方式` 提供自动网格、水平平铺和垂直平铺。点击页签或
  窗格切换活动视图及对应模型，不会自动改动工程树选中项。页签关闭按钮只关闭
  对应视图，工程、模型、网格和其他视图都会保留；关闭 2D 视图后可通过工程节点
  右键菜单显式重新打开，不会被切换工程或重新打开同路径自动复活。删除模型才会
  移除其 3D 视图。文档窗格使用按 `viewKey` 增量同步的稳定模型；增删其他视图或
  工程时只插入/移除对应窗格，不会重建已有 2D/3D 视图。
- 左侧：`DockPanel` + `LeftDock`。“工程”聚合显示所有已打开工程并展开活动工程；
  “图层”只显示活动工程的图层。
- 底部：`DockPanel` + `PanelTabs`/`StackLayout`，日志和检查结果共用同一个输出区，
  同一时间只显示其中一个。
- `footer`：`StatusBar`，绑定当前会话的状态、DFM 进度和相机缩放。

根对象暴露 `openMenu(name)`、`create3DModel()`、`set3DView(preset)`、
`openDfmManager()` 和 `selectDfmRule(nameOrIndex)`，供截图/验收命令行调用；
正常用户交互仍通过菜单和控件完成。

## 3D 板体流程

1. 当前工程和 Step 满足创建条件时，可通过「工具 → 创建3D模型」或
   `Ctrl+Shift+3` 开始后台构建。该命令总是强制重建现有模型。成功发布后增加或
   激活对应模型的 3D 视图；原有 2D 和其他 3D 视图保留。若构建期间用户已切换
   工程、Step 或视图，则在后台完成时只添加非活动视图，不抢焦点或改动工程树
   选中项。
2. 厚度可靠时直接使用源厚度。缺少可靠厚度时，对话框显示 Step、来源和原因，
   并提供输入值、`1.6 mm` 预览和取消。1.6 mm 只作用于当前派生模型。
3. 后台构建先从 ODB++ 板框、BOARD 层栈、Drill/Rout 图元形成预处理区域，再由
   OCCT 生成闭合 B-Rep，并从同一实体生成显示网格。层栈完整时，Drill 的
   `START_NAME`/`END_NAME` 用于识别贯通孔、盲孔、埋孔和有限深度槽。ROUT 的
   Line、Arc、Flash、Surface 按刀具扫掠或轮廓解释，与板框重合的外偏刀路作为
   轮廓证据过滤，同层仍有材料核心的内部刀路继续切削。OCCT 构造、实体校验、
   闭合检查或测量失败会使构建失败，不会以显示网格替代实体成功。层栈缺失、孔
   跨度冲突或 ROUT 缺刀具/几何畸形时，模型保留可确认板体并标记为预览。
   ROUT 参考材料用一次性贯通刀具并集生成，局部证据通过板材边界网格索引和预
   排序点包含测试判定，不逐项扫描完整板材布尔。
   小图使用 `BRepCheck_Analyzer` 做结构校验；总 wire 数超过 128 时不运行大型
   单 shape Analyzer，改为逐 SOLID 检查单 SHELL、Shell Closed/Orientation、
   EDGE→FACE 二面入射和 `BRepGProp` 体积/面积。`BuildStats` 保留 build、validate、
   mesh、readback 与 manifold 阶段耗时，以及 B-Rep wire/shell/face/edge 计数。
   工程树的「3D 模型」节点可打开、查看属性和删除，属性中包含 B-Rep
   有效性、实体数、壳数、面数、边数、体积和表面积，以及贯通/盲/埋孔、有限深度
   槽、已解释/未解释 ROUT 和异常边统计。打开节点或页签只恢复展示，不启动构建。
   关闭 3D 视图会销毁对应 QML 场景实例，但模型、B-Rep、网格、双面贴图和相机
   状态仍由 `ProjectSession` 持有的 `Board3DModelPresentation` 保留；重新打开
   直接复用这些资源，不会重建 OCCT 或贴图。唯一可再次构建现有模型的用户入口是
   「工具 → 创建3D模型」。删除才移除派生模型、资源及对应视图。
4. `Board3DView` 默认斜视适配。左键旋转，拖动可翻到底面；中键或
   `Shift + 左键` 平移；滚轮缩放；`F` 适配，`Home` 斜视，`1` 顶视，`2` 底视；
   预设视角会按当前窗格比例重新适配。3D 缩放始终以板体中心为相机目标，2D
   滚轮缩放始终以当前 Step 的权威板体或要素包络中心为锚点。3D 标题与操作提示使用半透明底板、
   `NativeRendering` 和完整字形 hinting，避免直接叠在动态背景上发虚。
5. 不可变 `BoardBRep` 是 3D 板体的模型真值。显示网格从 OCCT 三角化和拓扑读取，
   OCCT `IMeshTools_Parameters` 使用并行的 Delabella 算法、固定角度容差和板框
   线性容差；KLayout 区域只用于构造 B-Rep 和提供独立面积参考，不替代 OCCT 测量。
   几何顶点使用板框中心相对的局部 mm 坐标，顶面 `Z=0`、底面 `Z=-T`。
   `BoardGeometry` 只负责上传位置、法线、UV 和 32 位索引，并以 Qt Quick 3D
   subset 保留四类材质。
6. 双面外观在板体 worker 内生成。图层按 BOARD 矩阵类型和 ROW 选择最外层铜、
   对应阻焊和丝印，复用 `readLayer` / `LayerCache` 的图元、画序与极性，
   正确处理负片和阻焊开窗，再按板体轮廓裁掉板外图元。纹理默认 24 px/mm
   以保留细小丝印和文字，单边和总像素数分别限制为 4096 与 16M。
7. 顶面与底面使用同一板坐标方向，底面只通过相机翻面观察，不做额外的水平
   镜像。后台完成后，UI 线程通过稳定的 `BoardSurfaceTextureData` 更新两张
   `RGBA8` 贴图。任一面缺层、负片 Profile 不完整或生成失败时只让该面使用单色
   材质，另一面仍可独立显示，模型属性保留纹理状态。
8. 3D 数据刷新采用事件驱动。`QtConcurrent` 完成后由 `QFutureWatcher::finished`
   回到 UI 线程发布结果，再依次发出模型、几何和贴图变更信号，QML 只响应这些
   状态通知；生产路径不轮询。`--create-3d --screenshot` 的验收等待同样监听
   会话信号，只保留 60 秒超时和最终抓屏前的一次渲染稳定等待。每个模型使用
   独立的 `Board3DModelPresentation` 承载几何、双面贴图和会话内相机状态；
   这些资源由 `ProjectSession` 持有并随模型会话存活。关闭 View 销毁该 View
   对应的 QML 场景实例，不销毁 presentation 或清空其中的几何、贴图和相机状态；
   重新打开直接复用 presentation，直到删除模型或关闭工程才释放。

## STEP 导出

1. 活动视图为 3D 时，可从「文件 → 导出当前 3D 模型为 STEP…」导出当前模型；
   工程树中任意已构建的 3D 模型也可通过右键「导出 STEP…」指定导出。入口只在
   模型处于非错误状态且具有有效、闭合 OCCT B-Rep 时启用。Preview 模型允许导出，
   未展开的子 Step 或畸形加工记录会保留在日志中；错误模型和缺失实体不会被
   伪装成可导出的 STEP。
2. Shell 使用 Qt Quick `FileDialog.SaveFile` 选择本地目标，默认文件名为
   “工程-Step.step”，过滤 `.step` / `.stp`，并由原生保存对话框处理已有文件
   覆盖确认。Unicode 和空格路径通过 `QUrl → QString → std::filesystem::path`
   传递，不经过本地窄字符编码转换。
3. `BoardModelController` 使用独立的 `QFutureWatcher` 和 `exportBusy` 状态在
   `QtConcurrent` 工作线程中调用 `board3d::export_step`。导出与模型构建、贴图
   任务互不占用 busy；工作线程只捕获不可变 `BoardBRepPtr`、目标路径和值参数，
   不捕获 Record、QObject 或 QML 对象。工程关闭会断开 watcher 和完成回调，已
   捕获的 B-Rep 快照仍由共享所有权保证安全。
4. 成功后才更新当前会话的最后成功路径、文件大小和提示；失败或拒绝会保留上次
   成功路径与文件大小，不破坏已有目标文件，并把错误写入工程日志。最后导出路径
   不写入 `BoardModelManifest`。关闭 3D View 不会删除 B-Rep，工程树仍可导出，
   也不会触发重建；只有「工具 → 创建3D模型」会显式重建，删除模型才会禁用导出。
   源数据变化后的过期模型仍可导出已保留的上次几何，但日志和完成提示会明确标记
   “已过期”和“上次构建模型”，避免被误认为包含最新源数据。
5. STEP 使用 AP242、毫米单位和最终板体 OCCT B-Rep，因此已成功解释的贯通孔槽、
   盲孔、埋孔、有限深度槽和 ROUT 切削都会体现在导出实体中。导出内容是结果实体，
   不包含制造工序树或独立 ROUT 工序对象。铜、阻焊和丝印仍是双面显示纹理，
   不进入 STEP 实体。

## 数据流

```
ODB++ ─► PcbDocument ─► ProjectSession ─┬─► LayerListModel  ─► LayerPanel
                                        ├─► ProjectTreeModel ─► WorkspaceTreeModel ─► ProjectPanel
                                        ├─► DFM 属性/模型     ─► Header/DFM QML
                                        ├─► view::Canvas::bind(step, layer)
                                        ├─► OCCT BoardBRep + BoardMesh
                                        │       └─► view::BoardGeometry          [UI]
                                        └─► render_board_surfaces(BoardSurfaceInput)  [worker]
                                                          │
                                                          ▼
                                            view::BoardSurfaceTextureData          [UI]
                                                          │
                                                          ▼
                                                     Qt Quick 3D Model

BoardBRep ─► board3d::export_step ─► STEP AP242 文件 [QtConcurrent worker]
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
`easydrc_deploy_qt` 使用 `windeployqt` 部署 Qt Core/Gui/Qml/Quick/Quick3D/
Controls/Dialogs 及平台插件。不要手动复制 Qt DLL，也不要把 Qt `PATH`
拼进启动器。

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
--open-menu file      启动后展开文件/视图/工具/帮助菜单
--create-3d           通过真实 QML Action 触发“创建3D模型”
--3d-view oblique     自动截图使用的 3D 视角（oblique/top/bottom，默认 oblique）
--open-dfm            启动后打开 DFM 规则管理器（需要先打开工程）
--dfm-rule 最小线宽   打开规则管理器并选中指定规则（名称或序号）
--screenshot out.png  启动后抓取窗口并退出。与 --create-3d 同用时等待模型就绪，
                      就绪后再切换视角并抓屏；60 秒未就绪或构建失败时非零退出
--size 1600x930       初始窗口尺寸
```

例如：

```powershell
.\scripts\dev.ps1 -Configuration Release -Task Smoke `
  -Screenshot build\smoke-qml-board.png `
  -AppArguments @('D:\work\easy_drc\data\sailwind_nbiot-1')
```

板体自动化截图应使用真实菜单动作并等待异步网格发布：

```powershell
.\scripts\dev.ps1 -Configuration Release -Task Smoke `
  -Screenshot build\smoke-board3d-top.png `
  -TimeoutSec 90 `
  -AppArguments @('--create-3d', '--3d-view', 'top',
                  'D:\work\easy_drc\data\sailwind_nbiot-1')
```

`--create-3d` 会在打开工程前关闭 3D 模型清单持久化，因此自动验收不会写入或
覆盖用户的真实模型清单。缺少可靠厚度时自动截图不会擅自选择预览值，而是失败
退出；需要预览时应在交互界面明确点击“以 1.6 mm 预览”。`Smoke` 默认进程
超时为 30 秒，而应用内部最多等待 60 秒，因此 3D 自动截图需要传入更大的
`-TimeoutSec`。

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
