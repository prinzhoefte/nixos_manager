#pragma once

#include "AppContext.h"
#include "core/SystemMonitor.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QTableWidget;
class QTimer;

namespace nixm {

/// Manage systemd services: every unit with its state, uptime, start-up
/// setting and resource use; start, stop, restart and reload; and the unit's
/// journal, optionally followed live. Works on system or user services.
class ServicesPage : public QWidget
{
    Q_OBJECT

public:
    explicit ServicesPage(const AppContext &ctx, QWidget *parent = nullptr);
    ~ServicesPage() override;

public slots:
    void applyTheme();

signals:
    void statusMessage(const QString &text);
    /// "Find in configuration" found where the service is set.
    void openFileRequested(const QString &absPath, int line);

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    bool userScope() const;
    void refresh();
    void onListed(const QString &listOutput);
    void applyFilter();
    void showDetails();
    void reloadLog();
    void stopFollowing();
    void runAction(const QString &verb);
    void findInConfiguration();
    const SystemMonitor::ServiceDetails *selected() const;

    AppContext m_ctx;
    QTimer *m_timer = nullptr;
    bool m_busy = false;
    QVector<SystemMonitor::ServiceDetails> m_services;
    QString m_shownUnit;   // whose details and log are on screen

    QComboBox *m_scope = nullptr;
    QLineEdit *m_filter = nullptr;
    QComboBox *m_state = nullptr;
    QLabel *m_summary = nullptr;
    QTableWidget *m_table = nullptr;

    QLabel *m_title = nullptr;
    QLabel *m_details = nullptr;
    QPushButton *m_start = nullptr;
    QPushButton *m_stop = nullptr;
    QPushButton *m_restart = nullptr;
    QPushButton *m_reload = nullptr;
    QPushButton *m_find = nullptr;

    QComboBox *m_lines = nullptr;
    QComboBox *m_priority = nullptr;
    QCheckBox *m_thisBoot = nullptr;
    QCheckBox *m_follow = nullptr;
    QPlainTextEdit *m_log = nullptr;
    QProcess *m_journal = nullptr;
};

} // namespace nixm
