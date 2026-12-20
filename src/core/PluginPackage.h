#pragma once

#include <QByteArray>
#include <QString>

#include <functional>

namespace tychat {

/** .xprplugin 头部（384 字节）的解析结果 */
struct PluginPackageHeader
{
    quint32 formatVersion = 0;
    quint32 flags = 0;
    quint32 archiveSize = 0;
    quint64 payloadSize = 0;
    QByteArray payloadSha256;   // 32 字节原始（压缩后 payload 的 SHA-256）
    QString pluginId;
    QString pluginName;
    QString pluginVersion;
    QByteArray manifestSha256;  // 32 字节原始（plugin.json 原始字节的 SHA-256）
    quint32 fileCount = 0;
    quint32 headerCrc32 = 0;

    // reserved 区（272..383）的可选发布者签名（XSIG / Ed25519，见 protocol docs §1.1）
    bool signaturePresent = false;   // reserved 区带 XSIG 魔数
    bool signatureValid = false;     // 带签名且验签通过
    QString publisherKeyId;          // SHA-256(公钥) 前 16 hex（小写）
    QString publisherPublicKeyHex;   // 32 字节公钥 hex（小写）
    QString signatureError;          // signaturePresent && !signatureValid 时的原因
};

/**
 * .xprplugin 单文件插件包（格式见 docs/xprplugin-format.md）。
 *
 * 只负责读取、校验、安装到 ExPlugin/<id>/；打包由 sdk/node/xprpack.cjs 完成。
 * 所有校验通过前不写正式目录：先解到 staging，再整体改名。
 */
class PluginPackage
{
public:
    /** 只读头部并校验 magic / 版本 / 头部 CRC / 范围（不解压）。 */
    static bool readHeader(const QString &path, PluginPackageHeader *out, QString *error);

    /**
     * 完整校验并安装到 <pluginBaseDir>/<id>。
     *
     * 只接受客户端插件包（flags bit0=0）；服务端包由安装管理器处理。
     * 覆盖已有插件时先备份旧目录到 <pluginBaseDir>/.backups/<id>-<时间戳>（保留），
     * 再替换；替换失败回滚旧目录。备份前调用 stopRunning 让宿主停止运行中的插件。
     *
     * @param overwrite 目标已存在时是否覆盖
     * @param installedId 成功时写入安装的插件 id
     * @param stopRunning 覆盖前回调：返回 false（可写 error）则中止，旧目录不动；
     *        未提供时由调用方保证没有运行中的同 id 插件
     */
    static bool install(const QString &packagePath, const QString &pluginBaseDir,
                        bool overwrite, QString *installedId, QString *error,
                        const std::function<bool(const QString &id, QString *error)> &stopRunning = {});

    /** 相对路径安全校验（与打包器同一套规则）。 */
    static bool isSafeRelativePath(const QString &path);

private:
    PluginPackage() = delete;
};

} // namespace tychat
