#pragma once
#include "db/document.hpp"
#include <QString>

namespace easydrc::app {
// Returns the path to the verified ZIP, or throws before publishing any output.
QString exportFabrication(const db::ReadView &view, db::EntityId step, const QString &parent);
}
