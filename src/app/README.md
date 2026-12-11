# src/app — EasyDRC 应用壳层

这一层是仓库最外层的“应用”，只负责把文档内核（`src/db`）、ODB++ 导入
（`src/io`）、Qt Quick 渲染项（`src/view`）组织成一个可交互的桌面程序。
依赖方向是单向的：

```
src/app/  ──►  src/view（BoardLayer 渲染项）──►  src/db / src/io
```

`src/app/` 不实现几何、解析或渲染算法；`src/db`、`src/io`、`src/view` 也不知道标题栏、菜单和侧栏的存在。

![工程面板](preview/project-panel.png)

![图层面板](preview/layer-panel.png)

![文件菜单](preview/file-menu.png)

## 目录

| 路径 | 职责 |
| --- | --- |
| `main.cpp` | 命令行、ODB++ 导入、QML 类型注册、窗口与截图 |
| `session/project_session.*` | 应用会话：文档所有权、当前 Step/图层、状态栏文案、画布绑定、视图适配 |
| `session/layer_list_model.*` | “图层”面板的 `QAbstractListModel`（显隐、活动层、色标） |
| `session/project_tree_model.*` | “工程”树的扁平 `QAbstractListModel`（展开/折叠、选中、徽标） |
| `session/window_helper.*` | 无边框窗口的原生拖动/8 向缩放桥 |
| `qml/Main.qml` | 窗口骨架：标题栏 + 侧栏 + 画布 + 状态栏 |
| `qml/Theme.qml` | 颜色、字号、尺寸令牌（QML singleton） |
| `qml/bars/` | `TitleBar`、`StatusBar` |
| `qml/panels/` | `LeftDock`、`ProjectPanel`、`LayerPanel`、`CanvasView` |
| `qml/components/` | 可复用控件：菜单、勾选框、文字按钮、树行、图层行、标签条、窗口按钮等 |

## 数据流

```
ODB++ ─► PcbDocument ─► ProjectSession ─┬─► LayerListModel  ─► LayerPanel
                                        ├─► ProjectTreeModel ─► ProjectPanel
                                        ├─► 状态栏/规则组文案  ─► StatusBar / TitleBar
                                        └─► view::Canvas::bind(step, layer)
```

QML 不持有 `PcbDocument` 指针，也不直接读实体；所有“文档 → 界面”的换算都在
`ProjectSession` 内完成。界面组件只接收简单的属性/模型角色，因而可以独立复用。

## ProjectSession（QML 侧看到的接口）

| 成员 | 说明 |
| --- | --- |
| `jobName` / `documentTitle` / `sourcePath` | 工程名、标签页标题、来源路径 |
| `stepName` / `revisionLabel` / `boardBoundsMm` | 当前 Step、修订徽标、板框包络（mm） |
| `layers` | 图层列表模型（`name/visible/color/active/type/count`） |
| `tree` | 工程树模型（`label/detail/badge/kind/depth/expanded/...`） |
| `activeLayer` / `activeLayerVisible` | 画布当前层及其显隐 |
| `activePanel` / `leftDockVisible` | 侧栏当前标签、整体显隐（视图菜单共用） |
| `unit` / `ruleGroupName` / `ruleButtonText` | 状态栏单位、标题栏规则组 |
| `statusSummary` | 导入摘要文案（显示对象/缺失对象） |
| `attachCanvas(QObject*)` | QML 的 `BoardLayer` 就绪后绑定；参数为 `QObject*` 以便 QML 直接传项 |
| `fitView()` | 适配板框 |
| `activateLayer(row)` / `setLayerVisible(row, visible)` | 图层交互 |
| `showAllLayers()` / `hideAllLayers()` / `invertLayers()` | 全选/全不选/反选 |
| `toggleTreeNode(row)` / `activateStep(name)` | 工程树交互 |
| `setRuleGroup(name)` | 标题栏规则组下拉 |

## 界面状态与约定

- 标题栏：`EasyDRC` 品牌、`文件 / 视图 / 帮助`（按要求放在文件之后）、
  文档标签、规则组下拉、执行、规则组管理、窗口按钮。
- 文件菜单：`打开目录`、`打开归档` ｜ `保存`、`另存为 ODB++` ｜ `关闭工程`。
  只复刻入口；打开/保存/关闭的实现不在本阶段。
- 视图菜单：勾选项 `工程 / 图层`，与侧栏关闭按钮共用
  `ProjectSession.leftDockVisible`。
- 侧栏：`工程 / 图层` 两个标签（截图命名），
  `工程` 为 ODB++ Steps/器件/网络/3D 模型/参考结构/空间约束树，
  `图层` 为图层清单与全选/全不选/反选。
- 图层显隐与活动层都是模型状态；点击行切换活动层，勾选框切换显隐。
  渲染内核当前是单层设计：画布显示活动层，隐藏活动层会隐藏画布；
  其他层的显隐先作为会话状态保存，多图层合成留待渲染层扩展。
- 画布右上角：`顶视 / 参考板框 / 测量 / 适配 / 联动`；`适配` 可用，
  参考板框按板框包络绘制线框。

## 复用方式

- 新增一个侧栏面板：在 `qml/panels/` 放纯展示组件，向 `ProjectSession`
  增加 `Q_PROPERTY`/模型，在 `LeftDock` 的 `StackLayout` 与 `PanelTabs`
  中注册新的标签值；不要在面板里直接读 `PcbDocument`。
- 新增一个下拉菜单：给 `AppMenuButton` 传 `items` 数组
  （`item / check / separator`），在 `onActionTriggered` 中解释动作；
  菜单项、分隔线、快捷键和勾选样式自动一致。
- 新增视觉令牌：只改 `Theme.qml`；不要在组件里写死颜色/字号。
- 新增窗口级控件：沿用 `TextButton`、`ToolbarButton`、`WindowControlButton`，
  避免另起一套 hover/禁用/圆角规则。

## 构建与运行

```powershell
cmake --preset msvc-release
cmake --build build/msvc-release --config Release --target pcb_viewer

# 运行（Qt 运行库的 bin 目录需要可发现；SDK/vcpkg 运行库已复制到 exe 旁）
.\build\msvc-release\src\app\Release\pcb_viewer.exe .\data\sailwind_nbiot-1
```

### VS Code：状态栏播放按钮 / F5

`.vscode/` 已按本机环境配置好（仓库策略忽略该目录，换机器需同步修改路径）：

- **CMake 预设**：状态栏选择 `msvc-release`，先生成一次（Build）。生成后
  CMake Tools 才能拿到可执行目标列表。`app/` 迁到 `src/app/` 后产物的路径
  变了，需要重新生成/配置一次，旧的启动目标路径会失效。
- **状态栏 ▶（CMake Tools 启动按钮）**：第一次点击会弹出启动目标列表，
  选择 `pcb_viewer`；也可以执行命令面板的
  `CMake: Set Launch/Debug Target` → `pcb_viewer`。CMake Tools 会把选择
  记在 VS Code 工作区状态里，之后点击 ▶ 直接运行。启动环境与参数由
  `cmake.debugConfig` 提供（Qt bin 的 PATH、示例工程参数）。
  **如果 ▶ 启动的是 `db_tests`，说明启动目标仍指向单元测试**，需要按上面的
  方式改成 `pcb_viewer`；否则窗口不会出现（测试执行完就退出）。
- **备用入口**：命令面板 `Tasks: Run Task` → `运行 pcb_viewer (Release)`；
  该任务会先构建，再带上 Qt PATH 启动，不依赖 CMake Tools 的启动目标选择。
- **F5**：`launch.json` 提供 `pcb_viewer (Release)` 与 `pcb_viewer (Debug)`
  两条配置，都会先构建。两个构建目录当前都已启用
  `EASYDRC_BUILD_VIEWER=ON`；如果从空目录重新配置，请给对应 preset 加
  `-DEASYDRC_BUILD_VIEWER=ON`（CMake Tools 在缓存里保留该开关）。
- **Qt not found**：`qt-core.additionalQtPaths` 已指向本机
  `.../6.9.3/msvc2022_64/bin/qtpaths.exe`，重载 VS Code 窗口后 Qt 状态栏
  会重新识别。
- **运行库**：`pcb_viewer` 的 POST_BUILD 会把 KLayout / OdbDesign /
  protobuf / abseil 复制到 exe 旁，因此不再依赖 PATH 里的 SDK/vcpkg 目录；
  Qt DLL 仍由启动配置的 PATH 或系统 PATH 提供。
- 构建任务：`Ctrl+Shift+B` 默认执行 `build pcb_viewer (Release)`。

调试/截图选项：

```
--panel 图层          启动时打开“图层”标签
--hide-dock           启动时隐藏侧栏（视图菜单的勾选状态同步为未选中）
--open-menu file      启动后展开标题栏菜单（file|view|help），用于截图/验收
--screenshot out.png  1.8s 后抓取窗口并退出
--size 1600x930       初始窗口尺寸
```

## 后续可接

- 文件菜单的真实打开/保存/另存为 ODB++/关闭工程（当前为入口占位）。
- 多图层合成渲染，让每个图层的勾选都直接作用于画布。
- 工程树中器件/网络的选中与画布联动（`联动` 目前是视觉状态）。
- 规则执行与规则组管理对话框（`执行`/`规则组管理` 当前为入口占位）。
