// 固定 ODB++ 夹具（测试方案 §1 F1/F2），在临时目录按文本生成。
#ifndef EASYDRC_TESTS_ODB_FIXTURE_HPP
#define EASYDRC_TESTS_ODB_FIXTURE_HPP

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace fixture {

namespace fs = std::filesystem;

inline void write_file(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out)
        throw std::runtime_error("cannot write fixture: " + path.string());
    out << text;
}

// 测试数据统一放在仓库 data/ 下，避免在仓库根或构建目录散落临时夹。
inline fs::path repo_root() {
    auto directory = fs::absolute(fs::current_path());
    for (int depth = 0; depth < 8; ++depth) {
        if (fs::is_directory(directory / "data"))
            return directory;
        if (!directory.has_parent_path())
            break;
        directory = directory.parent_path();
    }
    return fs::absolute(fs::current_path());
}

inline fs::path fixtures_root() {
    auto root = repo_root() / "data" / "fixtures";
    std::error_code ec;
    fs::create_directories(root, ec);
    return root;
}

inline fs::path make_temp_root(const std::string& name) {
    auto root = fixtures_root() / name;
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);
    return root;
}

// 单层板：mm，板框 [0,20]×[0,10]，中心 2×2 开窗；顶层 4×4 铜皮减去 2×2
// 方孔再加回 1×1 铜岛（净面积 13 mm²）。另含线、弧、圆形 flash 与钻孔。
inline std::string f1_misc_info() {
    return "UNITS=MM\nJOB_NAME=f1\nPRODUCT_MODEL_NAME=F1\n";
}

inline std::string f1_matrix() {
    return "LAYER {\nNAME=top\nROW=1\nCONTEXT=BOARD\nTYPE=SIGNAL\nPOLARITY=POSITIVE\n}\n"
           "LAYER {\nNAME=bot\nROW=2\nCONTEXT=BOARD\nTYPE=SIGNAL\nPOLARITY=POSITIVE\n}\n"
           "LAYER {\nNAME=drill\nROW=3\nCONTEXT=BOARD\nTYPE=DRILL\nPOLARITY=POSITIVE\n"
           "START_NAME=top\nEND_NAME=bot\n}\n";
}

inline std::string f1_profile() {
    return "UNITS=MM\n"
           "S P 0;\n"
           "OB 0 0 I\nOS 20 0\nOS 20 10\nOS 0 10\nOS 0 0\n"
           "OE\n"
           "OB 9 4 H\nOS 11 4\nOS 11 6\nOS 9 6\nOS 9 4\n"
           "OE\n"
           "SE\n";
}

inline std::string f1_top_features() {
    return "UNITS=MM\n"
           "$1 r1000\n$2 r2000\n"
           "L 0 5 10 5 1 P 0;\n"
           "A 0 0 10 0 5 5 1 P 0 Y;\n"
           "P 3 2 1 P 0 0;\n"
           "S P 0;\n"
           "OB 13 3 I\nOS 17 3\nOS 17 7\nOS 13 7\nOS 13 3\n"
           "OE\n"
           "OB 14 4 H\nOS 14 6\nOS 16 6\nOS 16 4\nOS 14 4\n"
           "OE\n"
           "OB 14.5 4.5 I\nOS 14.5 5.5\nOS 15.5 5.5\nOS 15.5 4.5\nOS 14.5 4.5\n"
           "OE\n"
           "SE\n";
}

inline std::string f1_bot_features() {
    return "UNITS=MM\nP 5 5 2 P 0 0;\n";
}

inline std::string f1_drill_features() {
    return "UNITS=MM\n$1 r1000\nP 10 5 1 P 0 0;\n";
}

inline std::string f1_components() {
    return "UNITS=MM\n"
           "CMP 1 10 5 0 N R1 PART1 ;\n"
           "PRP PART_NUMBER 'PN-1'\n"
           "PRP FOOTPRINT 'SOT23'\n"
           "TOP 1 10 5 0 N 1 2 e 1\n";
}

inline std::string f1_netlist() {
    return "UNITS=MM\n"
           "$1 GND\n$2 VCC\n"
           "1 1 10 5 T 1 1 e c\n"
           "2 1 5 5 T 1 1 e c\n";
}

inline std::string stephdr_plain() {
    return "UNITS=MM\nX_DATUM=0\nY_DATUM=0\nX_ORIGIN=0\nY_ORIGIN=0\n";
}

inline std::string panel_stephdr() {
    return "UNITS=MM\nX_DATUM=0\nY_DATUM=0\n"
           "STEP-REPEAT {\n"
           "NAME=pcb\nX=0\nY=0\nDX=30\nDY=0\nNX=4\nNY=1\n"
           "ANGLE=0\nFLIP=NO\nMIRROR=NO\n}\n"
           "TOP_ACTIVE=1\nBOTTOM_ACTIVE=1\n";
}

inline fs::path make_f1(const std::string& name = "f1") {
    const auto job = make_temp_root(name) / name;
    write_file(job / "fonts" / "standard", "");
    write_file(job / "misc" / "info", f1_misc_info());
    write_file(job / "matrix" / "matrix", f1_matrix());
    write_file(job / "steps" / "pcb" / "profile", f1_profile());
    write_file(job / "steps" / "pcb" / "attrlist", "UNITS=MM\n");
    write_file(job / "steps" / "pcb" / "stephdr", stephdr_plain());
    write_file(job / "steps" / "pcb" / "layers" / "top" / "features", f1_top_features());
    write_file(job / "steps" / "pcb" / "layers" / "bot" / "features", f1_bot_features());
    write_file(job / "steps" / "pcb" / "layers" / "drill" / "features", f1_drill_features());
    write_file(job / "steps" / "pcb" / "layers" / "comp_+_top" / "features", "");
    write_file(job / "steps" / "pcb" / "layers" / "comp_+_top" / "components", f1_components());
    write_file(job / "steps" / "pcb" / "eda" / "data", "HDR Pads PowerPCB file\nUNITS=MM\nLYR top bot drill\nNET $NONE$ ;;ID=1\n");
    write_file(job / "steps" / "pcb" / "netlists" / "cadnet" / "netlist", f1_netlist());
    return job;
}

// 拼板：四个 pcb 单元，原点 x = 0、30、60、90 mm；第 2 单元局部焊盘 (3,2)。
inline fs::path make_f2(const std::string& name = "f2") {
    const auto job = make_temp_root(name) / name;
    write_file(job / "fonts" / "standard", "");
    write_file(job / "misc" / "info", f1_misc_info());
    write_file(job / "matrix" / "matrix", f1_matrix());
    write_file(job / "steps" / "pcb" / "profile", f1_profile());
    write_file(job / "steps" / "pcb" / "attrlist", "UNITS=MM\n");
    write_file(job / "steps" / "pcb" / "stephdr", stephdr_plain());
    write_file(job / "steps" / "pcb" / "layers" / "top" / "features", f1_top_features());
    write_file(job / "steps" / "pcb" / "layers" / "bot" / "features", f1_bot_features());
    write_file(job / "steps" / "pcb" / "layers" / "drill" / "features", f1_drill_features());
    write_file(job / "steps" / "pcb" / "layers" / "comp_+_top" / "features", "");
    write_file(job / "steps" / "pcb" / "layers" / "comp_+_top" / "components", f1_components());
    write_file(job / "steps" / "pcb" / "eda" / "data",
               "HDR Pads PowerPCB file\nUNITS=MM\nLYR top bot drill\nNET $NONE$ ;;ID=1\n");
    write_file(job / "steps" / "pcb" / "netlists" / "cadnet" / "netlist", f1_netlist());
    // panel 本身没有图元：OdbDesign 要求存在 layers/netlists/eda 目录。
    fs::create_directories(job / "steps" / "panel" / "layers");
    fs::create_directories(job / "steps" / "panel" / "netlists");
    write_file(job / "steps" / "panel" / "attrlist", "UNITS=MM\n");
    write_file(job / "steps" / "panel" / "eda" / "data",
               "HDR Pads PowerPCB file\nUNITS=MM\nLYR top\nNET $NONE$ ;;ID=1\n");
    write_file(job / "steps" / "panel" / "stephdr", panel_stephdr());
    write_file(job / "steps" / "panel" / "profile",
               "UNITS=MM\nS P 0;\nOB 0 0 I\nOS 120 0\nOS 120 10\nOS 0 10\nOS 0 0\nOE\nSE\n");
    return job;
}

// Component layer deliberately has no feature records. PIN numbers differ from ordinals.
inline void add_component_layer(const fs::path& job) {
    write_file(job / "matrix/matrix", f1_matrix() +
        "LAYER {\nNAME=comp_+_top\nROW=4\nCONTEXT=BOARD\nTYPE=COMPONENT\nPOLARITY=POSITIVE\n}\n");
    write_file(job / "steps/pcb/layers/comp_+_top/components",
        "UNITS=MM\nCMP 0 10 5 90 N U1 IC\nTOP 0 10 4 90 N 0 0 5\nTOP 1 10 6 90 N 0 1 1\n"
        "CMP 0 16 5 0 N U2 IC\nTOP 0 17 5 0 N 0 0 5\nTOP 1 15 5 0 N 0 1 1\n");
    write_file(job / "steps/pcb/eda/data",
        "HDR Pads PowerPCB file\nUNITS=MM\nLYR top bot drill\nNET $NONE$ ;;ID=1\n"
        "PKG IC 2 -2 -1 2 1\nRC -2 -1 4 2\nPIN 5 S 1 0 0 U U\nCR 1 0 0.3\n"
        "PIN 1 S -1 0 0 U U\nSQ -1 0 0.3\n");
}

// 嵌套样例：nested 以 90° + 镜像放置 panel（逐级矩阵合成，期望表由测试独立计算）。
inline fs::path make_f2_nested(const std::string& name = "f2-nested") {
    const auto job = make_f2(name);
    write_file(job / "steps" / "nested" / "stephdr",
               "UNITS=MM\nSTEP-REPEAT {\nNAME=panel\nX=0\nY=0\nNX=1\nNY=1\n"
               "ANGLE=90\nMIRROR=YES\nFLIP=NO\n}\n");
    write_file(job / "steps" / "nested" / "profile",
               "UNITS=MM\nS P 0;\nOB 0 0 I\nOS 100 0\nOS 100 100\nOS 0 100\nOS 0 0\nOE\nSE\n");
    fs::create_directories(job / "steps" / "nested" / "layers");
    fs::create_directories(job / "steps" / "nested" / "netlists");
    write_file(job / "steps" / "nested" / "attrlist", "UNITS=MM\n");
    write_file(job / "steps" / "nested" / "eda" / "data",
               "HDR Pads PowerPCB file\nUNITS=MM\nLYR top\nNET $NONE$ ;;ID=1\n");
    return job;
}

} // namespace fixture

#endif // EASYDRC_TESTS_ODB_FIXTURE_HPP
