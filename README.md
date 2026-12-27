# EasyDRC

**PCB 设计检查工具**

当前版本：**V0.1.0-beta**（Windows x64）

EasyDRC 是一款本地运行的 PCB 设计检查工具，具备电气和DFM相关的检查能力。它直接读取 ODB++ 工程资料，提供 2D / 3D 板图查看、对象拾取与网络高亮、基于规则组的几何检查，以及 JSON / HTML / CSV 检查报告导出。解析、渲染和检查全部在本机完成，不依赖云端服务。主要目标时帮助工程师在设计完成之后，即时发现问题，帮助板厂实现全自动的CAM处理，降低工程费用。

后续计划：

* 与Agent的交互
* 基于仿真(SIPI、热 )的checklist检查
* 更加丰富的DFM规则
* 3D装配检查
* 一键比价功能与订单管理功能
* 支持带弧多边形的2D几何引擎，替代klayout

> V0.1.0-beta 为公开测试版本：功能可用，但界面、规则算法、规则文件和命令行选项仍可能变化。用于正式投产前，请用实际板厂的工艺能力复核规则阈值和临界结果。

## 功能

### ODB++ 导入与导出

- 打开 ODB++ 目录，或 `.tgz`、`.tar.gz`、`.tar`、`.zip`、`.gz`、`.gzip`、`.Z`、`.z` 归档文件。
- 自动识别根 Step，可切换 Step 和图层；导入诊断写入日志面板。
- 将工程导出为完整 ODB++ 归档（`.tgz`），包含全部 Step 与附加文件；不能在已打开源工程目录内覆盖保存。
- 同时打开多个工程，每个工程保留独立的 Step、图层显隐、视图与 DFM 规则组；支持标签页和多文档平铺。

### PCB 生产资料包

打开 ODB++，切换到单板 Step，选择「文件 → 导出 PCB 生产资料包 (.zip)…」。选择源工程外的目录，程序从当前文档版本导出全部支持的制造层，自动生成独立的 PCB-xxxxxx.zip。图层显隐和查看方向不影响输出。程序在发布前回读 ZIP，并将每个成员的 SHA-256 与打包前的文件比较。日志显示成功路径或阻断原因。

| 内容 | 交付约定 |
|---|---|
| Gerber | 铜层按物理叠层从 L01 向下编号，正反面用 Top 和 Bot 标识。文件使用 X2 文件用途、极性及单板属性。以阻焊开窗表达负极性阻焊文件。锡膏和丝印按存在的源层输出。 |
| Profile.gbr | 成品板框及内切口，按 0.05 mm 线的中心解释。仅接收与板框相符的 ROUT 证据，不输出数控铣床刀路。 |
| Excellon | PTH 和 NPTH 分开，按起止铜层编号分组。毫米、绝对坐标、显式小数点、成品孔径，直槽用 G85。生产刀径补偿由板厂决定。 |
| board.gbrjob | 各 Gerber 文件与层用途的映射。 |
| fabrication.json | 当前 Step、修订号、源指纹、层叠、未输出层、孔槽数量、文件摘要和复核提示。层叠厚度来自源资料，不能替代板厂确认的压合方案。 |

当板框与独立铣削无法区分、叠层或孔跨层不完整、镀孔类型不明、同跨度重复孔、弧形槽、控深槽、未转轮廓文字或层用途冲突时，禁止生成生产包。普通图层导出仍可用于单层排查。未自动验证整板网表、阻抗、阻焊开窗约定或特定工厂的 DFM 规则。投产前须复核成品板厚、材料、铜厚、表面处理、阻焊和丝印、特殊加工、公差及电测要求。请让板厂确认 G85 和文件极性约定。

### Gerber 图层导出

打开工程，切到不含子板实例的 Step，在「文件 → 导出 Gerber 图层…」中勾选图层，选择源工程以外的输出目录。程序会新建独立的 `Gerber-xxxxxx` 子目录，每个选中图层生成一个 `.gbr`，另附 `export-report.json`。导出使用当前文档的几何数据，保留原点和底层方向，不受视图显隐和缩放影响。

- 输出为毫米制扩展 Gerber，绝对坐标 4.6。数据库网格为 2 nm，每毫米 500,000 DBU，单轴范围约 ±4,295 mm。坐标按整数转换，轮廓曲线的离散误差需单独考虑。板框使用 0.05 mm 笔宽，按中心线解释。
- 支持信号层、电源地层、混合层、阻焊、锡膏、丝印图形和板框。负曝光按绘制顺序处理。整层铜负片以完整板框扣除合成图形，保留板内切口。非铜负片、含未转轮廓文字或解析不完整的图层不可选。缺失光圈等错误会终止整批导出，详情见日志。零面积光圈不产生图形，文件末尾注释记录其数量。
- 单独导出图层不附带钻孔、铣槽和 X2 属性。需要配套钻孔时请选择生产资料包入口。两个入口均不展开拼板实例。
- DFM 规则组和检查报告以 `dbu_nm` 标记网格。读取缺少此字段的 3.0 规则组时按历史 100 nm 换算。请勿使用旧版程序打开新网格下保存的 DBU 规则组。

在图形会话中运行 Release 的完整测试后，可用 `python tests/render_gerber.py` 独立回读。脚本依赖 PyGerber 2.4.2、NumPy、Pillow 和 OpenCV，输出位于 `build/gerber-render/`。叠图中白色为重合，红色为参考图独有，青色为导出图独有。像素比较和坐标精度测试分别执行。

#### 生产包回归

1. 在图形会话中，将环境变量 `EASYDRC_SPATIAL_REPORT` 设置为仓库下 `build/gerber-render/spatial` 的绝对路径。运行 Release 全套测试，生成两块内置板的独立画布图和生产包。执行 `python -B tests/check_fabrication.py`，将 ZIP 的八个铜层与 GPU 原图对照，并逐个比对孔槽。脚本按当前写出器的指令子集解析，不能用作通用 Gerber 合规认证。
2. 需要外部样本时，将 `EASYDRC_FAB_INPUT` 指向样本根目录，设置 `GTEST_FILTER=Workspace.FabricationSamples` 后执行 `ctest --preset msvc-release -R render_tests -V`。目录与 .tgz 归档分别记录。批量测试完成表示扫描结束，逐项状态见 `build/fab-external/results.json`。阻断项目只记录原因。
3. 使用本次测试的 ODB++ 样本集时，执行 `python -B tests/check_fab_batch.py` 校验成功包的 SHA-256、层属性、同名目录和归档一致性及钻孔。读取压缩的 features.Z 需要可用的 7z。脚本按这组样本的单一 drill 层及工具表格式核对，结果写入 `build/fab-external/verification.json`。

### 2D 板图查看

- 图层显隐与全部显示/隐藏，按图层颜色叠印显示；显示单位支持 `mm`、`mil`、`inch`。
- 平移、缩放、适配板框；顶视/底视切换，可叠加参考板框。
- 两点测量工具：点击放置测量点，右键或 `Esc` 取消。
- 对象拾取：可分别选择直线、圆弧、焊盘、面域，查看对象参数；选中“网络”后点击走线或焊盘可高亮整条网络（支持跨可见图层），当前版本对缺少 FID 的具名走线也会按名称归网。
- 视图联动开关；查看 DFM 结果时可在画布上定位违规位置、显示测量线和差值标记。

### CAM 图形编辑

主窗口菜单下方提供 CAM 工具栏和动态参数栏。左侧图层面板单击层名设为工作层，双击仅显示该层，勾选「参与」可跨层编辑。工作层默认参与，隐藏层不参与。新增只落在可见工作层。支持信号、电源地、混合、阻焊、锡膏和丝印层。

| 操作 | 使用方法 |
| --- | --- |
| 选择 | 左键单击，Ctrl 增减，Shift 追加，Ctrl+A 按过滤条件全选。向右框选完整图形，向左框选相交图形。中键平移，滚轮以鼠标位置缩放。 |
| 直线和圆弧 | 连续取点画线。三点弧取起点、弧上点、终点。圆心弧取圆心、起点和终点方向，支持顺逆时针。 |
| 轮廓面 | 按 A 切换直线段和弧段，Backspace 回退，点击起点或 Enter 闭合。 |
| 焊盘、矩形面 | 工具栏设置尺寸和极性后点击放置焊盘，矩形面取两个对角点。 |
| 移动 | 选中后按 M 或点击「移动」，按住左键拖动整个选集，松开落位。可连续移动，Esc 或右键返回选择模式。选择模式下左键拖动始终框选。 |
| 修改 | 右侧输入数值时可在画布预览，按 Enter、Tab 或离开输入框即生效，Esc 取消输入。极性点击即生效。支持批量偏移、修改极性和走线线宽。复制、旋转和镜像使用顶部工具。 |
| 取消与历史 | 右键或 Esc 退出绘制。选择模式右键显示快捷菜单。Delete 直接删除，Ctrl+Z / Ctrl+Y 撤销或重做。 |

数据库坐标网格为 2 nm，显示单位由工具栏的 mm、mil、inch 配置控制。端点、圆心、网格吸附可独立开关。详见 [CAM 编辑交互与技术方案](docs/cam_editor.md)。

**修改只在当前会话中保留。** 关闭前可以导出 Gerber 或 PCB 生产资料包。新增和复制不自动分配网络，修改后请重新核查 DFM 和网络连接。原始 ODB++ 文件不会被改写，工程有修改时无法导出原始归档。

### 3D 板体

- 根据 ODB++ 的板框、层叠、钻孔/铣削和铜层数据，在后台线程构建 OCCT B-Rep 板体，并从同一实体生成显示网格和双面贴图。
- 缺少可靠板厚时可在对话框输入厚度，或按 `1.6 mm` 预览当前派生模型；不支持的局部结构会在日志中标记，预览模型不会冒充可导出的实体。
- 鼠标旋转、平移、缩放，适配视图；支持斜视、顶视、底视以及翻到底面查看。
- 将最终板体导出为 STEP AP242（`.step` / `.stp`），可导出当前活动的 3D 模型，也可从工程树导出任意已构建的模型。

### DFM 检查

- 规则管理器：按规则组启用规则，选择 Step、适用图层与检查范围，设置红 / 黄 / 绿三档阈值（DBU，`1 mm = 500000 DBU`）、角度上限等参数，并可将规则组导入/导出为 JSON。
- 后台执行检查，支持取消和进度显示；本次会话内保留多次检查的历史记录。
- 结果面板：按规则、图层、检查范围筛选和排序，定位最小值或违规位置；支持将全量结果导出为 JSON、HTML 或 CSV。
- 当前内置 17 条规则：

| 编号    | 规则             | 编号    | 规则         |
| ------- | ---------------- | ------- | ------------ |
| R2D-001 | 最小线宽         | R2D-013 | 孔到板边     |
| R2D-002 | 最小铜间距       | R2D-014 | 最小孔间距   |
| R2D-003 | 最小铜凹槽       | R2D-015 | 最小成品槽宽 |
| R2D-004 | 铜到板边         | R2D-016 | 重复钻孔     |
| R2D-005 | 非金属化孔到铜   | R2D-020 | 最小阻焊桥   |
| R2D-006 | 金属化孔端层铜环 | R2D-021 | 阻焊漏开窗   |
| R2D-007 | 酸陷阱           | R2D-022 | 丝印压窗     |
| R2D-008 | 铜碎片           |         |              |
| R2D-011 | SMD 间距         |         |              |
| R2D-012 | 最小成品圆孔径   |         |              |

- R2D-001 按正极性直线和圆弧的光圈标称宽度检查（圆形取直径，矩形取短边，铺铜绘制线一并检查），不再做铜区合并后的颈缩/尖刺检查；旧版 `1.0.0` 规则组在加载时会自动迁移。
- 各规则的判定边界、覆盖范围和配置建议见 [docs/dfm_rules.md](docs/dfm_rules.md)。

### 命令行选项

`easy_drc.exe` 支持位置参数（ODB++ 目录或归档路径）以及用于自动化验收的选项，例如 `--screenshot`、`--create-3d`、`--3d-view`、`--run-dfm`、`--open-dfm`、`--dfm-rule`、`--size`。完整列表见 `easy_drc.exe --help`，开发说明见仓库中的 `src/app/README.md`。

## 下载与运行

1. 从发布页下载 `EasyDRC-V0.1.0-beta-win64.zip`，解压到任意可写目录。
2. 双击 `easy_drc.exe` 启动。发行包已包含 Qt、KLayout、OpenCASCADE、ODB++ 核心和 vcpkg 运行时 DLL，无需安装 Qt 或配置 `PATH`。
3. 通过“文件 → 打开 ODB++ 目录…”或“文件 → 打开 ODB++ 归档…”载入工程，选择图层查看板图；需要检查时打开“规则管理器”，配置规则组后点击“执行”。

运行要求：Windows 10 / 11 x64，支持 Direct3D 11 的显卡和正常工作的图形驱动，以及 Microsoft Visual C++ 2015–2022 x64 运行库（多数系统已自带；缺失时安装 VC++ 可再发行组件）。大型工程首次载入和构建 3D 模型需要一定时间。

## 构建

### 环境要求

- Windows 10 / 11 x64
- Visual Studio 2022（MSVC v143，含 Windows SDK）
- CMake 3.25 及以上
- vcpkg（manifest 模式）
- Qt 6.9.3 MSVC 2022 x64，至少包含 Quick、Qml、Quick3D、QuickControls2、QuickLayouts、QuickDialogs2、Concurrent、Test 模块
- PowerShell 7（推荐）或 Windows PowerShell 5.1
- 仓库子模块 `3rdParty/klayout`（KLayout 0.30.12 源码）

vcpkg 依赖由 `vcpkg.json` 的 manifest 自动安装：GTest、libarchive、OpenCASCADE 7.9.3、protobuf、pthreads、Taskflow、zlib。

### 路径配置

仓库只提供 `msvc-debug` 和 `msvc-release` 两个 CMake 预设。预设中的工具路径集中在 `CMakePresets.json` 的 `environment` 中，本机路径不同时请修改这三项（或在本地 `CMakeUserPresets.json` 中继承预设后覆盖）：

| 变量                  | 默认值                                                   |
| --------------------- | -------------------------------------------------------- |
| `VCPKG_ROOT`        | `D:/Software/vcpkg`                                    |
| `VS_INSTANCE`       | `D:/Software/VS2022/Community`                         |
| `EASYDRC_QT_PREFIX` | `D:/Software/Qt5.15.2/OnlineInstall/6.9.3/msvc2022_64` |

`scripts/build_klayout_sdk.ps1` 使用 `build/sdk/klayout/<Configuration>` 作为 SDK 输出目录，并会读取当前命令行进程的 `VCPKG_ROOT` 与 `EASYDRC_QT_PREFIX`；未设置时回退到上表默认值。

### 首次构建

```powershell
git clone --recursive <仓库地址> easy_drc
cd easy_drc

# 首次需要构建 KLayout 原生 SDK（需要 Qt 6.9.3 的 qmake 与 vcpkg）
.\scripts\build_klayout_sdk.ps1 -Configuration Release

# 配置并构建 Release；配置阶段会按 vcpkg.json 安装缺失依赖
.\scripts\dev.ps1 -Configuration Release -Task Build
```

Debug 构建将两条命令中的 `Release` 换成 `Debug`。

`dev.ps1` 是统一的构建/测试/启动入口：

```powershell
.\scripts\dev.ps1 -Configuration Release -Task Build   # 配置 + 构建 easy_drc
.\scripts\dev.ps1 -Configuration Release -Task Test    # 构建全部目标并运行 ctest
.\scripts\dev.ps1 -Configuration Release -Task Run     # 启动 GUI
.\scripts\dev.ps1 -Configuration Release -Task Smoke   # 启动、截图并校验 PNG
```

默认任务为 `Build`。等价的底层命令：

```powershell
cmake --preset msvc-release
cmake --build --preset msvc-release --target easy_drc
```

构建产物：

```text
build/msvc-release/src/app/Release/easy_drc.exe
build/msvc-debug/src/app/Debug/easy_drc.exe
```

- `easy_drc` 的 POST_BUILD 会自动把 KLayout、ODB++ 核心和 vcpkg 运行时 DLL 复制到 exe 同目录，并调用 `windeployqt` 部署 Qt DLL、平台插件和 QML 模块；不要手动复制 Qt DLL，也不要在启动器里拼接 Qt `PATH`。
- `vcpkg_installed/` 是依赖目录，缺失时重新执行配置即可；`build/sdk/klayout/` 是预编译 SDK，完成首次构建后应保留。
- 同一时间只运行一个构建或测试任务，避免 MSBuild 与 `windeployqt` 争用输出文件。
- `render_tests` 需要图形会话；纯命令行环境可只运行 `-R db_tests`。

> 如果构建环境是受限沙箱，配置阶段的 vcpkg 写入和运行库加载可能被拒绝（测试进程以 `0xC0000142` 退出），需要在具备正常写权限和图形会话的终端中执行 `Configure` / `Build` / `Test` / `Run` / `Smoke`。

### 打包

```powershell
.\scripts\package.ps1 -Version 0.1.0-beta
```

打包脚本会：

1. 构建 Release `easy_drc`，并默认运行完整测试（`-SkipTests` 可跳过；`-SkipBuild` 可直接使用已有产物）。
2. 在 `build/package/EasyDRC-V0.1.0-beta-win64/` 组装绿色发行目录：复制 exe 及其全部运行时 DLL、Qt 插件和 QML 模块，并附带 `README.md` 与 `docs/dfm_rules.md`；默认排除 `.lib`、`.exp`、`.pdb`、`.ilk` 和 `qmltooling`。
3. 校验关键文件（exe、Qt 核心 DLL、KLayout / ODB++ DLL、`platforms/qwindows.dll`、QML 模块）是否齐全。
4. 压缩为 `dist/EasyDRC-V0.1.0-beta-win64.zip`，并生成同名 `.sha256` 校验文件。

常用参数：

| 参数                       | 说明                                          |
| -------------------------- | --------------------------------------------- |
| `-Version 0.1.0-beta`    | 版本号，写入目录和压缩包名（生成 `V` 前缀） |
| `-Configuration Release` | 构建配置，默认 `Release`                    |
| `-OutputDir <路径>`      | 压缩包输出目录，默认仓库下 `dist/`          |
| `-SkipBuild`             | 跳过构建，直接使用已有产物                    |
| `-SkipTests`             | 跳过测试                                      |
| `-IncludePdb`            | 打包时保留 PDB 调试符号                       |

打包完成后将 `dist/EasyDRC-V0.1.0-beta-win64.zip` 与 `.sha256` 一并上传即可；用户解压后直接运行，不需要安装。

## 目录结构

```text
src/app/         Qt Quick 桌面应用：会话、面板、DFM 视图模型
src/dfm/         DFM 规则定义、任务规划与检查运行时
src/db/          文档、实体与几何数据模型
src/io/          ODB++ 导入、导出与归档处理
src/view/        2D 图层渲染与画布
src/board3d/     OCCT 板体建模、网格与 STEP 导出
tests/           单元测试与渲染测试
tools/           诊断与基准工具
scripts/         构建、测试、启动与打包脚本
docs/            规则与实现说明
```

更多开发者文档见仓库中的 `src/app/README.md`。

## 已知限制

- 仅提供 Windows x64（MSVC）构建和发行包，暂不支持其他平台。
- 3D 建模需要可靠的板厚信息，并依赖 ODB++ 中完整的层叠、钻孔/铣削数据；部分工程只能生成预览模型，无法导出闭合实体。
- 当前规则覆盖固定组合的铜、孔、阻焊和丝印检查；锡膏、负片平面、装配、软硬结合等检查尚未实现，详见 [docs/dfm_rules.md](docs/dfm_rules.md)。
- 无安装程序，仅提供解压即用的绿色包；检查结果与规则组不会自动写入工程文件，请通过导出功能保存。
- Beta 阶段规则算法、结果字段和规则文件版本可能继续调整，升级后旧规则组可能需要迁移。

## 第三方组件

发行包包含 Qt、KLayout、OpenCASCADE、libarchive、protobuf、OpenSSL、zlib、Taskflow、Abseil、pthreads-win32 等第三方组件，它们各自遵循原始许可证。分发或商用前请核对各组件对应版本的许可证要求。
