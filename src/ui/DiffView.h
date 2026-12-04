#pragma once

#include <QString>

class QPlainTextEdit;
class QWidget;

namespace nixm {

/// A read-only monospace view for unified diffs.
QPlainTextEdit *makeDiffView(QWidget *parent, const QString &placeholder);

/// Fills a diff view and colours the +/- lines.
void showDiffText(QPlainTextEdit *view, const QString &text);

/// `diff -u` of a file on disk against new contents, labelled with `label`.
/// A file that does not exist yet is compared with an empty one.
QString unifiedDiff(const QString &diskPath, const QString &newText, const QString &label);

} // namespace nixm
