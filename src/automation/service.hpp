#pragma once
#include "easydrc_ipc.pb.h"
#include "db/document.hpp"
#include <functional>
#include <string_view>

namespace easydrc::dfm { struct Measurement; }
namespace easydrc::ipc {
inline constexpr int maxFrame = 64 * 1024 * 1024;
inline constexpr int maxRequest = 4 * 1024 * 1024;
struct Target {
    std::shared_ptr<db::PcbDocument> doc;
    db::EntityId step;
    std::string name;
    bool active = false;
    std::vector<db::EntityRef> selection;
    bool nestedSelection = false;
    uint64_t unknownRecords = 0;
};
using Desktop = std::function<std::vector<Target>(const Bind*)>;
struct Failure { std::string code, message; };
inline void require(bool ok, std::string_view code, std::string_view message) {
    if (!ok) throw Failure{std::string(code), std::string(message)};
}
struct Regions;
db::EntityRef parseObject(const std::string& scope, const std::string& text);
void writeDistance(const dfm::Measurement& measurement, Distance& out);
struct Worker;
using Control = std::function<void(const Action&, const Context&, db::EntityId,
                                   const std::vector<db::EntityRef>&, Receipt&)>;

// One ordered connection owns one binding and its transient resources.
class Service {
  public:
    explicit Service(Desktop desktop = {}, std::string token = {}, Control control = {})
        : desktop_(std::move(desktop)), token_(std::move(token)), control_(std::move(control)) {}
    std::string handle(const std::string& frame);
    bool authenticated() const { return ready_; }
  private:
    void dispatch(const Request&, Response&);
    void query(const Query&, Page&) const;
    void geometry(const Geometry&, GeometryResult&);
    void check(const Request&, Response&);
    void control(const Action&, Receipt&);
    db::ReadView snapshot(const std::string& contextId) const;
    Desktop desktop_;
    std::string token_;
    Control control_;
    Action preview_;
    std::shared_ptr<Regions> regions_;
    std::shared_ptr<Worker> worker_;
    bool ready_ = false;
    Target offline_;
    std::weak_ptr<db::PcbDocument> bound_;
    db::EntityId step_;
    Context context_;
    std::optional<std::vector<db::EntityRef>> selection_;
    uint64_t run_ = 0;
};
} // namespace easydrc::ipc
