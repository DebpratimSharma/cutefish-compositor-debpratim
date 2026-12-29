// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "shell/controlcenter/control_center_view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <tuple>
#include <vector>

#include "base/i18n.h"
#include "shell/controlcenter/control_center_services.h"
#include "shell/controlcenter/level_slider.h"
#include "shell/controlcenter/panel_style.h"
#include "shell/controlcenter/status_panel.h"
#include "shell/controlcenter/tiles.h"
#include "shell/shell_style.h"
#include "ui/animation.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/theme.h"
#include "ui/window.h"

using cutefish::i18n::tr;

namespace cutefish::shell {

namespace {

constexpr double kEditPillHeight = 26;
constexpr double kEditPillPadX = 14;
constexpr double kBadgeSize = 20;
constexpr double kAddRowHeight = 32;
constexpr double kAddHeaderHeight = 22;
constexpr double kAddPad = 8;

struct ControlMeta {
    const char *id;
    const char *icon;
    bool resizable;
    bool defaultPill;
};

constexpr ControlMeta kControlMetas[] = {
        {"wifi", "network-wireless", true, true},
        {"media", "media-playback-start-symbolic", false, false},
        {"ethernet", "network-wired-symbolic", true, true},
        {"bluetooth", "bluetooth-symbolic", true, true},
        {"dark_mode", "dark-mode", true, false},
        {"do_not_disturb", "do-not-disturb", true, false},
        {"camera", "camera", true, false},
        {"microphone", "microphone", true, false},
        {"screenshot", "screenshot", true, true},
        {"screen_record", "screen-record", true, true},
        {"brightness", "brightness", false, true},
        {"sound", "audio-volume-high-symbolic", false, false},
};

const ControlMeta *findMeta(std::string_view id)
{
    for (const ControlMeta &meta : kControlMetas) {
        if (id == meta.id)
            return &meta;
    }
    return nullptr;
}

class ResizeHandleBadge final : public ui::View
{
public:
    std::function<void()> onToggle;
    std::function<void(const std::string &)> onResizeTo;

    bool acceptsPointer() const override { return true; }

protected:
    void paint(ui::Painter &painter) override
    {
        const ui::RectF r = localRect();
        const ui::Color fg = ui::Color::rgb(0xFFFFFF).withAlpha(m_pressed ? 1.0 : 0.78);
        const double pad = 4;
        const double arm = 8;
        const double thick = 2.2;
        painter.fillRoundedRect({r.width - pad - arm, r.height - pad - thick, arm, thick}, thick / 2, fg);
        painter.fillRoundedRect({r.width - pad - thick, r.height - pad - arm, thick, arm}, thick / 2, fg);
    }

    void pointerPress(const ui::PointerEvent &event) override
    {
        if (event.button != ui::MouseButton::Left)
            return;
        m_pressed = true;
        m_resized = false;
        m_pressPos = {geometry().x + event.position.x, geometry().y + event.position.y};
        requestPaint();
    }

    void pointerMove(const ui::PointerEvent &event) override
    {
        if (!m_pressed || m_resized)
            return;
        const double dx = (geometry().x + event.position.x) - m_pressPos.x;
        if (dx >= 14 && onResizeTo) {
            m_resized = true;
            onResizeTo("pill");
        } else if (dx <= -14 && onResizeTo) {
            m_resized = true;
            onResizeTo("circle");
        }
    }

    void pointerRelease(const ui::PointerEvent &event) override
    {
        if (event.button != ui::MouseButton::Left || !m_pressed)
            return;
        m_pressed = false;
        requestPaint();
        if (!m_resized && localRect().contains(event.position) && onToggle)
            onToggle();
    }

private:
    ui::PointF m_pressPos;
    bool m_pressed = false;
    bool m_resized = false;
};

class EditBadgeButton final : public ui::View
{
public:
    explicit EditBadgeButton(bool add)
        : m_add(add)
    {
    }

    std::function<void()> onClicked;

    bool acceptsPointer() const override { return true; }

protected:
    void paint(ui::Painter &painter) override
    {
        const ui::RectF r = localRect();
        const ui::Color bg = m_add ? ui::Color::rgb(0x30D158)
                                   : (m_pressed ? ui::Color::fromArgb(0xEE505056) : ui::Color::fromArgb(0xDD2C2C30));
        painter.fillRoundedRect(r, r.height / 2, bg);
        const double barW = 9;
        const double barH = 2;
        const ui::Color fg = ui::Color::rgb(0xFFFFFF);
        painter.fillRoundedRect({(r.width - barW) / 2, (r.height - barH) / 2, barW, barH}, 1, fg);
        if (m_add)
            painter.fillRoundedRect({(r.width - barH) / 2, (r.height - barW) / 2, barH, barW}, 1, fg);
    }

    void pointerPress(const ui::PointerEvent &event) override
    {
        if (event.button == ui::MouseButton::Left) {
            m_pressed = true;
            requestPaint();
        }
    }

    void pointerRelease(const ui::PointerEvent &event) override
    {
        if (event.button != ui::MouseButton::Left || !m_pressed)
            return;
        m_pressed = false;
        requestPaint();
        if (localRect().contains(event.position) && onClicked)
            onClicked();
    }

private:
    bool m_add = false;
    bool m_pressed = false;
};

class AddControlRow final : public ui::View
{
public:
    AddControlRow(std::string id, std::string title, std::string iconFile)
        : m_id(std::move(id))
    {
        m_badge = addChild<EditBadgeButton>(true);
        m_icon = addChild<SvgIcon>();
        m_icon->setFile(std::move(iconFile));
        m_label = addChild<ui::Label>(std::move(title));
        m_label->setFontSize(ui::Theme::current().smallFontSize());
        m_label->setWeight(panel::kModuleTitleWeight);
        m_badge->onClicked = [this] {
            if (onAdd)
                onAdd(m_id);
        };
    }

    void updateAppearance(std::string iconFile)
    {
        m_icon->setFile(std::move(iconFile));
        m_label->setColor(panel::moduleTextColor(this));
        requestPaint();
    }

    std::function<void(std::string_view)> onAdd;

    bool acceptsPointer() const override { return true; }

protected:
    void layout() override
    {
        const ui::RectF r = localRect();
        m_badge->setGeometry({6, (r.height - kBadgeSize) / 2, kBadgeSize, kBadgeSize});
        const double iconX = 6 + kBadgeSize + 8;
        m_icon->setGeometry({iconX, (r.height - 16) / 2, 16, 16});
        const double labelX = iconX + 22;
        const double lh = m_label->sizeHint().height;
        m_label->setGeometry({labelX, (r.height - lh) / 2, std::max(0.0, r.width - labelX - 8), lh});
    }

    void paint(ui::Painter &painter) override
    {
        if (m_pressed)
            painter.fillRoundedRect(localRect(), 8, panel::moduleFillColor(this, true));
    }

    void pointerPress(const ui::PointerEvent &event) override
    {
        if (event.button == ui::MouseButton::Left) {
            m_pressed = true;
            requestPaint();
        }
    }

    void pointerRelease(const ui::PointerEvent &event) override
    {
        if (event.button != ui::MouseButton::Left || !m_pressed)
            return;
        m_pressed = false;
        requestPaint();
        if (localRect().contains(event.position) && onAdd)
            onAdd(m_id);
    }

private:
    std::string m_id;
    EditBadgeButton *m_badge;
    SvgIcon *m_icon;
    ui::Label *m_label;
    bool m_pressed = false;
};

static constexpr std::chrono::milliseconds kEditDuration {240};
static constexpr std::chrono::milliseconds kSlotDuration {220};

ui::Color mixColor(const ui::Color &a, const ui::Color &b, double t)
{
    const auto mix = [t](uint8_t x, uint8_t y) {
        return uint8_t(std::clamp(std::lround(x + (y - x) * t), 0L, 255L));
    };
    return {mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), mix(a.a, b.a)};
}

ui::RectF lerpRect(const ui::RectF &a, const ui::RectF &b, double t)
{
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.width + (b.width - a.width) * t,
            a.height + (b.height - a.height) * t};
}

struct DragSwapState {
    bool active = false;
    ui::PointF point;
    std::vector<std::string> previousOrder;
};

std::unordered_map<const void *, DragSwapState> &dragSwapStates()
{
    static std::unordered_map<const void *, DragSwapState> states;
    return states;
}

double distanceToRect(const ui::PointF &pt, const ui::RectF &rect)
{
    const double dx = pt.x < rect.x ? rect.x - pt.x : (pt.x > rect.x + rect.width ? pt.x - (rect.x + rect.width) : 0.0);
    const double dy = pt.y < rect.y ? rect.y - pt.y : (pt.y > rect.y + rect.height ? pt.y - (rect.y + rect.height) : 0.0);
    return std::hypot(dx, dy);
}

ui::RectF inflateRect(const ui::RectF &rect, double pad)
{
    return {rect.x - pad, rect.y - pad, rect.width + 2 * pad, rect.height + 2 * pad};
}

std::vector<std::string> swapOrderItems(const std::vector<std::string> &order, size_t a, size_t b)
{
    std::vector<std::string> next = order;
    if (a < next.size() && b < next.size() && a != b)
        std::iter_swap(next.begin() + ptrdiff_t(a), next.begin() + ptrdiff_t(b));
    return next;
}

std::vector<std::string> moveOrderItem(const std::vector<std::string> &order, size_t fromIdx, size_t insertBeforeIdx)
{
    if (fromIdx >= order.size())
        return order;
    std::vector<std::string> next = order;
    std::string item = std::move(next[fromIdx]);
    next.erase(next.begin() + ptrdiff_t(fromIdx));
    size_t target = insertBeforeIdx;
    if (fromIdx < target)
        --target;
    target = std::min(target, next.size());
    next.insert(next.begin() + ptrdiff_t(target), std::move(item));
    return next;
}

} // namespace

class EditControlsPill final : public ui::View
{
public:
    EditControlsPill()
    {
        m_label = addChild<ui::Label>();
        m_label->setFontSize(ui::Theme::current().smallFontSize());
        m_label->setWeight(panel::kModuleTitleWeight);
        refreshMetrics();
    }

    void refreshMetrics()
    {
        m_label->setText(cutefish::i18n::tr("Done"));
        m_doneWidth = std::ceil(m_label->sizeHint().width) + 2 * kEditPillPadX;
        m_label->setText(cutefish::i18n::tr("Edit Controls"));
        m_editWidth = std::ceil(m_label->sizeHint().width) + 2 * kEditPillPadX;
        setProgress(m_progress);
    }

    void setProgress(double progress)
    {
        m_progress = std::clamp(progress, 0.0, 1.0);
        m_label->setText(m_progress >= 0.5 ? cutefish::i18n::tr("Done") : cutefish::i18n::tr("Edit Controls"));
        requestLayout();
        requestPaint();
    }

    double preferredWidth() const
    {
        return m_editWidth + (m_doneWidth - m_editWidth) * m_progress;
    }

    std::function<void()> onClicked;

    bool acceptsPointer() const override { return true; }

protected:
    void layout() override
    {
        const ui::RectF r = localRect();
        const ui::SizeF hint = m_label->sizeHint();
        const double lw = std::min(r.width, hint.width);
        const double lh = hint.height;
        m_label->setColor(mixColor(panel::moduleTextColor(this), ui::Color::rgb(0xFFFFFF), m_progress));
        m_label->setGeometry({(r.width - lw) / 2, (r.height - lh) / 2, lw, lh});
    }

    void paint(ui::Painter &painter) override
    {
        const ui::RectF r = localRect();
        const ui::Color neutral = panel::moduleFillColor(this, m_pressed);
        const ui::Color accent = ui::Theme::current().highlight.withAlpha(m_pressed ? 0.85 : 0.92);
        painter.fillRoundedRect(r, r.height / 2, mixColor(neutral, accent, m_progress));
    }

    void pointerPress(const ui::PointerEvent &event) override
    {
        if (event.button == ui::MouseButton::Left) {
            m_pressed = true;
            requestPaint();
        }
    }

    void pointerRelease(const ui::PointerEvent &event) override
    {
        if (event.button != ui::MouseButton::Left || !m_pressed)
            return;
        m_pressed = false;
        requestPaint();
        if (localRect().contains(event.position) && onClicked)
            onClicked();
    }

private:
    ui::Label *m_label;
    double m_editWidth = 104;
    double m_doneWidth = 62;
    double m_progress = 0;
    bool m_pressed = false;
};

class ControlEditOverlay final : public ui::View
{
public:
    explicit ControlEditOverlay(std::string id)
        : m_id(std::move(id))
    {
        setClipsChildren(false);
        m_remove = addChild<EditBadgeButton>(false);
        m_remove->onClicked = [this] {
            if (onRemove)
                onRemove(m_id);
        };
        m_resize = addChild<ResizeHandleBadge>();
        m_resize->setVisible(false);
        m_resize->onToggle = [this] {
            if (onToggleResize)
                onToggleResize(m_id);
        };
        m_resize->onResizeTo = [this](const std::string &shape) {
            if (onResizeTo)
                onResizeTo(m_id, shape);
        };
    }

    const std::string &id() const { return m_id; }
    EditBadgeButton *removeButton() const { return m_remove; }
    ResizeHandleBadge *resizeButton() const { return m_resize; }
    void setResizable(bool resizable)
    {
        if (m_resize)
            m_resize->setVisible(resizable);
    }
    void resetPress()
    {
        m_pressing = false;
        m_dragging = false;
    }

    std::function<void(std::string_view)> onRemove;
    std::function<void(std::string_view)> onToggleResize;
    std::function<void(std::string_view, const std::string &)> onResizeTo;
    std::function<void(std::string_view, const ui::PointF &)> onDragStart;
    std::function<void(std::string_view, const ui::PointF &)> onDragMove;
    std::function<void(std::string_view)> onDragEnd;

    bool acceptsPointer() const override { return true; }

protected:
    ui::PointF toParent(const ui::PointF &local) const
    {
        if (const ui::View *p = parent())
            return p->mapFromWindow(mapToWindow(local));
        return {geometry().x + local.x, geometry().y + local.y};
    }

    void layout() override
    {
        m_remove->setGeometry({-4, -4, kBadgeSize, kBadgeSize});
        if (m_resize) {
            const ui::RectF r = localRect();
            m_resize->setGeometry({r.width - 18, r.height - 18, 22, 22});
        }
    }

    void pointerPress(const ui::PointerEvent &event) override
    {
        if (event.button != ui::MouseButton::Left)
            return;
        if (m_dragging && onDragEnd)
            onDragEnd(m_id);
        m_pressing = true;
        m_dragging = false;
        m_pressInParent = toParent(event.position);
    }

    void pointerMove(const ui::PointerEvent &event) override
    {
        if (!m_pressing)
            return;
        const ui::PointF p = toParent(event.position);
        if (!m_dragging) {
            const double dx = p.x - m_pressInParent.x;
            const double dy = p.y - m_pressInParent.y;
            if (dx * dx + dy * dy < 16.0)
                return;
            m_dragging = true;
            if (onDragStart)
                onDragStart(m_id, m_pressInParent);
        }
        if (onDragMove)
            onDragMove(m_id, p);
    }

    void pointerRelease(const ui::PointerEvent &event) override
    {
        if (event.button != ui::MouseButton::Left || !m_pressing)
            return;
        const bool wasDragging = m_dragging;
        m_pressing = false;
        m_dragging = false;
        if (wasDragging && onDragEnd)
            onDragEnd(m_id);
    }

private:
    std::string m_id;
    EditBadgeButton *m_remove;
    ResizeHandleBadge *m_resize;
    ui::PointF m_pressInParent;
    bool m_pressing = false;
    bool m_dragging = false;
};

class AddControlsTray final : public ui::View
{
public:
    AddControlsTray()
    {
        m_header = addChild<ui::Label>(cutefish::i18n::tr("Add Controls"));
        m_header->setFontSize(ui::Theme::current().smallFontSize());
    }

    struct Entry {
        std::string id;
        std::string title;
        std::string icon;
    };

    void setEntries(std::vector<Entry> entries)
    {
        for (AddControlRow *row : m_rows)
            takeChild(row);
        m_rows.clear();
        m_entries = std::move(entries);
        for (const Entry &entry : m_entries) {
            auto *row = addChild<AddControlRow>(entry.id, entry.title, entry.icon);
            row->onAdd = [this](std::string_view id) {
                if (onAdd)
                    onAdd(id);
            };
            m_rows.push_back(row);
        }
        requestLayout();
    }

    double heightForEntries() const
    {
        if (m_rows.empty())
            return 0;
        return 2 * kAddPad + kAddHeaderHeight + double(m_rows.size()) * kAddRowHeight;
    }

    bool hasEntries() const { return !m_rows.empty(); }

    AddControlRow *rowFor(std::string_view id) const
    {
        for (size_t i = 0; i < m_entries.size() && i < m_rows.size(); ++i) {
            if (m_entries[i].id == id)
                return m_rows[i];
        }
        return nullptr;
    }

    std::function<void(std::string_view)> onAdd;

protected:
    void layout() override
    {
        const ui::RectF r = localRect();
        m_header->setColor(panel::secondaryTextColor(this));
        m_header->setGeometry({kAddPad + 6, kAddPad, std::max(0.0, r.width - 2 * kAddPad), kAddHeaderHeight});
        double y = kAddPad + kAddHeaderHeight;
        for (size_t i = 0; i < m_rows.size(); ++i) {
            m_rows[i]->setGeometry({kAddPad, y, std::max(0.0, r.width - 2 * kAddPad), kAddRowHeight});
            m_rows[i]->updateAppearance(m_entries[i].icon);
            y += kAddRowHeight;
        }
    }

    void paint(ui::Painter &painter) override
    {
        if (panel::separateModules())
            return;
        painter.fillRoundedRect(localRect(), panel::tileRadius(), panel::tileColor(this));
    }

private:
    ui::Label *m_header;
    std::vector<Entry> m_entries;
    std::vector<AddControlRow *> m_rows;
};

ControlCenterView::ControlCenterView(ControlCenterServices &services)
    : m_services(services)
    , m_separate(panel::separateModules())
{
    m_users = addChild<DeviceUsersTile>();

    m_wireless = addChild<CardItem>();
    // The look's own artwork where its pack brings some; the icon theme's
    // glyph else.
    if (panel::hasPackArtwork("network-wireless"))
        m_wireless->setArtwork("network-wireless");
    else
        m_wireless->setGlyph("network-wireless-connected-100");
    m_wireless->setTitle(tr("Wi-Fi"));
    m_wireless->onClicked = [this] { m_services.enableWireless(!m_wireless->isChecked()); };
    m_wireless->setHasDetail(true);
    m_wireless->onDetail = [this] {
        m_detailSource = m_wireless;
        if (onWirelessDetail)
            onWirelessDetail();
    };

    m_ethernet = addChild<CardItem>();
    m_ethernet->setArtwork("network-wired-symbolic");
    m_ethernet->setTitle(tr("Ethernet"));
    m_ethernet->setHasDetail(true);
    m_ethernet->onClicked = m_ethernet->onDetail = [this] {
        m_detailSource = m_ethernet;
        if (onEthernetDetail)
            onEthernetDetail();
    };

    m_bluetooth = addChild<CardItem>();
    m_bluetooth->setArtwork("bluetooth-symbolic");
    m_bluetooth->setTitle(tr("Bluetooth"));
    m_bluetooth->onClicked = [this] { m_services.setBluetoothEnabled(!m_services.bluetoothEnabled()); };
    m_bluetooth->setHasDetail(true);
    m_bluetooth->onDetail = [this] {
        m_detailSource = m_bluetooth;
        if (onBluetoothDetail)
            onBluetoothDetail();
    };

    m_darkMode = addChild<CardItem>();
    m_darkMode->setArtwork("dark-mode");
    m_darkMode->setTitle(tr("Dark Mode"));
    m_darkMode->onClicked = [this] { m_services.setDarkMode(!ui::Theme::current().darkMode); };

    m_doNotDisturb = addChild<CardItem>();
    m_doNotDisturb->setArtwork("do-not-disturb");
    m_doNotDisturb->setTitle(tr("Do Not Disturb"));
    m_doNotDisturb->onClicked = [this] { m_services.setDoNotDisturb(!m_services.doNotDisturb()); };

    m_camera = addChild<CardItem>();
    m_camera->setArtwork("camera");
    m_camera->setTitle(tr("Camera"));
    m_camera->onClicked = [this] { m_services.setCameraEnabled(!m_camera->isChecked()); };

    m_microphone = addChild<CardItem>();
    m_microphone->setArtwork("microphone");
    m_microphone->setTitle(tr("Microphone"));
    m_microphone->onClicked = [this] { m_services.setMicrophoneEnabled(!m_microphone->isChecked()); };

    m_screenshot = addChild<CardItem>();
    m_screenshot->setArtwork("screenshot");
    m_screenshot->setTitle(tr("Screenshot"));
    m_screenshot->onClicked = [this] {
        if (onScreenshotRequested)
            onScreenshotRequested();
    };

    m_screenRecord = addChild<CardItem>();
    m_screenRecord->setArtwork("screen-record");
    m_screenRecord->setTitle(tr("Screen Record"));
    m_screenRecord->onClicked = [this] {
        if (onScreenRecordRequested)
            onScreenRecordRequested();
    };

    m_media = addChild<MediaTile>();
    m_media->onPrevious = [this] { m_services.mediaPrevious(); };
    m_media->onPlay = [this] { m_services.mediaPlay(); };
    m_media->onPause = [this] { m_services.mediaPause(); };
    m_media->onNext = [this] { m_services.mediaNext(); };

    // TRANSLATORS: the title of the screen brightness slider.
    m_brightness = addChild<TileSlider>(tr("Display"));
    m_brightness->slider()->setRange(1, 100, 1);
    m_brightness->slider()->setIcon(panel::artwork("brightness", false));
    m_brightness->setIcons(panel::artwork("brightness", true), panel::artwork("brightness", true));
    m_brightness->onDetail = [this] {
        m_detailSource = m_brightness;
        if (onDisplayDetail)
            onDisplayDetail();
    };
    m_brightness->slider()->onMoved = [this](double value) {
        m_services.setBrightness(int(std::lround(value)));
    };

    // Shown when brightness control is unavailable but an external display is attached.
    m_displayCard = addChild<CardItem>();
    m_displayCard->setGlyph("video-display-symbolic");
    m_displayCard->setTitle(tr("Display"));
    m_displayCard->setHasDetail(true);
    m_displayCard->onClicked = m_displayCard->onDetail = [this] {
        m_detailSource = m_displayCard;
        if (onDisplayDetail)
            onDisplayDetail();
    };

    m_sound = addChild<TileSlider>(tr("Sound"));
    m_sound->setIcons(panel::artwork("audio-volume-low-symbolic", true),
                      panel::artwork("audio-volume-high-symbolic", true));
    m_sound->setHasDetail(true);
    m_sound->onDetail = [this] {
        m_detailSource = m_sound;
        if (onSoundDetail)
            onSoundDetail();
    };
    m_sound->slider()->setRange(0, 1, 0.01);
    m_sound->slider()->onMoved = [this](double value) {
        if (!m_services.hasSink())
            return;
        m_services.setVolume(value);
        m_services.setMuted(value == 0);
    };

    if (m_separate) {
        for (CardItem *pill : {m_wireless, m_ethernet, m_bluetooth})
            pill->setShape(CardItem::Shape::Pill);
        for (CardItem *circle : circles())
            circle->setShape(CardItem::Shape::Circle);
        m_media->setSquare(true);
        m_brightness->setModule(true);
        m_displayCard->setShape(CardItem::Shape::Pill);
        m_sound->setModule(true);
        m_users->setCapsule(true);
    }

    m_addTray = addChild<AddControlsTray>();
    m_addTray->setVisible(false);
    m_addTray->onAdd = [this](std::string_view id) { addControl(id); };

    m_editButton = addChild<EditControlsPill>();
    m_editButton->setVisible(m_services.supportsControlEditing());
    m_editButton->onClicked = [this] { setEditing(!m_editing); };

    for (const ControlMeta &meta : kControlMetas) {
        auto *overlay = addChild<ControlEditOverlay>(meta.id);
        overlay->setVisible(false);
        overlay->onRemove = [this](std::string_view id) { removeControl(id); };
        overlay->onToggleResize = [this](std::string_view id) { toggleControlShape(id); };
        overlay->onResizeTo = [this](std::string_view id, const std::string &shape) { setControlShape(id, shape); };
        overlay->onDragStart = [this](std::string_view id, const ui::PointF &pt) { beginDrag(id, pt); };
        overlay->onDragMove = [this](std::string_view id, const ui::PointF &pt) { moveDrag(id, pt); };
        overlay->onDragEnd = [this](std::string_view id) { endDrag(id); };
        m_editOverlays.push_back(overlay);
    }

    refresh();
}

ControlCenterView::~ControlCenterView() = default;

void ControlCenterView::retranslate()
{
    m_ethernet->setTitle(tr("Ethernet"));
    m_wireless->setTitle(tr("Wi-Fi"));
    m_bluetooth->setTitle(tr("Bluetooth"));
    m_darkMode->setTitle(tr("Dark Mode"));
    m_doNotDisturb->setTitle(tr("Do Not Disturb"));
    m_camera->setTitle(tr("Camera"));
    m_microphone->setTitle(tr("Microphone"));
    m_screenshot->setTitle(tr("Screenshot"));
    m_screenRecord->setTitle(tr("Screen Record"));
    // TRANSLATORS: the title of the screen brightness slider.
    m_brightness->setTitle(tr("Display"));
    m_displayCard->setTitle(tr("Display"));
    m_sound->setTitle(tr("Sound"));
    m_users->retranslate();
    if (m_editButton)
        m_editButton->refreshMetrics();
    refresh();
}

void ControlCenterView::refresh()
{
    const double before = layoutHeight();

    m_users->setUsers(m_services.deviceUsers());
    m_users->setVisible(!m_users->users().empty());

    updateConnections();
    m_wireless->setChecked(m_services.wirelessHardwareEnabled() && m_services.wirelessEnabled());
    const std::string network = m_services.wirelessName();
    m_wireless->setStatus(!m_wireless->isChecked() ? tr("Off") : !network.empty() ? network : tr("On"));

    m_bluetooth->setChecked(m_services.bluetoothEnabled());
    m_bluetooth->setStatus(m_bluetooth->isChecked() ? tr("On") : tr("Off"));

    m_darkMode->setChecked(ui::Theme::current().darkMode);
    m_darkMode->setStatus(m_darkMode->isChecked() ? tr("On") : tr("Off"));
    m_doNotDisturb->setChecked(m_services.doNotDisturb());
    m_doNotDisturb->setStatus(m_doNotDisturb->isChecked() ? tr("On") : tr("Off"));
    m_camera->setChecked(m_services.cameraEnabled());
    m_camera->setStatus(m_camera->isChecked() ? tr("On") : tr("Off"));
    m_microphone->setChecked(m_services.microphoneEnabled());
    m_microphone->setStatus(m_microphone->isChecked() ? tr("On") : tr("Off"));
    m_screenshot->setVisible(isControlEnabled("screenshot"));
    m_screenshot->setChecked(false);
    m_screenshot->setStatus({});
    const bool recording = m_services.isScreenRecording();
    m_screenRecord->setVisible(isControlEnabled("screen_record"));
    m_screenRecord->setChecked(recording);
    m_screenRecord->setStatus(recording ? tr("Recording") : std::string());

    m_media->setVisible(isControlEnabled("media"));
    m_media->setState(m_services.media());

    const bool displayAllowed = isControlEnabled("brightness");
    const bool hasExternal = m_services.hasExternalDisplay();
    const bool hasBrightness = m_services.brightnessEnabled();
    m_brightness->setVisible(displayAllowed && hasBrightness);
    m_brightness->setHasDetail(hasExternal);
    m_brightness->slider()->setValue(m_services.brightness());

    m_displayCard->setVisible(displayAllowed && !hasBrightness && hasExternal);
    const std::string mode = m_services.displayMode();
    m_displayCard->setChecked(hasExternal);
    m_displayCard->setStatus(mode == "extend"          ? tr("Extend")
                             : mode == "mirror"        ? tr("Mirror")
                             : mode == "external-only" ? tr("External Only")
                             : mode == "internal-only" ? tr("Internal Only")
                                                       : tr("Displays"));

    const bool sink = m_services.hasSink();
    m_sound->setVisible(isControlEnabled("sound") && sink);
    m_sound->slider()->setValue(sink ? m_services.volume() : 0);
    m_sound->slider()->setIcon(panel::artwork(volumeIconName(sink, m_services.volume()), false));

    if (!m_draggedId.empty()) {
        ui::View *dragView = viewForControl(m_draggedId);
        if (!m_editing || !dragView || !dragView->isVisible())
            cancelDrag();
    }

    syncEditUi();
    requestLayout();
    if (layoutHeight() != before && onHeightChanged)
        onHeightChanged();
}

void ControlCenterView::updateConnections()
{
    const bool bluetooth = isControlEnabled("bluetooth") && m_services.bluetoothAvailable();
    m_bluetooth->setVisible(bluetooth);
    const NetworkDevices devices = m_services.networkDevices();
    const bool ethernet = devices.ethernet != NetworkDevices::Ethernet::NoCarrier;
    const bool wifi = m_separate ? m_services.wirelessHardwareEnabled() : devices.wifi;
    m_wireless->setVisible(isControlEnabled("wifi") && wifi);
    m_ethernet->setVisible(isControlEnabled("ethernet")
                           && (m_separate ? ethernet : (ethernet && !(wifi && bluetooth))));
    m_ethernet->setChecked(devices.ethernet == NetworkDevices::Ethernet::Connected);
    m_ethernet->setStatus(ethernetStatus(devices.ethernet));
    m_darkMode->setVisible(isControlEnabled("dark_mode"));
    m_doNotDisturb->setVisible(isControlEnabled("do_not_disturb"));
    m_camera->setVisible(isControlEnabled("camera"));
    m_microphone->setVisible(isControlEnabled("microphone"));
    if (m_separate)
        return;

    const bool hadConnections = !m_connections.empty();
    m_connections.clear();
    for (CardItem *card : {m_wireless, m_ethernet, m_bluetooth}) {
        if (card->isVisible())
            m_connections.push_back(card);
    }

    const bool hasConnections = !m_connections.empty();
    if (hasConnections == hadConnections)
        return;
    const double target = hasConnections ? kRowStep : 0;
    if (!window() || !isVisible()) {
        if (m_resize)
            m_resize->stop();
        m_connectionExtent = target;
        return;
    }

    if (!m_resize) {
        m_resize = std::make_unique<ui::Animation>(window());
        m_resize->setDuration(status_panel::kHeightDuration);
        m_resize->setEasing(ui::Animation::Easing::Linear);
    }
    m_resize->stop();
    m_resize->onUpdate = [this, from = m_connectionExtent, target](double t) {
        m_connectionExtent = from + (target - from) * panel::glide(t);
        requestLayout();
        if (onHeightChanged)
            onHeightChanged();
    };
    m_resize->start();
}

bool ControlCenterView::isControlEnabled(std::string_view id) const
{
    const std::vector<std::string> order = m_services.controlOrder();
    return std::find(order.begin(), order.end(), id) != order.end();
}

ui::View *ControlCenterView::viewForControl(std::string_view id) const
{
    if (id == "wifi")
        return m_wireless;
    if (id == "ethernet")
        return m_ethernet;
    if (id == "bluetooth")
        return m_bluetooth;
    if (id == "media")
        return m_media;
    if (id == "dark_mode")
        return m_darkMode;
    if (id == "do_not_disturb")
        return m_doNotDisturb;
    if (id == "camera")
        return m_camera;
    if (id == "microphone")
        return m_microphone;
    if (id == "screenshot")
        return m_screenshot;
    if (id == "screen_record")
        return m_screenRecord;
    if (id == "brightness")
        return m_brightness->isVisible() ? static_cast<ui::View *>(m_brightness)
                                         : (m_displayCard->isVisible() ? static_cast<ui::View *>(m_displayCard) : nullptr);
    if (id == "sound")
        return m_sound;
    return nullptr;
}

std::string ControlCenterView::controlTitle(std::string_view id) const
{
    if (id == "wifi")
        return tr("Wi-Fi");
    if (id == "ethernet")
        return tr("Ethernet");
    if (id == "bluetooth")
        return tr("Bluetooth");
    if (id == "media")
        return tr("Media");
    if (id == "dark_mode")
        return tr("Dark Mode");
    if (id == "do_not_disturb")
        return tr("Do Not Disturb");
    if (id == "camera")
        return tr("Camera");
    if (id == "microphone")
        return tr("Microphone");
    if (id == "screenshot")
        return tr("Screenshot");
    if (id == "screen_record")
        return tr("Screen Record");
    if (id == "brightness")
        return tr("Display");
    if (id == "sound")
        return tr("Sound");
    return {};
}

std::string ControlCenterView::controlIcon(std::string_view id, bool white) const
{
    const ControlMeta *meta = findMeta(id);
    if (!meta)
        return {};
    return panel::artwork(meta->icon, white);
}

std::vector<std::string> ControlCenterView::hiddenControls() const
{
    std::vector<std::string> hidden;
    for (const ControlMeta &meta : kControlMetas) {
        if (!isControlEnabled(meta.id))
            hidden.emplace_back(meta.id);
    }
    return hidden;
}

void ControlCenterView::removeControl(std::string_view id)
{
    animateLayoutChange([&] {
        std::vector<std::string> order = m_services.controlOrder();
        std::erase(order, id);
        m_services.setControlOrder(order);
    });
}

void ControlCenterView::addControl(std::string_view id)
{
    animateLayoutChange([&] {
        std::vector<std::string> order = m_services.controlOrder();
        if (std::find(order.begin(), order.end(), id) != order.end())
            return;
        size_t insertPos = order.size();
        if (id != "brightness" && id != "sound") {
            while (insertPos > 0
                   && (order[insertPos - 1] == "brightness" || order[insertPos - 1] == "sound")) {
                --insertPos;
            }
        }
        order.insert(order.begin() + ptrdiff_t(insertPos), std::string(id));
        m_services.setControlOrder(order);
    });
}

bool ControlCenterView::isResizableControl(std::string_view id) const
{
    if (!m_separate)
        return false;
    if (id == "brightness")
        return m_displayCard->isVisible();
    const ControlMeta *meta = findMeta(id);
    return meta && meta->resizable;
}

std::string ControlCenterView::effectiveShapeName(std::string_view id) const
{
    const std::string stored = m_services.controlShape(std::string(id));
    if (stored == "circle" || stored == "pill")
        return stored;
    const ControlMeta *meta = findMeta(id);
    return meta && meta->defaultPill ? "pill" : "circle";
}

void ControlCenterView::setControlShape(std::string_view id, const std::string &shape)
{
    if (!isResizableControl(id) || (shape != "circle" && shape != "pill"))
        return;
    if (effectiveShapeName(id) == shape)
        return;
    animateLayoutChange([&] { m_services.setControlShape(std::string(id), shape); });
}

void ControlCenterView::toggleControlShape(std::string_view id)
{
    setControlShape(id, effectiveShapeName(id) == "circle" ? "pill" : "circle");
}

void ControlCenterView::beginDrag(std::string_view id, const ui::PointF &pointInMain)
{
    if (!m_draggedId.empty() && m_draggedId != id)
        endDrag(m_draggedId);
    ui::View *view = viewForControl(id);
    if (!view || !view->isVisible())
        return;
    if (m_slotAnim)
        m_slotAnim->stop();
    m_slotMotions.clear();
    dragSwapStates().erase(this);
    m_draggedId = std::string(id);
    const ui::RectF startRect = view->geometry();
    m_dragGrabOffset = {pointInMain.x - startRect.x, pointInMain.y - startRect.y};
    m_dragRect = startRect;
    view->setGeometry(m_dragRect);
    view->setTransform({{}, 1.04});
    view->setOpacity(0.96);
    raiseChild(view);
    ControlEditOverlay *dragOverlay = nullptr;
    for (ControlEditOverlay *overlay : m_editOverlays) {
        raiseChild(overlay);
        if (overlay->id() == id && overlay->isVisible()) {
            overlay->setGeometry(m_dragRect);
            overlay->setTransform({{}, 1.04});
            dragOverlay = overlay;
        }
    }
    if (dragOverlay)
        raiseChild(dragOverlay);
    requestLayout();
    requestPaint();
}

void ControlCenterView::moveDrag(std::string_view id, const ui::PointF &pointInMain)
{
    if (m_draggedId != id)
        return;
    const ui::RectF current = m_dragRect;
    const double maxX = std::max(0.0, width() - current.width);
    const double maxY = std::max(0.0, geometry().height - current.height);
    m_dragRect = {std::clamp(pointInMain.x - m_dragGrabOffset.x, 0.0, maxX),
                  std::clamp(pointInMain.y - m_dragGrabOffset.y, 0.0, maxY), current.width, current.height};

    if (ui::View *view = viewForControl(id)) {
        view->setGeometry(m_dragRect);
        view->setTransform({{}, 1.04});
        view->setOpacity(0.96);
    }
    for (ControlEditOverlay *overlay : m_editOverlays) {
        if (overlay->id() == id && overlay->isVisible()) {
            overlay->setGeometry(m_dragRect);
            overlay->setTransform({{}, 1.04});
        }
    }

    const std::vector<std::string> oldOrder = m_services.controlOrder();
    const GridPlan plan = buildGridPlan(oldOrder, m_gridStartY);
    const auto oldRectIt = plan.targetRects.find(std::string(id));
    if (oldRectIt == plan.targetRects.end()) {
        requestLayout();
        requestPaint();
        return;
    }
    const ui::RectF ownRect = oldRectIt->second;
    const double hitPad = panel::kModuleGap / 2;
    const ui::PointF clampedPt {
            std::clamp(pointInMain.x, 1.0, std::max(1.0, kSeparateWidth - 1.0)),
            std::clamp(pointInMain.y, m_gridStartY + 1.0, std::max(m_gridStartY + 1.0, plan.endY + panel::kModuleCell * 0.5))};

    if (ownRect.contains(clampedPt)) {
        requestLayout();
        requestPaint();
        return;
    }

    const auto indexOf = [&](std::string_view key) -> size_t {
        const auto it = std::find(oldOrder.begin(), oldOrder.end(), key);
        return it == oldOrder.end() ? oldOrder.size() : size_t(it - oldOrder.begin());
    };
    const size_t oldIdx = indexOf(id);
    if (oldIdx >= oldOrder.size()) {
        requestLayout();
        requestPaint();
        return;
    }

    const bool draggedIsSlider = (id == "brightness" && m_brightness->isVisible()) || id == "sound";
    std::string targetId;
    const ui::PointF dragCenter {m_dragRect.x + m_dragRect.width / 2, m_dragRect.y + m_dragRect.height / 2};
    const auto hitTile = [&](const ui::PointF &pt, double pad) -> std::string {
        for (const std::string &candId : oldOrder) {
            if (candId == id)
                continue;
            const auto it = plan.targetRects.find(candId);
            if (it != plan.targetRects.end() && inflateRect(it->second, pad).contains(pt))
                return candId;
        }
        return {};
    };
    const auto hitGap = [&](const ui::PointF &pt, double pad) -> std::optional<EmptySlot> {
        for (const EmptySlot &gapSlot : plan.emptySlots) {
            if (inflateRect(gapSlot.rect, pad).contains(pt))
                return gapSlot;
        }
        return std::nullopt;
    };

    targetId = hitTile(clampedPt, 0);
    std::optional<EmptySlot> gapTarget;
    if (targetId.empty())
        gapTarget = hitGap(clampedPt, 0);
    if (targetId.empty() && !gapTarget)
        targetId = hitTile(clampedPt, hitPad);
    if (targetId.empty() && !gapTarget)
        gapTarget = hitGap(clampedPt, hitPad);
    if (targetId.empty() && !gapTarget)
        targetId = hitTile(dragCenter, 0);

    std::vector<std::vector<std::string>> candidates;
    const auto pushCandidate = [&](std::vector<std::string> cand) {
        if (cand == oldOrder)
            return;
        if (std::find(candidates.begin(), candidates.end(), cand) == candidates.end())
            candidates.push_back(std::move(cand));
    };

    if (draggedIsSlider) {
        size_t bandMinIdx = oldOrder.size();
        size_t bandMaxIdx = 0;
        bool bandFound = false;
        for (size_t i = 0; i < oldOrder.size(); ++i) {
            const auto it = plan.targetRects.find(oldOrder[i]);
            if (it == plan.targetRects.end() || oldOrder[i] == id)
                continue;
            const ui::RectF &r = it->second;
            if (clampedPt.y >= r.y - hitPad && clampedPt.y <= r.y + r.height + hitPad) {
                bandMinIdx = std::min(bandMinIdx, i);
                bandMaxIdx = std::max(bandMaxIdx, i);
                bandFound = true;
            }
        }
        if (bandFound) {
            if (oldIdx < bandMinIdx)
                pushCandidate(moveOrderItem(oldOrder, oldIdx, bandMaxIdx + 1));
            else if (oldIdx > bandMaxIdx)
                pushCandidate(moveOrderItem(oldOrder, oldIdx, bandMinIdx));
        } else if (clampedPt.y >= plan.endY - 1.0) {
            pushCandidate(moveOrderItem(oldOrder, oldIdx, oldOrder.size()));
        } else if (clampedPt.y <= m_gridStartY + 1.0) {
            pushCandidate(moveOrderItem(oldOrder, oldIdx, 0));
        }
    } else if (!targetId.empty()) {
        const size_t targetIdx = indexOf(targetId);
        const ui::RectF goalRect = plan.targetRects.at(targetId);
        const bool targetIsSlider =
                (targetId == "brightness" && m_brightness->isVisible()) || targetId == "sound";
        if (targetIsSlider) {
            if (oldIdx > targetIdx) {
                pushCandidate(moveOrderItem(oldOrder, oldIdx, targetIdx));
            } else {
                if (clampedPt.y >= goalRect.y + goalRect.height * 0.45)
                    pushCandidate(moveOrderItem(oldOrder, oldIdx, targetIdx + 1));
                else if (ownRect.y + ownRect.height + panel::kModuleGap < goalRect.y - 1.0)
                    pushCandidate(moveOrderItem(oldOrder, oldIdx, targetIdx));
            }
        } else {
            pushCandidate(swapOrderItems(oldOrder, oldIdx, targetIdx));
            pushCandidate(moveOrderItem(oldOrder, oldIdx, targetIdx));
            pushCandidate(moveOrderItem(oldOrder, oldIdx, targetIdx + 1));
            size_t rowFirstIdx = targetIdx;
            size_t rowLastIdx = targetIdx;
            for (size_t i = 0; i < oldOrder.size(); ++i) {
                const auto it = plan.targetRects.find(oldOrder[i]);
                if (it != plan.targetRects.end() && std::abs(it->second.y - goalRect.y) < 1.0) {
                    rowFirstIdx = std::min(rowFirstIdx, i);
                    rowLastIdx = std::max(rowLastIdx, i);
                }
            }
            pushCandidate(moveOrderItem(oldOrder, oldIdx, rowFirstIdx));
            pushCandidate(moveOrderItem(oldOrder, oldIdx, rowLastIdx + 1));
        }
    }
    if (!draggedIsSlider && gapTarget)
        pushCandidate(moveOrderItem(oldOrder, oldIdx, gapTarget->insertIndex));

    DragSwapState &swapState = dragSwapStates()[this];
    const auto isPingPong = [&](const std::vector<std::string> &cand) {
        return swapState.active && cand == swapState.previousOrder
                && std::hypot(pointInMain.x - swapState.point.x, pointInMain.y - swapState.point.y) < 10.0;
    };

    const auto countMovedNeighbors = [&](const GridPlan &candPlan) {
        int moved = 0;
        for (const auto &[key, rect] : plan.targetRects) {
            if (key == id)
                continue;
            const auto it = candPlan.targetRects.find(key);
            if (it != candPlan.targetRects.end() && !(it->second == rect))
                ++moved;
        }
        return moved;
    };

    std::vector<std::string> chosenOrder;
    // Prefer direct 1:1 swap whenever it moves the dragged card right under the cursor.
    if (!draggedIsSlider && !targetId.empty() && !candidates.empty()) {
        const size_t targetIdx = indexOf(targetId);
        const std::vector<std::string> directSwap = swapOrderItems(oldOrder, oldIdx, targetIdx);
        if (directSwap != oldOrder && !isPingPong(directSwap)) {
            const GridPlan swapPlan = buildGridPlan(directSwap, m_gridStartY);
            const auto it = swapPlan.targetRects.find(std::string(id));
            if (it != swapPlan.targetRects.end() && !(it->second == ownRect)
                && inflateRect(it->second, hitPad).contains(clampedPt)) {
                chosenOrder = directSwap;
            }
        }
    }

    if (chosenOrder.empty()) {
        using Score = std::tuple<bool, double, int>;
        bool hasBest = false;
        Score bestScore {false, -std::numeric_limits<double>::infinity(), -1000};
        for (const std::vector<std::string> &cand : candidates) {
            if (isPingPong(cand))
                continue;
            const GridPlan candPlan = buildGridPlan(cand, m_gridStartY);
            const auto it = candPlan.targetRects.find(std::string(id));
            if (it == candPlan.targetRects.end() || it->second == ownRect)
                continue;
            const bool contains = inflateRect(it->second, hitPad).contains(clampedPt);
            const double dist = distanceToRect(clampedPt, it->second);
            const int moved = countMovedNeighbors(candPlan);
            const Score score {contains, -dist, -moved};
            if (!hasBest || score > bestScore) {
                hasBest = true;
                bestScore = score;
                chosenOrder = cand;
            }
        }
    }

    if (!chosenOrder.empty()) {
        swapState.active = true;
        swapState.point = pointInMain;
        swapState.previousOrder = oldOrder;
        animateLayoutChange([&] { m_services.setControlOrder(chosenOrder); });
    } else {
        requestLayout();
        requestPaint();
    }
}

void ControlCenterView::endDrag(std::string_view id)
{
    if (m_draggedId != id)
        return;
    dragSwapStates().erase(this);
    ui::View *view = viewForControl(id);
    const ui::RectF droppedRect = m_dragRect;
    m_draggedId.clear();
    if (view) {
        view->setGeometry(droppedRect);
        view->setTransform({{}, 1.04});
        view->setOpacity(0.96);
    }
    animateLayoutChange([] {});
}

void ControlCenterView::cancelDrag()
{
    for (ControlEditOverlay *overlay : m_editOverlays)
        overlay->resetPress();
    if (!m_draggedId.empty())
        endDrag(std::string(m_draggedId));
}

void ControlCenterView::animateLayoutChange(std::function<void()> mutate)
{
    const double beforeH = layoutHeight();
    std::vector<ui::View *> controls = {m_wireless,   m_ethernet, m_bluetooth, m_media,
                                        m_darkMode,   m_doNotDisturb, m_camera, m_microphone,
                                        m_screenshot, m_screenRecord, m_brightness, m_displayCard,
                                        m_sound};
    struct BeforeState {
        ui::RectF rect;
        double opacity = 1;
        double scale = 1;
        bool visible = false;
    };
    std::unordered_map<const ui::View *, BeforeState> before;
    for (ui::View *view : controls) {
        if (!view)
            continue;
        const auto it = m_slotMotions.find(view);
        if (it != m_slotMotions.end()) {
            before[view] = {it->second.currentRect, it->second.currentOpacity, it->second.currentScale,
                            view->isVisible()};
        } else {
            before[view] = {view->geometry(), view->opacity(), view->transform().scale, view->isVisible()};
        }
    }
    if (m_slotAnim)
        m_slotAnim->stop();
    m_slotMotions.clear();

    mutate();
    refresh();

    if (!window() || !isVisible()) {
        for (ui::View *view : controls) {
            if (view) {
                view->setOpacity(1);
                view->setTransform({});
            }
        }
        return;
    }

    if (m_separate)
        layoutSeparateGrid(true);
    else
        layout();
    requestLayout();

    bool anyMotion = false;
    ui::View *draggedView = m_draggedId.empty() ? nullptr : viewForControl(m_draggedId);
    for (ui::View *view : controls) {
        if (!view || view == draggedView)
            continue;
        const BeforeState prev = before[view];
        const bool nowVisible = view->isVisible();
        if (!prev.visible && !nowVisible)
            continue;
        SlotMotion motion;
        if (!prev.visible && nowVisible) {
            motion.fromRect = view->geometry();
            motion.toRect = view->geometry();
            motion.fromOpacity = 0;
            motion.toOpacity = 1;
            motion.fromScale = 0.72;
            motion.toScale = 1;
            anyMotion = true;
        } else if (prev.visible && !nowVisible) {
            view->setVisible(true);
            motion.fromRect = prev.rect;
            motion.toRect = prev.rect;
            motion.fromOpacity = prev.opacity;
            motion.toOpacity = 0;
            motion.fromScale = prev.scale;
            motion.toScale = 0.72;
            motion.removing = true;
            anyMotion = true;
        } else {
            motion.fromRect = prev.rect;
            motion.toRect = view->geometry();
            motion.fromOpacity = prev.opacity;
            motion.toOpacity = 1;
            motion.fromScale = prev.scale;
            motion.toScale = 1;
            if (motion.fromRect != motion.toRect || motion.fromOpacity != 1 || motion.fromScale != 1)
                anyMotion = true;
        }
        motion.currentRect = motion.fromRect;
        motion.currentOpacity = motion.fromOpacity;
        motion.currentScale = motion.fromScale;
        view->setGeometry(motion.currentRect);
        view->setOpacity(motion.currentOpacity);
        view->setTransform({{}, motion.currentScale});
        m_slotMotions[view] = motion;
    }

    const double afterH = rawLayoutHeight();
    m_slotHeightFrom = beforeH;
    m_slotHeightTo = afterH;
    m_slotHeightCurrent = beforeH;
    if (std::abs(afterH - beforeH) > 0.5)
        anyMotion = true;

    if (!anyMotion) {
        m_slotMotions.clear();
        for (ui::View *view : controls) {
            if (view) {
                view->setOpacity(1);
                view->setTransform({});
            }
        }
        return;
    }

    if (!m_slotAnim) {
        m_slotAnim = std::make_unique<ui::Animation>(window());
        m_slotAnim->setDuration(kSlotDuration);
        m_slotAnim->setEasing(ui::Animation::Easing::Linear);
        m_slotAnim->onUpdate = [this](double t) {
            const double p = panel::glide(t);
            m_slotHeightCurrent = m_slotHeightFrom + (m_slotHeightTo - m_slotHeightFrom) * p;
            for (auto &[view, motion] : m_slotMotions) {
                motion.currentRect = lerpRect(motion.fromRect, motion.toRect, p);
                motion.currentOpacity = motion.fromOpacity + (motion.toOpacity - motion.fromOpacity) * p;
                motion.currentScale = motion.fromScale + (motion.toScale - motion.fromScale) * p;
                auto *mutableView = const_cast<ui::View *>(view);
                mutableView->setGeometry(motion.currentRect);
                mutableView->setOpacity(motion.currentOpacity);
                mutableView->setTransform({{}, motion.currentScale});
            }
            requestLayout();
            if (onHeightChanged)
                onHeightChanged();
        };
        m_slotAnim->onFinished = [this] {
            for (auto &[view, motion] : m_slotMotions) {
                auto *mutableView = const_cast<ui::View *>(view);
                if (motion.removing)
                    mutableView->setVisible(false);
                mutableView->setOpacity(1);
                mutableView->setTransform({});
            }
            m_slotMotions.clear();
            requestLayout();
            if (onHeightChanged)
                onHeightChanged();
        };
    }
    m_slotAnim->start();
}

void ControlCenterView::applyAnimatedSlot(ui::View *view, const ui::RectF &targetRect, bool apply)
{
    if (!apply || !view)
        return;
    if (!m_draggedId.empty() && view == viewForControl(m_draggedId)) {
        view->setGeometry(m_dragRect);
        view->setOpacity(0.96);
        view->setTransform({{}, 1.04});
        return;
    }
    if (m_slotAnim && m_slotAnim->isRunning()) {
        const auto it = m_slotMotions.find(view);
        if (it != m_slotMotions.end()) {
            view->setGeometry(it->second.currentRect);
            view->setOpacity(it->second.currentOpacity);
            view->setTransform({{}, it->second.currentScale});
            return;
        }
    }
    view->setGeometry(targetRect);
}

void ControlCenterView::setEditing(bool editing)
{
    if (!m_services.supportsControlEditing())
        editing = false;
    if (editing == m_editing)
        return;
    if (!editing)
        cancelDrag();
    const double before = layoutHeight();
    m_editing = editing;
    m_editTarget = editing ? 1.0 : 0.0;
    syncEditUi();
    if (!window() || !isVisible()) {
        if (m_editAnim)
            m_editAnim->stop();
        m_editProgress = m_editTarget;
        if (m_editButton)
            m_editButton->setProgress(m_editProgress);
        if (m_addTray) {
            m_addTray->setVisible(m_editing && m_addTray->hasEntries());
            m_addTray->setOpacity(m_editProgress);
            m_addTray->setClipsChildren(false);
        }
        requestLayout();
        if (layoutHeight() != before && onHeightChanged)
            onHeightChanged();
        return;
    }
    if (!m_editAnim) {
        m_editAnim = std::make_unique<ui::Animation>(window());
        m_editAnim->setDuration(kEditDuration);
        m_editAnim->setEasing(ui::Animation::Easing::Linear);
        m_editAnim->onUpdate = [this](double t) {
            m_editProgress = m_editFrom + (m_editTarget - m_editFrom) * panel::glide(t);
            if (m_editButton)
                m_editButton->setProgress(m_editProgress);
            if (m_addTray) {
                m_addTray->setClipsChildren(m_editProgress < 1.0);
                m_addTray->setOpacity(m_editProgress);
            }
            requestLayout();
            if (onHeightChanged)
                onHeightChanged();
        };
        m_editAnim->onFinished = [this] {
            m_editProgress = m_editTarget;
            if (m_editButton)
                m_editButton->setProgress(m_editProgress);
            if (m_addTray) {
                m_addTray->setVisible(m_editing && m_addTray->hasEntries());
                m_addTray->setClipsChildren(false);
                m_addTray->setOpacity(m_editProgress);
            }
            requestLayout();
            if (onHeightChanged)
                onHeightChanged();
        };
    }
    m_editAnim->stop();
    m_editFrom = m_editProgress;
    if (m_addTray && m_addTray->hasEntries())
        m_addTray->setVisible(true);
    m_editAnim->start();
}

void ControlCenterView::syncEditUi()
{
    if (m_editButton) {
        m_editButton->setVisible(m_services.supportsControlEditing());
        m_editButton->refreshMetrics();
        m_editButton->setProgress(m_editProgress);
    }
    if (m_addTray) {
        if (m_editing) {
            const std::vector<std::string> hidden = hiddenControls();
            std::vector<AddControlsTray::Entry> entries;
            const bool white = panel::dark(this);
            for (const std::string &id : hidden)
                entries.push_back({id, controlTitle(id), controlIcon(id, white)});
            m_addTray->setEntries(std::move(entries));
        }
        m_addTray->setVisible((m_editing || m_editProgress > 0.001) && m_addTray->hasEntries());
        m_addTray->setOpacity(m_editProgress);
    }
}

ui::View *ControlCenterView::editButton() const
{
    return m_editButton;
}

ui::View *ControlCenterView::removeButtonFor(std::string_view id) const
{
    for (ControlEditOverlay *overlay : m_editOverlays) {
        if (overlay->id() == id)
            return overlay->removeButton();
    }
    return nullptr;
}

ui::View *ControlCenterView::resizeButtonFor(std::string_view id) const
{
    for (ControlEditOverlay *overlay : m_editOverlays) {
        if (overlay->id() == id)
            return overlay->resizeButton();
    }
    return nullptr;
}

ui::View *ControlCenterView::addRowFor(std::string_view id) const
{
    return m_addTray ? m_addTray->rowFor(id) : nullptr;
}

std::vector<CardItem *> ControlCenterView::pills() const
{
    std::vector<CardItem *> result;
    for (const std::string &id : m_services.controlOrder()) {
        CardItem *card = id == "wifi" ? m_wireless : id == "ethernet" ? m_ethernet : id == "bluetooth" ? m_bluetooth : nullptr;
        if (card && card->isVisible())
            result.push_back(card);
    }
    return result;
}

std::vector<CardItem *> ControlCenterView::circles() const
{
    std::vector<CardItem *> result;
    for (const std::string &id : m_services.controlOrder()) {
        CardItem *card = id == "dark_mode"        ? m_darkMode
                : id == "do_not_disturb"          ? m_doNotDisturb
                : id == "camera"                  ? m_camera
                : id == "microphone"              ? m_microphone
                : id == "screenshot"              ? m_screenshot
                : id == "screen_record"           ? m_screenRecord
                                                  : nullptr;
        if (card && card->isVisible())
            result.push_back(card);
    }
    return result;
}

// The device users on top; connection pills beside the media square and
// quick toggles above the Display and Sound sliders.
double ControlCenterView::separateHeight() const
{
    return layoutSeparateGrid(false);
}

void ControlCenterView::layoutSeparate()
{
    layoutSeparateGrid(true);
}

ControlCenterView::GridPlan ControlCenterView::buildGridPlan(const std::vector<std::string> &order,
                                                                   double startY) const
{
    const double cell = panel::kModuleCell;
    const double gap = panel::kModuleGap;
    const double rowStep = cell + gap;
    const double half = 2 * cell + gap;
    const auto colX = [&](int col) { return col * rowStep; };

    GridPlan plan;
    plan.startY = startY;
    double y = startY;
    double sectionY = startY;
    std::vector<std::array<bool, 4>> gridRows;
    const auto ensureRows = [&](size_t needed) {
        if (gridRows.size() < needed)
            gridRows.resize(needed, {false, false, false, false});
    };
    const auto canFit = [&](size_t r, int c, int w, int h) {
        if (c < 0 || c + w > 4)
            return false;
        for (int dr = 0; dr < h; ++dr) {
            for (int dc = 0; dc < w; ++dc) {
                const size_t rr = r + size_t(dr);
                if (rr < gridRows.size() && gridRows[rr][size_t(c + dc)])
                    return false;
            }
        }
        return true;
    };
    const auto reserve = [&](size_t r, int c, int w, int h) {
        ensureRows(r + size_t(h));
        for (int dr = 0; dr < h; ++dr) {
            for (int dc = 0; dc < w; ++dc)
                gridRows[r + size_t(dr)][size_t(c + dc)] = true;
        }
    };
    const auto flushGrid = [&](size_t insertIdx) {
        if (gridRows.empty())
            return;
        for (size_t r = 0; r < gridRows.size(); ++r) {
            for (int c = 0; c < 4; ++c) {
                if (!gridRows[r][size_t(c)])
                    plan.emptySlots.push_back({{colX(c), sectionY + double(r) * rowStep, cell, cell}, insertIdx});
            }
        }
        y += double(gridRows.size()) * rowStep;
        gridRows.clear();
        sectionY = y;
    };

    for (size_t i = 0; i < order.size(); ++i) {
        const std::string &id = order[i];
        ui::View *view = viewForControl(id);
        if (!view || !view->isVisible())
            continue;
        const auto motIt = m_slotMotions.find(view);
        if (motIt != m_slotMotions.end() && motIt->second.removing)
            continue;

        if (view == m_brightness || view == m_sound) {
            flushGrid(i);
            const double height = static_cast<TileSlider *>(view)->heightForWidth(kSeparateWidth);
            plan.targetRects[id] = {0, y, kSeparateWidth, height};
            y += height + gap;
            sectionY = y;
            continue;
        }

        if (gridRows.empty())
            sectionY = y;

        if (view == m_media) {
            size_t placedR = 0;
            int placedC = 0;
            bool found = false;
            for (size_t r = 0; !found; ++r) {
                for (int c : {0, 2, 1}) {
                    if (canFit(r, c, 2, 2)) {
                        placedR = r;
                        placedC = c;
                        found = true;
                        break;
                    }
                }
            }
            reserve(placedR, placedC, 2, 2);
            plan.targetRects[id] = {colX(placedC), sectionY + double(placedR) * rowStep, half, half};
            continue;
        }

        const bool isPill = effectiveShapeName(id) == "pill";
        const int wCells = isPill ? 2 : 1;
        size_t placedR = 0;
        int placedC = 0;
        bool found = false;
        for (size_t r = 0; !found; ++r) {
            const int candidates[4] = {0, isPill ? 2 : 1, isPill ? 1 : 2, isPill ? -1 : 3};
            for (int c : candidates) {
                if (canFit(r, c, wCells, 1)) {
                    placedR = r;
                    placedC = c;
                    found = true;
                    break;
                }
            }
        }
        reserve(placedR, placedC, wCells, 1);
        plan.targetRects[id] = {colX(placedC), sectionY + double(placedR) * rowStep, isPill ? half : cell, cell};
    }
    flushGrid(order.size());
    for (int c = 0; c < 4; ++c)
        plan.emptySlots.push_back({{colX(c), y, cell, cell}, order.size()});
    plan.endY = y;
    return plan;
}

double ControlCenterView::layoutSeparateGrid(bool apply) const
{
    const double cell = panel::kModuleCell;
    const double gap = panel::kModuleGap;
    const double rowStep = cell + gap;
    const double half = 2 * cell + gap;
    const auto place = [&](ui::View *view, const ui::RectF &rect) {
        if (apply)
            const_cast<ControlCenterView *>(this)->applyAnimatedSlot(view, rect, true);
    };
    const auto setShape = [&](CardItem *card, CardItem::Shape shape) {
        if (apply)
            card->setShape(shape);
    };
    const auto colX = [&](int col) { return col * rowStep; };

    double y = 0;
    if (m_users->isVisible()) {
        // A capsule as wide as its names, centred over the modules.
        const double height = m_users->heightForWidth(kSeparateWidth);
        if (apply) {
            const double width = m_users->widthFor(kSeparateWidth);
            place(m_users, {(kSeparateWidth - width) / 2, y, width, height});
        }
        y += height + gap;
    }

    const std::vector<CardItem *> shownPills = pills();
    const std::vector<CardItem *> toggles = circles();
    const bool hasDisplay = m_displayCard->isVisible();
    const bool hasMedia = m_media->isVisible();
    const double topY = y;

    const bool classicFour = hasMedia && toggles.size() == 4 && !m_services.supportsControlEditing() && !m_editing
            && m_darkMode->isVisible() && m_doNotDisturb->isVisible() && m_camera->isVisible()
            && m_microphone->isVisible();

    if (classicFour) {
        if (shownPills.empty()) {
            if (apply)
                m_media->setSquare(false);
            place(m_media, {0, topY, kSeparateWidth, half});
            y = topY + half + gap;
            if (hasDisplay) {
                setShape(m_camera, CardItem::Shape::Circle);
                place(m_camera, {colX(0), y, cell, cell});
                setShape(m_microphone, CardItem::Shape::Circle);
                place(m_microphone, {colX(1), y, cell, cell});
                setShape(m_displayCard, CardItem::Shape::Pill);
                place(m_displayCard, {colX(2), y, half, cell});
                y += rowStep;
                setShape(m_darkMode, CardItem::Shape::Pill);
                place(m_darkMode, {colX(0), y, half, cell});
                setShape(m_doNotDisturb, CardItem::Shape::Pill);
                place(m_doNotDisturb, {colX(2), y, half, cell});
                y += rowStep;
            } else {
                int col = 0;
                for (CardItem *toggle : toggles) {
                    setShape(toggle, CardItem::Shape::Circle);
                    place(toggle, {colX(col++), y, cell, cell});
                }
                y += rowStep;
            }
        } else if (shownPills.size() == 1) {
            setShape(shownPills[0], CardItem::Shape::Pill);
            place(shownPills[0], {0, topY, half, cell});
            setShape(m_doNotDisturb, CardItem::Shape::Pill);
            place(m_doNotDisturb, {0, topY + rowStep, half, cell});
            if (apply)
                m_media->setSquare(true);
            place(m_media, {half + gap, topY, half, half});
            y = topY + half + gap;
            if (hasDisplay) {
                int col = 0;
                for (CardItem *toggle : {m_darkMode, m_displayCard, m_camera, m_microphone}) {
                    setShape(toggle, CardItem::Shape::Circle);
                    place(toggle, {colX(col++), y, cell, cell});
                }
            } else {
                setShape(m_darkMode, CardItem::Shape::Pill);
                place(m_darkMode, {colX(0), y, half, cell});
                setShape(m_camera, CardItem::Shape::Circle);
                place(m_camera, {colX(2), y, cell, cell});
                setShape(m_microphone, CardItem::Shape::Circle);
                place(m_microphone, {colX(3), y, cell, cell});
            }
            y += rowStep;
        } else if (shownPills.size() == 2) {
            for (size_t i = 0; i < 2; ++i) {
                setShape(shownPills[i], CardItem::Shape::Pill);
                place(shownPills[i], {0, topY + i * rowStep, half, cell});
            }
            if (apply)
                m_media->setSquare(true);
            place(m_media, {half + gap, topY, half, half});
            y = topY + half + gap;
            if (hasDisplay) {
                setShape(m_camera, CardItem::Shape::Circle);
                place(m_camera, {colX(0), y, cell, cell});
                setShape(m_microphone, CardItem::Shape::Circle);
                place(m_microphone, {colX(1), y, cell, cell});
                setShape(m_displayCard, CardItem::Shape::Pill);
                place(m_displayCard, {colX(2), y, half, cell});
                y += rowStep;
                setShape(m_darkMode, CardItem::Shape::Pill);
                place(m_darkMode, {colX(0), y, half, cell});
                setShape(m_doNotDisturb, CardItem::Shape::Pill);
                place(m_doNotDisturb, {colX(2), y, half, cell});
                y += rowStep;
            } else {
                int col = 0;
                for (CardItem *toggle : toggles) {
                    setShape(toggle, CardItem::Shape::Circle);
                    place(toggle, {colX(col++), y, cell, cell});
                }
                y += rowStep;
            }
        } else {
            for (size_t i = 0; i < 3; ++i) {
                setShape(shownPills[i], CardItem::Shape::Pill);
                place(shownPills[i], {0, topY + i * rowStep, half, cell});
            }
            if (apply)
                m_media->setSquare(true);
            place(m_media, {half + gap, topY, half, half});
            setShape(m_camera, CardItem::Shape::Circle);
            place(m_camera, {colX(2), topY + 2 * rowStep, cell, cell});
            setShape(m_microphone, CardItem::Shape::Circle);
            place(m_microphone, {colX(3), topY + 2 * rowStep, cell, cell});
            y = topY + 3 * rowStep;
            if (hasDisplay) {
                setShape(m_darkMode, CardItem::Shape::Circle);
                place(m_darkMode, {colX(0), y, cell, cell});
                setShape(m_displayCard, CardItem::Shape::Circle);
                place(m_displayCard, {colX(1), y, cell, cell});
                setShape(m_doNotDisturb, CardItem::Shape::Pill);
                place(m_doNotDisturb, {colX(2), y, half, cell});
            } else {
                setShape(m_darkMode, CardItem::Shape::Pill);
                place(m_darkMode, {colX(0), y, half, cell});
                setShape(m_doNotDisturb, CardItem::Shape::Pill);
                place(m_doNotDisturb, {colX(2), y, half, cell});
            }
            y += rowStep;
        }
        for (TileSlider *slider : {m_brightness, m_sound}) {
            if (!slider->isVisible())
                continue;
            const double height = slider->heightForWidth(kSeparateWidth);
            place(slider, {0, y, kSeparateWidth, height});
            y += height + gap;
        }
    } else {
        const GridPlan plan = buildGridPlan(m_services.controlOrder(), y);
        if (apply) {
            m_targetRects = plan.targetRects;
            m_emptySlots = plan.emptySlots;
            m_gridStartY = plan.startY;
        }
        for (const std::string &id : m_services.controlOrder()) {
            const auto it = plan.targetRects.find(id);
            if (it == plan.targetRects.end())
                continue;
            ui::View *view = viewForControl(id);
            if (!view)
                continue;
            if (view == m_media) {
                if (apply)
                    m_media->setSquare(true);
            } else if (view != m_brightness && view != m_sound) {
                const bool isPill = effectiveShapeName(id) == "pill";
                setShape(static_cast<CardItem *>(view), isPill ? CardItem::Shape::Pill : CardItem::Shape::Circle);
            }
            place(view, it->second);
        }
        y = plan.endY;
    }

    if (!m_separate) {
        m_targetRects.clear();
        m_emptySlots.clear();
    }
    if (m_addTray && m_addTray->isVisible()) {
        const double trayH = m_addTray->heightForEntries() * m_editProgress;
        if (apply)
            m_addTray->setGeometry({0, y, kSeparateWidth, trayH});
        if (trayH > 0)
            y += trayH + gap;
    }

    if (m_editButton && m_editButton->isVisible()) {
        const double btnW = m_editButton->preferredWidth();
        const double targetY = y;
        const double btnY = (m_slotAnim && m_slotAnim->isRunning())
                ? std::max(0.0, m_slotHeightCurrent - kEditPillHeight)
                : targetY;
        if (apply)
            m_editButton->setGeometry({(kSeparateWidth - btnW) / 2, btnY, btnW, kEditPillHeight});
        y = targetY + kEditPillHeight + gap;
    }

    if (apply) {
        for (ControlEditOverlay *overlay : m_editOverlays) {
            ui::View *target = viewForControl(overlay->id());
            const auto it = m_slotMotions.find(target);
            const bool removing = it != m_slotMotions.end() && it->second.removing;
            const bool active = (m_editing || m_editProgress > 0.001) && target && target->isVisible() && !removing;
            overlay->setVisible(active);
            if (active) {
                overlay->setResizable(isResizableControl(overlay->id()));
                overlay->setGeometry(target->geometry());
                overlay->setOpacity(m_editProgress * target->opacity());
                const double scale = (!m_draggedId.empty() && overlay->id() == m_draggedId)
                        ? 1.04
                        : (0.55 + 0.45 * m_editProgress);
                overlay->setTransform({{}, scale});
            }
        }
    }
    return std::max(1.0, y - gap);
}

double ControlCenterView::radiusOf(const ui::View *module) const
{
    if (!m_separate)
        return panel::tileRadius();
    if (module == m_users)
        return module->geometry().height / 2;
    if (isCircularModule(module))
        return panel::kModuleCell / 2;
    const double radius = module == m_media ? panel::mediaRadius() : panel::moduleRadius();
    return std::min(radius, module->geometry().height / 2);
}

bool ControlCenterView::isCircularModule(const ui::View *module) const
{
    return module != m_media && module != m_brightness && module != m_sound;
}

render::GlassParams ControlCenterView::glassOf(const ui::View *module) const
{
    const ui::RectF rect = module->geometry();
    return panel::fittedGlass(module == m_media ? panel::mediaGlass() : panel::moduleGlass(),
                              std::min(rect.width, rect.height));
}

static base::RectF windowRect(const ui::View *view)
{
    const ui::PointF origin = view->mapToWindow({0, 0});
    const ui::PointF end = view->mapToWindow({view->geometry().width, view->geometry().height});
    return base::RectF(origin.x, origin.y, end.x - origin.x, end.y - origin.y);
}

void ControlCenterView::appendGlass(std::vector<render::BackdropItem> &items, float opacity,
                                    const GlassPresence &presence, const ui::View *skip) const
{
    if (opacity <= 0)
        return;
    const std::optional<PresenceStyle> &style = shellStyle().controlCenter.presence;
    const auto add = [&](const ui::View *module, bool circular) {
        const base::RectF rect = windowRect(module);
        const float itemOpacity = opacity * float(module->opacity());
        if (!module->isVisible() || module == skip || rect.isEmpty() || itemOpacity <= 0.001f)
            return;
        render::BackdropItem item;
        item.rect = rect;
        item.radius = radiusOf(module);
        item.opacity = itemOpacity;
        item.circular = circular;
        items.push_back(presentItem(item, glassOf(module), style.value_or(PresenceStyle {}), presence));
    };
    add(m_users, true);
    if (m_services.supportsControlEditing()) {
        for (const std::string &id : m_services.controlOrder()) {
            if (id == m_draggedId)
                continue;
            if (ui::View *view = viewForControl(id))
                add(view, isCircularModule(view));
        }
        if (!m_draggedId.empty()) {
            if (ui::View *dragView = viewForControl(m_draggedId))
                add(dragView, isCircularModule(dragView));
        }
    } else {
        for (const CardItem *pill : pills())
            add(pill, true);
        add(m_media, false);
        for (const CardItem *circle : circles())
            add(circle, true);
        add(m_displayCard, true);
        add(m_brightness, false);
        add(m_sound, false);
    }
    for (const auto &[view, motion] : m_slotMotions) {
        if (!motion.removing)
            continue;
        const bool circular = isCircularModule(view);
        add(view, circular);
    }
    if (!m_separate)
        m_targetRects.clear();
    if (m_addTray && m_addTray->isVisible()) {
        const base::RectF rect = windowRect(m_addTray);
        const float itemOpacity = opacity * float(m_addTray->opacity());
        if (!rect.isEmpty() && itemOpacity > 0.001f) {
            render::BackdropItem item;
            item.rect = rect;
            item.radius = std::min(panel::moduleRadius(), rect.height() / 2);
            item.opacity = itemOpacity;
            item.circular = false;
            items.push_back(presentItem(item, panel::fittedGlass(panel::moduleGlass(), std::min(rect.width(), rect.height())),
                                        style.value_or(PresenceStyle {}), presence));
        }
    }
    if (m_editButton && m_editButton->isVisible()) {
        const base::RectF rect = windowRect(m_editButton);
        const float itemOpacity = opacity * float(1.0 - 0.85 * m_editProgress);
        if (!rect.isEmpty() && itemOpacity > 0.001f) {
            render::BackdropItem item;
            item.rect = rect;
            item.radius = rect.height() / 2;
            item.opacity = itemOpacity;
            item.circular = true;
            item.joinAura = false;
            items.push_back(presentItem(item, panel::fittedGlass(panel::moduleGlass(), std::min(rect.width(), rect.height())),
                                        style.value_or(PresenceStyle {}), presence));
        }
    }
}

double ControlCenterView::rawSeparateHeight() const
{
    return layoutSeparateGrid(false);
}

double ControlCenterView::rawLayoutHeight() const
{
    if (m_separate)
        return rawSeparateHeight();
    const double width = kInnerWidth;
    std::vector<double> heights;
    if (m_users->isVisible())
        heights.push_back(m_users->heightForWidth(width));
    if (!m_connections.empty() || m_media->isVisible())
        heights.push_back(CardItem::kHeight + m_connectionExtent);
    const std::vector<CardItem *> toggles = circles();
    if (!toggles.empty()) {
        const size_t rows = (toggles.size() + 1) / 2;
        heights.push_back(double(rows) * CardItem::kHeight + double(rows - 1) * kGap);
    }
    if (m_brightness->isVisible())
        heights.push_back(m_brightness->heightForWidth(width));
    if (m_displayCard->isVisible())
        heights.push_back(CardItem::kHeight);
    if (m_sound->isVisible())
        heights.push_back(m_sound->heightForWidth(width));
    if (!m_separate)
        m_targetRects.clear();
    if (m_addTray && m_addTray->isVisible()) {
        const double trayH = m_addTray->heightForEntries() * m_editProgress;
        if (trayH > 0)
            heights.push_back(trayH);
    }
    if (m_editButton && m_editButton->isVisible())
        heights.push_back(kEditPillHeight);
    if (heights.empty())
        return kEditPillHeight;
    double height = 0;
    for (double value : heights)
        height += value;
    return height + double(heights.size() - 1) * kGap;
}

double ControlCenterView::layoutHeight() const
{
    if (m_slotAnim && m_slotAnim->isRunning())
        return m_slotHeightCurrent;
    return rawLayoutHeight();
}

double ControlCenterView::windowHeight(double scale) const
{
    if (!m_separate)
        return std::ceil(layoutHeight() + 2 * kGap);

    double size = std::ceil(layoutHeight());
    for (int i = 0; i < 120 && std::abs(size * scale - std::round(size * scale)) > 0.001; ++i)
        ++size;
    return size;
}

void ControlCenterView::layout()
{
    if (m_darkModeShown != ui::Theme::current().darkMode) {
        m_darkModeShown = ui::Theme::current().darkMode;
        m_darkMode->setChecked(m_darkModeShown);
        m_darkMode->setStatus(m_darkModeShown ? tr("On") : tr("Off"));
        m_media->setState(m_services.media());
    }
    if (m_separate) {
        layoutSeparate();
        return;
    }

    const double width = kInnerWidth;
    double y = kGap;

    if (m_users->isVisible()) {
        const double height = m_users->heightForWidth(width);
        m_users->setGeometry({kGap, y, width, height});
        y += height + kGap;
    }

    const double area = CardItem::kHeight + m_connectionExtent;
    for (CardItem *card : m_connections)
        card->setClipsChildren(m_connectionExtent < kRowStep);
    if (!m_connections.empty() || m_media->isVisible()) {
        if (m_connections.size() == 2 && m_media->isVisible()) {
            const double row = (area - kGap) / 2;
            applyAnimatedSlot(m_connections[0], {kGap, y, kColumn, row}, true);
            applyAnimatedSlot(m_connections[1], {kGap, y + row + kGap, kColumn, row}, true);
            applyAnimatedSlot(m_media, {kColumn + 2 * kGap, y, kColumn, area}, true);
        } else if (m_media->isVisible()) {
            const double row = std::max(0.0, m_connectionExtent - kGap);
            if (!m_connections.empty())
                applyAnimatedSlot(m_connections.front(), {kGap, y, width, row}, true);
            applyAnimatedSlot(m_media, {kGap, y + m_connectionExtent, width, CardItem::kHeight}, true);
        } else {
            const double row = m_connections.size() >= 2 ? (area - kGap) / 2 : area;
            for (size_t i = 0; i < m_connections.size(); ++i)
                applyAnimatedSlot(m_connections[i], {kGap, y + i * (row + kGap), width, row}, true);
        }
        y += area + kGap;
    }

    const std::vector<CardItem *> toggles = circles();
    if (!toggles.empty()) {
        int index = 0;
        for (CardItem *card : toggles) {
            card->setShape(CardItem::Shape::Tile);
            applyAnimatedSlot(card,
                              {kGap + (index % 2) * (kColumn + kGap), y + (index / 2) * kRowStep, kColumn,
                               CardItem::kHeight},
                              true);
            ++index;
        }
        y += double((toggles.size() + 1) / 2) * kRowStep;
    }

    if (m_displayCard->isVisible()) {
        m_displayCard->setShape(CardItem::Shape::Tile);
        applyAnimatedSlot(m_displayCard, {kGap, y, width, CardItem::kHeight}, true);
        y += CardItem::kHeight + kGap;
    }
    for (const std::string &id : m_services.controlOrder()) {
        if (id != "brightness" && id != "sound")
            continue;
        TileSlider *slider = id == "brightness" ? m_brightness : m_sound;
        if (!slider->isVisible())
            continue;
        const double height = slider->heightForWidth(width);
        applyAnimatedSlot(slider, {kGap, y, width, height}, true);
        y += height + kGap;
    }
    if (!m_separate)
        m_targetRects.clear();
    if (m_addTray && m_addTray->isVisible()) {
        const double trayH = m_addTray->heightForEntries() * m_editProgress;
        m_addTray->setGeometry({kGap, y, width, trayH});
        if (trayH > 0)
            y += trayH + kGap;
    }
    if (m_editButton && m_editButton->isVisible()) {
        const double btnW = m_editButton->preferredWidth();
        const double btnY = (m_slotAnim && m_slotAnim->isRunning())
                ? std::max(kGap, m_slotHeightCurrent + kGap - kEditPillHeight)
                : y;
        m_editButton->setGeometry({kGap + (width - btnW) / 2, btnY, btnW, kEditPillHeight});
        y += kEditPillHeight + kGap;
    }
    for (ControlEditOverlay *overlay : m_editOverlays) {
        ui::View *target = viewForControl(overlay->id());
        const auto it = m_slotMotions.find(target);
        const bool removing = it != m_slotMotions.end() && it->second.removing;
        const bool active = (m_editing || m_editProgress > 0.001) && target && target->isVisible() && !removing;
        overlay->setVisible(active);
        if (active) {
            overlay->setResizable(isResizableControl(overlay->id()));
            overlay->setGeometry(target->geometry());
            overlay->setOpacity(m_editProgress * target->opacity());
            overlay->setTransform({{}, 0.55 + 0.45 * m_editProgress});
        }
    }
}

static double windowScale(const ui::View *view)
{
    const ui::Window *window = view->window();
    return window && window->scale() > 0 ? window->scale() : 1;
}

static double lerp(double from, double to, double t)
{
    return from + (to - from) * t;
}

static double ramp(double from, double to, double t)
{
    return std::clamp((t - from) / (to - from), 0.0, 1.0);
}

ControlCenterPager::ControlCenterPager(std::unique_ptr<ControlCenterView> main)
{
    m_main = main.get();
    addChild(std::move(main));
    m_main->onHeightChanged = [this] { sizeChanged(); };
    panel::setControlCenterRoot(this, true);
    if (shellStyle().controlCenter.details == DetailsStyle::FromModule) {
        m_sheet = addChild<ui::View>();
        m_sheet->setClipsChildren(true);
        m_sheet->setVisible(false);
    }
}

ControlCenterPager::~ControlCenterPager()
{
    panel::setControlCenterRoot(this, false);
}

bool ControlCenterPager::isSliding() const
{
    return m_tween && m_tween->isRunning();
}

void ControlCenterPager::showDetail(std::unique_ptr<StatusPanelView> page)
{
    ui::View *holder = m_sheet ? m_sheet : this;
    if (m_detail)
        holder->takeChild(m_detail);
    m_detail = page.get();
    holder->addChild(std::move(page));
    m_source = m_main->takeDetailSource();
    if (m_sheet)
        m_sheet->setVisible(true);
    m_detail->onShownBottomChanged = [this] {
        requestLayout();
        sizeChanged();
    };
    m_detail->setGeometry({0, 0, windowWidth(), m_detail->contentHeight()});
    m_detail->setShown(false);
    m_detail->setShown(true);
    slideTo(1);
}

void ControlCenterPager::showMain()
{
    if (m_detail)
        slideTo(0);
}

void ControlCenterPager::slideTo(double target)
{
    m_target = target;
    if (!window() || m_progress == target) {
        if (m_tween)
            m_tween->stop();
        setProgress(target);
        settle();
        return;
    }
    if (!m_tween) {
        m_tween = std::make_unique<ui::Animation>(window());
        m_tween->setDuration(status_panel::kHeightDuration);
        m_tween->setEasing(ui::Animation::Easing::Linear);
        m_tween->onUpdate = [this](double t) {
            const double eased = panel::cubicBezier(0.30, 0.28, 0.22, 1.0, t);
            setProgress(m_from + (m_target - m_from) * eased);
        };
        m_tween->onFinished = [this] { settle(); };
    }
    m_tween->stop();
    m_from = m_progress;
    m_main->setVisible(true);
    m_main->setLayered(true);
    m_detail->setLayered(true);
    if (!m_sheet) {
        setClipsChildren(true);
        setChildClipRadius(componentRadius(ShellComponent::ControlCenter, panel::kPanelRadius));
    }
    m_tween->start();
}

void ControlCenterPager::setProgress(double progress)
{
    if (progress == m_progress)
        return;
    m_progress = progress;
    requestLayout();
    sizeChanged();
}

void ControlCenterPager::settle()
{
    if (m_target == 0 && m_detail) {
        (m_sheet ? m_sheet : this)->takeChild(m_detail);
        m_detail = nullptr;
        m_source = nullptr;
        if (m_sheet)
            m_sheet->setVisible(false);
    }
    m_main->setVisible(m_target == 0);
    m_main->setLayered(false);
    if (m_detail)
        m_detail->setLayered(false);
    setClipsChildren(false);
    requestLayout();
    sizeChanged();
}

void ControlCenterPager::sizeChanged()
{
    if (onSizeChanged)
        onSizeChanged();
}

double ControlCenterPager::windowHeight(double scale) const
{
    const double main = m_main->windowHeight(scale);
    if (!m_detail)
        return main;
    const double detail = detailHeight();
    if (m_progress <= 0)
        return main;
    if (m_progress >= 1)
        return detail;
    if (holdsMorphRoom())
        return std::max(main, detail);
    return std::round(main + (detail - main) * m_progress);
}

double ControlCenterPager::detailHeight() const
{
    return m_detail ? std::max(1.0, std::round(m_detail->shownBottom())) : 0;
}

bool ControlCenterPager::holdsMorphRoom() const
{
    return m_sheet && m_detail && m_progress > 0 && m_progress < 1;
}

ui::RectF ControlCenterPager::sourceRect() const
{
    if (m_source && m_source->isVisible())
        return m_source->geometry();
    return {0, 0, windowWidth(), detailHeight()};
}

ui::RectF ControlCenterPager::morphPanelRect() const
{
    const double main = m_main->windowHeight(windowScale(this));
    return {0, 0, windowWidth(), lerp(main, detailHeight(), m_progress)};
}

base::RectF ControlCenterPager::glassRoom() const
{
    return holdsMorphRoom() ? windowRect(this) : base::RectF();
}

double ControlCenterPager::sourceRadius() const
{
    const double page = componentRadius(ShellComponent::ControlCenter, panel::kPanelRadius);
    return m_source && m_source->isVisible() ? m_main->radiusOf(m_source) : page;
}

ui::RectF ControlCenterPager::sheetRect() const
{
    const ui::RectF from = sourceRect();
    const double t = m_progress;
    return {lerp(from.x, 0, t), lerp(from.y, 0, t), lerp(from.width, windowWidth(), t),
            lerp(from.height, detailHeight(), t)};
}

double ControlCenterPager::sheetRadius() const
{
    const ui::RectF sheet = sheetRect();
    const double page = componentRadius(ShellComponent::ControlCenter, panel::kPanelRadius);
    return std::min(lerp(sourceRadius(), page, m_progress), std::min(sheet.width, sheet.height) / 2);
}

// The page grows out of its module, its contents fading in as the other
// modules fade out where they are.
void ControlCenterPager::layoutGrowing()
{
    const double scale = windowScale(this);
    const auto snapped = [scale](double x) { return std::round(x * scale) / scale; };
    m_main->setOpacity(m_detail ? 1 - ramp(0, kFadeOut, m_progress) : 1);
    m_main->setTransform({});
    if (!m_detail)
        return;
    const ui::RectF sheet = sheetRect();
    m_sheet->setGeometry({snapped(sheet.x), snapped(sheet.y), snapped(sheet.width), snapped(sheet.height)});
    m_sheet->setChildClipRadius(sheetRadius());
    const double detailWidth = windowWidth();
    const double detailH = std::max(1.0, std::ceil(m_detail->shownBottom()));
    m_detail->setGeometry({0, 0, detailWidth, detailH});
    m_detail->setOpacity(ramp(kContentFrom, kContentTo, m_progress));
    if (m_main->isSeparate() && m_progress < 1) {
        const double minScale = std::max(0.55, sourceRect().width / std::max(1.0, detailWidth));
        const double contentScale = lerp(minScale, 1.0, m_progress);
        const ui::PointF offset((sheet.width - detailWidth) * 0.5, (sheet.height - detailH) * 0.5);
        m_detail->setTransform({offset, contentScale});
    } else {
        m_detail->setTransform({});
    }
}

void ControlCenterPager::layout()
{
    const double scale = windowScale(this);
    const auto snapped = [scale](double x) { return std::round(x * scale) / scale; };
    m_main->setGeometry({0, 0, m_main->width(), m_main->windowHeight(scale)});
    if (m_sheet) {
        layoutGrowing();
        return;
    }
    m_main->setOpacity(1 - m_progress);
    m_main->setTransform({{snapped(-kSlide * m_progress), 0}, 1});
    if (m_detail) {
        m_detail->setGeometry({0, 0, windowWidth(), std::max(1.0, std::ceil(m_detail->shownBottom()))});
        m_detail->setOpacity(m_progress);
        m_detail->setTransform({{snapped(kSlide * (1 - m_progress)), 0}, 1});
    }
}

void ControlCenterPager::childrenLaidOut()
{
    if (onGlassChanged)
        onGlassChanged();
}

// The glass a growing page wears on its way from its module's to the
// panel's.
static render::GlassParams between(const render::GlassParams &module, const render::GlassParams &page, double t)
{
    render::GlassParams glass = page;
    const auto mix = [t](float from, float to) { return float(lerp(from, to, t)); };
    glass.bevel = mix(module.bevel, page.bevel);
    glass.depth = mix(module.depth, page.depth);
    glass.profile = mix(module.profile, page.profile);
    glass.displacement = mix(module.displacement, page.displacement);
    glass.chroma = mix(module.chroma, page.chroma);
    glass.saturation = mix(module.saturation, page.saturation);
    glass.rim = mix(module.rim, page.rim);
    glass.tintRed = mix(module.tintRed, page.tintRed);
    glass.tintGreen = mix(module.tintGreen, page.tintGreen);
    glass.tintBlue = mix(module.tintBlue, page.tintBlue);
    glass.tintAlpha = mix(module.tintAlpha, page.tintAlpha);
    return glass;
}

void ControlCenterPager::appendGrowingGlass(std::vector<render::BackdropItem> &items,
                                            const GlassPresence &presence) const
{
    const bool grows = m_detail && m_source && m_source->isVisible();
    if (m_main->isVisible() && m_progress < 1) {
        m_main->appendGlass(items, float(m_detail ? 1 - ramp(0, kFadeOut, m_progress) : 1), presence,
                            grows ? m_source : nullptr);
    }
    if (!m_detail)
        return;
    const double scale = windowScale(this);
    const auto snapped = [scale](double x) { return std::round(x * scale) / scale; };
    const ui::RectF sheet = sheetRect();
    const ui::PointF start = mapToWindow({sheet.x, sheet.y});
    const ui::PointF end = mapToWindow({sheet.x + sheet.width, sheet.y + sheet.height});
    render::BackdropItem page;
    page.rect = base::RectF(snapped(start.x), snapped(start.y), snapped(end.x - start.x), snapped(end.y - start.y));
    page.radius = sheetRadius();
    page.opacity = float(grows ? 1.0 : m_progress);
    if (grows && m_main->isSeparate() && m_main->isCircularModule(m_source))
        page.cornerContinuity = float(m_progress);
    const std::optional<PresenceStyle> &style = shellStyle().controlCenter.presence;
    items.push_back(presentItem(page, between(grows ? m_main->glassOf(m_source) : panel::moduleGlass(),
                                              panel::controlCenterGlass(), m_progress),
                                style.value_or(PresenceStyle {}), presence));
}

// The one panel as a piece of glass in the morph's room, which the window's
// own glass would fill.
void ControlCenterPager::appendPanelGlass(std::vector<render::BackdropItem> &items,
                                          const GlassPresence &presence) const
{
    const double scale = windowScale(this);
    const auto snapped = [scale](double x) { return std::round(x * scale) / scale; };
    const ui::RectF rect = morphPanelRect();
    const ui::PointF start = mapToWindow({rect.x, rect.y});
    const ui::PointF end = mapToWindow({rect.x + rect.width, rect.y + rect.height});
    render::BackdropItem panel;
    panel.rect = base::RectF(snapped(start.x), snapped(start.y), snapped(end.x - start.x), snapped(end.y - start.y));
    panel.radius = componentRadius(ShellComponent::ControlCenter, panel::kPanelRadius);
    const std::optional<PresenceStyle> &style = shellStyle().controlCenter.presence;
    items.push_back(presentItem(panel, panel::controlCenterGlass(), style.value_or(PresenceStyle {}), presence));
}

std::vector<render::BackdropItem> ControlCenterPager::glass(const GlassPresence &presence) const
{
    std::vector<render::BackdropItem> items;
    if (!m_main->isSeparate()) {
        if (holdsMorphRoom())
            appendPanelGlass(items, presence);
        return items;
    }
    if (m_sheet) {
        appendGrowingGlass(items, presence);
        return items;
    }
    // A page slides in over the modules, which slide out behind the frame's
    // edge.
    const base::RectF frame = windowRect(this);
    if (m_main->isVisible() && m_progress < 1) {
        const size_t first = items.size();
        m_main->appendGlass(items, float(1 - m_progress), presence);
        if (m_detail) {
            for (size_t i = first; i < items.size(); ++i)
                items[i].clip = frame;
        }
    }
    if (m_detail && !frame.isEmpty()) {
        render::BackdropItem page;
        page.rect = frame;
        page.radius = componentRadius(ShellComponent::ControlCenter, panel::kPanelRadius);
        page.opacity = float(m_progress);
        const std::optional<PresenceStyle> &style = shellStyle().controlCenter.presence;
        items.push_back(presentItem(page, panel::controlCenterGlass(), style.value_or(PresenceStyle {}), presence));
    }
    return items;
}

std::string volumeIconName(bool hasSink, double volume)
{
    const double level = hasSink ? volume * 100.0 : -1;
    if (level <= 0)
        return "audio-volume-muted-symbolic";
    if (level <= 25)
        return "audio-volume-low-symbolic";
    if (level <= 75)
        return "audio-volume-medium-symbolic";
    return "audio-volume-high-symbolic";
}

} // namespace cutefish::shell
