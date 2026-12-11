#include "ui/HelpDialog.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QKeySequence>
#include <QTextBrowser>
#include <QVBoxLayout>

namespace {

QString key(const QKeySequence &sequence)
{
    return sequence.toString(QKeySequence::NativeText).toHtmlEscaped();
}

QString key(QKeyCombination combination)
{
    return key(QKeySequence(combination));
}

// The Control key on every platform; Qt reports it as Meta on macOS, where Cmd+Space is the system's.
QKeyCombination controlKey(Qt::Key k)
{
#ifdef Q_OS_MACOS
    return Qt::META | k;
#else
    return Qt::CTRL | k;
#endif
}

struct Row {
    QString keys;
    QString what;
};

QString section(const QString &title, const QString &intro, const QList<Row> &rows)
{
    QString out = QStringLiteral("<h3>%1</h3>").arg(title.toHtmlEscaped());
    if (!intro.isEmpty())
        out += QStringLiteral("<p>%1</p>").arg(intro.toHtmlEscaped());
    if (rows.isEmpty())
        return out;
    out += QStringLiteral("<table cellspacing='0' cellpadding='3'>");
    for (const Row &row : rows)
        out += QStringLiteral("<tr><td><b>%1</b>&nbsp;&nbsp;</td><td>%2</td></tr>")
                   .arg(row.keys, row.what.toHtmlEscaped());
    return out + QStringLiteral("</table>");
}

}  // namespace

QString HelpDialog::html()
{
    QString out;
    out += section(QCoreApplication::translate("HelpDialog", "はじめに"),
                   QCoreApplication::translate("HelpDialog",
                                               "MAGE は MySQL・MariaDB・PostgreSQL・SQL Server・SQLite をつなぐクライアントです。"
                                               "接続一覧で接続先を登録し、開いたウィンドウで SQL を書いて実行します。"),
                   {{key(QKeySequence::New), QCoreApplication::translate("HelpDialog", "新規接続を登録する")},
                    {key(Qt::CTRL | Qt::Key_K), QCoreApplication::translate("HelpDialog", "接続中のデータベースを選んで開く")}});
    out += section(QCoreApplication::translate("HelpDialog", "SQL を書く・実行する"), {},
                   {{key(Qt::CTRL | Qt::Key_Return), QCoreApplication::translate("HelpDialog", "カーソル位置の文を実行する")},
                    {key(Qt::CTRL | Qt::SHIFT | Qt::Key_Return), QCoreApplication::translate("HelpDialog", "エディタの文をすべて実行する")},
                    {key(controlKey(Qt::Key_Space)), QCoreApplication::translate("HelpDialog", "テーブル名・列名・キーワードを補完する")},
                    {key(Qt::CTRL | Qt::Key_F), QCoreApplication::translate("HelpDialog", "エディタ内を検索する")},
                    {key(QKeySequence::AddTab), QCoreApplication::translate("HelpDialog", "新しいクエリタブを開く")}});
    out += section(QCoreApplication::translate("HelpDialog", "探す・見る"), {},
                   {{key(Qt::CTRL | Qt::Key_P), QCoreApplication::translate("HelpDialog", "テーブルや保存済みクエリをすばやく開く（クイックオープン）")},
                    {QCoreApplication::translate("HelpDialog", "ツール メニュー").toHtmlEscaped(),
                     QCoreApplication::translate("HelpDialog", "データベース内の検索、プロセス一覧")},
                    {key(QKeySequence(Qt::Key_F2)), QCoreApplication::translate("HelpDialog", "左ペインで選んだ項目の名前を変更する")}});
    out += section(QCoreApplication::translate("HelpDialog", "見た目と設定"),
                   QCoreApplication::translate("HelpDialog",
                                               "テーマ（ライト／ダーク）は 表示 メニューで切り替えます。"
                                               "設定では、フッターに Narumi ちゃんを表示するかどうかも選べます。"
                                               "フッターでは、時間帯や SQL の結果に合わせて Narumi ちゃんがいろいろな動きをします。"),
                   {{key(QKeySequence::Preferences), QCoreApplication::translate("HelpDialog", "設定を開く")}});
    return out;
}

HelpDialog::HelpDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("使い方"));
    resize(560, 560);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 12);
    layout->setSpacing(10);

    auto *text = new QTextBrowser(this);
    text->setObjectName(QStringLiteral("helpText"));
    text->setOpenLinks(false);
    text->setHtml(html());
    layout->addWidget(text);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}
