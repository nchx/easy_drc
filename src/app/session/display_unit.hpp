#pragma once

#include "db/units.hpp"

#include <QLocale>
#include <QString>

#include <cmath>
#include <optional>

namespace easydrc::app {
static_assert(db::kUnitsPerMm == 500000.0);

struct DisplayUnit {
    static constexpr double dbuPerMillimeter = db::kUnitsPerMm;
    static constexpr double dbuPerMil = dbuPerMillimeter * 0.0254;
    static constexpr double dbuPerInch = dbuPerMillimeter * 25.4;

    QString name = QStringLiteral("mm");
    double dbuPerUnit = dbuPerMillimeter;

    static std::optional<DisplayUnit> tryFromName(const QString &value) {
        const auto normalized = value.trimmed().toLower();
        if (normalized == QStringLiteral("mil"))
            return DisplayUnit{QStringLiteral("mil"), dbuPerMil};
        if (normalized == QStringLiteral("inch"))
            return DisplayUnit{QStringLiteral("inch"), dbuPerInch};
        if (normalized == QStringLiteral("mm"))
            return DisplayUnit{QStringLiteral("mm"), dbuPerMillimeter};
        if (normalized == QStringLiteral("dbu"))
            return DisplayUnit{QStringLiteral("dbu"), 1.0};
        return {};
    }

    static DisplayUnit fromName(const QString &value) {
        return tryFromName(value).value_or(DisplayUnit{});
    }

    double length(double dbu) const { return dbu / dbuPerUnit; }
    double area(double dbu2) const { return dbu2 / (dbuPerUnit * dbuPerUnit); }
    double toDbu(double value) const { return value * dbuPerUnit; }
    double fromMillimeters(double value) const { return length(value * dbuPerMillimeter); }
    double scaleFromMillimeters(double value) const { return value * dbuPerUnit / dbuPerMillimeter; }

    // Short fixed-point display, with enough places to round-trip a 2 nm grid point.
    int camLengthDecimals() const {
        return name == "inch" ? 8 : name == "mil" ? 5 : name == "dbu" ? 0 : 6;
    }

    QString camLengthText(double displayed) const {
        const int places = camLengthDecimals();
        auto result = QString::number(displayed, 'f', places);
        if (places) {
            while (result.endsWith('0')) result.chop(1);
            if (result.endsWith('.')) result.chop(1);
        }
        return result == "-0" ? QStringLiteral("0") : result;
    }

    std::optional<double> numericToDbu(double value) const {
        if (!std::isfinite(value))
            return {};
        const double dbu = std::round(toDbu(value));
        return std::isfinite(dbu) ? std::optional<double>(dbu) : std::nullopt;
    }

    std::optional<double> inputToDbu(const QString &text) const {
        bool ok = false;
        const double value = QLocale::c().toDouble(text.trimmed(), &ok);
        if (!ok)
            return {};
        return numericToDbu(value);
    }

    QString lengthText(double dbu) const {
        return std::isfinite(dbu) && dbu > 0
                   ? QString::number(length(dbu), 'g', QLocale::FloatingPointShortest)
                   : QString();
    }

    std::optional<double> editedDbu(const QString &text, const QString &displayedText, double originalDbu) const {
        if (text == displayedText)
            return originalDbu;
        return inputToDbu(text);
    }

    QString areaName() const { return name + QStringLiteral("²"); }
};
} // namespace easydrc::app
