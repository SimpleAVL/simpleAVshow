#include "app/JsonRpc.h"
#include <QVariant>
#include <cmath>

namespace sav::jsonrpc {
QString idKey(const QJsonValue& id) {
    if (id.isString()) return "s:" + id.toString();
    if (!id.isDouble()) return {};
    const QVariant number = id.toVariant();
    if (number.typeId() == QMetaType::LongLong) return "i:" + QString::number(number.toLongLong());
    if (number.typeId() == QMetaType::ULongLong) return "u:" + QString::number(number.toULongLong());
    const double d = id.toDouble();
    if (!std::isfinite(d) || std::floor(d) != d || std::abs(d) > 9007199254740992.0) return {};
    return "i:" + QString::number(static_cast<qint64>(d));
}
bool validId(const QJsonValue& id) { return !idKey(id).isEmpty(); }
QJsonObject error(const QJsonValue& id, int code, const QString& message) {
    return {{"jsonrpc", "2.0"}, {"id", id.isUndefined() ? QJsonValue(QJsonValue::Null) : id},
        {"error", QJsonObject{{"code", code}, {"message", message}}}};
}
bool isLongFileTool(const QString& tool) { return tool == "project_action" || tool == "relink_media"; }
}
