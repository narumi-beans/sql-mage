#pragma once

#include <QDialog>

// 使い方: what MAGE does and the keys that drive it, printed in the platform's own key names.
class HelpDialog : public QDialog {
    Q_OBJECT
public:
    explicit HelpDialog(QWidget *parent = nullptr);

    // The guide as HTML. Separate from the widget so it can be read without showing a dialog.
    static QString html();
};
