#include "ui/MainWindow.h"

#include <QDateTime>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDesktopServices>
#include <QTextCursor>
#include <QDir>
#include <QMenuBar>
#include <QTabWidget>
#include <QTextBrowser>
#include <QUrl>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonObject>
#include <QJsonValue>
#include <QKeyEvent>
#include <QLabel>
#include <QListView>
#include <QListWidget>
#include <QMap>
#include <QAction>
#include <QMenu>
#include <QStandardPaths>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include "core/Protocol.h"
#include "core/SessionStore.h"
#include "ui/ConversationDelegate.h"
#include "ui/LoginDialog.h"
#include "ui/MessageBubbleDelegate.h"
#include "core/PluginManager.h"
#include "ui/MessageModel.h"
#include "ui/PluginManagerPanel.h"
#include "ui/PluginTrust.h"
#include "ui/Theme.h"
#include "ui/KvPanelWidget.h"
#include "ui/PanelRendererRegistry.h"
#include "xpr/HostCallbacks.h"
#include <QDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QComboBox>
#include <QCheckBox>
#include <QPointer>
#include <QAbstractItemView>

namespace tychat {

namespace {

/** 程序图标：圆角蓝底 + 白色对话气泡，纯代码绘制，不依赖外部资源 */
QIcon makeAppIcon(int size = 64)
{
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);

    const qreal s = size / 64.0;

    p.setBrush(QColor(0x1a, 0x56, 0xdb));
    p.drawRoundedRect(QRectF(2 * s, 2 * s, 60 * s, 60 * s), 14 * s, 14 * s);

    p.setBrush(Qt::white);
    p.drawRoundedRect(QRectF(14 * s, 17 * s, 36 * s, 24 * s), 8 * s, 8 * s);
    p.drawEllipse(QRectF(18 * s, 34 * s, 11 * s, 11 * s));
    p.end();

    return QIcon(pm);
}

/** 在线状态圆点 */
QIcon makeDot(bool online)
{
    const ThemeColors &c = Theme::instance().colors();

    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(online ? c.online : c.offline);
    p.drawEllipse(2, 2, 8, 8);
    p.end();

    return QIcon(pm);
}

/** 视口宽度变化时重新计算气泡高度 */
class BubbleListView : public QListView
{
public:
    explicit BubbleListView(QWidget *parent = nullptr)
        : QListView(parent)
    {
        setResizeMode(QListView::Adjust);
        setUniformItemSizes(false);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setSelectionMode(QAbstractItemView::NoSelection);
        setFocusPolicy(Qt::NoFocus);
        setSpacing(0);
        setContentsMargins(0, 0, 0, 0);
        setFrameShape(QFrame::NoFrame);
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QListView::resizeEvent(event);
        scheduleDelayedItemsLayout();
    }
};

/** 插件运行状态的中文标签 */
QString pluginStateLabel(xpr::PluginState state)
{
    switch (state) {
    case xpr::PluginState::Discovered: return QStringLiteral("已发现");
    case xpr::PluginState::Validated: return QStringLiteral("已校验");
    case xpr::PluginState::Disabled: return QStringLiteral("已禁用");
    case xpr::PluginState::Armed: return QStringLiteral("待启动");
    case xpr::PluginState::Starting: return QStringLiteral("启动中");
    case xpr::PluginState::Handshaking: return QStringLiteral("握手中");
    case xpr::PluginState::Ready: return QStringLiteral("运行中");
    case xpr::PluginState::Legacy: return QStringLiteral("运行中（无通道）");
    case xpr::PluginState::NeedsRestart: return QStringLiteral("待重启");
    case xpr::PluginState::Stopping: return QStringLiteral("停止中");
    case xpr::PluginState::Stopped: return QStringLiteral("已停止");
    case xpr::PluginState::Crashed: return QStringLiteral("已崩溃");
    case xpr::PluginState::Failed: return QStringLiteral("启动失败");
    case xpr::PluginState::Removed: return QStringLiteral("已移除");
    case xpr::PluginState::Rejected: return QStringLiteral("已拒绝");
    }
    return QStringLiteral("未知");
}

// ---------------------------------------------------------------------------
// 事件载荷投影（M2）
// 只暴露 docs/plugin-api.md 第 5 节列出的字段：协议结构变化不会直接漏给插件
// ---------------------------------------------------------------------------

QJsonObject messageToEvent(const Message &m, const QString &conversationId,
                           const QString &senderName)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), m.id);
    o.insert(QStringLiteral("conversationId"), conversationId);
    o.insert(QStringLiteral("senderId"), m.sender);
    o.insert(QStringLiteral("senderName"), senderName);
    o.insert(QStringLiteral("text"), m.text);
    o.insert(QStringLiteral("seq"), double(m.seq));
    o.insert(QStringLiteral("at"), double(m.ts));
    if (m.isFile()) {
        // 文件消息投影（白名单字段），供文件传输插件识别并下载
        QJsonObject f;
        f.insert(QStringLiteral("id"), m.file.id);
        f.insert(QStringLiteral("name"), m.file.name);
        f.insert(QStringLiteral("size"), double(m.file.size));
        f.insert(QStringLiteral("mime"), m.file.mime);
        f.insert(QStringLiteral("sha256"), m.file.sha256);
        o.insert(QStringLiteral("kind"), QStringLiteral("file"));
        o.insert(QStringLiteral("file"), f);
    } else {
        o.insert(QStringLiteral("kind"), QStringLiteral("text"));
    }
    return o;
}

QJsonObject conversationToEvent(const Conversation &c)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), c.id);
    o.insert(QStringLiteral("kind"), c.dm ? QStringLiteral("dm") : QStringLiteral("group"));
    o.insert(QStringLiteral("title"), c.title);
    o.insert(QStringLiteral("lastSeq"), double(c.lastSeq));
    o.insert(QStringLiteral("unread"), c.unread);
    return o;
}

QString netStateName(NetClient::State state)
{
    switch (state) {
    case NetClient::State::Idle: return QStringLiteral("idle");
    case NetClient::State::Connecting: return QStringLiteral("connecting");
    case NetClient::State::Handshaking: return QStringLiteral("handshaking");
    case NetClient::State::Authenticating: return QStringLiteral("authenticating");
    case NetClient::State::Ready: return QStringLiteral("ready");
    case NetClient::State::Reconnecting: return QStringLiteral("reconnecting");
    case NetClient::State::Closed: return QStringLiteral("closed");
    }
    return QStringLiteral("unknown");
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("TYChat"));
    setMinimumSize(880, 560);
    resize(1080, 720);

    m_net = new NetClient(this);
    m_files = new FileClient(this);
    m_store = new SessionStore(this);
    m_store->bindTo(m_net);

    // 扫描插件：ExPlugin 目录随安装包创建，默认可能为空
    m_plugins = new PluginManager(this);
    m_plugins->setAuditFilePath(
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/audit.jsonl"));
    m_plugins->scan(QCoreApplication::applicationDirPath());

    // 入站管道（M4 Inbound）：消息落库前经插件处理（pass / drop / replace）。
    // 与 Outbound 一致：预算 120ms；超时/繁忙按 pass 放行，不因插件卡住而丢消息。
    m_store->setInboundFilter(
        [this](const Envelope &env, std::function<void(const Envelope &)> next) {
            Message preview = Message::fromEnvelope(env, QString());
            const QJsonObject message =
                messageToEvent(preview, env.to, m_store->userName(env.from));
            m_plugins->runPipeline(xpr::Pipeline::Stage::Inbound, message, 120,
                [this, env, next](const QJsonObject &result) {
                    if (result.value(QStringLiteral("busy")).toBool()) {
                        next(env);
                        return;
                    }
                    const QString action = result.value(QStringLiteral("action")).toString();
                    if (action == QLatin1String("drop")) return;
                    Envelope out = env;
                    if (action == QLatin1String("replace")) {
                        const QJsonObject m = result.value(QStringLiteral("message")).toObject();
                        if (m.contains(QStringLiteral("text"))) {
                            out.body.insert(QStringLiteral("text"),
                                            m.value(QStringLiteral("text")).toString());
                        }
                    }
                    next(out);
                });
        });

    // ---- 向插件内核注入业务能力（M2）----
    // 内核不认业务：发消息、列会话、取历史都由这里提供，内核只负责权限记账与转发。
    {
        xpr::HostCallbacks cb;
        cb.sendMessage = [this](const QString &conv, const QString &text, const QString &via,
                                const QJsonObject &card, QString *error) -> QString {
            if (m_net->state() != NetClient::State::Ready) {
                if (error) *error = QStringLiteral("连接未就绪");
                return QString();
            }
            const QString id = m_net->sendMessage(conv, text, QString(), via, card);
            if (id.isEmpty()) {
                if (error) *error = QStringLiteral("发送失败");
                return QString();
            }
            // via 随信封发往 Hub 落库/广播（其它端也显示）；本地气泡同样显示「由 XX 插件代发」；card 随本地回显保留
            m_store->appendLocal(conv, id, text, m_net->userId(), QString(), via, card);
            return id;
        };
        cb.conversations = [this]() -> QJsonArray {
            QJsonArray arr;
            for (const QString &cid : m_store->conversationIds()) {
                if (const Conversation *c = m_store->conversation(cid)) {
                    arr.append(conversationToEvent(*c));
                }
            }
            return arr;
        };
        cb.history = [this](const QString &conv, int limit) -> QJsonArray {
            QJsonArray arr;
            const Conversation *c = m_store->conversation(conv);
            if (!c) return arr;
            const int begin = qMax(0, c->messages.size() - limit);
            for (int i = begin; i < c->messages.size(); ++i) {
                const Message &m = c->messages.at(i);
                arr.append(messageToEvent(m, conv, m_store->userName(m.sender)));
            }
            return arr;
        };
        cb.notify = [this](const QString &via, const QString &title, const QString &body) {
            Q_UNUSED(via);
            if (!m_tray || !QSystemTrayIcon::supportsMessages()) return;
            m_tray->showMessage(title.isEmpty() ? QStringLiteral("插件通知") : title, body,
                                QSystemTrayIcon::Information, 5000);
        };
        cb.setStatusBar = [this](const QString &slot, const QString &text, int ttlMs) {
            Q_UNUSED(slot);
            Q_UNUSED(ttlMs);
            setStatusText(text);
        };

        // ---- 文件传输宿主代理（HostFile*，权限 FileTransfer）----
        // 会话参数给插件用于「自己在 Node 里做 HTTP/Range 传输」；
        // upload/download 是宿主用内置 FileClient 完成的代理路径。
        cb.fileService = [this]() -> QJsonObject {
            QJsonObject svc;
            if (m_net->filePort() <= 0 || m_net->fileToken().isEmpty()) return svc;
            svc.insert(QStringLiteral("host"), m_net->host());
            svc.insert(QStringLiteral("port"), int(m_net->filePort()));
            svc.insert(QStringLiteral("token"), m_net->fileToken());
            svc.insert(QStringLiteral("maxSize"), double(m_net->maxFileSize()));
            return svc;
        };
        cb.filePick = [this](bool save, const QString &suggestedName) -> QJsonObject {
            QJsonObject out;
            const QString path =
                save ? QFileDialog::getSaveFileName(this, QStringLiteral("保存文件"), suggestedName)
                     : QFileDialog::getOpenFileName(this, QStringLiteral("选择文件"));
            if (path.isEmpty()) out.insert(QStringLiteral("cancelled"), true);
            else out.insert(QStringLiteral("path"), path);
            return out;
        };
        cb.sendFileMessage = [this](const QString &conv, const QJsonObject &meta,
                                    QString *error) -> QString {
            const QString id = m_net->sendFileMessage(conv, meta);
            if (id.isEmpty() && error) *error = QStringLiteral("连接未就绪或会话不存在");
            return id;
        };
        cb.fileUpload = [this](const QString &, const QString &path,
                               std::function<void(const QJsonObject &)> done) {
            if (!m_files || !m_files->isConfigured()) {
                done(QJsonObject{ { QStringLiteral("ok"), false },
                                  { QStringLiteral("error"), QStringLiteral("文件服务未就绪") } });
                return;
            }
            m_fileUploadDone = std::move(done);
            m_attachBtn->setEnabled(false);
            setStatusText(QStringLiteral("正在上传 %1 ...").arg(QFileInfo(path).fileName()));
            m_files->upload(path);
        };
        cb.fileDownload = [this](const QString &, const QString &fileId, const QString &savePath,
                                 std::function<void(const QJsonObject &)> done) {
            if (!m_files || !m_files->isConfigured()) {
                done(QJsonObject{ { QStringLiteral("ok"), false },
                                  { QStringLiteral("error"), QStringLiteral("文件服务未就绪") } });
                return;
            }
            m_fileDownloadDone = std::move(done);
            setStatusText(QStringLiteral("正在下载 %1 ...").arg(fileId));
            m_files->download(fileId, savePath);
        };
        m_plugins->setHostCallbacks(cb);
    }

    // ---- 面板渲染器注册表（M3）----
    // 内核不再认识具体面板形态：清单里的 renderer 名 → 这里查表 → QWidget。
    // 未注册的名字会在标签页里显示「未知渲染器」，而不是被静默跳过。
    m_renderers = new PanelRendererRegistry();
    m_renderers->registerFactory(QStringLiteral("html"),
                                 [this](const PluginInfo &plugin, const PluginPanel &panel,
                                        QWidget *parent) -> QWidget * {
                                     QFile f(panel.absPath);
                                     if (!f.open(QIODevice::ReadOnly)) return nullptr;
                                     const QByteArray html = f.read(512 * 1024);
                                     f.close();

                                     auto *view = new QTextBrowser(parent);
                                     // 不直接打开外链：由下面统一处理 xpr://action/ 动作与 http(s)
                                     view->setOpenExternalLinks(false);
                                     view->setHtml(QString::fromUtf8(html));
                                     QObject::connect(view, &QTextBrowser::anchorClicked, this,
                                                      [this, pluginId = plugin.id](const QUrl &url) {
                                         if (url.scheme() == QLatin1String("xpr")
                                             && url.host() == QLatin1String("action")) {
                                             QString actionId = url.path();
                                             if (actionId.startsWith(QLatin1Char('/'))) {
                                                 actionId.remove(0, 1);
                                             }
                                             if (actionId.isEmpty() || !m_plugins) return;
                                             m_plugins->invokeUiAction(
                                                 pluginId, QStringLiteral("TabsRight"), actionId,
                                                 QJsonObject(),
                                                 [this](bool ok, const QJsonObject &result) {
                                                     if (!ok) return;
                                                     const QString text = result
                                                                              .value(QStringLiteral(
                                                                                  "insertText"))
                                                                              .toString();
                                                     if (!text.isEmpty() && m_input) {
                                                         m_input->insertPlainText(text);
                                                         m_input->setFocus();
                                                     }
                                                 });
                                             return;
                                         }
                                         if (url.scheme() == QLatin1String("http")
                                             || url.scheme() == QLatin1String("https")) {
                                             QDesktopServices::openUrl(url);
                                         }
                                     });
                                     return view;
                                 });
    m_renderers->registerFactory(QStringLiteral("builtin.manager"),
                                 [this](const PluginInfo &, const PluginPanel &,
                                        QWidget *parent) -> QWidget * {
                                     return new PluginManagerPanel(m_plugins, parent);
                                 });
    m_renderers->registerFactory(QStringLiteral("kv"),
                                 [this](const PluginInfo &plugin, const PluginPanel &panel,
                                        QWidget *parent) -> QWidget * {
                                     return new KvPanelWidget(plugin.id, panel.id, m_plugins, parent);
                                 });

    buildUi();
    wireSignals();
    setupTray();
    setupConnectionMenu();
    setupPluginMenu();
    setupThemeMenu();
    setupPluginPanels();

    // 插件状态由内核驱动：状态栏不猜测，只显示事实
    connect(m_plugins, &PluginManager::pluginStateChanged, this,
            [this](const QString &id, xpr::PluginState state, const QString &detail) {
                const PluginInfo info = m_plugins->findById(id);
                const QString name = info.name.isEmpty() ? id : info.name;

                // 菜单项的启用状态跟着运行态走（启动/停止/重启互斥置灰）
                if (info.valid) refreshPluginMenu();

                switch (state) {
                case xpr::PluginState::Starting:
                    setStatusText(QStringLiteral("正在启动 %1…").arg(name));
                    break;
                case xpr::PluginState::Handshaking:
                    setStatusText(QStringLiteral("%1 握手中…").arg(name));
                    break;
                case xpr::PluginState::Ready:
                    setStatusText(QStringLiteral("%1 已就绪").arg(name));
                    break;
                case xpr::PluginState::Legacy:
                    setStatusText(QStringLiteral("%1 已启动（未握手，无 RPC 通道）").arg(name));
                    break;
                case xpr::PluginState::Stopped:
                    setStatusText(QStringLiteral("%1 已停止").arg(name));
                    break;
                case xpr::PluginState::Crashed:
                    setStatusText(QStringLiteral("%1 已崩溃：%2").arg(name, detail));
                    break;
                case xpr::PluginState::Failed:
                    setStatusText(QStringLiteral("%1 启动失败：%2").arg(name, detail));
                    break;
                default:
                    break;
                }
                // 插件（重新）就绪：清掉它此前的已拉取记录，若其面板正可见则重新 HostPanelPull
                if (state == xpr::PluginState::Ready) {
                    const QString prefix = id + QLatin1Char('/');
                    for (auto it = m_pulledPanels.begin(); it != m_pulledPanels.end();) {
                        if (it->startsWith(prefix)) it = m_pulledPanels.erase(it);
                        else ++it;
                    }
                    pullVisiblePluginPanel();
                }
            });

    // 跟随系统深浅色切换
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        Theme::instance().applyTo(this);
        refreshMemberList(m_lastPresence);
        m_chatView->viewport()->update();
        if (!m_currentConv.isEmpty()) renderConversation(m_currentConv);

        // 契约事件 ThemeChanged：主题切换（系统深浅色或测试强制切换）
        if (m_plugins) {
            QJsonObject payload;
            payload.insert(QStringLiteral("mode"), Theme::instance().isDark()
                               ? QStringLiteral("dark")
                               : QStringLiteral("light"));
            payload.insert(QStringLiteral("theme"), Theme::instance().selectedTheme());
            m_plugins->publish(QStringLiteral("ThemeChanged"), payload);
        }
    });

    // 优先用资源里的多尺寸 ICO（qrc），拿不到再退回代码绘制
    QIcon appIcon(QStringLiteral(":/app.ico"));
    if (appIcon.isNull()) appIcon = makeAppIcon();
    setWindowIcon(appIcon);

    // 启动时不再自动弹登录框：主窗口直接进入离线状态，
    // 用户从「连接 → 连接服务器…」主动发起连接。

    // 契约事件 AppReady：主窗口就绪。粘性发布——之后才握手订阅的插件也会补收一次。
    m_plugins->publishSticky(QStringLiteral("AppReady"), QJsonObject());
}

MainWindow::~MainWindow() = default;

void MainWindow::setPluginDevOptions(const QStringList &devDirs, bool trace)
{
    if (!m_plugins) return;
    if (!devDirs.isEmpty()) m_plugins->setDevDirs(devDirs);
    if (trace) m_plugins->setTraceEnabled(true);
}

// ---------------------------------------------------------------------------
// 界面
// ---------------------------------------------------------------------------

void MainWindow::buildUi()
{
    Theme::instance().applyTo(this);

    auto *splitter = new QSplitter(Qt::Horizontal, this);

    // ---- 左：会话 ----
    auto *leftPanel = new QWidget(splitter);
    auto *leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(8, 10, 4, 8);
    leftLayout->setSpacing(6);

    auto *brand = new QLabel(QStringLiteral("TYChat"), leftPanel);
    brand->setProperty("role", "brand");
    leftLayout->addWidget(brand);

    m_convList = new QListWidget(leftPanel);
    m_convList->setItemDelegate(new ConversationDelegate(m_convList));
    m_convList->setMouseTracking(true); // 悬停高亮需要
    m_convList->setUniformItemSizes(true);
    m_convList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    leftLayout->addWidget(m_convList, 1);

    m_statusLabel = new QLabel(QStringLiteral("未连接 · 从「连接」菜单连接服务器"), leftPanel);
    m_statusLabel->setProperty("role", "dim");
    leftLayout->addWidget(m_statusLabel);

    // ---- 中：消息 ----
    auto *centerPanel = new QWidget(splitter);
    auto *centerLayout = new QVBoxLayout(centerPanel);
    centerLayout->setContentsMargins(10, 10, 10, 10);
    centerLayout->setSpacing(8);

    auto *header = new QHBoxLayout();
    m_titleLabel = new QLabel(QStringLiteral("未选择会话"), centerPanel);
    m_titleLabel->setProperty("role", "title");
    m_subtitleLabel = new QLabel(centerPanel);
    m_subtitleLabel->setProperty("role", "sub");
    header->addWidget(m_titleLabel);
    header->addWidget(m_subtitleLabel);
    header->addStretch();
    centerLayout->addLayout(header);

    m_chatModel = new MessageModel(this);
    m_bubbleDelegate = new MessageBubbleDelegate(this);

    m_chatView = new BubbleListView(centerPanel);
    m_chatView->setModel(m_chatModel);
    m_chatView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_chatView, &QWidget::customContextMenuRequested, this, &MainWindow::onChatContextMenu);
    connect(m_chatView, &QAbstractItemView::clicked, this, &MainWindow::onChatClicked);
    m_chatView->setItemDelegate(m_bubbleDelegate);
    centerLayout->addWidget(m_chatView, 1);

    auto *inputRow = new QHBoxLayout();
    m_attachBtn = new QPushButton(QStringLiteral("📎"), centerPanel);
    m_attachBtn->setToolTip(QStringLiteral("发送文件"));
    m_attachBtn->setFixedWidth(40);
    m_cardBtn = new QPushButton(QStringLiteral("卡片"), centerPanel);
    m_cardBtn->setToolTip(QStringLiteral("发送只读卡片消息"));
    m_input = new QPlainTextEdit(centerPanel);
    m_input->setPlaceholderText(QStringLiteral("输入消息，Enter 发送，Shift+Enter 换行"));
    m_input->setMaximumHeight(88);
    m_input->installEventFilter(this);

    // 斜杠命令补全弹层（无焦点，不打断输入框按键）
    m_commandPopup = new QListWidget(this);
    m_commandPopup->setFocusPolicy(Qt::NoFocus);
    m_commandPopup->setMaximumHeight(200);
    m_commandPopup->hide();
    connect(m_input, &QPlainTextEdit::textChanged, this, [this] { updateCommandPopup(); });
    connect(m_commandPopup, &QListWidget::itemClicked, this,
            [this](QListWidgetItem *) { completeCommandFromPopup(); });
    m_sendBtn = new QPushButton(QStringLiteral("发送"), centerPanel);
    m_sendBtn->setMinimumWidth(80);
    inputRow->addWidget(m_attachBtn, 0, Qt::AlignBottom);
    inputRow->addWidget(m_cardBtn, 0, Qt::AlignBottom);
    connect(m_cardBtn, &QPushButton::clicked, this, &MainWindow::onComposeCard);
    inputRow->addWidget(m_input, 1);
    inputRow->addWidget(m_sendBtn, 0, Qt::AlignBottom);
    // 输入框工具条槽位（ChatComposerToolbar）：插件菜单项贡献渲染为原生按钮（默认隐藏）
    m_composerToolbar = new QWidget(centerPanel);
    m_composerToolbarLayout = new QHBoxLayout(m_composerToolbar);
    m_composerToolbarLayout->setContentsMargins(0, 0, 0, 0);
    m_composerToolbarLayout->setSpacing(6);
    m_composerToolbar->hide();
    centerLayout->addWidget(m_composerToolbar);
    centerLayout->addLayout(inputRow);

    // ---- 右：成员 ----
    auto *rightPanel = new QWidget(splitter);
    auto *rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(4, 10, 8, 8);
    rightLayout->setSpacing(6);

    // 右栏做成标签页：第一个是成员列表，插件可以往里加自己的面板
    m_rightTabs = new QTabWidget(rightPanel);
    m_rightTabs->setDocumentMode(true);

    m_memberList = new QListWidget(m_rightTabs);
    m_rightTabs->addTab(m_memberList, QStringLiteral("成员"));

    rightLayout->addWidget(m_rightTabs, 1);

    splitter->addWidget(leftPanel);
    splitter->addWidget(centerPanel);
    splitter->addWidget(rightPanel);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes({220, 640, 180});

    setCentralWidget(splitter);
}

void MainWindow::wireSignals()
{
    if (m_rightTabs) {
        connect(m_rightTabs, &QTabWidget::currentChanged, this, [this](int) {
            pullVisiblePluginPanel();
        });
    }
    connect(m_net, &NetClient::ready, this, &MainWindow::onReady);
    connect(m_net, &NetClient::authFailed, this, &MainWindow::onAuthFailed);
    connect(m_net, &NetClient::serverError, this, &MainWindow::onServerError);
    connect(m_net, &NetClient::stateChanged, this, &MainWindow::onStateChanged);
    connect(m_net, &NetClient::presenceUpdated, this, &MainWindow::onPresenceUpdated);

    // 契约事件 ChatMessageAcked：服务端 ack 到达（SessionStore 已先确认消息）
    connect(m_net, &NetClient::messageAcked, this, [this](const QString &clientId, qint64 seq) {
        if (!m_plugins) return;
        QJsonObject payload;
        payload.insert(QStringLiteral("id"), clientId);
        payload.insert(QStringLiteral("seq"), double(seq));
        m_plugins->publish(QStringLiteral("ChatMessageAcked"), payload);
    });

    connect(m_store, &SessionStore::conversationAdded, this, &MainWindow::onConversationAdded);
    connect(m_store, &SessionStore::conversationUpdated, this, &MainWindow::onConversationUpdated);
    connect(m_store, &SessionStore::messageAppended, this, &MainWindow::onMessageAppended);

    connect(m_convList, &QListWidget::itemClicked, this, &MainWindow::onConversationClicked);
    connect(m_memberList, &QListWidget::itemClicked, this, &MainWindow::onMemberClicked);
    connect(m_sendBtn, &QPushButton::clicked, this, &MainWindow::sendCurrent);
    connect(m_attachBtn, &QPushButton::clicked, this, &MainWindow::onAttach);

    connect(m_files, &FileClient::uploadProgress, this, &MainWindow::onUploadProgress);
    connect(m_files, &FileClient::uploadFinished, this, &MainWindow::onUploadFinished);
    connect(m_files, &FileClient::uploadFailed, this, &MainWindow::onUploadFailed);
    connect(m_files, &FileClient::downloadFinished, this, [this](const QString &path) {
        if (!m_fileDownloadDone) return;
        auto done = std::move(m_fileDownloadDone);
        m_fileDownloadDone = nullptr;
        QJsonObject r;
        r.insert(QStringLiteral("ok"), true);
        r.insert(QStringLiteral("savePath"), path);
        done(r);
    });
    connect(m_files, &FileClient::downloadFailed, this, [this](const QString &error) {
        if (!m_fileDownloadDone) return;
        auto done = std::move(m_fileDownloadDone);
        m_fileDownloadDone = nullptr;
        QJsonObject r;
        r.insert(QStringLiteral("ok"), false);
        r.insert(QStringLiteral("error"), error);
        done(r);
    });
    connect(m_files, &FileClient::downloadProgress, this, [this](qint64 rec, qint64 total) {
        if (!m_plugins) return;
        QJsonObject p;
        p.insert(QStringLiteral("kind"), QStringLiteral("download"));
        p.insert(QStringLiteral("received"), double(rec));
        p.insert(QStringLiteral("total"), double(total));
        m_plugins->publish(QStringLiteral("FileProgress"), p);
    });

    connect(m_chatView, &QListView::doubleClicked, this, &MainWindow::onChatViewDoubleClicked);

    connect(m_store, &SessionStore::unreadChanged, this, [this](const QString &, int) {
        updateTrayUnread();
    });
}

// ---------------------------------------------------------------------------
// 托盘
// ---------------------------------------------------------------------------

void MainWindow::setupTray()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        // 无托盘环境（服务器/远程会话）直接降级，不影响正常使用
        return;
    }

    m_trayMenu = new QMenu(this);
    m_trayMenu->addAction(QStringLiteral("显示主窗口"), this, [this] {
        showNormal();
        raise();
        activateWindow();
    });
    m_trayMenu->addSeparator();
    m_trayMenu->addAction(QStringLiteral("退出"), this, [] {
        QCoreApplication::quit();
    });

    QIcon trayIcon(QStringLiteral(":/app.ico"));
    if (trayIcon.isNull()) trayIcon = makeAppIcon(32);
    m_tray = new QSystemTrayIcon(trayIcon, this);
    m_tray->setContextMenu(m_trayMenu);
    m_tray->setToolTip(QStringLiteral("TYChat"));

    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
            showNormal();
            raise();
            activateWindow();

            // 刚收到通知时点托盘，直接跳到那个会话
            if (!m_pendingJumpConv.isEmpty() && m_store->hasConversation(m_pendingJumpConv)) {
                selectConversation(m_pendingJumpConv);
            }
            m_pendingJumpConv.clear();
        }
    });

    m_tray->show();
}

void MainWindow::setupConnectionMenu()
{
    QMenuBar *bar = menuBar();
    if (!bar) return;

    m_connectMenu = bar->addMenu(QStringLiteral("连接"));
    m_connectMenu->addAction(QStringLiteral("连接服务器…"), this, &MainWindow::openLogin);

    m_connectMenu->addAction(QStringLiteral("断开连接"), this, [this] {
        if (m_net->state() == NetClient::State::Idle) {
            setStatusText(QStringLiteral("当前未连接"));
            return;
        }
        m_net->disconnectFromHost();
        setWindowTitle(QStringLiteral("TYChat"));
        setStatusText(QStringLiteral("未连接 · 从「连接」菜单连接服务器"));
    });

    m_connectMenu->addSeparator();
    m_connectMenu->addAction(QStringLiteral("退出"), this, [] { QCoreApplication::quit(); });
}

void MainWindow::setupThemeMenu()
{
    QMenuBar *bar = menuBar();
    if (!bar) return;
    m_themeMenu = bar->addMenu(QStringLiteral("主题"));
    refreshThemeMenu();
}

void MainWindow::refreshThemeMenu()
{
    if (!m_themeMenu || !m_plugins) return;
    QList<ThemeEntry> entries;
    for (const PluginInfo &p : m_plugins->plugins()) {
        for (const xpr::ThemeContribution &t : p.themes) {
            ThemeEntry e;
            e.key = QStringLiteral("plugin:%1:%2").arg(p.id, t.id);
            e.label = QStringLiteral("%1（%2）").arg(t.name.isEmpty() ? t.id : t.name, p.name);
            e.baseDark = (t.base != QLatin1String("light"));
            e.colors = t.colors;
            entries.append(e);
        }
    }
    Theme &theme = Theme::instance();
    theme.setPluginThemes(entries);

    m_themeMenu->clear();
    const QString cur = theme.selectedTheme();
    QAction *def = m_themeMenu->addAction(QStringLiteral("默认（跟随系统）"));
    def->setCheckable(true);
    def->setChecked(cur.isEmpty() || cur == QLatin1String("default"));
    connect(def, &QAction::triggered, this, [this] {
        Theme::instance().setSelectedTheme(QStringLiteral("default"));
        refreshThemeMenu();
    });
    if (!entries.isEmpty()) m_themeMenu->addSeparator();
    for (const ThemeEntry &e : entries) {
        QAction *a = m_themeMenu->addAction(e.label);
        a->setCheckable(true);
        a->setChecked(cur == e.key);
        const QString key = e.key;
        connect(a, &QAction::triggered, this, [this, key] {
            Theme::instance().setSelectedTheme(key);
            refreshThemeMenu();
        });
    }
}

void MainWindow::setupPluginMenu()
{
    QMenuBar *bar = menuBar();
    if (!bar) return;

    m_serviceMenu = bar->addMenu(QStringLiteral("服务"));
    refreshPluginMenu();
}

void MainWindow::refreshPluginMenu()
{
    QMenuBar *bar = menuBar();
    if (!bar || !m_serviceMenu) return;

    // 拆掉上一轮插件贡献的顶级菜单，避免刷新后重复
    for (QMenu *menu : m_pluginTopMenus) {
        bar->removeAction(menu->menuAction());
        menu->deleteLater();
    }
    m_pluginTopMenus.clear();

    m_serviceMenu->clear();

    // 按 menuTitle 分组；用 QStringList 记录声明顺序，QMap 的键序是按字母排的
    QStringList groupOrder;
    QMap<QString, QList<QPair<PluginInfo, PluginMenuItem>>> groups;

    bool anyItem = false;

    // 菜单项可用性：启动类在运行中置灰，停止/重启类在未运行时置灰
    auto itemEnabled = [this](const PluginInfo &p, const PluginMenuItem &item) -> bool {
        const QString a = item.action.toLower();
        const bool running = m_plugins->isRunning(p.id);
        if (a == QLatin1String("launch")) return !running;
        if (a == QLatin1String("stop") || a == QLatin1String("restart")) return running;
        return true;
    };

    for (const PluginInfo &p : m_plugins->plugins()) {
        // 只把 MenuServices 槽位的项放进服务菜单（ChatComposerToolbar 等槽位由各自渲染器消费）
        bool hasServiceItem = false;
        for (const PluginMenuItem &it : p.menuItems) {
            if (it.slot.isEmpty() || it.slot == QLatin1String("MenuServices")) { hasServiceItem = true; break; }
        }
        if (!p.menuItems.isEmpty() && hasServiceItem) {
            // 声明了 menuTitle 的插件单独成顶级菜单
            if (!p.menuTitle.isEmpty()) {
                if (!groups.contains(p.menuTitle)) groupOrder.append(p.menuTitle);
                for (const PluginMenuItem &item : p.menuItems) {
                    if (!item.slot.isEmpty() && item.slot != QLatin1String("MenuServices")) continue;
                    groups[p.menuTitle].append(qMakePair(p, item));
                }
                continue;
            }

            for (const PluginMenuItem &item : p.menuItems) {
                if (!item.slot.isEmpty() && item.slot != QLatin1String("MenuServices")) continue;
                if (item.label == QLatin1String("-")) {
                    m_serviceMenu->addSeparator();
                    continue;
                }
                QAction *act = m_serviceMenu->addAction(item.label, this, [this, p, item] {
                    runPluginMenuAction(p, item);
                });
                act->setToolTip(p.description.isEmpty() ? p.name : p.description);
                act->setEnabled(itemEnabled(p, item));
            }
            m_serviceMenu->addSeparator();
            anyItem = true;
            continue;
        }

        // 没有声明 ui.menu 的 server 插件：给一个默认入口
        if (p.type == QLatin1String("server")) {
            const QString label = QStringLiteral("启动服务端（%1 %2）").arg(p.name, p.version);
            m_serviceMenu->addAction(label, this, [this, p] {
                // 与菜单/面板入口一致：未信任或清单变更时必须先确认权限
                const xpr::TrustInfo trust = m_plugins->trustInfo(p.id);
                if (trust.needsConfirm()) {
                    QStringList selected;
                    if (!confirmPluginTrust(this, p, trust.currentHash, trust.changed(), &selected)) {
                        setStatusText(QStringLiteral("已取消启动：插件未被信任"));
                        return;
                    }
                    m_plugins->trustWithGrants(p.id, selected);
                }
                QString err;
                if (!m_plugins->launch(p, &err)) {
                    QMessageBox::warning(this, QStringLiteral("无法启动"), err);
                    return;
                }
                setStatusText(QStringLiteral("正在启动 %1…").arg(p.name));
            });
            m_serviceMenu->addSeparator();
            anyItem = true;
        }
    }

    // 一个插件都没有时，明确告诉用户
    if (m_plugins->count() == 0) {
        QAction *empty = m_serviceMenu->addAction(QStringLiteral("未安装插件"));
        empty->setEnabled(false);
        m_serviceMenu->addSeparator();
    } else if (!anyItem) {
        QAction *hint = m_serviceMenu->addAction(QStringLiteral("插件入口在独立菜单中"));
        hint->setEnabled(false);
        m_serviceMenu->addSeparator();
    }

    // 插件贡献的独立顶级菜单（例：hub 的「服务端」）
    for (const QString &title : groupOrder) {
        QMenu *menu = bar->addMenu(title);
        const QList<QPair<PluginInfo, PluginMenuItem>> items = groups.value(title);
        for (const auto &pair : items) {
            const PluginInfo &p = pair.first;
            const PluginMenuItem &item = pair.second;

            if (item.label == QLatin1String("-")) {
                menu->addSeparator();
                continue;
            }

            QAction *act = menu->addAction(item.label, this, [this, p, item] {
                runPluginMenuAction(p, item);
            });
            act->setToolTip(p.description.isEmpty() ? p.name : p.description);
            act->setEnabled(itemEnabled(p, item));
        }
        m_pluginTopMenus.append(menu);
    }

    // 总是提供「打开插件目录」，方便手动管理
    const QString pluginDir = PluginManager::pluginDirOf(QCoreApplication::applicationDirPath());
    QAction *openDir = m_serviceMenu->addAction(QStringLiteral("打开插件目录"));
    connect(openDir, &QAction::triggered, this, [pluginDir] {
        QDir().mkpath(pluginDir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(pluginDir));
    });

    refreshComposerToolbar();
    refreshThemeMenu();
}

void MainWindow::refreshComposerToolbar()
{
    if (!m_composerToolbarLayout || !m_plugins || !m_composerToolbar) return;
    QLayoutItem *it = nullptr;
    while ((it = m_composerToolbarLayout->takeAt(0)) != nullptr) {
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }
    const QList<QPair<PluginInfo, PluginMenuItem>> items =
        m_plugins->slotItems(QStringLiteral("ChatComposerToolbar"));
    for (const auto &pair : items) {
        const PluginInfo p = pair.first;
        const PluginMenuItem item = pair.second;
        auto *btn = new QPushButton(item.label, m_composerToolbar);
        btn->setToolTip(p.description.isEmpty() ? p.name : p.description);
        // 与菜单一致：启动类在运行中置灰，停止/重启类在未运行时置灰
        const QString a = item.action.toLower();
        const bool running = m_plugins->isRunning(p.id);
        if (a == QLatin1String("launch")) btn->setEnabled(!running);
        else if (a == QLatin1String("stop") || a == QLatin1String("restart")) btn->setEnabled(running);
        connect(btn, &QPushButton::clicked, this, [this, p, item]() {
            if (!m_plugins) return;
            m_plugins->invokeUiAction(p.id, QStringLiteral("ChatComposerToolbar"), item.action,
                                      QJsonObject{{QStringLiteral("conversationId"), m_currentConv}},
                                      [this](bool ok, const QJsonObject &res) {
                if (!ok) {
                    setStatusText(QStringLiteral("插件动作失败：插件未运行或未响应"));
                    return;
                }
                const QString text = res.value(QStringLiteral("insertText")).toString();
                if (!text.isEmpty() && m_input) {
                    m_input->insertPlainText(text);
                    m_input->setFocus();
                }
            });
        });
        m_composerToolbarLayout->addWidget(btn);
    }
    m_composerToolbarLayout->addStretch(1);
    m_composerToolbar->setVisible(!items.isEmpty());
}

void MainWindow::runPluginMenuAction(const PluginInfo &plugin, const PluginMenuItem &item)
{
    const QString action = item.action.toLower();

    if (action == QLatin1String("launch")) {
        // M4.5：首次启用（或清单变更）必须由用户确认权限
        const xpr::TrustInfo trust = m_plugins->trustInfo(plugin.id);
        if (trust.needsConfirm()) {
            QStringList selected;
            if (!confirmPluginTrust(this, plugin, trust.currentHash, trust.changed(), &selected)) {
                setStatusText(QStringLiteral("已取消启动：插件未被信任"));
                return;
            }
            m_plugins->trustWithGrants(plugin.id, selected);
        }

        QString err;
        if (!m_plugins->launch(plugin, &err)) {
            QMessageBox::warning(this, QStringLiteral("无法启动插件"), err);
            return;
        }
        setStatusText(QStringLiteral("正在启动 %1…").arg(plugin.name));
        return;
    }

    if (action == QLatin1String("stop")) {
        if (!m_plugins->isRunning(plugin.id)) {
            setStatusText(QStringLiteral("%1 未在运行").arg(plugin.name));
            return;
        }
        m_plugins->stop(plugin.id);
        setStatusText(QStringLiteral("正在停止 %1…").arg(plugin.name));
        return;
    }

    if (action == QLatin1String("restart")) {
        QString err;
        if (!m_plugins->restart(plugin.id, &err)) {
            QMessageBox::warning(this, QStringLiteral("无法重启"), err);
            return;
        }
        setStatusText(QStringLiteral("正在重启 %1…").arg(plugin.name));
        return;
    }

    if (action == QLatin1String("status")) {
        showPluginStatus(plugin);
        return;
    }

    if (action == QLatin1String("open")) {
        // 支持 %PLUGINDIR%：展开为插件自己的目录，插件无需知道安装位置
        QString raw = item.target;
        raw.replace(QStringLiteral("%PLUGINDIR%"), QDir::toNativeSeparators(plugin.dir),
                    Qt::CaseInsensitive);
        const QString path = PluginManager::expandPath(raw);
        if (path.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("打开失败"), QStringLiteral("插件未指定 target"));
            return;
        }
        QDir().mkpath(QFileInfo(path).absolutePath());
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        return;
    }

    if (action == QLatin1String("url")) {
        QDesktopServices::openUrl(QUrl(item.target));
        return;
    }

    if (action == QLatin1String("message")) {
        QMessageBox::information(this, plugin.name, item.target);
        return;
    }

    setStatusText(QStringLiteral("未知的插件动作：%1").arg(item.action));
}

void MainWindow::showPluginStatus(const PluginInfo &plugin)
{
    const xpr::PluginState state = m_plugins->stateOf(plugin.id);
    const qint64 pid = m_plugins->pidOf(plugin.id);

    QStringList lines;
    lines << QStringLiteral("名称：%1").arg(plugin.name);
    lines << QStringLiteral("标识：%1").arg(plugin.id);
    lines << QStringLiteral("版本：%1").arg(plugin.version.isEmpty() ? QStringLiteral("—") : plugin.version);
    lines << QStringLiteral("状态：%1").arg(pluginStateLabel(state));
    if (pid > 0) lines << QStringLiteral("进程：PID %1").arg(pid);
    lines << QStringLiteral("目录：%1").arg(QDir::toNativeSeparators(plugin.dir));

    // 插件若声明了 statusFile，读取它展示运行期状态（端口、邀请码等）
    if (!plugin.statusFile.isEmpty()) {
        QFile f(plugin.statusFile);
        if (f.open(QIODevice::ReadOnly)) {
            const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
            if (doc.isObject()) {
                const QJsonObject obj = doc.object();
                if (!obj.isEmpty()) {
                    lines << QString();
                    // 进程没在跑时，文件里是上次的残留记录，标清楚免得误会
                    lines << (m_plugins->isRunning(plugin.id)
                                  ? QStringLiteral("运行状态：")
                                  : QStringLiteral("上次运行状态（当前未运行）："));
                    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
                        lines << QStringLiteral("  %1：%2")
                                     .arg(it.key(), it.value().toVariant().toString());
                    }
                }
            }
            f.close();
        }
    }

    const QStringList logs = m_plugins->logOf(plugin.id);
    if (!logs.isEmpty()) {
        lines << QString();
        lines << QStringLiteral("最近日志：");
        const int from = qMax(0, int(logs.size()) - 12);
        for (int i = from; i < logs.size(); ++i) {
            lines << QStringLiteral("  ") + logs.at(i);
        }
    } else if (state != xpr::PluginState::Ready && state != xpr::PluginState::Legacy) {
        lines << QString();
        lines << QStringLiteral("（没有运行日志，插件可能尚未启动）");
    }

    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("运行状态"));
    box.setIcon(QMessageBox::Information);
    box.setText(lines.join(QLatin1Char('\n')));
    box.setStandardButtons(QMessageBox::Ok);
    box.exec();
}

void MainWindow::setupPluginPanels()
{
    if (!m_rightTabs || !m_renderers) return;
    m_pulledPanels.clear();

    // 清掉旧的插件标签（保留第一个「成员」）
    while (m_rightTabs->count() > 1) {
        QWidget *w = m_rightTabs->widget(1);
        m_rightTabs->removeTab(1);
        delete w;
    }

    for (const PluginInfo &p : m_plugins->plugins()) {
        if (!p.panel.valid) continue;

        QWidget *w = m_renderers->create(p, p.panel, m_rightTabs);
        if (!w) {
            // 自举验证点：未注册的渲染器在这里显形，而不是被静默跳过
            auto *label = new QLabel(
                QStringLiteral("未知渲染器：%1\n插件：%2").arg(p.panel.type, p.name), m_rightTabs);
            label->setAlignment(Qt::AlignCenter);
            label->setWordWrap(true);
            w = label;
        }

        w->setProperty("xprPluginId", p.id);
        w->setProperty("xprPanelId", p.panel.id);
        m_rightTabs->addTab(w, p.panel.title.left(12));
    }
    pullVisiblePluginPanel();
}

void MainWindow::pullVisiblePluginPanel()
{
    if (!m_rightTabs || !m_plugins) return;
    QWidget *w = m_rightTabs->currentWidget();
    if (!w) return;
    const QString pid = w->property("xprPluginId").toString();
    const QString panelId = w->property("xprPanelId").toString();
    if (pid.isEmpty() || panelId.isEmpty()) return;

    const QString key = pid + QLatin1Char('/') + panelId;
    if (m_pulledPanels.contains(key)) return;
    // 未就绪时不记为已拉取：等插件 Ready 后会再次尝试（见 pluginStateChanged 的 Ready 分支）
    if (m_plugins->pullPanel(pid, panelId)) m_pulledPanels.insert(key);
}

void MainWindow::updateTrayUnread()
{
    if (!m_tray) return;

    const int n = m_store->totalUnread();
    m_tray->setToolTip(n > 0 ? QStringLiteral("TYChat — %1 条未读").arg(n)
                             : QStringLiteral("TYChat"));
}

void MainWindow::notifyNewMessage(const QString &channel, const Message &msg)
{
    if (!m_tray || !m_tray->isVisible()) return;

    // 3 秒内只弹一条，避免消息刷屏淹没桌面
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastNotifyAt < 3000) return;
    m_lastNotifyAt = now;

    // 记住这条通知来自哪个会话：点通知时直接跳过去
    m_pendingJumpConv = channel;

    const QString from = msg.mine ? QStringLiteral("我") : m_store->userName(msg.sender);
    QString body;
    if (msg.isFile()) {
        body = QStringLiteral("[文件] %1").arg(msg.file.name);
    } else {
        body = msg.text.simplified();
        if (body.size() > 80) body = body.left(80) + QStringLiteral("…");
    }

    m_tray->showMessage(from, body, QSystemTrayIcon::Information, 4000);
}

// ---------------------------------------------------------------------------
// 登录
// ---------------------------------------------------------------------------

void MainWindow::openLogin()
{
    // 已连接时先断开再重新登录（换服务器 / 换账号）
    if (m_net->state() != NetClient::State::Idle &&
        m_net->state() != NetClient::State::Closed) {
        m_net->disconnectFromHost();
    }

    LoginDialog dlg(this);
    QTimer::singleShot(120, &dlg, [&dlg] { dlg.startDiscovery(); });

    if (dlg.exec() != QDialog::Accepted) {
        // 取消：留在主窗口的离线状态，不退出程序
        return;
    }

    setStatusText(QStringLiteral("正在连接 %1:%2 …").arg(dlg.host()).arg(dlg.port()));
    m_net->connectToHost(dlg.host(), dlg.port(), dlg.invite(), dlg.nickname());
}

void MainWindow::onReady()
{
    // 事件上报（M2）：主程序只陈述事实，是否关心交给订阅的插件
    if (m_plugins) {
        QJsonObject user;
        user.insert(QStringLiteral("id"), m_net->userId());
        user.insert(QStringLiteral("name"), m_net->userName());

        QJsonObject payload;
        payload.insert(QStringLiteral("user"), user);
        m_plugins->publish(QStringLiteral("AuthOk"), payload);
    }

    setStatusText(QStringLiteral("已连接 · %1").arg(m_net->userName()));
    setWindowTitle(QStringLiteral("TYChat — %1").arg(m_net->userName()));

    // 配置文件服务
    if (m_net->filePort() > 0 && !m_net->fileToken().isEmpty()) {
        m_files->configure(m_net->host(), m_net->filePort(), m_net->fileToken(), m_net->maxFileSize());
        m_attachBtn->setEnabled(true);
    } else {
        m_attachBtn->setEnabled(false);
        m_attachBtn->setToolTip(QStringLiteral("服务端未启用文件传输"));
    }

    if (!m_store->hasConversation(QStringLiteral("#general"))) {
        m_store->ensureConversation(QStringLiteral("#general"), QStringLiteral("general"));
    }
    refreshConversationList();

    if (m_currentConv.isEmpty() && m_convList->count() > 0) {
        m_convList->setCurrentRow(0);
        onConversationClicked();
    }
}

void MainWindow::onAuthFailed(int code, const QString &message)
{
    setStatusText(QStringLiteral("鉴权失败: %1").arg(message));
    QMessageBox::warning(this, QStringLiteral("无法登录"),
                         QStringLiteral("邀请码或账号有误：%1\n\n（错误码 %2）").arg(message).arg(code));
    QTimer::singleShot(0, this, &MainWindow::openLogin);
}

void MainWindow::onServerError(int code, const QString &message)
{
    Q_UNUSED(code);
    setStatusText(QStringLiteral("服务器错误: %1").arg(message));
}

void MainWindow::onStateChanged(NetClient::State state)
{
    if (m_plugins) {
        QJsonObject payload;
        payload.insert(QStringLiteral("state"), netStateName(state));
        m_plugins->publish(QStringLiteral("ConnState"), payload);
    }

    switch (state) {
    case NetClient::State::Connecting:
        setStatusText(QStringLiteral("连接中…"));
        break;
    case NetClient::State::Handshaking:
        setStatusText(QStringLiteral("握手中…"));
        break;
    case NetClient::State::Authenticating:
        setStatusText(QStringLiteral("鉴权中…"));
        break;
    case NetClient::State::Reconnecting:
        setStatusText(QStringLiteral("连接中断，正在重连…"));
        break;
    case NetClient::State::Closed:
        setStatusText(QStringLiteral("未连接 · 从「连接」菜单连接服务器"));
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// 会话与消息
// ---------------------------------------------------------------------------

void MainWindow::applyConversationItem(QListWidgetItem *item, const Conversation &conv)
{
    if (!item) return;

    item->setData(Qt::UserRole, conv.id);
    item->setData(ConversationDelegate::TitleRole, conv.title);
    item->setData(ConversationDelegate::UnreadRole, conv.unread);

    // 预览用最后一条消息拼出来；私聊不再重复显示对方名字
    QString preview = QStringLiteral("（还没有消息）");
    QString when;

    if (const Message *last = conv.lastMessage()) {
        QString body = last->isFile() ? QStringLiteral("[文件] %1").arg(last->file.name) : last->text;
        if (!last->via.isEmpty()) body = QStringLiteral("[插件] ") + body;
        body = body.simplified();
        if (body.size() > 40) body = body.left(40) + QStringLiteral("…");

        if (conv.dm) {
            preview = body;
        } else {
            const QString who = last->mine ? QStringLiteral("我") : m_store->userName(last->sender);
            preview = QStringLiteral("%1：%2").arg(who, body);
        }

        if (last->ts > 0) {
            const QDateTime dt = QDateTime::fromMSecsSinceEpoch(last->ts);
            const QDate today = QDate::currentDate();
            if (dt.date() == today) {
                when = dt.toString(QStringLiteral("HH:mm"));
            } else if (dt.date() == today.addDays(-1)) {
                when = QStringLiteral("昨天");
            } else {
                when = dt.toString(QStringLiteral("MM-dd"));
            }
        }
    }

    item->setData(ConversationDelegate::PreviewRole, preview);
    item->setData(ConversationDelegate::TimeRole, when);
    item->setToolTip(conv.title + QLatin1Char('\n') + preview);
}

void MainWindow::refreshConversationList()
{
    const QString keep = m_currentConv;
    m_convList->clear();

    const QStringList ids = m_store->conversationIds();
    for (const QString &id : ids) {
        const Conversation *conv = m_store->conversation(id);
        if (!conv) continue;

        auto *item = new QListWidgetItem(m_convList);
        applyConversationItem(item, *conv);
        if (id == keep) m_convList->setCurrentItem(item);
    }
}

void MainWindow::onConversationAdded(const QString &id)
{
    if (m_plugins) {
        if (const Conversation *c = m_store->conversation(id)) {
            m_plugins->publish(QStringLiteral("ConvCreated"), conversationToEvent(*c));
        }
    }
    Q_UNUSED(id);
    refreshConversationList();
}

void MainWindow::onConversationUpdated(const QString &id)
{
    if (m_plugins) {
        if (const Conversation *c = m_store->conversation(id)) {
            m_plugins->publish(QStringLiteral("ConvUpdated"), conversationToEvent(*c));
        }
    }

    for (int i = 0; i < m_convList->count(); ++i) {
        QListWidgetItem *item = m_convList->item(i);
        if (item->data(Qt::UserRole).toString() != id) continue;

        const Conversation *conv = m_store->conversation(id);
        if (!conv) return;
        applyConversationItem(item, *conv);
        return;
    }
}

void MainWindow::onConversationClicked()
{
    QListWidgetItem *item = m_convList->currentItem();
    if (!item) return;

    const QString id = item->data(Qt::UserRole).toString();
    if (id.isEmpty()) return;

    selectConversation(id);
}

void MainWindow::selectConversation(const QString &id)
{
    for (int i = 0; i < m_convList->count(); ++i) {
        if (m_convList->item(i)->data(Qt::UserRole).toString() == id) {
            m_convList->setCurrentRow(i);
            break;
        }
    }

    m_currentConv = id;
    m_store->markRead(id);
    renderConversation(id);

    // 契约事件 ConvOpened（protocol/docs/plugin-api.md §2）：会话打开后通知订阅插件。
    if (m_plugins && m_store->conversation(id)) {
        QJsonObject payload;
        payload.insert(QStringLiteral("conversationId"), id);
        m_plugins->publish(QStringLiteral("ConvOpened"), payload);
    }
}

void MainWindow::onMemberClicked(QListWidgetItem *item)
{
    if (!item || !m_net->isReady()) return;

    const QString peerId = item->data(Qt::UserRole).toString();
    if (peerId.isEmpty() || peerId == m_net->userId()) return;

    const QString channel = m_store->ensureDmWith(m_net->userId(), peerId);
    refreshConversationList();
    selectConversation(channel);
}

void MainWindow::renderConversation(const QString &id)
{
    const Conversation *conv = m_store->conversation(id);
    if (!conv) return;

    m_titleLabel->setText(conv->dm ? QStringLiteral("%1（私聊）").arg(conv->title) : conv->title);
    m_subtitleLabel->setText(QStringLiteral("%1 条消息").arg(conv->messages.size()));

    m_chatModel->setMessages(conv->messages);
    m_chatView->scrollToBottom();
}

void MainWindow::onMessageAppended(const QString &channel, const Message &msg)
{
    if (m_plugins) {
        const QString senderName = msg.mine ? m_net->userName() : m_store->userName(msg.sender);
        m_plugins->publish(msg.mine ? QStringLiteral("ChatMessageOutbound")
                                    : QStringLiteral("ChatMessageInbound"),
                           messageToEvent(msg, channel, senderName));
    }

    const bool inBackground = !isVisible() || isMinimized();
    const bool otherConversation = (channel != m_currentConv);

    if (otherConversation || inBackground) {
        if (!msg.mine) notifyNewMessage(channel, msg);
        updateTrayUnread();
    }

    if (otherConversation) {
        onConversationUpdated(channel);
        return;
    }

    const Conversation *conv = m_store->conversation(channel);
    if (!conv) return;

    m_chatModel->setMessages(conv->messages);
    m_subtitleLabel->setText(QStringLiteral("%1 条消息").arg(conv->messages.size()));
    m_chatView->scrollToBottom();
}

// ---------------------------------------------------------------------------
// 发送
// ---------------------------------------------------------------------------

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        // 斜杠命令补全弹层打开时：上下选择、Tab 补全、命令名未输完时回车也补全、Esc 关闭
        if (m_commandPopup && m_commandPopup->isVisible()) {
            switch (ke->key()) {
            case Qt::Key_Down:
            case Qt::Key_Up: {
                const int n = m_commandPopup->count();
                if (n > 0) {
                    const int step = (ke->key() == Qt::Key_Down) ? 1 : -1;
                    m_commandPopup->setCurrentRow((m_commandPopup->currentRow() + step + n) % n);
                }
                return true;
            }
            case Qt::Key_Tab:
                completeCommandFromPopup();
                return true;
            case Qt::Key_Escape:
                m_commandPopup->hide();
                return true;
            case Qt::Key_Return:
            case Qt::Key_Enter:
                if (!(ke->modifiers() & Qt::ShiftModifier)
                    && m_input->toPlainText().indexOf(QLatin1Char(' ')) < 0) {
                    completeCommandFromPopup(); // 还在输命令名：先用当前选中项补全
                    return true;
                }
                break;
            default:
                break;
            }
        }
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) &&
            !(ke->modifiers() & Qt::ShiftModifier)) {
            sendCurrent();
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::onAttach()
{
    if (m_currentConv.isEmpty()) {
        setStatusText(QStringLiteral("请先选择一个会话"));
        return;
    }
    // 文件传输外移过渡（2026-12-21）：装了 TYChatFileTransfer 且已就绪 → 交给插件的 /file 命令
    // （插件自己弹文件框、HTTP 上传、HostFileSendAsMessage 发文件消息）；否则回退内置 FileClient。
    if (m_plugins) {
        const PluginInfo fi = m_plugins->findById(QStringLiteral("TYChatFileTransfer"));
        if (fi.valid) {
            const bool took = m_plugins->invokeCommand(
                fi.id, QStringLiteral("file"), QString(), m_currentConv,
                [this](bool ok, const QJsonObject &) {
                    if (!ok) setStatusText(QStringLiteral("文件传输插件未响应（可重试，或使用内置传输）"));
                });
            if (took) return;
        }
    }
    if (!m_files->isConfigured()) {
        QMessageBox::information(this, QStringLiteral("无法发送文件"),
                                 QStringLiteral("当前服务端没有启用文件传输功能。"));
        return;
    }

    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择要发送的文件"));
    if (path.isEmpty()) return;

    setStatusText(QStringLiteral("正在上传 %1 ...").arg(QFileInfo(path).fileName()));
    m_attachBtn->setEnabled(false);
    m_files->upload(path);
}

void MainWindow::onUploadProgress(qint64 sent, qint64 total)
{
    if (total <= 0) return;
    const int pct = int(sent * 100 / total);
    setStatusText(QStringLiteral("上传中 %1%  (%2 / %3)")
                      .arg(pct)
                      .arg(sent / 1024)
                      .arg(total / 1024));
    if (m_plugins) {
        QJsonObject p;
        p.insert(QStringLiteral("kind"), QStringLiteral("upload"));
        p.insert(QStringLiteral("sent"), double(sent));
        p.insert(QStringLiteral("total"), double(total));
        m_plugins->publish(QStringLiteral("FileProgress"), p);
    }
}

void MainWindow::onUploadFinished(const QJsonObject &meta)
{
    m_attachBtn->setEnabled(true);

    // 契约事件 FileUploaded：上传完成（代理上传与内置附件都算）
    if (m_plugins) {
        QJsonObject file;
        file.insert(QStringLiteral("name"), meta.value(QStringLiteral("name")).toString());
        file.insert(QStringLiteral("size"), meta.value(QStringLiteral("size")).toDouble());
        file.insert(QStringLiteral("sha256"), meta.value(QStringLiteral("sha256")).toString());
        QJsonObject payload;
        payload.insert(QStringLiteral("file"), file);
        m_plugins->publish(QStringLiteral("FileUploaded"), payload);
    }

    // 代理上传（HostFileUpload）：结果回给插件，不自动发消息
    if (m_fileUploadDone) {
        auto done = std::move(m_fileUploadDone);
        m_fileUploadDone = nullptr;
        QJsonObject r;
        r.insert(QStringLiteral("ok"), true);
        r.insert(QStringLiteral("meta"), meta);
        done(r);
        return;
    }

    if (m_currentConv.isEmpty()) {
        setStatusText(QStringLiteral("上传完成，但没有选中的会话"));
        return;
    }

    const QString id = m_net->sendFileMessage(m_currentConv, meta);
    if (id.isEmpty()) {
        setStatusText(QStringLiteral("发送失败：连接未就绪"));
        return;
    }

    setStatusText(QStringLiteral("已发送文件：%1").arg(meta.value(QStringLiteral("name")).toString()));
}

void MainWindow::onUploadFailed(const QString &error)
{
    m_attachBtn->setEnabled(true);
    setStatusText(QStringLiteral("上传失败：%1").arg(error));
    if (m_fileUploadDone) {
        auto done = std::move(m_fileUploadDone);
        m_fileUploadDone = nullptr;
        QJsonObject r;
        r.insert(QStringLiteral("ok"), false);
        r.insert(QStringLiteral("error"), error);
        done(r);
        return;
    }
    QMessageBox::warning(this, QStringLiteral("上传失败"), error);
}

void MainWindow::onChatViewDoubleClicked(const QModelIndex &index)
{
    if (!index.isValid()) return;
    if (!index.data(MessageModel::IsFileRole).toBool()) return;

    const QString fileId = index.data(MessageModel::FileIdRole).toString();
    const QString fileName = index.data(MessageModel::FileNameRole).toString();
    if (fileId.isEmpty()) return;

    const QString savePath = QFileDialog::getSaveFileName(this, QStringLiteral("保存文件"), fileName);
    if (savePath.isEmpty()) return;

    setStatusText(QStringLiteral("正在下载 %1 ...").arg(fileName));
    m_files->download(fileId, savePath);

    // 下载完成提示（一次性连接）
    connect(m_files, &FileClient::downloadFinished, this, [this](const QString &p) {
        setStatusText(QStringLiteral("已保存：%1").arg(p));
    }, Qt::SingleShotConnection);
    connect(m_files, &FileClient::downloadFailed, this, [this](const QString &e) {
        setStatusText(QStringLiteral("下载失败：%1").arg(e));
        QMessageBox::warning(this, QStringLiteral("下载失败"), e);
    }, Qt::SingleShotConnection);
}

void MainWindow::sendCurrent()
{
    if (m_currentConv.isEmpty()) {
        setStatusText(QStringLiteral("请先选择一个会话"));
        return;
    }

    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty()) return;

    // 斜杠命令：`/name args` 命中已注册命令 → 交插件处理；未命中则继续按普通消息发送（兼容旧管道拦截）
    if (text.startsWith(QLatin1Char('/')) && m_plugins) {
        const int sp = text.indexOf(QLatin1Char(' '));
        const QString name = (sp < 0 ? text.mid(1) : text.mid(1, sp - 1)).toLower();
        const QString args = sp < 0 ? QString() : text.mid(sp + 1).trimmed();
        for (const xpr::CommandInfo &c : m_plugins->commands()) {
            if (c.name.toLower() != name) continue;
            if (m_commandPopup) m_commandPopup->hide();
            setStatusText(QStringLiteral("正在执行命令 /%1 …").arg(c.name));
            const bool sent = m_plugins->invokeCommand(
                c.pluginId, c.name, args, m_currentConv,
                [this, raw = text](bool ok, const QJsonObject &result) {
                    if (!ok) {
                        setStatusText(QStringLiteral("命令执行失败：插件未就绪或超时"));
                        return;
                    }
                    const QString out = result.value(QStringLiteral("text")).toString();
                    if (!out.isEmpty()) {
                        sendTextNow(out); // 插件返回文本：当普通消息发送（仍走 Outbound 管道）
                        return;
                    }
                    if (result.value(QStringLiteral("handled")).toBool(false)) {
                        m_input->clear();
                        setStatusText(QStringLiteral("命令已执行"));
                        return;
                    }
                    // {} / {handled:false}：插件未处理，按普通消息发送原文本
                    sendTextNow(raw);
                });
            if (!sent) setStatusText(QStringLiteral("命令执行失败：插件未就绪"));
            return;
        }
    }

    sendTextNow(text);
}

void MainWindow::onChatClicked(const QModelIndex &index)
{
    if (!m_chatView || !m_chatModel || !index.isValid()) return;
    const int row = index.row();
    const Message msg = m_chatModel->messageAt(row);
    if (msg.id.isEmpty()) return;
    const QJsonObject card = msg.card;
    const QJsonArray actions = card.value(QStringLiteral("actions")).toArray();
    const QJsonObject form = card.value(QStringLiteral("form")).toObject();
    const QJsonArray formFields = form.value(QStringLiteral("fields")).toArray();
    // 卡片动作已处理状态（本地）：已完成的动作/已提交的表单不再出现在交互对话框与点击流中
    const QStringList doneActions = m_chatModel->cardDoneActions(row);
    const QString submitAction = form.value(QStringLiteral("submitAction")).toString(QStringLiteral("submit"));
    QJsonArray pendingActions;
    for (const QJsonValue &av : actions) {
        const QJsonObject ao = av.toObject();
        const QString aid = ao.value(QStringLiteral("id")).toString().trimmed();
        if (!aid.isEmpty() && !doneActions.contains(aid)) pendingActions.append(av);
    }
    const bool formPending = !formFields.isEmpty() && !doneActions.contains(submitAction);
    if (pendingActions.isEmpty() && !formPending) {
        // 折叠块：点击消息切换展开/收起（优先于链接预览）
        const QJsonObject fold = msg.decor.value(QStringLiteral("fold")).toObject();
        if (!fold.isEmpty()) {
            const int sb = m_chatView->verticalScrollBar() ? m_chatView->verticalScrollBar()->value() : 0;
            m_chatModel->toggleFold(index.row());
            m_chatView->doItemsLayout();
            if (m_chatView->verticalScrollBar()) m_chatView->verticalScrollBar()->setValue(sb);
            return;
        }
        // 链接预览：点开 http/https（其它协议一律忽略）
        const QJsonObject lp = msg.decor.value(QStringLiteral("linkPreview")).toObject();
        const QString urlStr = lp.value(QStringLiteral("url")).toString().trimmed();
        if (!urlStr.isEmpty()) {
            const QUrl url(urlStr);
            if (url.isValid() && (url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https"))) {
                QDesktopServices::openUrl(url);
            } else {
                setStatusText(QStringLiteral("已忽略不支持的链接（仅 http/https）"));
            }
        }
        return;
    }
    if (!m_plugins) {
        setStatusText(QStringLiteral("插件系统未启用（TYCHAT_XPR=0）"));
        return;
    }

    const QString pluginId = card.value(QStringLiteral("plugin")).toString();
    if (pluginId.isEmpty()) {
        setStatusText(QStringLiteral("卡片没有指定处理插件（card.plugin）"));
        return;
    }
    const QString title = card.value(QStringLiteral("title")).toString();

    QDialog *dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(title.isEmpty() ? QStringLiteral("卡片交互") : title);
    auto *root = new QVBoxLayout(dlg);
    const QString body = card.value(QStringLiteral("body")).toString();
    if (!body.isEmpty()) {
        auto *bl = new QLabel(body, dlg);
        bl->setWordWrap(true);
        root->addWidget(bl);
    }

    auto *formLayout = new QFormLayout();
    struct FieldCtl { QString name; QString type; QWidget *w; bool required; };
    QList<FieldCtl> fields;
    for (const QJsonValue &fv : formFields) {
        const QJsonObject fo = fv.toObject();
        const QString name = fo.value(QStringLiteral("name")).toString().trimmed();
        const QString type = fo.value(QStringLiteral("type")).toString();
        const QString label = fo.value(QStringLiteral("label")).toString();
        if (name.isEmpty()) continue;
        QWidget *w = nullptr;
        QString t = type;
        if (t == QLatin1String("textarea")) {
            auto *e = new QPlainTextEdit(dlg);
            e->setPlaceholderText(fo.value(QStringLiteral("placeholder")).toString());
            e->setFixedHeight(70);
            w = e;
        } else if (t == QLatin1String("checkbox")) {
            w = new QCheckBox(dlg);
        } else if (t == QLatin1String("select")) {
            auto *cb = new QComboBox(dlg);
            for (const QJsonValue &ov : fo.value(QStringLiteral("options")).toArray()) {
                const QJsonObject oo = ov.toObject();
                const QString val = oo.value(QStringLiteral("value")).toString();
                const QString ol = oo.value(QStringLiteral("label")).toString();
                cb->addItem(ol.isEmpty() ? val : ol, val);
            }
            w = cb;
        } else {
            auto *e = new QLineEdit(dlg);
            e->setPlaceholderText(fo.value(QStringLiteral("placeholder")).toString());
            w = e;
            t = QStringLiteral("text");
        }
        formLayout->addRow(label.isEmpty() ? name : label, w);
        fields.append({ name, t, w, fo.value(QStringLiteral("required")).toBool() });
    }
    if (!fields.isEmpty()) root->addLayout(formLayout);

    auto collect = [fields]() {
        QJsonObject values;
        for (const FieldCtl &f : fields) {
            if (f.type == QLatin1String("textarea"))
                values.insert(f.name, static_cast<QPlainTextEdit *>(f.w)->toPlainText());
            else if (f.type == QLatin1String("checkbox"))
                values.insert(f.name, static_cast<QCheckBox *>(f.w)->isChecked());
            else if (f.type == QLatin1String("select"))
                values.insert(f.name, static_cast<QComboBox *>(f.w)->currentData().toString());
            else
                values.insert(f.name, static_cast<QLineEdit *>(f.w)->text());
        }
        return values;
    };
    auto validate = [fields]() {
        for (const FieldCtl &f : fields) {
            if (!f.required) continue;
            bool empty = false;
            if (f.type == QLatin1String("textarea"))
                empty = static_cast<QPlainTextEdit *>(f.w)->toPlainText().trimmed().isEmpty();
            else if (f.type == QLatin1String("checkbox"))
                empty = !static_cast<QCheckBox *>(f.w)->isChecked();
            else if (f.type == QLatin1String("select"))
                empty = static_cast<QComboBox *>(f.w)->currentData().toString().isEmpty();
            else
                empty = static_cast<QLineEdit *>(f.w)->text().trimmed().isEmpty();
            if (empty) return false;
        }
        return true;
    };

    auto *btnRow = new QHBoxLayout();
    auto makeBtn = [&](const QString &label, const QString &actionId) {
        auto *b = new QPushButton(label.isEmpty() ? actionId : label, dlg);
        QPointer<QDialog> guard(dlg);
        connect(b, &QPushButton::clicked, this,
                [this, guard, pluginId, actionId, msg, collect, validate, row]() {
            if (!validate()) {
                setStatusText(QStringLiteral("请填写必填的表单字段"));
                return;
            }
            if (!m_plugins) return;
            const QJsonObject values = collect();
            m_plugins->invokeCardAction(pluginId, actionId, msg.id, m_currentConv, values,
                                        [this, guard, row, actionId](bool ok, const QJsonObject &res) {
                if (!ok) {
                    setStatusText(QStringLiteral("卡片动作失败：插件未运行或未响应"));
                    return;
                }
                if (m_chatModel) m_chatModel->markCardActionDone(row, actionId);
                const QString text = res.value(QStringLiteral("text")).toString();
                if (!text.isEmpty()) sendTextNow(text);
                if (guard) guard->accept();
            });
        });
        btnRow->addWidget(b);
    };
    for (const QJsonValue &av : pendingActions) {
        const QJsonObject ao = av.toObject();
        const QString aid = ao.value(QStringLiteral("id")).toString().trimmed();
        if (aid.isEmpty()) continue;
        makeBtn(ao.value(QStringLiteral("label")).toString(), aid);
    }
    if (formPending) {
        makeBtn(form.value(QStringLiteral("submitLabel")).toString(QStringLiteral("提交")), submitAction);
    }
    root->addLayout(btnRow);
    dlg->show();
}

void MainWindow::onChatContextMenu(const QPoint &pos)
{
    if (!m_chatView || !m_chatModel || !m_plugins) return;
    const QModelIndex idx = m_chatView->indexAt(pos);
    if (!idx.isValid()) return;
    const Message msg = m_chatModel->messageAt(idx.row());
    if (msg.id.isEmpty()) return;
    const QList<xpr::MessageActionInfo> actions = m_plugins->messageActions();
    if (actions.isEmpty()) return;

    QJsonObject mo;
    mo.insert(QStringLiteral("id"), msg.id);
    mo.insert(QStringLiteral("sender"), msg.sender);
    mo.insert(QStringLiteral("text"), msg.text);
    if (!msg.replyTo.isEmpty()) mo.insert(QStringLiteral("replyTo"), msg.replyTo);
    if (!msg.via.isEmpty()) mo.insert(QStringLiteral("via"), msg.via);
    mo.insert(QStringLiteral("seq"), double(msg.seq));
    mo.insert(QStringLiteral("ts"), double(msg.ts));

    QMenu menu(this);
    for (const xpr::MessageActionInfo &a : actions) {
        QAction *act = menu.addAction(a.title.isEmpty() ? a.id : a.title);
        const QString pluginId = a.pluginId;
        const QString actionId = a.id;
        connect(act, &QAction::triggered, this, [this, pluginId, actionId, mo]() {
            if (!m_plugins) return;
            m_plugins->invokeMessageAction(pluginId, actionId, mo, [this](bool ok, const QJsonObject &result) {
                if (!ok) return;
                const QString text = result.value(QStringLiteral("text")).toString();
                if (!text.isEmpty()) sendTextNow(text);
            });
        });
    }
    menu.exec(m_chatView->viewport()->mapToGlobal(pos));
}

void MainWindow::onComposeCard()
{
    if (m_currentConv.isEmpty()) {
        setStatusText(QStringLiteral("请先选择一个会话"));
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("发送卡片"));
    auto *lay = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout();
    auto *titleEdit = new QLineEdit(&dlg);
    titleEdit->setPlaceholderText(QStringLiteral("卡片标题（可选，≤120）"));
    titleEdit->setMaxLength(120);
    form->addRow(QStringLiteral("标题"), titleEdit);
    auto *textEdit = new QPlainTextEdit(&dlg);
    textEdit->setPlaceholderText(QStringLiteral("消息正文（≤4000）"));
    textEdit->setFixedHeight(70);
    form->addRow(QStringLiteral("正文"), textEdit);
    lay->addLayout(form);
    QList<QLineEdit *> labels;
    QList<QLineEdit *> values;
    auto *fieldBox = new QFormLayout();
    for (int i = 0; i < 3; ++i) {
        auto *row = new QHBoxLayout();
        auto *le = new QLineEdit(&dlg);
        le->setPlaceholderText(QStringLiteral("字段名"));
        le->setMaxLength(40);
        auto *ve = new QLineEdit(&dlg);
        ve->setPlaceholderText(QStringLiteral("字段值"));
        ve->setMaxLength(200);
        row->addWidget(le, 1);
        row->addWidget(ve, 2);
        fieldBox->addRow(QStringLiteral("字段 %1").arg(i + 1), row);
        labels.append(le);
        values.append(ve);
    }
    lay->addLayout(fieldBox);
    auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    btns->button(QDialogButtonBox::Ok)->setText(QStringLiteral("发送"));
    btns->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(btns);
    if (dlg.exec() != QDialog::Accepted) return;

    const QString title = titleEdit->text().trimmed().left(120);
    const QString text = textEdit->toPlainText().trimmed().left(4000);
    QJsonArray fields;
    for (int i = 0; i < labels.size(); ++i) {
        const QString l = labels.at(i)->text().trimmed().left(40);
        const QString v = values.at(i)->text().trimmed().left(200);
        if (l.isEmpty() && v.isEmpty()) continue;
        fields.append(QJsonObject{{QStringLiteral("label"), l}, {QStringLiteral("value"), v}});
    }
    if (title.isEmpty() && text.isEmpty() && fields.isEmpty()) {
        setStatusText(QStringLiteral("卡片为空：请填写标题、正文或至少一个字段"));
        return;
    }
    const bool isCard = !title.isEmpty() || !fields.isEmpty();
    QJsonObject card;
    if (!title.isEmpty()) card.insert(QStringLiteral("title"), title);
    if (!fields.isEmpty()) card.insert(QStringLiteral("fields"), fields);
    const QString msgText = text.isEmpty() ? (title.isEmpty() ? QStringLiteral("（卡片）") : title) : text;
    sendTextNow(msgText, isCard ? card : QJsonObject());
}

void MainWindow::sendTextNow(const QString &text, const QJsonObject &card)
{
    // 上一条还在插件管道里：明确提示（不再静默吞掉回车），避免乱序/重复发送
    if (m_plugins && m_pipelineSendPending) {
        setStatusText(QStringLiteral("上一条消息仍在插件处理中，请稍候…"));
        return;
    }

    const QString conv = m_currentConv;

    // outbound 管道（M4）：插件可以放行 / 丢弃 / 改写这条消息。
    // 预算是硬上限，到期一律放行——绝不因为插件卡住而发不出消息。
    auto deliver = [this, conv, text, card](const QString &finalText) {
        const QString id = m_net->sendMessage(conv, finalText, QString(), QString(), card);
        if (id.isEmpty()) {
            setStatusText(QStringLiteral("发送失败：连接未就绪"));
            return;
        }
        m_store->appendLocal(conv, id, finalText, m_net->userId(), QString(), QString(), card);
        m_input->clear();
    };

    if (!m_plugins) {
        deliver(text);
        return;
    }

    QJsonObject message;
    message.insert(QStringLiteral("conversationId"), conv);
    message.insert(QStringLiteral("text"), text);
    message.insert(QStringLiteral("senderId"), m_net->userId());

    m_pipelineSendPending = true;
    m_plugins->runPipeline(xpr::Pipeline::Stage::Outbound, message, 120,
                           [this, text, deliver](const QJsonObject &result) {
                               m_pipelineSendPending = false;

                               if (result.value(QStringLiteral("busy")).toBool()) {
                                   setStatusText(QStringLiteral("插件繁忙，消息未发送，请稍后重试"));
                                   return;
                               }

                               const QString action =
                                   result.value(QStringLiteral("action")).toString();

                               if (action == QLatin1String("drop")) {
                                   setStatusText(QStringLiteral("消息被插件拦截（%1）")
                                                     .arg(result.value(QStringLiteral("decidedBy"))
                                                              .toString()));
                                   return;
                               }

                               QString finalText =
                                   result.value(QStringLiteral("message"))
                                       .toObject()
                                       .value(QStringLiteral("text"))
                                       .toString();
                               if (finalText.isEmpty()) finalText = text;

                               deliver(finalText);
                           });
}

void MainWindow::updateCommandPopup()
{
    if (!m_commandPopup || !m_input) return;
    const QString t = m_input->toPlainText();
    if (!t.startsWith(QLatin1Char('/')) || !m_plugins) {
        m_commandPopup->hide();
        return;
    }
    const QString rest = t.mid(1);
    if (rest.contains(QLatin1Char(' ')) || rest.contains(QLatin1Char('\n'))) {
        m_commandPopup->hide();
        return;
    }
    const QString filter = rest.trimmed().toLower();

    m_commandPopup->clear();
    for (const xpr::CommandInfo &c : m_plugins->commands()) {
        if (!filter.isEmpty() && !c.name.toLower().startsWith(filter)) continue;
        QString label = QLatin1Char('/') + c.name;
        if (!c.argsHint.isEmpty()) label += QLatin1Char(' ') + c.argsHint;
        if (!c.description.isEmpty()) label += QStringLiteral("    — ") + c.description;
        auto *item = new QListWidgetItem(label, m_commandPopup);
        item->setData(Qt::UserRole, c.name);
        item->setToolTip(c.description);
    }
    if (m_commandPopup->count() == 0) {
        m_commandPopup->hide();
        return;
    }
    m_commandPopup->setCurrentRow(0);
    const QPoint base = m_input->mapTo(this, QPoint(0, 0));
    const int h = qMin(200, 28 * m_commandPopup->count() + 8);
    m_commandPopup->setGeometry(base.x(), qMax(0, base.y() - h - 4), m_input->width(), h);
    m_commandPopup->show();
    m_commandPopup->raise();
}

void MainWindow::completeCommandFromPopup()
{
    if (!m_commandPopup) return;
    QListWidgetItem *item = m_commandPopup->currentItem();
    if (!item) {
        m_commandPopup->hide();
        return;
    }
    const QString name = item->data(Qt::UserRole).toString();
    m_commandPopup->hide();
    if (name.isEmpty()) return;
    m_input->setPlainText(QLatin1Char('/') + name + QLatin1Char(' '));
    m_input->moveCursor(QTextCursor::End);
    m_input->setFocus();
}

// ---------------------------------------------------------------------------
// 状态
// ---------------------------------------------------------------------------

void MainWindow::onPresenceUpdated(const QJsonArray &users)
{
    m_lastPresence = users;
    refreshMemberList(users);

    if (m_plugins) {
        QJsonObject payload;
        payload.insert(QStringLiteral("users"), users);
        m_plugins->publish(QStringLiteral("PresenceChanged"), payload);
    }
}

void MainWindow::refreshMemberList(const QJsonArray &users)
{
    const QString selfId = m_net->userId();

    m_memberList->clear();
    int online = 0;

    for (const QJsonValue &v : users) {
        if (!v.isObject()) continue;
        const QJsonObject o = v.toObject();

        const QString id = o.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) continue;

        const QString name = o.value(QStringLiteral("name")).toString();
        const bool isOn = o.value(QStringLiteral("online")).toBool(true);
        if (isOn) ++online;

        QString label = name.isEmpty() ? id : name;
        if (id == selfId) label += QStringLiteral("（我）");

        auto *item = new QListWidgetItem(makeDot(isOn), label, m_memberList);
        item->setData(Qt::UserRole, id);
        item->setToolTip(id == selfId ? QStringLiteral("这是你自己")
                                      : QStringLiteral("点击打开与 %1 的私聊").arg(label));
    }

    m_subtitleLabel->setText(QStringLiteral("在线 %1 人").arg(online));
}

void MainWindow::setStatusText(const QString &text)
{
    m_statusLabel->setText(text);
}

} // namespace tychat
