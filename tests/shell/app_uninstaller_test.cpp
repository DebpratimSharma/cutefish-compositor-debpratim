// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <filesystem>
#include <vector>

#include <gtest/gtest.h>
#include <linux/input-event-codes.h>

#include "base/file.h"
#include "compositor/compositor.h"
#include "fake_renderer.h"
#include "input/input_manager.h"
#include "input/seat.h"
#include "loop_test_util.h"
#include "scene/node.h"
#include "scene/scene.h"
#include "shell/common/app_uninstaller.h"
#include "shell/shell.h"
#include "shell/shell_data.h"
#include "shell/shell_window.h"
#include "shell/uninstall_dialog.h"
#include "shell_test_util.h"
#include "temporary_directory.h"
#include "ui/check_box.h"
#include "ui/dialog_window.h"
#include "ui/embedded_window.h"
#include "ui/label.h"
#include "wm/window_manager.h"

using namespace cutefish;
namespace fs = std::filesystem;

namespace {

class AppUninstallerTest : public testing::Test
{
protected:
    test::TemporaryDirectory dir;
    test::FakeApplications apps;
    std::vector<std::pair<std::string, std::vector<std::string>>> executedCommands;
    std::function<shell::AppUninstaller::CommandOutput(const std::string &, const std::vector<std::string> &)> syncHandler;
    std::function<shell::AppUninstaller::CommandOutput(const std::string &, const std::vector<std::string> &)> asyncHandler;

    shell::AppUninstaller::Environment makeEnv()
    {
        shell::AppUninstaller::Environment env;
        env.homeDir = dir.filePath("home");
        env.configDir = dir.filePath("home/.config");
        env.dataDir = dir.filePath("home/.local/share");
        env.cacheDir = dir.filePath("home/.cache");
        env.userApplicationsDir = dir.filePath("home/.local/share/applications");
        env.systemApplicationsDirs = {dir.filePath("usr/share/applications")};
        env.bundleDirs = {dir.filePath("home/Applications"), dir.filePath("Applications")};
        fs::create_directories(env.configDir);
        fs::create_directories(env.dataDir);
        fs::create_directories(env.cacheDir);
        fs::create_directories(env.userApplicationsDir);
        fs::create_directories(env.systemApplicationsDirs.front());
        env.runSync = [this](const std::string &program, const std::vector<std::string> &args) {
            if (program == "gio" && !args.empty() && args.front() == "trash") {
                std::error_code error;
                fs::remove_all(args.back(), error);
                return shell::AppUninstaller::CommandOutput {error ? 1 : 0, false, {}, error.message()};
            }
            if (syncHandler)
                return syncHandler(program, args);
            return shell::AppUninstaller::CommandOutput {1, false, {}, {}};
        };
        env.runAsync = [this](const std::string &program, const std::vector<std::string> &args,
                               std::function<void(shell::AppUninstaller::CommandOutput)> done) {
            executedCommands.emplace_back(program, args);
            const shell::AppUninstaller::CommandOutput out =
                    asyncHandler ? asyncHandler(program, args)
                                 : shell::AppUninstaller::CommandOutput {0, false, {}, {}};
            if (done)
                done(out);
        };
        return env;
    }

    shell::UninstallTarget inspectSync(shell::AppUninstaller &uninstaller, const std::string &id)
    {
        shell::UninstallTarget result;
        bool done = false;
        uninstaller.inspect(id, [&](shell::UninstallTarget target) {
            result = std::move(target);
            done = true;
        });
        EXPECT_TRUE(test::runUntil([&] { return done; }));
        return result;
    }

    shell::UninstallResult uninstallSync(shell::AppUninstaller &uninstaller, const shell::UninstallTarget &target,
                                         bool removeAllData)
    {
        shell::UninstallResult result;
        bool done = false;
        uninstaller.uninstall(target, removeAllData, [&](shell::UninstallResult res) {
            result = std::move(res);
            done = true;
        });
        EXPECT_TRUE(test::runUntil([&] { return done; }));
        return result;
    }
};

TEST_F(AppUninstallerTest, ProtectsCoreAndCutefishApplications)
{
    shell::AppUninstaller uninstaller(apps, nullptr, makeEnv());
    apps.addSimple("cutefish-settings", "Settings", "preferences-system");
    apps.addSimple("org.cutefish.Files", "Files", "system-file-manager");
    apps.scan();

    EXPECT_FALSE(uninstaller.canUninstall("cutefish-settings"));
    EXPECT_FALSE(uninstaller.canUninstall("org.cutefish.Files"));

    const auto target = inspectSync(uninstaller, "cutefish-settings");
    EXPECT_TRUE(target.isProtected);
    EXPECT_FALSE(target.valid());
}

TEST_F(AppUninstallerTest, ClassifiesAndUninstallsChromiumPwaWithAndWithoutData)
{
    const auto env = makeEnv();
    const std::string desktopPath = env.userApplicationsDir + "/brave-hnpfjngllnobngcgfapefoaidbinmjnm-Default.desktop";
    const std::string iconPath = env.dataDir + "/icons/hicolor/128x128/apps/brave-hnpfjngllnobngcgfapefoaidbinmjnm-Default.png";
    const std::string pwaDataPath =
            env.configDir + "/BraveSoftware/Brave-Browser/Default/Web Applications/_crx_hnpfjngllnobngcgfapefoaidbinmjnm";
    fs::create_directories(fs::path(iconPath).parent_path());
    fs::create_directories(pwaDataPath);
    base::file::writeAtomically(iconPath, "png");
    base::file::writeAtomically(desktopPath,
                                "[Desktop Entry]\nType=Application\nName=WhatsApp Web\n"
                                "Exec=/opt/brave.com/brave/brave-browser --profile-directory=Default "
                                "--app-id=hnpfjngllnobngcgfapefoaidbinmjnm\n"
                                "Icon=brave-hnpfjngllnobngcgfapefoaidbinmjnm-Default\n");

    auto entry = base::DesktopEntry::parse("brave-hnpfjngllnobngcgfapefoaidbinmjnm-Default", desktopPath,
                                           *base::file::read(desktopPath));
    ASSERT_TRUE(entry.has_value());
    apps.addEntry(*entry);
    apps.scan();

    shell::AppUninstaller uninstaller(apps, nullptr, env);
    EXPECT_TRUE(uninstaller.canUninstall(entry->id));

    const auto target = inspectSync(uninstaller, entry->id);
    EXPECT_TRUE(target.valid());
    EXPECT_EQ(shell::UninstallKind::Pwa, target.kind);
    EXPECT_EQ("hnpfjngllnobngcgfapefoaidbinmjnm", target.pwaAppId);
    EXPECT_EQ("BraveSoftware/Brave-Browser", target.browserConfigDir);
    ASSERT_EQ(1u, target.userDataPaths.size());
    EXPECT_EQ(pwaDataPath, target.userDataPaths.front());

    // Without Remove all app data: removes desktop + icon, preserves PWA browser storage.
    const auto resKeep = uninstallSync(uninstaller, target, false);
    EXPECT_TRUE(resKeep.success);
    EXPECT_FALSE(fs::exists(desktopPath));
    EXPECT_FALSE(fs::exists(iconPath));
    EXPECT_TRUE(fs::exists(pwaDataPath));

    // With Remove all app data: removes PWA storage too.
    base::file::writeAtomically(desktopPath, "recreated");
    const auto resPurge = uninstallSync(uninstaller, target, true);
    EXPECT_TRUE(resPurge.success);
    EXPECT_FALSE(fs::exists(desktopPath));
    EXPECT_FALSE(fs::exists(pwaDataPath));
}

TEST_F(AppUninstallerTest, ClassifiesAndUninstallsFlatpakWithDeleteDataFlag)
{
    const auto env = makeEnv();
    const std::string flatpakPath = dir.filePath("var/lib/flatpak/exports/share/applications/app.zen_browser.zen.desktop");
    fs::create_directories(fs::path(flatpakPath).parent_path());
    base::file::writeAtomically(flatpakPath,
                                "[Desktop Entry]\nType=Application\nName=Zen Browser\n"
                                "Exec=/usr/bin/flatpak run app.zen_browser.zen\n"
                                "X-Flatpak=app.zen_browser.zen\nIcon=app.zen_browser.zen\n");
    auto entry = base::DesktopEntry::parse("app.zen_browser.zen", flatpakPath, *base::file::read(flatpakPath));
    ASSERT_TRUE(entry.has_value());
    apps.addEntry(*entry);
    apps.scan();

    shell::AppUninstaller uninstaller(apps, nullptr, env);
    const auto target = inspectSync(uninstaller, entry->id);
    EXPECT_TRUE(target.valid());
    EXPECT_EQ(shell::UninstallKind::Flatpak, target.kind);
    EXPECT_EQ("app.zen_browser.zen", target.packageName);
    EXPECT_FALSE(target.userScope);

    EXPECT_TRUE(uninstallSync(uninstaller, target, false).success);
    ASSERT_EQ(1u, executedCommands.size());
    EXPECT_EQ("flatpak", executedCommands.back().first);
    EXPECT_EQ((std::vector<std::string>{"uninstall", "-y", "--noninteractive", "--system", "app.zen_browser.zen"}),
              executedCommands.back().second);

    executedCommands.clear();
    EXPECT_TRUE(uninstallSync(uninstaller, target, true).success);
    ASSERT_EQ(1u, executedCommands.size());
    EXPECT_EQ((std::vector<std::string>{"uninstall", "-y", "--noninteractive", "--system", "--delete-data",
                                        "app.zen_browser.zen"}),
              executedCommands.back().second);
}

TEST_F(AppUninstallerTest, ClassifiesAptPackagesRespectsCoreRdependsAndSupportsPurge)
{
    const auto env = makeEnv();
    const std::string vlcPath = env.systemApplicationsDirs.front() + "/vlc.desktop";
    const std::string coreDepPath = env.systemApplicationsDirs.front() + "/corehelper.desktop";
    base::file::writeAtomically(vlcPath, "[Desktop Entry]\nType=Application\nName=VLC\nExec=vlc\nIcon=vlc\n");
    base::file::writeAtomically(coreDepPath,
                                "[Desktop Entry]\nType=Application\nName=Core Helper\nExec=corehelper\n");
    const std::string vlcData = env.configDir + "/vlc";
    fs::create_directories(vlcData);

    auto vlc = base::DesktopEntry::parse("vlc", vlcPath, *base::file::read(vlcPath));
    auto coreDep = base::DesktopEntry::parse("corehelper", coreDepPath, *base::file::read(coreDepPath));
    apps.addEntry(*vlc);
    apps.addEntry(*coreDep);
    apps.scan();

    syncHandler = [&](const std::string &prog, const std::vector<std::string> &args)
            -> shell::AppUninstaller::CommandOutput {
        if (prog == "dpkg-query" && args.size() == 2 && args[0] == "-S") {
            if (args[1] == vlcPath)
                return {0, false, "vlc: " + vlcPath + "\n", {}};
            if (args[1] == coreDepPath)
                return {0, false, "xwayland-helper: " + coreDepPath + "\n", {}};
        }
        if (prog == "dpkg-query" && args.size() == 3 && args[0] == "-W")
            return {0, false, args[2] + "\tno\toptional\n", {}};
        if (prog == "apt-cache" && args.size() == 3 && args[0] == "rdepends") {
            if (args[2] == "xwayland-helper")
                return {0, false, "xwayland-helper\nReverse Depends:\n  cutefish-compositor\n", {}};
            return {0, false, "vlc\nReverse Depends:\n", {}};
        }
        return {1, false, {}, {}};
    };

    shell::AppUninstaller uninstaller(apps, nullptr, env);
    const auto blocked = inspectSync(uninstaller, "corehelper");
    EXPECT_TRUE(blocked.isProtected);
    EXPECT_FALSE(blocked.valid());

    const auto vlcTarget = inspectSync(uninstaller, "vlc");
    EXPECT_TRUE(vlcTarget.valid());
    EXPECT_EQ(shell::UninstallKind::AptPackage, vlcTarget.kind);
    EXPECT_EQ("vlc", vlcTarget.packageName);

    EXPECT_TRUE(uninstallSync(uninstaller, vlcTarget, false).success);
    EXPECT_EQ((std::vector<std::string>{"env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "remove", "-y", "--", "vlc"}),
              executedCommands.back().second);
    EXPECT_TRUE(fs::exists(vlcData));

    EXPECT_TRUE(uninstallSync(uninstaller, vlcTarget, true).success);
    EXPECT_EQ((std::vector<std::string>{"env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "purge", "-y", "--", "vlc"}),
              executedCommands.back().second);
    EXPECT_FALSE(fs::exists(vlcData));
}

TEST_F(AppUninstallerTest, ClassifiesBundleAndSnapAndUserOverride)
{
    const auto env = makeEnv();
    const std::string bundlePath = env.bundleDirs.front() + "/Sample.app";
    fs::create_directories(bundlePath + "/Contents/MacOS");
    base::DesktopEntry bundleEntry;
    bundleEntry.id = bundlePath;
    bundleEntry.path = bundlePath;
    bundleEntry.type = "Application";
    bundleEntry.name = "Sample";
    bundleEntry.bundle = true;
    apps.addEntry(bundleEntry);

    const std::string snapPath = dir.filePath("var/lib/snapd/desktop/applications/spotify_spotify.desktop");
    fs::create_directories(fs::path(snapPath).parent_path());
    base::file::writeAtomically(snapPath,
                                "[Desktop Entry]\nType=Application\nName=Spotify\n"
                                "Exec=/snap/bin/spotify\nX-SnapInstanceName=spotify\n");
    auto snapEntry = base::DesktopEntry::parse("spotify_spotify", snapPath, *base::file::read(snapPath));

    const std::string sysVscode = env.systemApplicationsDirs.front() + "/com.microsoft.VSCode.desktop";
    const std::string userVscode = env.userApplicationsDir + "/com.microsoft.VSCode.desktop";
    base::file::writeAtomically(sysVscode, "[Desktop Entry]\nType=Application\nName=VS Code\nExec=code\n");
    base::file::writeAtomically(userVscode, "[Desktop Entry]\nType=Application\nName=VS Code\nExec=code-custom\n");
    auto vscodeEntry = base::DesktopEntry::parse("com.microsoft.VSCode", userVscode, *base::file::read(userVscode));

    apps.addEntry(*snapEntry);
    apps.addEntry(*vscodeEntry);
    apps.scan();

    shell::AppUninstaller uninstaller(apps, nullptr, env);

    const auto bundleTarget = inspectSync(uninstaller, bundlePath);
    EXPECT_TRUE(bundleTarget.valid());
    EXPECT_EQ(shell::UninstallKind::Bundle, bundleTarget.kind);
    EXPECT_TRUE(uninstallSync(uninstaller, bundleTarget, false).success);
    EXPECT_FALSE(fs::exists(bundlePath));

    const auto snapTarget = inspectSync(uninstaller, "spotify_spotify");
    EXPECT_TRUE(snapTarget.valid());
    EXPECT_EQ(shell::UninstallKind::Snap, snapTarget.kind);
    EXPECT_EQ("spotify", snapTarget.packageName);
    EXPECT_TRUE(uninstallSync(uninstaller, snapTarget, true).success);
    EXPECT_EQ((std::vector<std::string>{"snap", "remove", "--purge", "spotify"}), executedCommands.back().second);

    const auto overrideTarget = inspectSync(uninstaller, "com.microsoft.VSCode");
    EXPECT_TRUE(overrideTarget.valid());
    EXPECT_EQ(shell::UninstallKind::UserDesktop, overrideTarget.kind);
    EXPECT_TRUE(overrideTarget.shadowsSystemDesktop);
}

TEST(UninstallDialogTest, ShowsAlertWarningAndRemoveAllDataCheckbox)
{
    scene::Scene scene;
    scene::Node *surfaces = scene.root()->addChild(std::make_unique<scene::Node>("surfaces"));
    compositor::Compositor compositor(surfaces);
    testsupport::FakeRenderer renderer;
    input::Seat seat(&compositor);
    input::InputManager input(&seat);
    wm::WindowManager manager(&compositor, &seat);
    test::TemporaryDirectory dir;
    const base::Rect kOutput(0, 0, 1280, 800);
    scene.setSize(kOutput.size());
    manager.setOutputBounds(kOutput);
    input.setBounds(kOutput.size());
    input.setEventSink(&manager);
    dir.write("services.conf", "[Appearance]\nBackgroundType=1\nBackgroundColor=#336699\n");

    shell::ShellEnvironment env {&compositor, &manager, &seat, nullptr};
    env.servicesSettings = dir.filePath("services.conf");
    shell::Shell shell(env);
    shell.setApplications(std::make_unique<test::FakeApplications>());
    shell.setTaskWindows(std::make_unique<test::FakeTaskWindows>());

    shell::UninstallDialog dialog(&shell);
    bool accepted = false;
    bool acceptedDeleteData = false;
    bool rejected = false;
    dialog.onAccepted = [&](const shell::UninstallTarget &, bool removeData) {
        accepted = true;
        acceptedDeleteData = removeData;
    };
    dialog.onRejected = [&] { rejected = true; };

    shell::UninstallTarget target;
    target.kind = shell::UninstallKind::Flatpak;
    target.desktopId = "app.zen_browser.zen";
    target.appName = "Zen Browser";
    target.packageName = "app.zen_browser.zen";

    dialog.open(target);
    ASSERT_TRUE(dialog.isOpen());
    ASSERT_NE(nullptr, dialog.titleLabel());
    ASSERT_NE(nullptr, dialog.removeDataCheckBox());
    ASSERT_NE(nullptr, dialog.cancelButton());
    ASSERT_NE(nullptr, dialog.confirmButton());
    EXPECT_FALSE(dialog.removeAllData());
    EXPECT_EQ("Uninstall “Zen Browser”?", dialog.titleLabel()->text());
    EXPECT_TRUE(dialog.cancelButton()->hasFocus());

    // Toggle the "Remove all app data" checkbox and accept.
    dialog.removeDataCheckBox()->setChecked(true);
    EXPECT_TRUE(dialog.removeAllData());
    dialog.confirmButton()->onClicked();
    EXPECT_TRUE(accepted);
    EXPECT_TRUE(acceptedDeleteData);
    EXPECT_FALSE(rejected);
    EXPECT_FALSE(dialog.isOpen());

    test::runFor(std::chrono::milliseconds(10));
    shell.applications();
    seat.shutdown();
}

} // namespace
