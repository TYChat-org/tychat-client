#pragma once

#include <QJsonArray>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QMainWindow>
#include <QSet>

#include <functional>

#include "core/NetClient.h"
#include "core/PluginManager.h"
#include "core/FileClient.h"

class QListWidget;
class QListWidgetItem;
class QListView;
class QPlainTextEdit;
class QLabel;
class QPushButton;
class QSystemTrayIcon;
class QMenu;
class QMenuBar;
class QTabWidget;

namespace tychat {

class MessageBubbleDelegate;
class MessageModel;
class SessionStore;
class PanelRendererRegistry;
struct Message;
struct Conversation;

/**
 * 主窗口：左会话列表 / 中消息气泡 / 右成员列表。
 */
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    /** 开发者模式（P1 §3.4）：直接加载 dev 插件目录 + RPC 追踪开关（应在 show 之前调用） */
    void setPluginDevOptions(const QStringList &devDirs, bool trace);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void openLogin();
    void onReady();
    void onAuthFailed(int code, const QString &message);
    void onStateChanged(NetClient::State state);
    void onServerError(int code, const QString &message);
    void onConversationAdded(const QString &id);
    void onConversationUpdated(const QString &id);
    void onMessageAppended(const QString &channel, const tychat::Message &msg);
    void onPresenceUpdated(const QJsonArray &users);
    void onConversationClicked();
    void onMemberClicked(QListWidgetItem *item);
    void sendCurrent();
    void onAttach();
    void onUploadProgress(qint64 sent, qint64 total);
    void onUploadFinished(const QJsonObject &meta);
    void onUploadFailed(const QString &error);
    void onChatViewDoubleClicked(const QModelIndex &index);

private:
    void buildUi();
    void wireSignals();
    void setupTray();
    void setupConnectionMenu();
    void setupPluginMenu();
    void refreshPluginMenu();
    /** 刷新输入框工具条（ChatComposerToolbar 槽位：插件的菜单项贡献渲染为原生按钮） */
    void refreshComposerToolbar();
    /** 主题菜单（默认跟随系统 + 插件 contributes.themes） */
    void setupThemeMenu();
    void refreshThemeMenu();
    void runPluginMenuAction(const tychat::PluginInfo &plugin, const tychat::PluginMenuItem &item);
    void showPluginStatus(const tychat::PluginInfo &plugin);
    void setupPluginPanels();
    /** 右侧当前可见的插件面板若尚未拉取（HostPanelPull），则发一次请求 */
    void pullVisiblePluginPanel();
    /** 斜杠命令补全：按输入框内容刷新/显示/隐藏弹层 */
    void updateCommandPopup();
    /** 用弹层当前选中项补全输入框为 "/name " */
    void completeCommandFromPopup();
    /** 把 text 当普通消息发送（Outbound 管道 → 发送 → 本地回显） */
    void sendTextNow(const QString &text, const QJsonObject &card = QJsonObject());
    /** 普通用户发送只读卡片：弹出卡片编辑对话框 → sendTextNow(text, card) */
    void onComposeCard();
    /** 消息列表右键菜单：插件消息动作（contributes.messageActions → HostMessageAction） */
    void onChatContextMenu(const QPoint &pos);
    /** 点击消息：带 card.actions / card.form 时弹出卡片交互对话框（按钮 + 表单） */
    void onChatClicked(const QModelIndex &index);
    void updateTrayUnread();
    void notifyNewMessage(const QString &channel, const tychat::Message &msg);
    void refreshConversationList();
    /** 把会话的标题/预览/时间/未读写进列表项（供 ConversationDelegate 绘制） */
    void applyConversationItem(QListWidgetItem *item, const tychat::Conversation &conv);
    void selectConversation(const QString &id);
    void renderConversation(const QString &id);
    void refreshMemberList(const QJsonArray &users);
    void setStatusText(const QString &text);

    NetClient *m_net = nullptr;
    SessionStore *m_store = nullptr;
    PluginManager *m_plugins = nullptr;
    PanelRendererRegistry *m_renderers = nullptr;
    FileClient *m_files = nullptr;
    /** HostFileUpload 代理上传等待者（空表示当前上传来自内置附件按钮） */
    std::function<void(const QJsonObject &)> m_fileUploadDone;
    /** HostFileDownload 代理下载等待者 */
    std::function<void(const QJsonObject &)> m_fileDownloadDone;
    QMenu *m_connectMenu = nullptr;
    QMenu *m_serviceMenu = nullptr;
    QMenu *m_themeMenu = nullptr;
    /** 插件贡献的独立顶级菜单（标题 → 菜单），刷新时整组重建 */
    QList<QMenu *> m_pluginTopMenus;
    QPushButton *m_cardBtn = nullptr;
    QPushButton *m_attachBtn = nullptr;
    QTabWidget *m_rightTabs = nullptr;
    /** 已向插件发过 HostPanelPull 的面板：key = pluginId + "/" + panelId */
    QSet<QString> m_pulledPanels;
    QListWidget *m_memberList = nullptr;

    QListWidget *m_convList = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_subtitleLabel = nullptr;
    QListView *m_chatView = nullptr;
    QWidget *m_composerToolbar = nullptr;
    QHBoxLayout *m_composerToolbarLayout = nullptr;
    MessageModel *m_chatModel = nullptr;
    MessageBubbleDelegate *m_bubbleDelegate = nullptr;
    QPlainTextEdit *m_input = nullptr;
    /** 斜杠命令补全弹层（无焦点，位于输入框上方） */
    QListWidget *m_commandPopup = nullptr;

    /** 有一条消息正等在 outbound 插件管道里（防止重复回车重复发送） */
    bool m_pipelineSendPending = false;
    QPushButton *m_sendBtn = nullptr;
    QLabel *m_statusLabel = nullptr;

    QString m_currentConv;
    QJsonArray m_lastPresence;

    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_trayMenu = nullptr;
    /** 最近一条托盘通知对应的会话：点通知时直接跳到它 */
    QString m_pendingJumpConv;
    qint64 m_lastNotifyAt = 0;
};

} // namespace tychat
