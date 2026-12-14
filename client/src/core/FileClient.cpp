#include "core/FileClient.h"

#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <memory>

namespace tychat {

FileClient::FileClient(QObject *parent)
    : QObject(parent)
{
    m_nam = new QNetworkAccessManager(this);
}

void FileClient::configure(const QString &host, quint16 port, const QString &token, qint64 maxSize)
{
    m_host = host;
    m_port = port;
    m_token = token;
    m_maxSize = maxSize;
}

QString FileClient::baseUrl() const
{
    return QStringLiteral("http://%1:%2").arg(m_host).arg(m_port);
}

void FileClient::abort()
{
    if (m_uploadReply) {
        m_uploadReply->abort();
        m_uploadReply->deleteLater();
        m_uploadReply = nullptr;
    }
    if (m_downloadReply) {
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }
}

// ---------------------------------------------------------------------------
// 上传
// ---------------------------------------------------------------------------

void FileClient::upload(const QString &localPath)
{
    if (!isConfigured()) {
        emit uploadFailed(QStringLiteral("文件服务未就绪（服务端未启用或尚未登录）"));
        return;
    }

    QFileInfo fi(localPath);
    if (!fi.exists() || !fi.isFile()) {
        emit uploadFailed(QStringLiteral("文件不存在：%1").arg(localPath));
        return;
    }

    if (m_maxSize > 0 && fi.size() > m_maxSize) {
        emit uploadFailed(QStringLiteral("文件超过服务端上限（%1 MB）").arg(m_maxSize / 1024 / 1024));
        return;
    }

    if (m_uploadReply) {
        m_uploadReply->abort();
        m_uploadReply->deleteLater();
        m_uploadReply = nullptr;
    }

    QFile *file = new QFile(localPath);
    if (!file->open(QIODevice::ReadOnly)) {
        emit uploadFailed(QStringLiteral("无法读取文件：%1").arg(localPath));
        delete file;
        return;
    }

    QNetworkRequest req(QUrl(baseUrl() + QStringLiteral("/api/files")));
    req.setRawHeader("Authorization", QByteArray("Bearer ") + m_token.toUtf8());
    req.setRawHeader("X-TyChat-Filename", QUrl::toPercentEncoding(fi.fileName()));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArray("application/octet-stream"));
    req.setHeader(QNetworkRequest::ContentLengthHeader, fi.size());

    QNetworkReply *reply = m_nam->post(req, file);
    file->setParent(reply); // 随 reply 一起释放

    m_uploadReply = reply;

    connect(reply, &QNetworkReply::uploadProgress, this, [this](qint64 sent, qint64 total) {
        emit uploadProgress(sent, total);
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (m_uploadReply == reply) m_uploadReply = nullptr;

        if (reply->error() != QNetworkReply::NoError) {
            const QByteArray body = reply->readAll();
            QString msg = reply->errorString();
            if (!body.isEmpty()) {
                const QJsonDocument doc = QJsonDocument::fromJson(body);
                if (doc.isObject()) {
                    const QString e = doc.object().value(QStringLiteral("error")).toString();
                    if (!e.isEmpty()) msg = e;
                }
            }
            emit uploadFailed(msg);
            return;
        }

        const QByteArray body = reply->readAll();
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (!doc.isObject()) {
            emit uploadFailed(QStringLiteral("服务端返回格式异常"));
            return;
        }
        emit uploadFinished(doc.object());
    });
}

// ---------------------------------------------------------------------------
// 下载
// ---------------------------------------------------------------------------

void FileClient::download(const QString &fileId, const QString &savePath)
{
    if (!isConfigured()) {
        emit downloadFailed(QStringLiteral("文件服务未就绪"));
        return;
    }
    if (fileId.isEmpty() || savePath.isEmpty()) {
        emit downloadFailed(QStringLiteral("参数无效"));
        return;
    }

    if (m_downloadReply) {
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }

    // 下载到 .part，完成后改名：中断时残片保留，下次请求从断点续传
    const QString partPath = savePath + QStringLiteral(".part");

    qint64 offset = 0;
    {
        const QFileInfo fi(partPath);
        if (fi.exists() && fi.isFile()) offset = fi.size();
    }

    QNetworkRequest req(QUrl(baseUrl() + QStringLiteral("/api/files/") + fileId));
    req.setRawHeader("Authorization", QByteArray("Bearer ") + m_token.toUtf8());
    if (offset > 0) {
        req.setRawHeader("Range", QByteArray("bytes=") + QByteArray::number(offset) + "-");
    }

    // 响应状态要到 metaDataChanged 才知道，文件打开方式因此必须延后决定
    struct DownloadState
    {
        QFile *file = nullptr;
        bool opened = false;
        int status = 0;
        qint64 offset = 0;
    };
    auto state = std::make_shared<DownloadState>();
    state->offset = offset;

    QNetworkReply *reply = m_nam->get(req);
    m_downloadReply = reply;

    auto ensureOpen = [state, reply, partPath]() {
        if (state->opened) return;

        state->status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (state->status == 416) return; // 由 finished 处理

        QIODevice::OpenMode mode = QIODevice::WriteOnly;
        if (state->status == 206) {
            mode |= QIODevice::Append; // 续传：接着写
        } else {
            state->offset = 0;         // 200：服务端不支持 Range，从头来
            mode |= QIODevice::Truncate;
        }

        state->file = new QFile(partPath);
        state->opened = state->file->open(mode);
    };

    connect(reply, &QNetworkReply::metaDataChanged, this, ensureOpen);

    connect(reply, &QNetworkReply::readyRead, this, [reply, state, ensureOpen]() {
        ensureOpen();
        if (state->file && state->opened) state->file->write(reply->readAll());
    });

    connect(reply, &QNetworkReply::downloadProgress, this, [this, state](qint64 rec, qint64 total) {
        emit downloadProgress(state->offset + rec, state->offset + total);
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply, state, savePath, partPath]() {
        reply->deleteLater();
        if (m_downloadReply == reply) m_downloadReply = nullptr;

        if (state->file) {
            state->file->write(reply->readAll());
            state->file->close();
            delete state->file;
            state->file = nullptr;
        }

        if (reply->error() != QNetworkReply::NoError) {
            // 416：本地残片比文件还大（文件被换过），清掉残片让用户重下
            if (state->status == 416) {
                QFile::remove(partPath);
                emit downloadFailed(QStringLiteral("文件已变化，本地残片已清理，请重新下载"));
                return;
            }
            // 其余错误保留 .part，下次自动续传
            emit downloadFailed(reply->errorString());
            return;
        }

        if (!state->opened) {
            emit downloadFailed(QStringLiteral("无法写入：%1").arg(savePath));
            return;
        }

        QFile::remove(savePath);
        if (!QFile::rename(partPath, savePath)) {
            emit downloadFailed(QStringLiteral("无法保存到：%1").arg(savePath));
            return;
        }
        emit downloadFinished(savePath);
    });
}

} // namespace tychat
