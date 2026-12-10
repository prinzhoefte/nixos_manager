#include "ThemePage.h"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QItemSelectionModel>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QSplitter>
#include <QStandardPaths>
#include <QToolButton>
#include <QVBoxLayout>

namespace nixm {

namespace {

constexpr int kIdRole = Qt::UserRole;
const QSize kThumbSize(156, 98);

/// A miniature of the app in the colours `c`: header with the brand rule,
/// tabs, a card with plain, selected and alternate rows, status dots, a
/// progress bar and the two kinds of button. `detailed` swaps the grey bars
/// for real words, for the large preview.
void paintPreview(QPainter &p, const QRectF &r, const ThemeColors &c, bool detailed)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    const qreal W = r.width();
    const qreal H = r.height();
    const qreal radius = detailed ? 10 : 6;
    auto at = [&](qreal x, qreal y, qreal w, qreal h) {
        return QRectF(r.left() + x * W, r.top() + y * H, w * W, h * H);
    };

    QPainterPath outline;
    outline.addRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    p.setClipPath(outline);
    p.fillRect(r, c.window);

    QFont font = p.font();
    font.setPixelSize(qMax(9, int(H * 0.055)));
    QFont bold = font;
    bold.setBold(true);

    // A word in the detailed preview, a rounded bar in a thumbnail.
    auto label = [&](const QRectF &box, const QString &text, const QColor &colour,
                     bool strong = false, Qt::Alignment align = Qt::AlignLeft) {
        if (detailed) {
            p.setFont(strong ? bold : font);
            p.setPen(colour);
            p.drawText(box, int(align | Qt::AlignVCenter), text);
            return;
        }
        const qreal h = qMax<qreal>(2.5, box.height() * 0.42);
        QRectF b(box.left(), box.center().y() - h / 2, box.width(), h);
        if (align & Qt::AlignHCenter)
            b.moveCenter(box.center());
        p.setPen(Qt::NoPen);
        p.setBrush(colour);
        p.drawRoundedRect(b, h / 2, h / 2);
    };
    auto dot = [&](const QPointF &centre, const QColor &colour) {
        p.setPen(Qt::NoPen);
        p.setBrush(colour);
        p.drawEllipse(centre, H * 0.022 + 1, H * 0.022 + 1);
    };

    // ── Header with the accent-to-amber rule ────────────────────────────────
    const QRectF header = at(0, 0, 1, 0.17);
    p.fillRect(header, c.surface);
    const qreal ruleY = header.bottom() - 2;
    p.fillRect(QRectF(r.left(), ruleY, W, 2), c.line);
    QLinearGradient rule(r.left(), 0, r.left() + W * 0.3, 0);
    rule.setColorAt(0, c.accent);
    rule.setColorAt(1, c.amber);
    p.fillRect(QRectF(r.left(), ruleY, W * 0.3, 2), rule);
    p.setPen(Qt::NoPen);
    p.setBrush(c.brand);
    p.drawEllipse(QPointF(r.left() + W * 0.055, header.center().y() - 1), H * 0.045, H * 0.045);
    label(at(0.1, 0.03, 0.26, 0.1), QStringLiteral("NixOS Manager"), c.heading, true);
    label(at(0.78, 0.03, 0.17, 0.1), QStringLiteral("Save"), c.text, false, Qt::AlignRight);

    // ── Tabs ────────────────────────────────────────────────────────────────
    const char *tabs[] = { "Hosts", "Modules", "Packages" };
    for (int i = 0; i < 3; ++i) {
        const QRectF tab = at(0.04 + i * 0.16, 0.19, 0.13, 0.08);
        label(tab, QLatin1String(tabs[i]), i == 0 ? c.brand : c.textMuted, true);
        if (i == 0)
            p.fillRect(QRectF(tab.left(), tab.bottom(), tab.width(), 2), c.brand);
    }

    // ── A card ──────────────────────────────────────────────────────────────
    const QRectF card = at(0.04, 0.32, 0.92, 0.63);
    p.setPen(QPen(c.line, 1));
    p.setBrush(c.surface);
    p.drawRoundedRect(card, radius * 0.8, radius * 0.8);
    label(at(0.08, 0.35, 0.3, 0.08), QStringLiteral("Packages"), c.heading, true);

    struct Row {
        const char *name;
        QColor background;
        QColor text;
        QColor status;
    };
    const Row rows[] = {
        { "firefox", c.surface, c.text, c.success },
        { "vlc", c.selectionBg, c.selectionText, c.amber },
        { "libreoffice", c.surfaceAlt, c.text, c.danger },
    };
    for (int i = 0; i < 3; ++i) {
        const QRectF row = at(0.06, 0.45 + i * 0.095, 0.52, 0.09);
        p.setPen(Qt::NoPen);
        p.setBrush(rows[i].background);
        p.drawRoundedRect(row, 3, 3);
        dot(QPointF(row.left() + H * 0.05, row.center().y()), rows[i].status);
        label(QRectF(row.left() + H * 0.1, row.top(), row.width() * 0.5, row.height()),
            QLatin1String(rows[i].name), rows[i].text);
        label(QRectF(row.right() - row.width() * 0.3, row.top(), row.width() * 0.26,
                  row.height()),
            QStringLiteral("24.11"), i == 1 ? rows[i].text : c.textMuted, false,
            Qt::AlignRight);
    }

    // Progress bar, a checkbox and a tooltip on the right.
    const QRectF track = at(0.63, 0.48, 0.28, 0.035);
    p.setPen(Qt::NoPen);
    p.setBrush(c.surfaceSunken);
    p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
    p.setBrush(c.accent);
    p.drawRoundedRect(QRectF(track.left(), track.top(), track.width() * 0.62, track.height()),
        track.height() / 2, track.height() / 2);

    const qreal box = H * 0.075;
    const QRectF check(r.left() + W * 0.63, r.top() + H * 0.57, box, box);
    p.setBrush(c.brand);
    p.drawRoundedRect(check, box * 0.25, box * 0.25);
    p.setPen(QPen(c.textOnBrand, qMax<qreal>(1.2, box * 0.13), Qt::SolidLine, Qt::RoundCap,
        Qt::RoundJoin));
    p.drawPolyline(QPolygonF({ check.topLeft() + QPointF(box * 0.24, box * 0.52),
        check.topLeft() + QPointF(box * 0.43, box * 0.7),
        check.topLeft() + QPointF(box * 0.78, box * 0.3) }));
    label(QRectF(check.right() + W * 0.015, check.top(), W * 0.2, box),
        QStringLiteral("Enabled"), c.text);

    const QRectF tip = at(0.63, 0.67, 0.26, 0.09);
    p.setPen(Qt::NoPen);
    p.setBrush(c.ink);
    p.drawRoundedRect(tip, 4, 4);
    label(tip.adjusted(W * 0.02, 0, -W * 0.02, 0), QStringLiteral("Tooltip"), c.lightBlue,
        false, Qt::AlignHCenter);

    // ── Buttons ─────────────────────────────────────────────────────────────
    const QRectF primary = at(0.06, 0.8, 0.2, 0.1);
    p.setPen(QPen(c.brand, 1));
    p.setBrush(c.brand);
    p.drawRoundedRect(primary, 4, 4);
    label(primary.adjusted(4, 0, -4, 0), QStringLiteral("Rebuild"), c.textOnBrand, true,
        Qt::AlignHCenter);

    const QRectF secondary = at(0.29, 0.8, 0.2, 0.1);
    p.setPen(QPen(c.lineStrong, 1));
    p.setBrush(c.surface);
    p.drawRoundedRect(secondary, 4, 4);
    label(secondary.adjusted(4, 0, -4, 0), QStringLiteral("Cancel"), c.text, true,
        Qt::AlignHCenter);

    p.setClipping(false);
    p.setPen(QPen(c.lineStrong, 1));
    p.setBrush(Qt::NoBrush);
    p.drawPath(outline);
    p.restore();
}

QIcon thumbnail(const ThemeColors &c, qreal dpr)
{
    QPixmap pm(kThumbSize * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    paintPreview(p, QRectF(QPointF(0, 0), QSizeF(kThumbSize)), c, false);
    p.end();
    QIcon icon;
    // The same picture for the selected state, so Qt does not tint it.
    icon.addPixmap(pm, QIcon::Normal);
    icon.addPixmap(pm, QIcon::Selected);
    return icon;
}

QIcon swatchIcon(const QColor &colour)
{
    QPixmap pm(34, 20);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(128, 128, 128, 150), 1));
    p.setBrush(colour);
    p.drawRoundedRect(QRectF(0.5, 0.5, 33, 19), 4, 4);
    return QIcon(pm);
}

QListWidget *makeGallery(QWidget *parent)
{
    auto *list = new QListWidget(parent);
    list->setViewMode(QListView::IconMode);
    list->setIconSize(kThumbSize);
    list->setGridSize(kThumbSize + QSize(22, 34));
    list->setResizeMode(QListView::Adjust);
    list->setMovement(QListView::Static);
    list->setWrapping(true);
    list->setUniformItemSizes(true);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    list->setWordWrap(true);
    list->setSpacing(4);
    return list;
}

} // namespace

/// The large live preview of the theme being edited.
class ThemePreview : public QWidget
{
public:
    explicit ThemePreview(QWidget *parent)
        : QWidget(parent)
    {
        setMinimumSize(360, 220);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setColors(const ThemeColors &colors)
    {
        m_colors = colors;
        update();
    }

    QSize sizeHint() const override { return { 560, 240 }; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        paintPreview(p, QRectF(rect()).adjusted(1, 1, -1, -1), m_colors, true);
    }

private:
    ThemeColors m_colors;
};

// ─────────────────────────────────────────────────────────────────────────────

ThemePage::ThemePage(QWidget *parent)
    : QWidget(parent)
{
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    auto *splitter = new QSplitter(Qt::Horizontal, this);
    root->addWidget(splitter);

    // ── The gallery ──────────────────────────────────────────────────────────
    auto *galleryBox = new QGroupBox(tr("Themes"), splitter);
    auto *galleryLayout = new QVBoxLayout(galleryBox);
    galleryLayout->setSpacing(8);

    auto *builtInLabel = new QLabel(tr("Built in"), galleryBox);
    Theme::makeEyebrow(builtInLabel);
    galleryLayout->addWidget(builtInLabel);
    m_builtIn = makeGallery(galleryBox);
    galleryLayout->addWidget(m_builtIn, 5);

    auto *customLabel = new QLabel(tr("Your themes"), galleryBox);
    Theme::makeEyebrow(customLabel);
    galleryLayout->addWidget(customLabel);
    m_customEmpty = new QLabel(
        tr("None yet. Adjust the colours on the right and press <b>Save theme</b>, or import "
           "a theme file."),
        galleryBox);
    m_customEmpty->setWordWrap(true);
    m_customEmpty->setForegroundRole(QPalette::PlaceholderText);
    galleryLayout->addWidget(m_customEmpty);
    m_custom = makeGallery(galleryBox);
    m_custom->setMinimumHeight(kThumbSize.height() + 50);
    galleryLayout->addWidget(m_custom, 2);

    auto *galleryButtons = new QHBoxLayout;
    auto *importButton = new QPushButton(tr("Import…"), galleryBox);
    importButton->setProperty("iconName", QStringLiteral("open"));
    importButton->setToolTip(tr("Add a theme from a JSON file exported by this app."));
    connect(importButton, &QPushButton::clicked, this, &ThemePage::importTheme);
    galleryButtons->addWidget(importButton);
    galleryButtons->addStretch(1);
    m_delete = new QPushButton(tr("Delete"), galleryBox);
    m_delete->setProperty("iconName", QStringLiteral("trash"));
    m_delete->setProperty("danger", true);
    m_delete->setEnabled(false);
    connect(m_delete, &QPushButton::clicked, this, &ThemePage::deleteSelected);
    galleryButtons->addWidget(m_delete);
    galleryLayout->addLayout(galleryButtons);

    // Selection, not the current item: a list given focus without a current
    // item makes its first one current, which must not switch the theme.
    for (QListWidget *list : { m_builtIn, m_custom }) {
        connect(list, &QListWidget::itemSelectionChanged, this,
            [this, list] { onPicked(list->selectedItems().value(0)); });
    }

    // ── The editor ───────────────────────────────────────────────────────────
    auto *editorBox = new QGroupBox(tr("Customise"), splitter);
    auto *editorOuter = new QVBoxLayout(editorBox);
    editorOuter->setContentsMargins(0, 0, 0, 0);

    auto *scroll = new QScrollArea(editorBox);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget "
                                         "{ background: transparent; }"));
    auto *editor = new QWidget(scroll);
    auto *editorLayout = new QVBoxLayout(editor);
    editorLayout->setContentsMargins(16, 0, 16, 0);
    editorLayout->setSpacing(10);
    scroll->setWidget(editor);
    editorOuter->addWidget(scroll, 1);

    auto *nameRow = new QHBoxLayout;
    nameRow->addWidget(new QLabel(tr("Name"), editor));
    m_name = new QLineEdit(editor);
    m_name->setPlaceholderText(tr("My theme"));
    m_name->setMaxLength(48);
    nameRow->addWidget(m_name, 1);
    m_dark = new QCheckBox(tr("Dark theme"), editor);
    m_dark->setToolTip(tr("Uses the dark syntax-highlighting colours in the editor and "
                          "suits other details to a dark background."));
    connect(m_dark, &QCheckBox::toggled, this, [this](bool on) {
        m_draft.dark = on;
        m_preview->setColors(m_draft);
    });
    nameRow->addWidget(m_dark);
    editorLayout->addLayout(nameRow);

    m_preview = new ThemePreview(editor);
    editorLayout->addWidget(m_preview);

    // Colour groups in two columns, so the editor fits without much scrolling.
    auto *columns = new QHBoxLayout;
    columns->setSpacing(24);
    auto *leftColumn = new QVBoxLayout;
    auto *rightColumn = new QVBoxLayout;
    columns->addLayout(leftColumn, 1);
    columns->addLayout(rightColumn, 1);
    editorLayout->addLayout(columns);

    const QStringList rightGroups { QStringLiteral("Accent"), QStringLiteral("Selection"),
        QStringLiteral("Status") };
    auto *hexValidator = new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("#?[0-9A-Fa-f]{0,6}")), this);

    QString currentGroup;
    QGridLayout *grid = nullptr;
    for (const ThemeRole &role : Theme::roles()) {
        const QString group = QLatin1String(role.group);
        if (group != currentGroup) {
            currentGroup = group;
            QVBoxLayout *column = rightGroups.contains(group) ? rightColumn : leftColumn;
            auto *heading = new QLabel(tr(role.group), editor);
            Theme::makeEyebrow(heading);
            column->addWidget(heading);
            grid = new QGridLayout;
            grid->setHorizontalSpacing(8);
            grid->setVerticalSpacing(4);
            grid->setColumnStretch(0, 1);
            column->addLayout(grid);
            column->addSpacing(6);
        }

        const int row = grid->rowCount();
        auto *name = new QLabel(tr(role.label), editor);
        name->setToolTip(tr(role.hint));
        grid->addWidget(name, row, 0);

        ColourRow widgets;
        widgets.swatch = new QToolButton(editor);
        widgets.swatch->setAutoRaise(true);
        widgets.swatch->setIconSize(QSize(34, 20));
        widgets.swatch->setCursor(Qt::PointingHandCursor);
        widgets.swatch->setToolTip(tr("%1 — %2. Click to choose.").arg(tr(role.label),
            tr(role.hint)));
        connect(widgets.swatch, &QToolButton::clicked, this, [this, role] { pickColour(role); });
        grid->addWidget(widgets.swatch, row, 1);

        widgets.hex = new QLineEdit(editor);
        widgets.hex->setValidator(hexValidator);
        widgets.hex->setFixedWidth(fontMetrics().horizontalAdvance(QStringLiteral("#MMMMMM")) + 12);
        widgets.hex->setFont(QFont(Theme::monoFontFamily()));
        connect(widgets.hex, &QLineEdit::textEdited, this, [this, role](const QString &text) {
            const QString hex = text.startsWith(QLatin1Char('#')) ? text : QLatin1Char('#') + text;
            if (hex.size() == 7)
                setDraftColour(role, QColor::fromString(hex));
        });
        connect(widgets.hex, &QLineEdit::editingFinished, this, [this, role] {
            m_rows[QLatin1String(role.key)].hex->setText((m_draft.*role.member).name());
        });
        grid->addWidget(widgets.hex, row, 2);

        m_rows.insert(QLatin1String(role.key), widgets);
    }
    leftColumn->addStretch(1);
    rightColumn->addStretch(1);
    editorLayout->addStretch(1);

    auto *editorButtons = new QHBoxLayout;
    editorButtons->setContentsMargins(16, 6, 16, 0);
    auto *exportButton = new QPushButton(tr("Export…"), editorBox);
    exportButton->setProperty("iconName", QStringLiteral("save"));
    exportButton->setToolTip(tr("Write these colours to a JSON file to share or back up."));
    connect(exportButton, &QPushButton::clicked, this, &ThemePage::exportDraft);
    editorButtons->addWidget(exportButton);
    editorButtons->addStretch(1);
    auto *revert = new QPushButton(tr("Revert"), editorBox);
    revert->setProperty("iconName", QStringLiteral("undo"));
    revert->setToolTip(tr("Discard your edits and start again from the selected theme."));
    connect(revert, &QPushButton::clicked, this, [this] { loadDraft(m_base); });
    editorButtons->addWidget(revert);
    m_save = new QPushButton(tr("Save theme"), editorBox);
    m_save->setProperty("iconName", QStringLiteral("check"));
    m_save->setToolTip(tr("Save under the name above and use it now."));
    Theme::makePrimary(m_save);
    connect(m_save, &QPushButton::clicked, this, &ThemePage::saveDraft);
    editorButtons->addWidget(m_save);
    editorOuter->addLayout(editorButtons);

    splitter->addWidget(galleryBox);
    splitter->addWidget(editorBox);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({ 420, 640 });

    populateLists();
    applyTheme();
}

void ThemePage::applyTheme()
{
    // Icons are painted in the old text colour; repaint them.
    for (QPushButton *button : findChildren<QPushButton *>()) {
        const QString icon = button->property("iconName").toString();
        if (!icon.isEmpty())
            button->setIcon(Theme::icon(icon,
                button->property("primary").toBool() ? Theme::colors().textOnBrand : QColor()));
    }
    // Not repopulating the lists: this runs from inside their selection signal.
    if (Theme::currentId() != m_base.id) {
        ThemePreset current;
        if (Theme::find(Theme::currentId(), &current))
            loadDraft(current);
    }
    selectCurrent();
}

void ThemePage::populateLists()
{
    const QSignalBlocker blockBuiltIn(m_builtIn);
    const QSignalBlocker blockCustom(m_custom);
    const qreal dpr = devicePixelRatioF();

    auto fill = [dpr](QListWidget *list, const QVector<ThemePreset> &presets) {
        list->clear();
        for (const ThemePreset &preset : presets) {
            auto *item = new QListWidgetItem(thumbnail(preset.colors, dpr), preset.name, list);
            item->setData(kIdRole, preset.id);
            item->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
            if (preset.id == QLatin1String("system"))
                item->setToolTip(tr("Follows your desktop's light or dark setting."));
        }
    };
    fill(m_builtIn, Theme::builtInThemes());
    const QVector<ThemePreset> custom = Theme::customThemes();
    fill(m_custom, custom);
    m_custom->setVisible(!custom.isEmpty());
    m_customEmpty->setVisible(custom.isEmpty());
}

void ThemePage::selectCurrent()
{
    const QSignalBlocker blockBuiltIn(m_builtIn);
    const QSignalBlocker blockCustom(m_custom);
    const QString id = Theme::currentId();
    for (QListWidget *list : { m_builtIn, m_custom }) {
        list->clearSelection();
        QListWidgetItem *match = nullptr;
        for (int i = 0; i < list->count() && !match; ++i) {
            if (list->item(i)->data(kIdRole).toString() == id)
                match = list->item(i);
        }
        if (match) {
            list->setCurrentItem(match);
            list->scrollToItem(match);
        } else if (list->count() > 0) {
            // Current but unselected, so focusing the list selects nothing.
            list->selectionModel()->setCurrentIndex(list->model()->index(0, 0),
                QItemSelectionModel::NoUpdate);
        }
    }
    m_delete->setEnabled(!m_custom->selectedItems().isEmpty());
}

void ThemePage::onPicked(QListWidgetItem *item)
{
    if (!item)
        return;
    const QString id = item->data(kIdRole).toString();
    ThemePreset preset;
    if (!Theme::find(id, &preset))
        return;
    if (id == Theme::currentId())
        return;
    loadDraft(preset);
    activate(id);
}

void ThemePage::activate(const QString &id)
{
    Theme::saveId(id);
    Theme::apply(qApp, id);
    emit themeChanged();   // MainWindow restyles, which calls applyTheme()
    ThemePreset preset;
    if (Theme::find(id, &preset))
        emit statusMessage(tr("Theme “%1” applied.").arg(preset.name));
}

void ThemePage::loadDraft(const ThemePreset &preset)
{
    m_base = preset;
    m_draft = preset.colors;
    m_name->setText(preset.custom ? preset.name : tr("My %1").arg(preset.name));
    refreshEditor();
}

void ThemePage::refreshEditor()
{
    {
        const QSignalBlocker block(m_dark);
        m_dark->setChecked(m_draft.dark);
    }
    for (const ThemeRole &role : Theme::roles())
        setDraftColour(role, m_draft.*role.member);
}

void ThemePage::setDraftColour(const ThemeRole &role, const QColor &colour)
{
    if (!colour.isValid())
        return;
    m_draft.*role.member = colour;
    const ColourRow &row = m_rows[QLatin1String(role.key)];
    row.swatch->setIcon(swatchIcon(colour));
    // Leave the field alone while it is being typed in.
    if (!row.hex->hasFocus())
        row.hex->setText(colour.name());
    m_preview->setColors(m_draft);
}

void ThemePage::pickColour(const ThemeRole &role)
{
    const QColor before = m_draft.*role.member;
    QColorDialog dialog(before, this);
    dialog.setWindowTitle(tr("Choose %1").arg(tr(role.label).toLower()));
    // Show each candidate in the preview while the dialog is open.
    connect(&dialog, &QColorDialog::currentColorChanged, this,
        [this, role](const QColor &colour) { setDraftColour(role, colour); });
    if (dialog.exec() == QDialog::Accepted)
        setDraftColour(role, dialog.selectedColor());
    else
        setDraftColour(role, before);
}

void ThemePage::saveDraft()
{
    const QString name = m_name->text().trimmed();
    if (name.isEmpty()) {
        QMessageBox::information(this, tr("Save theme"), tr("Give the theme a name first."));
        m_name->setFocus();
        return;
    }
    if (Theme::isBuiltInName(name)) {
        QMessageBox::information(this, tr("Save theme"),
            tr("“%1” is the name of a built-in theme. Choose another name.").arg(name));
        m_name->setFocus();
        m_name->selectAll();
        return;
    }
    const QString id = Theme::customId(name);
    if (Theme::find(id, nullptr) && m_base.id != id) {
        const auto answer = QMessageBox::question(this, tr("Save theme"),
            tr("A theme called “%1” already exists. Replace it?").arg(name),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
    }

    Theme::saveCustomTheme(name, m_draft);
    ThemePreset saved;
    Theme::find(id, &saved);
    m_base = saved;
    populateLists();
    activate(id);
}

void ThemePage::deleteSelected()
{
    QListWidgetItem *item = m_custom->selectedItems().value(0);
    if (!item)
        return;
    ThemePreset preset;
    if (!Theme::find(item->data(kIdRole).toString(), &preset))
        return;
    const auto answer = QMessageBox::question(this, tr("Delete theme"),
        tr("Delete the theme “%1”? This cannot be undone.").arg(preset.name),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    Theme::removeCustomTheme(preset.name);
    populateLists();
    if (Theme::currentId() == preset.id) {
        // Fall back to the stock theme of the same brightness.
        const QString fallback = preset.colors.dark ? QStringLiteral("dark")
                                                    : QStringLiteral("light");
        ThemePreset next;
        Theme::find(fallback, &next);
        loadDraft(next);
        activate(fallback);
    } else {
        selectCurrent();
    }
    emit statusMessage(tr("Theme “%1” deleted.").arg(preset.name));
}

void ThemePage::importTheme()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Import theme"),
        QStandardPaths::writableLocation(QStandardPaths::HomeLocation),
        tr("Theme files (*.json);;All files (*)"));
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Import theme"),
            tr("Could not read %1: %2").arg(path, file.errorString()));
        return;
    }
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()
        || !doc.object().value(QLatin1String("colors")).isObject()) {
        QMessageBox::warning(this, tr("Import theme"),
            tr("%1 is not a theme file.").arg(QFileInfo(path).fileName()));
        return;
    }

    QString name;
    const ThemeColors colors = Theme::fromJson(doc.object(), &name);
    if (name.isEmpty())
        name = QFileInfo(path).completeBaseName();
    if (Theme::isBuiltInName(name))
        name = tr("%1 (imported)").arg(name);
    const QString id = Theme::customId(name);
    if (Theme::find(id, nullptr)) {
        const auto answer = QMessageBox::question(this, tr("Import theme"),
            tr("A theme called “%1” already exists. Replace it?").arg(name),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
    }

    Theme::saveCustomTheme(name, colors);
    ThemePreset imported;
    Theme::find(id, &imported);
    loadDraft(imported);
    populateLists();
    activate(id);
}

void ThemePage::exportDraft()
{
    QString name = m_name->text().trimmed();
    if (name.isEmpty())
        name = tr("theme");
    QString fileName = name;
    fileName.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]+")), QStringLiteral("-"));
    const QString path = QFileDialog::getSaveFileName(this, tr("Export theme"),
        QDir(QStandardPaths::writableLocation(QStandardPaths::HomeLocation))
            .filePath(fileName + QStringLiteral(".json")),
        tr("Theme files (*.json)"));
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || file.write(QJsonDocument(Theme::toJson(name, m_draft)).toJson()) < 0) {
        QMessageBox::warning(this, tr("Export theme"),
            tr("Could not write %1: %2").arg(path, file.errorString()));
        return;
    }
    emit statusMessage(tr("Theme exported to %1.").arg(path));
}

} // namespace nixm
