#include "ui/Translations.h"

#include "core/AppSettings.h"

#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QTranslator>

namespace Translations {

const QList<Language> &languages()
{
    static const QList<Language> list{
        {QStringLiteral("ja"), QStringLiteral("日本語")},
        {QStringLiteral("en"), QStringLiteral("English")},
        {QStringLiteral("zh_CN"), QStringLiteral("简体中文")},
        {QStringLiteral("es"), QStringLiteral("Español")},
        {QStringLiteral("ko"), QStringLiteral("한국어")},
        {QStringLiteral("pt_BR"), QStringLiteral("Português (Brasil)")},
    };
    return list;
}

QString resolve(const QString &setting, const QStringList &systemLanguages)
{
    for (const Language &l : languages()) {
        if (l.code == setting)
            return setting;
    }
    for (const QString &tag : systemLanguages) {
        const QLocale locale(tag);
        switch (locale.language()) {
        case QLocale::Japanese: return QStringLiteral("ja");
        case QLocale::English: return QStringLiteral("en");
        case QLocale::Spanish: return QStringLiteral("es");
        case QLocale::Korean: return QStringLiteral("ko");
        case QLocale::Portuguese: return QStringLiteral("pt_BR");
        case QLocale::Chinese:
            // Traditional Chinese readers get English rather than Simplified.
            if (locale.script() == QLocale::SimplifiedHanScript)
                return QStringLiteral("zh_CN");
            break;
        default: break;
        }
    }
    return QStringLiteral("en");
}

QString install(QCoreApplication *app)
{
    const QString code = resolve(AppSettings::language(), QLocale::system().uiLanguages());
    const QLocale locale(code);
    QLocale::setDefault(locale);

    // Standard dialog buttons (Close, Cancel, ...) come from Qt's own catalogue.
    auto *qtTranslator = new QTranslator(app);
    if (qtTranslator->load(locale, QStringLiteral("qtbase"), QStringLiteral("_"),
                           QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        app->installTranslator(qtTranslator);

    if (code != QLatin1String("ja")) {
        auto *translator = new QTranslator(app);
        if (translator->load(QStringLiteral(":/i18n/mage_%1.qm").arg(code)))
            app->installTranslator(translator);
    }
    return code;
}

}  // namespace Translations
