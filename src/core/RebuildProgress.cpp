#include "RebuildProgress.h"

#include <QObject>
#include <QRegularExpression>

namespace nixm {
namespace {

/// "/nix/store/<32-char hash>-firefox-133.0.drv" → "firefox-133.0".
QString storeName(const QString &path)
{
    QString name = path.section(QLatin1Char('/'), -1);
    const int dash = name.indexOf(QLatin1Char('-'));
    if (dash == 32)
        name = name.mid(dash + 1);
    if (name.endsWith(QLatin1String(".drv")))
        name.chop(4);
    return name;
}

} // namespace

void RebuildProgress::reset()
{
    *this = RebuildProgress();
}

bool RebuildProgress::feed(const QString &chunk)
{
    m_partial += chunk;
    bool changed = false;
    for (;;) {
        const int nl = m_partial.indexOf(QRegularExpression(QStringLiteral("[\r\n]")));
        if (nl < 0)
            break;
        const QString line = m_partial.left(nl);
        m_partial.remove(0, nl + 1);
        if (handleLine(line))
            changed = true;
    }
    return changed;
}

bool RebuildProgress::handleLine(const QString &rawLine)
{
    static const QRegularExpression ansi(QStringLiteral("\x1B\\[[0-9;?]*[A-Za-z]"));
    QString line = rawLine;
    line.remove(ansi);
    line = line.trimmed();
    if (line.isEmpty())
        return false;

    // The plan. "would be" comes from dry runs, which build nothing.
    static const QRegularExpression plan(QStringLiteral(
        "^(?:these (\\d+)|this) (derivations?|paths?) will be (built|fetched)"));
    const auto planMatch = plan.match(line);
    if (planMatch.hasMatch()) {
        const int n = planMatch.captured(1).isEmpty() ? 1 : planMatch.captured(1).toInt();
        if (planMatch.captured(3) == QLatin1String("built"))
            m_buildTotal += n;
        else
            m_fetchTotal += n;
        m_phase = Building;
        return true;
    }

    static const QRegularExpression building(QStringLiteral("^building '([^']+)'"));
    const auto buildMatch = building.match(line);
    if (buildMatch.hasMatch()) {
        ++m_built;
        m_current = storeName(buildMatch.captured(1));
        m_phase = Building;
        return true;
    }

    static const QRegularExpression copying(QStringLiteral("^copying path '([^']+)'"));
    const auto copyMatch = copying.match(line);
    if (copyMatch.hasMatch()) {
        ++m_fetched;
        m_current = storeName(copyMatch.captured(1));
        m_phase = Building;
        return true;
    }

    if (line.startsWith(QLatin1String("activating the configuration"))
        || line.startsWith(QLatin1String("updating GRUB"))
        || line.startsWith(QLatin1String("installing the boot loader"))) {
        m_phase = Activating;
        m_current.clear();
        return true;
    }

    if (line.startsWith(QLatin1String("Done. The new configuration is"))) {
        m_phase = Finished;
        m_current.clear();
        return true;
    }
    return false;
}

int RebuildProgress::percent() const
{
    switch (m_phase) {
    case Evaluating:
        return -1;
    case Building: {
        const int total = m_buildTotal + m_fetchTotal;
        if (total <= 0)
            return -1;
        // The item that just started is not done yet, hence the -1. Building
        // fills the first 90 %; activation and the bootloader take the rest.
        const int done = qBound(0, m_built + m_fetched - 1, total);
        return 90 * done / total;
    }
    case Activating:
        return 95;
    case Finished:
        return 100;
    }
    return -1;
}

QString RebuildProgress::description() const
{
    switch (m_phase) {
    case Evaluating:
        return QObject::tr("Evaluating the configuration…");
    case Building: {
        QStringList parts;
        if (m_fetchTotal > 0)
            parts << QObject::tr("downloading %1 of %2").arg(qMin(m_fetched, m_fetchTotal))
                         .arg(m_fetchTotal);
        if (m_buildTotal > 0)
            parts << QObject::tr("building %1 of %2").arg(qMin(m_built, m_buildTotal))
                         .arg(m_buildTotal);
        QString text = parts.isEmpty() ? QObject::tr("Building…")
                                       : parts.join(QStringLiteral(", "));
        text[0] = text[0].toUpper();
        if (!m_current.isEmpty())
            text += QStringLiteral(" · ") + m_current;
        return text;
    }
    case Activating:
        return QObject::tr("Activating the new configuration…");
    case Finished:
        return QObject::tr("Done");
    }
    return QString();
}

} // namespace nixm
