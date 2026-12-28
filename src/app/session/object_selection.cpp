#include "project_session.hpp"
#include "canvas.hpp"
#include "db/feature_bounds.hpp"
#include "dfm/ops/geometry.hpp"

#include <dbPolygonTools.h>
#include <QTransform>
#include <algorithm>
#include <cmath>

namespace easydrc::app {
namespace {
using db::EntityType;
using view::Kind;
constexpr int allGeometry = 15;
constexpr int netMask = 16;
constexpr int componentMask = 32;

int camKind(EntityType type) {
    switch (type) {
    case EntityType::LineStroke: return 1;
    case EntityType::ArcStroke: return 2;
    case EntityType::Flash: return 4;
    case EntityType::Surface: return 8;
    default: return 0;
    }
}

// Read directly from the snapshot. Box selection only needs the bounds of each candidate.
template<class Visitor>
void visitArtwork(const db::ReadView& snapshot, db::EntityRef ref, Visitor visit) {
    switch (ref.type) {
    case EntityType::LineStroke: visit(snapshot.find<db::LineStroke>(ref.id)); break;
    case EntityType::ArcStroke: visit(snapshot.find<db::ArcStroke>(ref.id)); break;
    case EntityType::Flash: visit(snapshot.find<db::Flash>(ref.id)); break;
    case EntityType::Surface: visit(snapshot.find<db::Surface>(ref.id)); break;
    default: break;
    }
}

const db::FeatureHeader* artworkHeader(const db::ReadView& snapshot, db::EntityRef ref) {
    const db::FeatureHeader* header = nullptr;
    visitArtwork(snapshot, ref, [&](const auto* item) { if (item) header = &item->header; });
    return header;
}

const db::NetIntent* namedNet(const db::ReadView& snapshot, db::EntityId step, const std::string& name) {
    const db::NetIntent* result = nullptr;
    if (const auto* named = snapshot.by_net(name)) {
        for (auto candidate : *named) {
            if (candidate.type != EntityType::NetIntent) continue;
            const auto* intent = snapshot.find<db::NetIntent>(candidate.id);
            if (!intent || intent->header.definition_id != step) continue;
            if (result) return nullptr;
            result = intent;
        }
    }
    return result;
}

const db::NetIntent* netFor(const db::ReadView& snapshot, db::EntityRef ref, const db::FeatureHeader& h) {
    if (snapshot.net_conflict(ref)) return nullptr;
    const auto& ids = snapshot.nets_for_object(ref);
    const auto* net = ids.size() == 1 ? snapshot.find<db::NetIntent>(ids.front().id) : nullptr;
    // A named stroke can lack a FID. Never override explicit or conflicting membership.
    if (ids.empty() && h.net && !h.net->empty() && *h.net != "$NONE$")
        net = namedNet(snapshot, h.definition_id, *h.net);
    if (!net || net->header.definition_id != h.definition_id || net->net_name.empty() ||
        net->net_name == "$NONE$" || (h.net && !h.net->empty() && *h.net != net->net_name))
        return nullptr;
    return net;
}

double segmentDistance(QPointF p, QPointF a, QPointF b) {
    const auto v = b - a;
    const double length2 = QPointF::dotProduct(v, v);
    const auto d = p - a - v * (length2 ? std::clamp(QPointF::dotProduct(p - a, v) / length2, 0., 1.) : 0.);
    return std::hypot(d.x(), d.y());
}

// Test the same apertures and swept meshes as the film renderer. Coordinates
// here and in the shaders are millimetres relative to the page origin.
double distanceTo(const view::LayerInput& input, QPointF world) {
    view::LayerCache cache;
    cache.reset(input);
    if (cache.pages.empty()) return INFINITY;
    const auto& [key, page] = *cache.pages.begin();
    const auto& i = page.instances.front();
    const QPointF p = world - QPointF(key.tileX, key.tileY) * view::LayerCache::tileMm
                            - QPointF(i.ax, i.ay);
    if (i.kind == Kind::Line)
        return segmentDistance(p, {}, {i.bx - i.ax, i.by - i.ay}) - i.halfWidth;
    const double radius = std::hypot(p.x(), p.y());
    if (i.kind == Kind::Circle) return radius - i.bx;
    if (i.kind == Kind::Arc) {
        const double mid = i.by + i.angle * .5;
        const double half = std::abs(i.angle) * .5;
        const double angle = std::abs(std::remainder(std::atan2(p.y(), p.x()) - mid, 2 * db::kPi));
        const double delta = std::max(0., angle - half);
        return std::hypot(radius * std::cos(delta) - i.bx, radius * std::sin(delta)) - i.halfWidth;
    }
    const auto local = QTransform().rotateRadians(-i.angle).map(QPointF(p.x(), i.mirror ? -p.y() : p.y()));
    if (i.kind == Kind::Rectangle)
        return std::hypot(std::max(0., std::abs(local.x()) - i.bx), std::max(0., std::abs(local.y()) - i.by));

    const auto& mesh = cache.meshes.at(key.mesh);
    auto vertex = [&](size_t n) {
        const auto& v = mesh.vertices[mesh.indices[n]];
        return QPointF(v[0], v[1]) * i.bx;
    };
    auto side = [&](QPointF a, QPointF b) {
        return (b.x()-a.x())*(local.y()-a.y()) - (b.y()-a.y())*(local.x()-a.x());
    };
    for (size_t n = 0; n + 2 < mesh.indices.size(); n += 3) {
        const auto a = vertex(n), b = vertex(n+1), c = vertex(n+2);
        const auto x = side(a,b), y = side(b,c), z = side(c,a);
        if ((std::min({x,y,z}) >= 0 || std::max({x,y,z}) <= 0) && x+y+z != 0)
            return 0;
    }
    return INFINITY;
}
} // namespace

void ProjectSession::setPickMask(int mask) {
    mask &= allGeometry | netMask | componentMask;
    if (mask == pickMask_) return;
    pickMask_ = mask;
    if ((mask & pickedKind_) != pickedKind_) clearPicked();
    Q_EMIT pickMaskChanged();
}

void ProjectSession::clearPicked() {
    if (!picked_) return;
    picked_.reset();
    pickedNet_ = {};
    pickedNetProperties_.clear();
    pickedLayer_.clear();
    pickedKind_ = 0;
    Q_EMIT pickedChanged();
}

void ProjectSession::refreshPickedNet(const db::ReadView& snapshot) {
    const auto* net = snapshot.find<db::NetIntent>(pickedNet_);
    if (!net || !picked_) return clearPicked();

    // One immutable overlay, restricted to the clicked occurrence and visible films.
    auto overlay = std::make_shared<view::LayerInput>();
    overlay->root = step_;
    overlay->selectedPath = picked_->selectedPath;
    overlay->steps = picked_->steps;
    std::map<std::string, std::set<db::EntityRef>> groups;
    const auto& members = snapshot.objects_for_net(pickedNet_);
    auto include = [&](db::EntityRef ref, const db::FeatureHeader& h) {
        const auto* layer = snapshot.find<db::LayerDefinition>(h.layer_id);
        groups[layer ? layer->name : h.layer].insert(ref);
    };
    for (const auto& ref : members) {
        const auto* h = artworkHeader(snapshot, ref);
        if (h && netFor(snapshot, ref, *h) == net) include(ref, *h);
    }
    auto memberCount = members.size();
    // Resolve the name once for the entire overlay, even for large power nets.
    const auto* named = snapshot.by_net(net->net_name);
    if (named && named->size() > 1 && namedNet(snapshot, net->header.definition_id, net->net_name) == net) {
        for (auto ref : *named) {
            const auto* h = artworkHeader(snapshot, ref);
            if (!h || h->definition_id != net->header.definition_id || snapshot.net_conflict(ref) ||
                !snapshot.nets_for_object(ref).empty()) continue;
            include(ref, *h);
            ++memberCount;
        }
    }

    QStringList names;
    for (int row = 0; row < layers_.rowCount(); ++row) {
        if (!layers_.data(layers_.index(row), LayerListModel::VisibleRole).toBool()) continue;
        const auto name = layers_.nameAt(row);
        const auto group = groups.find(name.toStdString());
        if (group == groups.end()) continue;
        auto film = view::readLayer(snapshot, step_, group->first, &group->second);
        if (film.objects.empty()) continue;
        names.append(name);
        overlay->objects.merge(film.objects);
        overlay->symbols.merge(film.symbols);
    }
    if (overlay->objects.empty()) return clearPicked();
    for (auto& entry : overlay->objects)
        db::feature_header(entry.second)->polarity = db::Polarity::Positive;

    pickedNetProperties_.clear();
    auto add = [&](QString key, QString text) {
        pickedNetProperties_.append(QVariantMap{{"key", key}, {"value", text}});
    };
    add("类型", "网络");
    add("网络", QString::fromStdString(net->net_name));
    add("可见图层", names.join("、"));
    add("高亮图元", QString::number(overlay->objects.size()));
    add("网络成员", QString::number(memberCount));
    add("网络点", QString::number(net->points.size()));
    for (const auto& attr : net->attributes)
        add(QString::fromStdString(attr.name), attr.value.empty() ? QStringLiteral("✓") : QString::fromStdString(attr.value));
    picked_ = std::move(overlay);
    Q_EMIT pickedChanged();
}

void ProjectSession::updateHighlight(QObject* canvas) {
    if (auto* overlay = qobject_cast<view::Canvas*>(canvas))
        overlay->showSelection(camPreview_ ? camPreview_ : picked_);
}

void ProjectSession::pickObject(QPointF world, double zoom, bool mirrored) {
    pickImpl(world, zoom, mirrored, false, 0);
}

void ProjectSession::camPick(QPointF world, double zoom, bool mirrored, int mode) {
    if (pickMask_ == netMask) return pickObject(world, zoom, mirrored);
    pickImpl(world, zoom, mirrored, true, mode);
}

void ProjectSession::pickImpl(QPointF world, double zoom, bool mirrored, bool editing, int mode) {
    if (!documentOpen() || !pickMask_ || !(zoom > 0)) return clearPicked();
    const auto snapshot = view();
    const double tolerance = 3. / zoom;
    std::map<std::string, int> visible, componentLayers;
    for (int n = 0; n < layers_.rowCount(); ++n) {
        if (!layers_.data(layers_.index(n), LayerListModel::VisibleRole).toBool()) continue;
        const auto name = layers_.nameAt(n).toStdString();
        if (!editing || layers_.editable(n)) visible[name] = mirrored ? -n : n;
        if ((pickMask_ & componentMask) &&
            layers_.data(layers_.index(n), LayerListModel::TypeRole).toString() == QStringLiteral("COMPONENT"))
            componentLayers[name] = mirrored ? -n : n;
    }

    if (visible.empty() && componentLayers.empty()) return clearPicked();
    const int geometryMask = pickMask_ & allGeometry;
    const bool smallestFirst = geometryMask == allGeometry;
    const bool expandNet = !editing && !smallestFirst && (pickMask_ & netMask);
    db::EntityId winnerNet;
    std::shared_ptr<view::LayerInput> winner;
    std::tuple<double, int, double, int, double, double> best;
    std::vector<db::PlacementRef> path;
    std::function<void(db::EntityId, QPointF)> visit = [&](db::EntityId step, QPointF local) {
        const double x = local.x() * db::kUnitsPerMm, y = local.y() * db::kUnitsPerMm;
        const double r = std::ceil(tolerance * db::kUnitsPerMm) + 1;
        const db::Box box(db::bounded_coord(x-r), db::bounded_coord(y-r),
                          db::bounded_coord(x+r), db::bounded_coord(y+r));
        auto candidates = snapshot.query_bbox(box);
        // Sparse edits may move a feature outside its indexed definition bounds.
        for (const auto& cell : path)
            for (const auto& edit : snapshot.find<db::StepInstance>(cell.instance)->edits)
                if (edit.unit_x == cell.ix && edit.unit_y == cell.iy)
                    candidates.push_back({edit.target_type, edit.target});

        for (auto ref : candidates) {
            if (ref.type == EntityType::Component && !componentLayers.empty()) {
                const auto* c = snapshot.find<db::Component>(ref.id);
                if (!c || c->header.definition_id != step) continue;
                const auto* layer = snapshot.find<db::LayerDefinition>(c->layer_id);
                if (!layer || layer->matrix_type != db::LayerType::Component) continue;
                const auto it = componentLayers.find(layer->name);
                if (it == componentLayers.end()) continue;
                auto drawing = view::componentDrawing(snapshot, *c, path);
                const double distance = drawing.distance(world, tolerance);
                if (distance > tolerance) continue;
                const auto bounds = db::entity_bounds(*c, snapshot.store());
                const double area = double(bounds.width()) * bounds.height();
                const auto rank = std::make_tuple(distance, expandNet ? 2 : 0, smallestFirst ? area : 0.,
                                                  it->second, area, -double(ref.id.slot));
                if (winner && rank >= best) continue;
                best = rank;
                winnerNet = {};
                winner = std::make_shared<view::LayerInput>();
                winner->root = step_;
                winner->selectedPath = path;
                for (const auto& cell : path)
                    winner->steps.emplace(cell.instance, *snapshot.find<db::StepInstance>(cell.instance));
                winner->components.push_back(std::move(drawing));
                continue;
            }
            const int kind = camKind(ref.type);
            visitArtwork(snapshot, ref, [&](const auto* feature) {
                if ((editing && !path.empty()) || !feature || (!expandNet && !(geometryMask & kind))) return;
                if constexpr (std::is_same_v<std::decay_t<decltype(*feature)>, db::Surface>)
                    if (editing && feature->role != db::SurfaceRole::Artwork) return;
                const auto& h = feature->header;
                if (h.definition_id != step) return;
                const auto* layer = snapshot.find<db::LayerDefinition>(h.layer_id);
                const auto& name = layer ? layer->name : h.layer;
                auto it = visible.find(name);
                if (it == visible.end()) return;
                const auto bounds = db::entity_bounds(*feature, snapshot.store());
                if (bounds.empty()) return;
                bool edited = false;
                for (size_t n = 0; n < path.size(); ++n)
                    for (const auto& e : snapshot.find<db::StepInstance>(path[n].instance)->edits)
                        edited |= e.matches(ref, path[n].ix, path[n].iy, path.data()+n+1, path.size()-n-1);
                if (!edited && !bounds.touches(box)) return;
                const auto* net = netFor(snapshot, ref, h);
                // A net may be picked through any of its members. The other
                // checkboxes control standalone geometry, not net membership.
                if (!net && !(geometryMask & kind)) return;
                const std::set<db::EntityRef> only{ref};
                auto input = view::readLayer(snapshot, step_, name, &only);
                if (input.objects.empty()) return;
                input.negative = false;
                input.selectedPath = path;
                for (const auto& cell : path)
                    input.steps.emplace(cell.instance, *snapshot.find<db::StepInstance>(cell.instance));
                auto* header = db::feature_header(input.objects.begin()->second);
                *header = h;
                double distance;
                if constexpr (std::is_same_v<std::decay_t<decltype(*feature)>, db::Surface>) {
                    // Do not triangulate an entire copper pour on the input thread.
                    const auto point = db::Point(db::bounded_coord(std::round(x)), db::bounded_coord(std::round(y)));
                    if (edited) {
                        distance = distanceTo(input, world);
                    } else {
                        distance = INFINITY;
                        for (const auto& poly : feature->outline->polygons())
                            if (::db::inside_poly(poly.begin_edge(), point) >= 0) { distance = 0; break; }
                    }
                } else {
                    distance = distanceTo(input, world);
                }
                if (distance > tolerance) return;
                // Direct hits beat tolerance-only hits. With all types enabled,
                // rank the individual feature before its layer or parent net.
                const double area = double(bounds.width()) * bounds.height();
                // A trace crossing a pour must remain reachable in network mode,
                // including across visible layers and when the view is mirrored.
                const int priority = !expandNet ? 0 : !net ? 2 : kind == 8 ? 1 : 0;
                const auto rank = std::make_tuple(std::max(0., distance), priority, smallestFirst ? area : 0.,
                                                  it->second, area, -double(h.draw_order));
                if (winner && rank >= best) return;
                best = rank;
                if (net) header->net = net->net_name;
                winnerNet = expandNet && net ? net->header.id : db::EntityId{};
                winner = std::make_shared<view::LayerInput>(std::move(input));
                if (!editing) {
                    pickedLayer_ = QString::fromStdString(name);
                    pickedKind_ = kind;
                }
            });
        }
        if (editing && componentLayers.empty()) return;
        if (const auto* children = snapshot.instances_of(step)) {
            for (auto id : *children) {
                const auto* s = snapshot.find<db::StepInstance>(id);
                if (!s || !s->step_definition_id.valid()) continue;
                QTransform inverse;
                inverse.scale(s->mirror ? -1 : 1, s->flip ? -1 : 1).rotate(-s->angle_deg);
                for (uint32_t iy = 0; iy < s->ny; ++iy)
                    for (uint32_t ix = 0; ix < s->nx; ++ix) {
                        const QPointF origin(db::coord_to_mm(s->origin.x()) + ix*s->dx_mm,
                                             db::coord_to_mm(s->origin.y()) + iy*s->dy_mm);
                        path.push_back({id, int(ix), int(iy)});
                        visit(s->step_definition_id, inverse.map(local - origin));
                        path.pop_back();
                    }
            }
        }
    };
    visit(step_, world);
    if (winner && !winner->components.empty()) {
        const auto id = winner->components.front().id;
        if (mode == 1 && picked_ && !picked_->components.empty() && picked_->components.front().id == id &&
            picked_->selectedPath == winner->selectedPath) return clearPicked();
        const auto* component = snapshot.find<db::Component>(id);
        pickedLayer_ = QString::fromStdString(snapshot.find<db::LayerDefinition>(component->layer_id)->name);
        pickedKind_ = componentMask;
        pickedPolarity_ = -1;
        pickedNet_ = {};
        pickedNetProperties_.clear();
        picked_ = std::move(winner);
        Q_EMIT pickedChanged();
        return;
    }
    if (editing && winner) return selectCamRefs(snapshot, {winner->objects.begin()->first}, mode);
    if (!winner && mode) return;
    if (!winner) return clearPicked();
    pickedNet_ = winnerNet;
    pickedNetProperties_.clear();
    if (pickedNet_.valid()) {
        pickedKind_ = netMask;
        picked_ = std::move(winner);
        return refreshPickedNet(snapshot);
    }
    pickedPolarity_ = db::feature_header(winner->objects.begin()->second)->polarity == db::Polarity::Negative;
    db::feature_header(winner->objects.begin()->second)->polarity = db::Polarity::Positive;
    picked_ = std::move(winner);
    Q_EMIT pickedChanged();
}

int ProjectSession::pickedCount() const {
    return !picked_ ? 0 : pickedNet_.valid() ? 1 : int(picked_->objects.size() + picked_->components.size());
}

std::optional<std::vector<db::EntityRef>> ProjectSession::selectedObjects() const {
    std::vector<db::EntityRef> refs;
    if (!picked_) return refs;
    if (!picked_->selectedPath.empty()) return std::nullopt;
    if (pickedNet_.valid()) return std::vector<db::EntityRef>{{EntityType::NetIntent, pickedNet_}};
    refs.reserve(pickedCount());
    for (const auto& item : picked_->objects) refs.push_back(item.first);
    for (const auto& c : picked_->components) refs.push_back({EntityType::Component, c.id});
    return refs;
}

namespace {
bool drawable(const db::ReadView& v, db::EntityRef ref) {
    if (ref.type == EntityType::Surface) {
        const auto* s = v.find<db::Surface>(ref.id);
        return s && s->role == db::SurfaceRole::Artwork && !s->bbox().empty();
    }
    if (ref.type == EntityType::Flash) {
        const auto* p = v.find<db::Flash>(ref.id);
        const auto* s = p ? v.find<db::SymbolDefinition>(p->symbol_id) : nullptr;
        return s && s->decode_ok && !s->zero_aperture() && p->scale > 0;
    }
    auto stroke = [&](const auto* item) {
        if (!item) return false;
        const auto* s = v.find<db::SymbolDefinition>(item->symbol_id);
        return db::circular_width(item->width_mm, s) > 0 ||
               (s && s->decode_ok && s->shape != db::SymbolDefinition::Shape::Circle);
    };
    if (ref.type == EntityType::LineStroke) return stroke(v.find<db::LineStroke>(ref.id));
    return ref.type == EntityType::ArcStroke && stroke(v.find<db::ArcStroke>(ref.id));
}
}

void ProjectSession::camSelectAll() {
    if (!documentOpen()) return;
    const auto snapshot = view();
    std::set<db::EntityRef> refs;
    for (int row = 0; row < layers_.rowCount(); ++row) {
        if (!layers_.editable(row)) continue;
        const auto id = snapshot.layer_id(layers_.nameAt(row).toStdString());
        if (const auto* objects = snapshot.by_layer(step_, id))
            for (auto ref : *objects) if (camKind(ref.type) & pickMask_) refs.insert(ref);
    }
    selectCamRefs(snapshot, std::move(refs), 0);
}

void ProjectSession::camBox(QPointF first, QPointF last, int mode, bool crossing) {
    if (!documentOpen()) return;
    const auto snapshot = view();
    auto point = [](QPointF p) {
        return db::Point(db::rounded_coord(p.x() * db::kUnitsPerMm), db::rounded_coord(p.y() * db::kUnitsPerMm));
    };
    const db::Box box(point(first), point(last));
    std::set<db::LayerId> allowed;
    for (int i = 0; i < layers_.rowCount(); ++i)
        if (layers_.editable(i)) allowed.insert(snapshot.layer_id(layers_.nameAt(i).toStdString()));
    const ::db::Region window(box);
    std::set<db::EntityRef> refs;
    for (auto ref : snapshot.query_bbox(box)) {
        if (!(camKind(ref.type) & pickMask_)) continue;
        db::Box bounds;
        visitArtwork(snapshot, ref, [&](const auto* feature) {
            if (feature && feature->header.definition_id == step_ && allowed.count(feature->header.layer_id))
                bounds = db::entity_bounds(*feature, snapshot.store());
        });
        if (bounds.empty() || !bounds.touches(box)) continue;
        if (bounds.left() >= box.left() && bounds.right() <= box.right() &&
            bounds.bottom() >= box.bottom() && bounds.top() <= box.top()) {
            refs.insert(ref);
        } else if (crossing) {
            // A window inside a copper cutout must not select the pour.
            try {
                auto shape = dfm::featureShape(snapshot, ref, dfm::Job{});
                if (!shape.select_interacting(window).empty()) refs.insert(ref);
            } catch (const std::exception&) {
                // Incomplete source apertures cannot establish an intersection.
            }
        }
    }
    selectCamRefs(snapshot, std::move(refs), mode);
}

void ProjectSession::selectCamRefs(const db::ReadView& snapshot, std::set<db::EntityRef> refs, int mode) {
    // 0 replaces, 1 toggles (Ctrl), 2 extends (Shift).
    if (mode && picked_ && !pickedNet_.valid() && picked_->selectedPath.empty()) {
        for (const auto& [ref, value] : picked_->objects)
            if (!refs.insert(ref).second && mode == 1) refs.erase(ref);
    }
    std::map<db::LayerId, std::string> editable;
    for (int row = 0; row < layers_.rowCount(); ++row) {
        if (!layers_.editable(row)) continue;
        const auto name = layers_.nameAt(row).toStdString();
        editable.emplace(snapshot.layer_id(name), name);
    }
    std::map<std::string, std::set<db::EntityRef>> groups;
    for (auto ref : refs) {
        const auto* h = artworkHeader(snapshot, ref);
        if (!h || h->definition_id != step_) continue;
        const auto layer = editable.find(h->layer_id);
        if (layer != editable.end() && drawable(snapshot, ref)) groups[layer->second].insert(ref);
    }
    auto overlay = std::make_shared<view::LayerInput>();
    overlay->root = step_;
    for (const auto& [name, subset] : groups) {
        auto film = view::readLayer(snapshot, step_, name, &subset);
        overlay->objects.merge(film.objects);
        overlay->symbols.merge(film.symbols);
    }
    if (overlay->objects.empty()) return clearPicked();
    pickedLayer_ = QString::fromStdString(groups.begin()->first);
    pickedNet_ = {};
    pickedNetProperties_.clear();
    pickedKind_ = 0;
    pickedPolarity_ = db::feature_header(overlay->objects.begin()->second)->polarity == db::Polarity::Negative;
    for (auto& [ref, value] : overlay->objects) {
        auto* h = db::feature_header(value);
        pickedKind_ |= camKind(ref.type);
        if (pickedPolarity_ != int(h->polarity == db::Polarity::Negative)) pickedPolarity_ = -1;
        if (overlay->objects.size() == 1) {
            *h = *artworkHeader(snapshot, ref);
            if (const auto* net = netFor(snapshot, ref, *h)) h->net = net->net_name;
        }
        h->polarity = db::Polarity::Positive;
    }
    picked_ = std::move(overlay);
    Q_EMIT pickedChanged();
}

QVariantList ProjectSession::objectProperties() const {
    QVariantList rows;
    if (!picked_) return rows;
    if (pickedNet_.valid()) return pickedNetProperties_;
    if (pickedCount() > 1) {
        const QStringList labels{"直线", "圆弧", "焊盘", "面域"};
        int counts[allGeometry + 1]{};
        for (const auto& [ref, value] : picked_->objects) ++counts[camKind(ref.type)];
        for (int i = 0; i < labels.size(); ++i) {
            const auto count = counts[std::size_t{1} << i];
            if (count) rows.append(QVariantMap{{"key", labels[i]}, {"value", QString::number(count)}});
        }
        return rows;
    }
    const auto unit = DisplayUnit::fromName(unit_);
    auto add = [&](QString key, QString text) {
        rows.append(QVariantMap{{"key", key}, {"value", text}});
    };
    auto number = [](double v) { return QString::number(v, 'g', 13); };
    auto length = [&](double mm) { return unit.camLengthText(unit.fromMillimeters(mm)) + " " + unit.name; };
    const auto ref = picked_->components.empty() ? picked_->objects.begin()->first
        : db::EntityRef{EntityType::Component, picked_->components.front().id};
    auto point = [&](db::Point local) {
        const auto p = db::transform_path(picked_->selectedPath, local, ref,
            [&](db::EntityId id) { return &picked_->steps.at(id); });
        return unit.camLengthText(unit.length(p.x())) + ", " + unit.camLengthText(unit.length(p.y())) + " " + unit.name;
    };
    if (ref.type == EntityType::Component) {
        if (!documentOpen()) return rows;
        const auto snapshot = view();
        const auto* c = snapshot.find<db::Component>(ref.id);
        if (!c) return rows;
        const auto* fp = snapshot.footprint_for_component(*c);
        add("类型", "器件");
        add("位号", QString::fromStdString(c->refdes));
        add("图层", pickedLayer_);
        add("放置面", c->mirror ? "底面" : "顶面");
        add("位置", point(c->location));
        add("局部旋转", number(c->rotation_deg) + "°");
        add("镜像", QString::fromStdString(c->mirror_text));
        add("器件名", QString::fromStdString(c->part_name));
        add("封装", QString::fromStdString(fp ? fp->name : c->footprint_name));
        add("封装引用", QString::fromStdString(c->package_ref));
        add("引脚数", QString::number(snapshot.pins_for_component(ref.id).size()));
        if (!fp || !fp->geometry_complete) add("封装几何", fp ? "轮廓不完整" : "未匹配");
        for (const auto& prop : c->properties) {
            const auto key = QString::fromStdString(prop.name);
            const auto lower = key.toLower();
            if (prop.value.empty() || (lower == "footprint" && prop.value == (fp ? fp->name : c->footprint_name)) ||
                (lower == "designator" && prop.value == c->refdes) || (lower == "device" && prop.value == c->part_name))
                continue;
            add(key, QString::fromStdString(prop.value));
        }
        return rows;
    }
    const auto& value = picked_->objects.begin()->second;
    const auto* header = db::feature_header(value);
    add("类型", pickedKind_ == 1 ? "直线" : pickedKind_ == 2 ? "圆弧" : pickedKind_ == 4 ? "焊盘" : "面域");
    add("图层", pickedLayer_);
    if (header->net) add("网络", QString::fromStdString(*header->net));
    const auto* symbol = picked_->symbols.empty() ? nullptr : &picked_->symbols.begin()->second;
    auto width = [&](double mm) {
        double w = db::circular_width(mm, symbol);
        const auto& path = picked_->selectedPath;
        for (size_t n = path.size(); n > 0; --n) {
            const auto& cell = path[n-1];
            for (const auto& edit : picked_->steps.at(cell.instance).edits)
                if (edit.matches(ref, cell.ix, cell.iy, path.data()+n, path.size()-n))
                    w = std::max(0., w + edit.width_delta_mm);
        }
        if (w > 0) add("线宽", length(w));
    };
    if (auto* line = std::get_if<db::LineStroke>(&value)) {
        width(line->width_mm);
        add("起点", point(line->seg.p1()));
        add("终点", point(line->seg.p2()));
        add("长度", length(line->seg.length() * db::kQ_MM));
    } else if (auto* arc = std::get_if<db::ArcStroke>(&value)) {
        width(arc->width_mm);
        add("圆心", point(arc->arc.center));
        add("半径", length(arc->arc.radius() * db::kQ_MM));
        add("起点", point(arc->arc.start));
        add("终点", point(arc->arc.end));
        add("圆心角", number(std::abs(arc->arc.angles().second) * 180 / db::kPi) + "°");
    } else if (auto* flash = std::get_if<db::Flash>(&value)) {
        add("位置", point(flash->location));
        add("局部旋转", number(flash->rotation_deg) + "°");
        if (symbol) {
            const auto box = db::symbol_bounds(*symbol);
            if (!box.empty()) {
                add("宽度", length(box.width() * db::kQ_MM * flash->scale));
                add("高度", length(box.height() * db::kQ_MM * flash->scale));
            }
        }
    } else if (auto* surface = std::get_if<db::Surface>(&value)) {
        const auto box = surface->bbox();
        add("局部宽度", length(box.width() * db::kQ_MM));
        add("局部高度", length(box.height() * db::kQ_MM));
        add("岛屿数", QString::number(surface->outline->islands().size()));
    }
    if (symbol) add("符号", QString::fromStdString(symbol->name));
    add("极性", pickedPolarity_ == 1 ? "负" : "正");
    add("对象 ID", QString::fromStdString(ref.id.to_string()));
    return rows;
}
} // namespace easydrc::app
