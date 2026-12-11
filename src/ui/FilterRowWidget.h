#pragma once

#include "core/Filter.h"

#include <QWidget>

namespace Ui { class FilterRowWidget; }

// One condition row of the filter bar (SPEC §6.6).
class FilterRowWidget : public QWidget {
    Q_OBJECT
public:
    explicit FilterRowWidget(QWidget *parent = nullptr);
    ~FilterRowWidget() override;

    FilterCondition condition() const;
    // Keeps the current column when it still exists.
    void setColumns(const QStringList &columns);
    QStringList columns() const { return m_columns; }
    void setColumn(const QString &column);
    void setCondition(const QString &column, FilterOp op, const QString &value);
    void focusFirstField();

signals:
    void applyRequested();
    void removeRequested();
    void addRequested();

private:
    void populateOperators();
    void updateValueField();

    Ui::FilterRowWidget *ui;
    QStringList m_columns;
};
