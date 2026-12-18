# 2D 铜层曲线渲染实施计划

保留 Qt Quick FilmLayer、QSGRenderNode、QRhi、实例化和 R/G 曝光通道。普通 Surface 从 OutlineBlock 读取原始圆弧。3D 纹理、布尔运算、DRC、已有多边形符号保持原路径。开发和验证使用 msvc-release，构建和测试串行执行。

## 阶段和验收

1. 建立基线。通过 QQuickRenderControl 对同一 ODB++、同一铜层和相机进行离屏 A/B。记录静态资源上传、首帧和预热后平移缩放时间。截图不计入交互帧时间。两块板分别检查全貌和放大的圆弧。
2. CPU 分解。按面积和孔角色判断填充侧。每段圆弧最多 90°，以端点和切线交点包围。凸边以弦连接，凹边沿切线连接。检查三角形与其他边及补片的干涉，细分仍有冲突时对复杂部分按物理像素误差回退。验证整圆、同向孔、反向轮廓、窄缝及退化输入。
3. GPU。内部沿用梯形分解，边界使用局部隐式圆方程和导数抗锯齿。每个 draw 依次提交内部和补片，二者使用相同曝光和变换。孔不执行全局 Clear。验证负曝光、镜像、失效、资源重建和纯解析缩放零几何上传。
4. ArcStroke。圆形笔刷采用紧包围盒和解析圆头，保留全圆。非圆形笔刷按屏幕误差细分中心线并继续使用原 Minkowski 扫掠。检查顺逆、短弧、长弧、整圆和端帽。
5. 回归与实板。运行 Release 构建、ctest 及实板测试，保存截图和帧耗时。以 0.25 物理像素为回退弓高目标，区分数据库量化、浮点和抗锯齿误差。对异常结果定位并复测。报告具体软硬件、限制和剩余风险。

## 实现说明

surface_compiler.cpp 按岛计算包含圆段面积的环方向。扫过三角形和直边的包围盒，使用分离轴检查干涉。发生干涉时最多二分三轮，仍冲突的弧段使用递归弓高细分。中间轮廓用局部整数网格交给 KLayout。顶点存储重心坐标 A、B、C 和带符号的半角余弦 w，片元通过 B² − 4w²AC 判断弧内外。已量化的首尾点保持相接，半径不一致时按端点和扫角构造曲线。ArcStroke 在平分线坐标系里以对称圆弧计算端帽距离。

可见的回退对象按实际像素密度向上取二次幂，保持已生成的最高精度至对应几何失效。非圆形笔刷仍使用 DB 整数网格及单弧 8192 段预算。浮点精度、网格和递归深度都会影响极端放大时的误差。普通解析对象缩放无需重建。负片 Profile 和已多边形化的符号沿用旧路径。

## 第六阶段 · 完整图层显示时间

见[V1 对照、55 层逐项性能与 HQV6S 常驻内存](full_layer.md)。默认采用连续采集与编译，V1 用于基准对照。

## 第五阶段 · 资源复用和切层

见[切层实现、复测步骤和六板逐层结果](layer_switch.md)。该阶段为 V1 基线。

## 第四阶段 · 后台采集、资源分帧和绘制成本

基线 adaptive 使用第三阶段同步读取、后台编译和整批上传。stream 对索引中至少 512 个对象或含子 Step 的层异步采集。后台线程只在读取期间持有 ReadView，发布前核对绑定代次和版本。大图层原始快照与旧 CPU 缓存交给线程池释放。小层及增量读取仍同步。每个渲染节点每帧最多上传 2 MiB 几何和实例数据，按 3 ms 软预算让出，矩阵、分配、驱动和帧同步不受该时间上限保证。未完成时请求下一帧，资源到齐后整层提交，过渡期间可能暂时没有铜层。

内部流按每三角形 28 字节估算，曲线流按 72 字节。优先合并代价低的间隙，限制单次及整条流的额外工作。小铜皮在同页、连续同曝光、无拼板、无变换且无需回退时按 4 到 256 个合批。保留可编辑副本，增量编辑先拆批再重组。此策略牺牲少量 CPU 存储以降低 GPU 资源数。成本是启发式估算。

Release 构建后设置 EASYDRC_ODB_SAMPLES 为 D:/data/ODB++，EASYDRC_SPATIAL_REPORT 为可写结果目录，EASYDRC_CURVE_REPORT 为另一个截图目录。清除 GTEST_FILTER 和 EASYDRC_FPGA_PROFILE 后运行 ctest --preset msvc-release -V。ExternalCopperLoad 读取 fpga_logic_pi、demo2、hqv6s_gf_vup_gcv02_05141330、新增的 odb++_pcb_2026-12-18.tgz，以及仓库两板。设置 EASYDRC_FPGA_PROFILE=1 和 GTEST_FILTER=Render.ExternalCopperLoad 在单独输出目录重复 FPGA 顶层八次。新 CSV 的模式为 adaptive 和 stream，第三阶段的汇总工具只适用于旧格式。实测逐层数据见 build/stream-external/external.csv，汇总见同目录 comparison.md。

## 第三阶段 · 自适应绘制与首次编译（历史基线）

本阶段使用上一阶段同步首次编译、固定 BVH 范围的 blocks 路径作对照。默认 adaptive 在同一绘制命令内合并相邻范围。内部几何允许跨过的三角形数量为视口半宽（mm）乘以 768，限制到 256 至 4096，曲线流取一半。不会跨对象、曝光或图元流合并。镜像使用相同规则。这些阈值为经验参数，减少调用时会多处理部分不可见顶点。

至少 128 个对象或轮廓边、带拼板或非圆形笔刷弧的图层在 Qt 线程池执行首次 LayerCache 构建、BVH 分块、曝光排序和页面包围盒计算。小层保留同步路径。Canvas 共享只读快照，编辑时按需复制，完成后按顺序应用增量。后台不创建 GPU 资源。切换绑定会废弃旧任务的结果。首个完整图层就绪前可能暂时为空，文档读取与绑定、资源上传及首次绘制仍有同步开销。

### 第三阶段复测

在 Release 图形会话使用提升权限串行执行。外部库检查需要目录下的 demo2、fpga_logic_pi 和 hqv6s_gf_vup_gcv02_05141330，未设置 EASYDRC_ODB_SAMPLES 时跳过。

~~~powershell
cmake --build --preset msvc-release --target easy_drc render_tests db_tests app_unit_tests
$env:EASYDRC_CURVE_REPORT = 'D:/work/easy_drc/build/adaptive-precision'
$env:EASYDRC_SPATIAL_REPORT = 'D:/work/easy_drc/build/adaptive-external'
$env:EASYDRC_ODB_SAMPLES = 'D:/data/ODB++'
ctest --preset msvc-release -V
$env:GTEST_FILTER = 'Render.AllCopperSpatialComparison'
foreach ($n in 1..5) {
    $env:EASYDRC_SPATIAL_REPORT = "D:/work/easy_drc/build/adaptive-$n"
    ctest --preset msvc-release -R '^render_tests$' --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw 'Render comparison failed' }
}
$files = 1..5 | ForEach-Object { "build/adaptive-$_/frames.csv" }
python tools/summarize_adaptive.py @files
~~~

每轮八层各测 3 个视图，每个视图预热 12 帧、采集 120 帧，同一进程先 blocks 再 adaptive。对各层每个指标取五轮中位数后等权平均。Intel Arc D3D11，1280 × 720。静止截图 24 对每轮 RGBA 零差异。200 px/mm 镜像每帧调用均值 6.58 → 4.44，P50 0.200 → 0.183 ms，P95 0.350 → 0.333 ms，提交三角形均值 1474 → 2554。1500 px/mm 局部 P95 0.380 → 0.367 ms，整板 P95 0.797 → 0.698 ms。

首次加载单独记录 bind_ms、首次返回 first_ms、从绑定后至完整可见 ready_ms、该期间最大单帧 stall_ms。等待期间每轮休眠 1 ms，不计入单帧，包含在完整可见时间中。八层首次加载最大单帧的均值 26.25 → 5.76 ms，完整可见时间均值 26.25 → 32.69 ms，不含绑定和 ODB 导入。外部三板共 35 层另测一轮，整板和镜像各一对截图，镜像取整板中心附近的铜边，预热 8 帧后采集 60 帧。外部结果见 build/adaptive-external/external.csv。fpga_logic_pi 顶层单帧仍出现 198.5 ms 峰值，需另行分析同步开销。全部测试 97 项 DB、57 项渲染和 9 项应用通过。

## 第二阶段 · 空间分块与后台细化（历史基线）

mesh_blocks.cpp 分别对至少 256 个三角形的内部索引流和圆弧顶点流构建二叉包围盒层次结构（BVH）。沿长轴按中位数划分，每个叶块最多 48 个三角形。完整三角形只归属一个块。按先序连续存放子树范围，反变换视口后跳过不可见子树，连续范围合并。每条流最多 8 段，超出时扩大最后一段，允许多画以免漏画。多实例批次保留整批绘制。首次编译和可见对象的首次完整缓冲上传仍在渲染线程完成，分块减少后续提交量。

RenderNode 每层最多保留两个细化任务，每个对象最多一个。Qt 线程池使用独立快照执行整对象回退和分块。旧网格持续显示，完成后通过 GUI 线程唤醒画布，渲染线程非阻塞检查结果再替换。编辑、重绑、销毁使任务结果失效，已经开始的 CPU 计算可能继续到返回。失败时保留原网格。窄环用例验证异步替换与重绑，实板此次没有触发细化。

### 八层 A/B 复测

在下方 Release 构建后设置 $env:EASYDRC_SPATIAL_REPORT = Join-Path (Get-Location) 'build/spatial-final' 并运行 ctest --preset msvc-release -V。保留 EASYDRC_CURVE_REPORT 可同时检查第一阶段的两条基准弧。frames.csv 和 PNG 放在指定目录。base 启用上一阶段解析渲染和同步回退，blocks 启用空间分块与后台细化。负片选内轮廓，其他层选长弧。整板、1500 px/mm、镜像 200 px/mm 各比较一对静止画面，再预热 12 帧，计时 120 帧。每项取三轮中位数，跨层均值等权。三轮目录分别为 build/spatial、build/spatial-final、build/spatial-repeat。Intel Arc D3D11，1280 × 720，离屏帧包含 CPU 提交和同步等待，不含 PNG 读回。每轮 24 对图像均无 RGBA 差异，交互几何新增上传均为零。

| 1500 px/mm 铜层 | 平均三角形 base → blocks | P95 ms base → blocks |
| --- | ---: | ---: |
| RK3368 TOP | 26078 → 1268 | 0.6012 → 0.5479 |
| GND1 | 20762 → 266 | 0.4273 → 0.5065 |
| POWER1 | 10926 → 358 | 0.3278 → 0.3273 |
| BOTTOM | 9695 → 351 | 0.3871 → 0.3359 |
| Sailwind _ART001.PHO- | 7983 → 102 | 0.5245 → 0.3572 |
| _PGP002.PHO- | 511 → 511 | 0.5124 → 0.4043 |
| _ART003.PHO- | 3451 → 600 | 0.3776 → 0.3052 |
| _ART004.PHO- | 4706 → 90 | 0.3888 → 0.3680 |

局部平均三角形下降 95.78%，P50 由 0.2377 变为 0.2359 ms，P95 均值下降 11.12%。整板 P95 均值由 0.8998 变为 0.8469 ms。镜像 200 px/mm 的平均调用次数由 4.40 增至 6.58，P95 均值由 0.3598 升至 0.3899 ms。单层和单帧存在波动。全套 97 项 DB、54 项渲染、9 项应用单测通过。

## 第一阶段 · Release 实测和复测

在仓库根目录的图形会话中依次运行，使用仓库要求的提升权限。

```powershell
cmake --build --preset msvc-release --target easy_drc render_tests db_tests app_unit_tests
$env:EASYDRC_CURVE_REPORT = Join-Path (Get-Location) 'build/curves-after'
ctest --preset msvc-release -V
```

未设置输出目录时实板测试跳过。旧版使用相同相机、补齐静态上传计数后的原始渲染器。新版记录在 build/curve-final.log。D3D11、Intel Arc、1280 × 720、每个视口预热后采集 60 帧，每帧同步等待，截图读回和 ODB 导入不计时。下表为一次运行，单位为 ms。局部首帧为从全板切换到 1500 px/mm 的第一帧。

| 板层与视口 | 首帧 旧 → 新 | P50 旧 → 新 | P95 旧 → 新 |
| --- | ---: | ---: | ---: |
| RK3368 GND1 全板 | 51.425 → 43.793 | 0.242 → 0.248 | 0.589 → 0.572 |
| RK3368 GND1 局部 | 0.115 → 0.164 | 0.169 → 0.225 | 0.550 → 0.689 |
| Sailwind _ART003.PHO- 全板 | 17.311 → 24.756 | 0.349 → 0.332 | 1.242 → 0.680 |
| Sailwind _ART003.PHO- 局部 | 0.304 → 0.382 | 0.191 → 0.287 | 0.463 → 0.570 |

两层分别生成 5438、2079 个补片，无回退网格。实例和网格上传分别为 1691444 → 863544、646064 → 304852 字节，交互期间增量均为零。局部中央区域距目标圆弧 0.25 到 12 像素的样本分别有 17413 和 19884 个，按红通道阈值 115 判定，错误数分别从 3326 和 3899 降至 0。该检查只覆盖选定圆弧，其他图层、硬件和缩放比例需单独验证。全套 97 项 DB、51 项渲染、9 项应用单测通过。
