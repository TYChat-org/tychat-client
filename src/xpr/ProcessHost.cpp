#include "xpr/ProcessHost.h"

#include <QDir>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QTimer>

#include "plugin-api.h"
#include "xpr/PluginLog.h"
#include "xpr/RpcChannel.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <tlhelp32.h>
#endif

namespace xpr {

namespace {

/** 单条到插件的写入最多允许积压这么多（QProcess 写缓冲无上限会吃内存） */
constexpr qint64 kMaxPendingWriteBytes = 1024 * 1024;

#ifdef Q_OS_WIN
/** 插件进程资源上限（Windows Job Object） */
constexpr qint64 kPluginProcessMemoryLimit = 1024ll * 1024 * 1024; // 1 GiB / 进程
constexpr qint64 kPluginJobMemoryLimit = 2048ll * 1024 * 1024;     // 2 GiB / 作业（含子进程）
constexpr DWORD kPluginActiveProcessLimit = 16;

/**
 * 创建 Job Object：关闭句柄即杀掉作业内全部进程（插件崩溃/主程序退出不留孤儿），
 * 同时限制单进程/整作业内存与子进程数。
 */
HANDLE createPluginJob()
{
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) return nullptr;

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
                                            | JOB_OBJECT_LIMIT_PROCESS_MEMORY
                                            | JOB_OBJECT_LIMIT_JOB_MEMORY
                                            | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    info.BasicLimitInformation.ActiveProcessLimit = kPluginActiveProcessLimit;
    info.ProcessMemoryLimit = static_cast<SIZE_T>(kPluginProcessMemoryLimit);
    info.JobMemoryLimit = static_cast<SIZE_T>(kPluginJobMemoryLimit);

    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
        CloseHandle(job);
        return nullptr;
    }
    return job;
}

/** 恢复以 CREATE_SUSPENDED 启动的进程的全部线程；找不到线程时返回 false */
bool resumeProcessThreads(DWORD pid)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;

    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    bool resumed = false;
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != pid) continue;
            HANDLE th = OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
            if (!th) continue;
            if (ResumeThread(th) != static_cast<DWORD>(-1)) resumed = true;
            CloseHandle(th);
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    return resumed;
}
#endif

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
    releaseJob();
}

bool ProcessHost::isRunning() const
{
    return m_proc && m_proc->state() != QProcess::NotRunning;
}

qint64 ProcessHost::pid() const
{
    return m_proc ? m_proc->processId() : 0;
}

QJsonObject ProcessHost::resourceUsage() const
{
    QJsonObject o;
    const qint64 p = pid();
    if (p > 0) o.insert(QStringLiteral("pid"), double(p));
#ifdef Q_OS_WIN
    if (m_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
        ZeroMemory(&info, sizeof(info));
        DWORD ret = 0;
        if (QueryInformationJobObject(reinterpret_cast<HANDLE>(m_job), JobObjectExtendedLimitInformation,
                                      &info, sizeof(info), &ret)) {
            o.insert(QStringLiteral("peakJobMemoryBytes"), double(info.PeakJobMemoryUsed));
            o.insert(QStringLiteral("peakProcessMemoryBytes"), double(info.PeakProcessMemoryUsed));
        }
    }
#endif
    return o;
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

    m_userStopRequested = false;

    m_proc = new QProcess(this);
    m_proc->setWorkingDirectory(m_manifest.dir);
    m_proc->setProgram(exe);
    if (!m_manifest.args.isEmpty()) m_proc->setArguments(m_manifest.args);

    const bool rpcMode = (m_manifest.stdio == StdioMode::Rpc);
    m_proc->setProcessChannelMode(rpcMode ? QProcess::SeparateChannels
                                          : QProcess::MergedChannels);

    if (rpcMode) {
        // 注入标识：插件可据此切到无控制台的 RPC 模式（如 TYChat-backend）
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("XPR_STDIO"), QStringLiteral("rpc"));
        env.insert(QStringLiteral("XPR_PLUGIN_ID"), m_manifest.id);
        env.insert(QStringLiteral("XPR_PLUGIN_DIR"), m_manifest.dir);
        m_proc->setProcessEnvironment(env);
    }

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

#ifdef Q_OS_WIN
    // 以挂起方式启动：先绑定 Job Object 再恢复线程，关闭「已启动但未进 Job」的逃逸窗口
    m_proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_SUSPENDED;
    });
#endif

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
        if (m_readyTimer) m_readyTimer->stop();
        setState(PluginState::Failed, err);
        m_log->append(m_manifest.id, QStringLiteral("[内核] 启动失败：%1").arg(err), true);
        if (m_proc) {
            m_proc->deleteLater();
            m_proc = nullptr;
        }
        if (error) *error = err;
        return false;
    }

#ifdef Q_OS_WIN
    // 资源边界：对挂起中的插件进程绑定 Job Object；绑定/恢复失败则拒绝运行（fail-closed）
    if (!attachJob()) {
        const QString err = QStringLiteral("无法绑定资源边界（Job Object），已拒绝启动");
        if (m_readyTimer) m_readyTimer->stop();
        setState(PluginState::Failed, err);
        m_log->append(m_manifest.id, QStringLiteral("[内核] %1").arg(err), true);
        killProcessOnly();
        if (error) *error = err;
        return false;
    }
    if (!resumeProcessThreads(static_cast<DWORD>(m_proc->processId()))) {
        const QString err = QStringLiteral("无法恢复挂起的插件进程线程，已拒绝启动");
        if (m_readyTimer) m_readyTimer->stop();
        setState(PluginState::Failed, err);
        m_log->append(m_manifest.id, QStringLiteral("[内核] %1").arg(err), true);
        killProcessOnly();
        if (error) *error = err;
        return false;
    }
#endif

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
                    if (method == QLatin1String(methods::kPluginHello)) {
                        // 文档与示例的握手是带 id 的请求：同样接受并回 result，
                        // 不能让它落到 RpcDispatcher 里报「未知方法」
                        if (handleHello(params) && m_rpc) {
                            m_rpc->sendResult(id, QJsonObject{ { QStringLiteral("ok"), true } });
                        }
                        return;
                    }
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

    // 记录「用户请求停止」：之后的 onFinished 一律走 Stopped、绝不自动重启
    m_userStopRequested = true;

    // 握手未完成就点停止：必须停掉握手超时定时器，否则它会把状态从
    // Stopping 覆写成 Failed/Legacy，让 onFinished 误判为崩溃并自动重启
    if (m_readyTimer) m_readyTimer->stop();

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
    m_userStopRequested = true;
    killProcessOnly();
}

void ProcessHost::killProcessOnly()
{
    if (m_readyTimer) m_readyTimer->stop();
    if (isRunning()) {
        m_proc->kill();
        m_proc->waitForFinished(300);
    }
    releaseJob();
}

void ProcessHost::terminateUnresponsive()
{
    if (!isRunning()) return;
    m_log->append(m_manifest.id,
                  QStringLiteral("[内核] HostPing 连续无响应，判定失联，终止进程并重启"),
                  true);
    m_userStopRequested = false;
    setState(PluginState::Crashed, QStringLiteral("失联（HostPing 无响应）"));
    killProcessOnly();
}

bool ProcessHost::attachJob()
{
#ifdef Q_OS_WIN
    releaseJob();
    if (!m_proc) return false;
    const qint64 pid = m_proc->processId();
    if (pid <= 0) return false;

    HANDLE job = createPluginJob();
    if (!job) {
        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] Job Object 创建失败（拒绝启动）"), true);
        return false;
    }

    HANDLE proc = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE,
                              static_cast<DWORD>(pid));
    if (!proc) {
        CloseHandle(job);
        m_log->append(m_manifest.id, QStringLiteral("[内核] 无法打开插件进程句柄（拒绝启动）"),
                      true);
        return false;
    }

    const BOOL ok = AssignProcessToJobObject(job, proc);
    CloseHandle(proc);
    if (!ok) {
        const DWORD err = GetLastError();
        CloseHandle(job);
        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] 无法加入 Job Object（可能受沙箱/嵌套作业限制，拒绝启动）：%1")
                          .arg(err),
                      true);
        return false;
    }
    m_job = job;
    return true;
#else
    // 非 Windows 平台暂无等价资源边界
    return true;
#endif
}

void ProcessHost::releaseJob()
{
#ifdef Q_OS_WIN
    if (m_job) {
        CloseHandle(static_cast<HANDLE>(m_job));
        m_job = nullptr;
    }
#endif
}

void ProcessHost::onStarted()
{
    // 状态已由 start() 置为 Starting；Rpc 模式下此刻进入 Handshaking
    if (m_manifest.stdio == StdioMode::Rpc) {
        setState(PluginState::Handshaking, QStringLiteral("等待 PluginHello"));
    }
}

void ProcessHost::onFinished(int exitCode, QProcess::ExitStatus status)
{
    // 退出语义只看两件事：用户是否请求停止、是否已进入终态（Failed/Crashed）
    const bool wasUserStop = m_userStopRequested;
    const bool wasStopping = (m_state == PluginState::Stopping);
    const bool wasFailed = (m_state == PluginState::Failed);
    const bool wasCrashed = (m_state == PluginState::Crashed);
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
    releaseJob();
    if (m_proc) {
        m_proc->deleteLater();
        m_proc = nullptr;
    }

    m_log->append(m_manifest.id,
                  QStringLiteral("[内核] %1").arg(detail),
                  !cleanExit && !wasUserStop && !wasStopping && !wasFailed);

    if (wasUserStop || wasStopping) {
        setState(PluginState::Stopped, detail);
        return;
    }
    if (wasFailed) {
        // 终态失败（如握手超时、写入积压）：保持 Failed，不自动重启
        return;
    }
    if (wasCrashed) {
        // 失联路径已标 Crashed：直接走重启/熔断
        scheduleRestart();
        return;
    }
    if (cleanExit) {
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
        if (m_readyTimer) m_readyTimer->stop();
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
    // 只对「正在启动/握手」的进程生效；Stopping/终态一律不动
    if (m_state != PluginState::Starting && m_state != PluginState::Handshaking) return;

    if (m_manifest.stdio == StdioMode::Rpc) {
        // 声明了 rpc 却一直不握手：进程留着只会占资源，标终态失败并终止
        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] %1 ms 内未收到 PluginHello，已终止")
                          .arg(m_manifest.readyTimeoutMs), true);
        setState(PluginState::Failed, QStringLiteral("握手超时"));
        // 用 killProcessOnly（不是 killNow）：终态 Failed 由 onFinished 保持、不重启
        killProcessOnly();
        return;
    }

    // 不桥接的老插件：进程活着但没有 RPC 通道
    setState(PluginState::Legacy, QStringLiteral("未握手（legacy 插件，无 RPC 通道）"));
}

bool ProcessHost::handleHello(const QJsonObject &params)
{
    // 只接受一次握手：仅 Starting/Handshaking 状态下有效，重复 hello 一律忽略
    if (m_state != PluginState::Starting && m_state != PluginState::Handshaking) {
        m_log->append(m_manifest.id, QStringLiteral("[内核] 重复的 PluginHello，已忽略"));
        return false;
    }

    const QJsonValue verVal = params.value(QStringLiteral("apiVersion"));
    const int ver = verVal.isDouble() ? verVal.toInt() : (verVal.isUndefined() ? kApiVersion : -1);
    if (ver != kApiVersion) {
        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] 握手被拒绝：apiVersion=%1（内核要求 %2）")
                          .arg(verVal.toVariant().toString())
                          .arg(kApiVersion),
                      true);
        if (m_readyTimer) m_readyTimer->stop();
        setState(PluginState::Failed, QStringLiteral("握手被拒绝：apiVersion 不兼容"));
        killProcessOnly();
        return false;
    }

    const QString pluginId = params.value(QStringLiteral("pluginId")).toString();
    if (!pluginId.isEmpty() && pluginId != m_manifest.id) {
        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] 握手被拒绝：插件回报的 pluginId「%1」与清单不符")
                          .arg(pluginId),
                      true);
        if (m_readyTimer) m_readyTimer->stop();
        setState(PluginState::Failed, QStringLiteral("握手被拒绝：pluginId 不匹配"));
        killProcessOnly();
        return false;
    }

    if (m_readyTimer) m_readyTimer->stop();
    setState(PluginState::Ready, QStringLiteral("握手成功"));
    emit handshaked(params);
    return true;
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

    // 挂死的插件不读 stdio：写入积压超过上限说明它已失联，标终态失败并终止
    if (m_proc->bytesToWrite() > kMaxPendingWriteBytes) {
        m_log->append(m_manifest.id,
                      QStringLiteral("[内核] 写入积压超过 %1 字节，插件无响应，终止进程")
                          .arg(kMaxPendingWriteBytes),
                      true);
        setState(PluginState::Failed, QStringLiteral("写入积压（插件无响应）"));
        killProcessOnly();
        return;
    }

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
