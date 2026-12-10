#pragma once

#include "Theme.h"

#include <QHash>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QToolButton;

namespace nixm {

class ThemePreview;

/// Pick one of the built-in themes, or build and save your own with colour
/// pickers. Choosing a theme applies it to the whole app straight away; the
/// editor works on a draft shown in a preview until it is saved.
class ThemePage : public QWidget
{
    Q_OBJECT

public:
    explicit ThemePage(QWidget *parent = nullptr);

public slots:
    /// Re-selects the theme in use, after it changed from elsewhere (the
    /// header's light/dark toggle, for instance).
    void applyTheme();

signals:
    /// A theme was applied app-wide; the window has to restyle itself.
    void themeChanged();
    void statusMessage(const QString &text);

private:
    struct ColourRow {
        QToolButton *swatch = nullptr;
        QLineEdit *hex = nullptr;
    };

    void populateLists();
    void selectCurrent();
    void onPicked(QListWidgetItem *item);
    void activate(const QString &id);
    /// Loads a theme into the editor as the starting point for a new draft.
    void loadDraft(const ThemePreset &preset);
    void setDraftColour(const ThemeRole &role, const QColor &colour);
    void refreshEditor();
    void pickColour(const ThemeRole &role);

    void saveDraft();
    void deleteSelected();
    void importTheme();
    void exportDraft();

    QListWidget *m_builtIn = nullptr;
    QListWidget *m_custom = nullptr;
    QLabel *m_customEmpty = nullptr;
    QPushButton *m_delete = nullptr;

    QLineEdit *m_name = nullptr;
    QCheckBox *m_dark = nullptr;
    ThemePreview *m_preview = nullptr;
    QHash<QString, ColourRow> m_rows;   // by ThemeRole::key
    QPushButton *m_save = nullptr;

    ThemeColors m_draft;
    ThemePreset m_base;   // what the draft started from, for Revert
};

} // namespace nixm
