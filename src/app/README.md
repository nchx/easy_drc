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
| `main_window.*` | 原生主窗口、菜单栏、状态栏、停靠面板与多文档区 |
| `dfm/` | 规则管理器、后台检查、结果明细与规则组和报告的导入导出 |
| `session/project_workspace.*` | 打开的工程、活动工程、窗口显示单位与日志 |
| `qml/Main.qml` | 单个文档视图 |
| `qml/Theme.qml` | 颜色、字号、尺寸令牌（QML singleton） |
| `qml/panels/` | `LeftDock`、`ProjectPanel`、`LayerPanel`、`CanvasView`、`LogPanel` |
| `qml/components/` | 可复用控件：勾选框、文字/工具条按钮、树行、图层行、标签条 |

## 数据流

```
ODB++ ─► PcbDocument ─► ProjectSession ─┬─► LayerListModel  ─► LayerPanel
                                        ├─► ProjectTreeModel ─► ProjectPanel
                                        ├─► 状态栏/规则组文案  ─► MainWindow
                                        └─► view::Canvas::bind(step, layer)
```

QML 不持有 `PcbDocument` 指针，也不直接读实体；所有“文档 → 界面”的换算都在
`ProjectSession` 内完成。界面组件只接收简单的属性/模型角色，因而可以独立复用。

## ProjectSession（QML 侧看到的接口）

| 成员 | 说明 |
| --- | --- |
| `jobName` / `documentTitle` / `sourcePath` | 工程名、子窗口标题、来源路径 |
| `stepName` / `revisionLabel` / `boardBoundsMm` | 当前 Step、修订徽标、板框包络（mm） |
| `layers` | 图层列表模型（`key/name/visible/color/active/type/count`） |
| `tree` | 工程树模型（`label/detail/badge/kind/depth/expanded/...`） |
| `activeLayer` | 图层面板的活动层，用于选中状态与规则栏 |
| `unit` / `ruleGroupName` / `ruleButtonText` | 顶部显示单位与规则组 |
| `statusSummary` | 导入摘要文案（显示对象/缺失对象） |
| `attachCanvas(QObject*)` | 连接画布的公共相机 |
| `bindLayer(QObject*, const QString&)` | 按当前 Step 和原始层名绑定一个图层渲染项 |
| `fitView()` | 适配板框 |
| `activateLayer(row)` / `setLayerVisible(row, visible)` | 图层交互 |
| `showAllLayers()` / `hideAllLayers()` / `invertLayers()` | 全部显示、全部隐藏、反选 |
| `toggleTreeNode(row)` / `activateStep(name)` | 工程树交互 |
| `setRuleGroup(name)` | 标题栏规则组下拉 |

图层面板的勾选决定画布叠加的图层，初次打开时仅勾选初始活动层。单击层名可选中活动层。全部显示、全部隐藏和反选会一次更新勾选状态，切换 Step 时保留已有层的勾选状态。图层使用各自的色标和独立的曝光遮罩，共用平移和缩放。

## 界面状态与约定

- 主窗口默认最大化，标题栏使用系统的窗口按钮。顶部菜单栏横跨主窗口，
  `+` 可打开 ODB++ 目录或归档，右侧可切换 `mm / mil / inch`。
- 每个工程拥有独立的子窗口、Step、图层显隐和相机。打开多个工程时自动平铺，
  也可通过 `视图` 菜单平铺、层叠或切换活动视图。重复打开同一路径会激活原子窗口。
- `工程 / 图层` 和 `日志` 可拖动停靠、浮动或关闭，通过 `视图` 菜单重新显示。
  工程树与图层面板跟随活动视图。导入失败时自动显示日志。
- 侧栏：`工程 / 图层` 两个标签（截图命名），
  `工程` 为 ODB++ Steps/器件/网络/3D 模型/参考结构/空间约束树，
  `图层` 为图层清单与批量显隐操作。
- 画布工具条可切换顶视和镜像底视、叠加参考板框及适配视图。测量时依次点击两点，
  按 Esc 或右键清除标记。开启联动后，点击工程树中的器件或网络会在对应 Step 上定位。
- 底部状态栏显示活动 Step、对象数及缩放比例。

## 复用方式

- 新增一个侧栏面板：在 `qml/panels/` 放纯展示组件，向 `ProjectSession`
  增加 `Q_PROPERTY`/模型，在 `LeftDock` 的 `StackLayout` 与 `PanelTabs`
  中注册新的标签值；不要在面板里直接读 `PcbDocument`。
- 新增主窗口菜单动作时，在 `MainWindow::buildMenus` 中注册。
- 新增视觉令牌：只改 `Theme.qml`；不要在组件里写死颜色/字号。

## 构建与运行

```powershell
cmake --preset msvc-release
cmake --build build/msvc-release --config Release --target easy_drc

# 运行（Qt 运行库的 bin 目录需要可发现；SDK/vcpkg 运行库已复制到 exe 旁）
.\build\msvc-release\src\app\Release\easy_drc.exe
```

### VS Code：状态栏播放按钮 / F5

`.vscode/` 已按本机环境配置好（仓库策略忽略该目录，换机器需同步修改路径）：

- **CMake 预设**：状态栏选择 `msvc-release`，先生成一次（Build）。生成后
  CMake Tools 才能拿到可执行目标列表。`app/` 迁到 `src/app/` 后产物的路径
  变了，需要重新生成/配置一次，旧的启动目标路径会失效。
- **状态栏 ▶（CMake Tools 启动按钮）**：第一次点击会弹出启动目标列表，
  选择 `easy_drc`；也可以执行命令面板的
  `CMake: Set Launch/Debug Target` → `easy_drc`。CMake Tools 会把选择
  记在 VS Code 工作区状态里，之后点击 ▶ 直接运行。启动环境与参数由
  `cmake.debugConfig` 提供 Qt bin 的 PATH。程序启动后可从文件菜单打开工程。
  **如果 ▶ 启动的是 `db_tests`，说明启动目标仍指向单元测试**，需要按上面的
  方式改成 `easy_drc`；否则窗口不会出现（测试执行完就退出）。
- **备用入口**：命令面板 `Tasks: Run Task` → `运行 easy_drc (Release)`；
  该任务会先构建，再带上 Qt PATH 启动，不依赖 CMake Tools 的启动目标选择。
- **F5**：`launch.json` 提供 `easy_drc (Release)` 与 `easy_drc (Debug)`
  两条配置，都会先构建。两个构建目录当前都已启用
  `EASYDRC_BUILD_VIEWER=ON`；如果从空目录重新配置，请给对应 preset 加
  `-DEASYDRC_BUILD_VIEWER=ON`（CMake Tools 在缓存里保留该开关）。
- **Qt not found**：`qt-core.additionalQtPaths` 已指向本机
  `.../6.9.3/msvc2022_64/bin/qtpaths.exe`，重载 VS Code 窗口后 Qt 状态栏
  会重新识别。
- **运行库**：`easy_drc` 的 POST_BUILD 会把 KLayout、
  `easydrc_odb_core.dll` / `easydrc_odb_utils.dll`、protobuf / abseil
  复制到 exe 旁，因此不再依赖 PATH 里的 SDK/vcpkg 目录；Qt DLL 由
  `windeployqt` 部署到同一目录。
- 构建任务：`Ctrl+Shift+B` 默认执行 `build easy_drc (Release)`。

调试/截图选项：

```
--panel 图层          启动时打开“图层”标签
--hide-dock           启动时隐藏侧栏（视图菜单的勾选状态同步为未选中）
--open-menu file      启动后展开标题栏菜单（file|view|help），用于截图/验收
--screenshot out.png  1.8s 后抓取窗口并退出
--size 1600x930       初始窗口尺寸
```

## DFM 检查

1. 打开工程，在顶部选择规则组，点击「规则管理器」。左侧按类型展示全部规则，点击名称可查看属性和参数说明，勾选后才参与检查。
   - 铜层规则可同时勾选多个图层，共用分级阈值和报告选项，各层分别检查。SMD 间距的「全选」会跟随所选 Step 的全部有效铜层。钻孔规则直接读取 Step 的加工孔。
   - 点击「新增范围」可为同一规则的其他图层或 Step 设置不同参数。目录复选框控制整条规则，多个范围可分别启用。相同 Step 下参数一致的图层会在重开时合并显示。
   - 红、黄、绿阈值内部保存为 DBU，输入和展示跟随顶部显示单位并四舍五入到 DBU。阈值满足 0 < 红 ≤ 黄 ≤ 绿，实测达到绿色阈值时不产生明细。
   - 最小铜宽可分别启用颈缩和尖刺检查，并可设置缺陷区域面积过滤百分比。面积过滤后没有保留结果时，界面会明确说明这不等同于版图中没有更窄铜。
2. 点击「保存规则组」后，当前工程使用该组。新建和复制会在保存时生成新组。规则组 V3 JSON 明确保存 DBU；旧版 mm 参数只在导入时转换一次。规则组保存在当前工程会话中，跨会话复用请导出 JSON，再在目标工程中导入并核对图层。
3. 点击「执行」。检查结果默认显示全部范围，按每条规则的报告方式筛选。切到「全部」可以查看所有违规、警告和提示。「导出全量」不受当前筛选影响。
4. 点击明细行可在画布定位，按 Esc 清除标记。选择具体范围可查看最小值和覆盖信息。机器 JSON 同时提供明确的 DBU/DBU² 字段与旧版兼容字段，HTML/CSV 使用当前显示单位并保留缺陷区域内的孔。工程或规则组变更后，过期记录仅供查看和导出。

## 后续可接

- 文件菜单的保存和另存为 ODB++。
