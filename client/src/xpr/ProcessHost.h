#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>

#include "xpr/Manifest.h"
#include "xpr/PluginState.h"

class QTimer;

namespace xpr {

class PluginLog;
class RpcChannel;

/**
 * 一个插件进程的宿主。
 *
 * 职责：启动、捕获输出、状态机、优雅停止、崩溃重启与熔断。
 * 不做业务判断——它不知道「会话」「消息」，只知道进程与通道。
 *
 * stdio 策略（M0.5 起所有插件都由内核托管）：
 *   - Inherit（默认）：stdout/stderr 合并捕获进日志；启动后立即关闭 stdin。
 *     这不是为了限制插件，而是因为在无控制台的 GUI 里，交互式插件
 *     （如逐个问答收集配置的 Hub 启动器）读 stdin 会永远阻塞，必须给 EOF。
 *   - Rpc：stdout 作为 NDJSON 通道，stderr 进日志；必须 5 s 内发 plugin.hello。
 */
class ProcessHost : public QObject
{
    Q_OBJECT

public:
    ProcessHost(const Manifest &manifest, PluginLog *log, QObject *parent = nullptr);
    ~ProcessHost() override;

    const Manifest &manifest() const { return m_manifest; }
    PluginState state() const { return m_state; }
    bool isRunning() const;
    qint64 pid() const;

    /** 启动进程；返回 true 只表示「启动成功」，不代表已 Ready */
    bool start(QString *error = nullptr);

    /** 优雅停止：host.shutdown → 3 s terminate → 再 2 s kill */
    void stop();

    /** 立即杀死（析构与熔断时用） */
    void killNow();

    RpcChannel *channel() const { return m_rpc; }

signals:
    void stateChanged(xpr::PluginState state, const QString &detail);

    /** 收到 plugin.hello 且完成握手 */
    void handshaked(const QJsonObject &hello);

    /** Rpc 模式下插件发来的通知 / 请求，由 Kernel 分发 */
    void rpcNotification(const QString &method, const QJsonObject &params);
    void rpcRequest(const QString &method, const QJsonValue &id, const QJsonObject &params);

    /** 内核发起的请求有了结果（code == 0 表示成功） */
    void rpcCallFinished(int callId, const QJsonValue &result, int code, const QString &message);

private slots:
    void onStarted();
    void onFinished(int exitCode, QProcess::ExitStatus status);
    void onErrorOccurred(QProcess::ProcessError error);
    void onStdoutReady();
    void onStderrReady();
    void onReadyTimeout();

private:
    void setState(PluginState state, const QString &detail = QString());
    void handleHello(const QJsonObject &params);
    void scheduleRestart();
    void writeLine(const QByteArray &line);
    void pipeToLog(const QByteArray &raw, bool isError);

    Manifest m_manifest;
    PluginLog *m_log = nullptr;
    QProcess *m_proc = nullptr;
    RpcChannel *m_rpc = nullptr;
    QTimer *m_readyTimer = nullptr;

    PluginState m_state = PluginState::Armed;
    int m_restartCount = 0;
    QDateTime m_restartWindowStart;
};

} // namespace xpr
