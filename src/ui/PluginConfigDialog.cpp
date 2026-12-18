#include "ui/PluginConfigDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

#include "xpr/SecretCrypto.h"

namespace tychat {

using xpr::ConfigField;

namespace {

QString configSettingsPath(const QString &pluginId, const QString &key)
{
    return QStringLiteral("plugins/%1/%2").arg(pluginId, key);
}

} // namespace

PluginConfigDialog::PluginConfigDialog(const QString &pluginId, const QString &pluginTitle,
                                       const QList<ConfigField> &fields, QWidget *parent)
    : QDialog(parent)
    , m_pluginId(pluginId)
{
    setWindowTitle(QStringLiteral("%1 · 设置").arg(pluginTitle));
    setMinimumWidth(420);

    auto *root = new QVBoxLayout(this);
    auto *form = new QFormLayout();
    root->addLayout(form);

    QSettings s;
    for (const ConfigField &f : fields) {
        const QString path = configSettingsPath(pluginId, f.key);
        const bool hasValue = s.contains(path);
        QVariant preferred;
        if (hasValue) preferred = s.value(path);
        else if (f.hasDefault) preferred = f.defaultValue.toVariant();

        QString secretPlain;
        if (f.secret && hasValue) {
            const QString raw = preferred.toString();
            if (xpr::isProtectedSecret(raw)) {
                QString err;
                secretPlain = xpr::unprotectSecret(raw, &err);
            } else {
                secretPlain = raw; // 兼容旧版明文
            }
        }

        QWidget *editor = nullptr;
        if (f.type == QLatin1String("text")) {
            auto *te = new QPlainTextEdit();
            te->setMaximumHeight(96);
            te->setPlainText(f.secret ? secretPlain : preferred.toString());
            editor = te;
        } else if (f.type == QLatin1String("int")) {
            auto *sb = new QSpinBox();
            sb->setRange(-1000000000, 1000000000);
            sb->setValue(preferred.toInt());
            editor = sb;
        } else if (f.type == QLatin1String("bool")) {
            auto *cb = new QCheckBox();
            cb->setChecked(preferred.toBool());
            editor = cb;
        } else if (f.type == QLatin1String("enum")) {
            auto *combo = new QComboBox();
            combo->addItems(f.options);
            const int idx = combo->findText(preferred.toString());
            if (idx >= 0) combo->setCurrentIndex(idx);
            editor = combo;
        } else {
            auto *le = new QLineEdit();
            if (f.secret) {
                le->setEchoMode(QLineEdit::Password);
                le->setText(secretPlain);
            } else {
                le->setText(preferred.toString());
            }
            editor = le;
        }
        editor->setToolTip(f.description);
        auto *label = new QLabel(f.title);
        label->setToolTip(f.description);
        form->addRow(label, editor);
        m_rows.append(Row{ f, editor });
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("保存"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (save()) accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

bool PluginConfigDialog::save()
{
    QSettings s;
    for (const Row &r : m_rows) {
        QVariant v;
        if (r.field.type == QLatin1String("text")) {
            v = static_cast<QPlainTextEdit *>(r.editor)->toPlainText();
        } else if (r.field.type == QLatin1String("int")) {
            v = static_cast<QSpinBox *>(r.editor)->value();
        } else if (r.field.type == QLatin1String("bool")) {
            v = static_cast<QCheckBox *>(r.editor)->isChecked();
        } else if (r.field.type == QLatin1String("enum")) {
            v = static_cast<QComboBox *>(r.editor)->currentText();
        } else {
            v = static_cast<QLineEdit *>(r.editor)->text();
        }
        if (r.field.secret) {
            QString err;
            const QString enc = xpr::protectSecret(v.toString(), &err);
            if (!err.isEmpty() || enc.isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("保存配置失败"),
                                     QStringLiteral("加密字段「%1」失败：%2").arg(r.field.title, err));
                return false;
            }
            v = enc;
        }
        s.setValue(configSettingsPath(m_pluginId, r.field.key), v);
    }
    s.sync();
    return true;
}

} // namespace tychat
