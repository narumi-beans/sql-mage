#include "ui/RightPane.h"

#include "core/RowFormat.h"
#include "core/SqlDialect.h"
#include "ui/Theme.h"
#include "ui/WorkspaceContext.h"
#include "ui_MainWindow.h"

#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QVBoxLayout>

RightPane::RightPane(Ui::MainWindow *ui, WorkspaceContext *ctx, QObject *parent) : QObject(parent), ui(ui), m_ctx(ctx)
{
    auto selectTab = [ui](bool details) {
        ui->detailsTabButton->setChecked(details);
        ui->assistantTabButton->setChecked(!details);
        ui->rightStack->setCurrentWidget(details ? ui->detailsPage : ui->assistantPage);
    };
    connect(ui->detailsTabButton, &QToolButton::clicked, this, [selectTab] { selectTab(true); });
    connect(ui->assistantTabButton, &QToolButton::clicked, this, [selectTab] { selectTab(false); });
    // The assistant has no backend yet (SPEC §9-6): only the details page is offered.
    ui->detailsTabButton->hide();
    ui->assistantTabButton->hide();
    selectTab(true);

    ui->detailSearchEdit->addAction(Theme::icon("search"), QLineEdit::LeadingPosition);
    ui->detailSearchEdit->setClearButtonEnabled(true);
    connect(ui->detailSearchEdit, &QLineEdit::textChanged, this, &RightPane::applySearch);
    ui->detailSettingsButton->hide();  // SPEC leaves its behaviour undecided

    m_transcript = new QPlainTextEdit(ui->assistantPage);
    m_transcript->setObjectName(QStringLiteral("assistantTranscript"));
    m_transcript->setReadOnly(true);
    m_transcript->setVisible(false);
    ui->assistantLayout->insertWidget(ui->assistantLayout->indexOf(ui->assistantInput), m_transcript, 1);
    connect(ui->assistantSendButton, &QPushButton::clicked, this, &RightPane::sendQuestion);

    connect(m_ctx, &WorkspaceContext::tableShown, this, [this](const QString &database, const QString &table) {
        m_database = database;
        m_table = table;
        m_rowSelected = false;
        if (table.isEmpty())
            showEmpty();
        else
            showTableInfo(table);
    });
    connect(m_ctx, &WorkspaceContext::tableDataChanged, this, [this](const QString &table) {
        if (table == m_table && !m_rowSelected)
            showTableInfo(table);
    });
    connect(m_ctx, &WorkspaceContext::rowSelected, this, &RightPane::showRow);
    connect(m_ctx, &WorkspaceContext::selectionCleared, this, [this] {
        const bool wasRow = m_rowSelected;
        m_rowSelected = false;
        if (m_table.isEmpty())
            showEmpty();
        else if (wasRow || m_fields.isEmpty())
            showTableInfo(m_table);
    });

    showEmpty();
}

void RightPane::showDetailsTab()
{
    ui->detailsTabButton->click();
}

void RightPane::clearForm()
{
    QLayout *layout = ui->detailFormLayout;
    for (int i = layout->count() - 1; i >= 0; --i) {
        if (layout->itemAt(i)->widget() == ui->noRowLabel)
            continue;
        QLayoutItem *item = layout->takeAt(i);
        delete item->widget();
        delete item;
    }
    m_fields.clear();
}

void RightPane::addField(const QString &name, const QVariant &value, const QString &placeholder)
{
    auto *field = new QWidget(ui->detailForm);
    auto *layout = new QVBoxLayout(field);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(3);
    auto *label = new QLabel(name, field);
    label->setProperty("role", "hint");
    layout->addWidget(label);

    const bool isNull = !value.isValid() || value.isNull();
    const QString text = isNull ? QString() : RowFormatter::displayText(value);
    if (text.contains('\n')) {
        auto *edit = new QPlainTextEdit(field);
        edit->setReadOnly(true);
        edit->setProperty("mono", true);
        edit->setFont(Theme::monoFont(12));
        edit->setPlainText(text);
        edit->setMaximumHeight(80);
        label->setBuddy(edit);
        layout->addWidget(edit);
    } else {
        auto *edit = new QLineEdit(text, field);
        edit->setReadOnly(true);
        edit->setFont(Theme::monoFont(12));
        edit->setPlaceholderText(isNull ? QStringLiteral("NULL") : placeholder);
        edit->setCursorPosition(0);
        edit->setAccessibleName(name);
        label->setBuddy(edit);
        layout->addWidget(edit);
    }
    ui->detailFormLayout->addWidget(field);
    m_fields.append({name, field});
}

void RightPane::showRow(const QStringList &columns, const Row &values)
{
    m_rowSelected = true;
    ++m_infoRequest;
    clearForm();
    ui->noRowLabel->hide();
    for (int i = 0; i < columns.size(); ++i)
        addField(columns.at(i), values.value(i));
    ui->detailFormLayout->addStretch(1);
    applySearch();
}

void RightPane::showTableInfo(const QString &table)
{
    const quint64 id = ++m_infoRequest;
    const QString sql = SqlDialect::tableSummary(m_ctx->dbType(), m_database, table);
    m_ctx->session()->exec(
        sql, this,
        [this, id](const QueryResult &r) {
            if (id != m_infoRequest || m_rowSelected)
                return;
            if (!r.ok() || r.rows.isEmpty()) {
                showEmpty();
                return;
            }
            const Row &row = r.rows.first();
            const QLocale locale(QLocale::English);
            auto size = [&](qint64 bytes) {
                static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
                double value = double(bytes);
                int unit = 0;
                while (value >= 1024 && unit < 4) {
                    value /= 1024;
                    ++unit;
                }
                return QStringLiteral("%1 %2").arg(locale.toString(value, 'f', unit == 0 || value >= 10 ? 0 : 1),
                                                   QLatin1String(units[unit]));
            };
            // A type that does not know a figure reports NULL, shown as "-".
            const auto known = [&row](int i) { return !row.value(i).isNull(); };
            const qint64 data = row.value(0).toLongLong();
            const qint64 index = row.value(1).toLongLong();
            const QString unknown = QStringLiteral("-");
            clearForm();
            ui->noRowLabel->hide();
            addField(QStringLiteral("data_size"), known(0) ? size(data) : unknown);
            addField(QStringLiteral("index_size"), known(1) ? size(index) : unknown);
            addField(QStringLiteral("total_size"), known(0) && known(1) ? size(data + index) : unknown);
            addField(QStringLiteral("rows"), known(2) ? locale.toString(row.value(2).toLongLong()) : unknown);
            const QString comment = row.value(3).toString();
            addField(QStringLiteral("comment"), comment, tr("（なし）"));
            ui->detailFormLayout->addStretch(1);
            applySearch();
        },
        false);
}

void RightPane::showEmpty()
{
    ++m_infoRequest;
    clearForm();
    ui->noRowLabel->show();
}

void RightPane::applySearch()
{
    const QString needle = ui->detailSearchEdit->text().trimmed();
    for (const auto &field : std::as_const(m_fields))
        field.second->setVisible(needle.isEmpty() || field.first.contains(needle, Qt::CaseInsensitive));
}

void RightPane::sendQuestion()
{
    const QString question = ui->assistantInput->toPlainText().trimmed();
    if (question.isEmpty())
        return;
    ui->assistantIntroLabel->hide();
    m_transcript->show();
    m_transcript->appendPlainText(tr("あなた: %1").arg(question));
    m_transcript->appendPlainText(tr("アシスタント: %1\n").arg(tr("アシスタントの接続先はまだ決まっていません（SPEC §9-6）。")));
    ui->assistantInput->clear();
}
