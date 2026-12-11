#pragma once

#include <QList>
#include <QString>
#include <QStringList>

class QCoreApplication;

// The UI strings in the source are Japanese. Every other language is a translation
// in i18n/mage_<code>.ts, compiled into the binary under :/i18n.
namespace Translations {

struct Language {
    QString code;        // "ja", "en", "zh_CN", ...
    QString nativeName;  // shown in the language picker, never translated
};

const QList<Language> &languages();

// The language to show: `setting` when it names a supported language, otherwise the first
// supported entry of `systemLanguages` (BCP 47 tags, most preferred first), otherwise English.
QString resolve(const QString &setting, const QStringList &systemLanguages);

// Installs the translators for AppSettings::language(). Call once, before any widget exists.
// Returns the language code in effect.
QString install(QCoreApplication *app);

}  // namespace Translations
