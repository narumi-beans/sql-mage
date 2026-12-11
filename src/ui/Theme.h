#pragma once

#include "core/EnvLabel.h"

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QObject>

class QAction;
class QMenu;
class QWidget;

// SPEC §1. Colors live here and in qss/*.qss only.
struct ThemeTokens {
    QColor window, base, alt, panel, border, inputBorder, button, text, sub, gutter,
        highlight, highlightSoft, folder, danger, sqlKeyword, sqlString, sqlNumber,
        modified, modifiedText;  // edited-but-uncommitted cells
};

class QStyle;

class Theme : public QObject {
    Q_OBJECT
public:
    enum class Mode { Dark, Light };

    static Theme &instance();

    void apply(Mode mode);  // QSS + QPalette; persisted in QSettings
    void applySaved();
    void toggle() { apply(m_mode == Mode::Dark ? Mode::Light : Mode::Dark); }
    Mode mode() const { return m_mode; }
    const ThemeTokens &tokens() const;
    ChipColors chipColors(EnvLabel label) const;

    // Line icon from :/icons/<name>.svg. Re-colors itself on every paint from the
    // current tokens, so icons follow theme switches without any refresh wiring.
    // color: nullptr = text color; or a token pointer such as &ThemeTokens::folder.
    static QIcon icon(const QString &name, QColor ThemeTokens::*color = nullptr);
    // Colored DB tile icon for S2 (MySQL / PostgreSQL / SQLite).
    static QIcon dbTypeIcon(const QColor &background, int size = 40);

    // Fusion, with the icons the themes need.
    static QStyle *createStyle();

    static QFont monoFont(int pixelSize = 12);

    // Re-applies QSS for widgets whose dynamic properties changed.
    static void repolish(QWidget *widget);
    // A menu entry in the danger color (SPEC §6.3 / qss note).
    static QAction *addDangerAction(QMenu *menu, const QString &text);
    // Disabled heading row at the top of context menus.
    static void addMenuHeading(QMenu *menu, const QString &text);
    // Marks icon-only buttons for accessibility (SPEC §8).
    static void setIconButton(QWidget *button, const QString &iconName, const QString &tooltip);

signals:
    void changed(Mode mode);

private:
    Theme() = default;
    Mode m_mode = Mode::Dark;
};
