#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;

namespace tychat {

/**
 * 文件上传/下载客户端。
 *
 * 走 Hub 的 HTTP 文件服务（与聊天 TCP 连接分开）：
 *   POST /api/files            上传
 *   GET  /api/files/<id>       下载
 * 鉴权用 auth.ok 下发的 file_token。
 */
class FileClient : public QObject
{
    Q_OBJECT

public:
    explicit FileClient(QObject *parent = nullptr);

    /** 登录成功后配置 */
    void configure(const QString &host, quint16 port, const QString &token, qint64 maxSize);

    bool isConfigured() const { return !m_token.isEmpty() && m_port != 0; }
    qint64 maxSize() const { return m_maxSize; }
    QString baseUrl() const;

    /** 上传本地文件；进度通过信号回报 */
    void upload(const QString &localPath);

    /** 下载到指定路径 */
    void download(const QString &fileId, const QString &savePath);

    /** 取消当前上传/下载 */
    void abort();

signals:
    void uploadProgress(qint64 sent, qint64 total);
    void uploadFinished(const QJsonObject &meta);   // {id,name,size,sha256,mime}
    void uploadFailed(const QString &error);

    void downloadProgress(qint64 received, qint64 total);
    void downloadFinished(const QString &savePath);
    void downloadFailed(const QString &error);

private:
    QNetworkAccessManager *m_nam = nullptr;
    QNetworkReply *m_uploadReply = nullptr;
    QNetworkReply *m_downloadReply = nullptr;

    QString m_host;
    quint16 m_port = 0;
    QString m_token;
    qint64 m_maxSize = 0;
};

} // namespace tychat
