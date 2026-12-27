// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CUTEFISH_SHELL_COMMON_APP_UNINSTALLER_H_
#define CUTEFISH_SHELL_COMMON_APP_UNINSTALLER_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "base/dbus.h"
#include "base/desktop_entry.h"
#include "base/thread_pool.h"
#include "shell/common/applications.h"

namespace cutefish::base {
class Process;
}

namespace cutefish::shell {

class Applications;

enum class UninstallKind {
    None,
    Bundle,
    Flatpak,
    Snap,
    Pwa,
    AptPackage,
    UserDesktop,
};

struct UninstallTarget {
    UninstallKind kind = UninstallKind::None;
    std::string desktopId;
    std::string desktopPath;
    std::string appName;
    std::string iconName;
    std::string packageName;
    bool userScope = false;
    bool shadowsSystemDesktop = false;
    std::string browserConfigDir;
    std::string pwaProfileDir;
    std::string pwaAppId;
    std::string standaloneTargetPath;
    std::vector<std::string> userDataPaths;
    bool isProtected = false;
    std::string protectedReason;

    bool valid() const { return kind != UninstallKind::None && !isProtected; }
};

struct UninstallResult {
    bool success = false;
    bool cancelled = false;
    std::string error;
};

// Classifies installed applications (APT/.deb, Flatpak, Snap, PWAs, .app bundles,
// and user launchers) and removes them asynchronously without blocking the compositor.
class AppUninstaller
{
public:
    struct CommandOutput {
        int exitCode = -1;
        bool crashed = false;
        std::string standardOutput;
        std::string standardError;
    };

    // Injectable environment for unit tests; defaults match the host OS.
    struct Environment {
        std::string homeDir;
        std::string configDir;
        std::string dataDir;
        std::string cacheDir;
        std::string userApplicationsDir;
        std::vector<std::string> systemApplicationsDirs;
        std::vector<std::string> bundleDirs;
        // Synchronous command runner used inside background inspection jobs.
        std::function<CommandOutput(const std::string &program, const std::vector<std::string> &args)> runSync;
        // Asynchronous command runner used when executing an uninstall.
        std::function<void(const std::string &program, const std::vector<std::string> &args,
                           std::function<void(CommandOutput)> done)>
                runAsync;

        static Environment system();
    };

    explicit AppUninstaller(Applications &applications, base::dbus::Connection *bus = nullptr,
                            Environment environment = Environment::system());
    ~AppUninstaller();

    AppUninstaller(const AppUninstaller &) = delete;
    AppUninstaller &operator=(const AppUninstaller &) = delete;

    // Fast synchronous eligibility check for context menus and drag hover.
    bool canUninstall(const std::string &idOrPath) const;
    bool canUninstall(const base::DesktopEntry &entry) const;

    // Resolves full package/PWA/bundle ownership off the main thread.
    void inspect(const std::string &idOrPath, std::function<void(UninstallTarget)> done);

    // Executes the uninstall asynchronously. Reports completion on the main loop.
    void uninstall(const UninstallTarget &target, bool removeAllData,
                   std::function<void(UninstallResult)> done);

    void notifyResult(const UninstallTarget &target, const UninstallResult &result) const;

    static bool isProtectedDesktopId(const std::string &desktopId);
    static bool isProtectedPackageName(const std::string &packageName);
    static std::string kindDescription(const UninstallTarget &target);

private:
    DesktopEntryPtr resolveEntry(const std::string &idOrPath) const;
    static UninstallTarget inspectEntry(const base::DesktopEntry &entry, const Environment &environment);
    void runCommandAsync(const std::string &program, const std::vector<std::string> &args,
                         std::function<void(CommandOutput)> done);
    void trashOrRemoveUserPaths(const std::vector<std::string> &paths, bool deleteData,
                                const UninstallTarget &target,
                                std::function<void(UninstallResult)> done);

    Applications &m_applications;
    base::dbus::Connection *m_bus;
    Environment m_environment;
    std::vector<base::Job> m_inspectJobs;
    std::vector<std::shared_ptr<base::Process>> m_processes;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

} // namespace cutefish::shell

#endif // CUTEFISH_SHELL_COMMON_APP_UNINSTALLER_H_
