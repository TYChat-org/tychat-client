#include "xpr/RpcDispatcher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

#include "plugin-api.h"
#include "xpr/Manifest.h"
#include "xpr/PluginLog.h"
#include "xpr/SecretCrypto.h"
#include "xpr/RpcChannel.h"
#include "xpr/TrustStore.h"

namespace xpr {

namespace {

void appendLog(PluginLog *log, const QString &pluginId, const QString &line, bool isError)
{
    if (log) log->append(pluginId, line, isError);
}

/**
 * 配置/存储 key 合法性：1–128 个 ASCII 字母/数字/._:-。
 * 不允许路径分隔符、空格等，避免 key 被拼进 QSettings 路径或存储对象时产生歧义。
 */
bool isValidKey(const QString &key)
{
    if (key.isEmpty() || key.size() > 128) return false;
    for (const QChar &c : key) {
        const ushort u = c.unicode();
        const bool ok = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9')
                        || u == '.' || u == '_' || u == '-' || u == ':';
        if (!ok) return false;
    }
    return true;
}

const ConfigField *findConfigField(const Manifest &manifest, const QString &key)
{
    for (const ConfigField &f : manifest.configFields) {
        if (f.key == key) return &f;
    }
    return nullptr;
}

} // namespace

RpcDispatcher::RpcDispatcher(QObject *parent)
    : QObject(parent)
{
}

bool RpcDispatcher::checkPermission(const QString &pluginId, const QString &permission,
                                    const Manifest &manifest, const QString &method,
                                    RpcChannel *channel, const QJsonValue &id)
{
    // fail-closed：没有信任存储就一律拒绝，不给"忘了注入 = 全放行"的机会
    if (!m_trust) {
        appendLog(m_log, pluginId,
                  QStringLiteral("[权限] 拒绝 %1：内核未注入信任存储").arg(method), true);
        QJsonObject data;
        data.insert(QStringLiteral("required"), permission);
        channel->sendError(id, errors::kPermissionDenied, QStringLiteral("内核未就绪"), data);
        return false;
    }

    const TrustRecord rec = m_trust->record(pluginId);

    // 1. 必须已信任当前清单（用户确认过，且清单没变）
    if (!rec.trustedFor(manifest.manifestHash)) {
        emit permissionNoted(pluginId, permission);
        emit permissionRecorded(pluginId, method, permission, false);
        appendLog(m_log, pluginId,
                  QStringLiteral("[权限] 拒绝 %1：插件未被信任（清单未确认或已变更）").arg(method),
                  true);
        QJsonObject data;
        data.insert(QStringLiteral("required"), permission);
        channel->sendError(id, errors::kPermissionDenied,
                           QStringLiteral("插件未被信任：请先在插件面板确认该插件的权限"), data);
        return false;
    }

    // 2. 该权限必须被用户授予（清单里写 permission 只是申请，不是授权）
    if (!rec.grants.contains(permission)) {
        emit permissionNoted(pluginId, permission);
        emit permissionRecorded(pluginId, method, permission, false);
        appendLog(m_log, pluginId,
                  QStringLiteral("[权限] 拒绝 %1：未授予 %2").arg(method, permission), true);
        QJsonObject data;
        data.insert(QStringLiteral("required"), permission);
        channel->sendError(id, errors::kPermissionDenied,
                           QStringLiteral("未被授予权限：%1").arg(permission), data);
        return false;
    }

    emit permissionRecorded(pluginId, method, permission, true);
    return true;
}

QString RpcDispatcher::storagePath(const QString &pluginId) const
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(base).absoluteFilePath(QStringLiteral("plugins/%1/storage.json").arg(pluginId));
}

void RpcDispatcher::handle(const QString &pluginId, const QString &method, const QJsonValue &id,
                           const QJsonObject &params, RpcChannel *channel, const Manifest &manifest)
{
    if (!channel) return;

    // ---- HostLog ----
    if (method == QLatin1String(methods::kHostLog)) {
        const QString level = params.value(QStringLiteral("level")).toString();
        const QString message = params.value(QStringLiteral("message")).toString();
        appendLog(m_log, pluginId, QStringLiteral("[%1] %2").arg(level.isEmpty() ? QStringLiteral("info") : level, message),
                  level == QLatin1String("error") || level == QLatin1String("warn"));
        channel->sendResult(id, QJsonObject());
        return;
    }

    // ---- HostNotify ----
    if (method == QLatin1String(methods::kHostNotify)) {
        if (!checkPermission(pluginId, permissions::kNotify, manifest, method, channel, id)) return;
        if (!m_callbacks.notify) {
            channel->sendError(id, errors::kInvalidState, QStringLiteral("宿主未提供通知能力"));
            return;
        }
        const QString title = params.value(QStringLiteral("title")).toString();
        const QString body = params.value(QStringLiteral("body")).toString();
        if (title.isEmpty() && body.isEmpty()) {
            channel->sendError(id, errors::kInvalidParams, QStringLiteral("缺 title/body"));
            return;
        }
        m_callbacks.notify(pluginId, title, body);
        channel->sendResult(id, QJsonObject());
        return;
    }

    // ---- conv.list ----
    if (method == QLatin1String(methods::kConvList)) {
        if (!checkPermission(pluginId, permissions::kChatRead, manifest, method, channel, id)) return;
        QJsonObject result;
        result.insert(QStringLiteral("conversations"),
                      m_callbacks.conversations ? m_callbacks.conversations() : QJsonArray());
        channel->sendResult(id, result);
        return;
    }

    // ---- chat.history ----
    if (method == QLatin1String(methods::kChatHistory)) {
        if (!checkPermission(pluginId, permissions::kChatRead, manifest, method, channel, id)) return;
        const QString conv = params.value(QStringLiteral("conversationId")).toString();
        if (conv.isEmpty()) {
            channel->sendError(id, errors::kInvalidParams, QStringLiteral("缺 conversationId"));
            return;
        }
        int limit = params.value(QStringLiteral("limit")).toInt(50);
        if (limit <= 0) limit = 50;
        if (limit > 200) limit = 200;

        QJsonObject result;
        result.insert(QStringLiteral("messages"),
                      m_callbacks.history ? m_callbacks.history(conv, limit) : QJsonArray());
        channel->sendResult(id, result);
        return;
    }

    // ---- ChatSendAsUser ----
    if (method == QLatin1String(methods::kChatSendAsUser)) {
        if (!checkPermission(pluginId, permissions::kChatSendAsUser, manifest, method, channel, id)) return;

        const QString conv = params.value(QStringLiteral("conversationId")).toString();
        const QString text = params.value(QStringLiteral("text")).toString();
        if (conv.isEmpty() || text.trimmed().isEmpty()) {
            channel->sendError(id, errors::kInvalidParams,
                               QStringLiteral("缺 conversationId 或 text"));
            return;
        }
        if (!m_callbacks.sendMessage) {
            channel->sendError(id, errors::kInvalidState, QStringLiteral("宿主未提供发送能力"));
            return;
        }

        // 可选 card（P2 §4.1）：客户端插件经 ChatSendAsUser 发卡片；强制 card.plugin = 本插件 id（交互路由回自己）
        QJsonObject card;
        const QJsonValue cardVal = params.value(QStringLiteral("card"));
        if (!cardVal.isUndefined() && !cardVal.isNull()) {
            if (!cardVal.isObject()) {
                channel->sendError(id, errors::kInvalidParams, QStringLiteral("card 必须是对象"));
                return;
            }
            card = cardVal.toObject();
            card.insert(QStringLiteral("plugin"), pluginId);
        }

        QString err;
        const QString messageId = m_callbacks.sendMessage(conv, text, pluginId, card, &err);
        if (messageId.isEmpty()) {
            channel->sendError(id, errors::kInvalidState,
                               err.isEmpty() ? QStringLiteral("发送失败") : err);
            return;
        }

        QJsonObject result;
        result.insert(QStringLiteral("id"), messageId);
        result.insert(QStringLiteral("seq"), 0); // ack 后才有真实 seq
        channel->sendResult(id, result);

        appendLog(m_log, pluginId,
                  QStringLiteral("[chat] 代发消息 → %1（via=%2）").arg(conv, pluginId), false);
        return;
    }

    // ---- UiStatusbarSet ----
    if (method == QLatin1String(methods::kUiStatusBarSet)) {
        const QString slot = params.value(QStringLiteral("slot")).toString();
        if (slot != QLatin1String(slotIds::kStatusBarLeft)
            && slot != QLatin1String(slotIds::kStatusBarRight)) {
            channel->sendError(id, errors::kInvalidParams, QStringLiteral("slot 非法"));
            return;
        }
        if (!m_callbacks.setStatusBar) {
            channel->sendError(id, errors::kInvalidState, QStringLiteral("宿主未提供状态栏能力"));
            return;
        }
        m_callbacks.setStatusBar(slot, params.value(QStringLiteral("text")).toString(),
                                 params.value(QStringLiteral("ttlMs")).toInt());
        channel->sendResult(id, QJsonObject());
        return;
    }

    // ---- UiPanelUpdate ----
    if (method == QLatin1String(methods::kUiPanelUpdate)) {
        const QString panelId = params.value(QStringLiteral("panelId")).toString();
        if (panelId.isEmpty()) {
            channel->sendError(id, errors::kInvalidParams, QStringLiteral("缺 panelId"));
            return;
        }
        emit panelUpdated(pluginId, params);
        channel->sendResult(id, QJsonObject());
        return;
    }

    // ---- host.config.get / set ----
    if (method == QLatin1String(methods::kHostConfigGet)) {
        const QString key = params.value(QStringLiteral("key")).toString();
        if (!isValidKey(key)) {
            channel->sendError(id, errors::kInvalidParams,
                               QStringLiteral("key 非法（仅允许 1–128 个字母数字 . _ - :）"));
            return;
        }
        QSettings s;
        const QString path = QStringLiteral("plugins/%1/%2").arg(pluginId, key);
        QVariant value = s.value(path);
        const ConfigField *field = findConfigField(manifest, key);
        if (field && field->secret) {
            // secret 字段：存储值应为 DPAPI 密文（旧版明文值按原样返回，保持兼容）
            QString raw = value.toString();
            if (isProtectedSecret(raw)) {
                QString decErr;
                const QString plain = unprotectSecret(raw, &decErr);
                if (!decErr.isEmpty()) {
                    channel->sendError(id, errors::kInvalidState,
                                       QStringLiteral("无法解密配置项 %1：%2").arg(key, decErr));
                    return;
                }
                value = plain;
            }
        }
        QJsonObject result;
        result.insert(QStringLiteral("value"), QJsonValue::fromVariant(value));
        channel->sendResult(id, result);
        return;
    }

    if (method == QLatin1String(methods::kHostConfigSet)) {
        const QString key = params.value(QStringLiteral("key")).toString();
        if (!isValidKey(key)) {
            channel->sendError(id, errors::kInvalidParams,
                               QStringLiteral("key 非法（仅允许 1–128 个字母数字 . _ - :）"));
            return;
        }
        QSettings s;
        QVariant toStore = params.value(QStringLiteral("value")).toVariant();
        const ConfigField *field = findConfigField(manifest, key);
        if (field && field->secret) {
            const QString plain = params.value(QStringLiteral("value")).toString();
            QString encErr;
            const QString enc = protectSecret(plain, &encErr);
            if (!encErr.isEmpty() || enc.isEmpty()) {
                channel->sendError(id, errors::kInvalidState,
                                   QStringLiteral("无法加密保存配置项 %1：%2").arg(key, encErr));
                return;
            }
            toStore = enc;
        }
        s.setValue(QStringLiteral("plugins/%1/%2").arg(pluginId, key), toStore);
        s.sync(); // 立即落盘：随后的 HostConfigGet / 崩溃重启都能看到最新值
        channel->sendResult(id, QJsonObject());
        return;
    }

    // ---- host.storage.get / set ----
    if (method == QLatin1String(methods::kHostStorageGet)
        || method == QLatin1String(methods::kHostStorageSet)) {
        const bool write = (method == QLatin1String(methods::kHostStorageSet));
        if (!checkPermission(pluginId,
                             write ? permissions::kFsWriteAppData : permissions::kFsReadAppData,
                             manifest, method, channel, id)) {
            return;
        }

        const QString key = params.value(QStringLiteral("key")).toString();
        if (!isValidKey(key)) {
            channel->sendError(id, errors::kInvalidParams,
                               QStringLiteral("key 非法（仅允许 1–128 个字母数字 . _ - :）"));
            return;
        }

        const QString path = storagePath(pluginId);
        QJsonObject store;
        {
            QFile f(path);
            if (f.open(QIODevice::ReadOnly)) {
                const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
                if (doc.isObject()) store = doc.object();
                f.close();
            }
        }

        if (!write) {
            QJsonObject result;
            result.insert(QStringLiteral("value"), store.value(key));
            channel->sendResult(id, result);
            return;
        }

        store.insert(key, params.value(QStringLiteral("value")));
        QDir().mkpath(QFileInfo(path).absolutePath());
        // 原子写：临时文件 + 提交，避免写到一半截断损坏插件存储
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly)) {
            channel->sendError(id, errors::kInvalidState, QStringLiteral("无法写入插件存储"));
            return;
        }
        f.write(QJsonDocument(store).toJson(QJsonDocument::Compact));
        if (!f.commit()) {
            channel->sendError(id, errors::kInvalidState, QStringLiteral("无法写入插件存储"));
            return;
        }
        channel->sendResult(id, QJsonObject());
        return;
    }

    // ---- HostFile*（宿主代理，权限 FileTransfer）----
    if (method == QLatin1String(methods::kHostFileService)) {
        if (!checkPermission(pluginId, permissions::kFileTransfer, manifest, method, channel, id)) {
            return;
        }
        const QJsonObject svc = m_callbacks.fileService ? m_callbacks.fileService() : QJsonObject();
        // 未启用文件服务：返回空对象，插件据此隐藏入口（不报错）
        channel->sendResult(id, svc.value(QStringLiteral("port")).toInt() > 0 ? svc : QJsonObject());
        return;
    }

    if (method == QLatin1String(methods::kHostFilePickOpen)
        || method == QLatin1String(methods::kHostFilePickSave)) {
        if (!checkPermission(pluginId, permissions::kFileTransfer, manifest, method, channel, id)) {
            return;
        }
        if (!m_callbacks.filePick) {
            channel->sendError(id, errors::kInvalidState, QStringLiteral("宿主未提供文件对话框能力"));
            return;
        }
        const bool save = (method == QLatin1String(methods::kHostFilePickSave));
        QJsonObject picked = m_callbacks.filePick(
            save, params.value(QStringLiteral("suggestedName")).toString());
        if (picked.isEmpty()) {
            picked.insert(QStringLiteral("cancelled"), true);
        }
        channel->sendResult(id, picked);
        return;
    }

    if (method == QLatin1String(methods::kHostFileSendAsMessage)) {
        if (!checkPermission(pluginId, permissions::kFileTransfer, manifest, method, channel, id)) {
            return;
        }
        if (!m_callbacks.sendFileMessage) {
            channel->sendError(id, errors::kInvalidState, QStringLiteral("宿主未提供文件消息能力"));
            return;
        }
        const QString conv = params.value(QStringLiteral("conversationId")).toString();
        const QJsonObject file = params.value(QStringLiteral("file")).toObject();
        // 文件元数据白名单投影：只接受协议字段
        QJsonObject meta;
        for (const char *key : { "id", "name", "size", "mime", "sha256" }) {
            const QString k = QString::fromLatin1(key);
            if (file.contains(k)) meta.insert(k, file.value(k));
        }
        if (conv.isEmpty() || meta.value(QStringLiteral("id")).toString().isEmpty()) {
            channel->sendError(id, errors::kInvalidParams,
                               QStringLiteral("缺 conversationId 或 file.id"));
            return;
        }
        QString err;
        const QString msgId = m_callbacks.sendFileMessage(conv, meta, &err);
        if (msgId.isEmpty()) {
            channel->sendError(id, errors::kInvalidState,
                               err.isEmpty() ? QStringLiteral("发送文件消息失败") : err);
            return;
        }
        QJsonObject result;
        result.insert(QStringLiteral("id"), msgId);
        channel->sendResult(id, result);
        return;
    }

    if (method == QLatin1String(methods::kHostFileUpload)
        || method == QLatin1String(methods::kHostFileDownload)) {
        if (!checkPermission(pluginId, permissions::kFileTransfer, manifest, method, channel, id)) {
            return;
        }
        const bool upload = (method == QLatin1String(methods::kHostFileUpload));
        if ((upload && !m_callbacks.fileUpload) || (!upload && !m_callbacks.fileDownload)) {
            channel->sendError(id, errors::kInvalidState,
                               upload ? QStringLiteral("宿主未提供文件上传代理")
                                      : QStringLiteral("宿主未提供文件下载代理"));
            return;
        }
        if (upload) {
            if (params.value(QStringLiteral("path")).toString().isEmpty()) {
                channel->sendError(id, errors::kInvalidParams, QStringLiteral("缺 path"));
                return;
            }
        } else if (params.value(QStringLiteral("fileId")).toString().isEmpty()
                   || params.value(QStringLiteral("savePath")).toString().isEmpty()) {
            channel->sendError(id, errors::kInvalidParams,
                               QStringLiteral("缺 fileId 或 savePath"));
            return;
        }

        // 代理传输是异步的：回调完成后再以原 id 回包
        QPointer<RpcChannel> ch(channel);
        const QJsonValue idCopy = id;
        auto done = [ch, idCopy](const QJsonObject &result) {
            if (!ch) return; // 插件已断开
            if (result.value(QStringLiteral("ok")).toBool()) {
                ch->sendResult(idCopy, result);
            } else {
                ch->sendError(idCopy, errors::kInvalidState,
                              result.value(QStringLiteral("error"))
                                  .toString(QStringLiteral("文件传输失败")));
            }
        };
        if (upload) {
            m_callbacks.fileUpload(pluginId, params.value(QStringLiteral("path")).toString(), done);
        } else {
            m_callbacks.fileDownload(pluginId,
                                     params.value(QStringLiteral("fileId")).toString(),
                                     params.value(QStringLiteral("savePath")).toString(), done);
        }
        return;
    }

    // ---- host.stop ----
    if (method == QLatin1String(methods::kHostStop)) {
        emit stopRequested(pluginId);
        channel->sendResult(id, QJsonObject());
        return;
    }

    // ---- 未知方法 ----
    channel->sendError(id, errors::kMethodNotFound,
                       QStringLiteral("未实现的方法：%1").arg(method));
}

} // namespace xpr
