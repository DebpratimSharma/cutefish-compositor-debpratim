// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "shell/common/app_uninstaller.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <poll.h>
#include <set>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

#include "base/application_bundle.h"
#include "base/file.h"
#include "base/i18n.h"
#include "base/logging.h"
#include "base/paths.h"
#include "base/process.h"
#include "base/strings.h"
#include "core/main_loop.h"
#include "shell/common/applications.h"
#include "shell/common/file_thread.h"

using cutefish::i18n::format;
using cutefish::i18n::tr;

namespace cutefish::shell {

namespace fs = std::filesystem;

namespace {

const base::LogCategory cfUninstaller("cutefish.shell.uninstaller");

bool pathStartsWith(const std::string &path, const std::string &prefix)
{
    if (path.empty() || prefix.empty())
        return false;
    std::error_code error;
    const std::string normPath = fs::path(path).lexically_normal().string();
    std::string normPrefix = fs::path(prefix).lexically_normal().string();
    if (normPrefix.size() > 1 && normPrefix.back() == '/')
        normPrefix.pop_back();
    if (normPath == normPrefix)
        return true;
    return normPath.size() > normPrefix.size() && normPath.compare(0, normPrefix.size(), normPrefix) == 0
            && normPath[normPrefix.size()] == '/';
}

std::string normalizePath(const std::string &path)
{
    if (path.empty())
        return {};
    std::error_code error;
    return fs::path(path).lexically_normal().string();
}

std::string readDesktopKey(const std::string &path, const std::string &wantedKey)
{
    const std::optional<std::string> contents = base::file::read(path);
    if (!contents)
        return {};
    bool inDesktopEntry = false;
    for (const std::string &rawLine : base::strings::split(*contents, '\n')) {
        const std::string line(base::strings::trimmed(rawLine));
        if (line.empty() || line[0] == '#')
            continue;
        if (line.front() == '[' && line.back() == ']') {
            inDesktopEntry = line == "[Desktop Entry]";
            continue;
        }
        if (!inDesktopEntry)
            continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        if (base::strings::trimmed(std::string_view(line).substr(0, eq)) == wantedKey)
            return std::string(base::strings::trimmed(std::string_view(line).substr(eq + 1)));
    }
    return {};
}

AppUninstaller::CommandOutput runCommandBlocking(const std::string &program,
                                                 const std::vector<std::string> &args)
{
    AppUninstaller::CommandOutput output;
    const std::string resolved = base::paths::findExecutable(program);
    if (resolved.empty())
        return output;

    int stdoutPipe[2] {-1, -1};
    int stderrPipe[2] {-1, -1};
    if (pipe(stdoutPipe) != 0 || pipe(stderrPipe) != 0) {
        if (stdoutPipe[0] >= 0) {
            close(stdoutPipe[0]);
            close(stdoutPipe[1]);
        }
        return output;
    }

    std::vector<char *> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char *>(resolved.c_str()));
    for (const std::string &arg : args)
        argv.push_back(const_cast<char *>(arg.c_str()));
    argv.push_back(nullptr);

    const pid_t pid = fork();
    if (pid < 0) {
        close(stdoutPipe[0]);
        close(stdoutPipe[1]);
        close(stderrPipe[0]);
        close(stderrPipe[1]);
        return output;
    }

    if (pid == 0) {
        dup2(stdoutPipe[1], STDOUT_FILENO);
        dup2(stderrPipe[1], STDERR_FILENO);
        close(stdoutPipe[0]);
        close(stdoutPipe[1]);
        close(stderrPipe[0]);
        close(stderrPipe[1]);
        execv(resolved.c_str(), argv.data());
        _exit(127);
    }

    close(stdoutPipe[1]);
    close(stderrPipe[1]);

    // Drain stdout and stderr concurrently so large output on either stream
    // cannot fill the pipe buffer and deadlock the child before waitpid().
    std::array<pollfd, 2> fds {{{stdoutPipe[0], POLLIN, 0}, {stderrPipe[0], POLLIN, 0}}};
    std::array<std::string *, 2> dests {{&output.standardOutput, &output.standardError}};
    char buf[4096];
    while (fds[0].fd >= 0 || fds[1].fd >= 0) {
        const int ready = poll(fds.data(), fds.size(), -1);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        for (size_t i = 0; i < fds.size(); ++i) {
            if (fds[i].fd < 0 || fds[i].revents == 0)
                continue;
            const ssize_t n = read(fds[i].fd, buf, sizeof(buf));
            if (n > 0) {
                dests[i]->append(buf, size_t(n));
            } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
                close(fds[i].fd);
                fds[i].fd = -1;
            }
        }
    }
    for (const pollfd &p : fds) {
        if (p.fd >= 0)
            close(p.fd);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) {
        output.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        output.crashed = true;
        output.exitCode = 128 + WTERMSIG(status);
    }
    return output;
}

std::string browserConfigSubdir(const std::string &executableName)
{
    const std::string lower = base::strings::toAsciiLower(executableName);
    if (lower == "brave" || lower == "brave-browser" || lower == "brave-browser-stable")
        return "BraveSoftware/Brave-Browser";
    if (lower == "google-chrome" || lower == "google-chrome-stable" || lower == "chrome")
        return "google-chrome";
    if (lower == "chromium" || lower == "chromium-browser")
        return "chromium";
    if (lower == "microsoft-edge" || lower == "microsoft-edge-stable" || lower == "msedge")
        return "microsoft-edge";
    if (lower == "vivaldi" || lower == "vivaldi-stable")
        return "vivaldi";
    if (lower == "opera")
        return "opera";
    return {};
}

bool isSafeDataSlug(const std::string &slug)
{
    if (slug.size() < 3 || slug == "." || slug == ".." || slug.find('/') != std::string::npos)
        return false;
    static const std::set<std::string> kSharedNames = {
            "cutefish",       "systemd",        "dbus",          "fontconfig",
            "gtk-3.0",        "gtk-4.0",        "qt5ct",         "qt6ct",
            "dconf",          "pulse",          "pipewire",      "mime",
            "applications",   "icons",          "themes",        "Trash",
            "chromium",       "google-chrome",  "BraveSoftware", "microsoft-edge",
            "vivaldi",        "opera",          "mozilla",       "flatpak",
            "mesa_shader_cache", "fontconfig",  "thumbnails",
    };
    const std::string lower = base::strings::toAsciiLower(slug);
    for (const std::string &reserved : kSharedNames) {
        if (lower == base::strings::toAsciiLower(reserved))
            return false;
    }
    return true;
}

std::vector<std::string> collectCandidateUserDataPaths(const UninstallTarget &target,
                                                       const AppUninstaller::Environment &env)
{
    std::vector<std::string> candidates;
    const auto addSlug = [&](const std::string &raw) {
        if (raw.empty())
            return;
        if (isSafeDataSlug(raw))
            candidates.push_back(raw);
        const std::string lower = base::strings::toAsciiLower(raw);
        if (isSafeDataSlug(lower))
            candidates.push_back(lower);
    };

    if (!target.packageName.empty() && target.kind != UninstallKind::Flatpak)
        addSlug(target.packageName);
    if (!target.desktopId.empty() && target.kind != UninstallKind::Pwa)
        addSlug(target.desktopId);
    if (target.kind == UninstallKind::Bundle && !target.desktopPath.empty())
        addSlug(fs::path(target.desktopPath).stem().string());

    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());

    std::vector<std::string> existing;
    std::error_code error;
    for (const std::string &root : {env.configDir, env.dataDir, env.cacheDir}) {
        if (root.empty())
            continue;
        for (const std::string &slug : candidates) {
            const std::string full = root + '/' + slug;
            if (fs::exists(full, error))
                existing.push_back(full);
        }
    }

    if (target.kind == UninstallKind::Pwa && !target.browserConfigDir.empty() && !target.pwaAppId.empty()
        && !env.configDir.empty()) {
        const std::string profile = target.pwaProfileDir.empty() ? "Default" : target.pwaProfileDir;
        const std::string base = env.configDir + '/' + target.browserConfigDir + '/' + profile;
        for (const std::string &sub :
             {base + "/Web Applications/_crx_" + target.pwaAppId, base + "/Storage/ext/" + target.pwaAppId}) {
            if (fs::exists(sub, error))
                existing.push_back(sub);
        }
    }

    std::sort(existing.begin(), existing.end());
    existing.erase(std::unique(existing.begin(), existing.end()), existing.end());
    return existing;
}

std::vector<std::string> collectPwaIconFiles(const std::string &iconName, const AppUninstaller::Environment &env)
{
    std::vector<std::string> paths;
    if (iconName.empty() || env.dataDir.empty())
        return paths;
    // Only clean up icons matching browser-generated PWA names or absolute paths inside dataDir.
    if (iconName.front() == '/') {
        if (pathStartsWith(iconName, env.dataDir + "/icons"))
            paths.push_back(iconName);
        return paths;
    }
    const std::string lower = base::strings::toAsciiLower(iconName);
    const bool generated = lower.starts_with("brave-") || lower.starts_with("chrome-")
            || lower.starts_with("chromium-") || lower.starts_with("msedge-")
            || lower.starts_with("vivaldi-") || lower.starts_with("opera-");
    if (!generated)
        return paths;

    const std::string hicolor = env.dataDir + "/icons/hicolor";
    std::error_code error;
    if (!fs::is_directory(hicolor, error))
        return paths;
    for (auto it = fs::recursive_directory_iterator(hicolor, fs::directory_options::skip_permission_denied, error);
         it != fs::recursive_directory_iterator(); it.increment(error)) {
        if (error)
            break;
        if (!it->is_regular_file(error))
            continue;
        if (it->path().stem().string() == iconName)
            paths.push_back(it->path().string());
    }
    return paths;
}

bool isPolkitCancelled(const AppUninstaller::CommandOutput &out)
{
    if (out.exitCode == 126)
        return true;
    const std::string lower = base::strings::toAsciiLower(out.standardError);
    return lower.find("dismissed") != std::string::npos
            || lower.find("not authorized") != std::string::npos
            || lower.find("authentication agent") != std::string::npos;
}

bool isUserWritable(const std::string &path)
{
    std::error_code error;
    const fs::path target(path);
    const fs::path parent = target.parent_path();
    return access(parent.c_str(), W_OK | X_OK) == 0 && (!fs::exists(target, error) || access(path.c_str(), W_OK) == 0);
}

bool trashOrDeleteLocalPath(const std::string &path, const AppUninstaller::Environment &env,
                            std::string *errorOut = nullptr)
{
    std::error_code error;
    if (!fs::exists(path, error))
        return true;
    if (env.runSync) {
        const auto res = env.runSync("gio", {"trash", path});
        if (res.exitCode == 0 || !fs::exists(path, error))
            return true;
    }
    fs::remove_all(path, error);
    if (!error)
        return true;
    if (errorOut)
        *errorOut = error.message();
    return false;
}

} // namespace

AppUninstaller::Environment AppUninstaller::Environment::system()
{
    Environment env;
    env.homeDir = base::paths::home();
    env.configDir = base::paths::configHome();
    env.dataDir = base::paths::dataHome();
    env.cacheDir = base::paths::cacheHome();
    env.userApplicationsDir = normalizePath(env.dataDir + "/applications");
    for (const std::string &dir : base::paths::dataDirectories())
        env.systemApplicationsDirs.push_back(normalizePath(dir + "/applications"));
    env.bundleDirs = base::bundle::applicationsDirectories();
    env.runSync = [](const std::string &program, const std::vector<std::string> &args) {
        return runCommandBlocking(program, args);
    };
    return env;
}

AppUninstaller::AppUninstaller(Applications &applications, base::dbus::Connection *bus, Environment environment)
    : m_applications(applications)
    , m_bus(bus)
    , m_environment(std::move(environment))
{
}

AppUninstaller::~AppUninstaller()
{
    *m_alive = false;
    m_inspectJobs.clear();
    for (const auto &process : m_processes)
        process->terminate();
    m_processes.clear();
}

bool AppUninstaller::isProtectedDesktopId(const std::string &desktopId)
{
    const std::string lower = base::strings::toAsciiLower(desktopId);
    if (lower.empty())
        return true;
    if (lower.starts_with("cutefish-") || lower.starts_with("org.cutefish."))
        return true;
    static const std::set<std::string> kProtectedIds = {
            "cutefish-launchpad",
            "org.freedesktop.ibus.setup",
            "im-config",
            "fcitx5-configtool",
            "nm-connection-editor",
    };
    return kProtectedIds.contains(lower);
}

bool AppUninstaller::isProtectedPackageName(const std::string &packageName)
{
    const std::string lower = base::strings::toAsciiLower(packageName);
    if (lower.empty())
        return false;
    if (lower.starts_with("cutefish-") || lower.starts_with("libcutefish"))
        return true;
    static const std::set<std::string> kProtectedPackages = {
            "systemd",
            "dbus",
            "dbus-user-session",
            "dbus-daemon",
            "xwayland",
            "libseat1",
            "polkitd",
            "policykit-1",
            "sudo",
            "apt",
            "dpkg",
            "bash",
            "coreutils",
            "network-manager",
            "pipewire",
            "pipewire-pulse",
            "pulseaudio",
            "bluez",
            "openssh-client",
            "openssh-server",
            "login",
            "passwd",
            "accountsservice",
            "packagekit",
            "xdg-desktop-portal",
            "xdg-desktop-portal-cutefish",
    };
    return kProtectedPackages.contains(lower);
}

std::string AppUninstaller::kindDescription(const UninstallTarget &target)
{
    switch (target.kind) {
    case UninstallKind::Bundle:
        return tr("Application Bundle");
    case UninstallKind::Flatpak:
        return format(tr("Flatpak ({id})"), {{"id", target.packageName}});
    case UninstallKind::Snap:
        return format(tr("Snap ({name})"), {{"name", target.packageName}});
    case UninstallKind::Pwa:
        return tr("Web App");
    case UninstallKind::AptPackage:
        return format(tr("System Package ({package})"), {{"package", target.packageName}});
    case UninstallKind::UserDesktop:
        return target.shadowsSystemDesktop ? tr("Custom Launcher Override") : tr("Application Launcher");
    case UninstallKind::None:
        break;
    }
    return {};
}

DesktopEntryPtr AppUninstaller::resolveEntry(const std::string &idOrPath) const
{
    if (idOrPath.empty())
        return nullptr;
    if (DesktopEntryPtr entry = m_applications.byId(idOrPath))
        return entry;
    return m_applications.byPath(idOrPath);
}

bool AppUninstaller::canUninstall(const std::string &idOrPath) const
{
    const DesktopEntryPtr entry = resolveEntry(idOrPath);
    return entry && canUninstall(*entry);
}

bool AppUninstaller::canUninstall(const base::DesktopEntry &entry) const
{
    if (entry.path.empty() || entry.hidden)
        return false;
    if (isProtectedDesktopId(entry.id))
        return false;
    // System-only NoDisplay helpers shouldn't be exposed anyway.
    if (entry.noDisplay && !entry.bundle)
        return false;
    return true;
}

void AppUninstaller::inspect(const std::string &idOrPath, std::function<void(UninstallTarget)> done)
{
    const DesktopEntryPtr entry = resolveEntry(idOrPath);
    if (!entry) {
        if (done)
            done(UninstallTarget {});
        return;
    }

    const base::DesktopEntry entryCopy = *entry;
    const Environment env = m_environment;
    std::weak_ptr<bool> alive = m_alive;
    std::erase_if(m_inspectJobs, [](const base::Job &job) { return !job.isPending(); });
    m_inspectJobs.push_back(runOnFileThread(
            [entryCopy, env] { return inspectEntry(entryCopy, env); },
            [alive, done = std::move(done)](UninstallTarget target) {
                if (!alive.expired() && done)
                    done(std::move(target));
            }));
}

UninstallTarget AppUninstaller::inspectEntry(const base::DesktopEntry &entry,
                                             const Environment &environment)
{
    UninstallTarget target;
    target.desktopId = entry.id;
    target.desktopPath = entry.path;
    target.appName = entry.name.empty() ? entry.id : entry.name;
    target.iconName = entry.icon;

    if (entry.path.empty() || entry.hidden || isProtectedDesktopId(entry.id)
        || (entry.noDisplay && !entry.bundle)) {
        target.isProtected = true;
        target.protectedReason = tr("System and core applications cannot be uninstalled.");
        return target;
    }

    // 1. macOS-style .app bundles in ~/Applications or /Applications.
    const std::string bundle = base::bundle::bundlePath(entry.path);
    if (entry.bundle || !bundle.empty()) {
        target.kind = UninstallKind::Bundle;
        target.desktopPath = bundle.empty() ? entry.path : bundle;
        target.userScope = isUserWritable(target.desktopPath);
        target.userDataPaths = collectCandidateUserDataPaths(target, environment);
        return target;
    }

    const std::string normPath = normalizePath(entry.path);
    const std::vector<std::string> execTokens = base::DesktopEntry::parseExec(entry.exec);
    const std::string execProgram = execTokens.empty() ? std::string() : execTokens.front();
    const std::string execBase = execProgram.empty() ? std::string() : fs::path(execProgram).filename().string();

    // 2. Flatpak apps.
    const std::string xFlatpak = readDesktopKey(normPath, "X-Flatpak");
    const bool inUserFlatpak = pathStartsWith(normPath, environment.dataDir + "/flatpak/exports/share/applications");
    const bool inSystemFlatpak = pathStartsWith(normPath, "/var/lib/flatpak/exports/share/applications");
    if (!xFlatpak.empty() || inUserFlatpak || inSystemFlatpak
        || (execBase == "flatpak" && std::find(execTokens.begin(), execTokens.end(), "run") != execTokens.end())) {
        target.kind = UninstallKind::Flatpak;
        target.packageName = !xFlatpak.empty() ? xFlatpak : entry.id;
        target.userScope = inUserFlatpak;
        if (!inUserFlatpak && !inSystemFlatpak && environment.runSync) {
            const auto out = environment.runSync("flatpak", {"info", "--user", target.packageName});
            target.userScope = (out.exitCode == 0);
        }
        return target;
    }

    // 3. Snap packages.
    const std::string xSnap = readDesktopKey(normPath, "X-SnapInstanceName");
    if (!xSnap.empty() || pathStartsWith(normPath, "/var/lib/snapd/desktop/applications")
        || pathStartsWith(execProgram, "/snap/bin") || execBase == "snap") {
        target.kind = UninstallKind::Snap;
        if (!xSnap.empty()) {
            target.packageName = xSnap;
        } else {
            const std::string stem = fs::path(normPath).stem().string();
            const size_t underscore = stem.find('_');
            target.packageName = underscore == std::string::npos ? stem : stem.substr(0, underscore);
        }
        target.userDataPaths = collectCandidateUserDataPaths(target, environment);
        return target;
    }

    // 4. User-local .desktop entries (PWAs, AppImages, overrides, custom launchers).
    const bool inUserApps = pathStartsWith(normPath, environment.userApplicationsDir);
    if (inUserApps) {
        // Check for Chromium/Brave/Chrome/Edge/Vivaldi/Opera PWA flags.
        std::string pwaAppId;
        std::string pwaProfileDir = "Default";
        bool hasAppUrl = false;
        for (const std::string &token : execTokens) {
            if (token.starts_with("--app-id="))
                pwaAppId = token.substr(9);
            else if (token.starts_with("--profile-directory="))
                pwaProfileDir = token.substr(20);
            else if (token.starts_with("--app="))
                hasAppUrl = true;
        }
        const std::string browserDir = browserConfigSubdir(execBase);
        if (!pwaAppId.empty() || (hasAppUrl && !browserDir.empty())) {
            target.kind = UninstallKind::Pwa;
            target.pwaAppId = pwaAppId;
            target.pwaProfileDir = pwaProfileDir;
            target.browserConfigDir = browserDir;
            target.userScope = true;
            target.userDataPaths = collectCandidateUserDataPaths(target, environment);
            return target;
        }

        // Check if this user .desktop shadows a system .desktop entry.
        for (const std::string &sysDir : environment.systemApplicationsDirs) {
            if (pathStartsWith(sysDir, environment.userApplicationsDir))
                continue;
            std::error_code error;
            const std::string candidate = sysDir + '/' + fs::path(normPath).filename().string();
            if (fs::exists(candidate, error)) {
                target.shadowsSystemDesktop = true;
                break;
            }
        }

        target.kind = UninstallKind::UserDesktop;
        target.userScope = true;
        if (!execProgram.empty() && base::strings::toAsciiLower(execProgram).ends_with(".appimage")) {
            std::error_code error;
            if (fs::is_regular_file(execProgram, error) && isUserWritable(execProgram))
                target.standaloneTargetPath = normalizePath(execProgram);
        }
        target.userDataPaths = collectCandidateUserDataPaths(target, environment);
        return target;
    }

    // 5. System .desktop entry: check dpkg ownership (APT / .deb packages).
    if (environment.runSync) {
        const auto queryOwner = [&](const std::string &filePath) -> std::string {
            if (filePath.empty())
                return {};
            const auto out = environment.runSync("dpkg-query", {"-S", filePath});
            if (out.exitCode != 0)
                return {};
            const size_t colon = out.standardOutput.find(':');
            if (colon == std::string::npos)
                return {};
            std::string pkg(base::strings::trimmed(std::string_view(out.standardOutput).substr(0, colon)));
            // Handle diversions or multi-pkg lines (`pkg1, pkg2: path`): take first token cleanly.
            if (const size_t comma = pkg.find(','); comma != std::string::npos)
                pkg.resize(comma);
            return pkg;
        };

        std::string pkg = queryOwner(normPath);
        if (pkg.empty() && !execProgram.empty()) {
            const std::string resolvedExec = base::paths::findExecutable(execProgram);
            if (!resolvedExec.empty())
                pkg = queryOwner(resolvedExec);
        }

        if (!pkg.empty()) {
            if (isProtectedPackageName(pkg)) {
                target.isProtected = true;
                target.packageName = pkg;
                target.protectedReason = tr("System and core applications cannot be uninstalled.");
                return target;
            }

            const auto meta = environment.runSync(
                    "dpkg-query", {"-W", "-f=${Package}\t${Essential}\t${Priority}\n", pkg});
            if (meta.exitCode == 0) {
                const std::vector<std::string> fields = base::strings::split(
                        std::string(base::strings::trimmed(meta.standardOutput)), '\t');
                const std::string essential = fields.size() > 1 ? base::strings::toAsciiLower(fields[1]) : std::string();
                const std::string priority = fields.size() > 2 ? base::strings::toAsciiLower(fields[2]) : std::string();
                if (essential == "yes" || priority == "required" || priority == "important") {
                    target.isProtected = true;
                    target.packageName = pkg;
                    target.protectedReason = tr("Essential system packages cannot be uninstalled.");
                    return target;
                }
            }

            const auto rdeps = environment.runSync("apt-cache", {"rdepends", "--installed", pkg});
            if (rdeps.exitCode == 0) {
                for (const std::string &raw : base::strings::split(rdeps.standardOutput, '\n')) {
                    const std::string dep(base::strings::trimmed(raw));
                    if (dep == "cutefish-compositor" || dep == "cutefish-desktop" || dep == "cutefish-core") {
                        target.isProtected = true;
                        target.packageName = pkg;
                        target.protectedReason = tr("Required by the Cutefish desktop session.");
                        return target;
                    }
                }
            }

            target.kind = UninstallKind::AptPackage;
            target.packageName = pkg;
            target.userDataPaths = collectCandidateUserDataPaths(target, environment);
            return target;
        }
    }

    // 6. Unmanaged system desktop file (e.g., manual install under /usr/local/share/applications).
    if (pathStartsWith(normPath, "/usr/local/share/applications")) {
        target.kind = UninstallKind::UserDesktop;
        target.userScope = isUserWritable(normPath);
        target.userDataPaths = collectCandidateUserDataPaths(target, environment);
        return target;
    }

    target.isProtected = true;
    target.protectedReason = tr("System applications cannot be uninstalled.");
    return target;
}

void AppUninstaller::runCommandAsync(const std::string &program, const std::vector<std::string> &args,
                                     std::function<void(CommandOutput)> done)
{
    if (m_environment.runAsync) {
        m_environment.runAsync(program, args, std::move(done));
        return;
    }

    auto process = std::make_shared<base::Process>(core::mainLoop());
    m_processes.push_back(process);
    std::weak_ptr<bool> alive = m_alive;
    std::weak_ptr<base::Process> weakProc = process;
    process->onFinished = [this, alive, weakProc, done = std::move(done)](int exitCode, bool crashed) {
        std::shared_ptr<base::Process> owned = weakProc.lock();
        CommandOutput out;
        out.exitCode = exitCode;
        out.crashed = crashed;
        if (owned) {
            out.standardOutput = owned->standardOutput();
            out.standardError = owned->standardError();
        }
        if (!alive.expired()) {
            core::mainLoop()->post([this, alive, owned] {
                if (!alive.expired() && owned)
                    std::erase(m_processes, owned);
            });
            if (done)
                done(std::move(out));
        }
    };
    if (!process->start(program, args)) {
        std::erase(m_processes, process);
        if (done)
            done(CommandOutput {-1, false, {}, "Failed to start " + program});
    }
}

void AppUninstaller::trashOrRemoveUserPaths(const std::vector<std::string> &paths, bool deleteData,
                                            const UninstallTarget &target,
                                            std::function<void(UninstallResult)> done)
{
    const std::vector<std::string> extraData = deleteData ? target.userDataPaths : std::vector<std::string>();
    const Environment env = m_environment;
    std::weak_ptr<bool> alive = m_alive;
    std::erase_if(m_inspectJobs, [](const base::Job &job) { return !job.isPending(); });
    m_inspectJobs.push_back(runOnFileThread(
            [paths, extraData, env] {
                UninstallResult result;
                result.success = true;
                for (const std::string &path : paths) {
                    std::string err;
                    if (!trashOrDeleteLocalPath(path, env, &err)) {
                        result.success = false;
                        result.error = err;
                        return result;
                    }
                }
                for (const std::string &dataPath : extraData)
                    (void)trashOrDeleteLocalPath(dataPath, env);
                return result;
            },
            [alive, done = std::move(done)](UninstallResult result) {
                if (!alive.expired() && done)
                    done(std::move(result));
            }));
}

void AppUninstaller::uninstall(const UninstallTarget &target, bool removeAllData,
                               std::function<void(UninstallResult)> done)
{
    if (!target.valid()) {
        if (done)
            done({false, false, target.protectedReason.empty() ? tr("Cannot uninstall this application.") : target.protectedReason});
        return;
    }

    std::weak_ptr<bool> alive = m_alive;
    auto makeFinish = [this, alive, target, removeAllData](std::function<void(UninstallResult)> callback) {
        return [this, alive, target, removeAllData, callback = std::move(callback)](CommandOutput out) mutable {
            if (alive.expired())
                return;
            if (out.exitCode != 0 || out.crashed) {
                UninstallResult result;
                result.cancelled = isPolkitCancelled(out);
                if (!result.cancelled) {
                    const std::string detail(base::strings::trimmed(out.standardError));
                    result.error = detail.empty() ? tr("Uninstallation failed.") : detail;
                }
                if (callback)
                    callback(std::move(result));
                return;
            }
            if (removeAllData && !target.userDataPaths.empty() && target.kind != UninstallKind::Flatpak) {
                trashOrRemoveUserPaths({}, true, target, std::move(callback));
                return;
            }
            if (callback)
                callback({true, false, {}});
        };
    };

    switch (target.kind) {
    case UninstallKind::Bundle:
        if (target.userScope) {
            trashOrRemoveUserPaths({target.desktopPath}, removeAllData, target, std::move(done));
        } else {
            runCommandAsync("pkexec", {"rm", "-rf", "--", target.desktopPath}, makeFinish(std::move(done)));
        }
        return;

    case UninstallKind::Flatpak: {
        std::vector<std::string> args = {"uninstall", "-y", "--noninteractive",
                                         target.userScope ? "--user" : "--system"};
        if (removeAllData)
            args.push_back("--delete-data");
        args.push_back(target.packageName);
        runCommandAsync("flatpak", args, makeFinish(std::move(done)));
        return;
    }

    case UninstallKind::Snap: {
        std::vector<std::string> args = {"snap", "remove"};
        if (removeAllData)
            args.push_back("--purge");
        args.push_back(target.packageName);
        runCommandAsync("pkexec", args, makeFinish(std::move(done)));
        return;
    }

    case UninstallKind::Pwa: {
        std::vector<std::string> files = {target.desktopPath};
        for (const std::string &iconFile : collectPwaIconFiles(target.iconName, m_environment))
            files.push_back(iconFile);
        trashOrRemoveUserPaths(files, removeAllData, target, std::move(done));
        return;
    }

    case UninstallKind::UserDesktop: {
        if (!target.userScope && !isUserWritable(target.desktopPath)) {
            runCommandAsync("pkexec", {"rm", "-f", "--", target.desktopPath}, makeFinish(std::move(done)));
            return;
        }
        std::vector<std::string> files = {target.desktopPath};
        if (!target.standaloneTargetPath.empty())
            files.push_back(target.standaloneTargetPath);
        trashOrRemoveUserPaths(files, removeAllData, target, std::move(done));
        return;
    }

    case UninstallKind::AptPackage: {
        const char *action = removeAllData ? "purge" : "remove";
        runCommandAsync("pkexec",
                        {"env", "DEBIAN_FRONTEND=noninteractive", "apt-get", action, "-y", "--",
                         target.packageName},
                        makeFinish(std::move(done)));
        return;
    }

    case UninstallKind::None:
        break;
    }
}

void AppUninstaller::notifyResult(const UninstallTarget &target, const UninstallResult &result) const
{
    if (!m_bus || result.cancelled)
        return;
    const std::string name = target.appName.empty() ? target.desktopId : target.appName;
    const std::string summary = result.success
            ? format(tr("Uninstalled “{name}”"), {{"name", name}})
            : format(tr("Could not uninstall “{name}”"), {{"name", name}});
    const std::string body = result.success ? kindDescription(target) : result.error;
    const std::string icon = target.iconName.empty() ? "user-trash" : target.iconName;

    base::dbus::Message message = m_bus->newMethodCall("org.freedesktop.Notifications",
                                                       "/org/freedesktop/Notifications",
                                                       "org.freedesktop.Notifications", "Notify");
    message.append(std::string("Cutefish"), uint32_t(0), icon, summary, body,
                   std::vector<std::string>(), base::dbus::VariantMap(), int32_t(-1));
    m_bus->send(message);
    CF_INFO(cfUninstaller) << summary << body;
}

} // namespace cutefish::shell
