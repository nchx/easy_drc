# EasyDRC 铜层渲染和回归测试

2D 视图采用 Qt Quick FilmLayer、QSGRenderNode 和 QRhi。代码在 src/view，测试入口在 tests/test_render.cpp。清理前的源码、历史实测表和旧工具保存在 Git 标签 `render-v1.1` 中。

## 从文档到显示

1. Canvas 读取当前文档、Step 和图层的绘制字段。索引至少 512 项或存在子 Step 时，后台采集并在释放读锁后编译。发布前检查绑定代次和版本。重复访问合批图层时，渲染线程会先核验热点缓存。小层、增量编辑和场景图重建也使用相同的 2D 几何准备逻辑。
2. LayerCache::prepare2D 生成内部三角形、解析弧补片和空间索引。每段弧不超过 90°，凸边取弦，凹边取切线。KLayout 分解的梯形直接写入网格。干涉无法消除时执行自适应细分，目标弓高为 0.25 物理像素，受网格和段数上限约束。圆形笔刷的 ArcStroke 解析绘制，其他笔刷使用扫掠几何。3D 板面纹理使用 LayerCache::reset 生成多边形网格。
3. 大网格按完整三角形建立 BVH，按视口筛选并依据顶点成本合并连续绘制范围。保持正负曝光和板框的绘制顺序。小铜皮合批后保留原轮廓，首次编辑恢复独立网格。
4. 每节点每帧几何与实例上传上限 2 MiB，时间软预算 3 ms。可见资源就绪后整层提交。窗口资源池上限 4 MiB、256 项，按 QRhi 在途帧数延迟复用，场景图失效时清空。每窗口至多保留一个符合条件的已合批图层。

## Release 验证

在仓库根目录的图形会话中按 AGENTS.md 提升权限，串行执行。外部样本根目录默认为 D:/data/ODB++，可用 --samples 指定。每次基准使用不同输出目录。

~~~powershell
cmake --build --preset msvc-release --target easy_drc render_tests db_tests app_unit_tests
$env:EASYDRC_CURVE_REPORT = Join-Path (Get-Location) 'build/curves'
$env:EASYDRC_SPATIAL_REPORT = Join-Path (Get-Location) 'build/spatial'
ctest --preset msvc-release --output-on-failure
python tools/bench_layer_switch.py build/reference
python tools/bench_layer_switch.py build/candidate --baseline build/reference
~~~

第一条 Python 命令在基准版本运行，第二条在待测版本运行。比较图像需要 Pillow。可加 --report-only 复查已保存结果。标签版本用旧工具生成的 fast 子目录也可直接作为 --baseline。基准按板启动独立进程，覆盖 6 板 55 个铜层的全板和镜像局部画面，并单独测试 FPGA 内层返回顶层。使用相同的设备、分辨率和样本比较。

layers.csv 汇总逐层指标。full_ms 从销毁旧图层到新层完成离屏 GPU 同步，含异步等待，不含导入与 PNG 读回。stall_ms 为最长同步阻塞。poll_ms 与后台计算重叠。各板目录下的 residency.csv 记录生命周期内存快照和逻辑容量，不能将分项相加当成进程工作集。
