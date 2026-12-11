#pragma once

#include <QDialog>
#include <QList>
#include <QString>
#include <QStringList>

class QPlainTextEdit;

// MAGE について.
class AboutDialog : public QDialog {
    Q_OBJECT
public:
    explicit AboutDialog(QWidget *parent = nullptr);
};

// ライセンス: the licences of everything a MAGE binary ships, from :/licenses/components.json.
class LicensesDialog : public QDialog {
    Q_OBJECT
public:
    struct Component {
        QString name;
        QString license;  // SPDX identifier
        QString note;
        QStringList files;
    };
    // The components shipped on this platform.
    static QList<Component> components();

    explicit LicensesDialog(QWidget *parent = nullptr);

private:
    void display(const Component &component);

    QPlainTextEdit *m_text;
};
