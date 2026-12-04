#include "ui/MainWindow.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <QNetworkProxyFactory>
#include <QSettings>
#include <QTranslator>

namespace {

/// The app ships no translations, so Qt would print "%n host(s)" as
/// "2 host(s)". This resolves the "(s)" for English, for every tr() call.
class EnglishPlurals : public QTranslator
{
public:
    QString translate(const char *, const char *source, const char *, int n) const override
    {
        QString text = QString::fromUtf8(source);
        if (n < 0 || !text.contains(QLatin1String("(s)")))
            return {};
        return text.replace(QLatin1String("(s)"), n == 1 ? QString() : QStringLiteral("s"));
    }
};

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("nixos-manager"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("nixos.org"));
    QCoreApplication::setApplicationName(QStringLiteral("nixos-manager"));
    QCoreApplication::setApplicationVersion(QStringLiteral(NIXOS_MANAGER_VERSION));
    QGuiApplication::setDesktopFileName(QStringLiteral("org.nixos.manager"));

    EnglishPlurals plurals;
    QCoreApplication::installTranslator(&plurals);

    // Honour http_proxy / https_proxy and the desktop's proxy settings, so
    // package search works on networks that require one.
    QNetworkProxyFactory::setUseSystemConfiguration(true);

    // The JR-IT palette, typography and widget style. Everything built after
    // this point picks it up automatically.
    const QString themeSetting
        = QSettings().value(QStringLiteral("appearance/theme"), QStringLiteral("system"))
              .toString();
    nixm::Theme::apply(&app,
        themeSetting == QLatin1String("dark")    ? nixm::Theme::Dark
            : themeSetting == QLatin1String("light") ? nixm::Theme::Light
                                                     : nixm::Theme::System);
    QApplication::setWindowIcon(nixm::Theme::logo());

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Browse, edit and rebuild NixOS configurations."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("config"),
        QStringLiteral("Directory holding flake.nix or configuration.nix "
                       "(defaults to $NIXOS_MANAGER_CONFIG, then /etc/nixos)."));
    parser.process(app);

    const QStringList positional = parser.positionalArguments();

    nixm::MainWindow window;
    window.resize(1280, 860);
    window.show();
    window.openInitialProject(positional.isEmpty() ? QString() : positional.first());

    return app.exec();
}
