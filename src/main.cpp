#include "db/SshTunnel.h"
#include "ui/Launcher.h"
#include "ui/Theme.h"
#include "ui/Translations.h"

#include <QApplication>
#include <QIcon>
#include <QSslSocket>
#include <cstdio>
#include <cstring>

int main(int argc, char *argv[])
{
    // ssh re-executes this binary as its askpass helper (see SshTunnel).
    if (SshTunnel::askpassMain())
        return 0;

    if (argc > 1 && (!std::strcmp(argv[1], "--version") || !std::strcmp(argv[1], "-v"))) {
        std::puts("MAGE " MAGE_VERSION);
        return 0;
    }

    QApplication app(argc, argv);
#ifdef Q_OS_WIN
    // The OpenSSL DLLs that FreeTDS loads sit next to MAGE.exe, and Qt prefers OpenSSL when it finds
    // one. Qt keeps using Windows' own TLS, as it did before SQL Server support.
    QSslSocket::setActiveBackend(QStringLiteral("schannel"));
#endif
    QApplication::setApplicationName(QStringLiteral("MAGE"));
    QApplication::setOrganizationName(QStringLiteral("MAGE"));
    QApplication::setApplicationVersion(QStringLiteral(MAGE_VERSION));
    // Wayland compositors match a window to its desktop file, and so to its icon, by this id.
    QGuiApplication::setDesktopFileName(QStringLiteral(MAGE_APP_ID));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/app/icon.png")));
    QApplication::setStyle(Theme::createStyle());

#ifdef Q_OS_MACOS
    // The menu bar stays when the last window closes, as on every Mac application.
    QApplication::setQuitOnLastWindowClosed(false);
#endif

    const QString language = Translations::install(&app);
    // Packaging checks use this to see that the Qt catalogue of the chosen language was found.
    if (app.arguments().contains(QStringLiteral("--print-language"))) {
        std::printf("%s %s\n", qPrintable(language),
                    qPrintable(QCoreApplication::translate("QPlatformTheme", "Cancel")));
        return 0;
    }

    Theme::instance().applySaved();

    Launcher launcher;
    launcher.show();
    return app.exec();
}
