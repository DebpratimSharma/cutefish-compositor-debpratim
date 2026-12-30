// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "shell/uninstall_dialog.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "base/i18n.h"
#include "compositor/surface.h"
#include "core/main_loop.h"
#include "shell/shell.h"
#include "shell/shell_data.h"
#include "shell/shell_style.h"
#include "shell/shell_window.h"
#include "ui/check_box.h"
#include "ui/color_provider.h"
#include "ui/dialog_window.h"
#include "ui/embedded_window.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/theme.h"
#include "wm/shell_surface.h"

using cutefish::i18n::format;
using cutefish::i18n::tr;

namespace cutefish::shell {

namespace {

constexpr double kDragDistance = 10;
// Matches ui::AlertView metrics from cutefish-toolkit/src/ui/dialog_window.cpp.
constexpr double kAlertInset = 16;
constexpr double kAlertTextInset = 22;
constexpr double kAlertTop = 19;
constexpr double kAlertTextSize = 13;
constexpr double kAlertLineHeight = 16;
constexpr double kAlertLabelSlack = 2;
constexpr double kAlertTextGap = 9;
constexpr double kAlertButtonsGap = 14;
constexpr double kAlertButtonHeight = 28;
constexpr double kAlertButtonSpacing = 8;
constexpr double kAlertButtonPadding = 12;
constexpr int kBold = 700;

} // namespace

class UninstallDialog::Content final : public ui::View
{
public:
    explicit Content(UninstallDialog *dialog)
        : m_dialog(dialog)
    {
        setTouchBehavior(ui::TouchBehavior::Drag);
        m_title = addChild<ui::Label>();
        m_body = addChild<ui::Label>();
        for (ui::Label *label : {m_title, m_body}) {
            label->setFontSize(kAlertTextSize);
            label->setFixedLineHeight(kAlertLineHeight);
            label->setColor(ui::ColorId::AlertText);
            label->setWrap(true);
        }
        m_title->setWeight(kBold);

        m_removeData = addChild<ui::CheckBox>(tr("Remove all app data"));
        m_cancel = addChild<ui::DialogButton>(tr("Cancel"));
        m_cancel->onClicked = [this] { m_dialog->finish(false); };
        m_confirm = addChild<ui::DialogButton>(std::string(), true);
        m_confirm->onClicked = [this] { m_dialog->finish(true); };
    }

    ui::Label *title() const { return m_title; }
    ui::Label *body() const { return m_body; }
    ui::CheckBox *removeData() const { return m_removeData; }
    ui::DialogButton *cancel() const { return m_cancel; }
    ui::DialogButton *confirm() const { return m_confirm; }

    void setTarget(const UninstallTarget &target)
    {
        const std::string name = target.appName.empty() ? target.desktopId : target.appName;
        if (target.isProtected || target.kind == UninstallKind::None) {
            m_title->setText(format(tr("“{name}” cannot be uninstalled"), {{"name", name}}));
            m_body->setText(target.protectedReason.empty()
                                    ? tr("System and core applications cannot be uninstalled.")
                                    : target.protectedReason);
            m_body->setVisible(true);
            m_removeData->setVisible(false);
            m_removeData->setChecked(false);
            m_cancel->setVisible(false);
            m_confirm->setDestructive(false);
            m_confirm->setText(tr("OK"));
        } else {
            m_title->setText(format(tr("Uninstall “{name}”?"), {{"name", name}}));
            if (target.shadowsSystemDesktop) {
                m_body->setText(tr("This will remove your custom launcher while keeping the system application."));
            } else {
                const std::string kind = AppUninstaller::kindDescription(target);
                m_body->setText(kind.empty()
                                        ? tr("This application will be removed from your computer.")
                                        : format(tr("This will remove the {kind} from your computer."),
                                                 {{"kind", kind}}));
            }
            m_body->setVisible(true);
            m_removeData->setVisible(true);
            m_removeData->setChecked(false);
            m_cancel->setVisible(true);
            m_confirm->setDestructive(true);
            m_confirm->setText(tr("Uninstall"));
        }
        requestLayout();
    }

    double width() const { return ui::AlertView::kWidth; }

    double height() const
    {
        const double textWidth = width() - 2 * kAlertTextInset;
        double h = kAlertTop + m_title->heightForWidth(textWidth) + kAlertLabelSlack;
        if (m_body->isVisible() && !m_body->text().empty())
            h += kAlertTextGap + m_body->heightForWidth(textWidth) + kAlertLabelSlack;
        if (m_removeData->isVisible())
            h += kAlertTextGap + std::max(0.0, m_removeData->sizeHint().height);
        const int rows = buttonsSideBySide() || !m_cancel->isVisible() ? 1 : 2;
        h += kAlertButtonsGap + rows * kAlertButtonHeight + (rows - 1) * kAlertButtonSpacing + kAlertInset;
        return std::ceil(h);
    }

    bool acceptsPointer() const override { return true; }

protected:
    void layout() override
    {
        const double w = geometry().width;
        const double textWidth = w - 2 * kAlertTextInset;
        double y = kAlertTop;
        const double titleHeight = m_title->heightForWidth(textWidth);
        m_title->setGeometry({kAlertTextInset, y, textWidth, titleHeight});
        y += titleHeight + kAlertLabelSlack;
        if (m_body->isVisible() && !m_body->text().empty()) {
            y += kAlertTextGap;
            const double bodyHeight = m_body->heightForWidth(textWidth);
            m_body->setGeometry({kAlertTextInset, y, textWidth, bodyHeight});
            y += bodyHeight + kAlertLabelSlack;
        }
        if (m_removeData->isVisible()) {
            y += kAlertTextGap;
            const double checkHeight = std::max(0.0, m_removeData->sizeHint().height);
            m_removeData->setGeometry({kAlertTextInset, y, textWidth, checkHeight});
            y += checkHeight;
        }
        y += kAlertButtonsGap;
        const double full = w - 2 * kAlertInset;
        if (buttonsSideBySide()) {
            const double buttonWidth = (full - kAlertButtonSpacing) / 2;
            m_cancel->setGeometry({kAlertInset, y, buttonWidth, kAlertButtonHeight});
            m_confirm->setGeometry(
                    {kAlertInset + buttonWidth + kAlertButtonSpacing, y, buttonWidth, kAlertButtonHeight});
            return;
        }
        m_confirm->setGeometry({kAlertInset, y, full, kAlertButtonHeight});
        if (m_cancel->isVisible())
            m_cancel->setGeometry({kAlertInset, y + kAlertButtonHeight + kAlertButtonSpacing, full, kAlertButtonHeight});
    }

    void paint(ui::Painter &) override
    {
        const uint64_t generation = ui::Theme::generation();
        if (generation == m_theme)
            return;
        m_theme = generation;
        m_dialog->updateGlass();
    }

    void pointerPress(const ui::PointerEvent &event) override
    {
        if (event.button != ui::MouseButton::Left)
            return;
        m_pressed = true;
        m_pressPosition = event.position;
    }

    void pointerMove(const ui::PointerEvent &event) override
    {
        if (!m_pressed)
            return;
        const double dx = event.position.x - m_pressPosition.x;
        const double dy = event.position.y - m_pressPosition.y;
        if (std::hypot(dx, dy) < kDragDistance)
            return;
        m_pressed = false;
        if (ShellWindow *window = m_dialog->window(); window && window->shellSurface())
            window->shellSurface()->startMove(event.device == ui::PointerDevice::TouchScreen);
    }

    void pointerRelease(const ui::PointerEvent &) override { m_pressed = false; }

private:
    bool buttonsSideBySide() const
    {
        if (!m_cancel->isVisible())
            return false;
        const double maxWidth = (width() - 2 * kAlertInset - kAlertButtonSpacing) / 2;
        return m_cancel->textWidth() + 2 * kAlertButtonPadding <= maxWidth
                && m_confirm->textWidth() + 2 * kAlertButtonPadding <= maxWidth;
    }

    UninstallDialog *m_dialog;
    ui::Label *m_title = nullptr;
    ui::Label *m_body = nullptr;
    ui::CheckBox *m_removeData = nullptr;
    ui::DialogButton *m_cancel = nullptr;
    ui::DialogButton *m_confirm = nullptr;
    bool m_pressed = false;
    ui::PointF m_pressPosition;
    uint64_t m_theme = 0;
};

UninstallDialog::UninstallDialog(Shell *shell)
    : m_shell(shell)
{
}

UninstallDialog::~UninstallDialog()
{
    *m_alive = false;
    m_closing.clear();
}

bool UninstallDialog::isOpen() const
{
    return m_window && m_window->isShown();
}

bool UninstallDialog::removeAllData() const
{
    return m_content && m_content->removeData()->isChecked();
}

ui::Label *UninstallDialog::titleLabel() const
{
    return m_content ? m_content->title() : nullptr;
}

ui::Label *UninstallDialog::bodyLabel() const
{
    return m_content ? m_content->body() : nullptr;
}

ui::CheckBox *UninstallDialog::removeDataCheckBox() const
{
    return m_content ? m_content->removeData() : nullptr;
}

ui::DialogButton *UninstallDialog::cancelButton() const
{
    return m_content ? m_content->cancel() : nullptr;
}

ui::DialogButton *UninstallDialog::confirmButton() const
{
    return m_content ? m_content->confirm() : nullptr;
}

void UninstallDialog::open(const UninstallTarget &target)
{
    m_target = target;
    if (!m_window) {
        m_window = std::make_unique<ShellWindow>(m_shell, wm::WindowRole::Normal);
        m_window->setDialog(true);
        auto content = std::make_unique<Content>(this);
        m_content = content.get();
        m_window->setContentView(std::move(content));
        m_window->surface()->setLevel(compositor::WindowLevel::AboveDock);
        m_window->onCloseRequested = [this] { finish(false); };
        ui::EmbeddedWindow *window = m_window->window();
        window->addShortcut(ui::NoModifier, ui::key::Escape, [this] { finish(false); });
        window->addShortcut(ui::NoModifier, ui::key::Return, [this] { finish(true); });
        window->addShortcut(ui::NoModifier, ui::key::KeypadEnter, [this] { finish(true); });
    }
    m_content->setTarget(target);
    const std::string name = target.appName.empty() ? target.desktopId : target.appName;
    if (m_window->shellSurface()) {
        m_window->shellSurface()->setTitle(target.valid() ? format(tr("Uninstall “{name}”?"), {{"name", name}})
                                                        : format(tr("“{name}” cannot be uninstalled"),
                                                                 {{"name", name}}));
    }
    resize();
    if (!m_window->isShown())
        m_window->show();
    m_window->activate();
    if (target.valid())
        m_content->cancel()->setFocus();
    else
        m_content->confirm()->setFocus();
}

void UninstallDialog::resize()
{
    m_window->setSize(base::Size(int(m_content->width()), int(m_content->height())));
    updateGlass();
}

void UninstallDialog::updateGlass()
{
    const base::Size size = m_window->size();
    const bool dark = ui::Theme::current().darkMode;
    m_window->setBackgroundBlur(base::Rect(0, 0, size.width(), size.height()),
                                int(std::lround(ui::Theme::current().windowRadius)),
                                unifiedGlass(dark ? popupGlass(0.17, 0.17, 0.19, 0.8) : popupGlass(1, 1, 1, 0.8), dark));
}

void UninstallDialog::close()
{
    if (!m_window)
        return;
    m_window->hide();
    ShellWindow *raw = m_window.get();
    m_closing.push_back(std::move(m_window));
    m_content = nullptr;
    std::weak_ptr<bool> alive = m_alive;
    core::mainLoop()->post([this, alive, raw] {
        if (alive.expired())
            return;
        std::erase_if(m_closing, [raw](const std::unique_ptr<ShellWindow> &w) { return w.get() == raw; });
    });
}

void UninstallDialog::finish(bool accepted)
{
    if (!isOpen())
        return;
    const UninstallTarget target = m_target;
    const bool deleteData = removeAllData();
    close();
    if (!target.valid()) {
        if (onRejected)
            onRejected();
        return;
    }
    if (accepted && onAccepted)
        onAccepted(target, deleteData);
    else if (!accepted && onRejected)
        onRejected();
}

} // namespace cutefish::shell
