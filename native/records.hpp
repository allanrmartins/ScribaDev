#pragma once
#include "desktop.hpp"
#include <QtWidgets/QWidget>
#include <QtCore/QVariant>
#include <optional>
namespace scriba::pure {
std::optional<int> recordsCli(const QString& profile,const QStringList& args);
QList<QVariantMap> pending(const QString& profile,int limit=5);
QVariantMap homeStats(const QString& profile);
QString askAI(const QString& profile,const QString& system,const QString& user,bool chat=false);
QWidget* notes(QWidget* owner,const Tokens& theme,const QString& profile,const QString& folder={});
QWidget* actions(QWidget* owner,const Tokens& theme,const QString& profile);
QWidget* timesheet(QWidget* owner,const Tokens& theme,const QString& profile);
QWidget* verifyLedger(QWidget* owner,const Tokens& theme,const QString& temporary);
void indexMeeting(const QString& profile,const QString& folder);
void removeMeetingIndex(const QString& profile,const QString& folder);
}
