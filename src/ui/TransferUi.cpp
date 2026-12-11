#include "ui/TransferUi.h"

#include "core/AppSettings.h"
#include "db/DbSession.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QStandardPaths>

namespace TransferUi {

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(TransferUi)
};

struct FormatInfo {
    FileFormat format;
    const char *name;
    const char *suffix;
    const char *filter;
};

constexpr FormatInfo kFormats[] = {
    {FileFormat::Csv, "CSV", ".csv", "CSV (*.csv)"},
    {FileFormat::Json, "JSON", ".json", "JSON (*.json)"},
    {FileFormat::Sql, "SQL", ".sql", "SQL (*.sql)"},
};

const FormatInfo &info(FileFormat format)
{
    for (const FormatInfo &f : kFormats)
        if (f.format == format)
            return f;
    return kFormats[0];
}

constexpr int kProgressSteps = 1000;

} // namespace

QString formatName(FileFormat format)
{
    return QLatin1String(info(format).name);
}

QString formatSuffix(FileFormat format)
{
    return QLatin1String(info(format).suffix);
}

FileFormat formatFor(const QString &path, const QString &selectedFilter, const QList<FileFormat> &formats)
{
    for (FileFormat f : formats)
        if (path.endsWith(QLatin1String(info(f).suffix), Qt::CaseInsensitive))
            return f;
    for (FileFormat f : formats)
        if (selectedFilter == QLatin1String(info(f).filter))
            return f;
    return formats.first();
}

std::optional<SaveTarget> askSaveFile(QWidget *parent, const QString &title, const QString &baseName,
                                      const QList<FileFormat> &formats)
{
    QStringList filters;
    for (FileFormat f : formats)
        filters << QLatin1String(info(f).filter);
    QString selected;
    const QString path = QFileDialog::getSaveFileName(parent, title, baseName + formatSuffix(formats.first()),
                                                      filters.join(QLatin1String(";;")), &selected);
    if (path.isEmpty())
        return std::nullopt;
    return SaveTarget{path, formatFor(path, selected, formats)};
}

namespace {

FileFormat fileFormat(RowFormat format)
{
    return format == RowFormat::Json ? FileFormat::Json : format == RowFormat::Insert ? FileFormat::Sql : FileFormat::Csv;
}

QComboBox *choice(QDialog *dialog, const char *name, const QList<QPair<QString, QVariant>> &items, const QVariant &current)
{
    auto *combo = new QComboBox(dialog);
    combo->setObjectName(QLatin1String(name));
    for (const auto &item : items)
        combo->addItem(item.first, item.second);
    combo->setCurrentIndex(qMax(0, combo->findData(current)));
    return combo;
}

} // namespace

std::optional<ExportRequest> askExport(QWidget *parent, const QString &title, const QString &baseName,
                                       const QStringList &columns, const TableRef &table, bool sqlIsDump)
{
    const ExportOptions saved = AppSettings::exportOptions();
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("exportDialog"));
    dialog.setWindowTitle(title);
    auto *form = new QFormLayout(&dialog);

    auto *path = new QLineEdit(&dialog);
    path->setObjectName(QStringLiteral("exportPath"));
    path->setMinimumWidth(360);
    auto *browse = new QPushButton(Text::tr("参照…"), &dialog);
    browse->setObjectName(QStringLiteral("exportBrowse"));
    auto *pathRow = new QHBoxLayout;
    pathRow->addWidget(path, 1);
    pathRow->addWidget(browse);
    form->addRow(Text::tr("ファイル"), pathRow);

    const RowFormat lastFormat = AppSettings::exportFormat();
    auto *format = choice(&dialog, "exportFormat",
                          {{formatName(FileFormat::Csv), int(RowFormat::Csv)},
                           {formatName(FileFormat::Json), int(RowFormat::Json)},
                           {formatName(FileFormat::Sql), int(RowFormat::Insert)}},
                          int(lastFormat));
    form->addRow(Text::tr("形式"), format);

    QListWidget *list = nullptr;
    if (!columns.isEmpty()) {
        list = new QListWidget(&dialog);
        list->setObjectName(QStringLiteral("exportColumns"));
        list->setMaximumHeight(130);
        for (const QString &c : columns) {
            auto *item = new QListWidgetItem(c, list);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Checked);
        }
        form->addRow(Text::tr("列の選択"), list);
    }

    auto *delimiter = choice(&dialog, "exportDelimiter",
                             {{Text::tr("カンマ"), QStringLiteral(",")}, {Text::tr("タブ"), QStringLiteral("\t")},
                              {Text::tr("セミコロン"), QStringLiteral(";")}, {Text::tr("パイプ"), QStringLiteral("|")}},
                             QString(saved.delimiter));
    auto *quote = choice(&dialog, "exportQuote",
                         {{Text::tr("ダブル"), QStringLiteral("\"")}, {Text::tr("シングル"), QStringLiteral("'")},
                          {Text::tr("なし"), QString()}},
                         saved.quote.isNull() ? QString() : QString(saved.quote));
    auto *header = new QCheckBox(Text::tr("ヘッダー行を含める"), &dialog);
    header->setObjectName(QStringLiteral("exportHeader"));
    header->setChecked(saved.header);
    auto *nullText = choice(&dialog, "exportNull",
                            {{QStringLiteral("NULL"), int(ExportOptions::NullText::Keyword)},
                             {Text::tr("空欄"), int(ExportOptions::NullText::Empty)},
                             {QStringLiteral("\\N"), int(ExportOptions::NullText::Backslash)}},
                            int(saved.nullText));
    auto *newline = choice(&dialog, "exportNewline", {{QStringLiteral("LF"), false}, {QStringLiteral("CRLF"), true}}, saved.crlf);
    auto *encoding = choice(&dialog, "exportEncoding", {{QStringLiteral("UTF-8"), false}, {QStringLiteral("UTF-8 BOM"), true}},
                            saved.bom);
    form->addRow(Text::tr("区切り文字"), delimiter);
    form->addRow(Text::tr("引用符"), quote);
    form->addRow(QString(), header);
    form->addRow(Text::tr("NULL の表現"), nullText);
    form->addRow(Text::tr("改行"), newline);
    form->addRow(Text::tr("文字コード"), encoding);

    auto *dumpNote = new QLabel(Text::tr("テーブル全体のダンプです。インポート時に同名のテーブルがあれば DROP TABLE IF EXISTS で"
                                         "削除してから作り直します。"),
                                &dialog);
    dumpNote->setObjectName(QStringLiteral("exportDumpNote"));
    dumpNote->setWordWrap(true);
    dumpNote->setProperty("role", "empty");
    form->addRow(dumpNote);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(Text::tr("エクスポート"));
    buttons->button(QDialogButtonBox::Cancel)->setText(Text::tr("キャンセル"));
    form->addRow(buttons);

    const auto currentFormat = [&] { return RowFormat(format->currentData().toInt()); };
    const auto checkedColumns = [&] {
        QStringList checked;
        for (int i = 0; list && i < list->count(); ++i)
            if (list->item(i)->checkState() == Qt::Checked)
                checked << list->item(i)->text();
        return checked;
    };
    const auto refresh = [&] {
        const RowFormat f = currentFormat();
        const bool dump = sqlIsDump && f == RowFormat::Insert;
        for (QWidget *w : {static_cast<QWidget *>(delimiter), static_cast<QWidget *>(quote), static_cast<QWidget *>(header),
                           static_cast<QWidget *>(nullText)})
            w->setEnabled(f == RowFormat::Csv);
        dumpNote->setVisible(dump);
        newline->setEnabled(!dump);
        encoding->setEnabled(!dump);
        if (list)
            list->setEnabled(!dump);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!path->text().trimmed().isEmpty() && (dump || !list || !checkedColumns().isEmpty()));
    };
    QString previousSuffix = formatSuffix(fileFormat(lastFormat));
    path->setText(QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(baseName + previousSuffix));
    QObject::connect(format, &QComboBox::currentIndexChanged, &dialog, [&] {
        const QString suffix = formatSuffix(fileFormat(currentFormat()));
        if (path->text().endsWith(previousSuffix, Qt::CaseInsensitive))
            path->setText(path->text().chopped(previousSuffix.size()) + suffix);
        previousSuffix = suffix;
        refresh();
    });
    QObject::connect(path, &QLineEdit::textChanged, &dialog, refresh);
    if (list)
        QObject::connect(list, &QListWidget::itemChanged, &dialog, refresh);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        const FileFormat f = fileFormat(currentFormat());
        const QString chosen = QFileDialog::getSaveFileName(&dialog, title, path->text(), QLatin1String(info(f).filter));
        if (!chosen.isEmpty())
            path->setText(chosen);
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (QFileInfo::exists(path->text())
            && QMessageBox::question(&dialog, title, Text::tr("%1 は既にあります。上書きしますか？").arg(path->text()),
                                     QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        dialog.accept();
    });
    refresh();
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;

    ExportRequest request;
    request.path = path->text().trimmed();
    request.format = currentFormat();
    ExportOptions &o = request.options;
    o.delimiter = delimiter->currentData().toString().front();
    const QString quoteText = quote->currentData().toString();
    o.quote = quoteText.isEmpty() ? QChar() : quoteText.front();
    o.header = header->isChecked();
    o.nullText = ExportOptions::NullText(nullText->currentData().toInt());
    o.crlf = newline->currentData().toBool();
    o.bom = encoding->currentData().toBool();
    AppSettings::setExportFormat(request.format);
    AppSettings::setExportOptions(o);
    if (list && checkedColumns().size() < columns.size())
        o.columns = checkedColumns();
    o.table = table;
    return request;
}

void notify(QWidget *parent, bool failure, const QString &title, const QString &text)
{
    auto *box = new QMessageBox(failure ? QMessageBox::Warning : QMessageBox::Information, title, text, QMessageBox::Ok, parent);
    box->setObjectName(QStringLiteral("transferResultBox"));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

void track(QWidget *parent, const QString &title, const QString &failureTitle, DbTask *task,
           std::function<void()> succeeded)
{
    auto *dialog = new QProgressDialog(parent);
    dialog->setObjectName(QStringLiteral("transferProgressDialog"));
    dialog->setWindowTitle(title);
    dialog->setLabelText(title);
    dialog->setCancelButtonText(Text::tr("キャンセル"));
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setMinimumDuration(400);
    dialog->setAutoClose(false);
    dialog->setAutoReset(false);
    dialog->setRange(0, 0);
    dialog->setValue(0);

    QObject::connect(task, &DbTask::progress, dialog, [dialog](qint64 done, qint64 total, const QString &detail) {
        if (total > 0) {
            dialog->setRange(0, kProgressSteps);
            dialog->setValue(int(qBound(qint64(0), done * kProgressSteps / total, qint64(kProgressSteps))));
        } else {
            dialog->setRange(0, 0);
        }
        dialog->setLabelText(detail);
    });
    QObject::connect(dialog, &QProgressDialog::canceled, task, &DbTask::cancel);
    const QPointer<QWidget> owner(parent);
    QObject::connect(task, &DbTask::finished, dialog,
                     [dialog, task, owner, failureTitle, succeeded = std::move(succeeded)](const QString &error) {
                         const bool cancelled = task->isCancelled();
                         dialog->hide();
                         dialog->deleteLater();
                         if (cancelled)
                             return;
                         if (!error.isEmpty())
                             notify(owner, true, failureTitle, error);
                         else if (succeeded)
                             succeeded();
                     });
}

} // namespace TransferUi
