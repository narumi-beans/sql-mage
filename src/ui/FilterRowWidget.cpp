#include "ui/FilterRowWidget.h"

#include "ui_FilterRowWidget.h"

#include <QCoreApplication>
#include <QStandardItemModel>

namespace {

constexpr int TargetRole = Qt::UserRole;
constexpr int OpRole = Qt::UserRole + 1;

} // namespace

FilterRowWidget::FilterRowWidget(QWidget *parent) : QWidget(parent), ui(new Ui::FilterRowWidget)
{
    ui->setupUi(this);
    populateOperators();
    setColumns({});

    connect(ui->columnCombo, &QComboBox::currentIndexChanged, this, &FilterRowWidget::updateValueField);
    connect(ui->operatorCombo, &QComboBox::currentIndexChanged, this, &FilterRowWidget::updateValueField);
    connect(ui->valueEdit, &QLineEdit::returnPressed, this, &FilterRowWidget::applyRequested);
    connect(ui->applyButton, &QPushButton::clicked, this, &FilterRowWidget::applyRequested);
    connect(ui->removeButton, &QToolButton::clicked, this, &FilterRowWidget::removeRequested);
    connect(ui->addButton, &QToolButton::clicked, this, &FilterRowWidget::addRequested);
    updateValueField();
}

FilterRowWidget::~FilterRowWidget()
{
    delete ui;
}

void FilterRowWidget::populateOperators()
{
    auto *model = new QStandardItemModel(ui->operatorCombo);
    QString group;
    for (const FilterOpInfo &info : filterOps()) {
        if (group != QLatin1String(info.group)) {
            group = QLatin1String(info.group);
            auto *header = new QStandardItem(QCoreApplication::translate("Filter", info.group));
            QFont bold = header->font();
            bold.setBold(true);
            header->setFont(bold);
            header->setFlags(Qt::NoItemFlags);
            model->appendRow(header);
        }
        auto *item = new QStandardItem(QCoreApplication::translate("Filter", info.label));
        item->setData(int(info.op), OpRole);
        model->appendRow(item);
    }
    ui->operatorCombo->setModel(model);
    ui->operatorCombo->setCurrentIndex(ui->operatorCombo->findData(int(FilterOp::Eq), OpRole));
}

void FilterRowWidget::setColumns(const QStringList &columns)
{
    const FilterCondition before = condition();
    const QSignalBlocker blocker(ui->columnCombo);
    m_columns = columns;
    ui->columnCombo->clear();
    for (const QString &c : columns)
        ui->columnCombo->addItem(c, int(FilterTarget::Column));
    ui->columnCombo->insertSeparator(ui->columnCombo->count());
    ui->columnCombo->addItem(tr("任意の列"), int(FilterTarget::AnyColumn));
    ui->columnCombo->addItem(tr("SQL を直接入力"), int(FilterTarget::RawSql));

    int index = 0;
    if (before.target == FilterTarget::Column && columns.contains(before.column))
        index = int(columns.indexOf(before.column));
    else if (before.target != FilterTarget::Column && !m_columns.isEmpty())
        index = ui->columnCombo->findData(int(before.target), TargetRole);
    ui->columnCombo->setCurrentIndex(columns.isEmpty() ? ui->columnCombo->findData(int(FilterTarget::AnyColumn), TargetRole)
                                                       : index);
    updateValueField();
}

void FilterRowWidget::setColumn(const QString &column)
{
    const int i = int(m_columns.indexOf(column));
    if (i >= 0)
        ui->columnCombo->setCurrentIndex(i);
}

void FilterRowWidget::setCondition(const QString &column, FilterOp op, const QString &value)
{
    setColumn(column);
    ui->operatorCombo->setCurrentIndex(ui->operatorCombo->findData(int(op), OpRole));
    ui->valueEdit->setText(value);
}

void FilterRowWidget::focusFirstField()
{
    if (ui->valueEdit->isEnabled())
        ui->valueEdit->setFocus();
    else
        ui->columnCombo->setFocus();
}

FilterCondition FilterRowWidget::condition() const
{
    FilterCondition c;
    c.enabled = ui->enabledCheck->isChecked();
    const QVariant target = ui->columnCombo->currentData(TargetRole);
    c.target = target.isValid() ? FilterTarget(target.toInt()) : FilterTarget::Column;
    if (c.target == FilterTarget::Column)
        c.column = ui->columnCombo->currentText();
    const QVariant op = ui->operatorCombo->currentData(OpRole);
    c.op = op.isValid() ? FilterOp(op.toInt()) : FilterOp::Eq;
    c.value = ui->valueEdit->text();
    return c;
}

void FilterRowWidget::updateValueField()
{
    const FilterCondition c = condition();
    const bool raw = c.target == FilterTarget::RawSql;
    ui->operatorCombo->setEnabled(!raw);
    if (raw) {
        ui->valueEdit->setEnabled(true);
        ui->valueEdit->setPlaceholderText(tr("WHERE 句"));
        return;
    }
    const FilterArity arity = filterOpInfo(c.op).arity;
    ui->valueEdit->setEnabled(arity != FilterArity::None);
    switch (arity) {
    case FilterArity::List: ui->valueEdit->setPlaceholderText(tr("a, b, c")); break;
    case FilterArity::Range: ui->valueEdit->setPlaceholderText(tr("下限, 上限")); break;
    default: ui->valueEdit->setPlaceholderText(tr("値")); break;
    }
}
