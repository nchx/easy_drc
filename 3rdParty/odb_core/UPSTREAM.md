# ODB++ 解析核心来源说明

本目录是 EasyDRC 自有的 ODB++ 解析核心源码副本，源自 OdbDesign 上游仓库的
Core 子集。主工程直接编译本目录，不再依赖 `3rdParty/OdbDesign` 完整源码树
或 `build/sdk/odbdesign` 独立 SDK。

## 上游信息

- 仓库：https://github.com/nam20485/OdbDesign.git
- 上游分支：`development`
- 上游 commit：`e3b44a920b503ab555d06175148d80c10e084749`
- 复制日期：2026-12-14
- 许可证：GNU AGPL v3（见同目录 `LICENSE`）

## 复制范围

### OdbDesignLib

- `OdbDesignLib/FileModel/**/*.h`
- `OdbDesignLib/FileModel/**/*.cpp`
- `OdbDesignLib/ProductModel/**/*.h`
- `OdbDesignLib/ProductModel/**/*.cpp`
- `OdbDesignLib/Text/Utf8Sanitizer.h`
- `OdbDesignLib/Text/Utf8Sanitizer.cpp`
- `OdbDesignLib/App/DesignCache.h`
- `OdbDesignLib/App/DesignCache.cpp`
- `OdbDesignLib/App/OdbDesignArgs.h`
- `OdbDesignLib/App/OdbDesignArgs.cpp`
- `OdbDesignLib/protoc/*.proto`（26 个）
- `OdbDesignLib/IProtoBuffable.h`
- `OdbDesignLib/Constants.h`
- `OdbDesignLib/enums.h`
- `OdbDesignLib/odbdesign_export.h`

### Utils（Crow-free 子集）

`ArchiveExtractor`、`CommandLineArgs`、`CrossPlatform`、`EnumMap`、
`FileReader`、`IJsonable`、`Logger`、`StopWatch`、`UrlEncoding`、
`bin2ascii`、`equals_within`、`fastmove`、`libarchive_extract`、
`str_utils`、`timestamp`、`ExitCode.h`、`StringVector.h`、
`ThreadSafeQueue.h`、`WorkQueueLoopThread.h`、`macros.h`、`utils_export.h`、
`win.h` 及其对应 `.cpp`。

### 本地新增

- `include/OdbDesign.h`：来自原 `cmake/thirdparty/odbdesign/include/OdbDesign.h`
  的裁剪版伞头，不含 Server/Crow 依赖。
- `CMakeLists.txt`：项目内 CMake 目标定义。

### 明确未复制

- `OdbDesignServer/`、`OdbDesignApp/`、`OdbDesignTests/`
- `deploy/`、`docs/`、`test_data/`、CI/Docker/Kubernetes 配置
- Crow、gRPC、Web App 相关源码
- 上游根 `CMakeLists.txt`、`vcpkg.json` 与完整构建系统

## 本地修改清单

以下修改均已直接落在本目录源码中，不再依赖 submodule 脏工作区或补丁脚本。

1. `OdbDesignLib/FileModel/Design/EdaDataFile.cpp`
   - 放宽厂商 `eda/data` 单字符标记为大小写不敏感
     （`S/O/R/E/C/T/B` 同时接受小写）。
   - 原因：真实样板（如 `rk3368_v1_0`）使用小写 `s/p/c` 标记。
2. `OdbDesignLib/FileModel/Design/FileArchive.cpp`
   - 目录入口设置 `m_rootDir = m_filePath`。
   - 原因：上游仅对归档设置 rootDir，目录入口会查找失败。
3. `OdbDesignLib/FileModel/Design/FeaturesFile.cpp`
   - Pad 记录在 `orient_def == 8 || orient_def == 9` 时继续读取
     `orient_def_rotation`。
   - 原因：任意角度旋转焊盘此前被当作 0°。
4. `OdbDesignLib/FileModel/Design/StepHdrFile.h/.cpp`
   - 增加公开 getter `GetStepRepeatRecords()`。
   - 原因：EasyDRC 映射 STEP-REPEAT 需要读取已解析记录。
5. `Utils/EnumMap.h`
   - 增加 `<stdexcept>` 显式包含。
   - 原因：MSVC 14.44 不再经由 `<iterator>` 间接提供
     `std::invalid_argument`；上游无 PCH 构建时会失败。
6. `OdbDesignLib/FileModel/parse_info.h`、`parse_error.h`
   - 为 `parse_info` / `parse_error` 增加 `ODBDESIGN_EXPORT`。
   - 原因：`odb_importer.cpp` 跨 DLL 调用 `getParseInfo()`；原 SDK 通过
     在 `easydrc_db` 中重复编译两个 `.cpp` 规避。导出后可以删除该临时代码。

## 与旧 SDK / 上游的差异

- 旧 overlay 路径：`cmake/thirdparty/odbdesign/CMakeLists.txt`（迁移后删除）。
- 旧 SDK 构建脚本：`scripts/build_odbdesign_sdk.ps1`（迁移后删除）。
- 旧兼容补丁脚本：`scripts/patch_odbdesign_compat.ps1`（迁移后删除）。
- 目标名和产物名改为：
  - `easydrc_odb_utils` -> `easydrc_odb_utils.dll`
  - `easydrc_odb_core` -> `easydrc_odb_core.dll`
  - alias：`EasyDRC::OdbCore` / `EasyDRC::OdbUtils`
- protobuf 生成代码与旧 overlay 一致，不使用 `ODBDESIGN_EXPORT` 导出宏。
- Utils 不启用上游 PCH，避免把 Crow 头文件带入。
- 不包含上游 Server/App/测试/部署目录，也不保留上游安装导出逻辑。

## 构建

本目录由根 `CMakeLists.txt` 通过 `add_subdirectory(3rdParty/odb_core)` 接入，
仅使用 vcpkg 的 `protobuf`、`zlib`、`libarchive`。运行库部署由
`cmake/EasyDRCRuntime.cmake` / `cmake/DeployRuntime.cmake` 统一处理。
