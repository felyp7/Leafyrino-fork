#include "widgets/settingspages/ForserinoPage.hpp"

#include "Application.hpp"
#include "common/Version.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "singletons/Settings.hpp"
#include "widgets/BaseWindow.hpp"
#include "widgets/helper/Line.hpp"
#include "widgets/settingspages/CustomWidgets.hpp"
#include "widgets/settingspages/GeneralPageView.hpp"
#include "widgets/settingspages/SettingWidget.hpp"

#include <QDesktopServices>
#include <QFileDialog>
#include <QFontDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <functional>
#include <vector>

namespace chatterino {

namespace {

class NoWheelSlider : public QSlider
{
public:
    using QSlider::QSlider;

protected:
    void wheelEvent(QWheelEvent *event) override
    {
        event->ignore();  // let the scroll area handle it
    }
};

/// Draws a row of color swatches. With a gap of 0 the swatches touch, which
/// looks like a smooth gradient.
class PreviewStrip : public QWidget
{
public:
    explicit PreviewStrip(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        this->setFixedHeight(28);
        this->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setColors(std::vector<QColor> colors, qreal gap)
    {
        this->colors_ = std::move(colors);
        this->gap_ = gap;
        this->update();
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override
    {
        if (this->colors_.empty())
        {
            return;
        }

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, this->gap_ > 0);
        painter.setPen(Qt::NoPen);

        const auto count = static_cast<qreal>(this->colors_.size());
        const qreal w = (this->width() - this->gap_ * (count - 1)) / count;
        const qreal radius = this->gap_ > 0 ? 3 : 0;

        for (size_t i = 0; i < this->colors_.size(); ++i)
        {
            painter.setBrush(this->colors_[i]);
            painter.drawRoundedRect(QRectF(static_cast<qreal>(i) * (w + this->gap_),
                                           0, w, this->height()),
                                    radius, radius);
        }
    }

private:
    std::vector<QColor> colors_;
    qreal gap_ = 3;
};

/// Adds one "label | slider | number | Reset" row to the page.
///
/// The slider and the spin box edit the same setting and stay in sync.
/// `isEnabled` decides whether the row is usable; it is re-checked whenever
/// one of the `dependsOn` settings changes.
///
/// SettingWidget::conditionallyEnabledBy() can't combine conditions (the last
/// change wins), which is why this does its own enabling.
QWidget *addSliderRow(GeneralPageView &layout, const QString &labelText,
                      IntSetting &setting, int min, int max, int defaultValue,
                      std::function<bool()> isEnabled,
                      const std::vector<BoolSetting *> &dependsOn,
                      pajlada::Signals::SignalHolder &holder)
{
    auto *row = new QWidget;
    auto *box = new QHBoxLayout(row);
    box->setContentsMargins(0, 0, 0, 0);

    // The other SettingWidgets append ":" to their labels, so do the same
    auto *label = new QLabel(labelText + ":");
    label->setMinimumWidth(220);

    auto *slider = new NoWheelSlider(Qt::Horizontal);
    slider->setRange(min, max);

    auto *spin = new SpinBox;  // same spin box intInput() uses
    spin->setRange(min, max);
    spin->setFixedWidth(70);

    auto *reset = new SPushButton("Reset");

    box->addWidget(label);
    box->addWidget(slider, 1);
    box->addWidget(spin);
    box->addWidget(reset);

    // Initial value (set before connecting so nothing is written back)
    const int initial = std::clamp(setting.getValue(), min, max);
    slider->setValue(initial);
    spin->setValue(initial);

    // Keep slider and spin box in sync. Qt does not emit valueChanged when the
    // value is unchanged, so this does not loop.
    QObject::connect(slider, &QSlider::valueChanged, spin, &QSpinBox::setValue);
    QObject::connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), slider,
                     &QSlider::setValue);

    // Widget -> setting
    QObject::connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), row,
                     [&setting](int value) {
                         setting.setValue(value);
                     });

    // Setting -> widget (if it changes somewhere else)
    setting.connect(
        [spin](const int &value, const auto &) {
            if (spin->value() != value)
            {
                spin->setValue(value);
            }
        },
        holder, false);

    // Reset
    QObject::connect(reset, &QPushButton::clicked, row,
                     [spin, defaultValue] {
                         spin->setValue(defaultValue);
                     });

    // Grey the row out when it has no effect
    auto updateEnabled = [row, isEnabled] {
        row->setEnabled(isEnabled());
    };
    updateEnabled();
    auto onChange = [updateEnabled](const bool &, const auto &) {
        updateEnabled();
    };
    for (auto *dependency : dependsOn)
    {
        dependency->connect(onChange, holder, false);
    }

    // Passing keywords makes the row show up in the settings search
    layout.addWidget(row, QStringList{labelText});
    return row;
}

/// Adds the live preview: a strip showing what the current settings produce,
/// plus a note if the custom palette needs attention.
///
/// Normally it shows the next 15 colors. With a blended palette it shows one
/// full cycle (up to 60 steps) as a smooth strip.
QWidget *addPreviewRow(GeneralPageView &layout,
                       pajlada::Signals::SignalHolder &holder)
{
    auto *row = new QWidget;
    auto *box = new QVBoxLayout(row);
    box->setContentsMargins(0, 0, 0, 0);

    auto *strip = new PreviewStrip;
    auto *note = new QLabel;
    note->setWordWrap(true);
    note->setVisible(false);

    box->addWidget(strip);
    box->addWidget(note);

    constexpr int COUNT = 15;
    constexpr int MAX_BLEND_SWATCHES = 60;

    auto refresh = [strip, note] {
        auto &s = *getSettings();
        const bool prime = s.rainbowMessagesPrime.getValue();
        const bool customOn = s.rainbowCustomPalette.getValue();
        const bool blendWanted = customOn && s.rainbowPaletteBlend.getValue();
        const bool blendWorks = blendWanted && prime;

        std::vector<RainbowPaletteEntry> palette;
        int skipped = 0;
        if (customOn)
        {
            palette = TwitchIrcServer::parseRainbowPalette(
                s.rainbowPalette.getValue(), prime, &skipped);
        }

        std::vector<QColor> colors;
        qreal gap = 3;

        if (!palette.empty() && blendWorks)
        {
            const int steps =
                std::max(1, s.rainbowPaletteBlendSteps.getValue());
            const int total = static_cast<int>(palette.size()) * steps;
            const int shown = std::min(total, MAX_BLEND_SWATCHES);
            colors.reserve(static_cast<size_t>(shown));
            for (int i = 0; i < shown; ++i)
            {
                colors.push_back(TwitchIrcServer::blendedPaletteColor(
                    palette, steps, i * total / shown));
            }
            gap = 0;
        }
        else if (!palette.empty())
        {
            for (int i = 0; i < COUNT; ++i)
            {
                colors.push_back(palette[static_cast<size_t>(i) % palette.size()]
                                     .display);
            }
        }
        else if (prime)
        {
            // Same math as TwitchIrcServer::colorForChannel
            int hue = s.rainbowStartingHue.getValue();
            const int speed = s.rainbowSpeed.getValue();
            for (int i = 0; i < COUNT; ++i)
            {
                hue = ((hue + speed) % 360 + 360) % 360;
                colors.push_back(QColor::fromHsl(
                    hue, s.rainbowSaturation.getValue(),
                    s.rainbowLight.getValue()));
            }
        }
        else
        {
            const auto &named = TwitchIrcServer::namedRainbowColors();
            for (int i = 0; i < COUNT; ++i)
            {
                colors.push_back(
                    named[static_cast<size_t>(i) % named.size()].display);
            }
        }
        strip->setColors(std::move(colors), gap);

        QString text;
        if (customOn)
        {
            if (palette.empty())
            {
                text =
                    "No usable colors in the palette, so the normal rainbow "
                    "is used instead.";
            }
            else
            {
                if (blendWorks)
                {
                    const int steps =
                        std::max(1, s.rainbowPaletteBlendSteps.getValue());
                    text = QString("One full cycle is %1 messages.")
                               .arg(static_cast<int>(palette.size()) * steps);
                }
                else if (blendWanted)
                {
                    text =
                        "Blending needs true rainbow colors (Twitch Prime or "
                        "Turbo), so the colors are used without blending.";
                }

                if (skipped > 0)
                {
                    if (!text.isEmpty())
                    {
                        text += " ";
                    }
                    text += QString("%1 palette %2 ignored (unknown name, or "
                                    "a hex color without Twitch Prime or "
                                    "Turbo).")
                                .arg(skipped)
                                .arg(skipped == 1 ? "entry was" : "entries were");
                }
            }
        }
        note->setText(text);
        note->setVisible(!text.isEmpty());
    };
    refresh();

    // Repaint whenever anything that affects the colors changes
    auto &s = *getSettings();
    auto onChange = [refresh](const auto &, const auto &) {
        refresh();
    };
    s.rainbowMessagesPrime.connect(onChange, holder, false);
    s.rainbowSpeed.connect(onChange, holder, false);
    s.rainbowStartingHue.connect(onChange, holder, false);
    s.rainbowSaturation.connect(onChange, holder, false);
    s.rainbowLight.connect(onChange, holder, false);
    s.rainbowCustomPalette.connect(onChange, holder, false);
    s.rainbowPalette.connect(onChange, holder, false);
    s.rainbowPaletteBlend.connect(onChange, holder, false);
    s.rainbowPaletteBlendSteps.connect(onChange, holder, false);

    layout.addWidget(row, QStringList{"Preview"});
    return row;
}

}  // namespace

ForserinoPage::ForserinoPage()
{
    auto y = new QVBoxLayout;
    auto x = new QHBoxLayout;
    auto *view = GeneralPageView::withNavigation(this);
    this->view_ = view;
    x->addWidget(view);
    auto z = new QFrame;
    z->setLayout(x);
    y->addWidget(z);
    this->setLayout(y);

    this->initLayout(*view);
}

bool ForserinoPage::filterElements(const QString &query)
{
    if (this->view_)
        return this->view_->filterElements(query) || query.isEmpty();
    else
        return false;
}

void ForserinoPage::initLayout(GeneralPageView &layout)
{
    auto &s = *getSettings();

    // Note: addTitle()/addSubtitle() and most SettingWidget labels add a ":"
    // themselves, so none is written here.
    layout.addTitle("Rainbow username colors");

    layout.addSubtitle("General");

    // Master switch
    SettingWidget::checkbox("Enable rainbow username colors",
                            s.rainbowMessages)
        ->addTo(layout);

    // Only does something while the master switch is on
    SettingWidget::checkbox("Change color after sending instead of before",
                            s.rainbowMethod)
        ->setTooltip("Off: the color is changed first, then the message is "
                     "sent. On: the message is sent immediately and the "
                     "color is changed for the next message.")
        ->conditionallyEnabledBy(s.rainbowMessages)
        ->addTo(layout);

    SettingWidget::checkbox(
        "Use true rainbow colors (requires Twitch Prime or Turbo)",
        s.rainbowMessagesPrime)
        ->setTooltip("Off: only Twitch's named colors are used.")
        ->conditionallyEnabledBy(s.rainbowMessages)
        ->addTo(layout);

    layout.addSubtitle("Colors");

    const std::function<bool()> colorSlidersEnabled = [&s] {
        return s.rainbowMessages.getValue() &&
               s.rainbowMessagesPrime.getValue() &&
               !s.rainbowCustomPalette.getValue();
    };
    const std::vector<BoolSetting *> colorSliderDeps{
        &s.rainbowMessages, &s.rainbowMessagesPrime, &s.rainbowCustomPalette};

    addSliderRow(layout, "Speed (hue increase per message)", s.rainbowSpeed, 1,
                 100, 10, colorSlidersEnabled, colorSliderDeps,
                 this->managedConnections_);
    addSliderRow(layout, "Starting hue (0-359)", s.rainbowStartingHue, 0, 359,
                 0, colorSlidersEnabled, colorSliderDeps,
                 this->managedConnections_);
    addSliderRow(layout, "Saturation (0-255)", s.rainbowSaturation, 0, 255,
                 153, colorSlidersEnabled, colorSliderDeps,
                 this->managedConnections_);
    addSliderRow(layout, "Lightness (0-255)", s.rainbowLight, 0, 255, 128,
                 colorSlidersEnabled, colorSliderDeps,
                 this->managedConnections_);

    layout.addSubtitle("Custom palette");

    SettingWidget::checkbox("Cycle through my own list of colors",
                            s.rainbowCustomPalette)
        ->conditionallyEnabledBy(s.rainbowMessages)
        ->addTo(layout);
    SettingWidget::lineEdit("Palette (comma separated)", s.rainbowPalette,
                            "red, orange_red, dodger_blue")
        ->setTooltip(
            "Colors to cycle through, in order. Use Twitch's color names "
            "(firebrick, red, orange_red, coral, chocolate, golden_rod, "
            "yellow_green, green, spring_green, sea_green, cadet_blue, "
            "dodger_blue, blue, blue_violet, hot_pink) or, with Twitch Prime "
            "or Turbo, hex colors like #ff8800.")
        ->conditionallyEnabledBy(s.rainbowCustomPalette)
        ->addTo(layout);

    SettingWidget::checkbox("Blend smoothly between the colors",
                            s.rainbowPaletteBlend)
        ->setTooltip(
            "Fades from each color into the next one instead of jumping. "
            "Needs true rainbow colors (Twitch Prime or Turbo).")
        ->conditionallyEnabledBy(s.rainbowCustomPalette)
        ->addTo(layout);

    const std::function<bool()> blendStepsEnabled = [&s] {
        return s.rainbowMessages.getValue() &&
               s.rainbowMessagesPrime.getValue() &&
               s.rainbowCustomPalette.getValue() &&
               s.rainbowPaletteBlend.getValue();
    };
    const std::vector<BoolSetting *> blendStepsDeps{
        &s.rainbowMessages, &s.rainbowMessagesPrime, &s.rainbowCustomPalette,
        &s.rainbowPaletteBlend};

    addSliderRow(layout, "Messages per step (1-100)",
                 s.rainbowPaletteBlendSteps, 1, 100, 10, blendStepsEnabled,
                 blendStepsDeps, this->managedConnections_);
    layout.addSubtitle("Preview");
    addPreviewRow(layout, this->managedConnections_);

    layout.addSubtitle("Channels");

    SettingWidget::checkbox("Only use rainbow in these channels",
                            s.allowRainbowChannels)
        ->addTo(layout);
    SettingWidget::lineEdit("Channels (comma separated)", s.rainbowChannels,
                            "forsen")
        ->conditionallyEnabledBy(s.allowRainbowChannels)
        ->addTo(layout);

    // The default color is what you get in channels where rainbow is not
    // used, so it only makes sense with the channel restriction enabled.
    SettingWidget::checkbox("Use a default color everywhere else",
                            s.enableDefaultColor)
        ->conditionallyEnabledBy(s.allowRainbowChannels)
        ->addTo(layout);
    SettingWidget::lineEdit("Default color", s.defaultColor, "#000000")
        ->conditionallyEnabledBy(s.enableDefaultColor)
        ->addTo(layout);

    layout.addStretch();
    layout.addWidget(new BaseWidget(this));
}

}  // namespace chatterino