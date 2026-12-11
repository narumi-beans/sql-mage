#pragma once

#include <QDialog>
#include <QStringList>

class QLineEdit;
class QListWidget;
class QTextBrowser;

// 使い方: the user guide. A topic list on the left, the topic on the right, and a search box that narrows
// the list to the topics containing every word typed. Shortcuts are printed in the platform's own key names.
class HelpDialog : public QDialog {
    Q_OBJECT
public:
    explicit HelpDialog(QWidget *parent = nullptr);

    // The guide without the widget, so it can be read (and tested) on its own.
    static QStringList topicTitles();
    static QString topicHtml(int index);

private:
    void filter(const QString &query);

    QLineEdit *m_search;
    QListWidget *m_topics;
    QTextBrowser *m_text;
    QStringList m_haystack;
};
