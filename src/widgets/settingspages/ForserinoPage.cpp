
#include "widgets/settingspages/ForserinoPage.hpp"
 
#include "Application.hpp"
#include "common/Version.hpp"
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
#include <QScrollArea>
#include <QSlider>
#include <QWheelEvent>
 
#include <algorithm>
 
namespace chatterino {
 
namespace {
 
/// A slider that doesn't steal the mouse wheel. Without this, scrolling the
/// settings page with the cursor over a slider would change its value.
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
 
/// Adds one "label | slider | number | Reset" row to the page.
///
/// The slider and the spin box edit the same setting and stay in sync. The row
/// is greyed out unless both `master` and `prime` are on (the color values are
/// only used for true rainbow colors).
///
/// SettingWidget::conditionallyEnabledBy() can't combine two conditions (the
/// last change wins), which is why this does its own enabling.
QWidget *addSliderRow(GeneralPageView &layout, const QString &labelText,
                      IntSetting &setting, int min, int max, int defaultValue,
                      BoolSetting &master, BoolSetting &prime,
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
 
    // Grey the row out unless rainbow AND true rainbow colors are on
    auto updateEnabled = [row, &master, &prime] {
        row->setEnabled(master.getValue() && prime.getValue());
    };
    updateEnabled();
    master.connect(
        [updateEnabled](const bool &, const auto &) {
            updateEnabled();
        },
        holder, false);
    prime.connect(
        [updateEnabled](const bool &, const auto &) {
            updateEnabled();
        },
        holder, false);
 
    // Passing keywords makes the row show up in the settings search
    layout.addWidget(row, QStringList{labelText});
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
 
    // ---------------------------------------------------------------------
    // General
    // ---------------------------------------------------------------------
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
        ->setTooltip("Off: cycles through Twitch's named colors instead.")
        ->conditionallyEnabledBy(s.rainbowMessages)
        ->addTo(layout);
 
    // ---------------------------------------------------------------------
    // Colors (sliders). Only used with true rainbow colors.
    //
    // The last number of each call is the value "Reset" goes back to. Speed is
    // a guess (11, your current value): set it to the default in Settings.hpp.
    // ---------------------------------------------------------------------
    layout.addSubtitle("Colors");
 
    addSliderRow(layout, "Speed (hue increase per message)", s.rainbowSpeed, 1,
                 100, 11, s.rainbowMessages, s.rainbowMessagesPrime,
                 this->managedConnections_);
    addSliderRow(layout, "Starting hue (0-359)", s.rainbowStartingHue, 0, 359,
                 0, s.rainbowMessages, s.rainbowMessagesPrime,
                 this->managedConnections_);
    addSliderRow(layout, "Saturation (0-255)", s.rainbowSaturation, 0, 255,
                 153, s.rainbowMessages, s.rainbowMessagesPrime,
                 this->managedConnections_);
    addSliderRow(layout, "Lightness (0-255)", s.rainbowLight, 0, 255, 128,
                 s.rainbowMessages, s.rainbowMessagesPrime,
                 this->managedConnections_);
 
    // ---------------------------------------------------------------------
    // Channels
    //
    // No QFormLayout here: SettingWidget::addTo(view, formLayout) calls
    // addRow(label, actionWidget), and for a checkbox those are the same
    // widget, which is what pushed those checkboxes into the right-hand
    // column. addTo(view) lays each one out on its own row.
    // ---------------------------------------------------------------------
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
 