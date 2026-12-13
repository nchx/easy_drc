// ============================================================================
// easydrc_odb_inspect — ODB++ 导入诊断工具
//
// 用法：easydrc_odb_inspect <odb++ 目录或 .tgz/.zip 归档>
// 输出：解析账本、Step 层次、层/特征/网络/器件/钻孔计数与来源指纹。
// ============================================================================
#include "db/document.hpp"
#include "io/odb_importer.hpp"

#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;
using namespace easydrc;
namespace edb = easydrc::db;

namespace {

const char* status_name(edb::ParseStatus status) {
    switch (status) {
    case edb::ParseStatus::Ok:
        return "ok";
    case edb::ParseStatus::OkWithUnknown:
        return "ok-with-unknown";
    case edb::ParseStatus::Failed:
        return "failed";
    case edb::ParseStatus::NotParsed:
        return "not-parsed";
    }
    return "?";
}

void print_counts(const edb::ReadView& view) {
    std::cout << "entities: " << view.store().size() << "\n";
    for (const auto type : edb::kPayloadTypes) {
        const auto count = view.store().size(type);
        if (count)
            std::cout << "  " << edb::to_string(type) << " = " << count << "\n";
    }
}


} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: easydrc_odb_inspect <odb++ directory|archive>\n";
        return 2;
    }
    const fs::path source(argv[1]);
    if (!fs::exists(source)) {
        std::cerr << "not found: " << source << "\n";
        return 2;
    }

    edb::PcbDocument document;
    io::ImportResult result;
    if (fs::is_directory(source))
        result = io::import_odb_directory(document, source);
    else
        result = io::import_odb_archive(document, source);

    std::cout << "source: " << source.string() << "\n";
    std::cout << "result: " << (result.ok ? "ok" : "failed") << "\n";
    if (!result.error.empty())
        std::cout << "error: " << result.error << "\n";
    std::cout << "layers=" << result.layers << " features=" << result.features
              << " nets=" << result.nets << " drills=" << result.drills
              << " components=" << result.components << " instances=" << result.instances
              << " unknown=" << result.unknown_records << "\n";

    for (const auto& item : result.items)
        std::cout << "  [" << status_name(item.status) << "] " << item.file
                  << (item.diagnostic.empty() ? "" : ("  # " + item.diagnostic)) << "\n";

    if (!result.ok)
        return 1;

    auto view = document.read();
    std::cout << "revision=" << view.revision() << " fingerprint="
              << view.sources().fingerprint() << "\n";
    print_counts(view);

    if (const auto* layers = view.by_type(edb::EntityType::LayerDefinition)) {
        std::cout << "layers:\n";
        for (const auto& id : *layers) {
            const auto* layer = view.find<edb::LayerDefinition>(id);
            if (!layer)
                continue;
            std::cout << "  " << layer->name << " row=" << layer->row
                      << " type=" << edb::layer_type_name(layer->matrix_type)
                      << " context=" << static_cast<int>(layer->matrix_context)
                      << " polarity=" << (layer->polarity == edb::Polarity::Negative ? "N" : "P")
                      << "\n";
        }
    }

    if (const auto* steps = view.by_type(edb::EntityType::StepDefinition)) {
        std::cout << "root step: " << view.root_step().to_string() << "\n";
        for (const auto& id : *steps) {
            const auto* step = view.find<edb::StepDefinition>(id);
            if (!step)
                continue;
            std::cout << "  step " << step->name << " id=" << id.to_string()
                      << " thickness=" << step->thickness_mm
                      << " instances=" << (view.instances_of(step->header.id) ? view.instances_of(step->header.id)->size() : 0)
                      << " machining=" << (view.drills_of(step->header.id) ? view.drills_of(step->header.id)->size() : 0)
                      << " profile_complete=" << step->profile_complete << "\n";
            if (const auto* instances = view.instances_of(id)) {
                for (const auto instance_id : *instances) {
                    const auto* instance = view.find<edb::StepInstance>(instance_id);
                    if (!instance)
                        continue;
                    std::cout << "    array " << instance->step_name
                              << " origin=(" << edb::coord_to_mm(instance->origin.x()) << ","
                              << edb::coord_to_mm(instance->origin.y()) << ")mm"
                              << " dx=" << instance->dx_mm << " dy=" << instance->dy_mm
                              << " nx=" << instance->nx << " ny=" << instance->ny
                              << " angle=" << instance->angle_deg
                              << " edits=" << instance->edits.size() << "\n";
                }
            }
        }
    }
    return 0;
}
