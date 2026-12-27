// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CUTEFISH_SHELL_UNINSTALL_DIALOG_H_
#define CUTEFISH_SHELL_UNINSTALL_DIALOG_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "shell/common/app_uninstaller.h"

namespace cutefish::ui {
class CheckBox;
class DialogButton;
class Label;
} // namespace cutefish::ui

namespace cutefish::shell {

class Shell;
class ShellWindow;

// Native warning prompt shown before uninstalling an application, matching the
// shell's AlertView / PowerDialog style with a "Remove all app data" checkbox.
class UninstallDialog
{
public:
    explicit UninstallDialog(Shell *shell);
    ~UninstallDialog();

    UninstallDialog(const UninstallDialog &) = delete;
    UninstallDialog &operator=(const UninstallDialog &) = delete;

    void open(const UninstallTarget &target);
    void close();
    bool isOpen() const;
    bool removeAllData() const;
    const UninstallTarget &target() const { return m_target; }

    ShellWindow *window() const { return m_window.get(); }
    ui::Label *titleLabel() const;
    ui::Label *bodyLabel() const;
    ui::CheckBox *removeDataCheckBox() const;
    ui::DialogButton *cancelButton() const;
    ui::DialogButton *confirmButton() const;

    std::function<void(const UninstallTarget &target, bool removeAllData)> onAccepted;
    std::function<void()> onRejected;

private:
    class Content;

    void finish(bool accepted);
    void resize();
    void updateGlass();

    Shell *m_shell;
    std::unique_ptr<ShellWindow> m_window;
    std::vector<std::unique_ptr<ShellWindow>> m_closing;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    Content *m_content = nullptr;
    UninstallTarget m_target;
};

} // namespace cutefish::shell

#endif // CUTEFISH_SHELL_UNINSTALL_DIALOG_H_
