#pragma once
#include "db/document.hpp"
#include <array>
#include <atomic>
#include <functional>
namespace easydrc::dfm {
using namespace easydrc::db;
enum class Grade { Red, Yellow, Green, Clear };
enum class Status { Pass, Fail, Unknown, Empty, Error, Cancelled, Skipped };
enum class Coverage { Layer, Pair, Hole, Feature };
enum class Role { None, Copper, SolderMask, SilkScreen };
enum class WidthKind { None, Neck, Spike };
// DFM uses DBU throughout, including evidence, search radii and lower bounds.
// Distances/projections can be fractional. Polygon areas are in DBU².
struct Bands {
    double red = 75000, yellow = 100000, green = 125000;
};
inline bool validBands(Bands b) {
    return b.red > 0 && b.red <= b.yellow && b.yellow <= b.green && b.green < kCoordMax / 4.0;
}
inline bool validFailurePercent(double value) { return value >= 0 && value <= 100; }
struct Definition {
    std::string id, version, name;
    Role source;
    Coverage coverage;
    Bands defaults;
    std::vector<std::string> program;
};
const std::vector<Definition> &library();
const Definition *lookup(const std::string &id);
struct Entry {
    // An empty target selects the matching solder mask automatically.
    std::string key, id, version, step = "*", layer, target;
    Bands bands;
    bool enabled = true, required = true, allowEmpty = false, redOnly = false, mask = false, redYellow = false;
    bool checkNecks = true, checkSpikes = true;
    double failurePercent = 50;
    uint64_t budget = 1000000;
    double maxAngleDeg = 60;
    bool includeNonSmd = false;
};
inline bool validTrapAngle(double angle) { return angle > 0 && angle <= 90; }
inline bool presenceCheck(const Entry &e) { return e.id == "R2D-016" || e.id == "R2D-021"; }
Entry makeEntry(const Definition &, std::string key);
struct Group {
    std::string id, name;
    uint64_t revision = 1;
    std::vector<Entry> entries;
};
Group defaults(const ReadView &);
struct Evidence {
    EntityRef ref;
    SourceLocator source;
    Edge edge;
    ::db::DPoint point;
};
struct Finding {
    uint64_t number = 0;
    std::string key;
    double value = 0;
    Grade grade = Grade::Clear;
    WidthKind widthKind = WidthKind::None;
    double areaDbu2 = 0, limitDbu = 0;
    std::vector<Polygon> region;
    Evidence a, b;
    bool line = true;
    double angleDeg = 0;
};
Grade classify(double value, Bands);
double assignedLimit(double value, Bands);
struct Counts {
    uint64_t planned = 0;
    std::array<uint64_t, 7> count{};
    bool known = true;
    void add(Status s, uint64_t n = 1) { count[size_t(s)] += n; }
    uint64_t get(Status s) const { return count[size_t(s)]; }
    uint64_t done() const;
};
struct LayerResult {
    EntityId stepId, layerId, targetId;
    std::string step, layer, target;
    Status status = Status::Empty;
    Counts units;
    bool complete = false;
    double search = 0;
    std::optional<double> lower;
    std::optional<Finding> minimum;
    std::vector<Finding> findings;
    std::array<uint64_t, 4> grades{};
};
struct Diagnostic {
    std::string entry, field, code, message, step, layer;
    Evidence source;
};
struct RuleResult {
    Entry entry;
    Coverage coverage{};
    Counts units;
    bool complete = false;
    std::vector<LayerResult> layers;
    std::string parameterKey;
};
// Execution policy only. These options never change rule binding or thresholds.
enum class GapMerge { Auto, Global, Grouped };
struct GapOptions {
    GapMerge merge = GapMerge::Auto;
    unsigned workers = 0; // shared by copper checks and marker groups, 0 = bounded hardware default
    bool verify = false;  // replay the same candidates through the global reference
};
struct GapStats {
    size_t uniquePairs = 0, markers = 0, cellVisits = 0, groups = 0, largestGroup = 0;
    size_t mergedPolygons = 0, voids = 0, unassigned = 0, multiAssigned = 0;
    unsigned workers = 0;
    double scanMs = 0, prepareMs = 0, groupMs = 0, mergeMs = 0, longestMergeMs = 0;
    double subtractMs = 0, voidMergeMs = 0, assignMs = 0, emitMs = 0, referenceMs = 0;
    std::string fallback;
};
struct Stat {
    std::string op, step, layer;
    uint64_t input = 0, output = 0;
    double ms = 0;
    std::vector<std::string> consumers;
    std::string error;
    std::optional<GapStats> gap;
};
struct Record {
    uint64_t run = 0, session = 0, revision = 0, groupRevision = 0, content = 0;
    std::string groupId, groupName, state;
    int64_t started = 0, ended = 0;
    double lockMs = 0;
    unsigned layerSlots = 1;
    bool complete = false, passed = false;
    std::vector<std::string> unmet;
    std::vector<Diagnostic> diagnostics;
    std::vector<Stat> stats;
    std::vector<RuleResult> rules;
};
struct Progress {
    std::string stage;
    size_t done = 0, total = 0;
};
inline constexpr unsigned defaultLayerSlots = 6, maxLayerSlots = 8;
struct Job {
    std::shared_ptr<PcbDocument> doc;
    std::shared_ptr<const Group> group;
    uint64_t session = 0, revision = 0, run = 0;
    std::atomic_bool cancel{false};
    std::function<void(Progress)> progress;
    GapOptions gap;
    unsigned maxLayers = defaultLayerSlots; // concurrency ceiling, further limited by CPU and memory
};
Record execute(const Job &);
} // namespace easydrc::dfm
