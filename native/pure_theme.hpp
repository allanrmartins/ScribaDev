#pragma once
#include "desktop.hpp"
#include <QtGui/QIcon>
#include <QtWidgets/QWidget>

namespace scriba::pure {
QString asset(const QString& path);
QIcon icon(const QString& name, const QString& color = {});
const Tokens& themePalette(const QString& slug);
Tokens applyTheme(const QString& slug, double zoom);
QString modelPath(const QString& profile, const QString& model, QWidget* owner);
}
