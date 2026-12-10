#include "Theme.h"

#include <cmath>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QProxyStyle>
#include <QSettings>
#include <QStyleFactory>
#include <QStandardPaths>
#include <QStyleHints>
#include <QStyleOption>
#include <QSvgRenderer>
#include <QWidget>

namespace nixm {
namespace {

ThemeColors g_colors;
QString g_id = QStringLiteral("system");

const QString kSystemId = QStringLiteral("system");
const QString kCustomPrefix = QStringLiteral("custom:");
const QString kThemeKey = QStringLiteral("appearance/theme");
const QString kCustomKey = QStringLiteral("appearance/customThemes");

ThemeColors lightColors()
{
    ThemeColors c;
    c.dark = false;
    c.window = QColor(0xF4, 0xF6, 0xF9);         // soft neutral page
    c.surface = QColor(0xFF, 0xFF, 0xFF);
    c.surfaceAlt = QColor(0xF7, 0xFA, 0xFD);
    c.surfaceSunken = QColor(0xEC, 0xF2, 0xF9);
    c.text = c.ink;
    c.textMuted = QColor(0x6B, 0x7A, 0x88);
    c.heading = c.primary;
    c.textOnBrand = QColor(0xFF, 0xFF, 0xFF);
    c.line = QColor(0xE4, 0xE7, 0xEC);
    c.lineStrong = QColor(0xCF, 0xDA, 0xE6);
    c.brand = c.primary;
    c.brandHover = c.secondary;
    c.selectionBg = c.lightBlue;
    c.selectionText = c.primary;
    c.success = QColor(0x1B, 0x8A, 0x53);
    c.danger = QColor(0xC0, 0x35, 0x3A);
    return c;
}

ThemeColors darkColors()
{
    ThemeColors c;
    c.dark = true;
    c.window = QColor(0x03, 0x1E, 0x39);         // one step below ink
    c.surface = QColor(0x06, 0x2A, 0x4C);
    c.surfaceAlt = QColor(0x09, 0x33, 0x5C);
    c.surfaceSunken = QColor(0x02, 0x18, 0x2E);
    c.text = QColor(0xE6, 0xF1, 0xFB);
    c.textMuted = QColor(0x8F, 0xA9, 0xC4);
    c.heading = c.lightBlue;
    c.textOnBrand = QColor(0xFF, 0xFF, 0xFF);
    c.line = QColor(0x11, 0x3E, 0x68);
    c.lineStrong = QColor(0x1B, 0x53, 0x86);
    c.brand = c.accent;
    c.brandHover = QColor(0x5C, 0xA2, 0xE8);
    c.selectionBg = QColor(0x12, 0x4A, 0x81);
    c.selectionText = QColor(0xFF, 0xFF, 0xFF);
    c.success = QColor(0x4A, 0xD1, 0x8C);
    c.danger = QColor(0xF0, 0x6B, 0x70);
    return c;
}

/// Fills every role from a compact list of hex strings, in the order of
/// Theme::roles(), so the presets below read as one table each.
ThemeColors fromHex(bool dark, std::initializer_list<const char *> hex)
{
    ThemeColors c;
    c.dark = dark;
    const QVector<ThemeRole> &roles = Theme::roles();
    Q_ASSERT(int(hex.size()) == roles.size());
    int i = 0;
    for (const char *value : hex)
        c.*(roles[i++].member) = QColor::fromString(QLatin1String(value));
    return c;
}

// Column order matches Theme::roles():
//   window, surface, surfaceAlt, surfaceSunken,
//   text, textMuted, heading, textOnBrand,
//   brand, brandHover, primary, accent, secondary, amber,
//   line, lineStrong, selectionBg, selectionText,
//   success, danger, ink (tooltip bg), lightBlue (tooltip text)

ThemeColors nordColors()
{
    return fromHex(true, { "#2e3440", "#3b4252", "#434c5e", "#272c36",
        "#eceff4", "#8f9bb3", "#88c0d0", "#2e3440",
        "#88c0d0", "#8fbcbb", "#81a1c1", "#88c0d0", "#81a1c1", "#ebcb8b",
        "#434c5e", "#4c566a", "#4c566a", "#eceff4",
        "#a3be8c", "#bf616a", "#242933", "#eceff4" });
}

ThemeColors solarizedLightColors()
{
    return fromHex(false, { "#eee8d5", "#fdf6e3", "#f5efdc", "#e6dfc8",
        "#586e75", "#93a1a1", "#073642", "#fdf6e3",
        "#268bd2", "#2aa198", "#1e6fa8", "#2aa198", "#6c71c4", "#b58900",
        "#e3dcc6", "#d3cbb3", "#dce8ee", "#073642",
        "#859900", "#dc322f", "#073642", "#eee8d5" });
}

ThemeColors gruvboxDarkColors()
{
    return fromHex(true, { "#282828", "#32302f", "#3c3836", "#1d2021",
        "#ebdbb2", "#a89984", "#8ec07c", "#282828",
        "#8ec07c", "#a9d49a", "#689d6a", "#83a598", "#d3869b", "#fabd2f",
        "#3c3836", "#504945", "#504945", "#fbf1c7",
        "#b8bb26", "#fb4934", "#1d2021", "#ebdbb2" });
}

ThemeColors graphiteColors()
{
    return fromHex(true, { "#18181b", "#1f1f23", "#27272a", "#121214",
        "#e4e4e7", "#a1a1aa", "#fafafa", "#ffffff",
        "#8b5cf6", "#a78bfa", "#7c3aed", "#a78bfa", "#c4b5fd", "#f59e0b",
        "#2e2e33", "#3f3f46", "#3b2f63", "#ffffff",
        "#34d399", "#f87171", "#09090b", "#e4e4e7" });
}

/// Red for the accent, kept a cooler crimson so that the warmer coral used
/// for errors and failed services still stands out against it.
ThemeColors crimsonColors()
{
    return fromHex(true, { "#1c1517", "#251b1e", "#2e2226", "#150f11",
        "#f3e6e8", "#a8939a", "#f4a3ad", "#ffffff",
        "#c62f45", "#db4a5f", "#9e2236", "#e0566b", "#e88a97", "#f2b33d",
        "#34262b", "#4a343b", "#5a2430", "#ffffff",
        "#5fcf8f", "#ff7a59", "#0f0a0b", "#f3e6e8" });
}

ThemeColors mintColors()
{
    return fromHex(false, { "#f3f7f4", "#ffffff", "#f6faf7", "#e7f0ea",
        "#16302a", "#5f7a70", "#0f5132", "#ffffff",
        "#17804f", "#1f9d63", "#0f5132", "#2fb37a", "#227a6a", "#e8a33d",
        "#dde7e1", "#c6d6cc", "#dff3e8", "#0f5132",
        "#17804f", "#c0353a", "#16302a", "#e7f5ec" });
}

/// The desktop's light or dark preference. The palette fallback is read the
/// first time this runs, which is before apply() installs our own palette.
bool systemPrefersDark()
{
    static const bool paletteDark
        = QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme != Qt::ColorScheme::Unknown)
        return scheme == Qt::ColorScheme::Dark;
#endif
    return paletteDark;
}

QJsonArray storedCustomThemes()
{
    return QJsonDocument::fromJson(QSettings().value(kCustomKey).toByteArray()).array();
}

void storeCustomThemes(const QJsonArray &themes)
{
    QSettings().setValue(kCustomKey, QJsonDocument(themes).toJson(QJsonDocument::Compact));
}

QString rgba(const QColor &c, qreal alpha = 1.0)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(c.red())
        .arg(c.green())
        .arg(c.blue())
        .arg(QString::number(alpha, 'f', 3));
}

/// Draws the check marks, radio buttons and tree arrows so they follow the
/// brand palette. Doing this in a style rather than in the stylesheet keeps
/// Qt's native sizing and avoids needing the SVG image plugin.
class BrandStyle : public QProxyStyle
{
public:
    BrandStyle()
        : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion")))
    {
    }

    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
        QStyleHintReturn *returnData) const override
    {
        switch (hint) {
        case SH_EtchDisabledText:
        case SH_DitherDisabledText:
            return 0;
        case SH_Menu_Scrollable:
            return 1;
        case SH_UnderlineShortcut:
            // Alt+letter still works; the underlines just stop cluttering
            // every tab and menu title.
            return 0;
        default:
            break;
        }
        return QProxyStyle::styleHint(hint, option, widget, returnData);
    }

    int pixelMetric(PixelMetric metric, const QStyleOption *option,
        const QWidget *widget) const override
    {
        switch (metric) {
        case PM_IndicatorWidth:
        case PM_IndicatorHeight:
        case PM_ExclusiveIndicatorWidth:
        case PM_ExclusiveIndicatorHeight:
            return 17;
        case PM_CheckBoxLabelSpacing:
        case PM_RadioButtonLabelSpacing:
            return 7;
        case PM_SmallIconSize:
            return 16;
        case PM_ToolBarIconSize:
            return 18;
        default:
            break;
        }
        return QProxyStyle::pixelMetric(metric, option, widget);
    }

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
        const QWidget *widget) const override
    {
        const ThemeColors &c = Theme::colors();

        // Qt's dotted focus rectangle fights with our focus rings.
        if (element == PE_FrameFocusRect)
            return;

        if (element == PE_IndicatorCheckBox || element == PE_IndicatorRadioButton) {
            const bool on = option->state & State_On;
            const bool tri = option->state & State_NoChange;
            const bool enabled = option->state & State_Enabled;
            const bool hover = option->state & State_MouseOver;
            const bool radio = element == PE_IndicatorRadioButton;

            const int side = qMin(option->rect.width(), option->rect.height());
            QRectF box(0, 0, side, side);
            box.moveCenter(QRectF(option->rect).center());
            box.adjust(1.0, 1.0, -1.0, -1.0);

            QColor fill = (on || tri) ? c.brand : c.surface;
            QColor border = (on || tri) ? c.brand : (hover ? c.brand : c.lineStrong);
            if (!enabled) {
                fill.setAlphaF(0.35f);
                border.setAlphaF(0.35f);
            }

            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setPen(QPen(border, 1.4));
            painter->setBrush(fill);
            if (radio)
                painter->drawEllipse(box);
            else
                painter->drawRoundedRect(box, 4.5, 4.5);

            if (radio && on) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(c.textOnBrand);
                painter->drawEllipse(box.center(), side * 0.17, side * 0.17);
            } else if (tri) {
                painter->setPen(QPen(c.textOnBrand, 1.8, Qt::SolidLine, Qt::RoundCap));
                painter->drawLine(QPointF(box.left() + side * 0.24, box.center().y()),
                    QPointF(box.right() - side * 0.24, box.center().y()));
            } else if (on) {
                QPainterPath tick;
                tick.moveTo(box.left() + side * 0.24, box.top() + side * 0.50);
                tick.lineTo(box.left() + side * 0.42, box.top() + side * 0.67);
                tick.lineTo(box.right() - side * 0.21, box.top() + side * 0.30);
                painter->setBrush(Qt::NoBrush);
                painter->setPen(QPen(c.textOnBrand, 1.9, Qt::SolidLine, Qt::RoundCap,
                    Qt::RoundJoin));
                painter->drawPath(tick);
            }
            painter->restore();
            return;
        }

        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }
};

/// Paints one of the flat line icons. Everything is drawn in a 24×24 box and
/// scaled, so a single description works at any size.
void paintIcon(QPainter *p, const QString &name, const QColor &colour, int size)
{
    p->setRenderHint(QPainter::Antialiasing, true);
    p->scale(size / 24.0, size / 24.0);

    QPen pen(colour, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p->setPen(pen);
    p->setBrush(Qt::NoBrush);

    if (name == QLatin1String("open")) {
        QPainterPath path;
        path.moveTo(3, 19);
        path.lineTo(3, 6);
        path.lineTo(9.5, 6);
        path.lineTo(11.5, 8.5);
        path.lineTo(21, 8.5);
        path.lineTo(21, 19);
        path.closeSubpath();
        p->drawPath(path);
    } else if (name == QLatin1String("save")) {
        p->drawRoundedRect(QRectF(3.5, 3.5, 17, 17), 2.5, 2.5);
        p->drawLine(QPointF(8, 3.5), QPointF(8, 9.5));
        p->drawLine(QPointF(8, 9.5), QPointF(16, 9.5));
        p->drawLine(QPointF(16, 9.5), QPointF(16, 3.5));
        p->drawRect(QRectF(8, 14, 8, 6.5));
    } else if (name == QLatin1String("reload")) {
        p->drawArc(QRectF(4, 4, 16, 16), 40 * 16, 280 * 16);
        QPainterPath head;
        head.moveTo(20, 4.5);
        head.lineTo(20, 10);
        head.lineTo(14.5, 10);
        p->drawPath(head);
    } else if (name == QLatin1String("search")) {
        p->drawEllipse(QPointF(10.5, 10.5), 6.5, 6.5);
        p->drawLine(QPointF(15.3, 15.3), QPointF(20.5, 20.5));
    } else if (name == QLatin1String("add")) {
        p->drawLine(QPointF(12, 5), QPointF(12, 19));
        p->drawLine(QPointF(5, 12), QPointF(19, 12));
    } else if (name == QLatin1String("remove")) {
        p->drawLine(QPointF(5, 12), QPointF(19, 12));
    } else if (name == QLatin1String("trash")) {
        p->drawLine(QPointF(4, 6.5), QPointF(20, 6.5));
        p->drawPath([] {
            QPainterPath path;
            path.moveTo(6.5, 6.5);
            path.lineTo(7.5, 20);
            path.lineTo(16.5, 20);
            path.lineTo(17.5, 6.5);
            return path;
        }());
        p->drawLine(QPointF(9.5, 6.5), QPointF(10, 3.8));
        p->drawLine(QPointF(14.5, 6.5), QPointF(14, 3.8));
        p->drawLine(QPointF(10, 3.8), QPointF(14, 3.8));
    } else if (name == QLatin1String("run")) {
        QPainterPath tri;
        tri.moveTo(7.5, 4.8);
        tri.lineTo(19.5, 12);
        tri.lineTo(7.5, 19.2);
        tri.closeSubpath();
        p->setBrush(colour);
        p->drawPath(tri);
    } else if (name == QLatin1String("cancel")) {
        p->drawLine(QPointF(6, 6), QPointF(18, 18));
        p->drawLine(QPointF(18, 6), QPointF(6, 18));
    } else if (name == QLatin1String("host")) {
        p->drawRoundedRect(QRectF(3, 4.5, 18, 12), 2, 2);
        p->drawLine(QPointF(8.5, 20), QPointF(15.5, 20));
        p->drawLine(QPointF(12, 16.5), QPointF(12, 20));
    } else if (name == QLatin1String("module")) {
        p->drawRoundedRect(QRectF(3.5, 3.5, 7.5, 7.5), 1.6, 1.6);
        p->drawRoundedRect(QRectF(13, 3.5, 7.5, 7.5), 1.6, 1.6);
        p->drawRoundedRect(QRectF(3.5, 13, 7.5, 7.5), 1.6, 1.6);
        p->drawRoundedRect(QRectF(13, 13, 7.5, 7.5), 1.6, 1.6);
    } else if (name == QLatin1String("package")) {
        QPainterPath box;
        box.moveTo(12, 3);
        box.lineTo(20.5, 7.5);
        box.lineTo(20.5, 16.5);
        box.lineTo(12, 21);
        box.lineTo(3.5, 16.5);
        box.lineTo(3.5, 7.5);
        box.closeSubpath();
        p->drawPath(box);
        p->drawLine(QPointF(3.5, 7.5), QPointF(12, 12));
        p->drawLine(QPointF(20.5, 7.5), QPointF(12, 12));
        p->drawLine(QPointF(12, 12), QPointF(12, 21));
    } else if (name == QLatin1String("editor")) {
        p->drawLine(QPointF(4, 20), QPointF(8, 19));
        QPainterPath nib;
        nib.moveTo(7.5, 17.5);
        nib.lineTo(17.5, 4.8);
        nib.lineTo(20.2, 6.9);
        nib.lineTo(10.2, 19.6);
        nib.closeSubpath();
        p->drawPath(nib);
    } else if (name == QLatin1String("system")) {
        p->drawLine(QPointF(4, 7.5), QPointF(20, 7.5));
        p->drawLine(QPointF(4, 16.5), QPointF(20, 16.5));
        p->setBrush(colour);
        p->drawEllipse(QPointF(9, 7.5), 2.6, 2.6);
        p->drawEllipse(QPointF(15.5, 16.5), 2.6, 2.6);
    } else if (name == QLatin1String("branch")) {
        p->setBrush(colour);
        p->drawEllipse(QPointF(7, 5.5), 2.6, 2.6);
        p->drawEllipse(QPointF(7, 18.5), 2.6, 2.6);
        p->drawEllipse(QPointF(17.5, 8.5), 2.6, 2.6);
        p->setBrush(Qt::NoBrush);
        p->drawLine(QPointF(7, 8.1), QPointF(7, 15.9));
        QPainterPath merge;
        merge.moveTo(17.5, 11.1);
        merge.cubicTo(17.5, 15.5, 11, 13.5, 7.6, 17.2);
        p->drawPath(merge);
    } else if (name == QLatin1String("commit")) {
        p->drawLine(QPointF(3, 12), QPointF(8.4, 12));
        p->drawLine(QPointF(15.6, 12), QPointF(21, 12));
        p->drawEllipse(QPointF(12, 12), 3.6, 3.6);
    } else if (name == QLatin1String("push")) {
        p->drawLine(QPointF(12, 20), QPointF(12, 6));
        QPainterPath head;
        head.moveTo(6.5, 11.5);
        head.lineTo(12, 6);
        head.lineTo(17.5, 11.5);
        p->drawPath(head);
    } else if (name == QLatin1String("pull")) {
        p->drawLine(QPointF(12, 4), QPointF(12, 18));
        QPainterPath head;
        head.moveTo(6.5, 12.5);
        head.lineTo(12, 18);
        head.lineTo(17.5, 12.5);
        p->drawPath(head);
    } else if (name == QLatin1String("options")) {
        // A key: options are the knobs that unlock behaviour.
        p->drawEllipse(QPointF(8, 9), 4.6, 4.6);
        p->drawLine(QPointF(11.3, 12.3), QPointF(20, 21));
        p->drawLine(QPointF(17.5, 18.5), QPointF(15.5, 20.5));
        p->drawLine(QPointF(20, 21), QPointF(18, 23));
    } else if (name == QLatin1String("broom")) {
        p->drawLine(QPointF(16.5, 4), QPointF(10.5, 10));
        QPainterPath head;
        head.moveTo(8, 11.5);
        head.lineTo(13, 16.5);
        head.lineTo(9.5, 20.5);
        head.lineTo(4, 15);
        head.closeSubpath();
        p->drawPath(head);
    } else if (name == QLatin1String("undo")) {
        // A hooked arrow turning back on itself.
        QPainterPath arc;
        arc.moveTo(5, 9.5);
        arc.lineTo(14.5, 9.5);
        arc.cubicTo(18.5, 9.5, 20.5, 12, 20.5, 14.75);
        arc.cubicTo(20.5, 17.5, 18.5, 20, 14.5, 20);
        arc.lineTo(9, 20);
        p->drawPath(arc);
        QPainterPath head;
        head.moveTo(9, 5.5);
        head.lineTo(5, 9.5);
        head.lineTo(9, 13.5);
        p->drawPath(head);
    } else if (name == QLatin1String("merge")) {
        p->setBrush(colour);
        p->drawEllipse(QPointF(7, 5.5), 2.6, 2.6);
        p->drawEllipse(QPointF(7, 18.5), 2.6, 2.6);
        p->drawEllipse(QPointF(17.5, 18.5), 2.6, 2.6);
        p->setBrush(Qt::NoBrush);
        p->drawLine(QPointF(7, 8.1), QPointF(7, 15.9));
        QPainterPath in;
        in.moveTo(7.4, 8.2);
        in.cubicTo(8.5, 13, 17.5, 11, 17.5, 15.9);
        p->drawPath(in);
    } else if (name == QLatin1String("history")) {
        p->drawArc(QRectF(4, 4, 16, 16), 200 * 16, -310 * 16);
        QPainterPath head;
        head.moveTo(3.2, 6.8);
        head.lineTo(4.6, 9.6);
        head.lineTo(7.6, 8.6);
        p->drawPath(head);
        p->drawLine(QPointF(12, 7.5), QPointF(12, 12));
        p->drawLine(QPointF(12, 12), QPointF(15, 14));
    } else if (name == QLatin1String("check")) {
        QPainterPath tick;
        tick.moveTo(4.5, 12.5);
        tick.lineTo(9.5, 17.5);
        tick.lineTo(19.5, 6.5);
        p->drawPath(tick);
    } else if (name == QLatin1String("compare")) {
        // Two opposed arrows: this side against that side.
        p->drawLine(QPointF(4, 8), QPointF(19, 8));
        p->drawPolyline(QPolygonF({ QPointF(15.5, 4.5), QPointF(19, 8), QPointF(15.5, 11.5) }));
        p->drawLine(QPointF(20, 16), QPointF(5, 16));
        p->drawPolyline(QPolygonF({ QPointF(8.5, 12.5), QPointF(5, 16), QPointF(8.5, 19.5) }));
    } else if (name == QLatin1String("monitor")) {
        // A pulse trace.
        p->drawPolyline(QPolygonF({ QPointF(2.5, 12.5), QPointF(7, 12.5), QPointF(9.5, 6),
            QPointF(13.5, 18.5), QPointF(16, 12.5), QPointF(21.5, 12.5) }));
    } else if (name == QLatin1String("services")) {
        // A cog: a hub with eight teeth.
        p->drawEllipse(QPointF(12, 12), 4.2, 4.2);
        for (int i = 0; i < 8; ++i) {
            const double a = i * M_PI / 4;
            p->drawLine(QPointF(12 + 6.6 * std::cos(a), 12 + 6.6 * std::sin(a)),
                QPointF(12 + 9.2 * std::cos(a), 12 + 9.2 * std::sin(a)));
        }
    } else if (name == QLatin1String("stop")) {
        p->drawRoundedRect(QRectF(6.5, 6.5, 11, 11), 1.5, 1.5);
    } else if (name == QLatin1String("theme")) {
        p->drawEllipse(QPointF(12, 12), 7.5, 7.5);
        QPainterPath half;
        half.moveTo(12, 4.5);
        half.arcTo(QRectF(4.5, 4.5, 15, 15), 90, -180);
        half.closeSubpath();
        p->setBrush(colour);
        p->setPen(Qt::NoPen);
        p->drawPath(half);
    }
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────────

const ThemeColors &Theme::colors()
{
    return g_colors;
}

bool Theme::isDark()
{
    return g_colors.dark;
}

QString Theme::currentId()
{
    return g_id;
}

QString Theme::savedId()
{
    return QSettings().value(kThemeKey, kSystemId).toString();
}

void Theme::saveId(const QString &id)
{
    QSettings().setValue(kThemeKey, id);
}

const QVector<ThemeRole> &Theme::roles()
{
    // The order is also the column order of the preset tables above.
    static const QVector<ThemeRole> roles {
        { "window", "Surfaces", "Window", "Page background behind the cards",
            &ThemeColors::window },
        { "surface", "Surfaces", "Cards and inputs", "Cards, lists, text fields, buttons",
            &ThemeColors::surface },
        { "surfaceAlt", "Surfaces", "Alternate rows", "Every other row, and hover",
            &ThemeColors::surfaceAlt },
        { "surfaceSunken", "Surfaces", "Sunken", "Column headers, pressed buttons",
            &ThemeColors::surfaceSunken },
        { "text", "Text", "Body text", "Almost all text", &ThemeColors::text },
        { "textMuted", "Text", "Muted text", "Secondary details, inactive tabs",
            &ThemeColors::textMuted },
        { "heading", "Text", "Headings", "Titles in the detail panes", &ThemeColors::heading },
        { "textOnBrand", "Text", "Text on accent", "Labels on primary buttons",
            &ThemeColors::textOnBrand },
        { "brand", "Accent", "Accent", "Primary buttons, active tab, focus, checkboxes",
            &ThemeColors::brand },
        { "brandHover", "Accent", "Accent hover", "Primary buttons under the mouse",
            &ThemeColors::brandHover },
        { "primary", "Accent", "Accent pressed", "Primary buttons while pressed",
            &ThemeColors::primary },
        { "accent", "Accent", "Highlight", "Progress bars, section labels, log commands",
            &ThemeColors::accent },
        { "secondary", "Accent", "Secondary", "Visited links, inline code",
            &ThemeColors::secondary },
        { "amber", "Accent", "Attention", "Unsaved changes, current generation",
            &ThemeColors::amber },
        { "line", "Lines", "Borders", "Card and list outlines", &ThemeColors::line },
        { "lineStrong", "Lines", "Strong borders", "Inputs and buttons",
            &ThemeColors::lineStrong },
        { "selectionBg", "Selection", "Selection", "Selected rows and text",
            &ThemeColors::selectionBg },
        { "selectionText", "Selection", "Selected text", "Text on a selection",
            &ThemeColors::selectionText },
        { "success", "Status", "Success", "Running services, finished commands",
            &ThemeColors::success },
        { "danger", "Status", "Danger", "Failures and destructive actions",
            &ThemeColors::danger },
        { "ink", "Tooltips", "Tooltip background", "Hover tips", &ThemeColors::ink },
        { "lightBlue", "Tooltips", "Tooltip text", "Hover tips", &ThemeColors::lightBlue },
    };
    return roles;
}

QVector<ThemePreset> Theme::builtInThemes()
{
    return {
        { kSystemId, QObject::tr("System"), systemPrefersDark() ? darkColors() : lightColors() },
        { QStringLiteral("light"), QObject::tr("JR-IT Light"), lightColors() },
        { QStringLiteral("dark"), QObject::tr("JR-IT Dark"), darkColors() },
        { QStringLiteral("mint"), QObject::tr("Mint"), mintColors() },
        { QStringLiteral("solarized-light"), QObject::tr("Solarized Light"),
            solarizedLightColors() },
        { QStringLiteral("nord"), QObject::tr("Nord"), nordColors() },
        { QStringLiteral("gruvbox-dark"), QObject::tr("Gruvbox Dark"), gruvboxDarkColors() },
        { QStringLiteral("graphite"), QObject::tr("Graphite"), graphiteColors() },
        { QStringLiteral("crimson"), QObject::tr("Crimson"), crimsonColors() },
    };
}

QVector<ThemePreset> Theme::customThemes()
{
    QVector<ThemePreset> out;
    for (const QJsonValue &value : storedCustomThemes()) {
        ThemePreset preset;
        preset.colors = fromJson(value.toObject(), &preset.name);
        if (preset.name.isEmpty())
            continue;
        preset.id = customId(preset.name);
        preset.custom = true;
        out.append(preset);
    }
    return out;
}

bool Theme::find(const QString &id, ThemePreset *out)
{
    const QVector<ThemePreset> all = builtInThemes() + customThemes();
    for (const ThemePreset &preset : all) {
        if (preset.id == id) {
            if (out)
                *out = preset;
            return true;
        }
    }
    return false;
}

QString Theme::customId(const QString &name)
{
    return kCustomPrefix + name;
}

bool Theme::isBuiltInName(const QString &name)
{
    for (const ThemePreset &preset : builtInThemes()) {
        if (preset.name.compare(name.trimmed(), Qt::CaseInsensitive) == 0
            || preset.id.compare(name.trimmed(), Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

QString Theme::saveCustomTheme(const QString &name, const ThemeColors &colors)
{
    const QString trimmed = name.trimmed();
    QJsonArray themes = storedCustomThemes();
    const QJsonObject entry = toJson(trimmed, colors);
    bool replaced = false;
    for (int i = 0; i < themes.size(); ++i) {
        if (themes[i].toObject().value(QLatin1String("name")).toString() == trimmed) {
            themes[i] = entry;
            replaced = true;
        }
    }
    if (!replaced)
        themes.append(entry);
    storeCustomThemes(themes);
    return customId(trimmed);
}

void Theme::removeCustomTheme(const QString &name)
{
    QJsonArray themes = storedCustomThemes();
    for (int i = themes.size() - 1; i >= 0; --i) {
        if (themes[i].toObject().value(QLatin1String("name")).toString() == name)
            themes.removeAt(i);
    }
    storeCustomThemes(themes);
}

QJsonObject Theme::toJson(const QString &name, const ThemeColors &colors)
{
    QJsonObject palette;
    for (const ThemeRole &role : roles())
        palette.insert(QLatin1String(role.key), (colors.*role.member).name());
    return {
        { QStringLiteral("name"), name },
        { QStringLiteral("dark"), colors.dark },
        { QStringLiteral("colors"), palette },
    };
}

ThemeColors Theme::fromJson(const QJsonObject &object, QString *name)
{
    const bool dark = object.value(QLatin1String("dark")).toBool();
    ThemeColors c = dark ? darkColors() : lightColors();
    const QJsonObject palette = object.value(QLatin1String("colors")).toObject();
    for (const ThemeRole &role : roles()) {
        const QColor colour = QColor::fromString(palette.value(QLatin1String(role.key)).toString());
        if (colour.isValid())
            c.*role.member = colour;
    }
    if (name)
        *name = object.value(QLatin1String("name")).toString().trimmed();
    return c;
}

bool Theme::brandFontAvailable()
{
    static const bool available
        = QFontDatabase::families().contains(QStringLiteral("Manrope"), Qt::CaseInsensitive);
    return available;
}

QString Theme::uiFontFamily()
{
    if (brandFontAvailable())
        return QStringLiteral("Manrope");
    // Closest widely-installed geometric sans faces, then whatever exists.
    const QStringList families = QFontDatabase::families();
    for (const QString &candidate : { QStringLiteral("Inter"), QStringLiteral("Cantarell"),
             QStringLiteral("Noto Sans"), QStringLiteral("DejaVu Sans") }) {
        if (families.contains(candidate, Qt::CaseInsensitive))
            return candidate;
    }
    return QApplication::font().family();
}

QString Theme::monoFontFamily()
{
    const QStringList families = QFontDatabase::families();
    for (const QString &candidate : { QStringLiteral("JetBrains Mono"),
             QStringLiteral("Fira Code"), QStringLiteral("Fira Mono"),
             QStringLiteral("Source Code Pro"), QStringLiteral("Noto Sans Mono"),
             QStringLiteral("DejaVu Sans Mono") }) {
        if (families.contains(candidate, Qt::CaseInsensitive))
            return candidate;
    }
    return QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
}

void Theme::apply(QApplication *app, const QString &id)
{
    systemPrefersDark();   // capture the platform palette before replacing it

    ThemePreset preset;
    if (!find(id, &preset))
        find(kSystemId, &preset);
    g_id = preset.id;
    g_colors = preset.colors;
    const ThemeColors &c = g_colors;

    static bool styleInstalled = false;
    if (!styleInstalled) {
        app->setStyle(new BrandStyle);
        styleInstalled = true;
    }

    QFont uiFont(uiFontFamily());
    uiFont.setPointSizeF(app->font().pointSizeF() > 0 ? app->font().pointSizeF() : 10.0);
    app->setFont(uiFont);

    QPalette p;
    p.setColor(QPalette::Window, c.window);
    p.setColor(QPalette::WindowText, c.text);
    p.setColor(QPalette::Base, c.surface);
    p.setColor(QPalette::AlternateBase, c.surfaceAlt);
    p.setColor(QPalette::Text, c.text);
    p.setColor(QPalette::PlaceholderText, c.textMuted);
    p.setColor(QPalette::Button, c.surface);
    p.setColor(QPalette::ButtonText, c.text);
    p.setColor(QPalette::BrightText, c.amber);
    p.setColor(QPalette::Highlight, c.selectionBg);
    p.setColor(QPalette::HighlightedText, c.selectionText);
    p.setColor(QPalette::Link, c.brand);
    p.setColor(QPalette::LinkVisited, c.secondary);
    p.setColor(QPalette::ToolTipBase, c.ink);
    p.setColor(QPalette::ToolTipText, c.lightBlue);
    p.setColor(QPalette::Mid, c.line);
    p.setColor(QPalette::Dark, c.lineStrong);
    p.setColor(QPalette::Shadow, c.ink);
    p.setColor(QPalette::Disabled, QPalette::Text, c.textMuted);
    p.setColor(QPalette::Disabled, QPalette::WindowText, c.textMuted);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, c.textMuted);
    app->setPalette(p);

    app->setStyleSheet(styleSheet(c));
}

// ─────────────────────────────────────────────────────────────────────────────

QString Theme::styleSheet(const ThemeColors &c)
{
    const QString mono = monoFontFamily();

    QString qss = QStringLiteral(R"QSS(
/* ── Base ─────────────────────────────────────────────────────────────── */
QWidget {
    color: %TEXT%;
}
QMainWindow, QDialog, QScrollArea, QScrollArea > QWidget > QWidget {
    background: %WINDOW%;
}
QToolTip {
    background: %INK%;
    color: %LIGHTBLUE%;
    border: 1px solid %LINESTRONG%;
    border-radius: 6px;
    padding: 5px 8px;
}

/* ── Menu bar ─────────────────────────────────────────────────────────── */
QMenuBar {
    background: %SURFACE%;
    border-bottom: 1px solid %LINE%;
    padding: 3px 6px;
}
QMenuBar::item {
    padding: 5px 11px;
    border-radius: 6px;
    background: transparent;
}
QMenuBar::item:selected  { background: %SELBG%; color: %SELTEXT%; }
QMenu {
    background: %SURFACE%;
    border: 1px solid %LINE%;
    border-radius: 9px;
    padding: 6px;
}
QMenu::item { padding: 7px 22px 7px 14px; border-radius: 6px; }
QMenu::item:selected  { background: %SELBG%; color: %SELTEXT%; }
QMenu::item:disabled  { color: %MUTED%; }
QMenu::separator { height: 1px; background: %LINE%; margin: 5px 8px; }

/* ── Tabs ─────────────────────────────────────────────────────────────── */
QTabWidget::pane {
    border: none;
    background: %WINDOW%;
    top: 0px;
}
QTabBar { qproperty-drawBase: 0; background: transparent; }
QTabBar::tab {
    background: transparent;
    color: %MUTED%;
    border: none;
    border-bottom: 2px solid transparent;
    padding: 9px 16px;
    margin-right: 2px;
    font-weight: 600;
}
QTabBar::tab:hover    { color: %TEXT%; }
QTabBar::tab:selected {
    color: %BRAND%;
    border-bottom: 2px solid %BRAND%;
}

/* ── Cards (group boxes) ──────────────────────────────────────────────── */
QGroupBox {
    background: %SURFACE%;
    border: 1px solid %LINE%;
    border-radius: 10px;
    margin-top: 0px;
    padding: 36px 16px 14px 16px;
    font-weight: 700;
}
/* The heading sits inside the card rather than on its border. Qt ignores
   font rules on ::title, so its size comes from the box's own font. */
QGroupBox::title {
    subcontrol-origin: border;
    subcontrol-position: top left;
    left: 16px;
    top: 13px;
    padding: 0px;
    color: %BRAND%;
    background: transparent;
}

/* Stat tiles on the Monitoring tab: a card without a heading. */
QFrame[tile="true"] {
    background: %SURFACE%;
    border: 1px solid %LINE%;
    border-radius: 10px;
}

/* ── Buttons ──────────────────────────────────────────────────────────── */
QPushButton {
    background: %SURFACE%;
    color: %TEXT%;
    border: 1px solid %LINESTRONG%;
    border-radius: 7px;
    padding: 6px 14px;
    font-weight: 600;
    min-height: 17px;
}
QPushButton:hover    { border-color: %BRAND%; color: %BRAND%; }
QPushButton:pressed  { background: %SUNKEN%; }
QPushButton:disabled { color: %MUTED%; border-color: %LINE%; background: transparent; }
QPushButton:focus    { border-color: %BRAND%; }

QPushButton[primary="true"] {
    background: %BRAND%;
    color: %ONBRAND%;
    border: 1px solid %BRAND%;
}
QPushButton[primary="true"]:hover    { background: %BRANDHOVER%; border-color: %BRANDHOVER%; }
QPushButton[primary="true"]:pressed  { background: %PRIMARY%; }
QPushButton[primary="true"]:disabled { background: %LINE%; border-color: %LINE%; color: %MUTED%; }

QPushButton[danger="true"]:hover { border-color: %DANGER%; color: %DANGER%; }

/* ── Text inputs ──────────────────────────────────────────────────────── */
QLineEdit, QSpinBox, QComboBox, QPlainTextEdit, QTextBrowser, QTextEdit {
    background: %SURFACE%;
    border: 1px solid %LINESTRONG%;
    border-radius: 7px;
    padding: 5px 9px;
    selection-background-color: %SELBG%;
    selection-color: %SELTEXT%;
}
QLineEdit:focus, QSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus {
    border-color: %BRAND%;
}
QLineEdit:disabled, QSpinBox:disabled, QComboBox:disabled {
    background: %SUNKEN%; color: %MUTED%;
}
QComboBox::drop-down { border: none; width: 24px; background: transparent; }
QComboBox::down-arrow { image: url("%CHEVRONDOWN%"); width: 20px; height: 20px; }
QComboBox QAbstractItemView {
    background: %SURFACE%;
    border: 1px solid %LINE%;
    border-radius: 8px;
    padding: 4px;
    selection-background-color: %SELBG%;
    selection-color: %SELTEXT%;
    outline: none;
}
QSpinBox::up-button, QSpinBox::down-button {
    width: 18px; border: none; background: transparent; subcontrol-origin: border;
}
QSpinBox::up-button   { subcontrol-position: top right; }
QSpinBox::down-button { subcontrol-position: bottom right; }
QSpinBox::up-arrow    { image: url("%CHEVRONUP%");   width: 16px; height: 16px; }
QSpinBox::down-arrow  { image: url("%CHEVRONDOWN%"); width: 16px; height: 16px; }

/* ── Item views ───────────────────────────────────────────────────────── */
QTreeWidget, QTreeView, QTableWidget, QTableView, QListWidget, QListView {
    background: %SURFACE%;
    alternate-background-color: %SURFACEALT%;
    border: 1px solid %LINE%;
    border-radius: 9px;
    outline: none;
    selection-background-color: %SELBG%;
    selection-color: %SELTEXT%;
}
QTreeView::item, QTableView::item, QListView::item {
    padding: 4px 2px;
    border: none;
}
QTreeView::item:hover, QTableView::item:hover, QListView::item:hover {
    background: %SURFACEALT%;
}
QTreeView::item:selected, QTableView::item:selected, QListView::item:selected {
    background: %SELBG%;
    color: %SELTEXT%;
}
QHeaderView { background: transparent; }
QHeaderView::section {
    background: %SUNKEN%;
    color: %MUTED%;
    border: none;
    border-bottom: 1px solid %LINE%;
    border-right: 1px solid %LINE%;
    padding: 6px 8px;
    font-size: 10px;
    font-weight: 800;
    text-transform: uppercase;
}
QHeaderView::section:last { border-right: none; }
QTableCornerButton::section { background: %SUNKEN%; border: none; }

/* ── Scroll bars ──────────────────────────────────────────────────────── */
QScrollBar:vertical   { background: transparent; width: 11px; margin: 2px; }
QScrollBar:horizontal { background: transparent; height: 11px; margin: 2px; }
QScrollBar::handle:vertical, QScrollBar::handle:horizontal {
    background: %SCROLL%;
    border-radius: 4px;
    min-height: 28px;
    min-width: 28px;
}
QScrollBar::handle:hover { background: %SCROLLHOVER%; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

/* ── Splitters, frames, misc ──────────────────────────────────────────── */
QSplitter::handle { background: transparent; }
QSplitter::handle:horizontal { width: 7px; }
QSplitter::handle:vertical   { height: 7px; }

QProgressBar {
    background: %SUNKEN%;
    border: none;
    border-radius: 4px;
    height: 7px;
    text-align: center;
    color: transparent;
}
QProgressBar::chunk { background: %ACCENT%; border-radius: 4px; }

QStatusBar {
    background: %SURFACE%;
    border-top: 1px solid %LINE%;
    color: %MUTED%;
}
QStatusBar::item { border: none; }

QDockWidget {
    titlebar-close-icon: none;
    titlebar-normal-icon: none;
}
QDockWidget::title {
    background: %SUNKEN%;
    color: %MUTED%;
    padding: 7px 12px;
    border-top: 1px solid %LINE%;
    font-size: 10px;
    font-weight: 800;
    text-transform: uppercase;
}

QCheckBox, QRadioButton { spacing: 7px; background: transparent; }
QCheckBox:disabled, QRadioButton:disabled { color: %MUTED%; }

QLabel { background: transparent; }
QLabel[eyebrow="true"] {
    color: %ACCENT%;
    font-size: 10px;
    font-weight: 800;
    text-transform: uppercase;
}

/* Monospace surfaces: the log and the Nix editor. */
QPlainTextEdit[mono="true"] {
    font-family: "%MONO%";
    background: %CODEBG%;
    border: 1px solid %LINE%;
    border-radius: 9px;
    padding: 8px;
}
)QSS");

    const QHash<QString, QString> tokens {
        { QStringLiteral("%TEXT%"), c.text.name() },
        { QStringLiteral("%MUTED%"), c.textMuted.name() },
        { QStringLiteral("%WINDOW%"), c.window.name() },
        { QStringLiteral("%SURFACE%"), c.surface.name() },
        { QStringLiteral("%SURFACEALT%"), c.surfaceAlt.name() },
        { QStringLiteral("%SUNKEN%"), c.surfaceSunken.name() },
        { QStringLiteral("%LINE%"), c.line.name() },
        { QStringLiteral("%LINESTRONG%"), c.lineStrong.name() },
        { QStringLiteral("%BRAND%"), c.brand.name() },
        { QStringLiteral("%BRANDHOVER%"), c.brandHover.name() },
        { QStringLiteral("%PRIMARY%"), c.primary.name() },
        { QStringLiteral("%ACCENT%"), c.accent.name() },
        { QStringLiteral("%AMBER%"), c.amber.name() },
        { QStringLiteral("%INK%"), c.ink.name() },
        { QStringLiteral("%LIGHTBLUE%"), c.lightBlue.name() },
        { QStringLiteral("%ONBRAND%"), c.textOnBrand.name() },
        { QStringLiteral("%SELBG%"), c.selectionBg.name() },
        { QStringLiteral("%SELTEXT%"), c.selectionText.name() },
        { QStringLiteral("%DANGER%"), c.danger.name() },
        { QStringLiteral("%SCROLL%"), rgba(c.textMuted, c.dark ? 0.45 : 0.35) },
        { QStringLiteral("%SCROLLHOVER%"), rgba(c.brand, 0.65) },
        { QStringLiteral("%CODEBG%"), c.dark ? c.surfaceSunken.name() : c.surface.name() },
        { QStringLiteral("%MONO%"), mono },
        { QStringLiteral("%CHEVRONDOWN%"), chevronPath(Qt::DownArrow, c.textMuted) },
        { QStringLiteral("%CHEVRONUP%"), chevronPath(Qt::UpArrow, c.textMuted) },
    };

    for (auto it = tokens.constBegin(); it != tokens.constEnd(); ++it)
        qss.replace(it.key(), it.value());
    return qss;
}

QString Theme::richTextCss()
{
    const ThemeColors &c = g_colors;
    return QStringLiteral(R"CSS(
body   { color: %1; font-size: 10pt; }
h3     { color: %2; font-size: 13pt; margin: 0 0 6px 0; }
b      { color: %2; }
code   { font-family: "%3"; color: %4; }
a      { color: %5; text-decoration: none; }
small  { color: %6; }
i      { color: %6; }
ul     { margin-left: 6px; }
)CSS")
        .arg(c.text.name(), c.heading.name(), monoFontFamily(),
            c.dark ? c.accent.name() : c.secondary.name(), c.brand.name(), c.textMuted.name());
}

// ─────────────────────────────────────────────────────────────────────────────

QPixmap Theme::logoPixmap(int size, qreal devicePixelRatio)
{
    const int pixels = int(size * devicePixelRatio);
    QPixmap pm(pixels, pixels);
    pm.setDevicePixelRatio(devicePixelRatio);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QString path = logoSource();
    if (path.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive)) {
        QSvgRenderer(path).render(&p, QRectF(0, 0, size, size));
    } else {
        const QImage image(path);
        if (!image.isNull())
            p.drawImage(QRectF(0, 0, size, size),
                image.scaled(pixels, pixels, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    return pm;
}

QIcon Theme::logo()
{
    QIcon out;
    for (int size : { 16, 24, 32, 48, 64, 128 })
        out.addPixmap(logoPixmap(size));
    return out;
}

QIcon Theme::icon(const QString &name, const QColor &colour)
{
    const QColor stroke = colour.isValid() ? colour : g_colors.text;

    QIcon out;
    for (int size : { 16, 20, 24, 32 }) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paintIcon(&p, name, stroke, size);
        out.addPixmap(pm, QIcon::Normal);

        QPixmap disabled(size, size);
        disabled.fill(Qt::transparent);
        QPainter dp(&disabled);
        paintIcon(&dp, name, g_colors.textMuted, size);
        out.addPixmap(disabled, QIcon::Disabled);
    }
    return out;
}

QString Theme::logoSource()
{
    // An explicit override wins, so a different logo can be dropped in without
    // rebuilding. Otherwise use the artwork compiled into the binary.
    static const QString resolved = [] {
        const QByteArray override = qgetenv("NIXOS_MANAGER_LOGO");
        if (!override.isEmpty()) {
            const QString path = QString::fromLocal8Bit(override);
            if (QFileInfo::exists(path))
                return path;
            qWarning("NIXOS_MANAGER_LOGO points at %s, which does not exist",
                qPrintable(path));
        }
#ifdef NIXOS_MANAGER_LOGO_RESOURCE
        return QStringLiteral(NIXOS_MANAGER_LOGO_RESOURCE);
#else
        return QString();
#endif
    }();
    return resolved;
}

QString Theme::chevronPath(Qt::ArrowType direction, const QColor &colour)
{
    const QString dir
        = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
              .absoluteFilePath(QStringLiteral("ui"));
    QDir().mkpath(dir);

    const QString name = QStringLiteral("chevron-%1-%2.png")
                             .arg(int(direction))
                             .arg(colour.name(QColor::HexRgb).mid(1));
    const QString path = QDir(dir).absoluteFilePath(name);
    if (QFileInfo::exists(path))
        return path;

    constexpr int kSize = 20;
    QPixmap pm(kSize, kSize);
    pm.fill(Qt::transparent);
    {
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(colour, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.translate(kSize / 2.0, kSize / 2.0);
        switch (direction) {
        case Qt::UpArrow:
            p.rotate(180);
            break;
        case Qt::LeftArrow:
            p.rotate(90);
            break;
        case Qt::RightArrow:
            p.rotate(-90);
            break;
        default:
            break;
        }
        QPainterPath chevron;
        chevron.moveTo(-3.6, -1.8);
        chevron.lineTo(0, 1.8);
        chevron.lineTo(3.6, -1.8);
        p.drawPath(chevron);
    }
    pm.save(path, "PNG");
    return path;
}

QIcon Theme::dot(const QColor &colour)
{
    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(colour);
    p.drawEllipse(QPointF(6, 6), 3.6, 3.6);
    return QIcon(pm);
}

void Theme::makePrimary(QWidget *button, bool primary)
{
    if (!button)
        return;
    button->setProperty("primary", primary);
    button->style()->unpolish(button);
    button->style()->polish(button);
}

void Theme::makeEyebrow(QLabel *label)
{
    if (!label)
        return;
    label->setProperty("eyebrow", true);
    label->style()->unpolish(label);
    label->style()->polish(label);
}

} // namespace nixm
