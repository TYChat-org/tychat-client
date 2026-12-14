#include "xpr/ProcessHost.h"

#include <QDir>
#include <QFileInfo>
#include <QTimer>

#include "plugin-api.h"
#include "xpr/PluginLog.h"
#include "xpr/RpcChannel.h"

namespace xpr {

namespace {

/**
 * 检测路径是否含非 ASCII 字符。
 *
 * 中文路径下部分运行时会拒绝写入（实测 node 在中文目录写 %APPDATA% 会 EPERM），
 * 内核无法替插件解决，但至少要在日志里给个明确线索，而不是让用户对着
 * 「插件没反应」猜半天。
 */
bool hasNonAscii(const QString &text)
{
    for (const QChar &c : text) {
        if (c.unicode() > 0x7F) return true;
    }
    return false;
}

} // namespace

ProcessHost::ProcessHost(const Manifest &manifest, PluginLog *log, QObject *parent)
    : QObject(parent)
    , m_manifest(manifest)
    , m_log(log)
{
}

ProcessHost::~ProcessHost()
{
    if (m_readyTimer) m_readyTimer->stop();
    if (m_proc) {
        m_proc->disconnect(this);
        if (m_proc->state() != QProcess::NotRunning) {
            m_proc->kill();
            m_proc->waitForFinished(2000);
        }
    }
}

bool ProcessHost::isRunning() const
{
    return m_proc && m_proc->state() != QProcess::NotRunning;
}

qint64 ProcessHost::pid() const
{
    return m_proc ? m_proc->processId() : 0;
}

bool ProcessHost::start(QString *error)
{
    if (isRunning()) {
        if (error) *error = QStringLiteral("插件已在运行");
        return false;
    }
    if (!m_manifest.isProcess()) {
        if (error) *error = QStringLiteral("内置插件没有独立进程");
        return false;
    }

    const QString exe = QDir(m_manifest.dir).absoluteFilePath(m_manifest.entry);
    if (!QFileInfo::exists(exe)) {
        if (error) *error = QStringLiteral("找不到可执行文件：%1").arg(exe);
        return false;
    }

    // 上一次的进程对象可能还在（已 finished），先清掉
    if (m_proc) {
        m_proc->disconnect(this);
        m_proc->deleteLater();
        m_proc = nullptr;
    }
    if (m_rpc) {
        m_rpc->cancelAll();
        m_rpc->deleteLater();
        m_rpc = nullptr;
    }

    m_proc = new QProcess(this);
    m_proc->setWorkingDirectory(m_manifest.dir);
    m_proc->setProgram(exe);
    if (!m_manifest.args.isEmpty()) m_proc->setArguments(m_manifest.args);

    const bool rpcMode = (m_manifest.stdio == StdioMode::Rpc);
    m_proc->setProcessChannelMode(rpcMode ? QProcess::SeparateChannels
                                          : QProcess::MergedChannels);

    connect(m_proc, &QProcess::started, this, &ProcessHost::onStarted);
    connect(m_proc, &QProcess::finished, this, &ProcessHost::onFinished);
    connect(m_proc, &QProcess::errorOccurred, this, &ProcessHost::onErrorOccurred);
    connect(m_proc, &QProcess::readyReadStandardOutput, this, &ProcessHost::onStdoutReady);
    if (rpcMode) {
        connect(m_proc, &QProcess::readyReadStandardError, this, &ProcessHost::onStderrReady);
    }

    if (!m_readyTimer) {
        m_readyTimer = new QTimer(this);
        m_readyTimer->setSingleShot(true);
        connect(m_readyTimer, &QTimer::timeout, this, &ProcessHost::onReadyTimeout);
    }

    setState(PluginState::Starting, QStringLiteral("已提交启动请求"));

    if (hasNonAscii(m_manifest.dir)) {
        m_log->append(m_manifest.id,
                      QStringLiteral("[警告] 插件目录含非 ASCII 字符：%1\n"
                                     "        部分运行时（如 node）在该路径下写入会失败，"
                                     "若插件异常请优先排查此项")
                          .arg(QDir::toNativeSeparators(m_manifest.dir)),
                      true);
    }

    m_proc->start();

    if (!m_proc->waitForStarted(3000)) {
        const QString err = m_proc->errorString();
        setState(PluginState::Failed, err);
        m_log->append(m_manifest.id, QStringLiteral("[内核] 启动失败：%1").arg(err), true);
        if (m_proc) {
            m_proc->deleteLater();
            m_proc = nullptr;
        }
        if (error) *error = err;
        return false;
    }

    if (!rpcMode) {
        // 无控制台环境下必须给 EOF，否则交互式插件会永远卡在 getline
        m_proc->closeWriteChannel();
        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] 进程已启动（pid=%1，stdio=inherit，stdin 已关闭）")
                          .arg(m_proc->processId()));
    } else {
        m_rpc = new RpcChannel(this);
        connect(m_rpc, &RpcChannel::sendLine, this, [this](const QByteArray &line) {
            writeLine(line);
        });
        connect(m_rpc, &RpcChannel::notification, this,
                [this](const QString &method, const QJsonObject &params) {
                    if (method == QLatin1String(methods::kPluginHello)) {
                        handleHello(params);
                        return;
                    }
                    emit rpcNotification(method, params);
                });
        connect(m_rpc, &RpcChannel::request, this,
                [this](const QString &method, const QJsonValue &id, const QJsonObject &params) {
                    emit rpcRequest(method, id, params);
                });
        connect(m_rpc, &RpcChannel::nonJsonLine, this, [this](const QString &line) {
            m_log->append(m_manifest.id, line);
        });
        connect(m_rpc, &RpcChannel::protocolError, this, [this](const QString &reason) {
            m_log->append(m_manifest.id, QStringLiteral("[协议] %1").arg(reason), true);
        });
        connect(m_rpc, &RpcChannel::callSucceeded, this,
                [this](int callId, const QJsonValue &result) {
                    emit rpcCallFinished(callId, result, 0, QString());
                });
        connect(m_rpc, &RpcChannel::callFailed, this,
                [this](int callId, int code, const QString &message) {
                    emit rpcCallFinished(callId, QJsonValue(), code, message);
                });

        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] 进程已启动（pid=%1，stdio=rpc，等待握手 %2 ms）")
                          .arg(m_proc->processId())
                          .arg(m_manifest.readyTimeoutMs));
    }

    m_readyTimer->start(m_manifest.readyTimeoutMs);
    return true;
}

void ProcessHost::stop()
{
    if (!isRunning()) {
        setState(PluginState::Stopped, QStringLiteral("未在运行"));
        return;
    }

    // 先给 rpc 插件一个优雅退出的机会
    if (m_rpc && m_state == PluginState::Ready) {
        QJsonObject params;
        params.insert(QStringLiteral("reason"), QStringLiteral("user"));
        writeLine(RpcChannel::encodeNotification(QString::fromLatin1(methods::kHostShutdown), params));
    }

    setState(PluginState::Stopping, QStringLiteral("正在停止"));

    QTimer::singleShot(3000, this, [this] {
        if (isRunning()) m_proc->terminate();
    });
    QTimer::singleShot(5000, this, [this] {
        if (isRunning()) m_proc->kill();
    });
}

void ProcessHost::killNow()
{
    if (isRunning()) {
        m_proc->kill();
        m_proc->waitForFinished(2000);
    }
}

void ProcessHost::onStarted()
{
    // 状态已由 start() 置为 Starting；Rpc 模式下此刻进入 Handshaking
    if (m_manifest.stdio == StdioMode::Rpc) {
        setState(PluginState::Handshaking, QStringLiteral("等待 plugin.hello"));
    }
}

void ProcessHost::onFinished(int exitCode, QProcess::ExitStatus status)
{
    // 区分三种退出：用户主动停止 / 正常结束（exit 0）/ 异常
    const bool wasStopping = (m_state == PluginState::Stopping);
    const bool cleanExit = (status == QProcess::NormalExit && exitCode == 0);

    const QString detail = (status == QProcess::CrashExit)
                               ? QStringLiteral("异常终止（exit=%1）").arg(exitCode)
                               : QStringLiteral("已退出（exit=%1）").arg(exitCode);

    if (m_readyTimer) m_readyTimer->stop();
    if (m_rpc) {
        m_rpc->cancelAll();
        m_rpc->deleteLater();
        m_rpc = nullptr;
    }
    if (m_proc) {
        m_proc->deleteLater();
        m_proc = nullptr;
    }

    m_log->append(m_manifest.id,
                  QStringLiteral("[内核] %1").arg(detail),
                  !cleanExit && !wasStopping);

    if (wasStopping || cleanExit) {
        setState(PluginState::Stopped, detail);
        return;
    }

    setState(PluginState::Crashed, detail);
    scheduleRestart();
}

void ProcessHost::onErrorOccurred(QProcess::ProcessError error)
{
    if (error == QProcess::FailedToStart) {
        const QString msg = m_proc ? m_proc->errorString() : QStringLiteral("启动失败");
        m_log->append(m_manifest.id, QStringLiteral("[内核] %1").arg(msg), true);
        setState(PluginState::Failed, msg);
    }
}

void ProcessHost::onStdoutReady()
{
    if (!m_proc) return;
    const QByteArray data = m_proc->readAllStandardOutput();
    if (m_rpc) {
        m_rpc->feed(data);
    } else {
        pipeToLog(data, false);
    }
}

void ProcessHost::onStderrReady()
{
    if (!m_proc) return;
    pipeToLog(m_proc->readAllStandardError(), true);
}

void ProcessHost::onReadyTimeout()
{
    if (m_manifest.stdio == StdioMode::Rpc) {
        // 声明了 rpc 却一直不握手：进程留着只会占资源，明确熔断
        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] %1 ms 内未收到 plugin.hello，已终止")
                          .arg(m_manifest.readyTimeoutMs), true);
        setState(PluginState::Failed, QStringLiteral("握手超时"));
        killNow();
        return;
    }

    // 不桥接的老插件：进程活着但没有 RPC 通道
    setState(PluginState::Legacy, QStringLiteral("未握手（legacy 插件，无 RPC 通道）"));
}

void ProcessHost::handleHello(const QJsonObject &params)
{
    if (m_readyTimer) m_readyTimer->stop();
    setState(PluginState::Ready, QStringLiteral("握手成功"));
    emit handshaked(params);
}

void ProcessHost::scheduleRestart()
{
    if (m_manifest.restartMaxAttempts <= 0) {
        return;
    }

    const QDateTime now = QDateTime::currentDateTime();
    if (!m_restartWindowStart.isValid()
        || m_restartWindowStart.msecsTo(now) > m_manifest.restartWindowMs) {
        m_restartWindowStart = now;
        m_restartCount = 0;
    }

    if (m_restartCount >= m_manifest.restartMaxAttempts) {
        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] 窗口期内已连续崩溃 %1 次，熔断，不再自动重启")
                          .arg(m_restartCount), true);
        setState(PluginState::Failed, QStringLiteral("连续崩溃，已熔断"));
        return;
    }

    const int attempt = ++m_restartCount;
    const int delay = 1000 * attempt; // 1s → 2s → 3s
    m_log->append(m_manifest.id,
                  QStringLiteral("[内核] %1 ms 后自动重启（第 %2/%3 次）")
                      .arg(delay).arg(attempt).arg(m_manifest.restartMaxAttempts));

    QTimer::singleShot(delay, this, [this] {
        if (m_state != PluginState::Crashed) return; // 期间已被用户手动处理
        QString err;
        if (!start(&err)) {
            m_log->append(m_manifest.id, QStringLiteral("[内核] 重启失败：%1").arg(err), true);
        }
    });
}

void ProcessHost::writeLine(const QByteArray &line)
{
    if (!m_proc || m_proc->state() != QProcess::Running) return;
    m_proc->write(line);
    m_proc->write("\n");
}

void ProcessHost::pipeToLog(const QByteArray &raw, bool isError)
{
    QString text = QString::fromUtf8(raw);
    if (text.isEmpty()) return;

    const QStringList parts = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        QString line = part;
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        if (line.trimmed().isEmpty()) continue;
        m_log->append(m_manifest.id, line, isError);
    }
}

void ProcessHost::setState(PluginState state, const QString &detail)
{
    if (m_state == state && detail.isEmpty()) return;
    m_state = state;
    emit stateChanged(state, detail);
}

} // namespace xpr
