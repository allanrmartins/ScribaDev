#pragma once

#include "desktop.hpp"
#include <QWidget>
#include <functional>
#include <optional>
#include <QStringList>

namespace scriba::pure {
void verifyPreferences(const QString& profile,const Tokens& theme,const QString& screenshots);
void previewSetup(QWidget* wizard,int cores,int ramGB,int diskGB);
bool startup(std::optional<bool> change={});
std::optional<int> preferencesCli(const QString& profile,const QStringList& args);
QString unprotect(const QString& value);
QWidget* settings(QWidget* owner, const Tokens& theme, const QString& profile, std::function<void()> saved);
QWidget* setup(QWidget* owner, const Tokens& theme, const QString& profile, std::function<void()> finished);
}
