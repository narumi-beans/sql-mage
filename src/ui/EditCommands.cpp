#include "ui/EditCommands.h"

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <array>
#include <optional>

namespace EditCommands {

namespace {

struct OpInfo {
    Op op;
    const char *slot;
    const char *canSlot;
};

const std::array<OpInfo, 6> kOps = {{
    {Op::Undo, "undo", "canUndo"},
    {Op::Redo, "redo", "canRedo"},
    {Op::Cut, "cut", "canCut"},
    {Op::Copy, "copy", "canCopy"},
    {Op::Paste, "paste", "canPaste"},
    {Op::SelectAll, "selectAll", "canSelectAll"},
}};

const char *const kProvidedProperty = "mageEditCommand";

const OpInfo &info(Op op)
{
    return kOps[size_t(op)];
}

bool hasMethod(const QObject *object, const char *name)
{
    return object->metaObject()->indexOfMethod(QByteArray(name) + "()") >= 0;
}

bool clipboardHasText()
{
    return !QApplication::clipboard()->text().isEmpty();
}

bool lineEditCan(const QLineEdit *edit, Op op)
{
    const bool writable = !edit->isReadOnly();
    const bool visibleText = edit->echoMode() == QLineEdit::Normal;
    switch (op) {
    case Op::Undo: return writable && edit->isUndoAvailable();
    case Op::Redo: return writable && edit->isRedoAvailable();
    case Op::Cut: return writable && visibleText && edit->hasSelectedText();
    case Op::Copy: return visibleText && edit->hasSelectedText();
    case Op::Paste: return writable && clipboardHasText();
    case Op::SelectAll: return !edit->text().isEmpty();
    }
    return false;
}

// QPlainTextEdit and QTextEdit share this API without sharing a base class.
template <typename TextEdit>
bool textEditCan(const TextEdit *edit, Op op)
{
    const bool writable = !edit->isReadOnly();
    switch (op) {
    case Op::Undo: return writable && edit->document()->isUndoAvailable();
    case Op::Redo: return writable && edit->document()->isRedoAvailable();
    case Op::Cut: return writable && edit->textCursor().hasSelection();
    case Op::Copy: return edit->textCursor().hasSelection();
    case Op::Paste: return edit->canPaste();
    case Op::SelectAll: return !edit->document()->isEmpty();
    }
    return false;
}

QLineEdit *lineEditOf(QWidget *widget)
{
    if (auto *edit = qobject_cast<QLineEdit *>(widget))
        return edit;
    if (auto *combo = qobject_cast<QComboBox *>(widget))
        return combo->lineEdit();
    if (qobject_cast<QAbstractSpinBox *>(widget))
        return widget->findChild<QLineEdit *>();
    return nullptr;
}

struct Handler {
    bool enabled = false;
    std::function<void()> run;
};

std::optional<Handler> handlerAt(QWidget *widget, Op op)
{
    const auto invoke = [op](QObject *object) {
        return [object, op] { QMetaObject::invokeMethod(object, info(op).slot, Qt::DirectConnection); };
    };
    if (QLineEdit *edit = lineEditOf(widget))
        return Handler{lineEditCan(edit, op), invoke(edit)};
    if (auto *edit = qobject_cast<QPlainTextEdit *>(widget))
        return Handler{textEditCan(edit, op), invoke(edit)};
    if (auto *edit = qobject_cast<QTextEdit *>(widget))
        return Handler{textEditCan(edit, op), invoke(edit)};

    auto *view = qobject_cast<QAbstractItemView *>(widget);
    for (QAction *action : widget->actions()) {
        if (action->property(kProvidedProperty) != QVariant(int(op)))
            continue;
        const bool somethingSelected = !view || (view->selectionModel() && view->selectionModel()->hasSelection());
        return Handler{action->isEnabled() && somethingSelected, [action] { action->trigger(); }};
    }

    if (!hasMethod(widget, info(op).slot))
        return std::nullopt;
    bool enabled = true;
    if (hasMethod(widget, info(op).canSlot)) {
        QMetaObject::invokeMethod(widget, info(op).canSlot, Qt::DirectConnection, Q_RETURN_ARG(bool, enabled));
    } else if (view) {
        const auto mode = view->selectionMode();
        enabled = view->model() && view->model()->rowCount(view->rootIndex()) > 0
                  && mode != QAbstractItemView::NoSelection && mode != QAbstractItemView::SingleSelection;
    }
    return Handler{enabled, invoke(widget)};
}

std::optional<Handler> resolve(QWidget *focus, Op op)
{
    for (QWidget *w = focus; w; w = w->parentWidget()) {
        if (auto handler = handlerAt(w, op))
            return handler;
        if (w->isWindow())
            break;
    }
    return std::nullopt;
}

}  // namespace

void provide(QWidget *widget, Op op, QAction *action)
{
    action->setProperty(kProvidedProperty, int(op));
    if (!widget->actions().contains(action))
        widget->addAction(action);
}

bool canRun(QWidget *focus, Op op)
{
    const auto handler = resolve(focus, op);
    return handler && handler->enabled;
}

void run(QWidget *focus, Op op)
{
    const auto handler = resolve(focus, op);
    if (handler && handler->enabled)
        handler->run();
}

QList<QMetaObject::Connection> watch(QWidget *focus, QObject *context, const std::function<void()> &changed)
{
    QList<QMetaObject::Connection> connections;
    if (!focus)
        return connections;
    if (QLineEdit *edit = lineEditOf(focus)) {
        connections << QObject::connect(edit, &QLineEdit::textChanged, context, changed)
                    << QObject::connect(edit, &QLineEdit::selectionChanged, context, changed);
    } else if (auto *plain = qobject_cast<QPlainTextEdit *>(focus)) {
        connections << QObject::connect(plain, &QPlainTextEdit::undoAvailable, context, changed)
                    << QObject::connect(plain, &QPlainTextEdit::redoAvailable, context, changed)
                    << QObject::connect(plain, &QPlainTextEdit::copyAvailable, context, changed)
                    << QObject::connect(plain, &QPlainTextEdit::textChanged, context, changed);
    } else if (auto *rich = qobject_cast<QTextEdit *>(focus)) {
        connections << QObject::connect(rich, &QTextEdit::undoAvailable, context, changed)
                    << QObject::connect(rich, &QTextEdit::redoAvailable, context, changed)
                    << QObject::connect(rich, &QTextEdit::copyAvailable, context, changed)
                    << QObject::connect(rich, &QTextEdit::textChanged, context, changed);
    } else if (auto *view = qobject_cast<QAbstractItemView *>(focus)) {
        if (view->selectionModel())
            connections << QObject::connect(view->selectionModel(), &QItemSelectionModel::selectionChanged, context,
                                            changed);
        if (view->model())
            connections << QObject::connect(view->model(), &QAbstractItemModel::modelReset, context, changed)
                        << QObject::connect(view->model(), &QAbstractItemModel::rowsInserted, context, changed)
                        << QObject::connect(view->model(), &QAbstractItemModel::rowsRemoved, context, changed);
    }
    return connections;
}

}  // namespace EditCommands
