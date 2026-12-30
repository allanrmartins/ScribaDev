#pragma once
#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QThread>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QSslSocket>
#include <algorithm>
#include <string>
#include <stdexcept>

namespace scriba::http {
inline std::string payload(const std::string& model, const std::string& system,
                           const std::string& user) {
    QJsonArray messages{
        QJsonObject{{"role","system"},{"content",QString::fromStdString(system)}},
        QJsonObject{{"role","user"},{"content",QString::fromStdString(user)}}};
    QJsonObject body{{"model",QString::fromStdString(model)},{"messages",messages},{"stream",false}};
    return QJsonDocument(body).toJson(QJsonDocument::Compact).toStdString();
}
inline std::string answer(const std::string& bytes, bool openai) {
    auto root=QJsonDocument::fromJson(QByteArray::fromStdString(bytes)).object();
    if (root.isEmpty()) return {};
    if (openai) root=root.value("choices").toArray().at(0).toObject();
    auto value=root.value("message").toObject().value("content");
    if (!value.isString()) throw std::invalid_argument("resposta inesperada");
    return value.toString().trimmed().toStdString();
}
struct Response {
    int status = 0;
    std::string body, error;
    bool handled = false;
};
// Use only on a Qt worker. Never spin a nested event loop on the GUI thread.
// Once dispatched, the request is never repeated by the compatibility transport.
inline Response post(const std::string& url, const std::string& data,
                     const std::string& token, int timeout_ms) {
    auto app=QCoreApplication::instance();
    if (!app || app->thread()==QThread::currentThread() || QCoreApplication::closingDown()) return {};
    QUrl endpoint(QString::fromStdString(url));
    if (endpoint.scheme()=="https" && !QSslSocket::supportsSsl()) return {};
    if (!endpoint.isValid() || (endpoint.scheme()!="http" && endpoint.scheme()!="https"))
        throw std::invalid_argument("URL inválida");
    if (token.find_first_of("\r\n")!=std::string::npos)
        throw std::invalid_argument("cabeçalho inválido");
    QNetworkAccessManager manager;
    QNetworkRequest request(endpoint);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setTransferTimeout(std::max(1, timeout_ms));
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    if (!token.empty()) request.setRawHeader("Authorization","Bearer "+QByteArray::fromStdString(token));
    QEventLoop loop;
    auto reply=manager.post(request,QByteArray::fromStdString(data));
    QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);
    if (!reply->isFinished()) loop.exec();
    Response result;
    result.handled=true;
    result.status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.body=reply->readAll().toStdString();
    if (reply->error()!=QNetworkReply::NoError)
        result.error=reply->errorString().toStdString();
    return result;
}
}
