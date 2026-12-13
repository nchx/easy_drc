#pragma once
#include "dfm/ops/geometry.hpp"
namespace easydrc::dfm {
struct Task {
    size_t rule, scope;
    const Definition *definition;
    const StepDefinition *step;
    const LayerDefinition *source;
    const LayerDefinition *target;
};
bool matches(const LayerDefinition &, Role);
std::vector<Task> bind(const ReadView &, const Job &, Record &);
} // namespace easydrc::dfm
