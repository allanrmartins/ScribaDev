#pragma once

#include <QtCore/QCryptographicHash>
#include <QtCore/QString>

namespace scriba::pure::detail {
// Check the repository's full precision GGML turbo artifact, before publishing
// the QSaveFile. Models explicitly supplied by users are not rewritten.
class ModelIntegrity {
    QCryptographicHash sha256{QCryptographicHash::Sha256};
    const bool pinned;
public:
    explicit ModelIntegrity(const QString& model) : pinned(model=="large-v3-turbo") {}
    void append(const QByteArray& chunk) {
        if (pinned) sha256.addData(chunk);
    }
    bool valid() const {
        return !pinned || sha256.result().toHex()=="1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69";
    }
};
}
