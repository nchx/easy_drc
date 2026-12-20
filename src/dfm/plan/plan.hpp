#pragma once
#include "dfm/dfm.hpp"
namespace easydrc::dfm {
struct Task {
    size_t rule, scope;
    const Definition *definition;
    const StepDefinition *step;
    const LayerDefinition *source;
    const LayerDefinition *target = nullptr;
};
// Compare settings independently of the step and layer selected by each scope.
bool sameParameters(const Entry &, const Entry &);
bool matches(const LayerDefinition &, Role);
struct BoardSides {
    int first = -1, last = -1;
    BoardSides(const ReadView &, const StepDefinition &);
    int side(const LayerDefinition &) const;
    bool outer(const LayerDefinition &) const;
};
std::vector<Task> bind(const ReadView &, const Job &, Record &);
} // namespace easydrc::dfm
