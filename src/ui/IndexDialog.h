#pragma once

#include "core/TableStructure.h"

#include <QDialog>

class QComboBox;
class QDialogButtonBox;
class QLineEdit;
class QTableWidget;

// Adds or changes one index: name, kind and the ordered key columns with optional prefix
// lengths. The result is staged by the caller; nothing here touches the server.
class IndexDialog : public QDialog {
    Q_OBJECT
public:
    // columns: the table's columns after the staged edits. takenNames: the other indexes.
    IndexDialog(const IndexDef &index, const QStringList &columns, const QStringList &takenNames,
                QWidget *parent = nullptr);

    IndexDef index() const;

private:
    void moveRow(int delta);
    void updateState();

    IndexDef m_initial;
    QStringList m_takenNames;
    bool m_nameEdited = false;
    QLineEdit *m_name;
    QComboBox *m_kind;
    QTableWidget *m_columns;
    QDialogButtonBox *m_buttons;
};
