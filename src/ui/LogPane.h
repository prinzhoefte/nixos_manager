#pragma once

#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;

namespace nixm {

class CommandRunner;

/// Shows the live output of whatever CommandRunner is doing, plus a cancel
/// button. Every privileged action in the app reports through here so the user
/// always sees the exact command that ran.
class LogPane : public QWidget
{
    Q_OBJECT

public:
    explicit LogPane(CommandRunner *runner, QWidget *parent = nullptr);

    void applyTheme();
    void appendNote(const QString &text);
    void appendError(const QString &text);
    void clear();
    /// Turns the busy indicator into a real bar for commands that report
    /// progress; -1 goes back to busy. Resets when the next batch starts.
    void setProgress(int percent, const QString &detail);

private:
    void onOutput(const QString &chunk);
    void onStepStarted(const QString &label, const QString &commandLine);
    void onStepFinished(const QString &label, int exitCode);
    void onRunningChanged(bool running);
    void appendHtmlLine(const QString &html);

    static QString stripAnsi(const QString &in);

    CommandRunner *m_runner = nullptr;
    QPlainTextEdit *m_output = nullptr;
    QLabel *m_status = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_cancel = nullptr;
    QString m_stepLabel;
};

} // namespace nixm
