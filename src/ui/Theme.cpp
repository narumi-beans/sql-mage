#include "ui/Theme.h"

#include "core/AppSettings.h"

#include <QAbstractButton>
#include <QApplication>
#include <QFile>
#include <QFontDatabase>
#include <QIconEngine>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmapCache>
#include <QProxyStyle>
#include <QStyle>
#include <QSvgRenderer>
#include <QWidgetAction>

namespace {

// Fusion draws the question mark of QMessageBox in a dark blue that vanishes on the dark theme.
class MageStyle : public QProxyStyle {
public:
    MageStyle() : QProxyStyle(QStringLiteral("Fusion")) {}

    QIcon standardIcon(StandardPixmap which, const QStyleOption *option, const QWidget *widget) const override
    {
        if (which != SP_MessageBoxQuestion)
            return QProxyStyle::standardIcon(which, option, widget);
        const int size = 64;
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::instance().tokens().highlight);
        p.drawEllipse(QRectF(2, 2, size - 4, size - 4));
        p.setPen(Qt::white);
        QFont font = p.font();
        font.setPixelSize(40);
        font.setBold(true);
        p.setFont(font);
        p.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, QStringLiteral("?"));
        return QIcon(pm);
    }
};

const ThemeTokens kDark{
    "#232629", "#1b1e20", "#202326", "#2a2e32", "#3b4045", "#4b5157", "#31363b", "#e6e6e6", "#a9adb2",
    "#7d8287", "#3d7ac7", "#25374d", "#d9a441", "#ff8a82", "#7fb2f0", "#e0a96d", "#b8d68f",
    "#b8540f", "#ffffff",
};
const ThemeTokens kLight{
    "#efefef", "#ffffff", "#f6f6f6", "#f3f3f3", "#c4c4c4", "#a8a8a8", "#f7f7f7", "#1f1f1f", "#5a5a5a",
    "#767676", "#2f6fb7", "#e3edf9", "#b07d12", "#b3261e", "#1f5fb3", "#9a4d00", "#2f7a1f",
    "#ffb366", "#4a1d00",
};

class ThemedSvgEngine : public QIconEngine {
public:
    ThemedSvgEngine(QString name, QColor ThemeTokens::*color) : m_name(std::move(name)), m_color(color) {}

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        const ThemeTokens &t = Theme::instance().tokens();
        QColor color = m_color ? t.*m_color : t.text;
        if (mode == QIcon::Disabled)
            color = t.gutter;
        else if (mode == QIcon::Selected)
            color = Qt::white;
        QByteArray svg = source();
        svg.replace("currentColor", color.name().toLatin1());
        svg.replace("WINDOWCOLOR", t.window.name().toLatin1());
        QSvgRenderer renderer(svg);
        renderer.render(painter, rect);
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override
    {
        const QSize px = size * scale;
        const QString key = QStringLiteral("mage-icon:%1:%2x%3:%4:%5:%6")
                                .arg(m_name).arg(px.width()).arg(px.height()).arg(int(mode))
                                .arg(int(Theme::instance().mode())).arg(quintptr(m_color ? 1 : 0));
        QPixmap pm;
        if (!QPixmapCache::find(key, &pm)) {
            pm = QPixmap(px);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            paint(&p, QRect(QPoint(), px), mode, state);
            p.end();
            QPixmapCache::insert(key, pm);
        }
        pm.setDevicePixelRatio(scale);
        return pm;
    }

    QIconEngine *clone() const override { return new ThemedSvgEngine(m_name, m_color); }

private:
    QByteArray source() const
    {
        QFile f(QStringLiteral(":/icons/%1.svg").arg(m_name));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    QString m_name;
    QColor ThemeTokens::*m_color;
};

} // namespace

Theme &Theme::instance()
{
    static Theme theme;
    return theme;
}

const ThemeTokens &Theme::tokens() const
{
    return m_mode == Mode::Dark ? kDark : kLight;
}

ChipColors Theme::chipColors(EnvLabel label) const
{
    const EnvLabelInfo &info = envLabelInfo(label);
    return m_mode == Mode::Dark ? info.dark : info.light;
}

void Theme::applySaved()
{
    apply(AppSettings::darkTheme() ? Mode::Dark : Mode::Light);
}

QStyle *Theme::createStyle()
{
    return new MageStyle;
}

void Theme::apply(Mode mode)
{
    m_mode = mode;
    AppSettings::setDarkTheme(mode == Mode::Dark);
    QPixmapCache::clear();

    const ThemeTokens &t = tokens();
    QPalette p;
    p.setColor(QPalette::Window, t.window);
    p.setColor(QPalette::WindowText, t.text);
    p.setColor(QPalette::Base, t.base);
    p.setColor(QPalette::AlternateBase, t.alt);
    p.setColor(QPalette::Text, t.text);
    p.setColor(QPalette::Button, t.button);
    p.setColor(QPalette::ButtonText, t.text);
    p.setColor(QPalette::Highlight, t.highlight);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::PlaceholderText, t.sub);
    p.setColor(QPalette::ToolTipBase, t.panel);
    p.setColor(QPalette::ToolTipText, t.text);
    p.setColor(QPalette::Mid, t.border);
    p.setColor(QPalette::Disabled, QPalette::Text, t.gutter);
    p.setColor(QPalette::Disabled, QPalette::WindowText, t.gutter);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, t.gutter);
    qApp->setPalette(p);

    QFile f(mode == Mode::Dark ? QStringLiteral(":/qss/dark.qss") : QStringLiteral(":/qss/light.qss"));
    if (f.open(QIODevice::ReadOnly))
        qApp->setStyleSheet(QString::fromUtf8(f.readAll()));
    emit changed(mode);
}

QIcon Theme::icon(const QString &name, QColor ThemeTokens::*color)
{
    return QIcon(new ThemedSvgEngine(name, color));
}

QIcon Theme::dbTypeIcon(const QColor &background, int size)
{
    QPixmap pm(size * 2, size * 2);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(background);
    p.drawRoundedRect(QRectF(0, 0, pm.width(), pm.height()), pm.width() * 0.22, pm.width() * 0.22);
    QFile f(QStringLiteral(":/icons/database.svg"));
    f.open(QIODevice::ReadOnly);
    QByteArray svg = f.readAll();
    svg.replace("currentColor", "#ffffff");
    svg.replace("stroke-width=\"1.3\"", "stroke-width=\"1.5\"");
    QSvgRenderer renderer(svg);
    const qreal inset = pm.width() * 0.2;
    renderer.render(&p, QRectF(inset, inset, pm.width() - 2 * inset, pm.height() - 2 * inset));
    p.end();
    pm.setDevicePixelRatio(2.0);
    return QIcon(pm);
}

QFont Theme::monoFont(int pixelSize)
{
    QFont f = QFontDatabase::families().contains(QStringLiteral("JetBrains Mono"))
                  ? QFont(QStringLiteral("JetBrains Mono"))
                  : QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPixelSize(pixelSize);
    return f;
}

void Theme::repolish(QWidget *widget)
{
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

QAction *Theme::addDangerAction(QMenu *menu, const QString &text)
{
    // QSS cannot target individual QActions, so the danger color is applied
    // through a QWidgetAction whose label follows the theme.
    auto *action = new QWidgetAction(menu);
    auto *label = new QLabel(text);
    label->setObjectName(QStringLiteral("dangerMenuItem"));
    auto restyle = [label] {
        label->setStyleSheet(QStringLiteral("QLabel { color: %1; padding: 5px 24px 5px 10px; background: transparent;"
                                            " border-radius: 3px; font-size: 12px; }"
                                            "QLabel:hover { background: %2; color: #ffffff; }")
                                 .arg(Theme::instance().tokens().danger.name(),
                                      Theme::instance().tokens().highlight.name()));
    };
    restyle();
    label->setAttribute(Qt::WA_Hover);
    action->setDefaultWidget(label);
    action->setText(text);
    QObject::connect(&Theme::instance(), &Theme::changed, label, restyle);
    menu->addAction(action);
    // QWidgetAction does not trigger on click by itself.
    struct ClickFilter : QObject {
        QWidgetAction *action;
        QMenu *menu;
        ClickFilter(QWidgetAction *a, QMenu *m) : QObject(a), action(a), menu(m) {}
        bool eventFilter(QObject *, QEvent *e) override
        {
            if (e->type() == QEvent::MouseButtonRelease) {
                menu->close();
                action->trigger();
                return true;
            }
            return false;
        }
    };
    label->installEventFilter(new ClickFilter(action, menu));
    return action;
}

void Theme::addMenuHeading(QMenu *menu, const QString &text)
{
    QAction *heading = menu->addAction(text);
    heading->setEnabled(false);
}

void Theme::setIconButton(QWidget *button, const QString &iconName, const QString &tooltip)
{
    if (auto *b = qobject_cast<QAbstractButton *>(button))
        b->setIcon(icon(iconName));
    button->setToolTip(tooltip);
    button->setAccessibleName(tooltip);
}
