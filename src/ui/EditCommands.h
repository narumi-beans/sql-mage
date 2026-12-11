#pragma once

#include <QList>
#include <QMetaObject>
#include <functional>

class QAction;
class QObject;
class QWidget;

// 編集 menu commands act on whatever has the keyboard focus. The handler is the first widget,
// starting at the focus widget and walking up its parents (inside the same window), that is
//   1. a text field (QLineEdit, QPlainTextEdit, QTextEdit; also inside a combo or spin box),
//   2. a widget with an action registered through provide(), or
//   3. an object with an invokable slot named after the command: undo(), redo(), cut(), copy(),
//      paste(), selectAll(). It is enabled by an invokable `bool canUndo()` etc. when there is
//      one, and always otherwise.
// A text field answers every command, so an open cell editor inside a grid keeps its own undo.
namespace EditCommands {

enum class Op { Undo, Redo, Cut, Copy, Paste, SelectAll };

// Makes `action` what `widget` does for `op`. The menu owns the key, so `action` must not
// carry the same shortcut itself (two owners make Qt report "Ambiguous shortcut").
void provide(QWidget *widget, Op op, QAction *action);

bool canRun(QWidget *focus, Op op);
void run(QWidget *focus, Op op);

// Calls `changed` when canRun() for this focus widget may have changed (selection, undo stack,
// text). The caller drops the returned connections when the focus moves on.
QList<QMetaObject::Connection> watch(QWidget *focus, QObject *context, const std::function<void()> &changed);

}  // namespace EditCommands
