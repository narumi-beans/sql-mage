#pragma once

#include <QDialog>
#include <functional>

class ConnectionStore;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTabWidget;

// 設定. Every value is applied as soon as it changes; there is nothing to confirm or cancel.
class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    struct Hooks {
        // AppSettings::language() as it was when the application started.
        QString startupLanguage;
        // Why the application cannot restart right now; empty when it can.
        std::function<QString()> restartBlocker;
        std::function<void()> restart;
    };

    SettingsDialog(ConnectionStore *store, Hooks hooks, QWidget *parent = nullptr);

private:
    void updateRestartRow();
    void showEditorSettings();
    void moveSecrets(int index);

    ConnectionStore *m_store;
    Hooks m_hooks;
    QComboBox *m_language;
    QLabel *m_restartHint;
    QPushButton *m_restart;
    QComboBox *m_theme;
    QSpinBox *m_rowLimit;
    QDoubleSpinBox *m_fontSize;
    QCheckBox *m_wrap;
    QCheckBox *m_whitespace;
    QCheckBox *m_highlight;
    QComboBox *m_indent;
    QComboBox *m_secrets;
};
