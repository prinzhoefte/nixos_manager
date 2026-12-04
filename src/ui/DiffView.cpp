#include "DiffView.h"

#include "Theme.h"

#include <QFileInfo>
#include <QPlainTextEdit>
#include <QProcess>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>

namespace nixm {

/// Fills a read-only view with a unified diff and colours the +/- lines. The
/// panes are small, so doing it by hand beats pulling in a highlighter.
void showDiffText(QPlainTextEdit *view, const QString &text)
{
    view->setPlainText(text);

    const ThemeColors &c = Theme::colors();
    // A conflicted file shows as a combined diff with one marker column per
    // side (" +", "+ ", "++"); fold those to one so the colours still apply.
    const bool combined = text.startsWith(QLatin1String("diff --cc"));
    QTextCursor cursor(view->document());
    for (QTextBlock block = view->document()->begin(); block.isValid(); block = block.next()) {
        QString line = block.text();
        if (combined && line.size() >= 2 && !line.startsWith(QLatin1String("@@"))
            && !line.startsWith(QLatin1String("+++")) && !line.startsWith(QLatin1String("---"))) {
            const QString markers = line.left(2);
            const QString rest = line.mid(2);
            if (rest.startsWith(QLatin1String("<<<<<<<")) || rest.startsWith(QLatin1String("======="))
                || rest.startsWith(QLatin1String(">>>>>>>")))
                line = rest;
            else if (markers.contains(QLatin1Char('-')))
                line = QLatin1Char('-') + rest;
            else if (markers.contains(QLatin1Char('+')))
                line = QLatin1Char('+') + rest;
        }
        QTextCharFormat format;
        if (line.startsWith(QLatin1String("+++")) || line.startsWith(QLatin1String("---"))
            || line.startsWith(QLatin1String("diff ")) || line.startsWith(QLatin1String("index "))
            || line.startsWith(QLatin1String("similarity "))
            || line.startsWith(QLatin1String("rename "))) {
            format.setForeground(c.textMuted);
        } else if (line.startsWith(QLatin1String("@@"))) {
            format.setForeground(c.accent);
        } else if (line.startsWith(QLatin1String("<<<<<<<"))
            || line.startsWith(QLatin1String("=======")) || line.startsWith(QLatin1String(">>>>>>>"))) {
            format.setForeground(c.amber);
            format.setFontWeight(QFont::Bold);
        } else if (line.startsWith(QLatin1Char('+'))) {
            format.setForeground(c.success);
        } else if (line.startsWith(QLatin1Char('-'))) {
            format.setForeground(c.danger);
        } else {
            continue;
        }
        cursor.setPosition(block.position());
        cursor.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
        cursor.setCharFormat(format);
    }
    view->moveCursor(QTextCursor::Start);
}

QPlainTextEdit *makeDiffView(QWidget *parent, const QString &placeholder)
{
    auto *view = new QPlainTextEdit(parent);
    view->setReadOnly(true);
    view->setProperty("mono", true);
    view->setLineWrapMode(QPlainTextEdit::NoWrap);
    view->setPlaceholderText(placeholder);
    return view;
}

QString unifiedDiff(const QString &diskPath, const QString &newText, const QString &label)
{
    const QString old = QFileInfo::exists(diskPath) ? diskPath : QStringLiteral("/dev/null");
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(QStringLiteral("diff"),
        { QStringLiteral("-u"), QStringLiteral("--label"), QStringLiteral("a/") + label,
            QStringLiteral("--label"), QStringLiteral("b/") + label, old, QStringLiteral("-") });
    if (!p.waitForStarted(3000))
        return QObject::tr("Could not run diff to compare %1.").arg(label);
    p.write(newText.toUtf8());
    p.closeWriteChannel();
    p.waitForFinished(10000);
    return QString::fromUtf8(p.readAll());
}

} // namespace nixm
